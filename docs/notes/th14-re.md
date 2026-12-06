# TH14 reverse engineering

No reverse engineering has been done yet. This is only what we know about the files so far.

## Files

| File | Size (bytes) | SHA-256 |
|---|---|---|
| `th14.exe` | 897,536 | `F08E885E28D2E0FC8C579E88034DD7DE8F2A648D8F08CE781CF08EADC9FFE353` |
| `th14.dat` | 90,776,747 | `57D84A5CBE82460931CCA26F090A0FDE7AEF180889CE5BFE8315851FC97B0233` |

- **Verified:** `th14.exe` is a 32-bit Windows program (`PE32`, Intel 80386), so any DLL injected into it must also be 32-bit.
- **Verified:** the Mac copy, PC copy and PC backup match by checksum for both files. The whole folder is 358 files and 524,590,314 bytes.

## Version

- **Assumed:** v1.00b, based on the patch files in the `thcrap` folder. This needs confirming, because addresses only apply to one exact build.

## Patches

- The game folder includes `thcrap`, a fan translation patcher, with launchers such as `th14 (thpatch-en).exe`.
- **Plan:** train on plain `th14.exe`, so the translation patch can't change what is in memory.

## Open questions

- Where are the input function, main loop, and player and bullet data?
- Does the game use x87 or SSE floating point?
- Can the frame limiter be removed, and rendering turned off?
- Can several copies run at once?
