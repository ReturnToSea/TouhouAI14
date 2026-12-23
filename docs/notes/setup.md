# Setup

## How it works

- **One PC:** source code, git history, Claude Code, static reverse engineering, running the game, the hook, and GPU training all happen on the same machine.
- Claude Code runs directly in the logged-in desktop session, so there's no remote-session workaround needed to launch the game or take screenshots.

**History:** this project started split across a Mac (code, git, Claude) and this PC (running the game), connected over SSH, because SSH lands in a session with no desktop and the game needs one. That split was dropped on 2026-12-16 in favor of coding on the PC directly. See the [log](../log/index.md).

## Hardware

| | PC |
|---|---|
| Model | Windows 10 desktop |
| CPU | Ryzen 9 3900XT, 12 cores |
| GPU | RTX 5070 Ti, 16 GB |
| Memory | 32 GB |

## Software status (2026-12-06, not rechecked since)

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

## Game copy changes

- **The working copy's `th14.exe` is marked "large address aware"** (2026-12-21), so it gets 4 GB
  of address space instead of 2 GB: four snapshots of a later stage need about 900 MB. Set with
  `tools\pc\large_address.bat "<path to th14.exe>" set`; run it without `set` to check (header
  characteristics 0x123 when set, 0x103 without). The clean backup doesn't have it, so a game copy
  made from the backup needs it set again.

## Desktop helper

`tools/pc/desktop.ps1` runs a game or tool as its own tracked job, so it keeps going and keeps logging even if the terminal that started it, or Claude Code itself, restarts. Each job gets a folder in `runs/NAME/` holding `job.json` (command and commit), `status.json`, and `stdout.log`/`stderr.log`.

Run from a PowerShell session, in the repo folder, using the call operator and single-quoted arguments (see [Hook design](hook.md#how-to-use-it) for why):

```
& tools\pc\desktop.ps1 -Action start -Job NAME -Exe PATH [-ArgLine 'ARGS'] [-Cwd PATH]
& tools\pc\desktop.ps1 -Action status -Job NAME
& tools\pc\desktop.ps1 -Action logs -Job NAME [-Tail N]
& tools\pc\desktop.ps1 -Action stop -Job NAME
& tools\pc\desktop.ps1 -Action screenshot -Job NAME
& tools\pc\desktop.ps1 -Action list
& tools\pc\desktop.ps1 -Action uninstall
```

- Internally it still starts the job through a scheduled task (`TouhouAI14_desktop`), which is what decouples the job from the launching session. `uninstall` removes that task; running jobs keep going.
- Job states are `queued`, `starting`, `running`, `exited`, `stopped`, `failed` and `lost`. `lost` means the job and its runner both disappeared without recording a result.
- Screenshots capture only the job's window. If `PrintWindow` gives a blank image, it copies from the screen, but only when that window is in front, so nothing else can end up in the image.
- **Verified directly, without the game:** start, status, logs and list all work when run this way, with no SSH and no second machine involved.

## Known limits

- Someone has to be logged in on the PC for the game to launch.
- Interactive debuggers are awkward. The plan is scripted `cdb` runs that write to a log. **Not tested yet.**
- Runs must keep going and log to files on their own, since Claude only checks on things during an open session.

## Folder layout

| Folder | Purpose |
|---|---|
| `Documents\GitHub\TouhouAI14` | This repo |
| `Desktop\Touhou Ai\Touhou 14 - Double-Dealing Character` | Working copy of the game, can be modified |
| `Desktop\Touhou Ai\TouhouAI14(backup)` | Clean backup, never modified |
| `game/` (in this repo, gitignored) | A local copy of the game files, kept for convenience alongside the Desktop copies |
