/* Quarkstar decoded-texture LRU cache (C runtime, Phase 6).
 * Original code; no game data. Caches decoded RGBA8888 images for compressed
 * source uploads keyed by GL format, dimensions and a 64-bit source hash.
 * Bounded by entry count and total bytes; least-recently-used entries are
 * evicted before storing a new image.
 */
#ifndef QS_TEXTURE_CACHE_H
#define QS_TEXTURE_CACHE_H

#include <stdint.h>

#define QS_TEXTURE_CACHE_MAX_ENTRIES 64u
#define QS_TEXTURE_CACHE_DEFAULT_ENTRIES 32u
#define QS_TEXTURE_CACHE_DEFAULT_BYTES (16u << 20)

typedef struct QsTextureCacheEntry {
    int used;
    uint32_t format;
    uint32_t width;
    uint32_t height;
    uint32_t src_len;
    uint64_t source_hash;
    uint32_t bytes;
    uint64_t last_use;
    uint8_t *rgba;
} QsTextureCacheEntry;

typedef struct QsTextureCache {
    int initialized;
    uint32_t max_entries;
    uint32_t max_bytes;
    uint32_t entry_count;
    uint32_t total_bytes;
    uint64_t tick;
    QsTextureCacheEntry entries[QS_TEXTURE_CACHE_MAX_ENTRIES];
    uint32_t hits;
    uint32_t misses;
    uint32_t stores;
    uint32_t evictions;
    uint32_t stores_rejected;
} QsTextureCache;

/* max_entries is clamped to QS_TEXTURE_CACHE_MAX_ENTRIES. Passing 0 disables
 * storing (lookups still count misses). */
void qs_texture_cache_init(QsTextureCache *cache, uint32_t max_entries,
                           uint32_t max_bytes);
void qs_texture_cache_destroy(QsTextureCache *cache);

/* FNV-1a 64-bit key over format, dimensions, source length and source bytes. */
uint64_t qs_texture_cache_key(uint32_t format, const uint8_t *src,
                              uint32_t src_len, uint32_t width,
                              uint32_t height);

/* Look up a decoded image. On a hit, copies `out_len` bytes to `out`, updates
 * LRU order and sets *hit_out = 1. On a miss sets *hit_out = 0. Returns QS_OK,
 * QS_ERR_ARG or QS_ERR_RANGE when the cached image does not fit `out_len`. */
int qs_texture_cache_lookup(QsTextureCache *cache, uint32_t format,
                            const uint8_t *src, uint32_t src_len,
                            uint32_t width, uint32_t height, uint8_t *out,
                            uint32_t out_len, int *hit_out);

/* Store a copy of decoded RGBA8888 bytes. Replacing an existing key updates it
 * in place. Evicts LRU entries when either limit would be exceeded. Returns
 * QS_OK, QS_ERR_ARG, QS_ERR_RANGE (image larger than cache budget or disabled)
 * or QS_ERR_NOMEM. */
int qs_texture_cache_store(QsTextureCache *cache, uint32_t format,
                           const uint8_t *src, uint32_t src_len,
                           uint32_t width, uint32_t height,
                           const uint8_t *rgba, uint32_t rgba_len);

#endif
