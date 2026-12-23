/* Quarkstar software compressed-texture transcode (C runtime, Phase 6).
 * Original code; no game data. */
#include "qs_texture.h"

#include "qs_loader.h"

#include <stdlib.h>
#include <string.h>

#define QS_TEX_MAX_PIXELS (16u << 20)
#define QS_TEX_MAX_DIM 8192u

static const QsTextureFormatInfo k_formats[] = {
    {QS_TEX_PVRTC1_2_RGB, "GL_IMG_texture_compression_pvrtc", 8u},
    {QS_TEX_PVRTC1_2_RGBA, "GL_IMG_texture_compression_pvrtc", 8u},
    {QS_TEX_PVRTC1_4_RGB, "GL_IMG_texture_compression_pvrtc", 8u},
    {QS_TEX_PVRTC1_4_RGBA, "GL_IMG_texture_compression_pvrtc", 8u},
    {QS_TEX_ETC1_RGB8, "GL_OES_compressed_ETC1_RGB8_texture", 8u},
    {QS_TEX_ATC_RGB, "GL_AMD_compressed_ATC_texture", 8u},
    {QS_TEX_ATC_RGBA, "GL_AMD_compressed_ATC_texture", 16u},
    {QS_TEX_DXT1, "GL_EXT_texture_compression_s3tc_dxt1", 8u},
    {QS_TEX_DXT3, "GL_EXT_texture_compression_s3tc_dxt3", 16u},
    {QS_TEX_DXT5, "GL_EXT_texture_compression_s3tc_dxt5", 16u},
};

static int dims_ok(uint32_t width, uint32_t height) {
    if (width == 0u || height == 0u || width > QS_TEX_MAX_DIM ||
        height > QS_TEX_MAX_DIM) {
        return 0;
    }
    if ((uint64_t)width * (uint64_t)height > (uint64_t)QS_TEX_MAX_PIXELS) {
        return 0;
    }
    return 1;
}

uint32_t qs_texture_format_count(void) {
    return (uint32_t)(sizeof k_formats / sizeof k_formats[0]);
}

const QsTextureFormatInfo *qs_texture_format_info(uint32_t index) {
    if (index >= qs_texture_format_count()) {
        return NULL;
    }
    return &k_formats[index];
}

int qs_texture_format_supported(uint32_t gl_format) {
    uint32_t i;
    for (i = 0u; i < qs_texture_format_count(); i++) {
        if (k_formats[i].gl_format == gl_format) {
            return 1;
        }
    }
    return 0;
}

uint32_t qs_texture_decoded_size(uint32_t gl_format, uint32_t width,
                                 uint32_t height) {
    if (!qs_texture_format_supported(gl_format) || !dims_ok(width, height)) {
        return 0u;
    }
    return width * height * 4u;
}

static uint32_t load32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t load64_le(const uint8_t *p) {
    return (uint64_t)load32_le(p) | ((uint64_t)load32_le(p + 4u) << 32);
}

static uint32_t expand5(uint32_t v) {
    return (v << 3) | (v >> 2);
}

static uint32_t expand4_5(uint32_t v) {
    return (v << 1) | (v >> 3);
}

static uint32_t expand3_5(uint32_t v) {
    return (v << 2) | (v >> 1);
}

static uint8_t clamp_u8(int v) {
    if (v < 0) {
        return 0u;
    }
    if (v > 255) {
        return 255u;
    }
    return (uint8_t)v;
}

/* ---------------- PVRTC1 4bpp -------------------------------------- */

static uint32_t pvrtc_word_offset(uint32_t X, uint32_t Y, uint32_t word_w,
                                  uint32_t word_h);

typedef struct Pvrtc4Color {
    int r, g, b, a;
} Pvrtc4Color;

typedef struct Pvrtc4Word {
    Pvrtc4Color ca, cb;
    uint32_t modulation;
    uint32_t mode;
} Pvrtc4Word;

static void pvrtc4_color_a(uint32_t color_data, Pvrtc4Color *c) {
    if ((color_data & 0x8000u) != 0u) {
        c->r = (int)((color_data & 0x7C00u) >> 10);
        c->g = (int)((color_data & 0x03E0u) >> 5);
        c->b = (int)((color_data & 0x001Eu) | ((color_data & 0x001Eu) >> 4));
        c->a = 15;
    } else {
        c->r = (int)(((color_data & 0x0F00u) >> 7) |
                     ((color_data & 0x0F00u) >> 11));
        c->g = (int)(((color_data & 0x00F0u) >> 3) |
                     ((color_data & 0x00F0u) >> 7));
        c->b = (int)(((color_data & 0x000Eu) << 1) |
                     ((color_data & 0x000Eu) >> 2));
        c->a = (int)((color_data & 0x7000u) >> 11);
    }
}

