@echo off
rem Builds the launcher and hook DLL as 32-bit programs, into native\build\.
setlocal

for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -property installationPath`) do set VS=%%i
if not defined VS (
    echo Visual Studio not found
    exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1

cd /d "%~dp0"
if not exist build mkdir build

set FLAGS=/nologo /W4 /O2 /MT /Fobuild\ /Fdbuild\

cl %FLAGS% launch.c /Febuild\launch.exe /link kernel32.lib
if errorlevel 1 exit /b 1

rem The networks get the same flags in the hook and in net_test, so the test checks the same code.
cl %FLAGS% /arch:AVX2 /fp:fast /c ai.c net.c observe.c episode.c
if errorlevel 1 exit /b 1

cl %FLAGS% /LD hook.c region.c build\ai.obj build\net.obj build\observe.obj build\episode.obj /Febuild\th14hook.dll /link kernel32.lib ole32.lib
if errorlevel 1 exit /b 1

cl %FLAGS% net_test.c build\net.obj /Febuild\net_test.exe
if errorlevel 1 exit /b 1

echo build ok
