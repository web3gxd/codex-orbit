# OrbitCtl

Use PowerShell in the extracted folder. OrbitCtl uses `CODEX_THREAD_ID` from the current Codex session. Outside Codex, pass `--thread <uuid>` after the command. Keep OrbitLimit running for weekly checks and tray alerts.

```powershell
.\OrbitCtl.exe status
.\OrbitCtl.exe refresh
```

`refresh` requests an update. Check `checked_unix` in the next status response to confirm it arrived.

## Watch a chat

```powershell
Start-Process .\OrbitCtl.exe -WindowStyle Hidden -ArgumentList 'watch','--remaining','15','--output','5000'
.\OrbitCtl.exe check
.\OrbitCtl.exe cancel
```

Use one or more limits. The first one reached wins.

| Option | Stop signal |
| --- | --- |
| `--remaining 15` | Weekly allowance falls to 15% or less |
| `--output 5000` | This chat adds 5,000 output tokens, including reasoning |
| `--tokens 50000` | This chat adds 50,000 total tokens, including cached input |

Token counts start when the watcher starts. Orbit reads the selected chat’s local usage events, not API calls made by a separate script. Updates can lag. Weekly readings are normally five minutes apart.

**A watcher cannot interrupt a Desktop response.** Ask Codex to run `check` between steps and stop when it returns a nonzero exit code. Use one watcher per thread. Cancel it when you're done.

## Stop a local script

```powershell
$python = (Get-Command python.exe).Source
.\OrbitCtl.exe run --remaining 15 -- $python .\task.py
```

Use an absolute executable path. OrbitCtl starts the child in a Windows Job. At the limit, it writes `state=limit` to the JSON file at `ORBIT_GUARD_FILE` in the child’s environment. The child has two seconds to exit before OrbitCtl terminates the job.

**Only supervise work that is safe to interrupt.** Canceling a run, closing its controller, or losing required usage data can terminate the child and its descendants immediately. A weekly reading older than 11 minutes is considered stale.

`check` returns 0 while watching, 42 at a limit, 2 on error and 3 for other stopped states. A completed run returns the child’s exit code.

## Optional Codex skill

Copy the included `orbit-control` folder into `~/.codex/skills/` and put the directory containing OrbitCtl.exe on your user PATH. Start a new chat and ask “Use Orbit to stop between steps when I have 15% left.”
