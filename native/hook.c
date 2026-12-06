// The DLL loaded into th14.exe. See docs/notes/hook.md.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static HANDLE g_log = INVALID_HANDLE_VALUE;

static void log_line(const char *format, ...)
{
    if (g_log == INVALID_HANDLE_VALUE) {
        return;
    }
    char line[512];
    va_list args;
    va_start(args, format);
    int length = _vsnprintf(line, sizeof(line) - 2, format, args);
    va_end(args);
    if (length < 0) {
        length = sizeof(line) - 2;
    }
    line[length++] = '\n';
    DWORD written;
    // Written through immediately, so the last line survives a crash.
    WriteFile(g_log, line, (DWORD)length, &written, NULL);
    FlushFileBuffers(g_log);
}

static void open_log(void)
{
    char path[MAX_PATH];
    if (GetEnvironmentVariableA("TOUHOU_HOOK_LOG", path, MAX_PATH)) {
        g_log = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    }
}

// Patch points we rely on. If any of these differ, this isn't the game version we mapped,
// so nothing gets changed.
typedef struct {
    const char *name;
    DWORD address;
    const unsigned char *bytes;
    size_t size;
} Expected;

static const unsigned char INPUT_START[] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x04, 0x01, 0x00, 0x00};

// A call to the input function: E8, then the distance from the next instruction.
static const unsigned char INPUT_CALL[] = {0xE8, 0x03, 0xD4, 0xFB, 0xFF};

static const Expected EXPECTED[] = {
    {"input function", 0x401CD0, INPUT_START, sizeof(INPUT_START)},
    {"input call", 0x4448C8, INPUT_CALL, sizeof(INPUT_CALL)},
};

static int check_game(void)
{
    HMODULE base = GetModuleHandleA(NULL);
    if ((DWORD)base != 0x400000) {
        log_line("check failed: game loaded at %p, expected 0x400000", base);
        return 0;
    }
    for (size_t i = 0; i < sizeof(EXPECTED) / sizeof(EXPECTED[0]); i++) {
        const Expected *e = &EXPECTED[i];
        if (memcmp((void *)e->address, e->bytes, e->size) != 0) {
            log_line("check failed: unexpected bytes at %08lx (%s)", e->address, e->name);
            return 0;
        }
    }
    return 1;
}

static HANDLE WINAPI hook_create_mutex(LPSECURITY_ATTRIBUTES attributes, BOOL owner, LPCSTR name)
{
    // An unnamed mutex can't collide, so every copy believes it's the only one.
    log_line("CreateMutexA(\"%s\") replaced with an unnamed mutex", name ? name : "(null)");
    HANDLE mutex = CreateMutexA(attributes, owner, NULL);
    SetLastError(0);
    return mutex;
}

static int patch_import(const char *dll_name, const char *function_name, void *replacement)
{
    BYTE *base = (BYTE *)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    IMAGE_IMPORT_DESCRIPTOR *import = (IMAGE_IMPORT_DESCRIPTOR *)(base + directory.VirtualAddress);

    for (; import->Name; import++) {
        if (_stricmp((char *)(base + import->Name), dll_name) != 0) {
            continue;
        }
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(base + import->OriginalFirstThunk);
        IMAGE_THUNK_DATA *slots = (IMAGE_THUNK_DATA *)(base + import->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) {
                continue;
            }
            IMAGE_IMPORT_BY_NAME *entry = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
            if (strcmp((char *)entry->Name, function_name) == 0) {
                DWORD old;
                if (!VirtualProtect(&slots->u1.Function, sizeof(void *), PAGE_READWRITE, &old)) {
                    return 0;
                }
                slots->u1.Function = (DWORD)replacement;
                VirtualProtect(&slots->u1.Function, sizeof(void *), old, &old);
                return 1;
            }
        }
    }
    return 0;
}

static void install(void)
{
    open_log();
    log_line("hook loaded, pid %lu", GetCurrentProcessId());

    if (!check_game()) {
        log_line("this isn't the expected game version, so nothing was changed");
        return;
    }
    log_line("game checks passed");

    if (patch_import("KERNEL32.dll", "CreateMutexA", hook_create_mutex)) {
        log_line("CreateMutexA import replaced");
    } else {
        log_line("CreateMutexA import NOT found, so only one copy can run");
    }
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        install();
    }
    return TRUE;
}