static void pvrtc4_color_b(uint32_t color_data, Pvrtc4Color *c) {
    if ((color_data & 0x80000000u) != 0u) {
        c->r = (int)((color_data & 0x7C000000u) >> 26);
        c->g = (int)((color_data & 0x03E00000u) >> 21);
        c->b = (int)((color_data & 0x001F0000u) >> 16);
        c->a = 15;
    } else {
        c->r = (int)(((color_data & 0x0F000000u) >> 23) |
                     ((color_data & 0x0F000000u) >> 27));
        c->g = (int)(((color_data & 0x00F00000u) >> 19) |
                     ((color_data & 0x00F00000u) >> 23));
        c->b = (int)(((color_data & 0x000F0000u) >> 15) |
                     ((color_data & 0x000F0000u) >> 19));
        c->a = (int)((color_data & 0x70000000u) >> 27);
    }
}

static int pvrtc4_channel(const Pvrtc4Color *c, uint32_t ch) {
    switch (ch) {
    case 0u:
        return c->r;
    case 1u:
        return c->g;
    case 2u:
        return c->b;
    default:
        return c->a;
    }
}

static int floor_div4(int v) {
    if (v >= 0) {
        return v / 4;
    }
    return -((-v + 3) / 4);
}

static int mod_pos(int v, int m) {
    int r = v % m;
    return r < 0 ? r + m : r;
}

int qs_texture_decode_pvrtc1_4bpp(const uint8_t *src, uint32_t src_len,
                                  uint32_t width, uint32_t height,
                                  uint8_t *out, uint32_t out_len) {
    uint32_t blocks_x, blocks_y, i, x, y, ch;
    uint32_t need;
    Pvrtc4Word *words;

    if (src == NULL || out == NULL || !dims_ok(width, height) ||
        out_len < width * height * 4u) {
        return QS_ERR_ARG;
    }
    blocks_x = (width + 3u) / 4u;
    blocks_y = (height + 3u) / 4u;
    need = blocks_x * blocks_y * 8u;
    if (src_len < need) {
        return QS_ERR_RANGE;
    }
    words = (Pvrtc4Word *)malloc((size_t)(blocks_x * blocks_y) * sizeof *words);
    if (words == NULL) {
        return QS_ERR_NOMEM;
    }
    for (i = 0u; i < blocks_x * blocks_y; i++) {
        uint64_t w = load64_le(src + 8u * i);
        uint32_t mod_data = (uint32_t)(w & 0xFFFFFFFFu);
        uint32_t color_data = (uint32_t)(w >> 32);
        pvrtc4_color_a(color_data, &words[i].ca);
        pvrtc4_color_b(color_data, &words[i].cb);
        words[i].modulation = mod_data;
        words[i].mode = color_data & 1u;
    }
    for (y = 0u; y < height; y++) {
        int by = floor_div4((int)y - 2);
        int v = (int)y - by * 4 - 2;
        for (x = 0u; x < width; x++) {
            int bx = floor_div4((int)x - 2);
            int h = (int)x - bx * 4 - 2;
            int gx[4], gy[4];
            const Pvrtc4Word *w4[4];
            const Pvrtc4Word *mw;
            int vm, hm, k, qu;
            uint32_t mod_bits, mod, punch = 0u, off;
            int up_a[4], up_b[4];
            int wp = (4 - h) * (4 - v);
            int wq = h * (4 - v);
            int wr = (4 - h) * v;
            int ws = h * v;

            gx[0] = bx;
            gy[0] = by;
            gx[1] = bx + 1;
            gy[1] = by;
            gx[2] = bx;
            gy[2] = by + 1;
            gx[3] = bx + 1;
            gy[3] = by + 1;
            for (k = 0; k < 4; k++) {
                uint32_t idx = pvrtc_word_offset(
                    (uint32_t)mod_pos(gx[k], (int)blocks_x),
                    (uint32_t)mod_pos(gy[k], (int)blocks_y), blocks_x,
                    blocks_y);
                w4[k] = &words[idx];
            }
            if (h < 2 && v < 2) {
                mw = w4[0];
                vm = v + 2;
                hm = h + 2;
            } else if (h >= 2 && v < 2) {
                mw = w4[1];
                vm = v + 2;
                hm = h - 2;
            } else if (h < 2 && v >= 2) {
                mw = w4[2];
                vm = v - 2;
                hm = h + 2;
            } else {
                mw = w4[3];
                vm = v - 2;
                hm = h - 2;
            }
            qu = (vm * 4 + hm) * 2;
            mod_bits = (mw->modulation >> (uint32_t)qu) & 3u;
            if (mw->mode != 0u) {
                if (mod_bits == 1u) {
                    mod = 4u;
                } else if (mod_bits == 2u) {
                    mod = 4u;
                    punch = 1u;
                } else if (mod_bits == 3u) {
                    mod = 8u;
                } else {
                    mod = 0u;
                }
            } else {
                mod = mod_bits * 3u;
                if (mod > 3u) {
                    mod -= 1u;
                }
            }
            for (ch = 0u; ch < 4u; ch++) {
                int ra = wp * pvrtc4_channel(&w4[0]->ca, ch) +
                         wq * pvrtc4_channel(&w4[1]->ca, ch) +
                         wr * pvrtc4_channel(&w4[2]->ca, ch) +
                         ws * pvrtc4_channel(&w4[3]->ca, ch);
                int rb = wp * pvrtc4_channel(&w4[0]->cb, ch) +
                         wq * pvrtc4_channel(&w4[1]->cb, ch) +
                         wr * pvrtc4_channel(&w4[2]->cb, ch) +
                         ws * pvrtc4_channel(&w4[3]->cb, ch);
                if (ch == 3u) {
                    up_a[ch] = (ra >> 4) + ra;
                    up_b[ch] = (rb >> 4) + rb;
                } else {
                    up_a[ch] = (ra >> 6) + (ra >> 1);
                    up_b[ch] = (rb >> 6) + (rb >> 1);
                }
            }
            off = (y * width + x) * 4u;
            for (ch = 0u; ch < 4u; ch++) {
                int val;
                if (ch == 3u && punch != 0u) {
                    val = 0;
                } else {
                    val = (up_a[ch] * (8 - (int)mod) +
                           up_b[ch] * (int)mod) / 8;
                }
                out[off + ch] = clamp_u8(val);
            }
        }
    }
    free(words);
    return QS_OK;
}

