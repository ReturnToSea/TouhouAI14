# TH14 reverse engineering

The game has been decompiled. What we've identified so far is in the [memory and code map](th14-map.md).

## How to regenerate the dump

Run on the PC, from any folder, with a copy of `th14.exe` and an empty `proj` folder in the output folder:

```
analyzeHeadless <out>\proj th14re -import <out>\th14.exe -scriptPath <repo>\tools\ghidra -postScript th14_dump.java <out> -deleteProject
```

It writes `functions.csv`, `decomp_all.c`, `asm_all.txt`, `globals.csv` and `strings.csv`. These contain game code, so they must not be committed.

## Files

| File | Size (bytes) | SHA-256 |
|---|---|---|
| `th14.exe` | 897,536 | `F08E885E28D2E0FC8C579E88034DD7DE8F2A648D8F08CE781CF08EADC9FFE353` |
| `th14.dat` | 90,776,747 | `57D84A5CBE82460931CCA26F090A0FDE7AEF180889CE5BFE8315851FC97B0233` |

- **Verified:** `th14.exe` is a 32-bit Windows program (`PE32`, Intel 80386), so any DLL injected into it must also be 32-bit.
- **Verified:** the Mac copy, PC copy and PC backup match by checksum for both files. The whole folder is 358 files and 524,590,314 bytes.

## Version

- **Verified:** v1.00b. `th14.exe` contains the text `Double Dealing Character. ver 1.00b`. Addresses found will only apply to this exact build.

## Floating point

Instruction counts from a linear disassembly of `th14.exe` (`llvm-objdump`, 222,065 instructions). Linear disassembly can misread data as code, so these are approximate.

| Type | Count | Examples |
|---|---|---|
| SSE | 18,823 | `movss` 8,925, `mulss` 1,944, `addss` 1,892, `comiss` 1,440 |
| x87 | 1,061 | `fldl` 197, `fstps` 177, `fstpl` 132, `flds` 124, `fsincos` 22, `fldt` 20 |

- **Verified:** the game mostly uses SSE, about 95% of these floating point instructions.
- **Verified:** x87 is still present, including `fsincos`.
- **Verified by reading the code:** gameplay math uses some x87. `0x4144a0` turns an angle and speed into X and Y with `fsincos`, and small helpers like it appear across the game, including near the bullet code.
- **Assumed:** much of the remaining x87 is compiler calling convention and C runtime code, because 32-bit functions return floats on the x87 stack.
- Training on the real game makes this irrelevant to accuracy. It would only matter if a simulator ever came back, since exact results would need those same x87 instructions.

## Startup dialog

`th14.exe` opens this dialog before the game starts. The labels come from thcrap's translation files (`base_tsa/th14/dialog_203.js` and `lang_en/stringdefs.js`), matched to the on-screen layout by position.

| Control | Meaning | Current state |
|---|---|---|
| Radio buttons | Resolution: 640x480, 960x720 or 1280x960 | 1280x960 |
| First checkbox | Play in full screen | Off, so windowed |
| Second checkbox | Always ask, meaning show this dialog on launch | On |
| Button | Start the game | |

- **Verified:** turning off "Always ask" skips the dialog on later launches, but only after the game exits normally. It's stored in byte `0x39` of `th14.cfg` (1 = ask, 0 = don't ask).
- It's now off on the PC. To bring the dialog back, set that byte to 1. **Not tested.**
- Text in this dialog shows as `?????` on a non-Japanese locale. This is the likely cause, but it hasn't been confirmed.

## Config and log

- The game keeps its settings in `%APPDATA%\ShanghaiAlice\th14\`, not in the game folder. The folder also holds `th14.cfg`, `log.txt`, `scoreth14.dat` and `replay\`. So changing settings affects any normal play on the PC, and the backup folder doesn't cover them.
- `th14.cfg` is 92 bytes of binary. Byte `0x39` is "Always ask". Which byte controls windowed mode is **unknown**. `custom.exe` is the game's own settings tool.
- The game saves `th14.cfg` on a normal exit, not when force-closed. **Verified.**
- `log.txt` is Shift-JIS. The existing log, from an earlier run at an unknown time, says:
    - The config wasn't found and was initialized.
    - No gamepad was found.
    - The refresh rate isn't 60 Hz.
    - It started at 1280x960.
    - `D3DFMT_A8R8G8B8` isn't supported, so it ran in reduced color mode.
    - DirectInput and DirectSound initialized normally.
- **Unknown:** whether the refresh rate warning affects game speed, or whether the color mode message still applies on the current GPU.

## Patches

- The game folder includes `thcrap`, a fan translation patcher, with launchers such as `th14 (thpatch-en).exe`.
- **Plan:** train on plain `th14.exe`, so the translation patch can't change what is in memory.

## Open questions

- Can the frame limiter be removed, and rendering turned off?
- Can several copies run at once?
