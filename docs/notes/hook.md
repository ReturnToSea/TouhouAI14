# Hook design

**Status: steps 2.1 to 2.3 are built and tested.** Results are in the [log](../log.md). Steps are listed in the [Plan](plan.md).

## How to use it

```
tools/pc/desktop sync
tools/pc/desktop build
tools/pc/desktop start --job NAME --exe <repo>\native\build\launch.exe --cwd <repo> --args "\"<game>\th14.exe\" \"<repo>\native\build\th14hook.dll\" \"<repo>\runs\NAME\hook.log\""
tools/pc/desktop logs --job NAME
```

The launcher's output gives the game's process ID. Pass that to the control script, run through the helper:

```
python tools\pc\th14_control.py --pid PID ping
python tools\pc\th14_control.py --pid PID run "tap z; wait 90; tap down; tap down; wait 30; tap z; wait 120; tap z; wait 90; tap z"
```

That second command is the script for starting Lunatic Reimu A from the rank screen's default of Normal, after one `tap z` at the title.

## What we checked first

- `th14.exe` has a fixed load address (`0x400000`, no ASLR), so addresses are the same every run. **Verified from the file.**
- The input function `0x401cd0` is called from exactly one place in normal play, `0x4448c8`. **Verified from the disassembly.**
- Its first bytes are `55 8b ec 81 ec 04 01 00 00`, with room for a 5-byte jump. **Verified from the file.**
- Visual Studio 2022 is on the PC, with the 32-bit compiler (MSVC 14.37) and Windows SDK 10.0.22621. CMake isn't, and we don't need it. **Verified on the PC.**
- `CreateMutexA` is called indirectly, through the import table, so it can be replaced there. **Verified:** two copies ran at once.

## Files

| File | Purpose |
|---|---|
| `native/launch.c` | Starts the game suspended and loads the DLL |
| `native/hook.c` | The DLL |
| `native/shared.h` | The layout of memory shared with Python |
| `native/build.bat` | Builds both, using the 32-bit compiler |
| `tools/pc/th14_control.py` | The Python side |

Build output goes in `native/build/`, which git ignores. Everything is plain C, and nothing is added to the game folder.

## Step 2.1: launch and inject

1. `launch.exe` starts `th14.exe` with `CREATE_SUSPENDED`, from the game folder.
2. It loads the DLL using `CreateRemoteThread` and `LoadLibraryA`.
3. The DLL checks that the bytes at every patch point are what we expect. **If they aren't, it logs the problem and changes nothing,** so a different game version can't get patched by mistake.
4. The DLL replaces `CreateMutexA`, so that two copies can run at once.
5. The launcher resumes the game.

The launcher runs through the desktop helper, since the game needs a desktop.

**Test:**

- The game runs normally, and the log shows the DLL loaded with its checks passing.
- Two copies run at once.
- Closing the game cleanly works, and launching normally without the hook still works.

## Step 2.2: command channel

**A block of shared memory for each game copy, using a fixed binary layout.** A named pipe would be simpler at first, but later steps need to pass state every frame at high speed, and building this once saves replacing it.

- Each copy gets a block named `Local\TouhouAI14_<id>`.
- The block holds a version number, a frame counter, a command slot, and later, the game state.
- The DLL checks for commands once per frame, on the game's main thread, so reading and writing game data is safe.

**Limit:** `Local\` names are per session, so Python has to run on the desktop too, through the helper. It can't run directly over SSH. That's fine, since it writes its results to files that Claude can read.

**Test:** Python reads a frame counter that rises at about 60 per second, and sends a ping that comes back. The game's speed doesn't change.

## Step 2.3: inputs

**Change the one call at `0x4448c8` to call our function instead of `0x401cd0`.** Our function:

- **In normal mode,** calls the original function, so the keyboard works as usual.
- **In AI mode,** skips the keyboard, and sets the input the same way the original does: it moves current input to previous, writes the new value to `0x4d6878`, and calls the same helper, `0x407540`, so that held and newly pressed keys keep working.

This keeps the rest of the game unchanged, so game input and replay recording should still work as normal.

**Test, with no one at the PC:**

1. Send timed key presses to go from the title screen to a Lunatic Reimu A game. Confirm with memory and a screenshot.
2. Hold each direction. Confirm that the player moves the right way, and that focus slows it down.
3. Check that the game accepts input while it doesn't have window focus. **Verified:** a copy with no focus ran at 60 frames per second and followed inputs.
4. Switch back to normal mode, and confirm that the keyboard works. **Not tested yet,** because it needs someone at the PC.

## Safety

- **The game's files aren't changed.** Patches only exist in the memory of that one running copy.
- **Saved data:** the game keeps scores and settings in `%APPDATA%\ShanghaiAlice\th14\`. Automated play can change them. The user is fine with this, since these saves don't matter for the project.
- **Defender** may flag the launcher, because it injects code. If it does, we'd add an exclusion for those folders.
- **Crashes:** hook bugs will crash the game. The log gets flushed on every line, so we can see what happened last. If that isn't enough, we'd install `cdb`.

## Not in these steps

Test cheats, reading state inside the game, frame stepping, removing the frame limit, restarts and many copies at speed. Each gets its own design once these work.
