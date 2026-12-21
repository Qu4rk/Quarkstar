/* Quarkstar media backend helpers (C runtime, Phase 6). Original code. */
#include "qs_media_backend.h"

#include "qs_loader.h"

static float clamp_unit(float v) {
    if (v > 1.0f) {
        return 1.0f;
    }
    if (v < -1.0f) {
        return -1.0f;
    }
    return v;
}

int qs_media_rgb32_to_rgba(const uint8_t *src, uint32_t src_len,
                           uint32_t width, uint32_t height,
                           uint32_t stride_bytes, int bottom_up,
                           uint8_t *dst, uint32_t dst_len) {
    uint32_t stride, y, x;
    uint64_t needed_src, needed_dst;
    if (src == NULL || dst == NULL || width == 0u || height == 0u) {
        return QS_ERR_ARG;
    }
    stride = stride_bytes != 0u ? stride_bytes : width * 4u;
    if (stride < width * 4u) {
        return QS_ERR_RANGE;
    }
    needed_src = (uint64_t)stride * height;
    needed_dst = (uint64_t)width * height * 4u;
    if ((uint64_t)src_len < needed_src || (uint64_t)dst_len < needed_dst) {
        return QS_ERR_RANGE;
    }
    for (y = 0u; y < height; y++) {
        uint32_t sy = bottom_up ? (height - 1u - y) : y;
        const uint8_t *srow = src + (size_t)sy * stride;
        uint8_t *drow = dst + (size_t)y * width * 4u;
        for (x = 0u; x < width; x++) {
            drow[x * 4u + 0u] = srow[x * 4u + 2u];
            drow[x * 4u + 1u] = srow[x * 4u + 1u];
            drow[x * 4u + 2u] = srow[x * 4u + 0u];
            drow[x * 4u + 3u] = 255u;
        }
    }
    return QS_OK;
}

int qs_media_pcm16_to_f32(const int16_t *src, uint32_t channels,
                          uint32_t frames, float *dst, uint32_t dst_frames,
                          float gain) {
    uint32_t i;
    if (src == NULL || dst == NULL || frames == 0u ||
        (channels != 1u && channels != 2u)) {
        return QS_ERR_ARG;
    }
    if (dst_frames < frames) {
        return QS_ERR_RANGE;
    }
    for (i = 0u; i < frames; i++) {
        float l = (float)src[i * channels] / 32768.0f;
        float r = channels == 2u ? (float)src[i * channels + 1u] / 32768.0f : l;
        dst[i * 2u] = clamp_unit(l * gain);
        dst[i * 2u + 1u] = clamp_unit(r * gain);
    }
    return QS_OK;
}
