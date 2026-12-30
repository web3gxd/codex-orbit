<p align="center">
  <img src="assets/orbit.svg" width="100%" alt="Orbit • Your Codex week, at a glance.">
</p>

<p align="center">
  <strong><a href="https://github.com/web3gxd/codex-orbit/releases/latest/download/Orbit-Windows-x64.zip">Download for Windows x64</a></strong>
  &nbsp; · &nbsp; <a href="#quick-start">Quick start</a>
  &nbsp; · &nbsp; <a href="docs/controls.md">Task budgets</a>
  &nbsp; · &nbsp; <a href="LICENSE">MIT</a>
</p>

Orbit puts your remaining weekly Codex allowance next to the clock. Hover for the exact percentage. Click to see when your limit resets and whether your current pace will last.

<p align="center">
  <img src="assets/dark.png" width="43%" alt="Orbit in dark mode with 74% left">
  &nbsp;
  <img src="assets/light.png" width="43%" alt="Orbit in light mode with 13% left">
</p>

## Quick start

1. Sign in to the Codex desktop app on Windows 11.
2. [Download Orbit](https://github.com/web3gxd/codex-orbit/releases/latest/download/Orbit-Windows-x64.zip), unzip it to a permanent folder and open **OrbitLimit.exe** in File Explorer.
3. Drag the ring from the hidden icons menu to your taskbar. Orbit starts quietly in the tray when you sign in. To turn this off, right-click the ring and uncheck **Open at login**.

Orbit normally checks every five minutes through the installed Codex CLI. Opening the panel refreshes usage if the last check started at least 10 seconds ago. Checks make no model calls. If your CLI lives elsewhere, set `ORBIT_CODEX_EXE` to the full path of `codex.exe` before starting Orbit.

If you start Orbit from a Codex thread, it asks File Explorer to launch the tray app independently. On the first desktop launch, Orbit can import its previous usage history and alert records from the Codex package. Check **Open at login** and **Notification sound** after switching to the desktop profile.

Around a scheduled or newly announced regular reset, Orbit checks your account every 30 seconds until it detects the reset or 20 minutes have passed since the reported time. Banked resets keep the normal polling interval.

## A little help with pacing

- **Daily budget** divides your balance by the time left until reset.
- **Forecast** uses your average spend after at least 30 minutes and two drops in the balance.
- **Reset alerts** distinguish announcements from [Codex Resets](https://codex-resets.com/) from a new weekly window on your own account. Orbit never redeems a banked reset.

Windows notifications play a soft half-second chime. Right-click the ring and choose **Test notification** to hear it. Uncheck **Notification sound** to keep the banners silent. A red dot marks unread reset news until you open the panel.

Want to stop a script at 15% remaining? [OrbitCtl](docs/controls.md) can supervise it or watch a chat’s token budget.

<details>
<summary>Privacy and local files</summary>

Orbit reads the signed-in account and weekly usage through the local Codex app server. It fetches public announcements from [Codex Resets](https://codex-resets.com/) separately, without sending account or chat data there.

State lives in `%LOCALAPPDATA%\OrbitLimit`, including a local profile hash, usage samples, alert IDs and task counters. Sound and startup preferences are stored under `HKCU\Software\OrbitLimit`. OrbitCtl reads token events from the selected local session. It does not copy chat messages into its status files.

</details>

<details>
<summary>Build and test</summary>

Use Visual Studio 2022 Build Tools with Desktop development with C++ and the Windows 11 SDK. From the repository root in PowerShell, run

```powershell
.\build.cmd
Start-Process .\build\OrbitLimit.exe -ArgumentList --test -Wait -PassThru
python tests/test_guard.py
```

The two executables are in `build\`. Python is only needed for the guard tests. The UI test writes sample renders in its working directory.

</details>

Independent project by [web3gxd](https://github.com/web3gxd). Unaffiliated with OpenAI.
