# Setup

## How it works

- **Mac:** source code, git history, Claude Code, static reverse engineering, quick tests, and copies of results.
- **PC:** runs the game, hook, live debugging and GPU training. It holds a clone of the repo that only pulls and runs, and code is never edited there.
- **Workflow:** commit and push on the Mac, pull on the PC, run on the PC, read the results from the Mac.
- **Training loop:** stays entirely on the PC. The Mac sends commands and reads results, and is never part of the per-frame loop, because a network round trip on every game step would be far too slow.

## Hardware

| | Mac | PC |
|---|---|---|
| Model | MacBook Pro, Apple M3 | Windows 10 desktop |
| CPU | 8 cores (4 performance, 4 efficiency) | Ryzen 9 3900XT, 12 cores |
| GPU | 10-core integrated | RTX 5070 Ti, 16 GB |
| Memory | 8 GB shared | 32 GB |

## PC software status (2026-12-06)

| Item | Status |
|---|---|
| Git | Installed |
| Python | 3.12.3 default, plus 3.11 and 3.9 |
| Visual Studio 2022 with 32-bit C++ tools | Installed |
| PyTorch | Not installed for 3.12 or 3.11. 3.9 not checked |
| `cdb` debugger | Not found in the usual locations |
| Defender exclusion for game and repo | Not set. Add one only if Defender flags something |
| Free space on C: | 83 GB |
| Idle sleep | Reads as 4 hours (assumed from the raw value). Could interrupt long runs |

## Desktop helper

Runs programs on the PC's desktop from the Mac, and returns straight away so they keep running without SSH.

```
tools/pc/desktop sync
tools/pc/desktop build
tools/pc/desktop start --job NAME --exe PATH [--args "ARGS"] [--cwd PATH]
tools/pc/desktop status --job NAME
tools/pc/desktop logs --job NAME [--tail N]
tools/pc/desktop stop --job NAME
tools/pc/desktop screenshot --job NAME
tools/pc/desktop list
tools/pc/desktop uninstall
```

- It uses one scheduled task, `TouhouAI14_desktop`, not elevated. `uninstall` removes it. It's replaced at each start, and running jobs keep going.
- Each job has a folder, `runs/NAME/`, with `job.json` (command and commit), `status.json`, and `stdout.log` and `stderr.log`.
- Job states are `queued`, `starting`, `running`, `exited`, `stopped`, `failed` and `lost`. `lost` means the job and its runner both disappeared without recording a result.
- Screenshots capture only the job's window. If `PrintWindow` gives a blank image, it copies from the screen, but only when that window is in front, so nothing else can end up in the image.
- A hidden PowerShell window may flash briefly when a job starts. **Assumed**, not checked at the PC.

## Known limits of SSH

- SSH on Windows runs in session 0, which has no desktop. **Verified**, see the [log](../log.md).
- The game needs a desktop session, so it has to be launched through a helper that runs in the logged-in session. A scheduled task can do this.
- Someone has to be logged in on the PC for the game to launch. Rebooting means logging in again.
- Interactive debuggers are awkward. The plan is scripted `cdb` runs that write to a log. **Not tested yet.**
- Claude can only check on things during an open session. Runs must keep going and log to files on their own.

## Options rejected

| Option | Why not |
|---|---|
| Remote Desktop | Made for a person looking at a screen, not for Claude reading logs. Connecting or disconnecting can disrupt a running D3D game. Requires Windows Pro on the PC |
| Training on the Mac with Wine or a VM | 8 GB of shared memory is too little for many game copies, the game's x86 code would be translated, and the compatibility layer could change game behavior. Not benchmarked |
| Coding directly on the PC | Would have removed the helper, but the goal is to work from the Mac. Still the fallback if the helper proves unreliable |
| Website as the main interface | Claude needs logs and files it can read directly. A dashboard can be added later on top of those |
| Separate Windows account to limit access | Claude would have the same access if it ran on the PC anyway, and switching accounts could get in the way of running the game |
| Sharing the PC's GPU with a program on the Mac | Too slow, for the same reason as the training loop above |

## Folder layout on the PC

| Folder | Purpose |
|---|---|
| `Documents\GitHub\TouhouAI14` | Clone of this repo |
| `Desktop\Touhou Ai\Touhou 14 - Double-Dealing Character` | Working copy of the game, can be modified |
| `Desktop\Touhou Ai\TouhouAI14(backup)` | Clean backup, never modified |
