/* Quarkstar guest heap allocator implementation. */
#include "qs_heap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QS_HEAP_MAP_TOMB 0xFFFFFFFFu

static uint32_t qs_heap_map_hash(uint32_t addr) {
    uint32_t x = addr;
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

static int qs_heap_map_rehash(QsHeap *h, uint32_t new_cap) {
    uint32_t *tab;
    uint32_t i;
    if (new_cap == 0u || (new_cap & (new_cap - 1u)) != 0u) {
        return QS_ERR_ARG;
    }
    tab = (uint32_t *)calloc((size_t)new_cap, sizeof *tab);
    if (tab == NULL) {
        return QS_ERR_NOMEM;
    }
    for (i = 0u; i < h->block_count; i++) {
        uint32_t slot = qs_heap_map_hash(h->blocks[i].addr) & (new_cap - 1u);
        while (tab[slot] != 0u) {
            slot = (slot + 1u) & (new_cap - 1u);
        }
        tab[slot] = i + 1u;
    }
    free(h->block_index);
    h->block_index = tab;
    h->block_index_cap = new_cap;
    h->block_index_tombstones = 0u;
    return QS_OK;
}

static int qs_heap_map_find(const QsHeap *h, uint32_t addr, uint32_t *out_index) {
    uint32_t mask, slot;
    if (h->block_index_cap == 0u || h->block_index == NULL) {
        return 0;
    }
    mask = h->block_index_cap - 1u;
    slot = qs_heap_map_hash(addr) & mask;
    for (;;) {
        uint32_t v = h->block_index[slot];
        if (v == 0u) {
            return 0;
        }
        if (v != QS_HEAP_MAP_TOMB && h->blocks[v - 1u].addr == addr) {
            if (out_index != NULL) {
                *out_index = v - 1u;
            }
            return 1;
        }
        slot = (slot + 1u) & mask;
    }
}

static int qs_heap_map_add(QsHeap *h, uint32_t addr, uint32_t index) {
    uint32_t mask, slot;
    uint64_t used = (uint64_t)h->block_count +
                    (uint64_t)h->block_index_tombstones;
    if (h->block_index_cap == 0u || h->block_index == NULL ||
        used * 10u >= (uint64_t)h->block_index_cap * 7u) {
        uint32_t new_cap;
        int st;
        if (h->block_index_cap == 0u) {
            new_cap = 64u;
        } else if ((uint64_t)h->block_count * 10u >=
                   (uint64_t)h->block_index_cap * 6u) {
            new_cap = h->block_index_cap * 2u;
        } else {
            new_cap = h->block_index_cap;
        }
        st = qs_heap_map_rehash(h, new_cap);
        if (st != QS_OK) {
            return st;
        }
        return QS_OK;
    }
    mask = h->block_index_cap - 1u;
    slot = qs_heap_map_hash(addr) & mask;
    for (;;) {
        uint32_t v = h->block_index[slot];
        if (v == 0u || v == QS_HEAP_MAP_TOMB) {
            if (v == QS_HEAP_MAP_TOMB && h->block_index_tombstones > 0u) {
                h->block_index_tombstones--;
            }
            h->block_index[slot] = index + 1u;
            return QS_OK;
        }
        slot = (slot + 1u) & mask;
    }
}

static void qs_heap_map_remove(QsHeap *h, uint32_t addr) {
    uint32_t mask, slot;
    if (h->block_index_cap == 0u || h->block_index == NULL) {
        return;
    }
    mask = h->block_index_cap - 1u;
    slot = qs_heap_map_hash(addr) & mask;
    for (;;) {
        uint32_t v = h->block_index[slot];
        if (v == 0u) {
            return;
        }
        if (v != QS_HEAP_MAP_TOMB && h->blocks[v - 1u].addr == addr) {
            h->block_index[slot] = QS_HEAP_MAP_TOMB;
            h->block_index_tombstones++;
            return;
        }
        slot = (slot + 1u) & mask;
    }
}

static void qs_heap_map_update(QsHeap *h, uint32_t addr, uint32_t index) {
    uint32_t mask, slot;
    if (h->block_index_cap == 0u || h->block_index == NULL) {
        return;
    }
    mask = h->block_index_cap - 1u;
    slot = qs_heap_map_hash(addr) & mask;
    for (;;) {
        uint32_t v = h->block_index[slot];
        if (v == 0u) {
            return;
        }
        if (v != QS_HEAP_MAP_TOMB && h->blocks[v - 1u].addr == addr) {
            h->block_index[slot] = index + 1u;
            return;
        }
        slot = (slot + 1u) & mask;
    }
}

static int qs_heap_push_block(QsHeap *h, uint32_t addr, uint32_t size) {
    if (h->block_count == h->block_cap) {
        uint32_t cap = h->block_cap == 0u ? 64u : h->block_cap * 2u;
        QsHeapBlock *p;
        if (cap < h->block_cap) {
            return QS_ERR_TOO_MANY;
        }
        p = (QsHeapBlock *)realloc(h->blocks, (size_t)cap * sizeof *p);
        if (p == NULL) {
            return QS_ERR_NOMEM;
        }
        h->blocks = p;
        h->block_cap = cap;
    }
    h->blocks[h->block_count].addr = addr;
    h->blocks[h->block_count].size = size;
    h->block_count++;
    if (qs_heap_map_add(h, addr, h->block_count - 1u) != QS_OK) {
        h->block_count--;
        return QS_ERR_NOMEM;
    }
    return QS_OK;
}

static int qs_heap_push_free(QsHeap *h, uint32_t addr, uint32_t size) {
    if (h->free_count == h->free_cap) {
        uint32_t cap = h->free_cap == 0u ? 64u : h->free_cap * 2u;
        QsHeapFree *p;
        if (cap < h->free_cap) {
            return QS_ERR_TOO_MANY;
        }
        p = (QsHeapFree *)realloc(h->free_list, (size_t)cap * sizeof *p);
        if (p == NULL) {
            return QS_ERR_NOMEM;
        }
        h->free_list = p;
        h->free_cap = cap;
    }
    h->free_list[h->free_count].addr = addr;
    h->free_list[h->free_count].size = size;
    h->free_count++;
    return QS_OK;
}

static int qs_heap_free_cmp(const void *a, const void *b) {
    const QsHeapFree *fa = (const QsHeapFree *)a;
    const QsHeapFree *fb = (const QsHeapFree *)b;
    if (fa->addr < fb->addr) {
        return -1;
    }
    if (fa->addr > fb->addr) {
        return 1;
    }
    return 0;
}

/* Sort and merge adjacent free blocks. Without this, repeated small
 * alloc/free churn fragments the free list into hundreds of thousands of
 * small pieces that cannot satisfy large operator new[] requests even when
 * most of the mapped heap is free. */
static void qs_heap_compact_free(QsHeap *h) {
    uint32_t i, out;
    if (h == NULL || h->free_list == NULL || h->free_count < 2u) {
        return;
    }
    qsort(h->free_list, (size_t)h->free_count, sizeof(QsHeapFree),
          qs_heap_free_cmp);
    out = 0u;
    for (i = 0u; i < h->free_count; i++) {
        QsHeapFree f = h->free_list[i];
        if (out > 0u) {
            QsHeapFree *p = &h->free_list[out - 1u];
            uint64_t pend = (uint64_t)p->addr + (uint64_t)p->size;
            uint64_t fend = (uint64_t)f.addr + (uint64_t)f.size;
            if ((uint64_t)f.addr <= pend) {
                if (fend > pend) {
                    p->size = (uint32_t)(fend - (uint64_t)p->addr);
                }
                continue;
            }
        }
        h->free_list[out++] = f;
    }
    h->free_count = out;
}

static int qs_heap_chunk_free(const QsHeap *h, uint32_t base, uint32_t chunk) {
    uint32_t first, last, page;
    if ((uint64_t)base + (uint64_t)chunk > 0x100000000ULL) {
        return 0;
    }
    first = base >> QS_GUEST_PAGE_SHIFT;
    last = (uint32_t)(((uint64_t)base + (uint64_t)chunk - 1u) >>
                      QS_GUEST_PAGE_SHIFT);
    for (page = first; page <= last; page++) {
        if (h->mem->page_prot[page] != 0u) {
            return 0;
        }
    }
    return 1;
}

static uint32_t qs_heap_grow(QsHeap *h, uint32_t size, uint32_t align,
                             int *err) {
    uint32_t chunk = h->grow_chunk;
    uint32_t base = h->grow_next;
    if ((uint64_t)size + (uint64_t)align > (uint64_t)chunk) {
        uint64_t need = (uint64_t)size + (uint64_t)align + 0xFFFFFu;
        chunk = (uint32_t)(need & ~(uint64_t)0xFFFFFu);
    }
    if (chunk == 0u) {
        *err = QS_ERR_RANGE;
        return 0u;
    }
    while ((uint64_t)base + (uint64_t)chunk <= (uint64_t)h->grow_limit) {
        if (qs_heap_chunk_free(h, base, chunk)) {
            char name[24];
            int st;
            snprintf(name, sizeof name, "__QSHEAP_%08x", (unsigned)base);
            st = qs_mem_map(h->mem, base, chunk, NULL, 0u,
                            QS_PROT_READ | QS_PROT_WRITE, name);
            if (st != QS_OK) {
                *err = st;
                return 0u;
            }
            h->base = base;
            h->size = chunk;
            h->next = (base + align - 1u) & ~(align - 1u);
            h->grow_next = base + chunk;
            h->grow_calls++;
            *err = QS_OK;
            return h->next;
        }
        if ((uint64_t)base + 2u * (uint64_t)chunk > (uint64_t)h->grow_limit) {
            break;
        }
        base += chunk;
    }
    *err = QS_ERR_NOMEM;
    return 0u;
}

static int qs_heap_push_large_free(QsHeap *h, uint32_t addr, uint32_t size) {
    if (h->large_free_count == h->large_free_cap) {
        uint32_t cap = h->large_free_cap == 0u ? 16u : h->large_free_cap * 2u;
        QsHeapFree *p;
        if (cap < h->large_free_cap) {
            return QS_ERR_TOO_MANY;
        }
        p = (QsHeapFree *)realloc(h->large_free, (size_t)cap * sizeof *p);
        if (p == NULL) {
            return QS_ERR_NOMEM;
        }
        h->large_free = p;
        h->large_free_cap = cap;
    }
    h->large_free[h->large_free_count].addr = addr;
    h->large_free[h->large_free_count].size = size;
    h->large_free_count++;
    return QS_OK;
}

static void qs_heap_compact_large_free(QsHeap *h) {
    uint32_t i, out;
    if (h->large_free_count < 2u) {
        return;
    }
    qsort(h->large_free, (size_t)h->large_free_count, sizeof(QsHeapFree),
          qs_heap_free_cmp);
    out = 0u;
    for (i = 0u; i < h->large_free_count; i++) {
        QsHeapFree f = h->large_free[i];
        if (out > 0u) {
            QsHeapFree *p = &h->large_free[out - 1u];
            uint64_t pend = (uint64_t)p->addr + (uint64_t)p->size;
            uint64_t fend = (uint64_t)f.addr + (uint64_t)f.size;
            if ((uint64_t)f.addr <= pend) {
                if (fend > pend) {
                    p->size = (uint32_t)(fend - (uint64_t)p->addr);
                }
                continue;
            }
        }
        h->large_free[out++] = f;
    }
    h->large_free_count = out;
}

static uint32_t qs_heap_alloc_large(QsHeap *h, uint32_t size, uint32_t align,
                                    int *err) {
    uint32_t i, used, addr;
    used = (size + 7u) & ~7u;
    if (align < 8u) {
        align = 8u;
    }
    for (i = h->large_free_count; i > 0u; i--) {
        QsHeapFree f = h->large_free[i - 1u];
        if (f.size < size || (f.addr & (align - 1u)) != 0u) {
            continue;
        }
        h->large_free[i - 1u] = h->large_free[h->large_free_count - 1u];
        h->large_free_count--;
        if (f.size >= used + 32u) {
            if (qs_heap_push_large_free(h, f.addr + used, f.size - used) != QS_OK) {
                *err = QS_ERR_NOMEM;
                return 0u;
            }
            if (qs_heap_push_block(h, f.addr, used) != QS_OK) {
                *err = QS_ERR_NOMEM;
                return 0u;
            }
            return f.addr;
        }
        if (qs_heap_push_block(h, f.addr, f.size) != QS_OK) {
            *err = QS_ERR_NOMEM;
            return 0u;
        }
        return f.addr;
    }
    addr = (h->large_next + align - 1u) & ~(align - 1u);
    if ((uint64_t)addr + (uint64_t)size >
        (uint64_t)h->large_base + (uint64_t)h->large_size) {
        *err = QS_ERR_NOMEM;
        return 0u;
    }
    h->large_next = addr + used;
    if (qs_heap_push_block(h, addr, used) != QS_OK) {
        *err = QS_ERR_NOMEM;
        return 0u;
    }
    return addr;
}

int qs_heap_init(QsHeap *h, QsGuestMemory *mem, uint32_t base, uint32_t size) {
    int st;
    if (h == NULL || mem == NULL || size == 0u) {
        return QS_ERR_ARG;
    }
    memset(h, 0, sizeof *h);
    st = qs_mem_map(mem, base, size, NULL, 0u, QS_PROT_READ | QS_PROT_WRITE,
                    "__QSHEAP");
    if (st != QS_OK) {
        return st;
    }
    st = qs_mem_map(mem, QS_HEAP_LARGE_BASE, QS_HEAP_LARGE_SIZE, NULL, 0u,
                    QS_PROT_READ | QS_PROT_WRITE, "__QSLARGE");
    if (st != QS_OK) {
        return st;
    }
    h->mem = mem;
    h->base = base;
    h->size = size;
    h->next = base;
    h->grow_base = QS_HEAP_DEFAULT_GROW_BASE;
    h->grow_next = QS_HEAP_DEFAULT_GROW_BASE;
    h->grow_limit = QS_HEAP_DEFAULT_GROW_LIMIT;
    h->grow_chunk = QS_HEAP_DEFAULT_GROW_CHUNK;
    h->compact_threshold = 8192u;
    h->large_base = QS_HEAP_LARGE_BASE;
    h->large_size = QS_HEAP_LARGE_SIZE;
    h->large_next = QS_HEAP_LARGE_BASE;
    return QS_OK;
}

void qs_heap_destroy(QsHeap *h) {
    if (h == NULL) {
        return;
    }
    free(h->blocks);
    free(h->block_index);
    free(h->free_list);
    free(h->large_free);
    memset(h, 0, sizeof *h);
}

uint32_t qs_heap_alloc(QsHeap *h, uint32_t size, uint32_t align, int *err) {
    uint32_t i, used, addr;
    int retried_compact = 0;
    if (h == NULL || err == NULL) {
        return 0u;
    }
    *err = QS_OK;
    if (align == 0u) {
        align = 1u;
    }
    if ((align & (align - 1u)) != 0u) {
        *err = QS_ERR_ARG;
        return 0u;
    }
    h->alloc_calls++;
    if (size == 0u) {
        h->next = (h->next + align - 1u) & ~(align - 1u);
        return h->next;
    }
    if (size >= QS_HEAP_LARGE_MIN) {
        return qs_heap_alloc_large(h, size, align, err);
    }
    for (;;) {
        /* Last-fit search through the free list. */
        for (i = h->free_count; i > 0u; i--) {
            QsHeapFree f = h->free_list[i - 1u];
            if (f.size < size || (f.addr & (align - 1u)) != 0u) {
                continue;
            }
            h->free_list[i - 1u] = h->free_list[h->free_count - 1u];
            h->free_count--;
            if (f.size >= size + 32u) {
                used = (size + 7u) & ~7u;
                if (f.size - used >= 32u) {
                    if (qs_heap_push_free(h, f.addr + used, f.size - used) != QS_OK) {
                        *err = QS_ERR_NOMEM;
                        return 0u;
                    }
                    if (qs_heap_push_block(h, f.addr, used) != QS_OK) {
                        *err = QS_ERR_NOMEM;
                        return 0u;
                    }
                    return f.addr;
                }
            }
            if (qs_heap_push_block(h, f.addr, f.size) != QS_OK) {
                *err = QS_ERR_NOMEM;
                return 0u;
            }
            return f.addr;
        }
        addr = (h->next + align - 1u) & ~(align - 1u);
        if ((uint64_t)addr + (uint64_t)size > (uint64_t)h->base + h->size) {
            uint32_t grown;
            if (!retried_compact && h->free_count > 1u) {
                retried_compact = 1;
                qs_heap_compact_free(h);
                h->compact_threshold = h->free_count + 8192u;
                *err = QS_OK;
                continue;
            }
            grown = qs_heap_grow(h, size, align, err);
            if (grown == 0u) {
                return 0u;
            }
            if (qs_heap_push_block(h, grown, size) != QS_OK) {
                *err = QS_ERR_NOMEM;
                return 0u;
            }
            h->next = grown + size;
            return grown;
        }
        h->next = addr + size;
        if (qs_heap_push_block(h, addr, size) != QS_OK) {
            *err = QS_ERR_NOMEM;
            return 0u;
        }
        return addr;
    }
}

int qs_heap_free(QsHeap *h, uint32_t addr) {
    uint32_t i;
    if (h == NULL) {
        return QS_ERR_ARG;
    }
    if (addr == 0u) {
        return QS_OK;
    }
    {
        uint32_t idx;
        if (!qs_heap_map_find(h, addr, &idx)) {
            return QS_OK;
        }
        i = idx;
        {
            uint32_t size = h->blocks[i].size;
            uint32_t last = h->block_count - 1u;
            {
                const char *pre = getenv("QS_DUMP_FREE_PREFIX");
                if (pre != NULL && pre[0] != '\0' && size >= 65536u) {
                    static unsigned qs_dump_count;
                    if (qs_dump_count < 256u) {
                        char path2[512];
                        FILE *f;
                        uint32_t wrote = 0u;
                        snprintf(path2, sizeof path2, "%s_%u_%08x_%u.bin", pre, qs_dump_count, (unsigned)addr, (unsigned)size);
                        f = fopen(path2, "wb");
                        if (f != NULL) {
                            while (wrote < size) {
                                uint8_t buf[16384];
                                uint32_t chunk = size - wrote < sizeof buf ? size - wrote : (uint32_t)sizeof buf;
                                if (qs_mem_read(h->mem, addr + wrote, buf, chunk) != QS_OK) break;
                                fwrite(buf, 1, chunk, f);
                                wrote += chunk;
                            }
                            fclose(f);
                            fprintf(stderr, "QS_FREE_DUMP i=%u addr=0x%08x size=%u wrote=%u path=%s\n", qs_dump_count, (unsigned)addr, (unsigned)size, (unsigned)wrote, path2);
                            qs_dump_count++;
                        }
                    }
                }
            }
            if (i != last) {
                uint32_t last_addr = h->blocks[last].addr;
                qs_heap_map_remove(h, addr);
                h->blocks[i] = h->blocks[last];
                qs_heap_map_update(h, last_addr, i);
            } else {
                qs_heap_map_remove(h, addr);
            }
            h->block_count--;
            h->free_calls++;
            if (addr >= h->large_base &&
                addr < h->large_base + h->large_size) {
                int st = qs_heap_push_large_free(h, addr, size);
                if (st != QS_OK) {
                    return st;
                }
                qs_heap_compact_large_free(h);
                return QS_OK;
            }
            {
                int st = qs_heap_push_free(h, addr, size);
                if (st != QS_OK) {
                    return st;
                }
                if (h->compact_threshold == 0u) {
                    h->compact_threshold = 8192u;
                }
                if (h->free_count >= h->compact_threshold) {
                    qs_heap_compact_free(h);
                    /* Hysteresis: coalescing needs another batch of frees
                     * before the next O(n log n) sort. */
                    h->compact_threshold = h->free_count + 8192u;
                }
                return QS_OK;
            }
        }
    }
}

uint32_t qs_heap_live_bytes(const QsHeap *h) {
    uint32_t i, total = 0;
    if (h == NULL) {
        return 0u;
    }
    for (i = 0; i < h->block_count; i++) {
        total += h->blocks[i].size;
    }
    return total;
}
