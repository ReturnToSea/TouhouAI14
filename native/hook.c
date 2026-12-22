// The DLL loaded into th14.exe. See docs/notes/hook.md.

#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "ai.h"
#include "audit.h"
#include "episode.h"
#include "net.h"
#include "region.h"
#include "shared.h"
#include "video.h"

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
#define ADDR_ENEMY_MANAGER_PTR 0x4DB544
#define ADDR_SCORE 0x4F5830
#define ADDR_POWER 0x4F5858
#define ADDR_BOMBS 0x4F5870
#define ADDR_GAME_MODE 0x4D9648
#define ADDR_NEXT_MODE 0x4D964C
#define ADDR_RNG_A 0x4DB508
#define ADDR_RNG_B 0x4DB510
#define ADDR_GAME_OBJECT_PTR 0x4DB558
#define GAME_OBJECT_FRAME 0x14
#define GAME_MODE_PLAYING 7
#define GAME_MODE_RESTART 10
#define PLAYER_X 0x5E0
#define PLAYER_Y 0x5E4
#define BULLET_LIST 0x80
#define BULLET_DATA 0xBC0
#define BULLET_DATA_SIZE 24
#define BULLET_STATE 0xC0E
#define ENEMY_LIST 0xD0
#define ENEMY_POSITION 0x1234
#define ENEMY_HP 0x5164
#define MAX_LIST_LENGTH 100000
#define PLAYER_STATE 0x684
#define ADDR_PLAYER_HIT 0x44F7A0
#define ADDR_SOUND_PLAY 0x46EB30
#define ADDR_ANM_UPDATE 0x47E5E0
#define ADDR_ANM_UPDATE_JUMP 0x47E7E6
#define ADDR_GUI_UPDATE 0x42FDB0
#define ADDR_POPUP_UPDATE 0x4579C0
#define ADDR_STAGE_UPDATE 0x40D980
#define ADDR_EFFECT_UPDATE 0x41EE80
#define ADDR_LASER_MANAGER_PTR 0x4DB664
#define ADDR_ITEM_MANAGER_PTR 0x4DB660
#define LASER_LIST 0x18
#define LASER_NEXT 0x8
#define LASER_POSITION 0x54
#define LASER_SHAPE 0x6C
#define ITEM_ARRAY 0x14
#define ITEM_COUNT 4696
#define ITEM_SIZE 0xC18
#define ITEM_POSITION 0xBAC
#define ITEM_STATE 0xBF0
#define TRACE_ITEM_INTERVAL 60
#define BULLET_MANAGER_COUNT 0x5C

// The game's writable globals, saved with the heap region. Its 13 locks (0x18 bytes each),
// and the 13 bytes after them that count how deeply each is held, are left out of restores,
// because the game's other threads may hold them. See docs/notes/hook.md.
#define ADDR_DATA_START 0x4CF000
#define DATA_SIZE 0x2FD6C
#define ADDR_GAME_LOCKS 0x4F56D0
#define GAME_LOCKS_SIZE (13 * 0x18 + 13)
// DirectSoundCreate8, which the game imports from DSOUND.dll by ordinal.
#define DSOUND_CREATE8_ORDINAL 11
#define DSERR_NODRIVER ((HRESULT)0x88780078)
// The game's sound command queue: 31 entries of 0x10c bytes, the first field of each being the
// command, 0 for empty. Stage loading waits for it to empty, and with no sound device the game
// never empties it, so the hook does, under the game's own lock for it.
#define ADDR_SOUND_QUEUE 0x4F9F00
#define SOUND_QUEUE_ENTRIES 31
#define SOUND_QUEUE_ENTRY 0x10C
#define ADDR_SOUND_QUEUE_LOCK 0x4F57D8
#define ADDR_LOCKS_READY 0x4F5815
#define REGION_RESERVE (256u * 1024 * 1024)
#define SNAPSHOT_TEST_SLOT (SNAPSHOT_SLOTS - 1)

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
static int g_mute = 0;
static int g_mute_pending = 0; // to mute, or with sound on to unmute, on the first frame
static int g_no_sound = 0;
static unsigned long g_sound_drains = 0;
static unsigned long g_sound_dropped = 0;
static int snapshots_allowed(void);
#define READ_INT(address) (*(volatile LONG *)(address))
#define READ_PTR(address) (*(BYTE *volatile *)(address))
static int g_invincible_applied = 0;
static unsigned long g_skips_applied = 0;
static int g_anm_every_applied = 0;
static long g_last_game_frame = -1;
static int g_ai_state = 0; // 0 not started, 1 running, -1 failed
static long g_ai_last_game_frame = -1;
static unsigned long g_ai_last_input = 0;
static unsigned long g_anm_counter = 0;
static unsigned long g_trace_item_count = 0;
static unsigned long g_trace_item_hash = 0;

// Trace states.
enum { TRACE_OFF, TRACE_WAIT_FOR_RESET, TRACE_RECORDING };
static int g_trace_state = TRACE_OFF;
static TraceRow *g_trace_rows = NULL;
static char g_trace_path[MAX_PATH] = "";
static unsigned long g_trace_ask_frame = 0;
static long g_trace_last_game_frame = -1;
static unsigned long g_trace_last_input = 0;
static unsigned long g_trace_index = 0; // the trace frame, which a snapshot test rewinds
static unsigned long g_snap_test_pass = 0;
static int g_snap_test_taken = 0;
// The trace's cached item scan lives in the hook, not the game, so the test saves it too.
static unsigned long g_snap_item_count = 0;
static unsigned long g_snap_item_hash = 0;
static unsigned long g_restart_ask_frame = 0;
// Fixed starts (ai_fixed_start): 0 waiting for the restart, 1 restart asked, 2 started.
static int g_fixed_state = 0;
static unsigned long g_fixed_ask_frame = 0;
static HANDLE g_main_thread = NULL;
static int g_profile_started = 0;
static char g_profile_path[MAX_PATH] = "";
static char g_heap_path[MAX_PATH] = "";
static char g_callers_path[MAX_PATH] = "";
static char g_log_path[MAX_PATH] = "";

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
        _snprintf(g_trace_path, sizeof(g_trace_path) - 1, "%s.trace", path);
        _snprintf(g_profile_path, sizeof(g_profile_path) - 1, "%s.profile", path);
        _snprintf(g_heap_path, sizeof(g_heap_path) - 1, "%s.heap", path);
        _snprintf(g_callers_path, sizeof(g_callers_path) - 1, "%s.heapcallers", path);
        _snprintf(g_log_path, sizeof(g_log_path) - 1, "%s", path);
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

// Replaces one of the game's imports. If original isn't NULL, it gets the function replaced.
static int patch_import(const char *dll_name, const char *function_name, void *replacement,
                        void **original)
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
                if (original) {
                    *original = (void *)slots->u1.Function;
                }
                slots->u1.Function = (DWORD)replacement;
                VirtualProtect(&slots->u1.Function, sizeof(void *), old, &old);
                return 1;
            }
        }
    }
    return 0;
}

