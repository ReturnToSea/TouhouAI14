// The DLL loaded into th14.exe. See docs/notes/hook.md.

#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "shared.h"

// Game addresses, for th14.exe v1.00b. See docs/notes/th14-map.md.
#define ADDR_INPUT_FUNCTION 0x401CD0
#define ADDR_INPUT_CALL 0x4448C8
#define ADDR_INPUT_CURRENT 0x4D6878
#define ADDR_INPUT_PREVIOUS 0x4D687C
#define ADDR_INPUT_UPDATE 0x407540

#define ADDR_DIFFICULTY 0x4F5834
#define ADDR_CHARACTER 0x4F5828
#define ADDR_SHOT 0x4F582C
#define ADDR_STAGE 0x4F58A4
#define ADDR_LIVES 0x4F5864
#define ADDR_PLAYER_PTR 0x4DB67C
#define ADDR_BULLET_MANAGER_PTR 0x4DB530
#define PLAYER_STATE 0x684
#define ADDR_PLAYER_HIT 0x44F7A0
#define BULLET_MANAGER_COUNT 0x5C

// The main loop's three frame functions, and the calls to them.
#define ADDR_FRAME_UNLIMITED 0x46A360
#define ADDR_FRAME_VARIANT 0x46A950
#define ADDR_FRAME_TIMED 0x46A720
#define ADDR_CALL_FRAME_UNLIMITED 0x469A27
#define ADDR_CALL_FRAME_VARIANT 0x469A45
#define ADDR_CALL_FRAME_TIMED 0x469A51

// Used by the frame functions.
#define ADDR_D3D_DEVICE_PTR 0x4D8F68
#define ADDR_UPDATE_CHAIN_PTR 0x4DB51C
#define ADDR_ANM_MANAGER_PTR 0x4F56CC
#define ADDR_RENDER_STATE_PTR 0x4D9640
#define ADDR_RENDER_STATE 0x4D93E8
#define ADDR_RENDER_MODE 0x4D9644
#define ADDR_CLEAR_COLOR 0x4D9960
#define ADDR_SUPERVISOR 0x4D8F60
#define ADDR_LOG_BUFFER 0x4D98EC
#define ADDR_ANM_FLUSH 0x475EB0
#define ADDR_ANM_BEGIN 0x475E60
#define ADDR_SETUP_RENDER_STATE 0x4461E0
#define ADDR_RUN_UPDATES 0x401280
#define ADDR_RUN_DRAWS 0x4013B0
#define ADDR_SUPERVISOR_DRAW 0x445940
#define ADDR_FLUSH_LOG 0x403BB0

// IDirect3DDevice9 methods, as byte offsets in its vtable.
#define D3D_PRESENT 0x44
#define D3D_BEGIN_SCENE 0xA4
#define D3D_END_SCENE 0xA8
#define D3D_SET_VIEWPORT 0xBC
#define D3D_SET_TEXTURE_STAGE 0x104

static HANDLE g_log = INVALID_HANDLE_VALUE;
static SharedBlock *g_shared = NULL;
static int g_mute_pending = 0;
static int g_invincible_applied = 0;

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