/* ---------------- PVRTC1 2bpp -------------------------------------- */

typedef struct PvrtcColor {
    uint32_t a, r, g, b;
} PvrtcColor;

typedef struct PvrtcWord {
    PvrtcColor ca, cb;
    uint32_t modulation;
    int punchthrough;
} PvrtcWord;

static void pvrtc_decode_word(uint64_t w, PvrtcWord *out) {
    uint32_t seg_a = (uint32_t)((w >> 32) & 0xFFFFu);
    uint32_t seg_b = (uint32_t)((w >> 48) & 0xFFFFu);
    uint32_t op_a = (seg_a >> 15) & 1u;
    uint32_t op_b = (seg_b >> 15) & 1u;
    if (op_a != 0u) {
        out->ca.a = 15u;
        out->ca.r = (seg_a >> 10) & 0x1Fu;
        out->ca.g = (seg_a >> 5) & 0x1Fu;
        out->ca.b = expand4_5((seg_a >> 1) & 0xFu);
    } else {
        out->ca.a = ((seg_a >> 12) & 0x7u) << 1;
        out->ca.r = expand4_5((seg_a >> 8) & 0xFu);
        out->ca.g = expand4_5((seg_a >> 4) & 0xFu);
        out->ca.b = expand3_5((seg_a >> 1) & 0x7u);
    }
    if (op_b != 0u) {
        out->cb.a = 15u;
        out->cb.r = (seg_b >> 10) & 0x1Fu;
        out->cb.g = (seg_b >> 5) & 0x1Fu;
        out->cb.b = seg_b & 0x1Fu;
    } else {
        out->cb.a = ((seg_b >> 12) & 0x7u) << 1;
        out->cb.r = expand4_5((seg_b >> 8) & 0xFu);
        out->cb.g = expand4_5((seg_b >> 4) & 0xFu);
        out->cb.b = expand4_5(seg_b & 0xFu);
    }
    out->modulation = (uint32_t)(w & 0xFFFFFFFFu);
    out->punchthrough = (int)(((w >> 32) & 1u) != 0u);
}

