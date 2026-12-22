@echo off
rem Builds the launcher and hook DLL as 32-bit programs, into native\build\, or into native\<folder>\
rem when a folder name is given (for building while copies are running and hold build\ open).
setlocal

for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -property installationPath`) do set VS=%%i
if not defined VS (
    echo Visual Studio not found
    exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1

cd /d "%~dp0"
set OUT=build
if not "%~1"=="" set OUT=%~1
if not exist %OUT% mkdir %OUT%

set FLAGS=/nologo /W4 /O2 /MT /Fo%OUT%\ /Fd%OUT%\
rem Extra compiler options for test builds, e.g. set HOOK_DEFINES=-DLASER_TIMING -DLASER_CACHE=0
if defined HOOK_DEFINES set FLAGS=%FLAGS% %HOOK_DEFINES%

cl %FLAGS% launch.c /Fe%OUT%\launch.exe /link kernel32.lib
if errorlevel 1 exit /b 1

rem Records one game copy's sound (tools/train/view.py).
cl %FLAGS% game_audio.c /Fe%OUT%\game_audio.exe /link ole32.lib mmdevapi.lib
if errorlevel 1 exit /b 1

rem The networks get the same flags in the hook and in net_test, so the test checks the same code.
cl %FLAGS% /arch:AVX2 /fp:fast /c ai.c net.c observe.c episode.c audit.c
if errorlevel 1 exit /b 1

cl %FLAGS% /LD hook.c region.c video.c %OUT%\ai.obj %OUT%\net.obj %OUT%\observe.obj %OUT%\episode.obj %OUT%\audit.obj /Fe%OUT%\th14hook.dll /link kernel32.lib ole32.lib
if errorlevel 1 exit /b 1

cl %FLAGS% net_test.c %OUT%\net.obj /Fe%OUT%\net_test.exe
if errorlevel 1 exit /b 1

echo build ok