// The same, for an import by ordinal.
static int patch_import_ordinal(const char *dll_name, WORD ordinal, void *replacement)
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
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) && IMAGE_ORDINAL(names->u1.Ordinal) == ordinal) {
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

// Stands in for DirectSoundCreate8 with the nosound option: says there's no sound driver, so
// the game takes its own path for a PC without sound, and never creates a sound object.
static HRESULT WINAPI hook_dsound_create8(const GUID *device, void **sound, void *outer)
{
    (void)device;
    (void)outer;
    if (sound) {
        *sound = NULL;
    }
    log_line("DirectSoundCreate8 called: answered with no driver");
    return DSERR_NODRIVER;
}

// ---- Heap measurement. See docs/notes/hook.md. ----
//
// Every allocation the game makes ends in HeapAlloc, HeapFree or HeapReAlloc, through its
// import table. These wrappers pass each call straight through, and keep live and peak byte
// counts for each heap the game uses. While a trace records with heap_stats set, they also
// count per frame, and total up allocations by (stage, size, return addresses).

// Frame pointers stay on in this part, so the stack can be walked back into the game.
#pragma optimize("y", off)

#define HEAP_TRACKED 8
#define CALLER_DEPTH 8
#define CALLER_SLOTS 16384

typedef struct {
    long stage;
    unsigned long size;
    unsigned long count;
    DWORD callers[CALLER_DEPTH];
} CallerEntry;

static CRITICAL_SECTION g_heap_lock;
static HANDLE g_heaps[HEAP_TRACKED];
static volatile LONG g_heap_count = 0;
static volatile LONG g_heap_live[HEAP_TRACKED];
static volatile LONG g_heap_peak[HEAP_TRACKED];
static volatile LONG g_heap_untracked = 0; // calls on heaps past HEAP_TRACKED
static volatile LONG g_live_total = 0;
static volatile LONG g_peak_total = 0;
// Reset for each recorded frame.
static volatile LONG g_frame_allocs = 0;
static volatile LONG g_frame_frees = 0;
static volatile LONG g_frame_alloc_bytes = 0;
static volatile LONG g_frame_free_bytes = 0;
// Running totals since the game started.
static volatile LONG g_textures = 0;
static volatile LONG g_file_opens = 0;
static volatile LONG g_file_reads = 0;
static volatile LONG g_threads = 0;
static volatile int g_heap_recording = 0;
static HeapRow *g_heap_rows = NULL;
static CallerEntry *g_callers = NULL;
static unsigned long g_callers_used = 0;
static unsigned long g_callers_dropped = 0;
static LONG g_last_textures, g_last_file_opens, g_last_file_reads, g_last_threads;

static void raise_peak(volatile LONG *peak, LONG value)
{
    LONG seen = *peak;
    while (value > seen) {
        LONG previous = InterlockedCompareExchange(peak, value, seen);
        if (previous == seen) {
            break;
        }
        seen = previous;
    }
}

// Returns the heap's slot, adding it the first time it's seen, or -1 if there's no room.
static int heap_slot(HANDLE heap)
{
    LONG count = g_heap_count;
    for (LONG i = 0; i < count; i++) {
        if (g_heaps[i] == heap) {
            return (int)i;
        }
    }
    int slot = -1;
    EnterCriticalSection(&g_heap_lock);
    for (LONG i = 0; i < g_heap_count; i++) {
        if (g_heaps[i] == heap) {
            slot = (int)i;
        }
    }
    if (slot < 0 && g_heap_count < HEAP_TRACKED) {
        slot = (int)g_heap_count;
        g_heaps[slot] = heap;
        MemoryBarrier();
        g_heap_count = slot + 1;
    }
    LeaveCriticalSection(&g_heap_lock);
    return slot;
}

static void note_caller(SIZE_T size)
{
    DWORD callers[CALLER_DEPTH] = {0};
    // Starts at this function. The report skips addresses outside the game's code.
    RtlCaptureStackBackTrace(0, CALLER_DEPTH, (void **)callers, NULL);
    long stage = *(volatile LONG *)ADDR_STAGE;
    unsigned long hash = 2166136261u;
    hash = (hash ^ (unsigned long)stage) * 16777619u;
    hash = (hash ^ (unsigned long)size) * 16777619u;
    for (int i = 0; i < CALLER_DEPTH; i++) {
        hash = (hash ^ callers[i]) * 16777619u;
    }
    EnterCriticalSection(&g_heap_lock);
    for (unsigned long probe = 0; probe < CALLER_SLOTS; probe++) {
        CallerEntry *entry = &g_callers[(hash + probe) % CALLER_SLOTS];
        if (entry->count == 0) {
            entry->stage = stage;
            entry->size = (unsigned long)size;
            memcpy(entry->callers, callers, sizeof(callers));
            entry->count = 1;
            g_callers_used++;
            break;
        }
        if (entry->stage == stage && entry->size == size &&
            memcmp(entry->callers, callers, sizeof(callers)) == 0) {
            entry->count++;
            break;
        }
        if (probe == CALLER_SLOTS - 1) {
            g_callers_dropped++;
        }
    }
    LeaveCriticalSection(&g_heap_lock);
}

static void note_alloc(HANDLE heap, SIZE_T size)
{
    int slot = heap_slot(heap);
    if (slot < 0) {
        InterlockedIncrement(&g_heap_untracked);
        return;
    }
    raise_peak(&g_heap_peak[slot], InterlockedExchangeAdd(&g_heap_live[slot], (LONG)size) + (LONG)size);
    raise_peak(&g_peak_total, InterlockedExchangeAdd(&g_live_total, (LONG)size) + (LONG)size);
    if (g_heap_recording) {
        InterlockedIncrement(&g_frame_allocs);
        InterlockedExchangeAdd(&g_frame_alloc_bytes, (LONG)size);
        note_caller(size);
    }
}

static void note_free(HANDLE heap, SIZE_T size)
{
    int slot = heap_slot(heap);
    if (slot < 0) {
        InterlockedIncrement(&g_heap_untracked);
        return;
    }
    InterlockedExchangeAdd(&g_heap_live[slot], -(LONG)size);
    InterlockedExchangeAdd(&g_live_total, -(LONG)size);
    if (g_heap_recording) {
        InterlockedIncrement(&g_frame_frees);
        InterlockedExchangeAdd(&g_frame_free_bytes, (LONG)size);
    }
}

// Every game allocation comes from the region, which stops the game if it ever fills up.
// Blocks from anywhere else, which shouldn't exist, are passed to Windows.
static LPVOID WINAPI hook_heap_alloc(HANDLE heap, DWORD flags, SIZE_T size)
{
    LPVOID block = region_alloc(size, (flags & HEAP_ZERO_MEMORY) != 0);
    note_alloc(heap, size);
    return block;
}

static BOOL WINAPI hook_heap_free(HANDLE heap, DWORD flags, LPVOID block)
{
    if (!block) {
        return TRUE;
    }
    if (!region_owns(block)) {
        return HeapFree(heap, flags, block);
    }
    SIZE_T size = region_size(block);
    region_free(block);
    note_free(heap, size);
    return TRUE;
}

// Counted as one free and one allocation, whether or not the block moves.
static LPVOID WINAPI hook_heap_realloc(HANDLE heap, DWORD flags, LPVOID block, SIZE_T size)
{
    if (!block || !region_owns(block)) {
        return HeapReAlloc(heap, flags, block, size);
    }
    SIZE_T old_size = region_size(block);
    LPVOID moved = region_realloc(block, size, (flags & HEAP_ZERO_MEMORY) != 0,
                                  (flags & HEAP_REALLOC_IN_PLACE_ONLY) != 0);
    if (moved) {
        note_free(heap, old_size);
        note_alloc(heap, size);
    }
    return moved;
}

static SIZE_T WINAPI hook_heap_size(HANDLE heap, DWORD flags, LPCVOID block)
{
    if (block && region_owns(block)) {
        return region_size(block);
    }
    return HeapSize(heap, flags, block);
}

// Counts calls to an import, then jumps to the real function, so no argument list is needed.
#define COUNTED_IMPORT(name, counter)                                          \
    static void *g_real_##name = NULL;                                         \
    static __declspec(naked) void counted_##name(void)                         \
    {                                                                          \
        __asm lock inc dword ptr [counter] __asm jmp dword ptr [g_real_##name] \
    }

#pragma optimize("", on)

COUNTED_IMPORT(D3DXCreateTextureFromFileInMemoryEx, g_textures)
COUNTED_IMPORT(D3DXCreateTexture, g_textures)
COUNTED_IMPORT(D3DXLoadSurfaceFromFileInMemory, g_textures)
COUNTED_IMPORT(CreateFileA, g_file_opens)
COUNTED_IMPORT(CreateFileW, g_file_opens)
COUNTED_IMPORT(ReadFile, g_file_reads)
COUNTED_IMPORT(CreateThread, g_threads)

static void patch_heap_imports(void)
{
    InitializeCriticalSection(&g_heap_lock);
    // Without the region, snapshots can't work, and training can't use this copy.
    if (!region_init(REGION_RESERVE, ADDR_DATA_START, DATA_SIZE, ADDR_GAME_LOCKS, GAME_LOCKS_SIZE, log_line)) {
        log_line("no heap region, so stopping the game");
        ExitProcess(3);
    }
    int heap_ok = patch_import("KERNEL32.dll", "HeapAlloc", hook_heap_alloc, NULL) &&
                  patch_import("KERNEL32.dll", "HeapFree", hook_heap_free, NULL) &&
                  patch_import("KERNEL32.dll", "HeapReAlloc", hook_heap_realloc, NULL) &&
                  patch_import("KERNEL32.dll", "HeapSize", hook_heap_size, NULL);
    if (!heap_ok) {
        log_line("heap imports NOT all found, so stopping the game");
        ExitProcess(3);
    }
    log_line("heap imports replaced, game memory comes from the region");

#define PATCH_COUNTED(dll, name) \
    if (!patch_import(dll, #name, counted_##name, &g_real_##name)) log_line("import not found: %s", #name)
    PATCH_COUNTED("d3dx9_43.dll", D3DXCreateTextureFromFileInMemoryEx);
    PATCH_COUNTED("d3dx9_43.dll", D3DXCreateTexture);
    PATCH_COUNTED("d3dx9_43.dll", D3DXLoadSurfaceFromFileInMemory);
    PATCH_COUNTED("KERNEL32.dll", CreateFileA);
    PATCH_COUNTED("KERNEL32.dll", CreateFileW);
    PATCH_COUNTED("KERNEL32.dll", ReadFile);
    PATCH_COUNTED("KERNEL32.dll", CreateThread);
#undef PATCH_COUNTED
}

// Called on the main thread when a trace starts recording.
static void start_heap_recording(void)
{
    if (!g_heap_rows || !g_callers) {
        return;
    }
    InterlockedExchange(&g_frame_allocs, 0);
    InterlockedExchange(&g_frame_frees, 0);
    InterlockedExchange(&g_frame_alloc_bytes, 0);
    InterlockedExchange(&g_frame_free_bytes, 0);
    g_last_textures = g_textures;
    g_last_file_opens = g_file_opens;
    g_last_file_reads = g_file_reads;
    g_last_threads = g_threads;
    g_heap_recording = 1;
    log_line("heap recording started: live %ld bytes, peak %ld", g_live_total, g_peak_total);
}

// Called once per recorded trace frame, with the trace's row index.
static void record_heap_row(unsigned long index, unsigned long game_frame, long stage)
{
    if (!g_heap_recording) {
        return;
    }
    HeapRow *row = &g_heap_rows[index];
    row->game_frame = game_frame;
    row->stage = stage;
    row->allocs = (unsigned long)InterlockedExchange(&g_frame_allocs, 0);
    row->frees = (unsigned long)InterlockedExchange(&g_frame_frees, 0);
    row->alloc_bytes = (unsigned long)InterlockedExchange(&g_frame_alloc_bytes, 0);
    row->free_bytes = (unsigned long)InterlockedExchange(&g_frame_free_bytes, 0);
    row->live_bytes = (unsigned long)g_live_total;
    row->peak_bytes = (unsigned long)g_peak_total;
    LONG textures = g_textures, opens = g_file_opens, reads = g_file_reads, threads = g_threads;
    row->textures = (unsigned long)(textures - g_last_textures);
    row->file_opens = (unsigned long)(opens - g_last_file_opens);
    row->file_reads = (unsigned long)(reads - g_last_file_reads);
    row->threads = (unsigned long)(threads - g_last_threads);
    g_last_textures = textures;
    g_last_file_opens = opens;
    g_last_file_reads = reads;
    g_last_threads = threads;
}

static void finish_heap_recording(unsigned long rows)
{
    if (!g_heap_recording) {
        return;
    }
    g_heap_recording = 0;
    for (LONG i = 0; i < g_heap_count; i++) {
        log_line("heap %ld (%p): live %ld bytes, peak %ld", i, g_heaps[i], g_heap_live[i], g_heap_peak[i]);
    }
    log_line("heaps total: live %ld bytes, peak %ld; calls on untracked heaps %ld", g_live_total,
             g_peak_total, g_heap_untracked);
    log_line("region: top %lu bytes, highest ever %lu", region_top(), region_touched());

    HANDLE file = CreateFileA(g_heap_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written = 0;
    if (file != INVALID_HANDLE_VALUE) {
        WriteFile(file, g_heap_rows, rows * (DWORD)sizeof(HeapRow), &written, NULL);
        CloseHandle(file);
    }
    log_line("heap rows written: %lu frames, %lu bytes, %s", rows, written, g_heap_path);

    // One line per entry: stage size count caller0 ... callerN, addresses in hex.
    file = CreateFileA(g_callers_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        EnterCriticalSection(&g_heap_lock);
        for (unsigned long i = 0; i < CALLER_SLOTS; i++) {
            const CallerEntry *entry = &g_callers[i];
            if (!entry->count) {
                continue;
            }
            char line[256];
            int length = _snprintf(line, sizeof(line) - 1, "%ld %lu %lu", entry->stage, entry->size, entry->count);
            for (int j = 0; j < CALLER_DEPTH; j++) {
                length += _snprintf(line + length, sizeof(line) - 1 - length, " %08lx", entry->callers[j]);
            }
            line[length++] = '\n';
            WriteFile(file, line, (DWORD)length, &written, NULL);
        }
        LeaveCriticalSection(&g_heap_lock);
        CloseHandle(file);
    }
    log_line("heap callers written: %lu entries, %lu dropped, %s", g_callers_used, g_callers_dropped,
             g_callers_path);
}

// Writes the AI's latest inputs to <log>.inputs-<frame>, for checking against a screenshot.
static void dump_inputs(long game_frame)
{
    ObsInfo info;
    const float *inputs = ai_last_inputs(&info);
    const ObsLayout *l = ai_layout();
    if (!inputs || !g_log_path[0]) {
        return;
    }
    InputsDumpHeader h = {INPUTS_DUMP_MAGIC, INPUTS_DUMP_VERSION, info.game_frame, (unsigned long)l->total,
                          (unsigned long)l->bullet_count, g_shared->ai_flags | (g_shared->ai_grid ? OBS_GRID : 0),
                          info.player_x, info.player_y, info.player_radius,
                          l->player, l->section, l->bullets, l->summary, l->lookahead, l->lasers,
                          l->enemies, l->boss, l->items, l->grid};
    char path[MAX_PATH];
    _snprintf(path, sizeof(path) - 1, "%s.inputs-%ld", g_log_path, game_frame);
    path[sizeof(path) - 1] = 0;
    HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        log_line("inputs dump: could not create %s", path);
        return;
    }
    DWORD written;
    WriteFile(file, &h, sizeof(h), &written, NULL);
    WriteFile(file, inputs, (DWORD)(l->total * sizeof(float)), &written, NULL);
    CloseHandle(file);
}

// When the game reaches ai_dump_frame: dumps the inputs and holds the game on this frame until Python
// changes it, so a screenshot or a reading of its memory shows what the inputs describe.
static void dump_and_hold(long game_frame)
{
    unsigned long dump_at = g_shared->ai_dump_frame;
    if (!dump_at || game_frame < (long)dump_at || g_shared->ai_dump_done == dump_at) return;
    dump_inputs(game_frame);
    g_shared->ai_dump_done = dump_at;
    while (g_shared->ai_dump_frame == dump_at) Sleep(1);
}

// Rewards log: one row per game frame while an episode runs, next to the log.
static FILE *g_rewards_file = NULL;
static int g_episode = 0;       // 1 while an episode runs
static int g_episode_section = 0;
static long g_episode_frames = 0;
static long g_episode_index = 0;
static double g_episode_return = 0.0;

static void open_rewards(void)
{
    char path[MAX_PATH];
    _snprintf(path, sizeof(path) - 1, "%s.rewards", g_log_path);
    path[sizeof(path) - 1] = 0;
    g_rewards_file = fopen(path, "w");
    if (g_rewards_file) {
        fprintf(g_rewards_file, "episode,section,game_frame,episode_frame,decision,action,events,end,raw_damage,"
                                "damage,survival,death,power,phase,clear,total\n");
    }
}

static void begin_episode(int section, long game_frame)
{
    episode_start(section);
    g_episode = 1;
    g_episode_section = section;
    g_episode_frames = 0;
    g_episode_return = 0.0;
    g_shared->ai_section = (unsigned long)section;
    log_line("episode %ld: section %d starts at game frame %ld", g_episode_index, section, game_frame);
}

// Fixed-start setup passes keep the player below this line (y runs 0 to 448, down the screen).
#define SETUP_LINE_Y 270.0f

// Setup pass: saves this section's snapshots in its first episode, 20 frames apart.
#define SETUP_PER_SECTION 4
#define SETUP_SPACING 20
// A section's first snapshot slot. Stage 1's sections keep slots 0-15 (section * 4); a later section
// shares slots with the Stage 1 section of the same place in the order. A copy holds one section's
// snapshots (a 32-bit copy fits 8 at most), and changes section by being replaced (train.py refresh).
static int slot_base(int section)
{
    return (section < 4 ? section : section % 4) * SETUP_PER_SECTION;
}
static int whole_game(void);
static void setup_tick(long game_frame)
{
    if (!g_shared->ai_setup || g_shared->setup_done || !g_episode ||
        g_episode_section != (int)g_shared->ai_setup - 1) {
        return;
    }
    long k = g_episode_frames / SETUP_SPACING;
    if (g_episode_frames % SETUP_SPACING != 0 || k >= SETUP_PER_SECTION) {
        return;
    }
    int slot = slot_base(g_episode_section) + (int)k;
    if (g_shared->setup_taken != (unsigned long)k) {
        return; // already taken
    }
    SnapshotStats stats = {0};
    // With sound on, snapshots aren't allowed, but whole-game evaluation runs never restore one (each
    // starts with the game's own restart, see train_frame). So the setup goes on without them there,
    // for watching or recording runs with sound (tools/train/view.py).
    int unsaved = !g_no_sound && g_shared->ai_eval == 2 && whole_game();
    int ok = unsaved || (snapshots_allowed() && snapshot_take(slot, &stats));
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    log_line("setup: slot %d (section %d, frame %ld into it) at game frame %ld, power %ld, player at %.1f, %.1f: "
             "%s, %lu us", slot, g_episode_section, g_episode_frames, game_frame, (long)READ_INT(0x4F5858),
             player ? *(float *)(player + 0x5E0) : 0.0f, player ? *(float *)(player + 0x5E4) : 0.0f,
             unsaved ? "not saved (sound on)" : ok ? "ok" : "FAILED", stats.micros);
    if (!ok) {
        g_shared->ai_setup = 0;
        return;
    }
    g_shared->setup_frame[slot] = game_frame;
    g_shared->setup_power[slot] = READ_INT(0x4F5858);
    g_shared->setup_taken = (unsigned long)k + 1;
    if (k + 1 == SETUP_PER_SECTION) {
        g_shared->setup_lives = READ_INT(ADDR_LIVES);
        g_shared->invincible = 0;
        g_shared->ai_playthrough = 0;
        g_episode = 0;
        g_shared->setup_done = 1;
        log_line("setup: done, invincibility and play-through off");
    }
}

// Runs the episode for one game frame: the reward this frame, and what happens at an end.
static void episode_tick(long game_frame, int decided, unsigned long action)
{
    if (!g_episode) {
        int next;
        if (episode_next_ready(g_episode_section, game_frame, &next)) {
            begin_episode(next, game_frame);
        }
        return;
    }
    RewardFrame r;
    int end = episode_frame(game_frame, &r);
    float total = reward_total(&r.parts);
    g_episode_return += total;
    if (g_rewards_file) {
        fprintf(g_rewards_file, "%ld,%ld,%ld,%ld,%d,%lu,%ld,%d,%ld,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f\n",
                g_episode_index, r.section, game_frame, g_episode_frames, decided, action, r.events, end,
                r.raw_damage, r.parts.damage, r.parts.survival, r.parts.death, r.parts.power, r.parts.phase,
                r.parts.clear, total);
    }
    g_episode_frames++;
    if (end == END_NONE) {
        return;
    }
    log_line("episode %ld: section %d ended at game frame %ld after %ld frames, reason %d, return %.3f",
             g_episode_index, g_episode_section, game_frame, g_episode_frames, end, g_episode_return);
    {
        // Bullets the look-ahead had to leave flying straight because its path pool was full.
        static unsigned long logged_overflows = 0;
        unsigned long overflows = observe_path_overflows();
        if (overflows != logged_overflows) {
            log_line("look-ahead: path pool full for %lu bullets in all so far", overflows);
            logged_overflows = overflows;
        }
    }
    if (g_rewards_file) fflush(g_rewards_file);
    g_shared->ai_last_end = (unsigned long)end;
    g_shared->ai_last_return = (long)(g_episode_return * 1000.0);
    g_shared->ai_episodes++;
    g_episode_index++;
    g_episode = 0;
    if (end == END_DEATH) {
        // Test mode: carry on in the same section with a new episode.
        begin_episode(g_episode_section, game_frame);
    }
    // A cut-off waits in episode_tick for the next section to be ready.
}

// The episode loop, for training: see ai_train in shared.h.
static unsigned int g_hook_random = 0;
static int g_train_need_restore = 1;
static int g_train_restarting = 0; // a game restart asked, for a whole-game episode
static long g_train_restart_from = 0; // the game frame it was asked at (the new game counts from 1)
static long g_train_warmup = 0;
static unsigned long g_train_warmup_keys = 0;
static long g_train_section_start = 0;
static long g_train_since_decision = 0;
static long g_train_index = 0;
static int g_train_slot = 0;
static unsigned g_train_seed = 0;
static long g_train_warmup_length = 0;
static long g_train_start_frame = 0;
static long g_train_decisions = 0;
static SnapshotStats g_train_restore;
static RewardParts g_train_sum;
static long g_train_lives_start = 0, g_train_state_start = 0;
static unsigned long g_train_missed = 0;
static long g_train_restored_lives = 0;
static unsigned long g_train_redone = 0; // warm-ups where the player was hit, so restored again
static FILE *g_episodes_file = NULL;
static int g_cur_section = 0; // the section being played: the copy's own, or in a full run the current one

// Full Stage 1 runs (ai_eval 2, section 1 copies only): one episode plays the whole stage from
// the stage start. A section's end moves on to the next section instead of ending the episode, a
// death is logged and play goes on with lives put back (game over would crash the copy), and the
// run ends when the boss is beaten or after FULL_LIMIT frames. While a dialogue runs, Z is pulsed
// rather than held, which pages through it (left alone it took 4,405 frames, measured). One line
// per run goes to <log>.fullruns.
#define FULL_LIMIT 16000L
#define FULL_LIMIT_WHOLE 120000L // whole-game runs (ai_full_stage 2): random play, invincible, reached Stage 5 in 80,000
static int g_full_waiting = 0; // a section has ended and the next hasn't started (boss entry, dialogue)
static long g_full_deaths[SECTION_COUNT];
static int g_full_first_section = -1;
static long g_full_first_frame = -1;
static long g_full_boss_frame = -1, g_full_boss_power = -1, g_full_boss_lives = -1;
static long g_full_timeouts = 0, g_full_beaten = 0;
static FILE *g_fullruns_file = NULL;

// Full Stage 1 episodes: in evaluation (ai_eval 2, playing on after deaths) or in training
// (ai_full_stage: a death ends the episode as usual), on a section 1 copy.
static int full_runs(int section)
{
    return (g_shared->ai_eval == 2 || g_shared->ai_full_stage) && section == SECTION_OPENING;
}

// Whole-game runs (ai_full_stage 2): a full run carries on past each stage's boss into the next
// stage, to the end of Stage 6, instead of ending after Stage 1's boss.
static int whole_game(void)
{
    return g_shared->ai_full_stage == 2;
}

static long full_limit_frames(void)
{
    return whole_game() ? FULL_LIMIT_WHOLE : FULL_LIMIT;
}

static long g_full_last_state = 1; // the player state last frame, for hits between sections

static void full_count_death(void)
{
    g_full_deaths[g_cur_section]++;
    if (g_full_first_section < 0) {
        g_full_first_section = g_cur_section;
        g_full_first_frame = g_episode_frames;
    }
}

// The life goes a few frames after the hit (state 4, then 2), so lives are checked every frame
// and put back whenever below the run's start: the copy must never reach game over.
static void full_keep_lives(void)
{
    if (READ_INT(ADDR_LIVES) < g_train_lives_start) {
        *(volatile LONG *)ADDR_LIVES = g_train_lives_start;
    }
}


// The shared weights block, made by Python; NULL until it exists.
static const BYTE *g_weights = NULL;
static unsigned long g_weights_loaded = 0; // the update loaded, 0 for the starting random weights
static unsigned long g_weights_rejected = 0; // the newest update refused as not matching this network

static const BYTE *weights_block(void)
{
    if (!g_weights) {
        char name[64];
        if (g_shared->ai_weights_tag) {
            _snprintf(name, sizeof(name), "%s_%lu", WEIGHTS_NAME, g_shared->ai_weights_tag);
        } else {
            _snprintf(name, sizeof(name), "%s", WEIGHTS_NAME);
        }
        name[sizeof(name) - 1] = 0;
        HANDLE mapping = OpenFileMappingA(FILE_MAP_READ, FALSE, name);
        if (mapping) {
            g_weights = (const BYTE *)MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
        }
    }
    return g_weights;
}

static unsigned long weights_update_available(void)
{
    const BYTE *block = weights_block();
    return block ? ((const volatile NetHeader *)block)->update : 0;
}

// Loads the newest weights if they're newer than the ones in use.
static void load_new_weights(void)
{
    unsigned long update = weights_update_available();
    if (update <= g_weights_loaded) {
        return;
    }
    MemoryBarrier();
    if (update <= g_weights_rejected) {
        return; // already refused
    }
    if (ai_load_weights(g_weights)) {
        g_weights_loaded = update;
        g_shared->weights_update = update;
    } else {
        // Rollouts keep the number of the weights really in use, so the trainer never takes this
        // copy's steps as coming from the refused network: it stalls and is replaced instead.
        log_line("weights update %lu doesn't match this network; kept the old weights", update);
        g_weights_rejected = update;
    }
}

// Synchronous training: with the step buffer full, waits between frames for a newer weights
// update, then starts a new rollout with it. The value of the state now goes in the header,
// for learning to continue an episode the rollout cut.
static void wait_for_weights(int section, long section_frames)
{
    StepsHeader *steps = ai_steps();
    steps->tail_value = ai_value_now(section, section_frames);
    steps->update = g_weights_loaded;
    steps->full = 1;
    DWORD start = GetTickCount();
    unsigned long newest = g_weights_loaded > g_weights_rejected ? g_weights_loaded : g_weights_rejected;
    while (g_shared->ai_sync && weights_update_available() <= newest) {
        Sleep(1);
    }
    g_shared->sync_wait_ms += GetTickCount() - start;
    load_new_weights();
    ai_buffer_reset();
    // full goes to 0 before the new number appears: the trainer takes a buffer that shows full with
    // its update number, and the other order let it see full=1 with the new number and no steps.
    steps->full = 0;
    MemoryBarrier();
    steps->update = g_weights_loaded;
}

static unsigned int hook_random(void)
{
    unsigned int x = g_hook_random;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_hook_random = x;
    return x;
}

// Restores a random snapshot of the section, reseeds the game, and picks the warm-up.
static int g_policy = POLICY_SAMPLE; // the policy playing, taken up at the start and at restarts

static void full_write(long game_frame, int end, int limit)
{
    if (!g_fullruns_file) {
        char path[MAX_PATH];
        _snprintf(path, sizeof(path) - 1, "%s.fullruns", g_log_path);
        path[sizeof(path) - 1] = 0;
        g_fullruns_file = fopen(path, "w");
        if (!g_fullruns_file) return;
        fprintf(g_fullruns_file, "episode,slot,seed,policy,start_frame,end_frame,frames,end,limit,deaths,deaths_1,deaths_2,"
                                 "deaths_3,deaths_4,first_death_section,first_death_frame,boss_frame,boss_power,"
                                 "boss_lives,boss_frames,boss_beaten,phase_timeouts,return,end_section,deaths_by_section\n");
    }
    long deaths = 0;
    char by_section[SECTION_COUNT * 8] = "";
    for (int i = 0; i < SECTION_COUNT; i++) {
        deaths += g_full_deaths[i];
        _snprintf(by_section + strlen(by_section), sizeof(by_section) - strlen(by_section) - 1, i ? ";%ld" : "%ld",
                  g_full_deaths[i]);
    }
    fprintf(g_fullruns_file, "%ld,%d,%u,%d,%ld,%ld,%ld,%d,%d,%ld,%ld,%ld,%ld,%ld,%d,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%.4f,%d,%s\n",
            g_train_index, g_train_slot, g_train_seed, g_policy, g_train_start_frame, game_frame, g_episode_frames, end,
            limit, deaths, g_full_deaths[0], g_full_deaths[1], g_full_deaths[2], g_full_deaths[3], g_full_first_section + 1,
            g_full_first_frame, g_full_boss_frame, g_full_boss_power, g_full_boss_lives,
            g_full_boss_frame >= 0 ? g_episode_frames - g_full_boss_frame : -1, g_full_beaten, g_full_timeouts,
            g_episode_return, g_cur_section + 1, by_section);
    fflush(g_fullruns_file);
}
static unsigned long g_restart_seen = 0;

// Death log (ai_death_log): the last DEATH_WINDOW decisions, each a DeathStep and its inputs, and
// every action of the episode, written to <log>.deaths when the episode ends in a death.
static BYTE *g_death_ring = NULL;
static size_t g_death_entry = 0; // bytes per ring entry
static long g_death_next = 0, g_death_count = 0;
static unsigned char *g_episode_actions = NULL;
static long g_episode_action_count = 0;
static FILE *g_deaths_file = NULL;
// Replay (ai_replay).
static unsigned char *g_replay_actions = NULL;
static unsigned long g_replay_seen = 0;
static int g_replay_pending = 0; // the next restore is the replay's
static int g_replay_active = 0;  // the episode playing is a replay

static int death_log_ready(void)
{
    if (!g_death_ring) {
        g_death_entry = sizeof(DeathStep) + (size_t)ai_input_count() * sizeof(float);
        // Outside the game's heap region, so snapshot restores never touch it.
        g_death_ring = (BYTE *)VirtualAlloc(NULL, g_death_entry * DEATH_WINDOW, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        g_episode_actions = (unsigned char *)VirtualAlloc(NULL, DEATH_MAX_ACTIONS, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!g_death_ring || !g_episode_actions) {
            log_line("death log: no memory, turned off");
            g_shared->ai_death_log = 0;
            return 0;
        }
    }
    return 1;
}

static void death_log_reset(void)
{
    g_death_next = 0;
    g_death_count = 0;
    g_episode_action_count = 0;
}

// After each decision: keeps its inputs in the ring and its action in the episode's list.
static void death_log_decision(long game_frame)
{
    if (!death_log_ready()) return;
    ObsInfo info;
    const float *inputs = ai_last_inputs(&info);
    BYTE *entry = g_death_ring + g_death_entry * (size_t)g_death_next;
    DeathStep *step = (DeathStep *)entry;
    step->game_frame = game_frame;
    step->episode_frame = g_episode_frames;
    step->action = ai_last_action();
    step->player_x = info.player_x;
    step->player_y = info.player_y;
    memcpy(entry + sizeof(DeathStep), inputs, (size_t)ai_input_count() * sizeof(float));
    g_death_next = (g_death_next + 1) % DEATH_WINDOW;
    if (g_death_count < DEATH_WINDOW) g_death_count++;
    if (g_episode_action_count < DEATH_MAX_ACTIONS) {
        g_episode_actions[g_episode_action_count++] = (unsigned char)step->action;
    }
}

static void death_log_write(long game_frame, long state, long lives)
{
    if (!death_log_ready()) return;
    if (!g_deaths_file) {
        char path[MAX_PATH];
        _snprintf(path, sizeof(path) - 1, "%s.deaths", g_log_path);
        path[sizeof(path) - 1] = 0;
        g_deaths_file = fopen(path, "ab");
        if (!g_deaths_file) {
            log_line("death log: can't open %s", path);
            g_shared->ai_death_log = 0;
            return;
        }
    }
    static NearObject nearby[NEAR_MAX];
    const ObsLayout *layout = ai_layout();
    int near_count = observe_near(layout->bullet_count, ai_flags(), nearby, NEAR_MAX);
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    BYTE *shot = player ? READ_PTR(player + 0x688) : NULL;
    DeathHeader h;
    memset(&h, 0, sizeof(h));
    h.magic = DEATH_MAGIC;
    h.version = DEATH_VERSION;
    h.episode = g_train_index;
    h.section = g_cur_section;
    h.slot = g_train_slot;
    h.seed = g_train_seed;
    h.policy = g_policy;
    h.warmup = g_train_warmup_length;
    h.start_frame = g_train_start_frame;
    h.death_frame = game_frame;
    h.episode_frames = g_episode_frames;
    h.decisions = g_train_decisions;
    h.inputs = ai_input_count();
    h.steps = g_death_count;
    h.nearby = near_count;
    h.actions = g_episode_action_count;
    h.player_x = player ? *(float *)(player + 0x5E0) : 0.0f;
    h.player_y = player ? *(float *)(player + 0x5E4) : 0.0f;
    h.player_radius = shot ? *(float *)(shot + 4) : 0.0f;
    h.player_state = state;
    h.lives = lives;
    h.weights_update = g_weights_loaded;
    h.lookahead = layout->lookahead;
    h.bullets = layout->bullets;
    h.bullet_count = layout->bullet_count;
    h.lasers = layout->lasers;
    h.enemies = layout->enemies;
    h.boss = layout->boss;
    fwrite(&h, sizeof(h), 1, g_deaths_file);
    long first = (g_death_next - g_death_count + DEATH_WINDOW) % DEATH_WINDOW;
    for (long i = 0; i < g_death_count; i++) {
        fwrite(g_death_ring + g_death_entry * (size_t)((first + i) % DEATH_WINDOW), g_death_entry, 1, g_deaths_file);
    }
    fwrite(nearby, sizeof(NearObject), (size_t)near_count, g_deaths_file);
    fwrite(g_episode_actions, 1, (size_t)g_episode_action_count, g_deaths_file);
    fflush(g_deaths_file);
    // A full run plays on: its next death record starts with the decisions after this one.
    g_death_next = 0;
    g_death_count = 0;
}

// Reads <log>.replay (one action per decision) and asks for that episode to be played again.
static void start_replay(void)
{
    char path[MAX_PATH];
    _snprintf(path, sizeof(path) - 1, "%s.replay", g_log_path);
    path[sizeof(path) - 1] = 0;
    if (!g_replay_actions) {
        g_replay_actions = (unsigned char *)VirtualAlloc(NULL, DEATH_MAX_ACTIONS, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    }
    FILE *f = fopen(path, "rb");
    long count = (f && g_replay_actions) ? (long)fread(g_replay_actions, 1, DEATH_MAX_ACTIONS, f) : -1;
    if (f) fclose(f);
    if (count < 0) {
        log_line("replay: can't read %s", path);
        g_shared->ai_replay_frames = 0;
        g_shared->ai_replay_end = 0xFFFFFFFF;
        g_shared->ai_replay_done = g_replay_seen;
        return;
    }
    ai_set_replay(g_replay_actions, count);
    g_policy = POLICY_REPLAY;
    g_replay_pending = 1;
    g_episode = 0;
    g_train_need_restore = 1;
    log_line("replay: %ld actions from slot %lu, seed %lu", count, g_shared->ai_replay_slot, g_shared->ai_replay_seed);
}

static int train_restore(int section)
{
    if (g_replay_pending) {
        // A replay starts exactly as the recorded episode did: its slot and seed, no warm-up.
        g_replay_pending = 0;
        g_replay_active = 1;
        g_train_slot = (int)g_shared->ai_replay_slot;
        if (!snapshot_restore(g_train_slot, 0, &g_train_restore)) {
            log_line("replay: restore of slot %d FAILED, stopping", g_train_slot);
            return 0;
        }
        g_train_seed = g_shared->ai_replay_seed & 0xFFFF;
        *(volatile unsigned short *)ADDR_RNG_B = (unsigned short)g_train_seed;
        g_train_warmup_length = g_train_warmup = 0;
        g_train_section_start = g_shared->setup_frame[slot_base(section)];
        g_train_restored_lives = READ_INT(ADDR_LIVES);
        g_episode = 0;
        return 1;
    }
    int opening = section >= 0 && section < SECTION_COUNT && SECTIONS[section].kind == SECTION_OPENING;
    int eval_start = g_shared->ai_eval && opening;
    g_train_slot = slot_base(section) + (int)(hook_random() % 4);
    if (eval_start) {
        g_train_slot = slot_base(section); // the stage start
    }
    if (!snapshot_restore(g_train_slot, 0, &g_train_restore)) {
        log_line("episode loop: restore of slot %d FAILED, stopping", g_train_slot);
        return 0;
    }
    g_train_seed = hook_random() & 0xFFFF;
    *(volatile unsigned short *)ADDR_RNG_B = (unsigned short)g_train_seed;
    g_train_warmup_length = opening ? (long)(hook_random() % 61) : 0;
    if (eval_start) {
        g_train_warmup_length = 0;
    }
    g_train_warmup = g_train_warmup_length;
    g_train_section_start = g_shared->setup_frame[slot_base(section)];
    g_train_restored_lives = READ_INT(ADDR_LIVES);
    g_episode = 0;
    return 1;
}

// A decision, on every ai_decide_every'th frame of an episode. Called after the frame's outcome is
// scored, so a frame's reward and episode end go to the step whose action produced them: the hook
// runs between frames, so what it reads now came from the input held over the last frame.
static void train_decide(long game_frame)
{
    long every = g_shared->ai_decide_every ? (long)g_shared->ai_decide_every : 2;
    // A new stage's number shows before its frame count starts again, so in whole-game runs the opening
    // was noted as starting at the old stage's last frame and its time stayed at 0 (found 2026-12-21).
    if (game_frame < g_train_section_start) g_train_section_start = game_frame;
    if (g_train_since_decision % every == 0) {
        if (g_shared->ai_sync && ai_buffer_full()) {
            wait_for_weights(g_cur_section, game_frame - g_train_section_start); // the section being played
        }
        g_ai_last_input = ai_step(g_cur_section, game_frame - g_train_section_start, g_train_index, g_policy);
        g_shared->ai_decisions++;
        g_train_decisions++;
        if (g_shared->ai_death_log) {
            death_log_decision(game_frame);
        }
    }
    g_train_since_decision++;
    dump_and_hold(game_frame);
}

static void train_frame(long game_frame, unsigned long *input)
{
    static const unsigned long DIRECTIONS[9] = {0, 0x10, 0x20, 0x40, 0x80, 0x50, 0x90, 0x60, 0xA0};
    int section = (int)g_shared->ai_setup - 1;
    if (!g_episodes_file) {
        char path[MAX_PATH];
        _snprintf(path, sizeof(path) - 1, "%s.episodes", g_log_path);
        path[sizeof(path) - 1] = 0;
        g_episodes_file = fopen(path, "w");
        if (g_episodes_file) {
            fprintf(g_episodes_file, "episode,section,slot,seed,warmup,start_frame,frames,decisions,end,return,"
                                     "damage,survival,death,power,phase,clear,restore_us,restore_pages,restore_full,"
                                     "lives_start,state_start,lives_end,state_end,missed,policy,end_section\n");
        }
        g_hook_random = g_shared->ai_seed ? g_shared->ai_seed : (GetCurrentProcessId() * 2654435761u) ^ GetTickCount();
        if (!g_hook_random) g_hook_random = 1;
        ai_seed(hook_random());
        g_policy = (int)g_shared->ai_policy;
        g_restart_seen = g_shared->ai_restart;
        g_shared->ai_restart_done = g_restart_seen;
        load_new_weights();
        ai_buffer_reset();
        log_line("episode loop: section %d, seed %lu, weights update %lu", section, g_shared->ai_seed,
                 g_weights_loaded);
    }
    if (g_shared->ai_restart != g_restart_seen) {
        // Evaluation: drop the episode in progress (it's never written) and start the same
        // sequence of starts again, with the policy now asked for.
        g_restart_seen = g_shared->ai_restart;
        g_hook_random = g_shared->ai_seed ? g_shared->ai_seed : 1;
        ai_seed(hook_random());
        g_policy = (int)g_shared->ai_policy;
        g_episode = 0;
        g_train_need_restore = 1;
        log_line("episode loop: restarted with policy %d, seed %lu", g_policy, g_shared->ai_seed);
        g_shared->ai_restart_done = g_restart_seen;
    }
    if (g_shared->ai_replay != g_replay_seen) {
        g_replay_seen = g_shared->ai_replay;
        start_replay();
    }
    if (g_train_need_restore && whole_game() && full_runs(section) && !g_replay_pending) {
        // Whole-game episodes never restore a snapshot (2026-12-21): a restore followed later by
        // the game unloading a stage crashed in its animation code (0x47d830, called from the new
        // stage's set-up) or in d3d9, or froze. Each episode starts with the game's own restart to
        // the Stage 1 start, as a player's restart does, then a new seed and a warm-up.
        if (!g_train_restarting) {
            if (READ_INT(ADDR_GAME_MODE) == GAME_MODE_PLAYING) {
                *(volatile LONG *)ADDR_NEXT_MODE = GAME_MODE_RESTART;
                g_train_restarting = 1;
                g_train_restart_from = game_frame;
                g_shared->train_restarts++;
            }
            *input = 0;
            return;
        }
        BYTE *p = READ_PTR(ADDR_PLAYER_PTR);
        if (game_frame >= g_train_restart_from || READ_INT(ADDR_STAGE) != 1 ||
            READ_INT(ADDR_GAME_MODE) != GAME_MODE_PLAYING || !p || READ_INT(p + PLAYER_STATE) != 1) {
            *input = 0;
            return; // the restart hasn't started the new game yet
        }
        g_train_restarting = 0;
        g_train_need_restore = 0;
        int eval_start = g_shared->ai_eval != 0;
        g_train_slot = -1;
        g_train_seed = hook_random() & 0xFFFF;
        *(volatile unsigned short *)ADDR_RNG_A = (unsigned short)(hook_random() & 0xFFFF);
        *(volatile unsigned short *)ADDR_RNG_B = (unsigned short)g_train_seed;
        g_train_warmup_length = eval_start ? 0 : (long)(hook_random() % 61);
        g_train_warmup = g_train_warmup_length;
        g_train_section_start = game_frame;
        g_train_restored_lives = READ_INT(ADDR_LIVES);
        g_episode = 0;
        g_ai_last_game_frame = game_frame;
    }
    if (g_train_need_restore) {
        if (!train_restore(section)) {
            g_shared->ai_train = 0;
            return;
        }
        g_train_need_restore = 0;
        BYTE *game_object = READ_PTR(ADDR_GAME_OBJECT_PTR);
        game_frame = game_object ? READ_INT(game_object + GAME_OBJECT_FRAME) : game_frame;
        g_ai_last_game_frame = game_frame;
    }
    if (!g_episode) {
        // The warm-up isn't part of the episode, so a hit during it must not carry into one:
        // restore again with a new seed and warm-up. Checked again on the frame the episode would
        // start, in case the hit came on the warm-up's last frame.
        BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
        long state = player ? READ_INT(player + PLAYER_STATE) : -1;
        if (state != 1 || READ_INT(ADDR_LIVES) != g_train_restored_lives) {
            if (++g_train_redone <= 5) {
                log_line("episode loop: hit during the warm-up (state %ld), restoring again", state);
            }
            g_shared->train_redone = g_train_redone;
            g_train_need_restore = 1;
            *input = g_ai_last_input;
            return;
        }
    }
    if (g_train_warmup > 0) {
        if ((g_train_warmup_length - g_train_warmup) % 10 == 0) {
            g_train_warmup_keys = DIRECTIONS[hook_random() % 9];
        }
        g_train_warmup--;
        g_ai_last_input = 0x1 | g_train_warmup_keys;
        *input = g_ai_last_input;
        return;
    }
    if (!g_episode) {
        episode_start(section);
        g_episode = 1;
        g_episode_frames = 0;
        g_episode_return = 0.0;
        memset(&g_train_sum, 0, sizeof(g_train_sum));
        g_train_since_decision = 0;
        g_train_decisions = 0;
        g_train_start_frame = game_frame;
        g_shared->ai_section = (unsigned long)section;
        g_cur_section = section;
        g_full_waiting = 0;
        memset(g_full_deaths, 0, sizeof(g_full_deaths));
        g_full_first_section = -1;
        g_full_first_frame = g_full_boss_frame = g_full_boss_power = g_full_boss_lives = -1;
        g_full_timeouts = g_full_beaten = 0;
        BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
        g_train_lives_start = READ_INT(ADDR_LIVES);
        g_train_state_start = player ? READ_INT(player + PLAYER_STATE) : -1;
        death_log_reset();
        // Nothing from before the episode (the previous episode, or in evaluation the episodes
        // played before a restart request) may change its inputs: last action, items, boss phase.
        ai_reset_history();
    }
    if (g_replay_active && g_shared->ai_hold_frame && g_episode_frames == (long)g_shared->ai_hold_frame) {
        // Holds the game for a screenshot: the window shows the frame drawn after this many.
        unsigned long held = g_shared->ai_hold_frame;
        g_shared->ai_hold_done = held;
        while (g_shared->ai_hold_frame == held && g_shared->ai_train) {
            Sleep(5);
        }
    }
    int full = full_runs(section);
    int full_eval = full && g_shared->ai_eval == 2; // evaluation plays on after deaths; training ends there
    int was_waiting = full && g_full_waiting;
    int waiting_death = 0;
    if (was_waiting) {
        // Between sections: the network keeps playing; the next section starts when ready.
        int next;
        BYTE *p = READ_PTR(ADDR_PLAYER_PTR);
        long state_now = p ? READ_INT(p + PLAYER_STATE) : 1;
        int hit = state_now == 4 && g_full_last_state != 4;
        g_full_last_state = state_now;
        if (hit && full_eval) {
            full_count_death(); // a hit outside a section: counted, with no death record
        }
        if (full_eval) {
            full_keep_lives();
        }
        waiting_death = hit && !full_eval; // training: the episode ends below, as a death
        long lives_now = READ_INT(ADDR_LIVES);
        if (!waiting_death && episode_next_ready(g_cur_section, game_frame, &next)) {
            g_full_waiting = 0;
            g_cur_section = next;
            g_shared->ai_section = (unsigned long)next;
            g_train_section_start = game_frame;
            episode_start(next); // also reads the player state, for the next hit
            if (SECTIONS[next].kind == SECTION_BOSS && SECTIONS[next].first_phase == 0) {
                g_full_boss_frame = g_episode_frames;
                g_full_boss_power = READ_INT(ADDR_POWER);
                g_full_boss_lives = lives_now;
            }
        }
        if (!waiting_death) {
            g_episode_frames++;
            g_shared->train_frames++;
            train_decide(game_frame);
            *input = episode_dialogue() ? ((g_ai_last_input & ~0x1ul) | ((game_frame % 10) ? 0x1ul : 0))
                                        : g_ai_last_input;
            if (g_episode_frames < full_limit_frames()) {
                return;
            }
        }
    }
    RewardFrame r;
    memset(&r, 0, sizeof(r));
    int end = waiting_death ? END_DEATH : was_waiting ? END_CUTOFF : episode_frame(game_frame, &r);
    if (waiting_death) {
        // A hit between sections: the death penalty of the section being entered (the gap before
        // the boss is the boss's), as a hit inside a section would get.
        // (After a stage's boss, the next stage's opening.)
        r.parts.death = episode_death_penalty(g_cur_section + 1 < SECTION_COUNT ? g_cur_section + 1 : g_cur_section);
    }
    int full_limit = full && g_episode_frames >= full_limit_frames();
    // Safety net: a dying player or lost life that the episode logic didn't end on. Counted and
    // logged, and ended as a death, so the copy can never reach game over (which crashes with no
    // sound device: the continue screen is the pause menu).
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    long state = player ? READ_INT(player + PLAYER_STATE) : -1;
    long lives = READ_INT(ADDR_LIVES);
    int missed = 0;
    if (full) {
        if (r.events & EVENT_PHASE_TIMEOUT) g_full_timeouts++;
        if (end == END_DEATH && full_eval) {
            if (g_shared->ai_death_log) {
                death_log_write(game_frame, state, lives);
            }
            full_count_death();
            end = END_NONE;
        } else if (end == END_CUTOFF && !full_limit && !was_waiting) {
            g_full_waiting = 1; // waits above for the next section
            g_full_last_state = state;
            end = END_NONE;
        } else if (end == END_BOSS_DONE) {
            g_full_beaten = r.parts.clear > 0.0f;
            if (whole_game() && g_cur_section + 1 < SECTION_COUNT && !full_limit) {
                g_full_waiting = 1; // on to the next stage
                g_full_last_state = state;
                end = END_NONE;
            }
        }
        if (full_eval) {
            full_keep_lives();
        }
        if (full_limit && end == END_NONE) {
            end = END_CUTOFF;
        }
    }
    if (!full_eval && end != END_DEATH && (state == 2 || lives < g_train_lives_start)) {
        missed = 1;
        if (++g_train_missed <= 20) {
            log_line("episode loop: MISSED DEATH in episode %ld at game frame %ld, %ld frames in: state %ld (start %ld), "
                     "lives %ld (start %ld), slot %d, warm-up %ld, end %d", g_train_index, game_frame, g_episode_frames,
                     state, g_train_state_start, lives, g_train_lives_start, g_train_slot, g_train_warmup_length, end);
        }
        end = END_DEATH;
    }
    if (missed && r.parts.death == 0.0f) {
        r.parts.death = episode_death_penalty(g_cur_section); // the safety net's deaths cost the same
    }
    float reward = reward_total(&r.parts);
    if (g_train_decisions > 0) {
        ai_add_reward(reward); // the step in force; before this episode's first step, nothing to credit
    }
    g_episode_return += reward;
    g_train_sum.damage += r.parts.damage;
    g_train_sum.survival += r.parts.survival;
    g_train_sum.death += r.parts.death;
    g_train_sum.power += r.parts.power;
    g_train_sum.phase += r.parts.phase;
    g_train_sum.clear += r.parts.clear;
    if (!was_waiting) {
        g_episode_frames++;
        g_shared->train_frames++;
    }
    if (end == END_NONE) {
        train_decide(game_frame);
    }
    *input = g_ai_last_input;
    if (full && episode_dialogue()) {
        *input = (g_ai_last_input & ~0x1ul) | ((game_frame % 10) ? 0x1ul : 0);
    }
    if (end == END_NONE) {
        return;
    }
    if (full_eval) {
        full_write(game_frame, end, full_limit);
    }
    if (r.events & EVENT_SECOND_LIMIT) {
        static int limit_logged = 0;
        if (++limit_logged <= 20) {
            log_line("episode loop: section 3 reached its safety limit at game frame %ld with no dialogue, episode %ld",
                     game_frame, g_train_index);
        }
    }
    if (g_train_decisions > 0) {
        ai_end_episode(end, end == END_CUTOFF ? ai_value_now(g_cur_section, game_frame - g_train_section_start) : 0.0f);
    }
    if (end == END_DEATH && g_shared->ai_death_log && !full_eval) {
        death_log_write(game_frame, state, lives);
    }
    if (g_episodes_file) {
        fprintf(g_episodes_file, "%ld,%d,%d,%u,%ld,%ld,%ld,%ld,%d,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%lu,%lu,%d,%ld,%ld,%ld,%ld,%d,%d,%d\n",
                g_train_index, section, g_train_slot, g_train_seed, g_train_warmup_length, g_train_start_frame,
                g_episode_frames, g_train_decisions, end, g_episode_return, g_train_sum.damage, g_train_sum.survival,
                g_train_sum.death, g_train_sum.power, g_train_sum.phase, g_train_sum.clear, g_train_restore.micros,
                g_train_restore.pages, g_train_restore.full, g_train_lives_start, g_train_state_start, lives, state,
                missed, g_policy, g_cur_section); // end_section: where a full-stage episode ended
        fflush(g_episodes_file); // keeps the file current for anyone reading a run
    }
    g_train_index++;
    g_shared->ai_episodes++;
    g_shared->ai_last_end = (unsigned long)end;
    g_shared->ai_last_return = (long)(g_episode_return * 1000.0);
    g_episode = 0;
    g_train_need_restore = 1;
    if (g_replay_active) {
        g_replay_active = 0;
        g_policy = (int)g_shared->ai_policy;
        g_shared->ai_replay_frames = (unsigned long)g_episode_frames;
        g_shared->ai_replay_end = (unsigned long)end;
        log_line("replay: ended after %ld frames, reason %d", g_episode_frames, end);
        g_shared->ai_replay_done = g_replay_seen;
    }
}

// Decides on frames where the game advanced, not on the empty frames during loading.
static void update_ai(unsigned long *input)
{
    static unsigned long section = 0xFFFFFFFF;
    static long section_start = 0;
    static long frames_since_decision = 0;
    if (!g_shared->ai_hidden || g_ai_state < 0) {
        return;
    }
    if (g_ai_state == 0) {
        unsigned flags = g_shared->ai_flags | (g_shared->ai_grid ? OBS_GRID : 0);
        if (ai_init((int)g_shared->ai_hidden, (int)g_shared->ai_bullets, flags)) {
            g_ai_state = 1;
            log_line("AI started: hidden %lu, bullets %lu, flags %#x, %d inputs", g_shared->ai_hidden,
                     g_shared->ai_bullets, flags, ai_input_count());
        } else {
            g_ai_state = -1;
            log_line("AI failed to start");
            return;
        }
    }
    BYTE *game_object = *(BYTE *volatile *)0x4DB558;
    long game_frame = game_object ? *(volatile LONG *)(game_object + 0x14) : -1;
    if (g_shared->ai_train && g_shared->setup_done) {
        if (game_frame > 0 && game_frame != g_ai_last_game_frame) {
            g_ai_last_game_frame = game_frame;
            train_frame(game_frame, input);
            return;
        }
        *input = g_ai_last_input;
        return;
    }
    if (game_frame > 0 && game_frame != g_ai_last_game_frame) {
        g_ai_last_game_frame = game_frame;
        if (g_shared->ai_fixed_start && g_fixed_state != 2) {
            // Holds still, deciding nothing, until the restart Python asked for. On its first
            // frame (the same moment a trace starts), sets both random numbers from the seed and
            // starts the setup pass, so a seed always plays out the same.
            BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
            if (g_fixed_state != 1 || g_shared->frame == g_fixed_ask_frame || !player) {
                g_ai_last_input = 0;
                *input = 0;
                return;
            }
            unsigned int mix = (unsigned int)g_shared->ai_seed * 2654435761u;
            *(volatile unsigned short *)ADDR_RNG_A = (unsigned short)(mix & 0xFFFF);
            *(volatile unsigned short *)ADDR_RNG_B = (unsigned short)(mix >> 16);
            g_fixed_state = 2;
            // The setup pass then plays random moves from this seed, without the network, so the
            // snapshots don't depend on the inputs' layout or the starting weights either.
            ai_seed(mix | 1);
            log_line("fixed start at game frame %ld: random numbers %u and %u from seed %lu", game_frame,
                     mix & 0xFFFF, mix >> 16, g_shared->ai_seed);
        }
        if (g_shared->ai_playthrough && !g_rewards_file) {
            open_rewards();
            begin_episode(SECTION_OPENING, game_frame);
        }
        if (g_shared->ai_section != section) {
            section = g_shared->ai_section;
            section_start = game_frame;
            frames_since_decision = 0;
        }
        // One decision every ai_decide_every game frames (default 2); the action is held between.
        long every = g_shared->ai_decide_every ? (long)g_shared->ai_decide_every : 2;
        int decided = 0;
        if (frames_since_decision % every == 0) {
            int setup_policy = g_shared->ai_fixed_start ? POLICY_RANDOM : POLICY_SAMPLE;
            g_ai_last_input = ai_step((int)section, game_frame - section_start, g_episode_index, setup_policy);
            if (setup_policy == POLICY_RANDOM) {
                // Random moves can strand the player high up, where bosses arrive: above the
                // line, moving up is dropped, so the player stays in the bottom 40% of the area.
                BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
                if (player && *(float *)(player + 0x5E4) < SETUP_LINE_Y) {
                    g_ai_last_input &= ~0x10ul;
                }
            }
            g_shared->ai_decisions++;
            decided = 1;
        }
        frames_since_decision++;
        if (g_shared->ai_playthrough) {
            setup_tick(game_frame);
            episode_tick(game_frame, decided, g_ai_last_input);
            if (!g_episode) {
                // Between sections (the boss's entry and dialogue): tap Z to get through. Holding
                // it doesn't advance the dialogue.
                *input = (game_frame % 10) ? 0x1 : 0;
                return;
            }
        }
        dump_and_hold(game_frame);
    }
    *input = g_ai_last_input;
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


static const GUID MM_DEVICE_ENUMERATOR_CLSID = {
    0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID MM_DEVICE_ENUMERATOR_IID = {
    0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID AUDIO_SESSION_MANAGER_IID = {
    0xBFA971F1, 0x4D5E, 0x40BB, {0x93, 0x5E, 0x96, 0x70, 0x39, 0xBF, 0xBE, 0xE4}};

// Mutes or unmutes this game's audio session, without changing anything for other programs. Windows
// remembers the setting for the game, so a copy with sound has to undo an earlier copy's mute.
static void mute_audio(BOOL mute)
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
        result = ISimpleAudioVolume_SetMute(volume, mute, NULL);
    }
    log_line("%s result: %08lx", mute ? "mute" : "unmute", (unsigned long)result);

    if (volume) ISimpleAudioVolume_Release(volume);
    if (manager) IAudioSessionManager_Release(manager);
    if (device) IMMDevice_Release(device);
    if (enumerator) IMMDeviceEnumerator_Release(enumerator);
}

// For testing only. Every kind of hit goes through this function, so returning right away
// means nothing can kill the player. There's no undoing this in a running game.
// With no sound device there's never a music object (0x4fd180 stays 0), but the pause menu (and
// the continue screen at game over, which is one) asks it for the music's position and later
// resumes it, reading through the null pointer. Both functions only ever act on the music
// object, so with nosound they return at once: the position as 0, the resume as nothing.
static void patch_code(DWORD address, const BYTE *bytes, SIZE_T size, const char *what)
{
    DWORD old;
    if (VirtualProtect((void *)address, size, PAGE_EXECUTE_READWRITE, &old)) {
        memcpy((void *)address, bytes, size);
        VirtualProtect((void *)address, size, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (void *)address, size);
        log_line("patched %s at %08lx", what, address);
    } else {
        log_line("could NOT patch %s at %08lx", what, address);
    }
}

static void patch_music_functions(void)
{
    static const BYTE position_zero[] = {0x0F, 0x57, 0xC0, 0xC3}; // xorps xmm0, xmm0; ret
    static const BYTE do_nothing[] = {0xC3};                      // ret
    patch_code(0x44BEB0, position_zero, sizeof(position_zero), "music position (returns 0)");
    patch_code(0x481EE0, do_nothing, sizeof(do_nothing), "music resume (does nothing)");
}

// Invincibility: the player hit function's first byte becomes a return, and goes back to the
// game's own byte when switched off. Code isn't part of a snapshot, so a restore doesn't undo it.
static int g_hit_original = -1;

static void set_invincible(int on)
{
    BYTE *function = (BYTE *)ADDR_PLAYER_HIT;
    if (g_hit_original < 0) {
        g_hit_original = *function;
    }
    BYTE wanted = on ? 0xC3 : (BYTE)g_hit_original; // 0xC3: ret
    if (*function == wanted) {
        return;
    }
    DWORD old;
    if (VirtualProtect(function, 1, PAGE_EXECUTE_READWRITE, &old)) {
        *function = wanted;
        VirtualProtect(function, 1, old, &old);
        FlushInstructionCache(GetCurrentProcess(), function, 1);
        log_line("invincible: %s (hit function byte %02x)", on ? "on" : "off", wanted);
    }
}

static unsigned long hash_bytes(unsigned long hash, const void *data, size_t size)
{
    const BYTE *bytes = (const BYTE *)data;
    for (size_t i = 0; i < size; i++) {
        hash = (hash ^ bytes[i]) * 16777619u;
    }
    return hash;
}

// Hashes the position, velocity and state of every active bullet.
static void hash_bullets(TraceRow *row)
{
    unsigned long hash = 2166136261u, count = 0;
    BYTE *manager = READ_PTR(ADDR_BULLET_MANAGER_PTR);
    BYTE *node = manager ? READ_PTR(manager + BULLET_LIST) : NULL;
    while (node && count < MAX_LIST_LENGTH) {
        BYTE *bullet = READ_PTR(node);
        if (bullet) {
            hash = hash_bytes(hash, bullet + BULLET_DATA, BULLET_DATA_SIZE);
            hash = hash_bytes(hash, bullet + BULLET_STATE, 2);
        }
        count++;
        node = READ_PTR(node + 4);
    }
    row->bullet_count = count;
    row->bullet_hash = hash;
}

// Hashes the position and HP of every enemy.
static void hash_enemies(TraceRow *row)
{
    unsigned long hash = 2166136261u, count = 0;
    BYTE *manager = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
    BYTE *node = manager ? READ_PTR(manager + ENEMY_LIST) : NULL;
    while (node && count < MAX_LIST_LENGTH) {
        BYTE *enemy = READ_PTR(node);
        if (enemy) {
            hash = hash_bytes(hash, enemy + ENEMY_POSITION, 8);
            hash = hash_bytes(hash, enemy + ENEMY_HP, 4);
        }
        count++;
        node = READ_PTR(node + 4);
    }
    row->enemy_count = count;
    row->enemy_hash = hash;
}

static void hash_lasers(TraceRow *row)
{
    unsigned long hash = 2166136261u, count = 0;
    BYTE *manager = READ_PTR(ADDR_LASER_MANAGER_PTR);
    BYTE *laser = manager ? READ_PTR(manager + LASER_LIST) : NULL;
    while (laser && count < MAX_LIST_LENGTH) {
        hash = hash_bytes(hash, laser + LASER_POSITION, 8);
        hash = hash_bytes(hash, laser + LASER_SHAPE, 12);
        count++;
        laser = READ_PTR(laser + LASER_NEXT);
    }
    row->laser_count = count;
    row->laser_hash = hash;
}

static void hash_items(void)
{
    unsigned long hash = 2166136261u, count = 0;
    BYTE *manager = READ_PTR(ADDR_ITEM_MANAGER_PTR);
    if (manager) {
        BYTE *slot = manager + ITEM_ARRAY;
        for (int i = 0; i < ITEM_COUNT; i++, slot += ITEM_SIZE) {
            if (READ_INT(slot + ITEM_STATE) != 0) {
                hash = hash_bytes(hash, slot + ITEM_POSITION, 8);
                hash = hash_bytes(hash, slot + ITEM_STATE, 8);
                count++;
            }
        }
    }
    g_trace_item_count = count;
    g_trace_item_hash = hash;
}

// The same inputs every run, as a function of the trace frame: shooting, with a new direction
// every 30 frames, chosen by a small fixed generator.
static unsigned long trace_input(unsigned long frame)
{
    static const unsigned long DIRECTIONS[] = {0, 0x10, 0x20, 0x40, 0x80, 0x50, 0x90, 0x60, 0xA0};
    unsigned long step = frame / 30;
    unsigned long mixed = (step * 2654435761u) >> 16;
    return 0x1 | DIRECTIONS[mixed % (sizeof(DIRECTIONS) / sizeof(DIRECTIONS[0]))];
}

static void finish_trace(void)
{
    HANDLE file = CreateFileA(g_trace_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written = 0;
    if (file != INVALID_HANDLE_VALUE) {
        WriteFile(file, g_trace_rows, g_shared->trace_count * (DWORD)sizeof(TraceRow), &written, NULL);
        CloseHandle(file);
    }
    log_line("trace written: %lu frames, %lu bytes, %s", g_shared->trace_count, written, g_trace_path);
    finish_heap_recording(g_shared->trace_count);
    g_trace_state = TRACE_OFF;
    g_shared->trace_done = 1;
}

// Called once per frame. Returns 1 while the trace is deciding the input.
static int update_trace(unsigned long *input)
{
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);

    // The game spins through empty frames while a restart loads, and how many depends on the
    // speed. So a trace begins at the game's own play counter, not at a hook frame.
    BYTE *game_object = READ_PTR(ADDR_GAME_OBJECT_PTR);
    long game_frame = game_object ? READ_INT(game_object + GAME_OBJECT_FRAME) : -1;
    if (g_trace_state == TRACE_WAIT_FOR_RESET && g_trace_ask_frame != g_shared->frame && player &&
        game_frame >= 1) {
        *(volatile unsigned short *)ADDR_RNG_A = (unsigned short)g_shared->trace_seed_a;
        *(volatile unsigned short *)ADDR_RNG_B = (unsigned short)g_shared->trace_seed_b;
        g_shared->trace_count = 0;
        g_trace_index = 0;
        g_snap_test_pass = 0;
        g_snap_test_taken = 0;
        g_trace_state = TRACE_RECORDING;
        log_line("trace started at frame %lu", g_shared->frame);
        start_heap_recording();
    }
    if (g_trace_state != TRACE_RECORDING) {
        return 0;
    }

    // Only frames where the game really advanced count. Otherwise, loading between stages
    // would use up inputs, and how many depends on how fast the loading thread runs.
    if (game_frame == g_trace_last_game_frame || game_frame <= 0) {
        *input = g_trace_last_input;
        return 1;
    }
    g_trace_last_game_frame = game_frame;

    // Snapshot test: save at trace frame snap_test_at, and after snap_test_len more frames,
    // restore and play the same frames again, snap_test_repeats times. Every pass should match.
    if (g_shared->snap_test_len) {
        unsigned long at = g_shared->snap_test_at, end = at + g_shared->snap_test_len;
        SnapshotStats stats = {0};
        if (g_trace_index == at && !g_snap_test_taken) {
            g_snap_test_taken = snapshots_allowed() && snapshot_take(SNAPSHOT_TEST_SLOT, &stats);
            g_snap_item_count = g_trace_item_count;
            g_snap_item_hash = g_trace_item_hash;
            log_line("snapshot test: taken at trace frame %lu: %s, %lu pages, %lu us, region top %lu", at,
                     g_snap_test_taken ? "ok" : "FAILED", stats.pages, stats.micros, region_top());
        } else if (g_trace_index == end && g_snap_test_taken && g_snap_test_pass < g_shared->snap_test_repeats) {
            g_snap_test_pass++;
            int force_full = g_shared->snap_test_alternate && g_snap_test_pass % 2 == 0;
            int ok = snapshot_restore(SNAPSHOT_TEST_SLOT, force_full, &stats);
            log_line("snapshot test: pass %lu restored: %s, %s, %lu pages, %lu us", g_snap_test_pass,
                     ok ? "ok" : "FAILED", stats.full ? "full" : "changed pages", stats.pages, stats.micros);
            if (g_shared->snap_test_reseed) {
                // Odd replays get one gameplay seed, even replays another.
                unsigned short seed = (unsigned short)(g_snap_test_pass % 2 ? g_shared->snap_test_reseed
                                                                            : g_shared->snap_test_reseed >> 16);
                *(volatile unsigned short *)ADDR_RNG_B = seed;
                log_line("snapshot test: gameplay random number set to %u", seed);
            }
            g_trace_index = at;
            g_trace_item_count = g_snap_item_count;
            g_trace_item_hash = g_snap_item_hash;
            player = READ_PTR(ADDR_PLAYER_PTR);
            game_object = READ_PTR(ADDR_GAME_OBJECT_PTR);
            game_frame = game_object ? READ_INT(game_object + GAME_OBJECT_FRAME) : -1;
            g_trace_last_game_frame = game_frame;
        }
    }

    unsigned long index = g_shared->trace_count;
    unsigned long logical = g_trace_index++;
    TraceRow *row = &g_trace_rows[index];
    row->frame = logical;
    row->game_frame = (unsigned long)game_frame;
    row->input = trace_input(logical);
    row->rng_a = *(volatile unsigned short *)ADDR_RNG_A;
    row->rng_b = *(volatile unsigned short *)ADDR_RNG_B;
    row->player_x = player ? *(float *)(player + PLAYER_X) : 0.0f;
    row->player_y = player ? *(float *)(player + PLAYER_Y) : 0.0f;
    row->player_state = player ? READ_INT(player + PLAYER_STATE) : -1;
    row->score = READ_INT(ADDR_SCORE);
    row->power = READ_INT(ADDR_POWER);
    row->lives = READ_INT(ADDR_LIVES);
    row->stage = READ_INT(ADDR_STAGE);
    hash_bullets(row);
    hash_enemies(row);
    hash_lasers(row);
    if (logical % TRACE_ITEM_INTERVAL == 0) {
        hash_items();
    }
    row->item_count = g_trace_item_count;
    row->item_hash = g_trace_item_hash;
    record_heap_row(index, row->game_frame, row->stage);

    *input = row->input;
    g_trace_last_input = row->input;
    g_shared->trace_count = index + 1;
    if (g_shared->trace_count >= g_shared->trace_frames) {
        finish_trace();
    }
    return 1;
}

#define GAME_CODE_START 0x401000
#define GAME_CODE_END 0x4B1000
#define PROFILE_MAX_STACK_FRAMES 32

static int is_game_code(DWORD address)
{
    return address >= GAME_CODE_START && address < GAME_CODE_END;
}

// Follows the saved frame pointers up the stack to the nearest return address in the game.
// Memory is read with ReadProcessMemory, because a frame pointer might not be valid.
static DWORD find_game_caller(const CONTEXT *context)
{
    if (is_game_code(context->Eip)) {
        return context->Eip;
    }
    DWORD frame = context->Ebp;
    HANDLE self = GetCurrentProcess();
    for (int i = 0; i < PROFILE_MAX_STACK_FRAMES && frame; i++) {
        DWORD pair[2];
        SIZE_T got = 0;
        if (!ReadProcessMemory(self, (void *)frame, pair, sizeof(pair), &got) || got != sizeof(pair)) {
            return 0;
        }
        if (is_game_code(pair[1])) {
            return pair[1];
        }
        if (pair[0] <= frame) {
            return 0;
        }
        frame = pair[0];
    }
    return 0;
}

static DWORD WINAPI profile_thread(void *unused)
{
    (void)unused;
    // The sampler has to keep up with the game, or it would mostly miss the game running.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

    unsigned long capacity = g_shared->profile_ms + 1000;
    ProfileSample *samples = (ProfileSample *)VirtualAlloc(
        NULL, capacity * sizeof(ProfileSample), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!samples) {
        log_line("no memory for the profile");
        g_shared->profile_done = 1;
        return 0;
    }

    unsigned long count = 0;
    DWORD started = GetTickCount();
    while (GetTickCount() - started < g_shared->profile_ms && count < capacity) {
        if (SuspendThread(g_main_thread) != (DWORD)-1) {
            CONTEXT context;
            context.ContextFlags = CONTEXT_CONTROL;
            if (GetThreadContext(g_main_thread, &context)) {
                samples[count].instruction = context.Eip;
                samples[count].game_caller = find_game_caller(&context);
                count++;
            }
            ResumeThread(g_main_thread);
        }
        Sleep(1);
    }

    HANDLE file = CreateFileA(g_profile_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written = 0;
    if (file != INVALID_HANDLE_VALUE) {
        WriteFile(file, samples, count * (DWORD)sizeof(ProfileSample), &written, NULL);
        CloseHandle(file);
    }
    log_line("profile written: %lu samples, %lu bytes", count, written);
    g_shared->profile_samples = count;
    g_shared->profile_done = 1;
    VirtualFree(samples, 0, MEM_RELEASE);
    return 0;
}

// Logs serious exceptions, such as access violations, before the game dies of them: where,
// on which thread, the registers, and the game's return addresses up the stack.
static DWORD g_main_thread_id = 0;
static volatile LONG g_crashes_logged = 0;

static LONG CALLBACK log_exception(EXCEPTION_POINTERS *info)
{
    const EXCEPTION_RECORD *record = info->ExceptionRecord;
    DWORD code = record->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_INT_DIVIDE_BY_ZERO &&
        code != 0xC0000374 /* heap corruption */) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (InterlockedIncrement(&g_crashes_logged) > 5) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const CONTEXT *c = info->ContextRecord;
    char module[MAX_PATH] = "?";
    HMODULE owner = NULL;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)record->ExceptionAddress, &owner)) {
        GetModuleFileNameA(owner, module, sizeof(module));
    }
    log_line("EXCEPTION %08lx at %p in %s, thread %lu (%s), trace frame %lu, pass %lu", code,
             record->ExceptionAddress, module, GetCurrentThreadId(),
             GetCurrentThreadId() == g_main_thread_id ? "main" : "other", g_trace_index, g_snap_test_pass);
    if (code == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2) {
        log_line("  %s address %08lx", record->ExceptionInformation[0] ? "writing" : "reading",
                 (unsigned long)record->ExceptionInformation[1]);
    }
    log_line("  eax %08lx ebx %08lx ecx %08lx edx %08lx esi %08lx edi %08lx ebp %08lx esp %08lx",
             c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
    // Game addresses found on the stack, nearest first: return addresses and some noise.
    char line[512];
    int length = _snprintf(line, sizeof(line) - 1, "  game addresses on the stack:");
    HANDLE self = GetCurrentProcess();
    for (int i = 0, found = 0; i < 512 && found < 16 && length < 480; i++) {
        DWORD value = 0;
        SIZE_T got = 0;
        if (!ReadProcessMemory(self, (void *)(c->Esp + i * 4), &value, 4, &got) || got != 4) {
            break;
        }
        if (is_game_code(value)) {
            length += _snprintf(line + length, sizeof(line) - 1 - length, " %08lx", value);
            found++;
        }
    }
    line[length] = 0;
    log_line("%s", line);
    return EXCEPTION_CONTINUE_SEARCH;
}

static void handle_profile(void)
{
    if (g_profile_started || !g_shared->profile_ms) {
        return;
    }
    g_profile_started = 1;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_main_thread,
                         THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0)) {
        log_line("couldn't get the main thread, error %lu", GetLastError());
        g_shared->profile_done = 1;
        return;
    }
    HANDLE thread = CreateThread(NULL, 0, profile_thread, NULL, 0, NULL);
    if (thread) {
        CloseHandle(thread);
    }
}

static void handle_restart(void)
{
    if (g_shared->restart == g_shared->restart_done || READ_INT(ADDR_GAME_MODE) != GAME_MODE_PLAYING) {
        return;
    }
    g_shared->restart_done = g_shared->restart;
    g_restart_ask_frame = g_shared->frame;
    if (g_shared->ai_fixed_start && g_fixed_state == 0) {
        g_fixed_state = 1;
        g_fixed_ask_frame = g_shared->frame;
    }
    if (g_shared->trace_frames && !g_trace_rows) {
        g_trace_rows = (TraceRow *)VirtualAlloc(NULL, g_shared->trace_frames * sizeof(TraceRow),
                                                MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (g_trace_rows) {
            g_trace_state = TRACE_WAIT_FOR_RESET;
            g_trace_ask_frame = g_shared->frame;
        } else {
            log_line("no memory for the trace");
        }
        if (g_trace_rows && g_shared->heap_stats && !g_heap_rows) {
            g_heap_rows = (HeapRow *)VirtualAlloc(NULL, g_shared->trace_frames * sizeof(HeapRow),
                                                  MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            g_callers = (CallerEntry *)VirtualAlloc(NULL, CALLER_SLOTS * sizeof(CallerEntry),
                                                    MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (!g_heap_rows || !g_callers) {
                log_line("no memory for heap recording");
            }
        }
    }
    *(volatile LONG *)ADDR_NEXT_MODE = GAME_MODE_RESTART;
}

static void patch_bytes(DWORD address, const void *bytes, size_t size)
{
    DWORD old;
    if (VirtualProtect((void *)address, size, PAGE_EXECUTE_READWRITE, &old)) {
        memcpy((void *)address, bytes, size);
        VirtualProtect((void *)address, size, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (void *)address, size);
    }
}

static int __fastcall throttled_anm_update(void *manager)
{
    if (++g_anm_counter % g_shared->anm_every != 0) {
        return 1;
    }
    return ((FrameFunction)ADDR_ANM_UPDATE)(manager);
}

// Replaces a function that takes no stack arguments with: mov eax, 1 / ret.
// Returning 1 tells the update chain to carry on.
static void return_one(DWORD address, const char *name)
{
    static const BYTE RETURN_1[] = {0xB8, 0x01, 0x00, 0x00, 0x00, 0xC3};
    patch_bytes(address, RETURN_1, sizeof(RETURN_1));
    log_line("skip: %s", name);
}

static void apply_skips(void)
{
    if (g_shared->anm_every > 1 && !g_anm_every_applied) {
        // A jump with a 32-bit offset, replacing the game's own jump to the same function.
        BYTE jump[5] = {0xE9};
        *(LONG *)(jump + 1) = (LONG)((BYTE *)throttled_anm_update - ((BYTE *)ADDR_ANM_UPDATE_JUMP + 5));
        patch_bytes(ADDR_ANM_UPDATE_JUMP, jump, sizeof(jump));
        g_anm_every_applied = 1;
        log_line("animation updates every %lu frames", g_shared->anm_every);
    }

    unsigned long wanted = g_shared->skip & ~g_skips_applied;
    if (!wanted) {
        return;
    }
    if (wanted & SKIP_SOUND) {
        // The function takes one stack argument, which it has to remove: ret 4.
        static const BYTE RET_4[] = {0xC2, 0x04, 0x00};
        patch_bytes(ADDR_SOUND_PLAY, RET_4, sizeof(RET_4));
        log_line("skip: sound effects");
    }
    if (wanted & SKIP_ANM_UPDATE) {
        return_one(ADDR_ANM_UPDATE, "animation update");
    }
    if (wanted & SKIP_GUI) {
        return_one(ADDR_GUI_UPDATE, "HUD update");
    }
    if (wanted & SKIP_POPUPS) {
        return_one(ADDR_POPUP_UPDATE, "score popups");
    }
    if (wanted & SKIP_STAGE) {
        return_one(ADDR_STAGE_UPDATE, "stage background");
    }
    if (wanted & SKIP_EFFECTS) {
        return_one(ADDR_EFFECT_UPDATE, "effects");
    }
    if (wanted & SKIP_SCREEN) {
        return_one(0x46C400, "screen effect 1");
        return_one(0x46C970, "screen effect 2");
        return_one(0x46CA90, "screen effect 3");
        return_one(0x46CC50, "screen effect 4");
        return_one(0x46CDA0, "screen effect 5");
        return_one(0x46CF60, "screen effect 6");
    }
    if (wanted & SKIP_RENDER_SETUP) {
        log_line("skip: render setup");
    }
    g_skips_applied |= wanted;
}

static void publish_state(void)
{
    BYTE *game_object = READ_PTR(ADDR_GAME_OBJECT_PTR);
    long game_frame = game_object ? READ_INT(game_object + GAME_OBJECT_FRAME) : -1;
    if (game_frame > 0 && game_frame != g_last_game_frame) {
        g_shared->game_frames++;
    }
    g_shared->stage_frame = game_frame;
    {
        BYTE *manager = READ_PTR(0x4DB544);
        g_shared->boss_present = manager && READ_PTR(manager + 0x5C) ? 1 : 0;
    }
    g_last_game_frame = game_frame;

    g_shared->difficulty = READ_INT(ADDR_DIFFICULTY);
    g_shared->character = READ_INT(ADDR_CHARACTER);
    g_shared->shot = READ_INT(ADDR_SHOT);
    g_shared->stage = READ_INT(ADDR_STAGE);
    g_shared->lives = READ_INT(ADDR_LIVES);

    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    g_shared->player_state = player ? READ_INT(player + PLAYER_STATE) : -1;
    if ((g_shared->invincible != 0) != g_invincible_applied) {
        g_invincible_applied = g_shared->invincible != 0;
        set_invincible(g_invincible_applied);
    }

    BYTE *bullets = READ_PTR(ADDR_BULLET_MANAGER_PTR);
    g_shared->bullets = bullets ? READ_INT(bullets + BULLET_MANAGER_COUNT) : -1;
    g_shared->power = READ_INT(ADDR_POWER);
    g_shared->score = READ_INT(ADDR_SCORE);
    g_shared->bombs = READ_INT(ADDR_BOMBS);
    g_shared->game_mode = READ_INT(ADDR_GAME_MODE);
    g_shared->region_top = region_top();
    g_shared->region_touched = region_touched();
    if (g_shared->restart_ready != g_shared->restart_done &&
        g_shared->frame != g_restart_ask_frame && g_shared->player_state == 1) {
        g_shared->restart_ready = g_shared->restart_done;
    }
}

// One frame with no time checks. Mirrors the game's frame function at 0x46a360, leaving out
// its timing. With SPEED_NO_DRAW, it also leaves out everything after the updates.
static int __fastcall fast_frame(void *window)
{
    void **device = *(void ***)ADDR_D3D_DEVICE_PTR;
    void **vtable = *(void ***)device;

    if (g_shared->speed == SPEED_DRAW || !(g_shared->skip & SKIP_RENDER_SETUP)) {
        ((ThisCall)ADDR_ANM_FLUSH)(READ_PTR(ADDR_ANM_MANAGER_PTR));
        *(DWORD *)ADDR_RENDER_STATE_PTR = ADDR_RENDER_STATE;
        ((SetupRenderState)ADDR_SETUP_RENDER_STATE)((void *)ADDR_RENDER_STATE);
        ((DeviceSetViewport)vtable[D3D_SET_VIEWPORT / 4])(device, READ_PTR(ADDR_RENDER_STATE_PTR) + 0xE0);
    }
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

// The game checks its device with TestCooperativeLevel (function table entry 3) every pass of its
// main loop. On D3DERR_DEVICENOTRESET it releases and recreates its graphics resources, resets
// the device, and sets bit 0x10 of 0x4d9684, which the pause menu (0x448300) opens on. Windows
// can make every Direct3D 9 program lose its device at once, so this froze all the training
// copies together. The wrapper passes the real result through, counts resets, and for testing
// can report a reset when asked.
#define ADDR_WINDOW_FLAGS 0x4D9684
#define WINDOW_FLAG_DEVICE_RESET 0x10
#define D3D_TEST_COOPERATIVE_LEVEL 0x0C
#define D3DERR_DEVICENOTRESET_VALUE ((long)0x88760869)

typedef long(__stdcall *TestCooperativeLevel)(void *device);
static TestCooperativeLevel g_test_cooperative_level;

static long __stdcall hook_test_cooperative_level(void *device)
{
    long result = g_test_cooperative_level(device);
    if (result == 0 && g_shared->test_device_reset) {
        g_shared->test_device_reset--;
        result = D3DERR_DEVICENOTRESET_VALUE;
    }
    if (result == D3DERR_DEVICENOTRESET_VALUE) {
        g_shared->device_resets++;
        log_line("device reset %lu (game frame %ld)", g_shared->device_resets, g_shared->stage_frame);
    }
    return result;
}

static void wrap_test_cooperative_level(void)
{
    void **device = *(void ***)ADDR_D3D_DEVICE_PTR;
    if (g_test_cooperative_level || !device) {
        return;
    }
    // The function table belongs to d3d9.dll; writing it gives this process its own copy.
    void **entry = (void **)((BYTE *)*device + D3D_TEST_COOPERATIVE_LEVEL);
    DWORD old;
    if (VirtualProtect(entry, sizeof(void *), PAGE_READWRITE, &old)) {
        g_test_cooperative_level = (TestCooperativeLevel)*entry;
        *entry = (void *)hook_test_cooperative_level;
        VirtualProtect(entry, sizeof(void *), old, &old);
        log_line("device check wrapped");
    }
    if (!g_no_sound && video_wrap(device)) { // copies for viewing only, never training
        log_line("present wrapped, for recording");
    }
}

// In AI mode, never let a device reset open the pause menu: nothing would close it.
static void block_device_pause(void)
{
    wrap_test_cooperative_level();
    DWORD *flags = (DWORD *)ADDR_WINDOW_FLAGS;
    if (g_shared->mode == MODE_AI && (*flags & WINDOW_FLAG_DEVICE_RESET)) {
        *flags &= ~(DWORD)WINDOW_FLAG_DEVICE_RESET;
        g_shared->pause_blocked++;
        if (g_shared->pause_blocked <= 20) {
            log_line("pause after a device reset blocked (%lu)", g_shared->pause_blocked);
        }
    }
}

#define FRAME_WRAPPER(name, original)                  \
    static int __fastcall name(void *window)           \
    {                                                  \
        block_device_pause();                          \
        if (g_shared->speed == SPEED_NORMAL) {         \
            return ((FrameFunction)(original))(window); \
        }                                              \
        return fast_frame(window);                     \
    }

FRAME_WRAPPER(frame_unlimited, ADDR_FRAME_UNLIMITED)
FRAME_WRAPPER(frame_variant, ADDR_FRAME_VARIANT)
FRAME_WRAPPER(frame_timed, ADDR_FRAME_TIMED)

// Snapshots only work with no sound device. The game reloads sound buffers mid-stage, and
// a restore would point it back at DirectSound buffers it had already released.
static int snapshots_allowed(void)
{
    static int warned = 0;
    if (!g_no_sound && !warned) {
        warned = 1;
        log_line("snapshots refused: they need the nosound launch option");
    }
    return g_no_sound;
}

// With no sound device, takes every command off the game's sound queue and drops it. This is
// what the game's own per-frame sound function does, apart from acting on them.
static void drain_sound_queue(void)
{
    if (READ_INT(ADDR_SOUND_QUEUE) == 0) {
        return;
    }
    int locks = *(volatile BYTE *)ADDR_LOCKS_READY != 0;
    if (locks) {
        EnterCriticalSection((LPCRITICAL_SECTION)ADDR_SOUND_QUEUE_LOCK);
    }
    unsigned long count = 0;
    while (count < SOUND_QUEUE_ENTRIES && READ_INT(ADDR_SOUND_QUEUE + count * SOUND_QUEUE_ENTRY) != 0) {
        count++;
    }
    memset((void *)ADDR_SOUND_QUEUE, 0, SOUND_QUEUE_ENTRIES * SOUND_QUEUE_ENTRY);
    if (locks) {
        LeaveCriticalSection((LPCRITICAL_SECTION)ADDR_SOUND_QUEUE_LOCK);
    }
    g_sound_dropped += count;
    if (++g_sound_drains <= 5) {
        log_line("sound queue: dropped %lu commands (drain %lu)", count, g_sound_drains);
    }
}

// Saves or restores a snapshot when Python asks. Only in AI mode, at the same point in the
// frame as the trace's snapshot test: after the previous input is stored, before the new one.
static void handle_snapshot_request(void)
{
    if (g_shared->snap_request == g_shared->snap_done) {
        return;
    }
    SnapshotStats stats = {0};
    int ok = 0;
    if (!snapshots_allowed()) {
        ok = 0;
    } else if (g_shared->snap_op == SNAP_TAKE) {
        ok = snapshot_take((int)g_shared->snap_slot, &stats);
    } else if (g_shared->snap_op == SNAP_RESTORE) {
        ok = snapshot_restore((int)g_shared->snap_slot, 0, &stats);
        if (ok && g_shared->snap_verify) {
            g_shared->snap_mismatch = snapshot_verify((int)g_shared->snap_slot);
        }
    }
    g_shared->snap_ok = (unsigned long)ok;
    g_shared->snap_pages = stats.pages;
    g_shared->snap_micros = stats.micros;
    g_shared->snap_full = (unsigned long)stats.full;
    log_line("snapshot %s slot %lu: %s, %lu pages, %lu us", g_shared->snap_op == SNAP_TAKE ? "take" : "restore",
             g_shared->snap_slot, ok ? "ok" : "FAILED", stats.pages, stats.micros);
    g_shared->snap_done = g_shared->snap_request;
}

static void update_audit(unsigned long *input);
static void stop_audit_if_cleared(void);

// Runs once per frame, in place of the game's input function, on the game's main thread.
static void __cdecl hook_input(void)
{
    g_main_thread_id = GetCurrentThreadId();
    g_shared->frame++;
    if (g_no_sound) {
        drain_sound_queue();
    }
    g_shared->pong = g_shared->ping;
    publish_state();
    apply_skips();
    handle_restart();
    handle_profile();

    if (g_mute_pending) {
        g_mute_pending = 0;
        mute_audio(g_mute);
    }

    if (g_shared->mode != MODE_AI) {
        stop_audit_if_cleared();
        ((InputFunction)ADDR_INPUT_FUNCTION)();
        return;
    }

    // The same steps as the end of the game's input function, without reading any devices.
    unsigned long *current = (unsigned long *)ADDR_INPUT_CURRENT;
    *(unsigned long *)ADDR_INPUT_PREVIOUS = *current;
    unsigned long input = g_shared->input;
    handle_snapshot_request();
    update_ai(&input);
    update_trace(&input);
    update_audit(&input);
    *current = input;
    ((InputUpdate)ADDR_INPUT_UPDATE)(current);
}

// Look-ahead audit (audit.c): on while Python keeps `audit` set; the report is written when it's
// cleared, and every minute of game time meanwhile. 1 running, -1 couldn't start.
static int g_audit = 0;

// Stops the audit once Python clears `audit`, whatever the mode, so the final report is written.
static void stop_audit_if_cleared(void)
{
    if (g_shared->audit || g_audit == 0) return;
    if (g_audit == 1) {
        audit_stop();
        g_shared->audit_reports = audit_reports();
        log_line("audit: stopped after %lu frames, report written %lu times", audit_frames(), audit_reports());
    }
    g_audit = 0;
}

static void update_audit(unsigned long *input)
{
    stop_audit_if_cleared();
    if (!g_shared->audit) return;
    if (g_audit == 0) {
        g_audit = audit_start(g_log_path, g_shared->audit_seed, (int)g_shared->audit) ? 1 : -1;
        log_line("audit: %s (seed %lu)", g_audit == 1 ? "started" : "could NOT start", g_shared->audit_seed);
    }
    if (g_audit != 1) return;
    BYTE *game_object = READ_PTR(ADDR_GAME_OBJECT_PTR);
    long frame = game_object ? READ_INT(game_object + GAME_OBJECT_FRAME) : -1;
    *input = audit_frame(READ_INT(ADDR_STAGE), frame, *input);
    g_shared->audit_frames = audit_frames();
    g_shared->audit_reports = audit_reports();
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
    DWORD created = GetLastError();
    g_shared = (SharedBlock *)MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedBlock));
    if (!g_shared) {
        log_line("MapViewOfFile failed, error %lu", GetLastError());
        return 0;
    }
    if (created == ERROR_ALREADY_EXISTS) {
        // A tool still holds the block of an earlier game that had this process id: start clean,
        // or its old settings (frame count, AI started, setup done) would act on this game.
        memset((void *)g_shared, 0, sizeof(SharedBlock));
        log_line("shared block existed from an earlier game with this process id: cleared");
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
    AddVectoredExceptionHandler(1, log_exception);
    patch_heap_imports();

    if (patch_import("KERNEL32.dll", "CreateMutexA", hook_create_mutex, NULL)) {
        log_line("CreateMutexA import replaced");
    } else {
        log_line("CreateMutexA import NOT found, so only one copy can run");
    }

    char mute[8];
    g_mute = GetEnvironmentVariableA("TOUHOU_HOOK_MUTE", mute, sizeof(mute)) > 0;
    g_no_sound = GetEnvironmentVariableA("TOUHOU_HOOK_NOSOUND", mute, sizeof(mute)) > 0;
    g_mute_pending = g_mute || !g_no_sound;
    if (g_no_sound) {
        if (patch_import_ordinal("DSOUND.dll", DSOUND_CREATE8_ORDINAL, hook_dsound_create8)) {
            log_line("no sound device: DirectSoundCreate8 replaced");
            patch_music_functions();
        } else {
            log_line("DirectSoundCreate8 import NOT found, so sound stays on and snapshots are refused");
            g_no_sound = 0;
        }
    }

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
