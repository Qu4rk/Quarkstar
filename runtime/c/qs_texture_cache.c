/* Quarkstar decoded-texture LRU cache (C runtime, Phase 6). Original code. */
#include "qs_texture_cache.h"

#include "qs_loader.h"

#include <stdlib.h>
#include <string.h>

static uint64_t fnv1a_bytes(uint64_t h, const uint8_t *data, uint32_t len) {
    uint32_t i;
    for (i = 0u; i < len; i++) {
        h ^= (uint64_t)data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static uint64_t fnv1a_u32(uint64_t h, uint32_t v) {
    uint8_t b[4];
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
    return fnv1a_bytes(h, b, 4u);
}

uint64_t qs_texture_cache_key(uint32_t format, const uint8_t *src,
                              uint32_t src_len, uint32_t width,
                              uint32_t height) {
    uint64_t h = 14695981039346656037ULL;
    h = fnv1a_u32(h, format);
    h = fnv1a_u32(h, width);
    h = fnv1a_u32(h, height);
    h = fnv1a_u32(h, src_len);
    if (src != NULL && src_len > 0u) {
        h = fnv1a_bytes(h, src, src_len);
    }
    return h;
}

void qs_texture_cache_init(QsTextureCache *cache, uint32_t max_entries,
                           uint32_t max_bytes) {
    if (cache == NULL) {
        return;
    }
    memset(cache, 0, sizeof *cache);
    if (max_entries > QS_TEXTURE_CACHE_MAX_ENTRIES) {
        max_entries = QS_TEXTURE_CACHE_MAX_ENTRIES;
    }
    cache->max_entries = max_entries;
    cache->max_bytes = max_bytes;
    cache->initialized = 1;
}

void qs_texture_cache_destroy(QsTextureCache *cache) {
    uint32_t i;
    if (cache == NULL) {
        return;
    }
    for (i = 0u; i < QS_TEXTURE_CACHE_MAX_ENTRIES; i++) {
        free(cache->entries[i].rgba);
    }
    memset(cache, 0, sizeof *cache);
}

static int find_entry(const QsTextureCache *cache, uint32_t format,
                      uint64_t hash, uint32_t src_len, uint32_t width,
                      uint32_t height) {
    uint32_t i;
    for (i = 0u; i < QS_TEXTURE_CACHE_MAX_ENTRIES; i++) {
        const QsTextureCacheEntry *e = &cache->entries[i];
        if (e->used && e->format == format && e->width == width &&
            e->height == height && e->src_len == src_len &&
            e->source_hash == hash) {
            return (int)i;
        }
    }
    return -1;
}

int qs_texture_cache_lookup(QsTextureCache *cache, uint32_t format,
                            const uint8_t *src, uint32_t src_len,
                            uint32_t width, uint32_t height, uint8_t *out,
                            uint32_t out_len, int *hit_out) {
    uint64_t hash;
    int idx;
    QsTextureCacheEntry *e;
    if (hit_out != NULL) {
        *hit_out = 0;
    }
    if (cache == NULL || !cache->initialized || src == NULL || out == NULL ||
        src_len == 0u || out_len == 0u || width == 0u || height == 0u ||
        hit_out == NULL) {
        return QS_ERR_ARG;
    }
    hash = qs_texture_cache_key(format, src, src_len, width, height);
    idx = find_entry(cache, format, hash, src_len, width, height);
    if (idx < 0) {
        cache->misses++;
        return QS_OK;
    }
    e = &cache->entries[idx];
    if (e->bytes > out_len) {
        return QS_ERR_RANGE;
    }
    memcpy(out, e->rgba, e->bytes);
    cache->tick++;
    e->last_use = cache->tick;
    cache->hits++;
    *hit_out = 1;
    return QS_OK;
}

static int find_lru(const QsTextureCache *cache) {
    uint32_t i;
    int victim = -1;
    uint64_t oldest = 0u;
    for (i = 0u; i < QS_TEXTURE_CACHE_MAX_ENTRIES; i++) {
        const QsTextureCacheEntry *e = &cache->entries[i];
        if (!e->used) {
            continue;
        }
        if (victim < 0 || e->last_use < oldest) {
            victim = (int)i;
            oldest = e->last_use;
        }
    }
    return victim;
}

static void evict_slot(QsTextureCache *cache, int idx) {
    QsTextureCacheEntry *e = &cache->entries[idx];
    if (!e->used) {
        return;
    }
    free(e->rgba);
    cache->total_bytes -= e->bytes;
    if (cache->entry_count > 0u) {
        cache->entry_count--;
    }
    memset(e, 0, sizeof *e);
    cache->evictions++;
}

int qs_texture_cache_store(QsTextureCache *cache, uint32_t format,
                           const uint8_t *src, uint32_t src_len,
                           uint32_t width, uint32_t height,
                           const uint8_t *rgba, uint32_t rgba_len) {
    uint64_t hash;
    int idx, slot;
    uint8_t *copy;
    QsTextureCacheEntry *e;
    if (cache == NULL || !cache->initialized || src == NULL || rgba == NULL ||
        src_len == 0u || rgba_len == 0u || width == 0u || height == 0u) {
        return QS_ERR_ARG;
    }
    if (cache->max_entries == 0u || cache->max_bytes == 0u ||
        rgba_len > cache->max_bytes) {
        cache->stores_rejected++;
        return QS_ERR_RANGE;
    }
    copy = (uint8_t *)malloc(rgba_len);
    if (copy == NULL) {
        return QS_ERR_NOMEM;
    }
    memcpy(copy, rgba, rgba_len);

    hash = qs_texture_cache_key(format, src, src_len, width, height);
    idx = find_entry(cache, format, hash, src_len, width, height);
    if (idx >= 0) {
        free(cache->entries[idx].rgba);
        cache->total_bytes -= cache->entries[idx].bytes;
        if (cache->entry_count > 0u) {
            cache->entry_count--;
        }
        memset(&cache->entries[idx], 0, sizeof cache->entries[idx]);
    }
    while (cache->entry_count >= cache->max_entries) {
        int victim = find_lru(cache);
        if (victim < 0) {
            break;
        }
        evict_slot(cache, victim);
    }
    while (cache->total_bytes + rgba_len > cache->max_bytes) {
        int victim = find_lru(cache);
        if (victim < 0) {
            break;
        }
        evict_slot(cache, victim);
    }
    slot = -1;
    {
        uint32_t i;
        for (i = 0u; i < QS_TEXTURE_CACHE_MAX_ENTRIES; i++) {
            if (!cache->entries[i].used) {
                slot = (int)i;
                break;
            }
        }
    }
    if (slot < 0 || cache->entry_count >= cache->max_entries ||
        cache->total_bytes + rgba_len > cache->max_bytes) {
        free(copy);
        cache->stores_rejected++;
        return QS_ERR_RANGE;
    }
    e = &cache->entries[slot];
    memset(e, 0, sizeof *e);
    cache->tick++;
    e->used = 1;
    e->format = format;
    e->width = width;
    e->height = height;
    e->src_len = src_len;
    e->source_hash = hash;
    e->bytes = rgba_len;
    e->last_use = cache->tick;
    e->rgba = copy;
    cache->entry_count++;
    cache->total_bytes += rgba_len;
    cache->stores++;
    return QS_OK;
}
