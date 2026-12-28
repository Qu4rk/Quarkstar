/* Quarkstar guest heap allocator (C runtime).
 * Original code; no game data. Port of runtime/executor.py GuestExecutor
 * allocator: 8-byte-aligned bump allocation, free-block reuse with splitting,
 * and sparse chunk growth when the current arena is full.
 */
#ifndef QS_HEAP_H
#define QS_HEAP_H

#include <stdint.h>

#include "qs_loader.h"

/* Keep guest heap pointers below 0x80000000: the guest copies touch
   pointers into 64-bit ids and compares them with sign-extended 32-bit
   values. Addresses with bit 31 set fail that comparison. */
#define QS_HEAP_DEFAULT_GROW_BASE 0x19000000u
#define QS_HEAP_DEFAULT_GROW_LIMIT 0x7f000000u
#define QS_HEAP_DEFAULT_GROW_CHUNK 0x04000000u

typedef struct QsHeapBlock {
    uint32_t addr;
    uint32_t size;
} QsHeapBlock;

typedef struct QsHeapFree {
    uint32_t addr;
    uint32_t size;
} QsHeapFree;

typedef struct QsHeap {
    QsGuestMemory *mem;
    uint32_t base;
    uint32_t size;
    uint32_t next;
    uint32_t grow_base;
    uint32_t grow_next;
    uint32_t grow_limit;
    uint32_t grow_chunk;
    QsHeapBlock *blocks;
    uint32_t block_count;
    uint32_t block_cap;
    uint32_t *block_index;
    uint32_t block_index_cap;
    uint32_t block_index_tombstones;
    QsHeapFree *free_list;
    uint32_t free_count;
    uint32_t free_cap;
    uint32_t alloc_calls;
    uint32_t free_calls;
    uint32_t grow_calls;
    uint32_t compact_threshold;
} QsHeap;

/* Map the initial heap region [base, base+size) with read/write access. */
int qs_heap_init(QsHeap *h, QsGuestMemory *mem, uint32_t base, uint32_t size);
void qs_heap_destroy(QsHeap *h);

/* Allocate `size` bytes aligned to `align` (minimum 8-byte alignment for
 * sized blocks). Returns 0 and sets err on failure. */
uint32_t qs_heap_alloc(QsHeap *h, uint32_t size, uint32_t align, int *err);
/* Release a tracked allocation; unknown addresses are ignored. */
int qs_heap_free(QsHeap *h, uint32_t addr);
/* Number of live tracked blocks and total live bytes. */
uint32_t qs_heap_live_bytes(const QsHeap *h);

#endif