static uint32_t pvrtc_channel(const PvrtcColor *c, uint32_t ch) {
    switch (ch) {
    case 0u:
        return c->r;
    case 1u:
        return c->g;
    case 2u:
        return c->b;
    default:
        return c->a;
    }
}

static int is_pow2_u32(uint32_t v) {
    return v != 0u && (v & (v - 1u)) == 0u;
}

static int floor_div_pow2(int v, int shift) {
    if (v >= 0) {
        return v >> shift;
    }
    return -(((-v) + ((1 << shift) - 1)) >> shift);
}

/* Reflected Morton word order from the Khronos Data Format Specification
 * (bits of Y in the lower bit of each interleaved pair). */
static uint32_t pvrtc_word_offset(uint32_t X, uint32_t Y, uint32_t word_w,
                                  uint32_t word_h) {
    uint32_t min_dim = (word_w <= word_h) ? word_w : word_h;
    uint32_t offset = 0u, shift = 0u, mask;
    for (mask = 1u; mask < min_dim; mask <<= 1) {
        offset |= ((Y & mask) | ((X & mask) << 1)) << shift;
        shift++;
    }
    offset |= ((X | Y) >> shift) << (shift * 2u);
    return offset;
}

/* Modulation weight (0..8) for PVRTC1 2bpp at image pixel (px, py). */
static int pvrtc2_weight_at(const PvrtcWord *words, uint32_t wb_x,
                            uint32_t wb_y, uint32_t width, uint32_t height,
                            int px, int py) {
    static const int k_mod_std[4] = {0, 3, 5, 8};
    uint32_t wx, wy, idx, mod_bits, xoff, yoff, val;
    const PvrtcWord *w;

    px = mod_pos(px, (int)width);
    py = mod_pos(py, (int)height);
    wx = (uint32_t)px / 8u;
    wy = (uint32_t)py / 4u;
    idx = pvrtc_word_offset(wx, wy, wb_x, wb_y);
    w = &words[idx];
    mod_bits = w->modulation;
    xoff = (uint32_t)px % 8u;
    yoff = (uint32_t)py % 4u;
    if (w->punchthrough == 0) {
        return ((mod_bits >> (yoff * 8u + xoff)) & 1u) != 0u ? 8 : 0;
    }
    if (((xoff ^ yoff) & 1u) == 0u) {
        if (xoff == 0u && yoff == 0u) {
            val = ((mod_bits >> 1) & 1u) != 0u ? 3u : 0u;
        } else if ((mod_bits & 1u) != 0u && xoff == 4u && yoff == 2u) {
            val = ((mod_bits >> 21) & 1u) != 0u ? 3u : 0u;
        } else {
            uint32_t pair = yoff * 4u + xoff / 2u;
            val = (mod_bits >> (2u * pair)) & 3u;
        }
        return k_mod_std[val];
    }
    if ((mod_bits & 1u) == 0u) {
        return (pvrtc2_weight_at(words, wb_x, wb_y, width, height, px - 1,
                                 py) +
                pvrtc2_weight_at(words, wb_x, wb_y, width, height, px + 1,
                                 py) +
                pvrtc2_weight_at(words, wb_x, wb_y, width, height, px,
                                 py - 1) +
                pvrtc2_weight_at(words, wb_x, wb_y, width, height, px,
                                 py + 1) +
                2) /
               4;
    }
    if (((mod_bits >> 20) & 1u) != 0u) {
        return (pvrtc2_weight_at(words, wb_x, wb_y, width, height, px,
                                 py - 1) +
                pvrtc2_weight_at(words, wb_x, wb_y, width, height, px,
                                 py + 1) +
                1) /
               2;
    }
    return (pvrtc2_weight_at(words, wb_x, wb_y, width, height, px - 1,
                             py) +
            pvrtc2_weight_at(words, wb_x, wb_y, width, height, px + 1,
                             py) +
            1) /
           2;
}

