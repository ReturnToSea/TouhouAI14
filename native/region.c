// All of the game's heap memory, in one region the hook owns, plus snapshots of it.
// See docs/notes/hook.md.
//
// The game's HeapAlloc, HeapFree, HeapReAlloc and HeapSize calls come here instead of to
// Windows. Because every game object then lives in one range of addresses, and the allocator's
// own bookkeeping lives at the start of that range, copying the range (plus the game's .data)
// captures the whole game, and copying it back restores it exactly, pointers and all.
//
// The allocator: blocks with a 16-byte header, kept in address order. Free blocks merge with
// free neighbours, and sit in lists by size. A free block is never the last block: freeing
// the last block hands its space back to the top instead.

#include "region.h"

#include <string.h>

#define ALIGN 16
#define HEADER 16
#define MIN_BLOCK 32
#define IN_USE 1u
#define SIZE_MASK (~(DWORD)(ALIGN - 1))
#define SMALL_BINS 128 // one exact size each, below 2,048 bytes
#define LARGE_BINS 24  // one per power of two from 2,048 bytes up
#define BINS (SMALL_BINS + LARGE_BINS)
#define COMMIT_STEP (1024 * 1024)
#define PAGE 4096

typedef struct Block {
    DWORD prev_size; // size of the block before this one, or 0 for the first
    DWORD size;      // whole block, header included, plus IN_USE
    DWORD requested; // what the game asked for, returned by HeapSize
    DWORD unused;
    // Free blocks only, in place of the game's data:
    struct Block *next;
    struct Block *prev;
} Block;

// At the start of the region, so a snapshot restores it with everything else.
typedef struct {
    DWORD top;  // offset where unused space starts
    DWORD last; // offset of the last block, or 0 if there are none
    Block *bins[BINS];
} State;

typedef struct {
    BYTE *region; // copy of the region, up to length
    DWORD length;
    DWORD capacity;
    BYTE *data; // copy of the game's .data
} Snapshot;

static RegionLog g_log;
static CRITICAL_SECTION g_lock;
static BYTE *g_base;
static SIZE_T g_reserve;
static DWORD g_committed;
static DWORD g_touched;
static State *g_state;
static DWORD g_first; // offset of the first block
static BYTE *g_data;
static DWORD g_data_size, g_keep_offset, g_keep_size;
static Snapshot g_snapshots[SNAPSHOT_SLOTS];
static int g_loaded = -1; // the snapshot the region last matched, for copying changed pages only
static void **g_dirty;    // page addresses from GetWriteWatch
// Pages that differ between two snapshots, by slot pair (lower slot first).
typedef struct {
    DWORD *pages;
    DWORD count;
    int ready;
} DiffList;
static DiffList g_diffs[SNAPSHOT_SLOTS][SNAPSHOT_SLOTS];
static BYTE *g_marks;      // one byte per region page, for building a page set without repeats
static DWORD *g_scratch;   // page indices
static DWORD *g_pending;   // pages another thread changed during the last restore's copy
static DWORD g_pending_count = 0;

static void fatal(const char *what, SIZE_T size)
{
    g_log("REGION FULL OR BROKEN: %s, size %lu, top %lu of %lu bytes. Stopping the game.", what,
          (unsigned long)size, g_state ? g_state->top : 0, (unsigned long)g_reserve);
    ExitProcess(3);
}

static Block *at(DWORD offset) { return (Block *)(g_base + offset); }
static DWORD offset_of(const Block *block) { return (DWORD)((const BYTE *)block - g_base); }
static DWORD size_of(const Block *block) { return block->size & SIZE_MASK; }
static int in_use(const Block *block) { return (block->size & IN_USE) != 0; }

static int bin_of(DWORD size)
{
    if (size < SMALL_BINS * ALIGN) {
        return (int)(size / ALIGN);
    }
    int power = 0;
    for (DWORD s = size / (SMALL_BINS * ALIGN); s > 1; s >>= 1) {
        power++;
    }
    return SMALL_BINS + (power < LARGE_BINS ? power : LARGE_BINS - 1);
}

static void unlink_free(Block *block)
{
    if (block->prev) {
        block->prev->next = block->next;
    } else {
        g_state->bins[bin_of(size_of(block))] = block->next;
    }
    if (block->next) {
        block->next->prev = block->prev;
    }
}

static void insert_free(Block *block)
{
    Block **head = &g_state->bins[bin_of(size_of(block))];
    block->prev = NULL;
    block->next = *head;
    if (*head) {
        (*head)->prev = block;
    }
    *head = block;
}

