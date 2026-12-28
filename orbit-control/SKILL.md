---
name: orbit-control
description: Use Orbit on Windows to check Codex weekly usage, monitor the current chat's token budget or stop a user-selected local task at a requested threshold.
---

Resolve OrbitCtl.exe with Get-Command. Use the current CODEX_THREAD_ID. Only start a watcher if the user requests it. Never invent a threshold.

Run `OrbitCtl.exe status` for current usage. A null value means unavailable. Use `OrbitCtl.exe refresh` to request fresh data from OrbitLimit and verify that checked_unix advances.

For background monitoring, run `Start-Process OrbitCtl.exe -WindowStyle Hidden -ArgumentList 'watch','--remaining','15'` with the requested threshold. Use --output for new output tokens or --tokens for all new tokens including cached input. Token counters cover only the selected chat. Weekly percentage is a separate measure.

Verify startup with `OrbitCtl.exe check`. Check again before each substantial step and after long operations. Stop work on a nonzero result and report the reason. Alerts cannot interrupt an in-progress Desktop response. Counts may lag. Cancel only your own active watch with `OrbitCtl.exe cancel` when the requested task ends.

Only for explicitly requested, interruptible scripts, use `OrbitCtl.exe run --remaining 15 -- <absolute-exe> <args>` with the requested floor. At the threshold the child gets two seconds to exit before forced termination. Cancellation or data errors can end the process tree immediately.
