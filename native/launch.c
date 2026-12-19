// Starts th14.exe suspended, loads the hook DLL into it, then lets it run.
// Waits for the game to exit, and returns its exit code.
//
//   launch.exe <th14.exe> <th14hook.dll> <log file> [mute] [nosound]
//
// mute: silences this game's audio session. nosound: gives this game no sound device, which
// snapshots need. Neither affects anything outside this one game process.
// See docs/notes/hook.md.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

#define INJECT_TIMEOUT_MS 15000

static int fail(const char *what)
{
    printf("launch: %s failed, error %lu\n", what, GetLastError());
    fflush(stdout);
    return 1;
}

static int inject(HANDLE process, const char *dll_path)
{
    SIZE_T size = strlen(dll_path) + 1;
    void *remote = VirtualAllocEx(process, NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        return fail("VirtualAllocEx");
    }
    if (!WriteProcessMemory(process, remote, dll_path, size, NULL)) {
        return fail("WriteProcessMemory");
    }

    // kernel32 loads at the same address in every process, so this address is valid in the game.
    FARPROC load_library = GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA");
    HANDLE thread = CreateRemoteThread(process, NULL, 0, (LPTHREAD_START_ROUTINE)load_library,
                                       remote, 0, NULL);
    if (!thread) {
        return fail("CreateRemoteThread");
    }
    if (WaitForSingleObject(thread, INJECT_TIMEOUT_MS) != WAIT_OBJECT_0) {
        printf("launch: loading the DLL timed out\n");
        fflush(stdout);
        CloseHandle(thread);
        return 1;
    }

    DWORD loaded = 0;
    GetExitCodeThread(thread, &loaded);
    CloseHandle(thread);
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    if (!loaded) {
        printf("launch: LoadLibrary returned null, so the DLL didn't load\n");
        fflush(stdout);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    int mute = 0, no_sound = 0, bad = argc < 4;
    for (int i = 4; i < argc; i++) {
        if (strcmp(argv[i], "mute") == 0) {
            mute = 1;
        } else if (strcmp(argv[i], "nosound") == 0) {
            no_sound = 1;
        } else {
            bad = 1;
        }
    }
    if (bad) {
        printf("usage: launch <th14.exe> <th14hook.dll> <log file> [mute] [nosound]\n");
        return 2;
    }

    char exe_path[MAX_PATH], dll_path[MAX_PATH], log_path[MAX_PATH], game_dir[MAX_PATH];
    char *file_part = NULL;
    // GetFullPathNameA returns the size it needs, not 0, when the path doesn't fit.
    DWORD n = GetFullPathNameA(argv[1], MAX_PATH, exe_path, &file_part);
    if (!n || n >= MAX_PATH || !file_part) {
        return fail("GetFullPathName for the game");
    }
    size_t dir_length = (size_t)(file_part - exe_path);
    memcpy(game_dir, exe_path, dir_length);
    game_dir[dir_length] = '\0';
    n = GetFullPathNameA(argv[2], MAX_PATH, dll_path, NULL);
    if (!n || n >= MAX_PATH) {
        return fail("GetFullPathName for the DLL");
    }
    n = GetFullPathNameA(argv[3], MAX_PATH, log_path, NULL);
    if (!n || n >= MAX_PATH) {
        return fail("GetFullPathName for the log");
    }

    // The game inherits this, which is how the DLL finds out where to log.
    SetEnvironmentVariableA("TOUHOU_HOOK_LOG", log_path);
    SetEnvironmentVariableA("TOUHOU_HOOK_MUTE", mute ? "1" : NULL);
    SetEnvironmentVariableA("TOUHOU_HOOK_NOSOUND", no_sound ? "1" : NULL);

    STARTUPINFOA startup = {sizeof(startup)};
    PROCESS_INFORMATION info = {0};
    if (!CreateProcessA(exe_path, NULL, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, game_dir,
                        &startup, &info)) {
        return fail("CreateProcess");
    }

    if (inject(info.hProcess, dll_path) != 0) {
        TerminateProcess(info.hProcess, 1);
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
        return 1;
    }

    ResumeThread(info.hThread);
    printf("launch: game running, pid %lu\n", info.dwProcessId);
    fflush(stdout);

    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(info.hProcess, &code);
    printf("launch: game exited, code %lu\n", code);
    fflush(stdout);
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    return (int)code;
}