static Block *next_of(Block *block)
{
    DWORD end = offset_of(block) + size_of(block);
    return end < g_state->top ? at(end) : NULL;
}

static Block *prev_of(Block *block)
{
    return block->prev_size ? (Block *)((BYTE *)block - block->prev_size) : NULL;
}

static void grow_top(DWORD new_top, SIZE_T asked)
{
    if (new_top > g_reserve || new_top < g_state->top) {
        fatal("no room", asked);
    }
    if (new_top > g_committed) {
        DWORD target = (new_top + COMMIT_STEP - 1) / COMMIT_STEP * COMMIT_STEP;
        if (target > g_reserve) {
            target = (DWORD)g_reserve;
        }
        if (!VirtualAlloc(g_base + g_committed, target - g_committed, MEM_COMMIT, PAGE_READWRITE)) {
            fatal("commit failed", asked);
        }
        g_committed = target;
    }
    g_state->top = new_top;
    if (new_top > g_touched) {
        g_touched = new_top;
    }
}

// Frees a block, merging it with free neighbours or the top.
static void release(Block *block)
{
    block->size = size_of(block);
    Block *next = next_of(block);
    if (next && !in_use(next)) {
        unlink_free(next);
        block->size += size_of(next);
    }
    Block *prev = prev_of(block);
    if (prev && !in_use(prev)) {
        unlink_free(prev);
        prev->size = size_of(prev) + size_of(block);
        block = prev;
    }
    if (offset_of(block) + size_of(block) == g_state->top) {
        g_state->top = offset_of(block);
        prev = prev_of(block);
        g_state->last = prev ? offset_of(prev) : 0;
        return;
    }
    next = next_of(block);
    next->prev_size = size_of(block);
    insert_free(block);
}

// Cuts a block in use down to size, freeing the rest if it's big enough to be a block.
static void trim(Block *block, DWORD size)
{
    DWORD whole = size_of(block);
    if (whole - size < MIN_BLOCK) {
        return;
    }
    block->size = size | IN_USE;
    Block *rest = at(offset_of(block) + size);
    rest->prev_size = size;
    rest->size = whole - size;
    if (g_state->last == offset_of(block)) {
        g_state->last = offset_of(rest);
    }
    release(rest);
}

static DWORD block_size_for(SIZE_T size)
{
    if (size > 0x7FFF0000) {
        fatal("request too big", size);
    }
    DWORD need = ((DWORD)size + HEADER + ALIGN - 1) & SIZE_MASK;
    return need < MIN_BLOCK ? MIN_BLOCK : need;
}

static Block *find_free(DWORD need)
{
    for (int bin = bin_of(need); bin < BINS; bin++) {
        Block *best = NULL;
        for (Block *block = g_state->bins[bin]; block; block = block->next) {
            DWORD size = size_of(block);
            if (size >= need && (!best || size < size_of(best))) {
                best = block;
                if (size == need || bin < SMALL_BINS) {
                    break;
                }
            }
        }
        if (best) {
            return best;
        }
    }
    return NULL;
}

static void *alloc_locked(SIZE_T size, int zero)
{
    DWORD need = block_size_for(size);
    Block *block = find_free(need);
    if (block) {
        unlink_free(block);
        block->size |= IN_USE;
        trim(block, need);
    } else {
        DWORD offset = g_state->top;
        grow_top(offset + need, size);
        block = at(offset);
        block->prev_size = g_state->last ? size_of(at(g_state->last)) : 0;
        block->size = need | IN_USE;
        g_state->last = offset;
    }
    block->requested = (DWORD)size;
    void *data = (BYTE *)block + HEADER;
    if (zero) {
        memset(data, 0, size);
    }
    return data;
}

