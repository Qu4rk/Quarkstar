/* Quarkstar portable Y4M video decoder (C runtime, Phase 6).
 * Original code; no game data. Lifter/runtime counterpart of the host video
 * decode layer; Y4M header/frame parsing follows the YUV4MPEG2 format
 * specification (W/H/F/I/A/C parameters; "FRAME" + optional parameters + LF
 * followed by planar Y, U, V samples). Colour conversion is BT.601 limited
 * range (Y 16..235, U/V 16..240) to RGBA8888 with alpha 255. */
#include "qs_video.h"

#include "qs_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int parse_u32(const uint8_t *p, uint32_t len, uint32_t *pos,
                     uint32_t *out) {
    uint32_t v = 0u, start = *pos;
    while (*pos < len && p[*pos] >= '0' && p[*pos] <= '9') {
        uint32_t d = (uint32_t)(p[*pos] - '0');
        if (v > (0xFFFFFFFFu - d) / 10u) {
            return -1;
        }
        v = v * 10u + d;
        (*pos)++;
    }
    if (*pos == start) {
        return -1;
    }
    *out = v;
    return 0;
}

static int scan_frames(QsVideo *v, uint32_t start_pos) {
    uint32_t pos = start_pos;
    uint32_t cap = 64u;
    v->frame_offsets = (uint32_t *)malloc((size_t)cap * sizeof(uint32_t));
    v->frame_lengths = (uint32_t *)malloc((size_t)cap * sizeof(uint32_t));
    if (v->frame_offsets == NULL || v->frame_lengths == NULL) {
        return QS_ERR_NOMEM;
    }
    v->frame_count = 0u;
    while (pos + 5u <= v->len && memcmp(v->data + pos, "FRAME", 5u) == 0) {
        uint32_t line_end = pos + 5u;
        while (line_end < v->len && v->data[line_end] != '\n') {
            line_end++;
        }
        if (line_end >= v->len) {
            return QS_VIDEO_ERR_FORMAT;
        }
        line_end++;
        if ((uint64_t)line_end + v->frame_size > (uint64_t)v->len) {
            return QS_VIDEO_ERR_FORMAT;
        }
        if (v->frame_count >= QS_VIDEO_MAX_FRAMES) {
            return QS_VIDEO_ERR_FORMAT;
        }
        if (v->frame_count == cap) {
            uint32_t ncap = cap * 2u;
            uint32_t *no = (uint32_t *)realloc(
                v->frame_offsets, (size_t)ncap * sizeof(uint32_t));
            uint32_t *nl = (uint32_t *)realloc(
                v->frame_lengths, (size_t)ncap * sizeof(uint32_t));
            if (no == NULL || nl == NULL) {
                free(no);
                free(nl);
                return QS_ERR_NOMEM;
            }
            v->frame_offsets = no;
            v->frame_lengths = nl;
            cap = ncap;
        }
        v->frame_offsets[v->frame_count] = line_end;
        v->frame_lengths[v->frame_count] = v->frame_size;
        v->frame_count++;
        pos = line_end + v->frame_size;
    }
    if (v->frame_count == 0u) {
        return QS_VIDEO_ERR_FORMAT;
    }
    return QS_OK;
}

