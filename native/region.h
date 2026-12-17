// All of the game's heap memory, in one region the hook owns, plus snapshots of it.
// See docs/notes/hook.md.

#ifndef REGION_H
#define REGION_H

#include <windows.h>

#define SNAPSHOT_SLOTS 16

typedef void (*RegionLog)(const char *format, ...);

typedef struct {
    unsigned long pages;  // region pages copied or zeroed
    unsigned long micros; // time taken
    int full;             // 1 if the whole used region was copied, not just changed pages
} SnapshotStats;

// Reserves the region and sets the game's writable globals to save with it. Bytes from
// keep_start for keep_size inside them are never restored. Returns 0 on failure.
int region_init(SIZE_T reserve, DWORD data_start, DWORD data_size, DWORD keep_start, DWORD keep_size,
                RegionLog log);

int region_owns(const void *block);
void *region_alloc(SIZE_T size, int zero);
void region_free(void *block);
// Returns NULL, leaving the block as it was, if in_place_only and it can't grow in place.
void *region_realloc(void *block, SIZE_T size, int zero, int in_place_only);
SIZE_T region_size(const void *block);

unsigned long region_top(void);     // bytes in use up to the last block, allocator header included
unsigned long region_touched(void); // the highest top has ever been

// Both run on the game's main thread, between frames. Return 1 on success.
int snapshot_take(int slot, SnapshotStats *stats);
int snapshot_restore(int slot, int force_full, SnapshotStats *stats);
// For tests: compares the region and the game's globals with a snapshot. Returns the number of
// pages that differ (.data counts as one), 0 when the restore was exact.
unsigned long snapshot_verify(int slot);

#endif