int region_init(SIZE_T reserve, DWORD data_start, DWORD data_size, DWORD keep_start, DWORD keep_size,
                RegionLog log)
{
    g_log = log;
    InitializeCriticalSection(&g_lock);
    g_base = (BYTE *)VirtualAlloc(NULL, reserve, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE);
    if (!g_base) {
        log("region: couldn't reserve %lu bytes, error %lu", (unsigned long)reserve, GetLastError());
        return 0;
    }
    g_dirty = (void **)VirtualAlloc(NULL, (reserve / PAGE) * sizeof(void *), MEM_COMMIT | MEM_RESERVE,
                                    PAGE_READWRITE);
    if (!g_dirty) {
        log("region: no memory for the page list");
        return 0;
    }
    DWORD region_pages = (DWORD)(reserve / PAGE);
    g_marks = (BYTE *)VirtualAlloc(NULL, region_pages, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_scratch = (DWORD *)VirtualAlloc(NULL, region_pages * sizeof(DWORD), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pending = (DWORD *)VirtualAlloc(NULL, region_pages * sizeof(DWORD), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_marks || !g_scratch || !g_pending) {
        log("region: no memory for the page sets");
        return 0;
    }
    g_reserve = reserve;
    // Blocks start on 16-byte boundaries and headers are 16 bytes, so the game's data is
    // 16-byte aligned too. Windows' heap only promises 8.
    g_first = (sizeof(State) + ALIGN - 1) & SIZE_MASK;
    if (!VirtualAlloc(g_base, COMMIT_STEP, MEM_COMMIT, PAGE_READWRITE)) {
        log("region: couldn't commit, error %lu", GetLastError());
        return 0;
    }
    g_committed = COMMIT_STEP;
    g_state = (State *)g_base;
    g_state->top = g_first;
    g_state->last = 0;
    g_touched = g_first;
    g_data = (BYTE *)data_start;
    g_data_size = data_size;
    g_keep_offset = keep_start - data_start;
    g_keep_size = keep_size;
    log("region reserved: %lu bytes at %p", (unsigned long)reserve, g_base);
    return 1;
}

int region_owns(const void *block)
{
    return g_base && (const BYTE *)block >= g_base && (const BYTE *)block < g_base + g_reserve;
}

static Block *header_of(const void *data, const char *caller)
{
    Block *block = (Block *)((BYTE *)data - HEADER);
    if (!in_use(block) || offset_of(block) < g_first || offset_of(block) >= g_state->top) {
        fatal(caller, (SIZE_T)data);
    }
    return block;
}

void *region_alloc(SIZE_T size, int zero)
{
    EnterCriticalSection(&g_lock);
    void *data = alloc_locked(size, zero);
    LeaveCriticalSection(&g_lock);
    return data;
}

void region_free(void *data)
{
    EnterCriticalSection(&g_lock);
    release(header_of(data, "free of a bad block"));
    LeaveCriticalSection(&g_lock);
}

void *region_realloc(void *data, SIZE_T size, int zero, int in_place_only)
{
    if (!data) {
        return in_place_only ? NULL : region_alloc(size, zero);
    }
    EnterCriticalSection(&g_lock);
    Block *block = header_of(data, "realloc of a bad block");
    DWORD old_requested = block->requested;
    DWORD need = block_size_for(size);
    DWORD have = size_of(block);
    void *result = data;

    if (need <= have) {
        trim(block, need);
    } else if (offset_of(block) == g_state->last) {
        grow_top(offset_of(block) + need, size);
        block->size = need | IN_USE;
    } else {
        Block *next = next_of(block);
        if (next && !in_use(next) && have + size_of(next) >= need) {
            // A free block is never the last, so there's always a block after it.
            unlink_free(next);
            Block *after = next_of(next);
            block->size = (have + size_of(next)) | IN_USE;
            after->prev_size = size_of(block);
            trim(block, need);
        } else if (in_place_only) {
            result = NULL;
        } else {
            result = alloc_locked(size, 0);
            memcpy(result, data, old_requested < size ? old_requested : size);
            release(header_of(data, "realloc of a bad block"));
            block = header_of(result, "realloc result");
        }
    }
    if (result) {
        block->requested = (DWORD)size;
        if (zero && size > old_requested) {
            memset((BYTE *)result + old_requested, 0, size - old_requested);
        }
    }
    LeaveCriticalSection(&g_lock);
    return result;
}

SIZE_T region_size(const void *data)
{
    EnterCriticalSection(&g_lock);
    SIZE_T size = header_of(data, "size of a bad block")->requested;
    LeaveCriticalSection(&g_lock);
    return size;
}

unsigned long region_top(void) { return g_state ? g_state->top : 0; }
unsigned long region_touched(void) { return g_touched; }

static unsigned long micros_since(LARGE_INTEGER start)
{
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return (unsigned long)((now.QuadPart - start.QuadPart) * 1000000 / frequency.QuadPart);
}

static void forget_diffs(int slot);

int snapshot_take(int slot, SnapshotStats *stats)
{
    if (slot < 0 || slot >= SNAPSHOT_SLOTS || !g_base) {
        return 0;
    }
    LARGE_INTEGER start;
    QueryPerformanceCounter(&start);
    EnterCriticalSection(&g_lock);
    Snapshot *snapshot = &g_snapshots[slot];
    // Everything above g_touched has never been written, so it's still zero, and needn't be saved.
    DWORD length = (g_touched + PAGE - 1) / PAGE * PAGE;
    if (snapshot->capacity < length) {
        if (snapshot->region) {
            VirtualFree(snapshot->region, 0, MEM_RELEASE);
        }
        // Room to grow, so a later snapshot in this slot doesn't have to reallocate.
        DWORD capacity = length + 16 * COMMIT_STEP;
        snapshot->region = (BYTE *)VirtualAlloc(NULL, capacity, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        snapshot->capacity = snapshot->region ? capacity : 0;
    }
    if (!snapshot->data) {
        snapshot->data = (BYTE *)VirtualAlloc(NULL, g_data_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    }
    if (!snapshot->region || !snapshot->data) {
        // The slot is empty now: nothing may treat it as holding what it held before.
        snapshot->length = 0;
        forget_diffs(slot);
        if (g_loaded == slot) g_loaded = -1;
        LeaveCriticalSection(&g_lock);
        g_log("snapshot %d: no memory for %lu bytes", slot, length);
        return 0;
    }
    forget_diffs(slot);
    // Reset before copying: a page another thread writes during the copy stays marked, so a
    // restore copies it back (after the copy, that write went unrecorded).
    ResetWriteWatch(g_base, g_reserve);
    memcpy(snapshot->region, g_base, length);
    snapshot->length = length;
    memcpy(snapshot->data, g_data, g_data_size);
    // The region now matches this snapshot. Pages written from the reset on are what a restore
    // has to copy back.
    g_pending_count = 0;
    g_loaded = slot;
    LeaveCriticalSection(&g_lock);
    if (stats) {
        stats->pages = length / PAGE;
        stats->micros = micros_since(start);
        stats->full = 1;
    }
    return 1;
}

// The page contents a snapshot gives: its copy below its length, zero above (never written).
static const BYTE g_zero_page[PAGE] = {0};
static const BYTE *snapshot_page(const Snapshot *snapshot, DWORD index)
{
    DWORD offset = index * PAGE;
    return offset < snapshot->length ? snapshot->region + offset : g_zero_page;
}

static void forget_diffs(int slot)
{
    for (int other = 0; other < SNAPSHOT_SLOTS; other++) {
        DiffList *lists[2] = {&g_diffs[slot][other], &g_diffs[other][slot]};
        for (int i = 0; i < 2; i++) {
            if (lists[i]->pages) {
                VirtualFree(lists[i]->pages, 0, MEM_RELEASE);
            }
            lists[i]->pages = NULL;
            lists[i]->count = 0;
            lists[i]->ready = 0;
        }
    }
}

// The pages where two snapshots differ, worked out the first time they're needed and kept until
// either slot is saved again. Returns NULL if there's no memory for the list.
static const DiffList *diff_between(int a, int b)
{
    DiffList *list = &g_diffs[a < b ? a : b][a < b ? b : a];
    if (list->ready) {
        return list;
    }
    const Snapshot *sa = &g_snapshots[a], *sb = &g_snapshots[b];
    DWORD pages = (sa->length > sb->length ? sa->length : sb->length) / PAGE;
    DWORD count = 0;
    for (DWORD i = 0; i < pages; i++) {
        if (memcmp(snapshot_page(sa, i), snapshot_page(sb, i), PAGE) != 0) {
            g_scratch[count++] = i;
        }
    }
    list->pages = count ? (DWORD *)VirtualAlloc(NULL, count * sizeof(DWORD), MEM_COMMIT | MEM_RESERVE,
                                                PAGE_READWRITE)
                        : NULL;
    if (count && !list->pages) {
        return NULL;
    }
    if (count) {
        memcpy(list->pages, g_scratch, count * sizeof(DWORD));
    }
    list->count = count;
    list->ready = 1;
    g_log("snapshot pages differing between slots %d and %d: %lu of %lu", a, b, count, pages);
    return list;
}

static void mark(DWORD index, DWORD *count)
{
    if (!g_marks[index]) {
        g_marks[index] = 1;
        g_scratch[(*count)++] = index;
    }
}

int snapshot_restore(int slot, int force_full, SnapshotStats *stats)
{
    if (slot < 0 || slot >= SNAPSHOT_SLOTS || !g_snapshots[slot].length) {
        return 0;
    }
    LARGE_INTEGER start;
    QueryPerformanceCounter(&start);
    EnterCriticalSection(&g_lock);
    const Snapshot *snapshot = &g_snapshots[slot];
    DWORD end = (g_touched + PAGE - 1) / PAGE * PAGE;
    unsigned long pages = 0;
    int full = force_full || g_loaded < 0;

    // Pages the game wrote since the region last matched a snapshot.
    ULONG_PTR count = g_reserve / PAGE;
    ULONG granularity = 0;
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, g_base, end, g_dirty, &count, &granularity) != 0) {
        full = 1;
    }
    const DiffList *diff = NULL;
    if (!full && g_loaded != slot) {
        diff = diff_between(g_loaded, slot);
        if (!diff) {
            full = 1;
        }
    }
    if (full) {
        memcpy(g_base, snapshot->region, snapshot->length);
        if (end > snapshot->length) {
            memset(g_base + snapshot->length, 0, end - snapshot->length);
        }
        pages = end / PAGE;
        g_pending_count = 0;
    } else {
        // Copy back: pages written since, pages left over from the last restore, and pages where
        // the loaded snapshot and this one differ.
        DWORD n = 0;
        for (ULONG_PTR i = 0; i < count; i++) {
            mark((DWORD)(((BYTE *)g_dirty[i] - g_base) / PAGE), &n);
        }
        for (DWORD i = 0; i < g_pending_count; i++) {
            mark(g_pending[i], &n);
        }
        if (diff) {
            for (DWORD i = 0; i < diff->count; i++) {
                if (diff->pages[i] * PAGE < end) {
                    mark(diff->pages[i], &n);
                }
            }
        }
        for (DWORD i = 0; i < n; i++) {
            memcpy(g_base + g_scratch[i] * PAGE, snapshot_page(snapshot, g_scratch[i]), PAGE);
            g_marks[g_scratch[i]] = 0;
        }
        pages = n;
    }
    // This restore's own writes are now listed as written. Keep only pages that still differ
    // from the snapshot: another thread wrote them during the copy. Normally none. Anything
    // written after this point is caught by the write watch as usual.
    count = g_reserve / PAGE;
    g_pending_count = 0;
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, g_base, end, g_dirty, &count, &granularity) == 0) {
        for (ULONG_PTR i = 0; i < count; i++) {
            DWORD index = (DWORD)(((BYTE *)g_dirty[i] - g_base) / PAGE);
            if (memcmp(g_base + index * PAGE, snapshot_page(snapshot, index), PAGE) != 0) {
                g_pending[g_pending_count++] = index;
            }
        }
    } else {
        g_loaded = -1; // can't tell what changed: the next restore copies everything
    }
    // The game's globals, leaving out its locks, which other threads may hold.
    memcpy(g_data, snapshot->data, g_keep_offset);
    memcpy(g_data + g_keep_offset + g_keep_size, snapshot->data + g_keep_offset + g_keep_size,
           g_data_size - g_keep_offset - g_keep_size);
    if (g_loaded != -1 || full) {
        g_loaded = slot;
    }
    if (g_pending_count) {
        g_log("snapshot restore: %lu pages changed by another thread during the copy", g_pending_count);
    }
    LeaveCriticalSection(&g_lock);
    if (stats) {
        stats->pages = pages;
        stats->micros = micros_since(start);
        stats->full = full;
    }
    return 1;
}

unsigned long snapshot_verify(int slot)
{
    if (slot < 0 || slot >= SNAPSHOT_SLOTS || !g_snapshots[slot].length) {
        return 0xFFFFFFFF;
    }
    EnterCriticalSection(&g_lock);
    const Snapshot *snapshot = &g_snapshots[slot];
    DWORD end = (g_touched + PAGE - 1) / PAGE * PAGE;
    if (snapshot->length > end) {
        end = snapshot->length;
    }
    unsigned long wrong = 0;
    for (DWORD i = 0; i < end / PAGE; i++) {
        if (memcmp(g_base + i * PAGE, snapshot_page(snapshot, i), PAGE) != 0) {
            if (wrong < 5) {
                g_log("snapshot verify slot %d: page %lu differs", slot, i);
            }
            wrong++;
        }
    }
    if (memcmp(g_data, snapshot->data, g_keep_offset) != 0 ||
        memcmp(g_data + g_keep_offset + g_keep_size, snapshot->data + g_keep_offset + g_keep_size,
               g_data_size - g_keep_offset - g_keep_size) != 0) {
        g_log("snapshot verify slot %d: .data differs", slot);
        wrong++;
    }
    LeaveCriticalSection(&g_lock);
    return wrong;
}
