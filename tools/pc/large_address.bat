@echo off
rem Sets (with "set") or shows the "large address aware" flag of a 32-bit exe, so it gets 4 GB of
rem address space on 64-bit Windows instead of 2 GB:  large_address.bat "<path to th14.exe>" [set]
rem Needed for whole-game snapshots (docs/log.md, 2026-12-21). Undo with editbin /LARGEADDRESSAWARE:NO.
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars32.bat" >nul
if "%2"=="set" editbin /nologo /LARGEADDRESSAWARE "%~1"
dumpbin /nologo /headers "%~1" | findstr /i /c:"large address" /c:"characteristics"