static int video_init(QsVideo *v, const uint8_t *data, uint32_t len) {
    uint32_t pos;
    int have_w = 0, have_h = 0;
    if (len < 10u || memcmp(data, "YUV4MPEG2", 9u) != 0) {
        return QS_VIDEO_ERR_FORMAT;
    }
    v->fps_num = 25u;
    v->fps_den = 1u;
    v->colorspace = 0u;
    pos = 9u;
    while (pos < len && data[pos] != '\n') {
        uint8_t tag = data[pos++];
        if (tag == ' ') {
            continue;
        }
        if (tag == 'W') {
            if (parse_u32(data, len, &pos, &v->width) != 0) {
                return QS_VIDEO_ERR_FORMAT;
            }
            have_w = 1;
        } else if (tag == 'H') {
            if (parse_u32(data, len, &pos, &v->height) != 0) {
                return QS_VIDEO_ERR_FORMAT;
            }
            have_h = 1;
        } else if (tag == 'F') {
            if (parse_u32(data, len, &pos, &v->fps_num) != 0 || pos >= len ||
                data[pos] != ':') {
                return QS_VIDEO_ERR_FORMAT;
            }
            pos++;
            if (parse_u32(data, len, &pos, &v->fps_den) != 0) {
                return QS_VIDEO_ERR_FORMAT;
            }
        } else if (tag == 'C') {
            uint32_t s = pos;
            while (pos < len && data[pos] != ' ' && data[pos] != '\n') {
                pos++;
            }
            if (pos - s >= 3u && memcmp(data + s, "420", 3u) == 0) {
                v->colorspace = 0u;
            } else if (pos - s >= 3u && memcmp(data + s, "422", 3u) == 0) {
                v->colorspace = 1u;
            } else if (pos - s >= 3u && memcmp(data + s, "444", 3u) == 0) {
                v->colorspace = 2u;
            } else if ((pos - s >= 4u && memcmp(data + s, "mono", 4u) == 0) ||
                       (pos - s >= 7u &&
                        memcmp(data + s, "mono10", 6u) == 0)) {
                v->colorspace = 3u;
            } else {
                return QS_VIDEO_ERR_FORMAT;
            }
        } else {
            while (pos < len && data[pos] != ' ' && data[pos] != '\n') {
                pos++;
            }
        }
    }
    if (pos >= len || data[pos] != '\n') {
        return QS_VIDEO_ERR_FORMAT;
    }
    pos++;
    if (!have_w || !have_h || v->width == 0u || v->height == 0u ||
        v->width > 8192u || v->height > 8192u || v->fps_num == 0u ||
        v->fps_den == 0u) {
        return QS_VIDEO_ERR_FORMAT;
    }
    if ((uint64_t)v->width * v->height > (64u << 20) / 4u) {
        return QS_ERR_RANGE;
    }
    {
        uint32_t y = v->width * v->height;
        uint32_t cw = v->colorspace == 0u || v->colorspace == 1u
                          ? (v->width + 1u) / 2u
                          : v->width;
        uint32_t ch = v->colorspace == 0u ? (v->height + 1u) / 2u
                                          : v->height;
        uint32_t chroma = cw * ch;
        if (v->colorspace == 3u) {
            v->frame_size = y;
        } else if (v->colorspace == 0u || v->colorspace == 1u) {
            v->frame_size = y + 2u * chroma;
        } else {
            v->frame_size = y + 2u * chroma;
        }
    }
    if ((uint64_t)v->frame_size > len) {
        return QS_VIDEO_ERR_FORMAT;
    }
    return scan_frames(v, pos);
}

int qs_video_open_memory(const uint8_t *data, uint32_t len, QsVideo **out) {
    QsVideo *v;
    int st;
    if (out == NULL) {
        return QS_ERR_ARG;
    }
    *out = NULL;
    if (data == NULL || len < 10u) {
        return QS_ERR_ARG;
    }
    v = (QsVideo *)calloc(1u, sizeof *v);
    if (v == NULL) {
        return QS_ERR_NOMEM;
    }
    v->data = data;
    v->len = len;
    st = video_init(v, data, len);
    if (st != QS_OK) {
        free(v->frame_offsets);
        free(v->frame_lengths);
        free(v);
        return st;
    }
    *out = v;
    return QS_OK;
}

int qs_video_open_file(const char *path, QsVideo **out) {
    FILE *f;
    long size;
    uint8_t *buf;
    size_t got;
    int st;
    if (out == NULL) {
        return QS_ERR_ARG;
    }
    *out = NULL;
    if (path == NULL || path[0] == '\0') {
        return QS_ERR_ARG;
    }
    f = fopen(path, "rb");
    if (f == NULL) {
        return QS_ERR_NOT_FOUND;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return QS_ERR_NOT_FOUND;
    }
    size = ftell(f);
    if (size <= 0 || size > (512L << 20)) {
        fclose(f);
        return size <= 0 ? QS_VIDEO_ERR_FORMAT : QS_ERR_RANGE;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return QS_ERR_NOT_FOUND;
    }
    buf = (uint8_t *)malloc((size_t)size);
    if (buf == NULL) {
        fclose(f);
        return QS_ERR_NOMEM;
    }
    got = fread(buf, 1u, (size_t)size, f);
    fclose(f);
    if (got != (size_t)size) {
        free(buf);
        return QS_ERR_NOT_FOUND;
    }
    st = qs_video_open_memory(buf, (uint32_t)size, out);
    if (st != QS_OK) {
        free(buf);
        return st;
    }
    (*out)->owned = buf;
    (*out)->owned_len = (uint32_t)size;
    return QS_OK;
}