int qs_texture_decode_pvrtc1_2bpp(const uint8_t *src, uint32_t src_len,
                                  uint32_t width, uint32_t height,
                                  uint8_t *out, uint32_t out_len) {
    uint32_t wb_x, wb_y, i, x, y, need, ch;
    PvrtcWord *words;

    if (src == NULL || out == NULL || !dims_ok(width, height) ||
        out_len < width * height * 4u) {
        return QS_ERR_ARG;
    }
    wb_x = (width + 7u) / 8u;
    wb_y = (height + 3u) / 4u;
    if (wb_x < 2u) {
        wb_x = 2u;
    }
    if (wb_y < 2u) {
        wb_y = 2u;
    }
    if (!is_pow2_u32(wb_x) || !is_pow2_u32(wb_y)) {
        return QS_ERR_ARG;
    }
    need = wb_x * wb_y * 8u;
    if (src_len < need) {
        return QS_ERR_RANGE;
    }
    words = (PvrtcWord *)malloc((size_t)(wb_x * wb_y) * sizeof *words);
    if (words == NULL) {
        return QS_ERR_NOMEM;
    }
    for (i = 0u; i < wb_x * wb_y; i++) {
        pvrtc_decode_word(load64_le(src + 8u * i), &words[i]);
    }
    for (y = 0u; y < height; y++) {
        int ylow = floor_div_pow2((int)y - 2, 2);
        int yr = ((int)y - 2) - 4 * ylow;
        for (x = 0u; x < width; x++) {
            int xlow = floor_div_pow2((int)x - 4, 3);
            int xr = ((int)x - 4) - 8 * xlow;
            int wts[4];
            int bx[4], by[4];
            const PvrtcColor *ca[4], *cb[4];
            int mod, k;
            uint32_t off;

            wts[0] = (8 - xr) * (4 - yr);
            wts[1] = xr * (4 - yr);
            wts[2] = (8 - xr) * yr;
            wts[3] = xr * yr;
            bx[0] = xlow;
            by[0] = ylow;
            bx[1] = xlow + 1;
            by[1] = ylow;
            bx[2] = xlow;
            by[2] = ylow + 1;
            bx[3] = xlow + 1;
            by[3] = ylow + 1;
            for (k = 0; k < 4; k++) {
                uint32_t idx = pvrtc_word_offset(
                    (uint32_t)mod_pos(bx[k], (int)wb_x),
                    (uint32_t)mod_pos(by[k], (int)wb_y), wb_x, wb_y);
                ca[k] = &words[idx].ca;
                cb[k] = &words[idx].cb;
            }
            mod = pvrtc2_weight_at(words, wb_x, wb_y, width, height, (int)x,
                                   (int)y);
            off = (y * width + x) * 4u;
            for (ch = 0u; ch < 4u; ch++) {
                int raw_a = 0, raw_b = 0, val_a, val_b, val;
                for (k = 0; k < 4; k++) {
                    raw_a += (int)pvrtc_channel(ca[k], ch) * wts[k];
                    raw_b += (int)pvrtc_channel(cb[k], ch) * wts[k];
                }
                if (ch == 3u) {
                    val_a = (raw_a >> 1) + (raw_a >> 5);
                    val_b = (raw_b >> 1) + (raw_b >> 5);
                } else {
                    val_a = (raw_a >> 2) + (raw_a >> 7);
                    val_b = (raw_b >> 2) + (raw_b >> 7);
                }
                val = ((val_a * (8 - mod)) + (val_b * mod)) / 8;
                out[off + ch] = clamp_u8(val);
            }
        }
    }
    free(words);
    return QS_OK;
}

/* ---------------- ETC1 -------------------------------------------- */

