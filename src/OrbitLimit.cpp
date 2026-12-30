#define NOMINMAX
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#include <winhttp.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shldisp.h>
#include <exdisp.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "uuid.lib")
#include <dwmapi.h>
#include <gdiplus.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.UI.Notifications.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Shell.h>
#include <string>
#include <ctime>
#include <cmath>
#include <algorithm>
#include <cassert>
using namespace Gdiplus;
using namespace std;
using namespace winrt::Windows::Data::Json;
constexpr UINT Tray = WM_APP + 1, Done = WM_APP + 2;
constexpr int W = 380, H = 550;
HWND wnd;
NOTIFYICONDATAW ni{sizeof ni};
UINT created;
wstring folder, cli, exe;
struct Sample {
    int left = -1;
    time_t reset = 0, stamp = 0;
    size_t key = 0;
} dataNow, incoming;
bool busy = false, failed = false, hot = false, pressed = false, dark = true;
float scale = 1;
int px(int n) { return lround(n * scale); }
Sample parse(JsonObject b) {
    for (auto key : {L"primary", L"secondary"}) {
        if (!b.HasKey(key) || b.GetNamedValue(key).ValueType() != JsonValueType::Object)
            continue;
        auto o = b.GetNamedObject(key);
        if (o.GetNamedNumber(L"windowDurationMins") != 10080)
            continue;
        double used = o.GetNamedNumber(L"usedPercent"), end = o.GetNamedNumber(L"resetsAt");
        if (used >= 0 && used <= 100 && end > time(nullptr) && end <= time(nullptr) + 604800 + 300)
            return {int(round(100 - used)), time_t(end), time(nullptr)};
    }
    return {};
}
struct Handle {
    HANDLE h = nullptr;
    ~Handle() { close(); }
    void close() {
        if (h && h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
        h = nullptr;
    }
};
// The API can round the same weekly boundary differently on consecutive reads.
void normalizeWindow(const Sample &previous, Sample &next) {
    if (previous.key == next.key && previous.reset > next.stamp &&
        llabs(previous.reset - next.reset) <= 2)
        next.reset = previous.reset;
}
// A manual reset advances the end of the weekly window. Replicas may still return the old one.
bool acceptReading(Sample current, Sample next, Sample prior) {
    if (next.left < 0)
        return false;
    if (current.key != next.key || next.reset > current.reset)
        return true;
    if (next.reset < current.reset)
        return false;
    return next.left <= current.left ||
           (prior.reset == next.reset && abs(prior.left - next.left) <= 1);
}
Sample query() {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    Handle readOut, out, in, writeIn, nul;
    if (!CreatePipe(&readOut.h, &out.h, &sa, 0) || !CreatePipe(&in.h, &writeIn.h, &sa, 0))
        return {};
    SetHandleInformation(readOut.h, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(writeIn.h, HANDLE_FLAG_INHERIT, 0);
    nul.h = CreateFile(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE | FILE_SHARE_READ, &sa,
                       OPEN_EXISTING, 0, nullptr);
    STARTUPINFO si{sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in.h;
    si.hStdOutput = out.h;
    si.hStdError = nul.h;
    PROCESS_INFORMATION pi{};
    wstring cmd = L"\"" + cli + L"\" app-server";
    if (!CreateProcess(cli.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                       folder.c_str(), &si, &pi))
        return {};
    Handle proc{pi.hProcess};
    CloseHandle(pi.hThread);
    in.close();
    out.close();
    auto send = [&](string line) {
        DWORD wrote;
        line += '\n';
        return WriteFile(writeIn.h, line.data(), DWORD(line.size()), &wrote, nullptr) &&
               wrote == line.size();
    };
    Sample result, prior;
    size_t key = 0;
    int attempts = 0;
    try {
        send(
            R"({"id":1,"method":"initialize","params":{"clientInfo":{"name":"orbit_limit","version":"1.0"}}})");
        auto deadline = GetTickCount64() + 22000;
        string buf;
        while (GetTickCount64() < deadline && buf.size() < 262144 && result.left < 0 &&
               attempts < 3) {
            DWORD avail = 0;
            if (!PeekNamedPipe(readOut.h, nullptr, 0, nullptr, &avail, nullptr))
                break;
            if (!avail) {
                if (WaitForSingleObject(proc.h, 50) == WAIT_OBJECT_0)
                    break;
                continue;
            }
            char tmp[8192];
            DWORD n;
            if (!ReadFile(readOut.h, tmp, min<DWORD>(sizeof tmp, avail), &n, nullptr))
                break;
            buf.append(tmp, n);
            size_t end;
            while ((end = buf.find('\n')) != string::npos) {
                auto r = JsonObject::Parse(winrt::to_hstring(buf.substr(0, end)));
                buf.erase(0, end + 1);
                if (!r.HasKey(L"id"))
                    continue;
                int id = int(r.GetNamedNumber(L"id"));
                if (id == 1 && r.HasKey(L"result")) {
                    send(R"({"method":"initialized","params":{}})");
                    send(R"({"id":3,"method":"account/read","params":{}})");
                } else if (id == 3) {
                    auto a = r.GetNamedObject(L"result").GetNamedObject(L"account");
                    wstring identity = a.GetNamedString(L"email").c_str();
                    if (a.HasKey(L"workspaceName") &&
                        a.GetNamedValue(L"workspaceName").ValueType() == JsonValueType::String)
                        identity += a.GetNamedString(L"workspaceName").c_str();
                    key = hash<wstring>{}(identity);
                    send(R"({"id":2,"method":"account/rateLimits/read","params":{}})");
                } else if (id == 2) {
                    auto obj = r.GetNamedObject(L"result");
                    result = parse(
                        obj.HasKey(L"rateLimitsByLimitId") &&
                                obj.GetNamedObject(L"rateLimitsByLimitId").HasKey(L"codex")
                            ? obj.GetNamedObject(L"rateLimitsByLimitId").GetNamedObject(L"codex")
                            : obj.GetNamedObject(L"rateLimits"));
                    result.key = key;
                    normalizeWindow(dataNow, result);
                    if (result.left < 0) {
                        deadline = 0;
                        break;
                    }
                    if (acceptReading(dataNow, result, prior))
                        break;
                    if (++attempts >= 3) {
                        result = {};
                        break;
                    }
                    prior = result;
                    result = {};
                    send(R"({"id":2,"method":"account/rateLimits/read","params":{}})");
                } else if (r.HasKey(L"error")) {
                    deadline = 0;
                    break;
                }
            }
        }
    } catch (...) {
    }
    writeIn.close();
    readOut.close();
    if (WaitForSingleObject(proc.h, 2500) == WAIT_TIMEOUT)
        TerminateProcess(proc.h, 1);
    return result;
}

#include <vector>
struct PointInTime {
    time_t t;
    int p;
};
vector<PointInTime> history;
time_t cycle = 0;
size_t profile = 0;
void recordSample(Sample s) {
    if (s.reset != cycle || s.key != profile ||
        (!history.empty() && (s.left > history.back().p || s.stamp < history.back().t))) {
        history.clear();
        cycle = s.reset;
        profile = s.key;
    }
    if (history.empty() || history.back().p != s.left)
        history.push_back({s.stamp, s.left});
}
void historyFile(bool read) {
    auto p = folder + L"\\week.txt", temp = p + L".tmp";
    FILE *f = nullptr;
    if (_wfopen_s(&f, read ? p.c_str() : temp.c_str(), read ? L"rb" : L"wb"))
        return;
    if (read) {
        PointInTime v{};
        if (fscanf_s(f, "%lld %zu", &cycle, &profile) == 2 && cycle > time(nullptr) - 86400 &&
            cycle <= time(nullptr) + 605100) {
            while (fscanf_s(f, "%lld %d", &v.t, &v.p) == 2) {
                if (v.t < cycle - 604860 || v.t > time(nullptr) || v.p < 0 || v.p > 100 ||
                    (!history.empty() && (v.p >= history.back().p || v.t < history.back().t))) {
                    history.clear();
                    break;
                }
                history.push_back(v);
            }
            if (!feof(f)) {
                history.clear();
                fclose(f);
                MoveFileEx(p.c_str(), (p + L".invalid").c_str(), MOVEFILE_REPLACE_EXISTING);
                return;
            }
        }
        fclose(f);
    } else {
        fprintf(f, "%lld %zu\n", cycle, profile);
        for (auto v : history)
            fprintf(f, "%lld %d\n", v.t, v.p);
        if (!fclose(f))
            MoveFileEx(temp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
}
double speed() {
    if (failed || time(nullptr) - dataNow.stamp > 660 || history.size() < 3 ||
        dataNow.reset <= time(nullptr))
        return 0;
    auto first = history.front();
    if (dataNow.stamp - first.t < 1800)
        return 0;
    return (first.p - dataNow.left) * 3600. / (dataNow.stamp - first.t);
}
wstring outlook() {
    if (failed || time(nullptr) - dataNow.stamp > 660 || dataNow.reset <= time(nullptr))
        return L"Waiting for fresh data";
    if (!dataNow.left)
        return L"Weekly limit reached";
    double rate = speed();
    if (!rate) {
        if (!history.empty() && dataNow.stamp - history.front().t >= 1800 && history.size() == 1)
            return L"No usage recorded yet";
        return L"Learning your pace";
    }
    double hrs = dataNow.left / rate;
    if (hrs * 3600 >= dataNow.reset - time(nullptr))
        return L"On track for reset";
    if (hrs < 1)
        return L"About " + to_wstring(max(1L, lround(hrs * 60))) + L" min left";
    return L"About " + to_wstring(lround(hrs)) + L" hr left";
}
wstring budget() {
    if (failed || dataNow.reset <= time(nullptr) || !dataNow.left ||
        time(nullptr) - dataNow.stamp > 660)
        return L"";
    wchar_t s[96];
    if (speed())
        swprintf_s(s, L"Average · %.2f points per hour", speed());
    else if (dataNow.reset - time(nullptr) > 86400)
        swprintf_s(s, L"Daily budget · %.1f points",
                   dataNow.left * 86400. / (dataNow.reset - time(nullptr)));
    else
        swprintf_s(s, L"Hourly budget · %.2f points",
                   dataNow.left * 3600. / max<time_t>(1, dataNow.reset - time(nullptr)));
    return s;
}

void save() {
    auto p = folder + L"\\status.json", tmp = p + L".tmp";
    FILE *f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb"))
        return;
    fprintf(f,
            "{\"weekly_remaining_pct\":%s,\"reset_unix\":%lld,\"checked_unix\":%lld,\"last_attempt_"
            "unix\":%lld,\"ok\":%s,\"avg_pp_hour\":%.5f}\n",
            dataNow.left < 0 ? "null" : to_string(dataNow.left).c_str(), dataNow.reset,
            dataNow.stamp, time(nullptr), failed ? "false" : "true", speed());
    if (fclose(f) == 0)
        MoveFileEx(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING);
}
wstring dateOf(time_t t, bool full) {
    tm v{};
    localtime_s(&v, &t);
    const wchar_t *months[] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
                               L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
    wchar_t s[60];
    if (full)
        swprintf_s(s, L"%d %s, %02d:%02d", v.tm_mday, months[v.tm_mon], v.tm_hour, v.tm_min);
    else
        swprintf_s(s, L"%02d:%02d", v.tm_hour, v.tm_min);
    return s;
}
int leftNow() {
    return dataNow.reset > time(nullptr) && time(nullptr) - dataNow.stamp <= 660 ? dataNow.left
                                                                                 : -1;
}
wstring pct() { return leftNow() < 0 ? L"—" : to_wstring(leftNow()) + L"%"; }
Color tone(bool end = false, bool tray = false) {
    int p = leftNow();
    if (tray && !dark && p >= 0) {
        if (p <= 10)
            return Color(end ? 0xfffa4947 : 0xffcb0039);
        if (p <= 20)
            return Color(end ? 0xffffa000 : 0xffdb5800);
        return Color(end ? 0xff00a785 : 0xff0076d6);
    }
    if (p < 0)
        return Color(0xff9297a1);
    if (p <= 10)
        return Color(end ? 0xffff8462 : 0xffff385e);
    if (p <= 20)
        return Color(end ? 0xffffdc64 : 0xffff862a);
    return Color(end ? 0xff67f5d0 : 0xff16b9f4);
}
void arc(Graphics &g, RectF box, float width, bool tiny) {
    int p = leftNow();
    Pen track(tiny ? (dark ? Color(0xff85888f) : Color(0xff777982))
                   : Color(dark ? 0xff36383e : 0xffe1e3e8),
              width);
    g.DrawEllipse(&track, box);
    if (p < 0 || !p)
        return;
    LinearGradientBrush fill(box, tone(true, tiny), tone(false, tiny), 45.f);
    Pen line(&fill, width);
    line.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    if (p == 100)
        g.DrawEllipse(&line, box);
    else
        g.DrawArc(&line, box, -90.f, 3.6f * p);
}
size_t pendingReset = 0;
wstring pendingText;
void drawTray(Bitmap &bmp, int n) {
    int z = n * 4;
    Bitmap hi(z, z, PixelFormat32bppPARGB);
    {
        Graphics g(&hi);
        g.Clear(Color(0, 0, 0, 0));
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        float line = z * .211f, edge = line / 2 + .5f;
        arc(g, {edge, edge, z - 2 * edge, z - 2 * edge}, line, true);
        if (leftNow() >= 0) {
            SolidBrush dot(failed ? Color(0xff979797) : tone(true, true));
            g.FillEllipse(&dot, z * .367f, z * .367f, z * .266f, z * .266f);
        }
        if (pendingReset) {
            SolidBrush edge(dark ? Color(0xff17181b) : Color(0xffffffff)), badge(Color(0xffff4055));
            g.FillEllipse(&edge, z * .51f, 0.f, z * .49f, z * .49f);
            g.FillEllipse(&badge, z * .58f, z * .07f, z * .35f, z * .35f);
        }
    }
    BitmapData a{}, b{};
    Rect big(0, 0, z, z), little(0, 0, n, n);
    if (hi.LockBits(&big, ImageLockModeRead, PixelFormat32bppPARGB, &a) != Ok)
        return;
    if (bmp.LockBits(&little, ImageLockModeWrite, PixelFormat32bppPARGB, &b) == Ok) {
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++)
                for (int c = 0; c < 4; c++) {
                    int sum = 0;
                    for (int j = 0; j < 4; j++)
                        for (int i = 0; i < 4; i++)
                            sum += ((BYTE *)a.Scan0)[(y * 4 + j) * a.Stride + (x * 4 + i) * 4 + c];
                    ((BYTE *)b.Scan0)[y * b.Stride + x * 4 + c] = BYTE((sum + 8) / 16);
                }
        bmp.UnlockBits(&b);
    }
    hi.UnlockBits(&a);
}
void icon(bool add = false) {
    static int last = -99999;
    int n = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem());
    int state = (pendingReset ? 1000000 : 0) + n * 1024 + leftNow() * 4 + dark * 2 + failed;
    ni.uFlags = NIF_TIP | NIF_MESSAGE;
    if (add || last != state) {
        Bitmap bmp(n, n, PixelFormat32bppPARGB);
        drawTray(bmp, n);
        bmp.GetHICON(&ni.hIcon);
        ni.uFlags |= NIF_ICON;
        last = state;
    }
    wstring tip = L"Codex · " + pct() + L" left";
    if (leftNow() < 0)
        tip = busy ? L"Codex · Checking usage…" : L"Codex · Unavailable";
    if (leftNow() >= 0)
        tip += L"\nReset " + dateOf(dataNow.reset, true) + L"\nUpdated at " +
               dateOf(dataNow.stamp, false);
    if (failed)
        tip += L"\nUpdate failed";
    if (pendingReset)
        tip = L"● " + pendingText + L"\n" + tip;
    wcsncpy_s(ni.szTip, tip.c_str(), _TRUNCATE);
    bool retry = !Shell_NotifyIcon(add ? NIM_ADD : NIM_MODIFY, &ni) && !add;
    if (ni.hIcon)
        DestroyIcon(ni.hIcon);
    ni.hIcon = nullptr;
    if (retry)
        icon(true);
}

constexpr UINT FeedReady = WM_APP + 4;
bool fetching = false, linkHot = false, linkPressed = false;
struct Event {
    wstring id;
    bool bank = false;
    time_t at = 0;
    wstring type() const { return bank ? L"Banked" : L"Regular"; }
    size_t key(bool plan) const {
        return hash<wstring>{}(id + (bank ? L"/b" : L"/r") +
                               (plan ? L"/plan/" + to_wstring(at) : L"/done"));
    }
};
struct News {
    Event latest, plan;
    bool watch = false;
    time_t updated = 0;
} news;
string payload;
bool offline = false;
time_t utc(wstring s) {
    tm t{};
    int y, m;
    if (s.empty() || s.back() != L'Z' ||
        swscanf_s(s.c_str(), L"%d-%d-%dT%d:%d:%d", &y, &m, &t.tm_mday, &t.tm_hour, &t.tm_min,
                  &t.tm_sec) != 6)
        throw 1;
    t.tm_year = y - 1900;
    t.tm_mon = m - 1;
    auto v = _mkgmtime64(&t);
    if (v <= 0)
        throw 1;
    return v;
}
News decode(const string &raw) {
    auto data = JsonObject::Parse(winrt::to_hstring(raw)).GetNamedObject(L"data");
    auto read = [&](bool plan) -> Event {
        auto value = data.GetNamedValue(plan ? L"scheduled_reset" : L"latest_reset");
        if (value.ValueType() == JsonValueType::Null)
            return {};
        auto o = value.GetObject();
        wstring id = o.GetNamedString(L"id").c_str(),
                type = o.GetNamedString(L"reset_type").c_str();
        if (id.empty() || id.size() > 64 || (type != L"regular" && type != L"banked"))
            throw 1;
        if (plan && o.GetNamedString(L"status") != L"scheduled")
            throw 1;
        auto date = o.GetNamedValue(plan ? L"scheduled_for" : L"announced_at");
        return {id, type == L"banked",
                plan && date.ValueType() == JsonValueType::Null ? 0
                                                                : utc(date.GetString().c_str())};
    };
    News r{read(false), read(true),
           data.GetNamedValue(L"active_watch").ValueType() == JsonValueType::Object, time(nullptr)};
    if (!r.latest.id.empty() && r.latest.id == r.plan.id && r.latest.bank == r.plan.bank)
        r.plan = {};
    return r;
}
struct Web {
    HINTERNET h;
    ~Web() {
        if (h)
            WinHttpCloseHandle(h);
    }
};
string getNews() {
    Web session{
        WinHttpOpen(L"OrbitLimit/1.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
    if (!session.h)
        return {};
    WinHttpSetTimeouts(session.h, 3500, 3500, 4500, 4500);
    Web host{WinHttpConnect(session.h, L"codex-resets.com", 443, 0)};
    if (!host.h)
        return {};
    Web req{WinHttpOpenRequest(host.h, L"GET", L"/api/v1/status", nullptr, nullptr, nullptr,
                               WINHTTP_FLAG_SECURE)};
    if (!req.h)
        return {};
    DWORD no = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
    if (!WinHttpSetOption(req.h, WINHTTP_OPTION_DISABLE_FEATURE, &no, sizeof no) ||
        !WinHttpSendRequest(req.h, nullptr, 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.h, nullptr))
        return {};
    DWORD code = 0, len = sizeof code;
    if (!WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
                             &code, &len, nullptr) ||
        code != 200)
        return {};
    string s;
    char buf[4096];
    DWORD n;
    auto until = GetTickCount64() + 7000;
    while (s.size() < 65536 && GetTickCount64() < until &&
           WinHttpReadData(req.h, buf, sizeof buf, &n)) {
        if (!n)
            return s;
        s.append(buf, n);
    }
    return {};
}
void checkNews() {
    if (fetching)
        return;
    fetching = QueueUserWorkItem(
                   [](void *) -> DWORD {
                       try {
                           payload = getNews();
                       } catch (...) {
                           payload.clear();
                       }
                       PostMessage(wnd, FeedReady, 0, 0);
                       return 0;
                   },
                   nullptr, WT_EXECUTEDEFAULT) != 0;
}
struct Seen {
    size_t keys[64]{};
    unsigned pos = 0;
    bool initialized = false;
    bool mark(size_t k) {
        for (auto v : keys)
            if (k == v)
                return false;
        keys[pos++ % 64] = k;
        return true;
    }
    int decide(const News &r, time_t now) {
        bool done = !r.latest.id.empty() && mark(r.latest.key(false)) && initialized &&
                    r.latest.at <= now + 120 && now - r.latest.at < 86400;
        initialized = true;
        if (done)
            return 1;
        if (!r.plan.id.empty() && (!r.plan.at || r.plan.at > now) && mark(r.plan.key(true)))
            return 2;
        return 0;
    }
} seen;
void saveEvents() {
    auto path = folder + L"\\events.bin";
    FILE *f = nullptr;
    if (_wfopen_s(&f, (path + L".tmp").c_str(), L"wb"))
        return;
    bool ok = fwrite(seen.keys, sizeof seen.keys, 1, f) &&
              fwrite(&seen.pos, sizeof seen.pos, 1, f) &&
              fwrite(&pendingReset, sizeof pendingReset, 1, f);
    if (!fclose(f) && ok)
        MoveFileEx((path + L".tmp").c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}
void acknowledge() {
    if (!pendingReset || !news.updated || offline)
        return;
    pendingReset = 0;
    pendingText.clear();
    saveEvents();
    icon();
}
constexpr auto appId = L"OrbitLimit.Desktop";

void registerToasts() {
    const wchar_t *key = L"Software\\Classes\\AppUserModelId\\OrbitLimit.Desktop";
    auto put = [&](const wchar_t *name, const wstring &value) {
        RegSetKeyValue(HKEY_CURRENT_USER, key, name, REG_SZ, value.c_str(),
                       DWORD((value.size() + 1) * sizeof(wchar_t)));
    };
    put(L"DisplayName", L"Orbit");
    wstring image = folder + L"\\Orbit.png";
    if (GetFileAttributes(image.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Bitmap logo(96, 96, PixelFormat32bppARGB);
        {
            Graphics g(&logo);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.Clear(Color(0, 0, 0, 0));
            SolidBrush base(Color(0xff15263a));
            g.FillEllipse(&base, 0, 0, 96, 96);
            Pen track(Color(0xff3d5067), 12.f);
            g.DrawEllipse(&track, 15, 15, 66, 66);
            LinearGradientBrush fill(Point(48, 11), Point(48, 85), Color(0xff5d92ff),
                                     Color(0xff55ffcd));
            Pen band(&fill, 12.f);
            band.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
            g.DrawArc(&band, 15, 15, 66, 66, -90, 270);
            SolidBrush dot(Color(0xffffffff));
            g.FillEllipse(&dot, 12, 45, 6, 6);
        }
        CLSID png{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
        logo.Save(image.c_str(), &png);
    }
    put(L"IconUri", image);
    put(L"IconBackgroundColor", L"Transparent");
}
// A short water-drop sound. Build it on demand, keep the buffer alive for async playback.
constexpr auto settingsKey = L"Software\\OrbitLimit";
constexpr int sampleRate = 24000;
struct Chime {
    char riff[4] = {'R', 'I', 'F', 'F'};
    uint32_t size = 36 + sampleRate;
    char fmt[8] = {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '};
    uint32_t formatSize = 16;
    uint16_t pcm = 1, channels = 1;
    uint32_t rate = sampleRate, bytesPerSecond = sampleRate * 2;
    uint16_t align = 2, bits = 16;
    char data[4] = {'d', 'a', 't', 'a'};
    uint32_t length = sampleRate;
    int16_t samples[sampleRate / 2];
    Chime() {
        constexpr double tau = 6.283185307179586;
        for (int i = 0; i < sampleRate / 2; i++) {
            double t = double(i) / sampleRate;
            double attack = min(1., t / .032), fade = min(1., (.5 - t) / .10);
            double envelope = .5 * (1 - cos(attack * tau / 2)) * fade * fade * exp(-9 * t);
            double phase = tau * (622 * t - 2.85 * (1 - exp(-t / .033)));
            samples[i] = int16_t(4900 * envelope *
                                 (sin(phase) + .14 * sin(phase * 1.52) * exp(-6 * t) +
                                  .06 * sin(phase * 2.08) * exp(-14 * t)));
        }
    }
};
static_assert(sizeof(Chime) == 44 + sampleRate);
const Chime &drop() {
    static const Chime buffer;
    return buffer;
}
bool soundOn() {
    DWORD enabled = 1, bytes = sizeof enabled;
    return RegGetValue(HKEY_CURRENT_USER, settingsKey, L"Sound", RRF_RT_REG_DWORD, nullptr,
                       &enabled, &bytes) != ERROR_SUCCESS ||
           enabled != 0;
}
void playDrop(bool preview) {
    if (!soundOn())
        return;
    if (!preview) {
        QUERY_USER_NOTIFICATION_STATE state{};
        if (SUCCEEDED(SHQueryUserNotificationState(&state)) && state != QUNS_ACCEPTS_NOTIFICATIONS)
            return;
        try {
            auto focus = winrt::Windows::UI::Shell::FocusSessionManager::GetDefault();
            if (focus && focus.IsFocusActive())
                return;
        } catch (const winrt::hresult_error &) {
        }
        try {
            using namespace winrt::Windows::UI::Notifications;
            if (ToastNotificationManager::CreateToastNotifier(appId).Setting() !=
                NotificationSetting::Enabled)
                return;
        } catch (const winrt::hresult_error &) {
        }
    }
    PlaySoundW(reinterpret_cast<LPCWSTR>(&drop()), nullptr,
               SND_MEMORY | SND_ASYNC | SND_NODEFAULT | SND_NOSTOP | SND_SYSTEM);
}

bool showToast(const wstring &title, const wstring &body, const wchar_t *tag, bool reset) {
    using namespace winrt::Windows::UI::Notifications;
    try {
        auto notifier = ToastNotificationManager::CreateToastNotifier(appId);
        // Setting() can throw ERROR_NOT_FOUND before the first toast. Windows enforces user
        // preferences.
        winrt::Windows::Data::Xml::Dom::XmlDocument xml;
        wstring root =
            reset ? L"<toast activationType=\"protocol\" launch=\"https://codex-resets.com/\">"
                  : L"<toast>";
        xml.LoadXml(
            root +
            L"<visual><binding template=\"ToastGeneric\"><text/><text/></binding></visual><audio "
            L"silent=\"true\"/></toast>");
        auto textNodes = xml.GetElementsByTagName(L"text");
        textNodes.Item(0).InnerText(title);
        textNodes.Item(1).InnerText(body);
        ToastNotification toast(xml);
        toast.Tag(tag);
        toast.Group(L"orbit");
        notifier.Show(toast);
        playDrop(wcscmp(tag, L"test") == 0);
        return true;
    } catch (const winrt::hresult_error &) {
        return false;
    }
}
struct ResetAlert {
    size_t key = 0;
    time_t window = 0, detected = 0;
    int sent = 0;
    bool matches(const Sample &s) const { return key == s.key && window == s.reset; }
    bool sameAnnouncement(const Event &e) const {
        return sent && !e.bank && !e.id.empty() && e.at && llabs(e.at - detected) <= 3600;
    }
} personal;
void alertFile(bool read) {
    const auto path = folder + L"\\reset-alert.txt", tmp = path + L".tmp";
    FILE *f = nullptr;
    if (_wfopen_s(&f, read ? path.c_str() : tmp.c_str(), read ? L"rb" : L"wb"))
        return;
    if (read) {
        ResetAlert a;
        if (fscanf_s(f, "%zu %lld %lld %d", &a.key, &a.window, &a.detected, &a.sent) == 4 &&
            a.window > time(nullptr) && a.detected <= time(nullptr) && a.detected > 0)
            personal = a;
        fclose(f);
    } else {
        int n = fprintf(f, "%zu %lld %lld %d\n", personal.key, personal.window, personal.detected,
                        personal.sent);
        if (!fclose(f) && n > 0)
            MoveFileEx(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
}
bool resetDetected(const Sample &previous, const Sample &current) {
    if (previous.left < 0 || current.left < 0 || previous.key != current.key ||
        current.reset <= previous.reset)
        return false;
    // Scheduled rollover or an early reset with a replenished balance.
    return previous.reset <= current.stamp || current.left > previous.left;
}
void checkPersonal(const Sample &previous, const Sample &current) {
    if (!personal.matches(current) && resetDetected(previous, current)) {
        personal = {current.key, current.reset, current.stamp, 0};
        alertFile(false);
    }
    if (!personal.matches(current) || personal.sent || current.stamp - personal.detected > 86400)
        return;
    auto body = L"Available now: " + to_wstring(current.left) + L"%. Next reset: " +
                dateOf(current.reset, true) + L".";
    if (showToast(L"Your Codex limit has reset", body, L"personal", false)) {
        personal.sent = 1;
        alertFile(false);
        try {
            if (personal.sameAnnouncement(news.plan))
                winrt::Windows::UI::Notifications::ToastNotificationManager::History().Remove(
                    L"scheduled", L"orbit", appId);
        } catch (...) {
        }
    }
}
bool notifyReset(int action) {
    auto e = action == 1 ? news.latest : news.plan;
    wstring title = e.type() + (action == 1 ? L" Codex reset" : L" reset scheduled");
    wstring body = action == 2 ? (e.at ? dateOf(e.at, true) : wstring(L"Time to be announced"))
                   : e.bank
                       ? L"Banked reset announced. Check your balance in Codex."
                       : L"A global reset was announced. Your balance may take time to update.";
    if (action == 2)
        title = e.bank ? L"Banked Codex reset coming up" : L"Codex reset coming up";
    return showToast(title, body + L"\nCodex Resets", action == 2 ? L"scheduled" : L"confirmed",
                     true);
}
size_t unreadKey(const News &feed, size_t previous, int action, bool legacy, time_t now) {
    if (action == 1)
        return feed.latest.key(false);
    if (action == 2)
        return feed.plan.key(true);
    if (!feed.plan.id.empty() &&
        (previous == feed.plan.key(true) || (legacy && feed.plan.at > now)))
        return feed.plan.key(true);
    if (!feed.latest.id.empty() && previous == feed.latest.key(false) &&
        now - feed.latest.at < 86400)
        return previous;
    return 0;
}
void receive() {
    fetching = false;
    try {
        news = decode(payload);
        offline = false;
    } catch (...) {
        offline = true;
        return;
    }
    auto path = folder + L"\\events.bin";
    FILE *f = nullptr;
    bool legacy = false;
    bool initIcon = seen.initialized;
    if (!seen.initialized && !_wfopen_s(&f, path.c_str(), L"rb")) {
        if (fread(seen.keys, sizeof seen.keys, 1, f) && fread(&seen.pos, sizeof seen.pos, 1, f)) {
            seen.initialized = true;
            legacy = !fread(&pendingReset, sizeof pendingReset, 1, f);
        }
        fclose(f);
    }
    Seen next = seen;
    auto now = time(nullptr);
    int action = next.decide(news, now);
    // Keep general announcements in the panel. Report a regular reset when the account confirms it.
    if (action == 1 && !news.latest.bank) {
        if (personal.sameAnnouncement(news.latest))
            action = 0;
        else if (now - news.latest.at < 900) {
            next = seen;
            action = 0;
        }
    }
    if (action == 2 && personal.sameAnnouncement(news.plan))
        action = 0;

    size_t old = pendingReset;
    pendingReset = unreadKey(news, old, action, legacy, now);
    if (IsWindowVisible(wnd))
        pendingReset = 0;
    if (pendingReset) {
        bool plan = pendingReset == news.plan.key(true);
        auto &e = plan ? news.plan : news.latest;
        pendingText = e.type() + (plan ? L" reset scheduled" : L" reset announced");
        if (e.at)
            pendingText += L" · " + dateOf(e.at, true);
    }
    if (legacy || !initIcon || old != pendingReset)
        icon();
    // A failed shell submission stays eligible for the next feed check.
    bool accepted = !action || notifyReset(action);
    bool changed =
        legacy || old != pendingReset || !seen.initialized || (accepted && next.pos != seen.pos);
    if (accepted)
        seen = next;
    if (changed && seen.initialized)
        saveEvents();
}
void site() {
    ShellExecute(wnd, L"open", L"https://codex-resets.com/", nullptr, nullptr, SW_SHOWNORMAL);
}
wstring schedule() {
    if (offline || !news.updated || time(nullptr) - news.updated > 660)
        return fetching ? L"Checking announcements…" : L"Announcements unavailable";
    auto &e = news.plan;
    if (personal.matches(dataNow) && personal.sameAnnouncement(e))
        return L"Your account has already reset";
    if (e.id.empty())
        return news.watch ? L"Possible reset · unconfirmed" : L"No upcoming reset announced";
    if (e.at && e.at <= time(nullptr))
        return e.type() + L" · awaiting confirmation";
    return e.type() + L" · " + (e.at ? dateOf(e.at, true) : wstring(L"time pending"));
}

void rounded(GraphicsPath &path, float x, float y, float w, float h, float r) {
    float d = 2 * r;
    path.AddArc(x, y, d, d, 180.f, 90.f);
    path.AddArc(x + w - d, y, d, d, 270.f, 90.f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.f, 90.f);
    path.AddArc(x, y + h - d, d, d, 90.f, 90.f);
    path.CloseFigure();
}
void paint(Graphics &g) {
    g.ResetTransform();
    g.Clear(Color(0, 0, 0, 0));
    g.ScaleTransform(scale, scale);
    g.TranslateTransform(14, 14);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    Color fg(dark ? 0xfff7f9ff : 0xff131621), sub(dark ? 0xffb0b7c6 : 0xff565e70);
    auto glass = [&](float x, float y, float w, float h, float r, Color top, Color bottom,
                     Color rim) {
        GraphicsPath path;
        rounded(path, x, y, w, h, r);
        LinearGradientBrush fill(RectF(x - 1, y - 1, w + 2, h + 2), top, bottom, 78.f);
        g.FillPath(&fill, &path);
        Pen p(rim, .7f);
        g.DrawPath(&p, &path);
    };
    for (int i = 13; i > 0; i -= 2) {
        GraphicsPath shadow;
        rounded(shadow, -i * .86f, 3 - i * .78f, 352 + i * 1.72f, 522 + i * 1.56f, 29 + i * .8f);
        rounded(shadow, 1, 1, 350, 520, 28);
        SolidBrush shade(Color((14 - i) * int(dark ? 4 : 2), 0, 3, 12));
        g.FillPath(&shade, &shadow);
    }
    Color rim(dark ? 0x32ffffff : 0xcaffffff);
    glass(0, 0, 352, 522, 29, Color(dark ? 0xff18262f : 0xffeff8fb),
          Color(dark ? 0xff101117 : 0xffe6e9f2), rim);
    auto halo = [&](float x, float y, float r, Color c) {
        GraphicsPath path;
        path.AddEllipse(x - r, y - r, 2 * r, 2 * r);
        PathGradientBrush b(&path);
        b.SetCenterColor(c);
        Color edge(0, c.GetR(), c.GetG(), c.GetB());
        int n = 1;
        b.SetSurroundColors(&edge, &n);
        g.FillPath(&b, &path);
    };
    int value = leftNow();
    bool warn = value >= 0 && value <= 20;
    // The ambient colour is low frequency. Bake both light sources together at 1/4 scale.
    {
        Bitmap light(88, 131, PixelFormat32bppPARGB);
        Graphics field(&light);
        field.Clear(Color(0, 0, 0, 0));
        auto glow = [&](float x, float y, float radius, Color colour) {
            GraphicsPath shape;
            shape.AddEllipse(x - radius, y - radius, 2 * radius, 2 * radius);
            PathGradientBrush fill(&shape);
            fill.SetCenterColor(colour);
            int n = 1;
            Color edge(0, colour.GetR(), colour.GetG(), colour.GetB());
            fill.SetSurroundColors(&edge, &n);
            field.FillPath(&fill, &shape);
        };
        glow(11, 45, 61, warn ? Color(44, 245, 95, 71) : Color(47, 51, 106, 255));
        glow(71, 19, 58, warn ? Color(48, 255, 164, 50) : Color(49, 20, 220, 183));
        field.Flush();
        TextureBrush texture(&light, WrapModeTileFlipXY);
        texture.ScaleTransform(4, 4);
        GraphicsPath mask;
        rounded(mask, .5f, .5f, 351, 521, 28.5f);
        g.FillPath(&texture, &mask);
    }
    auto label = [&](wstring s, float x, float y, float w, float h, float size, Color c,
                     bool bold = false, StringAlignment align = StringAlignmentNear) {
        if (s.empty())
            return;
        StringFormat fmt(StringFormat::GenericTypographic());
        fmt.SetAlignment(align);
        fmt.SetLineAlignment(StringAlignmentCenter);
        fmt.SetFormatFlags(StringFormatFlagsNoWrap | StringFormatFlagsNoClip);
        SolidBrush ink(c);
        for (; size >= 9; size -= .5f) {
            Font f(bold ? L"Segoe UI Semibold" : L"Segoe UI", size, FontStyleRegular, UnitPixel);
            RectF bounds;
            g.MeasureString(s.c_str(), -1, &f, PointF(), &fmt, &bounds);
            if (bounds.Width > w && size > 9)
                continue;
            g.DrawString(s.c_str(), -1, &f, RectF(x, y, w, h), &fmt, &ink);
            break;
        }
    };
    auto disk = [&](float x, float y, float r, Color c) {
        SolidBrush b(c);
        g.FillEllipse(&b, x - r, y - r, 2 * r, 2 * r);
    };
    auto stroke = [&](Pen &p) {
        p.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        p.SetLineJoin(LineJoinRound);
    };
    label(L"Codex", 23, 14, 100, 34, 23, fg, true);
    label(L"Weekly allowance", 24, 47, 190, 18, 13, sub);
    Color accent(dark ? 0xff5fe6d0 : 0xff007965);
    disk(309, 37, 18, Color(dark ? 0x1dffffff : 0xaaffffff));
    Pen refreshPen(busy ? sub : fg, 1.7f);
    stroke(refreshPen);
    g.DrawArc(&refreshPen, 301, 29, 16, 16, -43, -285);
    g.DrawLine(&refreshPen, 315, 26, 315, 32);
    g.DrawLine(&refreshPen, 315, 32, 309, 32);
    float cx = 176, cy = 169, r = 88, th = 17;
    Color a =
        warn ? Color(value <= 10 ? 0xffff275d : 0xffff6433) : Color(dark ? 0xff548aff : 0xff245dee);
    Color mid = warn ? Color(0xffff8635) : Color(dark ? 0xff12d6f4 : 0xff00b2eb);
    Color z = warn ? Color(0xffffd964) : Color(dark ? 0xff66ffd0 : 0xff00db9d);
    if (value < 0)
        z = sub;
    Pen track(Color(dark ? 0x28c5e1fc : 0x220c3455), th);
    g.DrawEllipse(&track, cx - r, cy - r, 2 * r, 2 * r);
    if (value > 0) {
        constexpr float pi = 3.14159265f;
        float sweep = 3.60f * value;
        auto tint = [](Color l, Color h, float t) {
            return Color(BYTE(l.GetR() * (1 - t) + h.GetR() * t),
                         BYTE(l.GetG() * (1 - t) + h.GetG() * t),
                         BYTE(l.GetB() * (1 - t) + h.GetB() * t));
        };
        disk(cx, cy - r, th / 2, a);
        Pen band(a, th);
        for (int i = 0; i < 180; i++) {
            float t = i / 180.f;
            band.SetColor(t < .5f ? tint(a, mid, t * 2) : tint(mid, z, t * 2 - 1));
            g.DrawArc(&band, cx - r, cy - r, 2 * r, 2 * r, -90 + t * sweep, sweep / 180 + .85f);
        }
        float x = cx + r * sinf(sweep * pi / 180), y = cy - r * cosf(sweep * pi / 180);
        if (value > 92) {
            GraphicsPath clip;
            clip.AddEllipse(cx - r - th / 2, cy - r - th / 2, 2 * r + th, 2 * r + th);
            clip.AddEllipse(cx - r + th / 2, cy - r + th / 2, 2 * r - th, 2 * r - th);
            g.SetClip(&clip);
            halo(x + 6, y, 19, Color(145, 0, 35, 55));
            g.ResetClip();
        }
        disk(x, y, th / 2, z);
        Pen glint(Color(88, 255, 255, 255), .8f);
        g.DrawArc(&glint, cx - r - th / 2 + .6f, cy - r - th / 2 + .6f, 2 * r + th - 1.2f,
                  2 * r + th - 1.2f, -90.f, sweep);
        disk(x, y, 3.8f, Color(0xfaffffff));
        disk(x, y, 2, Color(dark ? 0xff183c45 : 0xff126457));
    }
    for (int i = 0; i < 60; i++) {
        float t = i * .104719755f, u = cosf(t), v = sinf(t), inner = i % 5 ? 71 : 68;
        Pen mark(Color(dark ? (i % 5 ? 57 : 153) : (i % 5 ? 50 : 130), dark ? 222 : 26,
                       dark ? 239 : 44, dark ? 255 : 65),
                 i % 5 ? .7f : 1.2f);
        g.DrawLine(&mark, cx + u * inner, cy + v * inner, cx + u * 74, cy + v * 74);
    }
    // Align the actual outlines so the percent sign sits on the numeral baseline.
    GraphicsPath glyphs, percent;
    FontFamily face(L"Segoe UI Semibold");
    StringFormat typ(StringFormat::GenericTypographic());
    wstring digits = value < 0 ? L"–" : to_wstring(value);
    glyphs.AddString(digits.c_str(), -1, &face, FontStyleRegular, value == 100 ? 49.f : 62.f,
                     PointF(), &typ);
    percent.AddString(L"%", 1, &face, FontStyleRegular, 26, PointF(), &typ);
    RectF d, p;
    glyphs.GetBounds(&d);
    percent.GetBounds(&p);
    float x = cx - (d.Width + (value < 0 ? 0 : p.Width + 4)) / 2;
    Matrix m;
    m.Translate(x - d.X, 178 - d.GetBottom());
    glyphs.Transform(&m);
    SolidBrush ink(fg);
    g.FillPath(&ink, &glyphs);
    if (value >= 0) {
        m.Reset();
        m.Translate(x + d.Width + 4 - p.X, 177 - p.GetBottom());
        percent.Transform(&m);
        g.FillPath(&ink, &percent);
    }
    label(value < 0 ? (busy ? L"Checking…" : L"Unavailable") : L"left", 111, 185, 130, 21, 14, sub,
          false, StringAlignmentCenter);
    auto card = [&](float y, float h, bool hover) {
        glass(15, y, 322, h, 20, Color(dark ? (hover ? 0x29ffffff : 0x16ffffff) : 0xe6ffffff),
              Color(dark ? (hover ? 0x20ffffff : 0x0dffffff) : 0x98ffffff),
              Color(dark ? 0x20ffffff : 0xf0ffffff));
    };
    card(282, 105, false);
    card(398, 86, false);
    auto tile = [&](float y, Color c) {
        glass(29, y - 15, 30, 30, 9, Color(220, c.GetR(), c.GetG(), c.GetB()), c,
              Color(67, 255, 255, 255));
    };
    tile(311, Color(0xff00a783));
    tile(362, Color(0xff347dff));
    tile(424, Color(0xff8953ef));
    Pen white(Color(0xffffffff), 1.7f);
    stroke(white);
    PointF chart[] = {{36, 316}, {42, 310}, {46, 313}, {52, 306}};
    g.DrawLines(&white, chart, 4);
    g.DrawLine(&white, 47, 306, 52, 306);
    g.DrawLine(&white, 52, 306, 52, 311);
    GraphicsPath calendar;
    rounded(calendar, 36.5f, 355.5f, 15, 14, 3);
    g.DrawPath(&white, &calendar);
    g.DrawLine(&white, 37, 360, 51, 360);
    g.DrawLine(&white, 40, 354, 40, 357);
    g.DrawLine(&white, 48, 354, 48, 357);
    disk(41, 365, 1.2f, Color(0xffffffff));
    disk(46, 365, 1.2f, Color(0xffffffff));
    g.DrawArc(&white, 37, 417, 14, 14, -42, -280);
    g.DrawLine(&white, 44, 420, 44, 424);
    g.DrawLine(&white, 44, 424, 47, 426);
    g.DrawLine(&white, 51, 415, 51, 420);
    g.DrawLine(&white, 46, 420, 51, 420);
    label(outlook(), 71, 290, 252, 22, 15, fg, true);
    label(budget(), 71, 312, 252, 18, 12.5f, sub);
    Pen hair(Color(dark ? 0x1fffffff : 0x18000000), .7f);
    g.DrawLine(&hair, 71, 338, 320, 338);
    label(L"Weekly reset", 71, 349, 115, 24, 14, fg, true);
    label(leftNow() < 0 ? L"—" : dateOf(dataNow.reset, true), 180, 349, 141, 24, 14, sub, false,
          StringAlignmentFar);
    label(L"Codex Resets", 71, 407, 178, 25, 15, fg, true);
    Pen arrow(sub, 1.5f);
    stroke(arrow);
    g.DrawLine(&arrow, 303, 428, 312, 419);
    g.DrawLine(&arrow, 304, 419, 312, 419);
    g.DrawLine(&arrow, 312, 419, 312, 427);
    label(schedule(), 71, 433, 251, 20, 13.5f, fg);
    label(news.latest.id.empty() ? L""
                                 : wstring(news.latest.bank ? L"Banked" : L"Regular") + L" · " +
                                       dateOf(news.latest.at, true),
          71, 455, 251, 17, 12, sub);
    label(busy     ? L"Refreshing…"
          : failed ? (dataNow.stamp ? L"Offline · last seen at " + dateOf(dataNow.stamp, false)
                                    : L"Connection failed")
                   : L"Updated at " + dateOf(dataNow.stamp, false),
          24, 490, 304, 22, 12, failed ? Color(dark ? 0xffffaa72 : 0xffa44200) : sub, false,
          StringAlignmentCenter);
}

HBITMAP surface = nullptr;
void *pixels = nullptr;
int bw = 0, bh = 0;
vector<BYTE> hoverPatch;
int patchX = 0, patchY = 0, patchW = 0, patchH = 0;
ULONGLONG started = 0;
void releaseSurface() {
    KillTimer(wnd, 2);
    started = 0;
    if (surface)
        DeleteObject(surface);
    surface = nullptr;
    hot = pressed = linkHot = linkPressed = false;
    vector<BYTE>().swap(hoverPatch);
}
void present(bool redraw = true, bool buttons = false) {
    if (!IsWindowVisible(wnd))
        return;
    int width = px(W), height = px(H);
    if (!surface || bw != width || bh != height) {
        if (surface)
            DeleteObject(surface);
        BITMAPINFO info{};
        auto &hdr = info.bmiHeader;
        hdr.biSize = sizeof hdr;
        hdr.biWidth = bw = width;
        hdr.biHeight = -(bh = height);
        hdr.biPlanes = 1;
        hdr.biBitCount = 32;
        surface = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!surface)
            return;
        redraw = true;
    }
    if (redraw)
        hoverPatch.clear();
    if (redraw) {
        Bitmap img(bw, bh, bw * 4, PixelFormat32bppPARGB, (BYTE *)pixels);
        Graphics g(&img);
        paint(g);
    }
    if (buttons || redraw) {
        auto copyPatch = [](bool restore) {
            for (int row = 0; row < patchH; row++) {
                auto dst = (BYTE *)pixels + 4 * ((patchY + row) * bw + patchX),
                     src = hoverPatch.data() + row * patchW * 4;
                if (restore)
                    memcpy(dst, src, patchW * 4);
                else
                    memcpy(src, dst, patchW * 4);
            }
        };
        if (!hoverPatch.empty()) {
            copyPatch(true);
            hoverPatch.clear();
        }
        if (hot || linkHot || busy) {
            bool button = hot || !linkHot;
            patchX = px(button ? 301 : 27);
            patchY = px(button ? 29 : 410);
            patchW = px(button ? 44 : 326);
            patchH = px(button ? 44 : 90);
            hoverPatch.resize(patchW * patchH * 4);
            copyPatch(false);
            Bitmap img(bw, bh, bw * 4, PixelFormat32bppPARGB, (BYTE *)pixels);
            Graphics g(&img);
            g.ScaleTransform(scale, scale);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            SolidBrush tint(dark ? Color(pressed || linkPressed ? 0x48ffffff
                                         : hot                  ? 0x2fffffff
                                                                : 0x12ffffff)
                                 : Color(pressed || linkPressed ? 0x29335374 : 0x17335374));
            if (button) {
                g.FillEllipse(&tint, 305, 33, 36, 36);
                if (busy) {
                    Pen pending(Color(0xff32caa9), 2.f);
                    g.DrawArc(&pending, 305, 33, 36, 36, -90, 240);
                }
            } else {
                GraphicsPath path;
                rounded(path, 29, 412, 322, 86, 20);
                g.FillPath(&tint, &path);
            }
        }
    }
    HDC dc = CreateCompatibleDC(nullptr);
    auto old = SelectObject(dc, surface);
    POINT zero{};
    SIZE sz{bw, bh};
    if (started == 1)
        started = GetTickCount64();
    float t = started ? (GetTickCount64() - started) / 30.f : 10;
    if (t >= 5) {
        KillTimer(wnd, 2);
        started = 0;
    }
    BLENDFUNCTION blend{AC_SRC_OVER, 0, BYTE(started ? 255 - 120 * (1 + t) * expf(-t) : 255),
                        AC_SRC_ALPHA};
    UpdateLayeredWindow(wnd, nullptr, nullptr, &sz, dc, &zero, 0, &blend, ULW_ALPHA);
    SelectObject(dc, old);
    DeleteDC(dc);
}
void theme() {
    DWORD light = 0, len = 4;
    RegGetValue(HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &len);
    dark = !light;
}
time_t lastAttempt = 0;
bool fastPoll(const News &feed, const ResetAlert &alert, time_t now) {
    auto pending = [&](const Event &e) {
        return !e.bank && !e.id.empty() && e.at > 0 && e.at <= now + 30 && now - e.at < 1200 &&
               !alert.sameAnnouncement(e);
    };
    return pending(feed.latest) || pending(feed.plan);
}
void scheduleChecks() {
    if (fastPoll(news, personal, time(nullptr)))
        SetTimer(wnd, 3, 30000, nullptr);
    else
        KillTimer(wnd, 3);
}
void refresh(bool feed = true) {
    if (feed)
        checkNews();
    if (busy)
        return;
    lastAttempt = time(nullptr);
    busy = true;
    present(false, true);
    if (!QueueUserWorkItem(
            [](void *) -> DWORD {
                try {
                    winrt::init_apartment();
                    incoming = query();
                    winrt::clear_factory_cache();
                    winrt::uninit_apartment();
                } catch (...) {
                    incoming = {};
                }
                PostMessage(wnd, Done, 0, 0);
                return 0;
            },
            nullptr, WT_EXECUTEDEFAULT)) {
        incoming = {};
        PostMessage(wnd, Done, 0, 0);
    }
}
void popup() {
    if (time(nullptr) - lastAttempt >= 10)
        refresh(false);
    POINT p;
    GetCursorPos(&p);
    NOTIFYICONIDENTIFIER id{sizeof id, wnd, 1};
    RECT box{};
    if (SUCCEEDED(Shell_NotifyIconGetRect(&id, &box)))
        p = {(box.left + box.right) / 2, box.top};
    MONITORINFO mi{sizeof mi};
    GetMonitorInfo(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
    RECT a = mi.rcWork;
    SetWindowPos(wnd, nullptr, p.x, p.y, 1, 1, SWP_NOACTIVATE | SWP_NOZORDER);
    scale = min(GetDpiForWindow(wnd) / 96.f, (a.bottom - a.top - 16.f) / H);
    int x = max(int(a.left) + 8, min(int(p.x) - px(W) / 2, int(a.right) - px(W) - 8));
    int y = p.y < a.top + px(H) ? max(int(a.top), int(box.bottom)) + 8
                                : min(int(p.y), int(a.bottom)) - px(H) - 8;
    SetWindowPos(wnd, HWND_TOPMOST, x, y, px(W), px(H), SWP_SHOWWINDOW);
    SetForegroundWindow(wnd);
    SetFocus(wnd);
    BOOL motion = FALSE;
    SystemParametersInfo(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0);
    if (motion && SetTimer(wnd, 2, 16, nullptr))
        started = 1;
    present();
    if (IsWindowVisible(wnd))
        acknowledge();
}
constexpr auto runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

bool opensAtLogin() {
    DWORD bytes = 0;
    return RegGetValue(HKEY_CURRENT_USER, runKey, L"OrbitLimit", RRF_RT_REG_SZ, nullptr, nullptr,
                       &bytes) == ERROR_SUCCESS &&
           bytes > sizeof(wchar_t);
}

LSTATUS setOpenAtLogin(bool enable) {
    if (!enable)
        return RegDeleteKeyValue(HKEY_CURRENT_USER, runKey, L"OrbitLimit");
    wstring command = L"\"" + exe + L"\"";
    return RegSetKeyValue(HKEY_CURRENT_USER, runKey, L"OrbitLimit", REG_SZ, command.c_str(),
                          DWORD((command.size() + 1) * sizeof(wchar_t)));
}

// Set the default once. Respect later changes in Orbit and Windows.
void initializeLogin() {
    DWORD initialized = 0, bytes = sizeof initialized;
    if (RegGetValue(HKEY_CURRENT_USER, settingsKey, L"LoginInitialized", RRF_RT_REG_DWORD, nullptr,
                    &initialized, &bytes) == ERROR_SUCCESS &&
        initialized)
        return;
    if (!opensAtLogin() && setOpenAtLogin(true) != ERROR_SUCCESS)
        return;
    initialized = 1;
    RegSetKeyValue(HKEY_CURRENT_USER, settingsKey, L"LoginInitialized", REG_DWORD, &initialized,
                   sizeof initialized);
}

void menu() {
    POINT p;
    GetCursorPos(&p);
    HMENU m = CreatePopupMenu();
    AppendMenu(m, busy ? MF_GRAYED : MF_STRING, 1, L"Refresh now");
    bool startup = opensAtLogin();
    AppendMenu(m, startup ? MF_CHECKED : MF_STRING, 2, L"Open at login");
    AppendMenu(m, soundOn() ? MF_CHECKED : MF_STRING, 5, L"Notification sound");
    AppendMenu(m, MF_STRING, 4, L"Test notification");
    AppendMenu(m, MF_SEPARATOR, 0, nullptr);
    AppendMenu(m, MF_STRING, 3, L"Quit Orbit");
    SetForegroundWindow(wnd);
    int selection = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, wnd, nullptr);
    DestroyMenu(m);
    PostMessage(wnd, WM_NULL, 0, 0);
    if (selection == 1)
        refresh();
    if (selection == 2) {
        auto err = setOpenAtLogin(!startup);
        if (err)
            MessageBox(wnd, L"Could not update login settings.", L"Orbit", MB_ICONWARNING);
    }
    if (selection == 5) {
        DWORD enabled = soundOn() ? 0 : 1;
        if (RegSetKeyValue(HKEY_CURRENT_USER, settingsKey, L"Sound", REG_DWORD, &enabled,
                           sizeof enabled))
            MessageBox(wnd, L"Could not save your sound preference.", L"Orbit", MB_ICONWARNING);
    }
    if (selection == 4 && !showToast(L"Orbit notifications",
                                     L"Reset and budget alerts will appear here.", L"test", false))
        MessageBox(wnd, L"Check the Windows notification settings for Orbit.", L"Orbit",
                   MB_ICONINFORMATION);
    if (selection == 3)
        DestroyWindow(wnd);
}
LRESULT CALLBACK handler(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (created && m == created) {
        theme();
        icon(true);
        return 0;
    }
    switch (m) {
    case WM_SETTINGCHANGE:
    case WM_DISPLAYCHANGE:
        if (ni.hWnd) {
            theme();
            icon();
            present();
        }
        return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_APMRESUMEAUTOMATIC)
            refresh();
        return TRUE;
    case WM_TIMER:
        if (w == 2)
            present(false);
        else if (w == 3) {
            if (!fastPoll(news, personal, time(nullptr)))
                KillTimer(wnd, 3);
            else if (time(nullptr) - lastAttempt >= 15)
                refresh(false);
        } else if (w == 1) {
            checkNews();
            if (time(nullptr) - lastAttempt >= 10)
                refresh(false);
        }
        return 0;
    case FeedReady:
        receive();
        scheduleChecks();
        present();
        return 0;
    case Done:
        busy = false;
        failed = incoming.left < 0;
        if (!failed) {
            if (!history.empty())
                checkPersonal({history.back().p, cycle, history.back().t, profile}, incoming);
            else
                checkPersonal({}, incoming);
            bool changed = history.empty() || cycle != incoming.reset || profile != incoming.key ||
                           history.back().p != incoming.left;
            dataNow = incoming;
            recordSample(dataNow);
            if (changed)
                historyFile(false);
        }
        if (leftNow() < 0)
            dataNow = {};
        save();
        icon();
        scheduleChecks();
        present();
        return 0;
    case WM_APP + 10:
        refresh();
        return 0;
    case WM_APP + 11:
        showToast(L"Budget reached", L"Task budget reached. Run OrbitCtl check for details.",
                  L"budget", false);
        return 0;
    case Tray:
        if (l == WM_LBUTTONUP || l == NIN_KEYSELECT) {
            if (IsWindowVisible(h))
                ShowWindow(h, SW_HIDE);
            else
                popup();
        }
        if (l == WM_RBUTTONUP)
            menu();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE)
            ShowWindow(h, SW_HIDE);
        return 0;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE)
            ShowWindow(h, SW_HIDE);
        if (w == VK_RETURN || w == VK_F5 || w == VK_SPACE)
            refresh();
        return 0;
    case WM_CLOSE:
        ShowWindow(h, SW_HIDE);
        return 0;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP: {
        bool hit = abs(int(short(LOWORD(l))) - px(323)) <= px(22) &&
                   abs(int(short(HIWORD(l))) - px(51)) <= px(22);
        bool link = short(LOWORD(l)) >= px(29) && short(LOWORD(l)) <= px(351) &&
                    short(HIWORD(l)) >= px(412) && short(HIWORD(l)) <= px(498);
        if (hit != hot || link != linkHot) {
            hot = hit;
            linkHot = link;
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h};
            TrackMouseEvent(&t);
            present(false, true);
        }
        if (hit || link)
            SetCursor(LoadCursor(nullptr, IDC_HAND));
        if (m == WM_MOUSEMOVE)
            return 0;
        if (m == WM_LBUTTONDOWN) {
            if (linkHot) {
                linkPressed = true;
                SetCapture(h);
                present(false, true);
            }
            if (hot) {
                SetCapture(h);
                pressed = true;
                present(false, true);
            }
            return 0;
        }
        if (linkPressed && linkHot)
            site();
        if (pressed && hot)
            refresh();
        ReleaseCapture();
        return 0;
    }
    case WM_MOUSELEAVE:
        linkHot = hot = false;
        present(false, true);
        return 0;
    case WM_CAPTURECHANGED:
        linkPressed = pressed = false;
        present(false, true);
        return 0;
    case WM_PAINT:
        ValidateRect(h, nullptr);
        return 0;
    case WM_SHOWWINDOW:
        if (!w)
            releaseSurface();
        break;
    case WM_DESTROY:
        releaseSurface();
        Shell_NotifyIcon(NIM_DELETE, &ni);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(h, m, w, l);
}
// Ask the interactive desktop to launch this same executable. A Shell.Application
// object created in the caller can still inherit the packaged host's context.
bool openFromDesktop(const wstring &path, const wchar_t *flag) {
    try {
        using winrt::check_hresult;
        using winrt::com_ptr;
        com_ptr<IShellWindows> windows;
        check_hresult(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
                                       IID_PPV_ARGS(windows.put())));
        VARIANT location{}, empty{};
        location.vt = VT_I4;
        location.lVal = CSIDL_DESKTOP;
        long hwnd = 0;
        com_ptr<IDispatch> desktop;
        check_hresult(windows->FindWindowSW(&location, &empty, SWC_DESKTOP, &hwnd,
                                            SWFO_NEEDDISPATCH, desktop.put()));
        if (!desktop)
            return false;
        com_ptr<IShellBrowser> browser;
        check_hresult(desktop.as<::IServiceProvider>()->QueryService(SID_STopLevelBrowser,
                                                                     IID_PPV_ARGS(browser.put())));
        com_ptr<IShellView> view;
        check_hresult(browser->QueryActiveShellView(view.put()));
        com_ptr<IDispatch> background;
        check_hresult(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(background.put())));
        com_ptr<IDispatch> app;
        check_hresult(background.as<IShellFolderViewDual>()->get_Application(app.put()));
        auto shell = app.as<IShellDispatch2>();
        BSTR target = SysAllocString(path.c_str());
        VARIANT args{};
        args.vt = VT_BSTR;
        args.bstrVal = SysAllocString(flag);
        HRESULT result = target && args.bstrVal
                             ? shell->ShellExecute(target, args, empty, empty, empty)
                             : E_OUTOFMEMORY;
        VariantClear(&args);
        SysFreeString(target);
        return result == S_OK;
    } catch (const winrt::hresult_error &) {
        return false;
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR args, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    GdiplusStartupInput input;
    ULONG_PTR token;
    if (GdiplusStartup(&token, &input, nullptr) != Ok)
        return 1;
    if (wstring(args) == L"--test") {
        winrt::init_apartment();
        const auto &cue = drop();
        int peak = 0;
        for (auto v : cue.samples)
            peak = max(peak, abs(int(v)));
        assert(peak > 2000 && peak < 6000 && cue.samples[0] == 0 &&
               cue.samples[sampleRate / 2 - 1] == 0);
        FILE *wav = nullptr;
        assert(!_wfopen_s(&wav, L"Orbit.wav", L"wb"));
        assert(fwrite(&cue, sizeof cue, 1, wav) == 1);
        fclose(wav);
        auto obj = JsonObject::Parse(
            LR"({"primary":null,"secondary":{"windowDurationMins":10080,"usedPercent":87,"resetsAt":0}})");
        assert(parse(obj).left == -1);
        obj.GetNamedObject(L"secondary")
            .Insert(L"resetsAt", JsonValue::CreateNumberValue(double(time(nullptr) + 3600)));
        dataNow = parse(obj);
        assert(leftNow() == 13);
        dataNow.reset = time(nullptr) + 603000;
        news.updated = time(nullptr);
        news.latest = {L"sample", false, time(nullptr)};
        dataNow.left = 74;
        scale = 2;
        Bitmap b(px(W), px(H));
        Graphics g(&b);
        paint(g);
        CLSID png{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
        assert(b.Save(L"preview.png", &png) == Ok);
        dark = false;
        dataNow.left = 13;
        paint(g);
        assert(b.Save(L"light.png", &png) == Ok);
        dark = true;
        Bitmap sheet(600, 164);
        Graphics draw(&sheet);
        draw.Clear(Color(0xff17181b));
        SolidBrush white(Color(0xfffafafa));
        draw.FillRectangle(&white, 300, 0, 300, 164);
        for (bool mode : {true, false}) {
            dark = mode;
            int y = 4;
            for (int n : {16, 20, 24, 32}) {
                int x = dark ? 5 : 305;
                for (int val : {-1, 0, 1, 13, 50, 99, 100}) {
                    dataNow.left = val;
                    Bitmap test(n, n, PixelFormat32bppPARGB);
                    drawTray(test, n);
                    draw.DrawImage(&test, x, y, n, n);
                    x += 42;
                }
                y += 40;
            }
        }
        assert(sheet.Save(L"icons.png", &png) == Ok);
        time_t now = time(nullptr);
        auto empty =
            decode(R"({"data":{"scheduled_reset":null,"latest_reset":null,"active_watch":null}})");
        Seen test{};
        assert(!test.decide(empty, now));
        bool invalid = false;
        try {
            decode("");
        } catch (...) {
            invalid = true;
        }
        assert(invalid);
        for (bool bank : {true, false}) {
            Seen track{};
            auto r = decode(
                R"({"data":{"latest_reset":null,"scheduled_reset":{"id":"1234567890123456789","status":"scheduled","reset_type":"banked","scheduled_for":"2030-01-02T03:04:05.000Z"},"active_watch":null}})");
            assert(r.plan.bank && r.plan.at == 1893553445);
            r.plan.bank = bank;
            r.latest = {L"historic", bank, now};
            assert(track.decide(r, now) == 2);
            assert(!track.decide(r, now));
            r.plan.at += 3600;
            assert(track.decide(r, now) == 2);
            r.plan.at = now - 20;
            assert(!track.decide(r, now));
            r.latest = r.plan;
            r.plan = {};
            assert(track.decide(r, now) == 1);
            auto pending = unreadKey(r, 0, 1, false, now);
            assert(pending == r.latest.key(false) &&
                   unreadKey(r, pending, 0, false, now) == pending);
            assert(!unreadKey(r, 0, 0, false, now));
            News scheduleTest{};
            scheduleTest.plan = {L"plan", bank, now + 600};
            Seen original = track, attempt = original;
            assert(attempt.decide(scheduleTest, now) == 2);
            assert(original.decide(scheduleTest, now) == 2);
            assert(!original.decide(scheduleTest, now));
            assert(unreadKey(scheduleTest, 0, 0, true, now) == scheduleTest.plan.key(true));
            assert(!unreadKey(scheduleTest, 0, 0, false, now));
            Seen restart = track;
            assert(!restart.decide(r, now));
            r.latest = {L"another", bank, now - 90000};
            assert(!track.decide(r, now));
            r.plan = {L"tbd", bank, 0};
            assert(track.decide(r, now) == 2);
        }
        Sample oldWeek{12, now + 518400, now, 1}, newWeek{99, now + 604800, now, 1};
        for (int delta : {-2, -1, 0, 1, 2}) {
            Sample shifted = newWeek;
            shifted.reset += delta;
            shifted.left--;
            normalizeWindow(newWeek, shifted);
            assert(shifted.reset == newWeek.reset && acceptReading(newWeek, shifted, {}));
            assert(!resetDetected(newWeek, shifted));
        }
        Sample different = newWeek;
        different.reset -= 300;
        normalizeWindow(newWeek, different);
        assert(!acceptReading(newWeek, different, {}));
        different = newWeek;
        different.key++;
        different.reset++;
        normalizeWindow(newWeek, different);
        assert(different.reset == newWeek.reset + 1);
        assert(resetDetected(oldWeek, newWeek));
        assert(!resetDetected({}, newWeek) && !resetDetected(newWeek, oldWeek));
        assert(!resetDetected(newWeek, newWeek) && !resetDetected(oldWeek, {}));
        Sample testWeek = newWeek;
        testWeek.key++;
        assert(!resetDetected(oldWeek, testWeek));
        testWeek = newWeek;
        testWeek.reset = oldWeek.reset;
        assert(!resetDetected(oldWeek, testWeek));
        testWeek = oldWeek;
        testWeek.reset = now - 1;
        assert(resetDetected(testWeek, newWeek));
        ResetAlert sent{newWeek.key, newWeek.reset, now, 1};
        assert(sent.matches(newWeek) && !sent.matches(oldWeek));
        News signal{};
        signal.latest = {L"test", false, now - 660};
        assert(fastPoll(signal, {}, now) && !fastPoll(signal, sent, now));
        assert(!fastPoll(signal, {}, now + 540));
        signal.latest.bank = true;
        assert(!fastPoll(signal, {}, now));
        signal.plan = {L"planned", false, now + 20};
        assert(fastPoll(signal, {}, now) && !fastPoll(signal, {}, now - 60));
        assert(sent.sameAnnouncement({L"test", false, now + 1200}) &&
               !sent.sameAnnouncement({L"test", true, now + 1200}));
        assert(acceptReading(oldWeek, newWeek, {}));
        assert(!acceptReading(newWeek, oldWeek, oldWeek));
        oldWeek.key = 2;
        assert(acceptReading(newWeek, oldWeek, {}));
        oldWeek.key = 1;
        oldWeek.reset = newWeek.reset;
        assert(!acceptReading(oldWeek, newWeek, {}));
        assert(acceptReading(oldWeek, newWeek, newWeek));
        dataNow = {55, now + 3600, now - 7200};
        recordSample(dataNow);
        dataNow.stamp = now;
        recordSample(dataNow);
        assert(!speed() && outlook() == L"No usage recorded yet");
        dataNow.stamp = now - 661;
        assert(leftNow() == -1 && outlook() == L"Waiting for fresh data");
        dataNow = {12, now + 86400, now - 3600};
        recordSample(dataNow);
        recordSample(dataNow);
        assert(history.size() == 1 && !speed());
        dataNow.stamp += 1800;
        dataNow.left = 11;
        recordSample(dataNow);
        dataNow.stamp += 1800;
        dataNow.left = 10;
        recordSample(dataNow);
        assert(speed() == 2 && outlook() == L"About 5 hr left");
        dataNow.reset = now + 7200;
        assert(outlook() == L"On track for reset");
        dataNow.reset = now + 86400;
        failed = true;
        assert(!speed());
        failed = false;
        dataNow.left = 0;
        recordSample(dataNow);
        assert(outlook() == L"Weekly limit reached");
        dataNow.left = 30;
        recordSample(dataNow);
        assert(history.size() == 1);
        dataNow.reset++;
        dataNow.left--;
        recordSample(dataNow);
        assert(history.size() == 1);
        dataNow.key++;
        dataNow.left--;
        recordSample(dataNow);
        assert(history.size() == 1);
        return 0;
    }
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    wchar_t path[32768];
    GetModuleFileName(nullptr, path, 32768);
    exe = path;
    if (wstring(args) != L"--desktop" && GetEnvironmentVariable(L"CODEX_THREAD_ID", nullptr, 0)) {
        if (openFromDesktop(exe, L"--desktop"))
            return 0;
        MessageBox(nullptr, L"Open OrbitLimit.exe from File Explorer to start Orbit outside Codex.",
                   L"Orbit", MB_ICONINFORMATION);
        return 4;
    }
    GetEnvironmentVariable(L"LOCALAPPDATA", path, 32768);
    folder = wstring(path) + L"\\OrbitLimit";
    CreateDirectory(folder.c_str(), nullptr);
    cli = wstring(path) + L"\\Programs\\OpenAI\\Codex\\bin\\codex.exe";
    wchar_t overridePath[32768];
    DWORD len = GetEnvironmentVariable(L"ORBIT_CODEX_EXE", overridePath, 32768);
    if (len > 0 && len < 32768)
        cli = overridePath;
    Handle lock{CreateMutex(nullptr, FALSE, L"Local\\OrbitLimitWeekly1")};
    if (GetLastError() == ERROR_ALREADY_EXISTS)
        return 0;
    // Import only Orbit's own state, once, without overwriting existing desktop files.
    const auto oldFolder =
        wstring(path) + L"\\Packages\\OpenAI.Codex_2p2nqsd0c76g0\\LocalCache\\Local\\OrbitLimit";
    if (GetFileAttributes((folder + L"\\status.json").c_str()) == INVALID_FILE_ATTRIBUTES) {
        for (auto file : {L"week.txt", L"events.bin", L"reset-alert.txt"}) {
            CopyFile((oldFolder + L"\\" + file).c_str(), (folder + L"\\" + file).c_str(), TRUE);
        }
    }
    WNDCLASS wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = handler;
    wc.lpszClassName = L"OrbitLimitWeekly";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.style = 0;
    RegisterClass(&wc);
    created = RegisterWindowMessage(L"TaskbarCreated");
    wnd =
        CreateWindowEx(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName,
                       L"Orbit · Codex", WS_POPUP, 0, 0, W, H, nullptr, nullptr, instance, nullptr);
    if (!wnd)
        return 3;

    ni.hWnd = wnd;
    ni.uID = 1;
    ni.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    ni.uCallbackMessage = Tray;
    registerToasts();
    initializeLogin();
    alertFile(true);
    historyFile(true);
    if (!history.empty() && cycle > time(nullptr)) {
        dataNow = {history.back().p, cycle, history.back().t, profile};
        failed = true;
    }
    theme();
    busy = true;
    icon(true);
    busy = false;
    refresh();
    SetTimer(wnd, 1, 300000, nullptr);
    MSG msg;
    while (GetMessage(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    GdiplusShutdown(token);
    return 0;
}
