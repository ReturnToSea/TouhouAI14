# Log

Newest first.

## 2026-12-06

### First game launch

**Verified:**

- `th14.exe` runs through the helper in session 1.
- `PrintWindow` captured the window correctly (185x195). This was a normal dialog, so it says nothing yet about capturing the game's D3D window.
- The game stops at a startup dialog and waits for a click. It uses about 13 MB of memory at that point.
- `stop` closed it and left no `th14.exe` process. The exit code was 1, from the forced close.
- `th14.cfg` got a new modified time, but its contents are unchanged.

The dialog's labels show as `?????` on this PC, most likely because the system isn't using a Japanese locale. Details in [TH14 reverse engineering](notes/th14-re.md).

**Blocker:** the dialog has to get out of the way before the game can run unattended.

### Desktop helper built

Added `tools/pc/desktop` (Mac) and `tools/pc/desktop.ps1` (PC). Usage is in [Setup](notes/setup.md).

**Verified with hidden `ping` and PowerShell jobs, not the game:**

| Test | Result |
|---|---|
| Runs in the desktop session | Session 1 |
| Keeps running after the SSH command ends | Yes |
| Second job started while the first runs | Both kept running |
| Program that doesn't exist | State `failed`, with the error message |
| Exit code and output, with quotes in the arguments | Exit code 7 and correct output |
| Job and runner killed without warning | State `lost` |
| `stop` | State `stopped`, in 5 of 5 tries after the fix, with no processes left |

**Bugs found in testing and fixed:**

- `stop` could mark a job `lost`. It read the old state, and by the time it checked, both processes had exited, so it overwrote the correct final state. It now reads the state again first.
- Errors came back over SSH as XML from PowerShell. The Mac wrapper now prints them as plain text.
- The exit code of the last tool run, like `taskkill`, could be reported as the helper's own. The script now exits explicitly.

**Not tested yet:** the game itself, screenshots of it, a real network drop, and a locked screen.

### Notes site started

- Set up this site with MkDocs Material, published through GitHub Pages.
- Decided on rough notes for now, because the project will change a lot. Structure and formatting come later.
- The menu is built from the files, so a new note appears without any configuration.

### Desktop session test

- **Question:** can a command started over SSH reach the PC's real desktop? The game needs one, even when not rendering.
- **Method:** a temporary scheduled task with an interactive logon, started over SSH. It was removed after the test.
- **Verified:**
    - Plain SSH runs in session 0, with `UserInteractive` false.
    - The scheduled task ran in session 1, with `UserInteractive` true. It could see the 2560x1440 screen and was not elevated.
- **Not tested yet:** launching the game this way, debugging through it, and behavior when the PC is locked.
- The real helper is not built yet.

### Game files

- Copied the game to the Mac for static analysis, and made a clean backup on the PC.
- Copies verified by file count and SHA-256. Details in [TH14 reverse engineering](notes/th14-re.md).

### Mac and PC setup

- Connected the Mac to the PC over SSH on the local network, with key-only login.
- Tested commit, push and pull across both machines.
- Decisions and rejected options are in [Setup](notes/setup.md).