void qs_video_destroy(QsVideo *v) {
    if (v == NULL) {
        return;
    }
    free(v->owned);
    free(v->frame_offsets);
    free(v->frame_lengths);
    free(v);
}

static uint8_t v_clamp(int v) {
    if (v < 0) {
        return 0u;
    }
    if (v > 255) {
        return 255u;
    }
    return (uint8_t)v;
}

static void yuv_to_rgba(int y, int u, int v, uint8_t *dst) {
    int c = y - 16;
    int d = u - 128;
    int e = v - 128;
    if (c < 0) {
        c = 0;
    }
    /* BT.601 limited range fixed point (scale 256). */
    dst[0] = v_clamp((298 * c + 409 * e + 128) >> 8);
    dst[1] = v_clamp((298 * c - 100 * d - 208 * e + 128) >> 8);
    dst[2] = v_clamp((298 * c + 516 * d + 128) >> 8);
    dst[3] = 255u;
}

int qs_video_read_frame(QsVideo *v, uint32_t index, uint8_t *out,
                        uint32_t out_len) {
    uint32_t w, h, y, x, cw, ch, fy, fxc, fyc;
    const uint8_t *yplane, *uplane, *vplane;
    if (v == NULL || out == NULL) {
        return QS_ERR_ARG;
    }
    if (v->frame_count == 0u) {
        return QS_VIDEO_ERR_FORMAT;
    }
    w = v->width;
    h = v->height;
    if ((uint64_t)w * h * 4u > out_len) {
        return QS_ERR_RANGE;
    }
    index %= v->frame_count;
    yplane = v->data + v->frame_offsets[index];
    if (v->colorspace == 3u) {
        for (y = 0u; y < h; y++) {
            for (x = 0u; x < w; x++) {
                uint8_t lv = yplane[y * w + x];
                uint8_t *dst = out + ((size_t)y * w + x) * 4u;
                dst[0] = lv;
                dst[1] = lv;
                dst[2] = lv;
                dst[3] = 255u;
            }
        }
        return QS_OK;
    }
    uplane = yplane + w * h;
    vplane = uplane + (v->colorspace == 0u ? ((w + 1u) / 2u) * ((h + 1u) / 2u)
                                           : v->colorspace == 1u
                                                 ? ((w + 1u) / 2u) * h
                                                 : w * h);
    cw = v->colorspace == 0u || v->colorspace == 1u ? (w + 1u) / 2u : w;
    ch = v->colorspace == 0u ? (h + 1u) / 2u : h;
    for (y = 0u; y < h; y++) {
        fy = y;
        fyc = v->colorspace == 0u ? y / 2u : y;
        for (x = 0u; x < w; x++) {
            fxc = v->colorspace == 0u || v->colorspace == 1u ? x / 2u : x;
            {
                int yv = yplane[fy * w + x];
                int uv = uplane[fyc * cw + fxc];
                int vv = vplane[fyc * cw + fxc];
                yuv_to_rgba(yv, uv, vv,
                            out + ((size_t)y * w + x) * 4u);
            }
        }
    }
    (void)ch;
    return QS_OK;
}

uint32_t qs_video_duration_ms(const QsVideo *v) {
    if (v == NULL || v->fps_num == 0u || v->fps_den == 0u) {
        return 0u;
    }
    return (uint32_t)(((uint64_t)v->frame_count * 1000u * v->fps_den +
                       v->fps_num - 1u) /
                      v->fps_num);
}