int qs_texture_decode_etc1(const uint8_t *src, uint32_t src_len, uint32_t width,
                           uint32_t height, uint8_t *out, uint32_t out_len) {
    static const int k_mod[8][4] = {
        {2, 8, -2, -8},     {5, 17, -5, -17},   {9, 29, -9, -29},
        {13, 42, -13, -42}, {18, 60, -18, -60}, {24, 80, -24, -80},
        {33, 106, -33, -106}, {47, 183, -47, -183}};
    uint32_t blocks_x, blocks_y, bx, by, x, y;
    uint32_t need;

    if (src == NULL || out == NULL || !dims_ok(width, height) ||
        out_len < width * height * 4u) {
        return QS_ERR_ARG;
    }
    blocks_x = (width + 3u) / 4u;
    blocks_y = (height + 3u) / 4u;
    need = blocks_x * blocks_y * 8u;
    if (src_len < need) {
        return QS_ERR_RANGE;
    }
    for (by = 0u; by < blocks_y; by++) {
        for (bx = 0u; bx < blocks_x; bx++) {
            const uint8_t *p = src + 8u * (by * blocks_x + bx);
            uint32_t high = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                            ((uint32_t)p[2] << 8) | (uint32_t)p[3];
            uint32_t low = ((uint32_t)p[4] << 24) | ((uint32_t)p[5] << 16) |
                           ((uint32_t)p[6] << 8) | (uint32_t)p[7];
            int diff = (int)((high >> 1) & 1u);
            int flip = (int)(high & 1u);
            int cw1 = (int)((high >> 5) & 7u);
            int cw2 = (int)((high >> 2) & 7u);
            int base[2][3]; /* 5-bit RGB per subblock */
            if (diff != 0) {
                int r1 = (int)((high >> 27) & 31u);
                int g1 = (int)((high >> 19) & 31u);
                int b1 = (int)((high >> 11) & 31u);
                int dr = (int)((high >> 24) & 7u);
                int dg = (int)((high >> 16) & 7u);
                int db = (int)((high >> 8) & 7u);
                if (dr & 4) {
                    dr -= 8;
                }
                if (dg & 4) {
                    dg -= 8;
                }
                if (db & 4) {
                    db -= 8;
                }
                base[0][0] = r1;
                base[0][1] = g1;
                base[0][2] = b1;
                {
                    int r2 = r1 + dr, g2 = g1 + dg, b2 = b1 + db;
                    if (r2 < 0) r2 = 0;
                    if (r2 > 31) r2 = 31;
                    if (g2 < 0) g2 = 0;
                    if (g2 > 31) g2 = 31;
                    if (b2 < 0) b2 = 0;
                    if (b2 > 31) b2 = 31;
                    base[1][0] = r2;
                    base[1][1] = g2;
                    base[1][2] = b2;
                }
            } else {
                base[0][0] = (int)expand4_5((high >> 28) & 15u);
                base[0][1] = (int)expand4_5((high >> 20) & 15u);
                base[0][2] = (int)expand4_5((high >> 12) & 15u);
                base[1][0] = (int)expand4_5((high >> 24) & 15u);
                base[1][1] = (int)expand4_5((high >> 16) & 15u);
                base[1][2] = (int)expand4_5((high >> 8) & 15u);
            }
            for (y = 0u; y < 4u; y++) {
                for (x = 0u; x < 4u; x++) {
                    uint32_t gx = bx * 4u + x, gy = by * 4u + y;
                    int sub, sel, r, g, b, k;
                    uint32_t idx;
                    if (gx >= width || gy >= height) {
                        continue;
                    }
                    sub = flip == 0 ? (x < 2u ? 0 : 1) : (y < 2u ? 0 : 1);
                    idx = x * 4u + y;
                    sel = (int)((((low >> (idx + 16u)) & 1u) << 1) |
                                ((low >> idx) & 1u));
                    k = sub == 0 ? cw1 : cw2;
                    r = (int)expand5((uint32_t)base[sub][0]) +
                        k_mod[k][sel];
                    g = (int)expand5((uint32_t)base[sub][1]) +
                        k_mod[k][sel];
                    b = (int)expand5((uint32_t)base[sub][2]) +
                        k_mod[k][sel];
                    {
                        uint32_t off = (gy * width + gx) * 4u;
                        out[off + 0u] = clamp_u8(r);
                        out[off + 1u] = clamp_u8(g);
                        out[off + 2u] = clamp_u8(b);
                        out[off + 3u] = 255u;
                    }
                }
            }
        }
    }
    return QS_OK;
}

/* ---------------- S3TC DXT1 / DXT3 / DXT5 ------------------------- */

static void decode_rgb565(uint32_t c, uint8_t *r, uint8_t *g, uint8_t *b) {
    *r = (uint8_t)expand5((c >> 11) & 31u);
    *g = (uint8_t)((((c >> 5) & 63u) << 2) | (((c >> 5) & 63u) >> 4));
    *b = (uint8_t)expand5(c & 31u);
}