static const Expected EXPECTED[] = {
    {"input function", ADDR_INPUT_FUNCTION, INPUT_START, sizeof(INPUT_START)},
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

static int is_call_to(DWORD call_address, DWORD target)
{
    const BYTE *call = (const BYTE *)call_address;
    return call[0] == 0xE8 && call_address + 5 + *(const LONG *)(call + 1) == target;
}

// Every call we patch has to point where we expect, or the game version is wrong.
static int check_calls(void)
{
    static const DWORD CALLS[][2] = {
        {ADDR_INPUT_CALL, ADDR_INPUT_FUNCTION},
        {ADDR_CALL_FRAME_UNLIMITED, ADDR_FRAME_UNLIMITED},
        {ADDR_CALL_FRAME_VARIANT, ADDR_FRAME_VARIANT},
        {ADDR_CALL_FRAME_TIMED, ADDR_FRAME_TIMED},
    };
    for (size_t i = 0; i < sizeof(CALLS) / sizeof(CALLS[0]); i++) {
        if (!is_call_to(CALLS[i][0], CALLS[i][1])) {
            log_line("check failed: no call to %08lx at %08lx", CALLS[i][1], CALLS[i][0]);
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

typedef void(__cdecl *InputFunction)(void);
typedef void(__fastcall *InputUpdate)(unsigned long *input);
typedef int(__fastcall *FrameFunction)(void *window);
typedef int(__fastcall *RunUpdates)(void *chain);
typedef void(__fastcall *ThisCall)(void *object);
typedef void(__cdecl *PlainCall)(void);
typedef void(__stdcall *SetupRenderState)(void *state);
typedef HRESULT(__stdcall *DeviceCall)(void *device);
typedef HRESULT(__stdcall *DeviceSetViewport)(void *device, void *viewport);
typedef HRESULT(__stdcall *DeviceCall2)(void *device, DWORD first, DWORD second);
typedef HRESULT(__stdcall *DevicePresent)(void *device, void *a, void *b, void *c, void *d);

#define READ_INT(address) (*(volatile LONG *)(address))
#define READ_PTR(address) (*(BYTE *volatile *)(address))

static const GUID MM_DEVICE_ENUMERATOR_CLSID = {
    0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID MM_DEVICE_ENUMERATOR_IID = {
    0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID AUDIO_SESSION_MANAGER_IID = {
    0xBFA971F1, 0x4D5E, 0x40BB, {0x93, 0x5E, 0x96, 0x70, 0x39, 0xBF, 0xBE, 0xE4}};

// Mutes this game's audio session, without changing anything for other programs.
static void mute_audio(void)
{
    IMMDeviceEnumerator *enumerator = NULL;
    IMMDevice *device = NULL;
    IAudioSessionManager *manager = NULL;
    ISimpleAudioVolume *volume = NULL;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    HRESULT result = CoCreateInstance(&MM_DEVICE_ENUMERATOR_CLSID, NULL, CLSCTX_ALL,
                                      &MM_DEVICE_ENUMERATOR_IID, (void **)&enumerator);
    if (SUCCEEDED(result)) {
        result = IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device);
    }
    if (SUCCEEDED(result)) {
        result = IMMDevice_Activate(device, &AUDIO_SESSION_MANAGER_IID, CLSCTX_ALL, NULL,
                                    (void **)&manager);
    }
    if (SUCCEEDED(result)) {
        result = IAudioSessionManager_GetSimpleAudioVolume(manager, NULL, 0, &volume);
    }
    if (SUCCEEDED(result)) {
        result = ISimpleAudioVolume_SetMute(volume, TRUE, NULL);
    }
    log_line("mute result: %08lx", (unsigned long)result);

    if (volume) ISimpleAudioVolume_Release(volume);
    if (manager) IAudioSessionManager_Release(manager);
    if (device) IMMDevice_Release(device);
    if (enumerator) IMMDeviceEnumerator_Release(enumerator);
}

// For testing only. Every kind of hit goes through this function, so returning right away
// means nothing can kill the player. There's no undoing this in a running game.
static void make_player_hit_do_nothing(void)
{
    BYTE *function = (BYTE *)ADDR_PLAYER_HIT;
    DWORD old;
    if (VirtualProtect(function, 1, PAGE_EXECUTE_READWRITE, &old)) {
        *function = 0xC3; // ret
        VirtualProtect(function, 1, old, &old);
        FlushInstructionCache(GetCurrentProcess(), function, 1);
        log_line("invincible: player hit function disabled");
    }
}

static void publish_state(void)
{
    g_shared->difficulty = READ_INT(ADDR_DIFFICULTY);
    g_shared->character = READ_INT(ADDR_CHARACTER);
    g_shared->shot = READ_INT(ADDR_SHOT);
    g_shared->stage = READ_INT(ADDR_STAGE);
    g_shared->lives = READ_INT(ADDR_LIVES);

    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    g_shared->player_state = player ? READ_INT(player + PLAYER_STATE) : -1;
    if (g_shared->invincible && !g_invincible_applied) {
        make_player_hit_do_nothing();
        g_invincible_applied = 1;
    }

    BYTE *bullets = READ_PTR(ADDR_BULLET_MANAGER_PTR);
    g_shared->bullets = bullets ? READ_INT(bullets + BULLET_MANAGER_COUNT) : -1;
}

// One frame with no time checks. Mirrors the game's frame function at 0x46a360, leaving out
// its timing. With SPEED_NO_DRAW, it also leaves out everything after the updates.
static int __fastcall fast_frame(void *window)
{
    void **device = *(void ***)ADDR_D3D_DEVICE_PTR;
    void **vtable = *(void ***)device;

    ((ThisCall)ADDR_ANM_FLUSH)(READ_PTR(ADDR_ANM_MANAGER_PTR));
    *(DWORD *)ADDR_RENDER_STATE_PTR = ADDR_RENDER_STATE;
    ((SetupRenderState)ADDR_SETUP_RENDER_STATE)((void *)ADDR_RENDER_STATE);
    ((DeviceSetViewport)vtable[D3D_SET_VIEWPORT / 4])(device, READ_PTR(ADDR_RENDER_STATE_PTR) + 0xE0);
    *(DWORD *)ADDR_RENDER_MODE = 2;

    int result = ((RunUpdates)ADDR_RUN_UPDATES)(READ_PTR(ADDR_UPDATE_CHAIN_PTR));
    if (result == 0) {
        ((ThisCall)ADDR_FLUSH_LOG)((void *)ADDR_LOG_BUFFER);
        return 1;
    }
    if (result == -1) {
        ((ThisCall)ADDR_FLUSH_LOG)((void *)ADDR_LOG_BUFFER);
        return 2;
    }

    if (g_shared->speed == SPEED_DRAW) {
        ((DeviceCall)vtable[D3D_BEGIN_SCENE / 4])(device);
        ((PlainCall)ADDR_ANM_BEGIN)();
        *(DWORD *)ADDR_CLEAR_COLOR = 0xFF;
        ((ThisCall)ADDR_SUPERVISOR_DRAW)((void *)ADDR_SUPERVISOR);
        ((PlainCall)ADDR_RUN_DRAWS)();
        ((ThisCall)ADDR_ANM_FLUSH)(READ_PTR(ADDR_ANM_MANAGER_PTR));
        ((DeviceCall2)vtable[D3D_SET_TEXTURE_STAGE / 4])(device, 0, 0);
        ((DeviceCall)vtable[D3D_END_SCENE / 4])(device);
        ((DevicePresent)vtable[D3D_PRESENT / 4])(device, NULL, NULL, NULL, NULL);
    }
    (void)window;
    return 0;
}

#define FRAME_WRAPPER(name, original)                  \
    static int __fastcall name(void *window)           \
    {                                                  \
        if (g_shared->speed == SPEED_NORMAL) {         \
            return ((FrameFunction)(original))(window); \
        }                                              \
        return fast_frame(window);                     \
    }

FRAME_WRAPPER(frame_unlimited, ADDR_FRAME_UNLIMITED)
FRAME_WRAPPER(frame_variant, ADDR_FRAME_VARIANT)
FRAME_WRAPPER(frame_timed, ADDR_FRAME_TIMED)

// Runs once per frame, in place of the game's input function, on the game's main thread.
static void __cdecl hook_input(void)
{
    g_shared->frame++;
    g_shared->pong = g_shared->ping;
    publish_state();

    if (g_mute_pending) {
        g_mute_pending = 0;
        mute_audio();
    }

    if (g_shared->mode != MODE_AI) {
        ((InputFunction)ADDR_INPUT_FUNCTION)();
        return;
    }

    // The same steps as the end of the game's input function, without reading any devices.
    unsigned long *current = (unsigned long *)ADDR_INPUT_CURRENT;
    *(unsigned long *)ADDR_INPUT_PREVIOUS = *current;
    *current = g_shared->input;
    ((InputUpdate)ADDR_INPUT_UPDATE)(current);
}

static int create_shared_block(void)
{
    char name[64];
    _snprintf(name, sizeof(name), "Local\\TouhouAI14_%lu", GetCurrentProcessId());
    HANDLE mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                                        sizeof(SharedBlock), name);
    if (!mapping) {
        log_line("CreateFileMapping failed, error %lu", GetLastError());
        return 0;
    }
    g_shared = (SharedBlock *)MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedBlock));
    if (!g_shared) {
        log_line("MapViewOfFile failed, error %lu", GetLastError());
        return 0;
    }
    g_shared->version = SHARED_VERSION;
    g_shared->mode = MODE_NORMAL;
    g_shared->magic = SHARED_MAGIC;
    log_line("shared block ready: %s", name);
    return 1;
}

static int patch_call(DWORD address, void *target)
{
    BYTE *call = (BYTE *)address;
    DWORD old;
    if (!VirtualProtect(call, 5, PAGE_EXECUTE_READWRITE, &old)) {
        log_line("VirtualProtect failed, error %lu", GetLastError());
        return 0;
    }
    *(LONG *)(call + 1) = (LONG)((BYTE *)target - (call + 5));
    VirtualProtect(call, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), call, 5);
    return 1;
}

static int patch_calls(void)
{
    return patch_call(ADDR_INPUT_CALL, (void *)hook_input) &&
           patch_call(ADDR_CALL_FRAME_UNLIMITED, (void *)frame_unlimited) &&
           patch_call(ADDR_CALL_FRAME_VARIANT, (void *)frame_variant) &&
           patch_call(ADDR_CALL_FRAME_TIMED, (void *)frame_timed);
}

static void install(void)
{
    open_log();
    log_line("hook loaded, pid %lu", GetCurrentProcessId());

    if (!check_game() || !check_calls()) {
        log_line("this isn't the expected game version, so nothing was changed");
        return;
    }
    log_line("game checks passed");

    if (patch_import("KERNEL32.dll", "CreateMutexA", hook_create_mutex)) {
        log_line("CreateMutexA import replaced");
    } else {
        log_line("CreateMutexA import NOT found, so only one copy can run");
    }

    char mute[8];
    g_mute_pending = GetEnvironmentVariableA("TOUHOU_HOOK_MUTE", mute, sizeof(mute)) > 0;

    if (create_shared_block() && patch_calls()) {
        log_line("hooks installed");
    } else {
        log_line("hooks NOT installed");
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
