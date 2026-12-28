#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <ctime>
#include <algorithm>
using namespace std;
namespace fs = std::filesystem;
using namespace winrt::Windows::Data::Json;
using I = long long;
wstring env(const wchar_t *name) {
    auto p = _wgetenv(name);
    return p ? p : L"";
}
fs::path home = fs::path(env(L"LOCALAPPDATA")) / L"OrbitLimit", file;
string readFile(fs::path p) {
    ifstream f(p, ios::binary);
    return string(istreambuf_iterator<char>(f), {});
}
JsonObject parse(const string &s) { return JsonObject::Parse(winrt::to_hstring(s)); }
struct Counter {
    fs::path path;
    I bytes = -1, total = -1, out = -1, cached = -1;
    void find(wstring id) {
        fs::path root = env(L"CODEX_HOME");
        if (root.empty())
            root = fs::path(env(L"USERPROFILE")) / L".codex";
        auto suffix = id + L".jsonl";
        for (auto &e : fs::recursive_directory_iterator(
                 root / L"sessions", fs::directory_options::skip_permission_denied)) {
            auto name = e.path().filename().wstring();
            if (name.size() >= suffix.size() &&
                name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
                path = e.path();
                return;
            }
        }
        throw "session_not_found";
    }
    void update() {
        if (path.empty())
            return;
        ifstream f(path, ios::binary | ios::ate);
        I end = f.tellg();
        if (end < 0 || end < bytes)
            throw "session_unavailable";
        if (end == bytes)
            return;
        I start = bytes < 0 ? max(0LL, end - 4194304) : bytes;
        f.seekg(start);
        string line;
        if (start > 0 && bytes < 0)
            getline(f, line);
        while (getline(f, line)) {
            if (f.eof())
                break;
            bytes = f.tellg();
            if (line.find("\"token_count\"") > 180 || line.find("\"event_msg\"") > 120)
                continue;
            try {
                auto obj = parse(line);
                if (obj.GetNamedString(L"type") != L"event_msg")
                    continue;
                auto p = obj.GetNamedObject(L"payload");
                if (p.GetNamedString(L"type") != L"token_count" ||
                    p.GetNamedValue(L"info").ValueType() == JsonValueType::Null)
                    continue;
                auto t = p.GetNamedObject(L"info").GetNamedObject(L"total_token_usage");
                I n = I(t.GetNamedNumber(L"total_tokens")),
                  o = I(t.GetNamedNumber(L"output_tokens")),
                  c = I(t.GetNamedNumber(L"cached_input_tokens", 0.));
                if (n < total || o < out || n < 0 || o < 0 || c < 0)
                    throw "counter_reset";
                total = n;
                out = o;
                cached = c;
            } catch (winrt::hresult_error &) {
                throw "unknown_usage_format";
            }
        }
        if (total < 0)
            throw "no_token_sample";
    }
};
struct Weekly {
    int left = -1;
    I at = 0, reset = 0;
    bool valid = false;
    void update() {
        valid = false;
        try {
            auto j = parse(readFile(home / L"status.json"));
            at = I(j.GetNamedNumber(L"checked_unix"));
            reset = I(j.GetNamedNumber(L"reset_unix"));
            left = int(j.GetNamedNumber(L"weekly_remaining_pct"));
            I now = time(nullptr);
            valid = j.GetNamedBoolean(L"ok") && at <= now + 10 && now - at <= 660 && reset > now &&
                    left >= 0 && left <= 100;
        } catch (...) {
        }
    }
};
wstring quote(wstring s) {
    wstring q = L"\"";
    int n = 0;
    for (auto ch : s) {
        if (ch == L'\\') {
            ++n;
            continue;
        }
        q.append(ch == L'"' ? 2 * n + 1 : n, L'\\');
        n = 0;
        q += ch;
    }
    return q + wstring(2 * n, L'\\') + L"\"";
}
struct Job {
    HANDLE job = nullptr, child = nullptr;
    void launch(int argc, wchar_t **argv, int offset) {
        job = CreateJobObject(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
        lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job ||
            !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim))
            throw "job_error";
        wstring line;
        for (int i = offset; i < argc; i++) {
            if (i > offset)
                line += L' ';
            line += quote(argv[i]);
        }
        if (!fs::path(argv[offset]).is_absolute())
            throw "use_absolute_exe_path";
        STARTUPINFO si{sizeof si};
        PROCESS_INFORMATION pi{};
        if (!CreateProcess(argv[offset], line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED,
                           nullptr, nullptr, &si, &pi))
            throw "launch_failed";
        child = pi.hProcess;
        if (!AssignProcessToJobObject(job, child) || ResumeThread(pi.hThread) == DWORD(-1)) {
            TerminateProcess(child, 126);
            CloseHandle(pi.hThread);
            throw "job_failed";
        }
        CloseHandle(pi.hThread);
    }
    ~Job() {
        if (job)
            CloseHandle(job);
        if (child)
            CloseHandle(child);
    }
};
void publish(string state) {
    auto temp = file;
    temp += L".tmp";
    {
        ofstream f(temp, ios::binary);
        f << state << "\n";
        f.close();
        if (!f)
            throw "state_write_failed";
    }
    for (int i = 0; i < 5; i++) {
        if (MoveFileEx(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING))
            return;
        Sleep(30);
    }
    throw "state_replace_failed";
}
int mainCtl(int argc, wchar_t **argv) {
    wstring mode = argc > 1 ? argv[1] : L"status", id = env(L"CODEX_THREAD_ID");
    I tokens = 0, output = 0, floor = -1;
    int cmd = argc;
    for (int i = 2; i < argc; i++) {
        wstring k = argv[i];
        if (k == L"--") {
            cmd = i + 1;
            break;
        }
        if (++i >= argc)
            throw "missing_value";
        wstring value = argv[i];
        if (k == L"--thread") {
            id = value;
            continue;
        }
        if (value.empty() || value.find_first_not_of(L"0123456789") != wstring::npos)
            throw "invalid_number";
        I n = stoll(value);
        if (k == L"--remaining" && n <= 100)
            floor = n;
        else if (k == L"--tokens" && n > 0)
            tokens = n;
        else if (k == L"--output" && n > 0)
            output = n;
        else
            throw "bad_option_or_threshold";
    }
    if (id.size() != 36 || id.find_first_not_of(L"0123456789ABCDEFabcdef-") != wstring::npos)
        throw "thread_id_required";
    transform(id.begin(), id.end(), id.begin(), [](wchar_t c) { return towlower(c); });
    fs::create_directories(home);
    file = home / (L"guard-" + id + L".json");
    wstring name = L"Local\\OrbitGuard-" + id;
    HWND tray = FindWindow(L"OrbitLimitWeekly", nullptr);
    if (mode == L"refresh") {
        if (!tray || !PostMessage(tray, WM_APP + 10, 0, 0))
            throw "tray_not_running";
        cout << "{\"requested\":true}\n";
        return 0;
    }
    Weekly weekly;
    Counter counter;
    if (mode == L"status") {
        weekly.update();
        try {
            counter.find(id);
            counter.update();
        } catch (...) {
            counter.total = -1;
        }
        cout << "{\"weekly_remaining_pct\":" << (weekly.valid ? to_string(weekly.left) : "null")
             << ",\"checked_unix\":" << weekly.at << ",\"reset_unix\":" << weekly.reset
             << ",\"thread_total\":" << (counter.total < 0 ? "null" : to_string(counter.total))
             << ",\"thread_output\":" << (counter.total < 0 ? "null" : to_string(counter.out))
             << ",\"cached_input\":" << (counter.total < 0 ? "null" : to_string(counter.cached))
             << "}\n";
        return 0;
    }
    if (mode == L"cancel" || mode == L"check") {
        HANDLE signal = OpenEvent(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, name.c_str());
        if (mode == L"cancel") {
            if (!signal || !SetEvent(signal))
                throw "not_running";
            cout << "{\"cancel_requested\":true}\n";
            return 0;
        }
        auto s = readFile(file);
        if (s.empty())
            throw "no_guard";
        auto j = parse(s);
        auto status = j.GetNamedString(L"state");
        if (status == L"watching" && (!signal || WaitForSingleObject(signal, 0) != WAIT_TIMEOUT))
            throw "guard_inactive";
        cout << s;
        return status == L"watching" ? 0 : status == L"limit" ? 42 : 3;
    }
    bool run = mode == L"run";
    if ((!run && mode != L"watch") || (run != (cmd < argc)) || (!tokens && !output && floor < 0))
        throw "usage_watch_or_run_with_threshold";
    HANDLE signal = CreateEvent(nullptr, TRUE, FALSE, name.c_str());
    if (!signal || GetLastError() == ERROR_ALREADY_EXISTS)
        throw "guard_exists";
    if (tokens || output) {
        counter.find(id);
        counter.update();
    }
    I base = counter.total, baseOut = counter.out, start = time(nullptr);
    Job task;
    I lastTotal = -2, lastAt = -1;
    int lastValid = -1;
    SetEnvironmentVariable(L"ORBIT_GUARD_FILE", file.c_str());
    auto report = [&](string status, string reason) {
        ostringstream s;
        s << "{\"state\":\"" << status << "\",\"reason\":\"" << reason
          << "\",\"started_unix\":" << start << ",\"updated_unix\":" << time(nullptr)
          << ",\"run\":" << (run ? "true" : "false")
          << ",\"remaining_floor\":" << (floor < 0 ? "null" : to_string(floor))
          << ",\"weekly_remaining_pct\":" << (weekly.valid ? to_string(weekly.left) : "null")
          << ",\"token_limit\":" << tokens
          << ",\"tokens_used\":" << (tokens ? to_string(counter.total - base) : "null")
          << ",\"output_limit\":" << output
          << ",\"output_used\":" << (output ? to_string(counter.out - baseOut) : "null") << "}";
        publish(s.str());
        if (status != "watching")
            cout << s.str() << endl;
    };
    try {
        for (;;) {
            weekly.update();
            counter.update();
            const char *reason = tokens && counter.total - base >= tokens             ? "tokens"
                                 : output && counter.out - baseOut >= output          ? "output"
                                 : floor >= 0 && weekly.valid && weekly.left <= floor ? "weekly"
                                                                                      : nullptr;
            if (reason) {
                report("limit", reason);
                if (tray &&
                    home == fs::path(env(L"USERPROFILE")) / L"AppData" / L"Local" / L"OrbitLimit")
                    PostMessage(tray, WM_APP + 11, 0, 0);
                if (task.child && WaitForSingleObject(task.child, 2000) == WAIT_TIMEOUT)
                    TerminateJobObject(task.job, 42);
                return 42;
            }
            if (floor >= 0 && !weekly.valid)
                throw "weekly_data_unavailable";
            if (lastTotal != counter.total || lastAt != weekly.at ||
                lastValid != int(weekly.valid)) {
                report("watching", "ok");
                lastTotal = counter.total;
                lastAt = weekly.at;
                lastValid = weekly.valid;
            }
            if (run && !task.child)
                task.launch(argc, argv, cmd);
            HANDLE handles[] = {signal, task.child};
            DWORD result = WaitForMultipleObjects(run ? 2 : 1, handles, FALSE, run ? 1000 : 3000);
            if (result == WAIT_OBJECT_0) {
                report("cancelled", "user");
                return 3;
            }
            if (result == WAIT_OBJECT_0 + 1) {
                DWORD code = 1;
                GetExitCodeProcess(task.child, &code);
                report("finished", code ? "child_error" : "ok");
                return int(code);
            }
            if (result != WAIT_TIMEOUT)
                throw "wait_failed";
        }
    } catch (const char *err) {
        report("error", err);
        return 2;
    }
}
int wmain(int argc, wchar_t **argv) {
    try {
        winrt::init_apartment();
        return mainCtl(argc, argv);
    } catch (const char *err) {
        cout << "{\"error\":\"" << err << "\"}\n";
    } catch (...) {
        cout << "{\"error\":\"invalid_input_or_io\"}\n";
    }
    return 2;
}