static void dxt_color_block(const uint8_t *p, int allow_3color,
                            uint32_t px, uint32_t py, uint8_t rgba[4]) {
    uint32_t c0 = (uint32_t)p[0] | ((uint32_t)p[1] << 8);
    uint32_t c1 = (uint32_t)p[2] | ((uint32_t)p[3] << 8);
    uint32_t idx = load32_le(p + 4u);
    uint32_t code = (idx >> (2u * (py * 4u + px))) & 3u;
    uint8_t col[4][4];
    uint32_t i;

    decode_rgb565(c0, &col[0][0], &col[0][1], &col[0][2]);
    col[0][3] = 255u;
    decode_rgb565(c1, &col[1][0], &col[1][1], &col[1][2]);
    col[1][3] = 255u;
    if (allow_3color && c0 <= c1) {
        for (i = 0u; i < 3u; i++) {
            col[2][i] = (uint8_t)(((uint32_t)col[0][i] + col[1][i]) / 2u);
            col[3][i] = 0u;
        }
        col[2][3] = 255u;
        col[3][3] = 0u;
    } else {
        for (i = 0u; i < 3u; i++) {
            col[2][i] =
                (uint8_t)((2u * (uint32_t)col[0][i] + col[1][i]) / 3u);
            col[3][i] =
                (uint8_t)(((uint32_t)col[0][i] + 2u * col[1][i]) / 3u);
        }
        col[2][3] = 255u;
        col[3][3] = 255u;
    }
    rgba[0] = col[code][0];
    rgba[1] = col[code][1];
    rgba[2] = col[code][2];
    rgba[3] = col[code][3];
}

static uint32_t dxt5_alpha(const uint8_t *p, uint32_t pixel) {
    uint32_t a0 = p[0], a1 = p[1];
    uint64_t bits = 0u;
    uint32_t code, i;
    for (i = 0u; i < 6u; i++) {
        bits |= (uint64_t)p[2u + i] << (8u * i);
    }
    code = (uint32_t)((bits >> (3u * pixel)) & 7u);
    if (code == 0u) {
        return a0;
    }
    if (code == 1u) {
        return a1;
    }
    if (a0 > a1) {
        return ((7u - code) * a0 + (code - 1u) * a1) / 7u;
    }
    if (code == 6u) {
        return 0u;
    }
    if (code == 7u) {
        return 255u;
    }
    return ((5u - code) * a0 + (code - 1u) * a1) / 5u;
}

int qs_texture_decode_dxt(const uint8_t *src, uint32_t src_len, uint32_t width,
                          uint32_t height, int dxt_version, uint8_t *out,
                          uint32_t out_len) {
    uint32_t blocks_x, blocks_y, bx, by, x, y, block_bytes, need;
    if (src == NULL || out == NULL || !dims_ok(width, height) ||
        out_len < width * height * 4u) {
        return QS_ERR_ARG;
    }
    if (dxt_version == 1) {
        block_bytes = 8u;
    } else if (dxt_version == 3 || dxt_version == 5) {
        block_bytes = 16u;
    } else {
        return QS_ERR_ARG;
    }
    blocks_x = (width + 3u) / 4u;
    blocks_y = (height + 3u) / 4u;
    need = blocks_x * blocks_y * block_bytes;
    if (src_len < need) {
        return QS_ERR_RANGE;
    }
    for (by = 0u; by < blocks_y; by++) {
        for (bx = 0u; bx < blocks_x; bx++) {
            const uint8_t *p = src + block_bytes * (by * blocks_x + bx);
            for (y = 0u; y < 4u; y++) {
                for (x = 0u; x < 4u; x++) {
                    uint32_t gx = bx * 4u + x, gy = by * 4u + y;
                    uint32_t pixel = y * 4u + x;
                    uint8_t rgba[4];
                    uint32_t off;
                    if (gx >= width || gy >= height) {
                        continue;
                    }
                    if (dxt_version == 1) {
                        dxt_color_block(p, 1, x, y, rgba);
                    } else if (dxt_version == 3) {
                        uint64_t abits = load64_le(p);
                        uint32_t nib = (uint32_t)((abits >> (4u * pixel)) & 0xFu);
                        dxt_color_block(p + 8u, 0, x, y, rgba);
                        rgba[3] = (uint8_t)(nib * 17u);
                    } else {
                        dxt_color_block(p + 8u, 0, x, y, rgba);
                        rgba[3] = (uint8_t)dxt5_alpha(p, pixel);
                    }
                    off = (gy * width + gx) * 4u;
                    memcpy(out + off, rgba, 4u);
                }
            }
        }
    }
    return QS_OK;
}

/* ---------------- ATC RGB / ATC RGBA ------------------------------ */

int qs_texture_decode_atc(const uint8_t *src, uint32_t src_len, uint32_t width,
                          uint32_t height, int has_alpha, uint8_t *out,
                          uint32_t out_len) {
    uint32_t blocks_x, blocks_y, bx, by, x, y, block_bytes, need;
    if (src == NULL || out == NULL || !dims_ok(width, height) ||
        out_len < width * height * 4u) {
        return QS_ERR_ARG;
    }
    block_bytes = has_alpha ? 16u : 8u;
    blocks_x = (width + 3u) / 4u;
    blocks_y = (height + 3u) / 4u;
    need = blocks_x * blocks_y * block_bytes;
    if (src_len < need) {
        return QS_ERR_RANGE;
    }
    for (by = 0u; by < blocks_y; by++) {
        for (bx = 0u; bx < blocks_x; bx++) {
            const uint8_t *p = src + block_bytes * (by * blocks_x + bx);
            for (y = 0u; y < 4u; y++) {
                for (x = 0u; x < 4u; x++) {
                    uint32_t gx = bx * 4u + x, gy = by * 4u + y;
                    uint32_t pixel = y * 4u + x;
                    uint8_t rgba[4];
                    uint32_t off;
                    if (gx >= width || gy >= height) {
                        continue;
                    }
                    if (has_alpha) {
                        /* Provisional alpha-palette model (linear 8-entry
                         * interpolation between big-endian endpoints a0/a1,
                         * 3-bit big-endian indices). */
                        const uint8_t *ap = p;
                        uint32_t a0 = ap[0], a1 = ap[1];
                        uint64_t bits = 0u;
                        uint32_t code, i;
                        for (i = 0u; i < 6u; i++) {
                            bits = (bits << 8) | (uint64_t)ap[2u + i];
                        }
                        code = (uint32_t)((bits >> (48u - 3u * (pixel + 1u))) & 7u);
                        dxt_color_block(p + 8u, 0, x, y, rgba);
                        rgba[3] = (uint8_t)(((7u - code) * a0 + code * a1 +
                                             3u) /
                                            7u);
                    } else {
                        dxt_color_block(p, 0, x, y, rgba);
                    }
                    off = (gy * width + gx) * 4u;
                    memcpy(out + off, rgba, 4u);
                }
            }
        }
    }
    return QS_OK;
}

/* ---------------- Dispatcher -------------------------------------- */

int qs_texture_transcode(uint32_t gl_format, const uint8_t *src,
                         uint32_t src_len, uint32_t width, uint32_t height,
                         uint8_t *out, uint32_t out_len) {
    if (src == NULL || out == NULL || !dims_ok(width, height)) {
        return QS_ERR_ARG;
    }
    if (!qs_texture_format_supported(gl_format)) {
        return QS_ERR_UNSUPPORTED;
    }
    if (out_len < width * height * 4u) {
        return QS_ERR_RANGE;
    }
    switch (gl_format) {
    case QS_TEX_PVRTC1_2_RGB:
    case QS_TEX_PVRTC1_2_RGBA:
        return qs_texture_decode_pvrtc1_2bpp(src, src_len, width, height, out,
                                             out_len);
    case QS_TEX_PVRTC1_4_RGB:
    case QS_TEX_PVRTC1_4_RGBA:
        return qs_texture_decode_pvrtc1_4bpp(src, src_len, width, height, out,
                                             out_len);
    case QS_TEX_ETC1_RGB8:
        return qs_texture_decode_etc1(src, src_len, width, height, out,
                                      out_len);
    case QS_TEX_ATC_RGB:
        return qs_texture_decode_atc(src, src_len, width, height, 0, out,
                                     out_len);
    case QS_TEX_ATC_RGBA:
        return qs_texture_decode_atc(src, src_len, width, height, 1, out,
                                     out_len);
    case QS_TEX_DXT1:
        return qs_texture_decode_dxt(src, src_len, width, height, 1, out,
                                     out_len);
    case QS_TEX_DXT3:
        return qs_texture_decode_dxt(src, src_len, width, height, 3, out,
                                     out_len);
    case QS_TEX_DXT5:
        return qs_texture_decode_dxt(src, src_len, width, height, 5, out,
                                     out_len);
    default:
        return QS_ERR_UNSUPPORTED;
    }
}
