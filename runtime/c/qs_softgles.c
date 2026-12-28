/* Quarkstar software GLES 2.0 rendering backend (C runtime, Phase 6).
 * Original code; no game data.
 *
 * Executes linked GLSL ES subset programs (qs_glsl.c) on the CPU and
 * rasterizes triangles into an RGBA8888 + float-depth framebuffer. It covers
 * the GLES 2.0 state the guest API surface exposes: clear (color/depth),
 * scissor/viewport, depth test/mask, alpha blending, back-face culling,
 * triangle lists/strips/fans, client or VBO attribute arrays, 16/32-bit
 * element indices, FBO/renderbuffer/texture attachments and glReadPixels.
 * It is the headless/portable rendering path; the optional SDL2 host window
 * presents these pixels (qs_host_sdl.c). This is not a full GLES conformance
 * implementation: unsupported state (stencil, MSAA, cube maps, mipmaps,
 * perspective clipping beyond w <= 0 rejection) is ignored rather than
 * guessed.
 */
#include "qs_gles.h"
#include "qs_softgles.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern volatile unsigned long g_host_frame_index;

#define SOFT_MAX_PIXELS (64u * 1024u * 1024u)
#define SOFT_MAX_VARYINGS 24u
#define SOFT_MAX_VERTICES (1u << 20)

#define GL_POINTS 0x0000u
#define GL_LINES 0x0001u
#define GL_LINE_LOOP 0x0002u
#define GL_LINE_STRIP 0x0003u
#define GL_TRIANGLES 0x0004u
#define GL_TRIANGLE_STRIP 0x0005u
#define GL_TRIANGLE_FAN 0x0006u

#define GL_COLOR_BUFFER_BIT 0x4000u
#define GL_DEPTH_BUFFER_BIT 0x0100u

#define GL_DEPTH_TEST 0x0B71u
#define GL_BLEND 0x0BE2u
#define GL_SCISSOR_TEST 0x0C11u
#define GL_CULL_FACE 0x0B44u

#define GL_NEVER 0x0200u
#define GL_LESS 0x0201u
#define GL_EQUAL 0x0202u
#define GL_LEQUAL 0x0203u
#define GL_GREATER 0x0204u
#define GL_NOTEQUAL 0x0205u
#define GL_GEQUAL 0x0206u
#define GL_ALWAYS 0x0207u

#define GL_FRONT 0x0404u
#define GL_BACK 0x0405u
#define GL_FRONT_AND_BACK 0x0406u
#define GL_CW 0x0900u
#define GL_CCW 0x0901u

#define GL_ZERO 0u
#define GL_ONE 1u
#define GL_SRC_COLOR 0x0300u
#define GL_ONE_MINUS_SRC_COLOR 0x0301u
#define GL_SRC_ALPHA 0x0302u
#define GL_ONE_MINUS_SRC_ALPHA 0x0303u
#define GL_DST_ALPHA 0x0304u
#define GL_ONE_MINUS_DST_ALPHA 0x0305u
#define GL_DST_COLOR 0x0306u
#define GL_ONE_MINUS_DST_COLOR 0x0307u

#define GL_FLOAT 0x1406u
#define GL_BYTE 0x1400u
#define GL_UNSIGNED_BYTE 0x1401u
#define GL_SHORT 0x1402u
#define GL_UNSIGNED_SHORT 0x1403u
#define GL_INT 0x1404u
#define GL_UNSIGNED_INT 0x1405u

typedef struct QsSoftGles {
    uint32_t width;
    uint32_t height;
    uint8_t *color; /* RGBA8888, row 0 = bottom */
    float *depth;
    uint32_t draws;
    uint32_t vertices;
    uint32_t fragments;
    uint32_t presents;
} QsSoftGles;

typedef struct SoftTarget {
    uint8_t *color;
    float *depth;
    uint32_t w;
    uint32_t h;
    QsGlFramebuffer *fb;
} SoftTarget;

static int is_enabled(const QsGles *g, uint32_t cap) {
    uint32_t i;
    for (i = 0u; i < g->enabled_count; i++) {
        if (g->enabled[i] == cap) {
            return 1;
        }
    }
    return 0;
}

/* Diagnostic draw filter: QS_SKIP_DRAW_BEFORE=<frame> skips every draw in
 * earlier frames; QS_ONLY_PROG=<comma list> restricts rasterization to the
 * listed program names. Both are opt-in traces, off by default. */
static int soft_draw_filter(uint32_t name) {
    static int init = 0;
    static unsigned long skip_before = 0ul;
    static uint32_t allow[64];
    static int allow_n = -1;
    if (!init) {
        const char *sb = getenv("QS_SKIP_DRAW_BEFORE");
        const char *op = getenv("QS_ONLY_PROG");
        init = 1;
        if (sb != NULL && sb[0] != '\0') {
            skip_before = strtoul(sb, NULL, 0);
        }
        if (op != NULL && op[0] != '\0') {
            allow_n = 0;
            while (*op != '\0' && allow_n < 64) {
                char *end = NULL;
                unsigned long v = strtoul(op, &end, 0);
                if (end == op) {
                    break;
                }
                allow[allow_n++] = (uint32_t)v;
                op = end;
                while (*op == ',' || *op == ' ') {
                    op++;
                }
            }
        }
    }
    if (skip_before != 0ul &&
        (unsigned long)g_host_frame_index < skip_before) {
        return 1;
    }
    if (allow_n >= 0) {
        int i;
        for (i = 0; i < allow_n; i++) {
            if (allow[i] == name) {
                return 0;
            }
        }
        return 1;
    }
    return 0;
}

static int soft_trace_frame_ok(void) {
    static int init = 0;
    static unsigned long from = 0ul;
    if (!init) {
        const char *e = getenv("QS_TRACE_DRAW_FROM");
        init = 1;
        if (e != NULL && e[0] != '\0') {
            from = strtoul(e, NULL, 0);
        }
    }
    return (unsigned long)g_host_frame_index >= from;
}

static int soft_trace_name_wanted(uint32_t name) {
    const char *tn = getenv("QS_TRACE_DRAW_NAME");
    if (tn == NULL || tn[0] == '\0') {
        return name >= 100u;
    }
    while (*tn != '\0') {
        char *end = NULL;
        unsigned long v = strtoul(tn, &end, 0);
        if (end != tn && (uint32_t)v == name) {
            return 1;
        }
        if (end == tn) {
            break;
        }
        tn = end;
        while (*tn == ',' || *tn == ' ') {
            tn++;
        }
    }
    return 0;
}

static float clampf(float v, float lo, float hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static uint8_t to_byte(float v) {
    if (!(v == v)) {
        return 0u;
    }
    v = clampf(v, 0.0f, 1.0f);
    return (uint8_t)(v * 255.0f + 0.5f);
}

static int reserve_target(QsGlFramebuffer *fb) {
    uint32_t w = fb->width, h = fb->height;
    uint64_t pixels = (uint64_t)w * (uint64_t)h;
    if (w == 0u || h == 0u || pixels > SOFT_MAX_PIXELS) {
        return 0;
    }
    if (fb->alloc_w == w && fb->alloc_h == h && fb->color != NULL &&
        fb->depth != NULL) {
        return 1;
    }
    {
        uint8_t *color = (uint8_t *)calloc((size_t)pixels, 4u);
        float *depth = (float *)malloc((size_t)pixels * sizeof(float));
        uint32_t i;
        if (color == NULL || depth == NULL) {
            free(color);
            free(depth);
            return 0;
        }
        for (i = 0u; i < (uint32_t)pixels; i++) {
            depth[i] = 1.0f;
        }
        free(fb->color);
        free(fb->depth);
        fb->color = color;
        fb->depth = depth;
        fb->alloc_w = w;
        fb->alloc_h = h;
    }
    return 1;
}

static int target_acquire(QsGles *g, SoftTarget *t) {
    QsSoftGles *s = g->soft;
    memset(t, 0, sizeof *t);
    if (s == NULL) {
        return 0;
    }
    if (g->bound_framebuffer == 0u) {
        t->color = s->color;
        t->depth = s->depth;
        t->w = s->width;
        t->h = s->height;
        return t->color != NULL && t->depth != NULL;
    }
    {
        QsGlFramebuffer *fb =
            qs_gles_framebuffer_mut(g, g->bound_framebuffer);
        if (fb == NULL || !reserve_target(fb)) {
            return 0;
        }
        t->color = fb->color;
        t->depth = fb->depth;
        t->w = fb->width;
        t->h = fb->height;
        t->fb = fb;
        return 1;
    }
}

static void target_sync(QsGles *g, SoftTarget *t) {
    QsGlFramebuffer *fb = t->fb;
    if (fb == NULL || fb->color == NULL) {
        return;
    }
    if (fb->color_texture != 0u) {
        QsGlTexture *tex = qs_gles_texture_mut(g, fb->color_texture);
        if (tex != NULL) {
            uint32_t bytes = fb->width * fb->height * 4u;
            uint8_t *p = (uint8_t *)realloc(tex->rgba, bytes);
            if (p != NULL) {
                memcpy(p, fb->color, bytes);
                tex->rgba = p;
                tex->rgba_len = bytes;
                tex->width = fb->width;
                tex->height = fb->height;
                tex->decoded_format = 0x1908u; /* GL_RGBA */
            }
        }
    }
    if (fb->color_rb != 0u) {
        QsGlRenderbuffer *rb = qs_gles_renderbuffer_mut(g, fb->color_rb);
        if (rb != NULL) {
            uint32_t bytes = fb->width * fb->height * 4u;
            uint8_t *p = (uint8_t *)realloc(rb->color, bytes);
            if (p != NULL) {
                memcpy(p, fb->color, bytes);
                rb->color = p;
                rb->color_w = fb->width;
                rb->color_h = fb->height;
            }
        }
    }
}

/* ---------------------------- API -------------------------------- */

int qs_gles_soft_init(QsGles *g, uint32_t width, uint32_t height) {
    QsSoftGles *s;
    uint64_t pixels;
    if (g == NULL || width == 0u || height == 0u) {
        return QS_ERR_ARG;
    }
    pixels = (uint64_t)width * (uint64_t)height;
    if (pixels > SOFT_MAX_PIXELS) {
        return QS_ERR_RANGE;
    }
    if (g->soft != NULL) {
        qs_gles_soft_destroy(g);
    }
    s = (QsSoftGles *)calloc(1u, sizeof *s);
    if (s == NULL) {
        return QS_ERR_NOMEM;
    }
    s->color = (uint8_t *)calloc((size_t)pixels, 4u);
    s->depth = (float *)malloc((size_t)pixels * sizeof(float));
    if (s->color == NULL || s->depth == NULL) {
        free(s->color);
        free(s->depth);
        free(s);
        return QS_ERR_NOMEM;
    }
    {
        uint32_t i;
        for (i = 0u; i < (uint32_t)pixels; i++) {
            s->depth[i] = 1.0f;
            s->color[i * 4u + 3u] = 255u;
        }
    }
    s->width = width;
    s->height = height;
    g->soft = s;
    g->viewport[0] = 0;
    g->viewport[1] = 0;
    g->viewport[2] = (int32_t)width;
    g->viewport[3] = (int32_t)height;
    g->scissor[0] = 0;
    g->scissor[1] = 0;
    g->scissor[2] = (int32_t)width;
    g->scissor[3] = (int32_t)height;
    return QS_OK;
}

int qs_gles_soft_resize(QsGles *g, uint32_t width, uint32_t height) {
    uint32_t old_w, old_h;
    if (g == NULL || g->soft == NULL || width == 0u || height == 0u) {
        return QS_ERR_ARG;
    }
    if ((uint64_t)width * (uint64_t)height > SOFT_MAX_PIXELS) {
        return QS_ERR_RANGE;
    }
    old_w = g->soft->width;
    old_h = g->soft->height;
    {
        uint32_t i;
        uint64_t pixels = (uint64_t)width * (uint64_t)height;
        uint8_t *color = (uint8_t *)calloc((size_t)pixels, 4u);
        float *depth = (float *)malloc((size_t)pixels * sizeof(float));
        if (color == NULL || depth == NULL) {
            free(color);
            free(depth);
            return QS_ERR_NOMEM;
        }
        for (i = 0u; i < (uint32_t)pixels; i++) {
            depth[i] = 1.0f;
            color[i * 4u + 3u] = 255u;
        }
        free(g->soft->color);
        free(g->soft->depth);
        g->soft->color = color;
        g->soft->depth = depth;
        g->soft->width = width;
        g->soft->height = height;
    }
    if (g->viewport[0] == 0 && g->viewport[1] == 0 &&
        g->viewport[2] == (int32_t)old_w && g->viewport[3] == (int32_t)old_h) {
        g->viewport[2] = (int32_t)width;
        g->viewport[3] = (int32_t)height;
    }
    if (g->scissor[0] == 0 && g->scissor[1] == 0 &&
        g->scissor[2] == (int32_t)old_w && g->scissor[3] == (int32_t)old_h) {
        g->scissor[2] = (int32_t)width;
        g->scissor[3] = (int32_t)height;
    }
    return QS_OK;
}

void qs_gles_soft_destroy(QsGles *g) {
    uint32_t i;
    if (g == NULL) {
        return;
    }
    if (g->soft != NULL) {
        free(g->soft->color);
        free(g->soft->depth);
        free(g->soft);
        g->soft = NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_RENDERBUFFERS; i++) {
        free(g->renderbuffers[i].color);
        g->renderbuffers[i].color = NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_FRAMEBUFFERS; i++) {
        free(g->framebuffers[i].color);
        free(g->framebuffers[i].depth);
        g->framebuffers[i].color = NULL;
        g->framebuffers[i].depth = NULL;
    }
}

const uint8_t *qs_gles_default_pixels(const QsGles *g, uint32_t *width,
                                      uint32_t *height) {
    if (width != NULL) {
        *width = 0u;
    }
    if (height != NULL) {
        *height = 0u;
    }
    if (g == NULL || g->soft == NULL) {
        return NULL;
    }
    if (width != NULL) {
        *width = g->soft->width;
    }
    if (height != NULL) {
        *height = g->soft->height;
    }
    return g->soft->color;
}

uint32_t qs_gles_soft_draws(const QsGles *g) {
    return (g != NULL && g->soft != NULL) ? g->soft->draws : 0u;
}

uint32_t qs_gles_soft_fragments(const QsGles *g) {
    return (g != NULL && g->soft != NULL) ? g->soft->fragments : 0u;
}

uint32_t qs_gles_soft_vertices(const QsGles *g) {
    return (g != NULL && g->soft != NULL) ? g->soft->vertices : 0u;
}

uint32_t qs_gles_soft_presents(const QsGles *g) {
    return (g != NULL && g->soft != NULL) ? g->soft->presents : 0u;
}

int qs_gles_present(QsGles *g) {
    if (g == NULL) {
        return QS_ERR_ARG;
    }
    g->present_calls++;
    if (g->soft != NULL) {
        g->soft->presents++;
    }
    return QS_OK;
}

int qs_gles_soft_clear(QsGles *g, uint32_t mask) {
    SoftTarget t;
    uint32_t x0 = 0u, y0 = 0u, x1, y1, x, y;
    if (g == NULL || g->soft == NULL) {
        return QS_OK;
    }
    if (!target_acquire(g, &t)) {
        return QS_OK;
    }
    x1 = t.w;
    y1 = t.h;
    if (is_enabled(g, GL_SCISSOR_TEST)) {
        int32_t sx = g->scissor[0], sy = g->scissor[1];
        int32_t sw = g->scissor[2], sh = g->scissor[3];
        if (sw < 0) {
            sw = 0;
        }
        if (sh < 0) {
            sh = 0;
        }
        if (sx > 0) {
            x0 = (uint32_t)sx;
        }
        if (sy > 0) {
            y0 = (uint32_t)sy;
        }
        if ((uint32_t)(sx + sw) < x1 && sx + sw > 0) {
            x1 = (uint32_t)(sx + sw);
        }
        if ((uint32_t)(sy + sh) < y1 && sy + sh > 0) {
            y1 = (uint32_t)(sy + sh);
        }
        if (x0 > x1) {
            x0 = x1;
        }
        if (y0 > y1) {
            y0 = y1;
        }
    }
    if ((mask & GL_COLOR_BUFFER_BIT) != 0u) {
        uint8_t c[4];
        c[0] = to_byte(g->clear_color[0]);
        c[1] = to_byte(g->clear_color[1]);
        c[2] = to_byte(g->clear_color[2]);
        c[3] = to_byte(g->clear_color[3]);
        for (y = y0; y < y1; y++) {
            uint8_t *row = t.color + ((size_t)y * t.w + x0) * 4u;
            for (x = x0; x < x1; x++) {
                row[0] = c[0];
                row[1] = c[1];
                row[2] = c[2];
                row[3] = c[3];
                row += 4;
            }
        }
    }
    if ((mask & GL_DEPTH_BUFFER_BIT) != 0u && g->depth_mask != 0) {
        float d = clampf(g->clear_depth, 0.0f, 1.0f);
        for (y = y0; y < y1; y++) {
            float *row = t.depth + (size_t)y * t.w + x0;
            for (x = x0; x < x1; x++) {
                row[x - x0] = d;
            }
        }
    }
    target_sync(g, &t);
    return QS_OK;
}

int qs_gles_soft_read_pixels(QsGles *g, int32_t x, int32_t y, uint32_t w,
                             uint32_t h, uint8_t *out, uint32_t out_len) {
    SoftTarget t;
    uint32_t i, j;
    if (g == NULL || g->soft == NULL || out == NULL) {
        return QS_ERR_ARG;
    }
    if ((uint64_t)w * (uint64_t)h * 4u > out_len) {
        return QS_ERR_RANGE;
    }
    memset(out, 0, (size_t)w * (size_t)h * 4u);
    if (!target_acquire(g, &t)) {
        return QS_OK;
    }
    for (j = 0u; j < h; j++) {
        int64_t sy = (int64_t)y + (int64_t)j;
        if (sy < 0 || sy >= (int64_t)t.h) {
            continue;
        }
        for (i = 0u; i < w; i++) {
            int64_t sx = (int64_t)x + (int64_t)i;
            if (sx < 0 || sx >= (int64_t)t.w) {
                continue;
            }
            memcpy(out + ((size_t)j * w + i) * 4u,
                   t.color + ((size_t)sy * t.w + (size_t)sx) * 4u, 4u);
        }
    }
    return QS_OK;
}

/* ------------------------- texture sampling ---------------------- */

static int soft_sample_texture(void *ctx, int unit, float u, float v,
                               float out[4]) {
    QsGles *g = (QsGles *)ctx;
    QsGlTexture *t;
    uint32_t bound = 0u;
    float w, h, fx, fy, tx, ty;
    int x0, x1, y0, y1;
    out[0] = 0.0f;
    out[1] = 0.0f;
    out[2] = 0.0f;
    out[3] = 1.0f;
    if (g == NULL) {
        return -1;
    }
    bound = (unit >= 0 && (uint32_t)unit < QS_GLES_MAX_TEX_UNITS)
                ? g->bound_textures[unit]
                : (unit == 0 ? g->bound_texture : 0u);
    t = qs_gles_texture_mut(g, bound);
    if (t == NULL || t->rgba == NULL || t->width == 0u || t->height == 0u) {
        return -1;
    }
    w = (float)t->width;
    h = (float)t->height;
    if (!(u == u) || !(v == v)) {
        return -1;
    }
    {
        int nearest = (t->mag_filter == 0x2600u) ||
                      (t->min_filter == 0x2600u ||
                       t->min_filter == 0x2700u ||
                       t->min_filter == 0x2702u);
        if (t->wrap_s == 0x2901u) { /* GL_REPEAT */
            u = u - floorf(u);
        } else if (t->wrap_s == 0x8370u) { /* GL_MIRRORED_REPEAT */
            float m = u - 2.0f * floorf(u * 0.5f);
            u = m > 1.0f ? 2.0f - m : m;
        } else { /* GL_CLAMP_TO_EDGE / GL_CLAMP */
            u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
        }
        if (t->wrap_t == 0x2901u) {
            v = v - floorf(v);
        } else if (t->wrap_t == 0x8370u) {
            float m = v - 2.0f * floorf(v * 0.5f);
            v = m > 1.0f ? 2.0f - m : m;
        } else {
            v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
        }
        if (nearest) {
            int nx = (int)floorf(u * w);
            int ny = (int)floorf(v * h);
            uint32_t c;
            if (nx < 0) nx = 0;
            if (nx >= (int)t->width) nx = (int)t->width - 1;
            if (ny < 0) ny = 0;
            if (ny >= (int)t->height) ny = (int)t->height - 1;
            {
                const uint8_t *p =
                    t->rgba + ((size_t)(uint32_t)ny * t->width + (uint32_t)nx) * 4u;
                for (c = 0u; c < 4u; c++) {
                    out[c] = (float)p[c] / 255.0f;
                }
            }
            return 0;
        }
    }
    fx = u * w - 0.5f;
    fy = v * h - 0.5f;
    if (fx <= 0.0f) {
        x0 = 0;
        x1 = 0;
        tx = 0.0f;
    } else if (fx >= w - 1.0f) {
        x0 = (int)w - 1;
        x1 = x0;
        tx = 0.0f;
    } else {
        x0 = (int)fx;
        x1 = x0 + 1;
        tx = fx - (float)x0;
    }
    if (fy <= 0.0f) {
        y0 = 0;
        y1 = 0;
        ty = 0.0f;
    } else if (fy >= h - 1.0f) {
        y0 = (int)h - 1;
        y1 = y0;
        ty = 0.0f;
    } else {
        y0 = (int)fy;
        y1 = y0 + 1;
        ty = fy - (float)y0;
    }
    {
        uint32_t c;
        for (c = 0u; c < 4u; c++) {
            const uint8_t *p00 =
                t->rgba + ((size_t)y0 * t->width + (uint32_t)x0) * 4u;
            const uint8_t *p10 =
                t->rgba + ((size_t)y0 * t->width + (uint32_t)x1) * 4u;
            const uint8_t *p01 =
                t->rgba + ((size_t)y1 * t->width + (uint32_t)x0) * 4u;
            const uint8_t *p11 =
                t->rgba + ((size_t)y1 * t->width + (uint32_t)x1) * 4u;
            float a = (float)p00[c] * (1.0f - tx) + (float)p10[c] * tx;
            float b = (float)p01[c] * (1.0f - tx) + (float)p11[c] * tx;
            out[c] = (a * (1.0f - ty) + b * ty) / 255.0f;
        }
    }
    return 0;
}

/* ------------------------ vertex attributes ---------------------- */

static uint32_t attr_type_size(uint32_t type) {
    switch (type) {
    case GL_BYTE:
    case GL_UNSIGNED_BYTE:
        return 1u;
    case GL_SHORT:
    case GL_UNSIGNED_SHORT:
        return 2u;
    case GL_FLOAT:
    case GL_INT:
    case GL_UNSIGNED_INT:
        return 4u;
    default:
        return 0u;
    }
}

static float decode_attr(uint32_t type, int normalized, const uint8_t *p) {
    switch (type) {
    case GL_FLOAT: {
        float f = 0.0f;
        memcpy(&f, p, 4u);
        return f;
    }
    case GL_BYTE: {
        int8_t v = (int8_t)p[0];
        return normalized ? (v == -128 ? -1.0f : (float)v / 127.0f) : (float)v;
    }
    case GL_UNSIGNED_BYTE:
        return normalized ? (float)p[0] / 255.0f : (float)p[0];
    case GL_SHORT: {
        int16_t v = 0;
        memcpy(&v, p, 2u);
        return normalized ? (v == -32768 ? -1.0f : (float)v / 32767.0f)
                          : (float)v;
    }
    case GL_UNSIGNED_SHORT: {
        uint16_t v = 0;
        memcpy(&v, p, 2u);
        return normalized ? (float)v / 65535.0f : (float)v;
    }
    case GL_INT:
    case GL_UNSIGNED_INT: {
        int32_t v = 0;
        memcpy(&v, p, 4u);
        return (float)v;
    }
    default:
        return 0.0f;
    }
}

static int fetch_attrib(QsGles *g, uint32_t location, uint32_t vertex,
                        float out[4]) {
    const QsGlAttribState *a;
    uint32_t comps, ts, stride, offset, i;
    if (location >= QS_GLES_MAX_ATTRIBS) {
        return -1;
    }
    a = &g->attribs[location];
    if (!a->enabled) {
        if (a->has_value) {
            for (i = 0u; i < 4u; i++) {
                out[i] = a->value[i];
            }
        } else {
            out[0] = 0.0f;
            out[1] = 0.0f;
            out[2] = 0.0f;
            out[3] = 1.0f;
        }
        return 0;
    }
    comps = a->size > 0 && a->size <= 4 ? (uint32_t)a->size : 4u;
    ts = attr_type_size(a->type);
    if (ts == 0u) {
        return -1;
    }
    stride = a->stride != 0u ? a->stride : comps * ts;
    offset = vertex * stride + a->ptr;
    out[0] = 0.0f;
    out[1] = 0.0f;
    out[2] = 0.0f;
    out[3] = 1.0f;
    if (a->buffer != 0u) {
        const QsGlBuffer *b = qs_gles_find_buffer(g, a->buffer);
        if (b == NULL || b->data == NULL ||
            offset > b->size || comps * ts > b->size - offset) {
            return -1;
        }
        for (i = 0u; i < comps; i++) {
            out[i] = decode_attr(a->type, a->normalized,
                                 b->data + offset + i * ts);
        }
    } else {
        uint8_t tmp[4];
        if (a->ptr == 0u) {
            return -1;
        }
        for (i = 0u; i < comps; i++) {
            if (qs_mem_read(g->mem, offset + i * ts, tmp, ts) != QS_OK) {
                return -1;
            }
            out[i] = decode_attr(a->type, a->normalized, tmp);
        }
    }
    return 0;
}

/* -------------------------- rasterizer --------------------------- */

static int depth_pass(uint32_t func, float src, float dst) {
    switch (func) {
    case GL_NEVER:
        return 0;
    case GL_EQUAL:
        return src == dst;
    case GL_LEQUAL:
        return src <= dst;
    case GL_GREATER:
        return src > dst;
    case GL_NOTEQUAL:
        return src != dst;
    case GL_GEQUAL:
        return src >= dst;
    case GL_ALWAYS:
        return 1;
    case GL_LESS:
    default:
        return src < dst;
    }
}

static float blend_channel(uint32_t factor, const float src[4],
                           const float dst[4], int ch) {
    float sc = ch == 3 ? src[3] : src[ch];
    float dc = ch == 3 ? dst[3] : dst[ch];
    switch (factor) {
    case GL_ZERO:
        return 0.0f;
    case GL_ONE:
        return 1.0f;
    case GL_SRC_COLOR:
        return sc;
    case GL_ONE_MINUS_SRC_COLOR:
        return 1.0f - sc;
    case GL_SRC_ALPHA:
        return src[3];
    case GL_ONE_MINUS_SRC_ALPHA:
        return 1.0f - src[3];
    case GL_DST_ALPHA:
        return dst[3];
    case GL_ONE_MINUS_DST_ALPHA:
        return 1.0f - dst[3];
    case GL_DST_COLOR:
        return dc;
    case GL_ONE_MINUS_DST_COLOR:
        return 1.0f - dc;
    default:
        return 1.0f;
    }
}

static void shade_triangle(QsGles *g, SoftTarget *t, QsGlProgram *p,
                           QsGlslExec *base_ex, const uint32_t idx[3]) {
    float pos[3][4];
    float vvar[3][SOFT_MAX_VARYINGS * 4u];
    float sx[3], sy[3], sz[3], invw[3];
    float area;
    int v, rc;
    QsGlslExec tri_ex;
    uint32_t nv = qs_glsl_varying_count(p->glsl);
    uint32_t varying_bytes = nv * 4u * sizeof(float);
    uint32_t attr_count = qs_glsl_attrib_count(p->glsl);
    uint32_t a;
    int minx, maxx, miny, maxy, px, py;
    int use_depth = is_enabled(g, GL_DEPTH_TEST);
    int use_blend = is_enabled(g, GL_BLEND);
    int use_cull = is_enabled(g, GL_CULL_FACE);
    float vx, vy, vw, vh;

    if (varying_bytes > sizeof vvar[0]) {
        varying_bytes = sizeof vvar[0];
        nv = SOFT_MAX_VARYINGS;
    }
    /* Keep the per-triangle varying pointer local: storing it in the
     * caller-owned base_ex would leave a dangling pointer after return. */
    tri_ex = *base_ex;
    tri_ex.varyings = vvar[0];
    {
        static int dbg_trace = -1;
        static int dbg_tris = 0;
        int dbg_name = soft_trace_name_wanted(p->name);
        if (dbg_trace < 0) {
            dbg_trace = getenv("QS_TRACE_DRAW") != NULL ? 1 : 0;
        }
        if (dbg_trace && dbg_name && soft_trace_frame_ok() && dbg_tris < 96) {
            dbg_tris++;
            fprintf(stderr, "QSDRAW tri name=%u attrs=%u nv=%u idx=%u,%u,%u\n",
                    p->name, attr_count, nv, idx[0], idx[1], idx[2]);
            fprintf(stderr, "\n");
        }
    }
    for (v = 0; v < 3; v++) {
        float attrib4[QS_GLES_MAX_ATTRIBS * 4u];
        QsGlslExec ex = tri_ex;
        int attr_rc = 0;
        memset(attrib4, 0, sizeof attrib4);
        for (a = 0u; a < attr_count && a < QS_GLES_MAX_ATTRIBS; a++) {
            if (fetch_attrib(g, a, idx[v], attrib4 + a * 4u) != 0) {
                attr_rc = -1;
                attrib4[a * 4u + 0u] = 0.0f;
                attrib4[a * 4u + 1u] = 0.0f;
                attrib4[a * 4u + 2u] = 0.0f;
                attrib4[a * 4u + 3u] = 1.0f;
            }
        }
        memset(vvar[v], 0, varying_bytes);
        ex.attrib_values = attrib4;
        ex.varyings = vvar[v];
        rc = qs_glsl_run_vertex(p->glsl, &ex, pos[v]);
        if (getenv("QS_TRACE_DRAW") != NULL && soft_trace_frame_ok() &&
            soft_trace_name_wanted(p->name)) {
            if (p->uniform_values != NULL) {
                int ui;
                fprintf(stderr, "QSDRAW U");
                for (ui = 0; ui < 48; ui++) {
                    fprintf(stderr, "%s%.3f", ui ? "," : "", (double)p->uniform_values[ui]);
                }
                fprintf(stderr, "\n");
            }
            fprintf(stderr, "QSDRAW v=%d rc=%d attr_rc=%d a0=%.3f,%.3f,%.3f,%.3f a1=%.3f,%.3f,%.3f,%.3f a2=%.3f,%.3f,%.3f,%.3f pos=%.3f,%.3f,%.3f,%.3f\n",
                    v, rc, attr_rc,
                    attrib4[0], attrib4[1], attrib4[2], attrib4[3],
                    attrib4[4], attrib4[5], attrib4[6], attrib4[7],
                    attrib4[8], attrib4[9], attrib4[10], attrib4[11],
                    pos[v][0], pos[v][1], pos[v][2], pos[v][3]);
            {
                uint32_t ai;
                for (ai = 0u; ai < attr_count && ai < 4u; ai++) {
                    const QsGlAttribState *as = &g->attribs[ai];
                    fprintf(stderr, "QSDRAW attr%u en=%d size=%d type=0x%x norm=%d stride=%u buf=%u ptr=0x%08x hasv=%d v=%.2f,%.2f,%.2f,%.2f\n",
                            (unsigned)ai, as->enabled, as->size,
                            (unsigned)as->type, as->normalized,
                            (unsigned)as->stride, (unsigned)as->buffer,
                            (unsigned)as->ptr, as->has_value,
                            as->value[0], as->value[1], as->value[2], as->value[3]);
                }
                if (getenv("QS_TRACE_DRAW_NAME") != NULL && attr_count >= 3u &&
                    g->attribs[2].buffer == 0u && g->attribs[2].ptr != 0u) {
                    uint8_t raw[24];
                    uint32_t stride = g->attribs[2].stride != 0u
                                          ? g->attribs[2].stride
                                          : 24u;
                    uint32_t raw_addr = g->attribs[2].ptr + idx[v] * stride;
                    uint32_t bi;
                    if (stride <= sizeof raw &&
                        qs_mem_read(g->mem, raw_addr, raw, stride) == QS_OK) {
                        fprintf(stderr, "QSDRAW raw addr=0x%08x:", (unsigned)raw_addr);
                        for (bi = 0u; bi < stride; bi++) {
                            fprintf(stderr, " %02x", raw[bi]);
                        }
                        fprintf(stderr, "\n");
                    }
                }
            }
        }
        if (rc != 0) {
            return;
        }
        if (!(pos[v][3] > 1e-7f)) {
            return; /* clip: reject triangles crossing or behind w <= 0 */
        }
    }
    vx = (float)g->viewport[0];
    vy = (float)g->viewport[1];
    vw = (float)g->viewport[2];
    vh = (float)g->viewport[3];
    if (vw <= 0.0f || vh <= 0.0f) {
        return;
    }
    for (v = 0; v < 3; v++) {
        invw[v] = 1.0f / pos[v][3];
        sx[v] = vx + (pos[v][0] * invw[v] * 0.5f + 0.5f) * vw;
        sy[v] = vy + (pos[v][1] * invw[v] * 0.5f + 0.5f) * vh;
        sz[v] = clampf(pos[v][2] * invw[v] * 0.5f + 0.5f, 0.0f, 1.0f);
    }
    area = (sx[1] - sx[0]) * (sy[2] - sy[0]) -
           (sx[2] - sx[0]) * (sy[1] - sy[0]);
    if (getenv("QS_TRACE_DRAW") != NULL && soft_trace_frame_ok() &&
        soft_trace_name_wanted(p->name)) {
        fprintf(stderr, "QSDRAW screen s0=%.2f,%.2f,%.2f s1=%.2f,%.2f,%.2f s2=%.2f,%.2f,%.2f area=%.3f viewport=%.0f,%.0f,%.0f,%.0f cull=%d\n",
                sx[0], sy[0], sz[0], sx[1], sy[1], sz[1],
                sx[2], sy[2], sz[2], area, vx, vy, vw, vh, use_cull);
    }
    if (fabsf(area) < 1e-12f) {
        return;
    }
    if (use_cull) {
        int front = g->front_face == GL_CW ? (area < 0.0f) : (area > 0.0f);
        if (g->cull_face == GL_FRONT_AND_BACK ||
            (g->cull_face == GL_BACK && !front) ||
            (g->cull_face == GL_FRONT && front)) {
            return;
        }
    }
    /* Bounding box clamped to target, viewport and scissor. */
    {
        float bx0 = sx[0], bx1 = sx[0], by0 = sy[0], by1 = sy[0];
        float clip_x0 = 0.0f, clip_y0 = 0.0f;
        float clip_x1 = (float)t->w, clip_y1 = (float)t->h;
        for (v = 1; v < 3; v++) {
            if (sx[v] < bx0) {
                bx0 = sx[v];
            }
            if (sx[v] > bx1) {
                bx1 = sx[v];
            }
            if (sy[v] < by0) {
                by0 = sy[v];
            }
            if (sy[v] > by1) {
                by1 = sy[v];
            }
        }
        if (vx > clip_x0) {
            clip_x0 = vx;
        }
        if (vy > clip_y0) {
            clip_y0 = vy;
        }
        if (vx + vw < clip_x1) {
            clip_x1 = vx + vw;
        }
        if (vy + vh < clip_y1) {
            clip_y1 = vy + vh;
        }
        if (is_enabled(g, GL_SCISSOR_TEST)) {
            float scx0 = (float)g->scissor[0], scy0 = (float)g->scissor[1];
            float scx1 = scx0 + (float)g->scissor[2];
            float scy1 = scy0 + (float)g->scissor[3];
            if (scx0 > clip_x0) {
                clip_x0 = scx0;
            }
            if (scy0 > clip_y0) {
                clip_y0 = scy0;
            }
            if (scx1 < clip_x1) {
                clip_x1 = scx1;
            }
            if (scy1 < clip_y1) {
                clip_y1 = scy1;
            }
        }
        if (bx0 < clip_x0) {
            bx0 = clip_x0;
        }
        if (by0 < clip_y0) {
            by0 = clip_y0;
        }
        if (bx1 > clip_x1) {
            bx1 = clip_x1;
        }
        if (by1 > clip_y1) {
            by1 = clip_y1;
        }
        minx = (int)floorf(bx0);
        maxx = (int)ceilf(bx1);
        miny = (int)floorf(by0);
        maxy = (int)ceilf(by1);
        if (minx < 0) {
            minx = 0;
        }
        if (miny < 0) {
            miny = 0;
        }
        if (maxx > (int)t->w) {
            maxx = (int)t->w;
        }
        if (maxy > (int)t->h) {
            maxy = (int)t->h;
        }
        if (maxx > (int)(clip_x1 + 0.999f)) {
            maxx = (int)ceilf(clip_x1);
        }
        if (maxy > (int)(clip_y1 + 0.999f)) {
            maxy = (int)ceilf(clip_y1);
        }
        if (minx < (int)floorf(clip_x0)) {
            minx = (int)floorf(clip_x0);
        }
        if (miny < (int)floorf(clip_y0)) {
            miny = (int)floorf(clip_y0);
        }
    }
    for (py = miny; py < maxy; py++) {
        for (px = minx; px < maxx; px++) {
            float fx = (float)px + 0.5f;
            float fy = (float)py + 0.5f;
            float b0 = ((sx[1] - fx) * (sy[2] - fy) -
                        (sx[2] - fx) * (sy[1] - fy)) / area;
            float b1 = ((sx[2] - fx) * (sy[0] - fy) -
                        (sx[0] - fx) * (sy[2] - fy)) / area;
            float b2 = 1.0f - b0 - b1;
            float z, iw;
            float interp[SOFT_MAX_VARYINGS * 4u];
            float frag[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            float rgba[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            float fc[4];
            QsGlslExec fex = tri_ex;
            uint32_t vi, ci;
            int ch;
            if (b0 < -1e-5f || b1 < -1e-5f || b2 < -1e-5f) {
                continue;
            }
            z = b0 * sz[0] + b1 * sz[1] + b2 * sz[2];
            if (use_depth && !depth_pass(g->depth_func, z,
                                         t->depth[(size_t)py * t->w +
                                                  (uint32_t)px])) {
                continue;
            }
            iw = b0 * invw[0] + b1 * invw[1] + b2 * invw[2];
            if (!(fabsf(iw) > 1e-12f)) {
                continue;
            }
            {
                float k0 = b0 * invw[0] / iw;
                float k1 = b1 * invw[1] / iw;
                float k2 = b2 * invw[2] / iw;
                for (vi = 0u; vi < nv; vi++) {
                    for (ci = 0u; ci < 4u; ci++) {
                        uint32_t off = vi * 4u + ci;
                        interp[off] = k0 * vvar[0][off] +
                                      k1 * vvar[1][off] +
                                      k2 * vvar[2][off];
                    }
                }
            }
            fc[0] = fx;
            fc[1] = fy;
            fc[2] = z;
            fc[3] = iw;
            fex.varyings = interp;
            fex.attrib_values = NULL;
            if (qs_glsl_run_fragment(p->glsl, &fex, interp, fc, rgba) != 0) {
                continue;
            }
            for (ch = 0; ch < 4; ch++) {
                if (!(rgba[ch] == rgba[ch])) {
                    rgba[ch] = 0.0f;
                }
                rgba[ch] = clampf(rgba[ch], 0.0f, 1.0f);
            }
            {
                uint8_t *dst = t->color + ((size_t)py * t->w +
                                           (uint32_t)px) * 4u;
                if (use_blend) {
                    float d[4];
                    d[0] = (float)dst[0] / 255.0f;
                    d[1] = (float)dst[1] / 255.0f;
                    d[2] = (float)dst[2] / 255.0f;
                    d[3] = (float)dst[3] / 255.0f;
                    for (ch = 0; ch < 4; ch++) {
                        float sf = blend_channel(g->blend_src, rgba, d, ch);
                        float df = blend_channel(g->blend_dst, rgba, d, ch);
                        frag[ch] = clampf(rgba[ch] * sf + d[ch] * df, 0.0f,
                                          1.0f);
                    }
                    for (ch = 0; ch < 4; ch++) {
                        dst[ch] = to_byte(frag[ch]);
                    }
                } else {
                    for (ch = 0; ch < 4; ch++) {
                        dst[ch] = to_byte(rgba[ch]);
                    }
                }
            }
            if (use_depth && g->depth_mask != 0) {
                t->depth[(size_t)py * t->w + (uint32_t)px] = z;
            }
            g->soft->fragments++;
        }
    }
}

static void shade_line(QsGles *g, SoftTarget *t, QsGlProgram *p,
                       QsGlslExec *base_ex, const uint32_t idx[2], int point) {
    float pos[2][4];
    float vvar[2][SOFT_MAX_VARYINGS * 4u];
    float sx[2], sy[2], sz[2], invw[2];
    uint32_t nv = qs_glsl_varying_count(p->glsl);
    uint32_t varying_bytes = nv * 4u * sizeof(float);
    uint32_t attr_count = qs_glsl_attrib_count(p->glsl);
    uint32_t a, vi, ci;
    int v, rc, ch;
    int minx, maxx, miny, maxy, px, py;
    int use_depth = is_enabled(g, GL_DEPTH_TEST);
    int use_blend = is_enabled(g, GL_BLEND);
    float vx, vy, vw, vh, dx, dy, len2;
    QsGlslExec tri_ex;
    if (varying_bytes > sizeof vvar[0]) {
        varying_bytes = sizeof vvar[0];
        nv = SOFT_MAX_VARYINGS;
    }
    tri_ex = *base_ex;
    tri_ex.varyings = vvar[0];
    for (v = 0; v < 2; v++) {
        float attrib4[QS_GLES_MAX_ATTRIBS * 4u];
        QsGlslExec ex = tri_ex;
        memset(attrib4, 0, sizeof attrib4);
        for (a = 0u; a < attr_count && a < QS_GLES_MAX_ATTRIBS; a++) {
            if (fetch_attrib(g, a, idx[v], attrib4 + a * 4u) != 0) {
                attrib4[a * 4u + 0u] = 0.0f;
                attrib4[a * 4u + 1u] = 0.0f;
                attrib4[a * 4u + 2u] = 0.0f;
                attrib4[a * 4u + 3u] = 1.0f;
            }
        }
        memset(vvar[v], 0, varying_bytes);
        ex.attrib_values = attrib4;
        ex.varyings = vvar[v];
        rc = qs_glsl_run_vertex(p->glsl, &ex, pos[v]);
        if (rc != 0) {
            return;
        }
        if (!(pos[v][3] > 1e-7f)) {
            return;
        }
    }
    vx = (float)g->viewport[0];
    vy = (float)g->viewport[1];
    vw = (float)g->viewport[2];
    vh = (float)g->viewport[3];
    if (vw <= 0.0f || vh <= 0.0f) {
        return;
    }
    for (v = 0; v < 2; v++) {
        invw[v] = 1.0f / pos[v][3];
        sx[v] = vx + (pos[v][0] * invw[v] * 0.5f + 0.5f) * vw;
        sy[v] = vy + (pos[v][1] * invw[v] * 0.5f + 0.5f) * vh;
        sz[v] = clampf(pos[v][2] * invw[v] * 0.5f + 0.5f, 0.0f, 1.0f);
    }
    dx = sx[1] - sx[0];
    dy = sy[1] - sy[0];
    len2 = dx * dx + dy * dy;
    {
        float bx0 = sx[0] < sx[1] ? sx[0] : sx[1];
        float bx1 = sx[0] > sx[1] ? sx[0] : sx[1];
        float by0 = sy[0] < sy[1] ? sy[0] : sy[1];
        float by1 = sy[0] > sy[1] ? sy[0] : sy[1];
        float clip_x0 = 0.0f, clip_y0 = 0.0f;
        float clip_x1 = (float)t->w, clip_y1 = (float)t->h;
        if (point || len2 < 1e-12f) {
            bx0 -= 1.0f;
            bx1 += 1.0f;
            by0 -= 1.0f;
            by1 += 1.0f;
        } else {
            bx0 -= 1.0f;
            bx1 += 1.0f;
            by0 -= 1.0f;
            by1 += 1.0f;
        }
        if (vx > clip_x0) clip_x0 = vx;
        if (vy > clip_y0) clip_y0 = vy;
        if (vx + vw < clip_x1) clip_x1 = vx + vw;
        if (vy + vh < clip_y1) clip_y1 = vy + vh;
        if (is_enabled(g, GL_SCISSOR_TEST)) {
            float scx0 = (float)g->scissor[0], scy0 = (float)g->scissor[1];
            float scx1 = scx0 + (float)g->scissor[2];
            float scy1 = scy0 + (float)g->scissor[3];
            if (scx0 > clip_x0) clip_x0 = scx0;
            if (scy0 > clip_y0) clip_y0 = scy0;
            if (scx1 < clip_x1) clip_x1 = scx1;
            if (scy1 < clip_y1) clip_y1 = scy1;
        }
        if (bx0 < clip_x0) bx0 = clip_x0;
        if (by0 < clip_y0) by0 = clip_y0;
        if (bx1 > clip_x1) bx1 = clip_x1;
        if (by1 > clip_y1) by1 = clip_y1;
        minx = (int)floorf(bx0);
        maxx = (int)ceilf(bx1);
        miny = (int)floorf(by0);
        maxy = (int)ceilf(by1);
        if (minx < 0) minx = 0;
        if (miny < 0) miny = 0;
        if (maxx > (int)t->w) maxx = (int)t->w;
        if (maxy > (int)t->h) maxy = (int)t->h;
    }
    for (py = miny; py < maxy; py++) {
        for (px = minx; px < maxx; px++) {
            float fx = (float)px + 0.5f;
            float fy = (float)py + 0.5f;
            float tt = 0.0f;
            float qx = sx[0], qy = sy[0];
            float z, iw;
            float interp[SOFT_MAX_VARYINGS * 4u];
            float frag[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            float rgba[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            float fc[4];
            float k0, k1;
            QsGlslExec fex = tri_ex;
            if (len2 > 1e-12f) {
                tt = ((fx - sx[0]) * dx + (fy - sy[0]) * dy) / len2;
                if (tt < 0.0f) tt = 0.0f;
                if (tt > 1.0f) tt = 1.0f;
                qx = sx[0] + tt * dx;
                qy = sy[0] + tt * dy;
            }
            if ((fx - qx) * (fx - qx) + (fy - qy) * (fy - qy) > 0.8f) {
                continue;
            }
            z = sz[0] * (1.0f - tt) + sz[1] * tt;
            if (use_depth && !depth_pass(g->depth_func, z,
                                         t->depth[(size_t)py * t->w + (uint32_t)px])) {
                continue;
            }
            iw = invw[0] * (1.0f - tt) + invw[1] * tt;
            if (!(fabsf(iw) > 1e-12f)) {
                continue;
            }
            k0 = (1.0f - tt) * invw[0] / iw;
            k1 = tt * invw[1] / iw;
            for (vi = 0u; vi < nv; vi++) {
                for (ci = 0u; ci < 4u; ci++) {
                    uint32_t off = vi * 4u + ci;
                    interp[off] = k0 * vvar[0][off] + k1 * vvar[1][off];
                }
            }
            fc[0] = fx;
            fc[1] = fy;
            fc[2] = z;
            fc[3] = iw;
            fex.varyings = interp;
            fex.attrib_values = NULL;
            if (qs_glsl_run_fragment(p->glsl, &fex, interp, fc, rgba) != 0) {
                continue;
            }
            for (ch = 0; ch < 4; ch++) {
                if (!(rgba[ch] == rgba[ch])) rgba[ch] = 0.0f;
                rgba[ch] = clampf(rgba[ch], 0.0f, 1.0f);
            }
            {
                uint8_t *dst = t->color + ((size_t)py * t->w + (uint32_t)px) * 4u;
                if (use_blend) {
                    float d[4];
                    d[0] = (float)dst[0] / 255.0f;
                    d[1] = (float)dst[1] / 255.0f;
                    d[2] = (float)dst[2] / 255.0f;
                    d[3] = (float)dst[3] / 255.0f;
                    for (ch = 0; ch < 4; ch++) {
                        float sf = blend_channel(g->blend_src, rgba, d, ch);
                        float df = blend_channel(g->blend_dst, rgba, d, ch);
                        frag[ch] = clampf(rgba[ch] * sf + d[ch] * df, 0.0f, 1.0f);
                    }
                    for (ch = 0; ch < 4; ch++) dst[ch] = to_byte(frag[ch]);
                } else {
                    for (ch = 0; ch < 4; ch++) dst[ch] = to_byte(rgba[ch]);
                }
            }
            if (use_depth && g->depth_mask != 0) {
                t->depth[(size_t)py * t->w + (uint32_t)px] = z;
            }
            g->soft->fragments++;
        }
    }
}

static uint32_t soft_count_nonzero(const SoftTarget *t) {
    uint32_t i, n = 0u;
    size_t total;
    if (t == NULL || t->color == NULL) {
        return 0u;
    }
    total = (size_t)t->w * (size_t)t->h;
    for (i = 0u; i < total; i++) {
        const uint8_t *px = t->color + (size_t)i * 4u;
        if (px[0] != 0u || px[1] != 0u || px[2] != 0u) {
            n++;
        }
    }
    return n;
}

static void soft_trace_uniform(const QsGlProgram *p, const char *name,
                               uint32_t n) {
    int ui = qs_glsl_uniform_index(p->glsl, name);
    uint32_t k;
    if (ui < 0 || p->uniform_values == NULL) {
        return;
    }
    fprintf(stderr, " %s=", name);
    for (k = 0u; k < n; k++) {
        fprintf(stderr, "%s%.4f", k ? "," : "", (double)p->uniform_values[(uint32_t)ui * 16u + k]);
    }
}

static int soft_trace_box_match(const char *spec, uint32_t name) {
    const char *s = spec;
    if (s == NULL || s[0] == '\0') {
        return 0;
    }
    if (strcmp(s, "all") == 0) {
        return 1;
    }
    while (*s != '\0') {
        char *end = NULL;
        unsigned long want = strtoul(s, &end, 0);
        if (end == s) {
            break;
        }
        if ((uint32_t)want == name) {
            return 1;
        }
        s = end;
        while (*s == ',' || *s == ';' || *s == ' ') {
            s++;
        }
    }
    return 0;
}

static void soft_print_box(QsGles *g, QsGlProgram *p, QsGlslExec *base_ex,
                           uint32_t mode, const uint32_t *idx, uint32_t count,
                           const uint8_t *before, const SoftTarget *t,
                           uint32_t nz_before) {
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    float cmin[4] = {1e30f, 1e30f, 1e30f, 1e30f};
    float cmax[4] = {-1e30f, -1e30f, -1e30f, -1e30f};
    uint32_t vcount = count < 4096u ? count : 4096u;
    uint32_t attr_count = qs_glsl_attrib_count(p->glsl);
    uint32_t nv = qs_glsl_varying_count(p->glsl);
    int ci = qs_glsl_attrib_index(p->glsl, "Color0");
    uint32_t v, a, u;
    if (nv > SOFT_MAX_VARYINGS) {
        nv = SOFT_MAX_VARYINGS;
    }
    for (v = 0u; v < vcount; v++) {
        float attrib4[QS_GLES_MAX_ATTRIBS * 4u];
        float varybuf[SOFT_MAX_VARYINGS * 4u];
        float pos[4];
        QsGlslExec ex = *base_ex;
        memset(attrib4, 0, sizeof attrib4);
        memset(varybuf, 0, sizeof varybuf);
        for (a = 0u; a < attr_count && a < QS_GLES_MAX_ATTRIBS; a++) {
            if (fetch_attrib(g, a, idx[v], attrib4 + a * 4u) != 0) {
                attrib4[a * 4u + 0u] = 0.0f;
                attrib4[a * 4u + 1u] = 0.0f;
                attrib4[a * 4u + 2u] = 0.0f;
                attrib4[a * 4u + 3u] = 1.0f;
            }
        }
        ex.attrib_values = attrib4;
        ex.varyings = varybuf;
        if (qs_glsl_run_vertex(p->glsl, &ex, pos) == 0 && pos[3] > 1e-7f) {
            float sx = (float)g->viewport[0] +
                       (pos[0] / pos[3] * 0.5f + 0.5f) * (float)g->viewport[2];
            float sy = (float)g->viewport[1] +
                       (pos[1] / pos[3] * 0.5f + 0.5f) * (float)g->viewport[3];
            if (sx < x0) x0 = sx;
            if (sy < y0) y0 = sy;
            if (sx > x1) x1 = sx;
            if (sy > y1) y1 = sy;
        }
        if (ci >= 0) {
            float c[4];
            if (fetch_attrib(g, (uint32_t)ci, idx[v], c) == 0) {
                int k;
                for (k = 0; k < 4; k++) {
                    if (c[k] < cmin[k]) cmin[k] = c[k];
                    if (c[k] > cmax[k]) cmax[k] = c[k];
                }
            }
        }
    }
    {
        uint32_t changed = 0u, bx0 = 0xFFFFFFFFu, by0 = 0xFFFFFFFFu;
        uint32_t bx1 = 0u, by1 = 0u, nz_after = 0u;
        uint32_t total = (uint32_t)t->w * (uint32_t)t->h, pi;
        for (pi = 0u; pi < total; pi++) {
            const uint8_t *a2 = before + (size_t)pi * 4u;
            const uint8_t *b2 = t->color + (size_t)pi * 4u;
            if (a2[0] != b2[0] || a2[1] != b2[1] || a2[2] != b2[2]) {
                uint32_t px = pi % (uint32_t)t->w, py = pi / (uint32_t)t->w;
                changed++;
                if (px < bx0) bx0 = px;
                if (px > bx1) bx1 = px;
                if (py < by0) by0 = py;
                if (py > by1) by1 = py;
            }
            if (b2[0] != 0u || b2[1] != 0u || b2[2] != 0u) {
                nz_after++;
            }
        }
        fprintf(stderr, "QS_BOX name=%u mode=0x%x count=%u vbox=%.1f,%.1f,%.1f,%.1f vcol=%.2f,%.2f,%.2f,%.2f..%.2f,%.2f,%.2f,%.2f chg=%u cbox=%d,%d,%d,%d nz=%u->%u",
                (unsigned)p->name, (unsigned)mode, (unsigned)count,
                (double)x0, (double)y0, (double)x1, (double)y1,
                (double)cmin[0], (double)cmin[1], (double)cmin[2], (double)cmin[3],
                (double)cmax[0], (double)cmax[1], (double)cmax[2], (double)cmax[3],
                (unsigned)changed,
                changed ? (int)bx0 : -1, changed ? (int)by0 : -1,
                changed ? (int)bx1 : -1, changed ? (int)by1 : -1,
                (unsigned)nz_before, (unsigned)nz_after);
    }
    for (u = 0u; u < qs_glsl_uniform_count(p->glsl); u++) {
        const char *nm = qs_glsl_uniform_name(p->glsl, u);
        if (nm == NULL || strstr(nm, "Matrix") != NULL ||
            strstr(nm, "matrix") != NULL) {
            continue;
        }
        if (p->uniform_values != NULL) {
            fprintf(stderr, " %s=%.3f,%.3f,%.3f,%.3f", nm,
                    (double)p->uniform_values[u * 16u + 0u],
                    (double)p->uniform_values[u * 16u + 1u],
                    (double)p->uniform_values[u * 16u + 2u],
                    (double)p->uniform_values[u * 16u + 3u]);
        }
    }
    fprintf(stderr, "\n");
}

static int soft_draw_indices(QsGles *g, uint32_t mode, const uint32_t *idx,
                             uint32_t count) {
    SoftTarget t;
    QsGlProgram *p;
    QsGlslExec base_ex;
    uint32_t i, triangles = 0u;
    int trace_sum;
    int trace_box = 0;
    uint8_t *box_before = NULL;
    uint32_t nz_before = 0u, frag_before = 0u, tex0, tex1;
    if (g == NULL || g->soft == NULL) {
        return QS_OK;
    }
    p = qs_gles_program_mut(g, g->current_program);
    if (p != NULL && soft_draw_filter(p->name)) {
        return QS_OK;
    }
    if (!target_acquire(g, &t)) {
        return QS_OK;
    }
    p = qs_gles_program_mut(g, g->current_program);
    if (p == NULL || p->glsl == NULL || !p->link_ok ||
        p->uniform_values == NULL) {
        target_sync(g, &t);
        return QS_OK;
    }
    trace_sum = getenv("QS_TRACE_DRAW_SUM") != NULL && soft_trace_frame_ok();
    trace_box = soft_trace_box_match(getenv("QS_TRACE_DRAW_BOX"), p->name) &&
                soft_trace_frame_ok();
    if (trace_sum || trace_box) {
        nz_before = soft_count_nonzero(&t);
    }
    if (trace_sum) {
        frag_before = g->soft->fragments;
    }
    if (trace_box && t.color != NULL) {
        size_t nb = (size_t)t.w * (size_t)t.h * 4u;
        box_before = (uint8_t *)malloc(nb);
        if (box_before != NULL) {
            memcpy(box_before, t.color, nb);
        }
    }
    memset(&base_ex, 0, sizeof base_ex);
    base_ex.uniform_values = p->uniform_values;
    base_ex.sample_texture = soft_sample_texture;
    base_ex.texture_ctx = g;
    g->soft->draws++;
    g->soft->vertices += count;
    switch (mode) {
    case GL_POINTS:
        for (i = 0u; i < count; i++) {
            uint32_t pt[2];
            pt[0] = idx[i];
            pt[1] = idx[i];
            shade_line(g, &t, p, &base_ex, pt, 1);
        }
        break;
    case GL_LINES:
        for (i = 0u; i + 1u < count; i += 2u) {
            uint32_t seg[2];
            seg[0] = idx[i];
            seg[1] = idx[i + 1u];
            shade_line(g, &t, p, &base_ex, seg, 0);
        }
        break;
    case GL_LINE_STRIP:
        for (i = 0u; i + 1u < count; i++) {
            uint32_t seg[2];
            seg[0] = idx[i];
            seg[1] = idx[i + 1u];
            shade_line(g, &t, p, &base_ex, seg, 0);
        }
        break;
    case GL_LINE_LOOP:
        if (count >= 2u) {
            for (i = 0u; i + 1u < count; i++) {
                uint32_t seg[2];
                seg[0] = idx[i];
                seg[1] = idx[i + 1u];
                shade_line(g, &t, p, &base_ex, seg, 0);
            }
            {
                uint32_t seg[2];
                seg[0] = idx[count - 1u];
                seg[1] = idx[0];
                shade_line(g, &t, p, &base_ex, seg, 0);
            }
        }
        break;
    case GL_TRIANGLES:
        for (i = 0u; i + 2u < count; i += 3u) {
            uint32_t tri[3];
            tri[0] = idx[i];
            tri[1] = idx[i + 1u];
            tri[2] = idx[i + 2u];
            shade_triangle(g, &t, p, &base_ex, tri);
            triangles++;
        }
        break;
    case GL_TRIANGLE_STRIP:
        for (i = 0u; i + 2u < count; i++) {
            uint32_t tri[3];
            if ((i & 1u) == 0u) {
                tri[0] = idx[i];
                tri[1] = idx[i + 1u];
                tri[2] = idx[i + 2u];
            } else {
                tri[0] = idx[i + 1u];
                tri[1] = idx[i];
                tri[2] = idx[i + 2u];
            }
            shade_triangle(g, &t, p, &base_ex, tri);
            triangles++;
        }
        break;
    case GL_TRIANGLE_FAN:
        for (i = 1u; i + 1u < count; i++) {
            uint32_t tri[3];
            tri[0] = idx[0];
            tri[1] = idx[i];
            tri[2] = idx[i + 1u];
            shade_triangle(g, &t, p, &base_ex, tri);
            triangles++;
        }
        break;
    default:
        break;
    }
    (void)triangles;
    target_sync(g, &t);
    if (trace_box && box_before != NULL) {
        soft_print_box(g, p, &base_ex, mode, idx, count, box_before, &t, nz_before);
        free(box_before);
    }
    if (trace_sum) {
        uint32_t nz_after = soft_count_nonzero(&t);
        tex0 = g->bound_textures[0] != 0u ? g->bound_textures[0] : g->bound_texture;
        tex1 = g->bound_textures[1];
        fprintf(stderr, "QS_DRAW_SOFT name=%u mode=0x%x count=%u link=%d nz=%u->%u frag+%u dims=%d,%d fb=%u tex0=%u tex1=%u blend=%d depth=%d scissor=%d cull=%d",
                (unsigned)p->name, (unsigned)mode, (unsigned)count,
                p->link_ok, (unsigned)nz_before, (unsigned)nz_after,
                (unsigned)(g->soft->fragments - frag_before),
                (int)t.w, (int)t.h, (unsigned)g->bound_framebuffer,
                (unsigned)tex0, (unsigned)tex1,
                is_enabled(g, GL_BLEND), is_enabled(g, GL_DEPTH_TEST),
                is_enabled(g, GL_SCISSOR_TEST), is_enabled(g, GL_CULL_FACE));
        {
            const QsGlFramebuffer *fbp =
                qs_gles_find_framebuffer(g, g->bound_framebuffer);
            fprintf(stderr, " fbtex=%u",
                    fbp != NULL ? (unsigned)fbp->color_texture : 0u);
        }
        {
            const QsGlTexture *tx = qs_gles_find_texture(g, tex0);
            if (tx != NULL) {
                uint32_t center = 0u;
                if (tx->rgba != NULL && tx->width > 0u && tx->height > 0u) {
                    const uint8_t *cp = tx->rgba +
                        ((size_t)(tx->height / 2u) * tx->width + tx->width / 2u) * 4u;
                    center = ((uint32_t)cp[0] << 24) | ((uint32_t)cp[1] << 16) |
                             ((uint32_t)cp[2] << 8) | (uint32_t)cp[3];
                }
                fprintf(stderr, " tex0info w=%u h=%u fmt=0x%x ifmt=0x%x type=0x%x comp=%d rlen=%u dec=0x%x center=0x%08x",
                        (unsigned)tx->width, (unsigned)tx->height,
                        (unsigned)tx->format, (unsigned)tx->internal_format,
                        (unsigned)tx->type, tx->compressed, (unsigned)tx->rgba_len,
                        (unsigned)tx->decoded_format, (unsigned)center);
            }
        }
        soft_trace_uniform(p, "matWorldViewProjection", 16u);
        soft_trace_uniform(p, "WorldViewProjectionMatrix", 16u);
        soft_trace_uniform(p, "TexMat", 16u);
        soft_trace_uniform(p, "Object_Alpha", 4u);
        soft_trace_uniform(p, "ToneGain", 4u);
        soft_trace_uniform(p, "ToneOffset", 4u);
        soft_trace_uniform(p, "texcoord0_scaleoffset", 4u);
        soft_trace_uniform(p, "GlobalFade", 4u);
        soft_trace_uniform(p, "FadeParams", 4u);
        soft_trace_uniform(p, "offsetU", 4u);
        soft_trace_uniform(p, "offsetV", 4u);
        fprintf(stderr, "\n");
        fflush(stderr);
    }
    return QS_OK;
}

int qs_gles_soft_draw_arrays(QsGles *g, uint32_t mode, int32_t first,
                             uint32_t count) {
    uint32_t *idx;
    uint32_t i;
    if (g == NULL || g->soft == NULL) {
        return QS_OK;
    }
    if (count == 0u || count > SOFT_MAX_VERTICES) {
        return QS_OK;
    }
    idx = (uint32_t *)malloc((size_t)count * sizeof(uint32_t));
    if (idx == NULL) {
        return QS_ERR_NOMEM;
    }
    for (i = 0u; i < count; i++) {
        idx[i] = (uint32_t)(first + (int32_t)i);
    }
    soft_draw_indices(g, mode, idx, count);
    free(idx);
    return QS_OK;
}

int qs_gles_soft_draw_elements(QsGles *g, uint32_t mode, uint32_t count,
                               uint32_t type, uint32_t indices) {
    uint32_t *idx;
    const uint8_t *src = NULL;
    uint8_t *client = NULL;
    uint32_t src_len = 0u, i, ebytes;
    if (g == NULL || g->soft == NULL) {
        return QS_OK;
    }
    if (count == 0u || count > SOFT_MAX_VERTICES) {
        return QS_OK;
    }
    if (type != GL_UNSIGNED_SHORT && type != GL_UNSIGNED_BYTE) {
        return QS_OK;
    }
    ebytes = type == GL_UNSIGNED_SHORT ? 2u : 1u;
    if (g->bound_element_buffer != 0u) {
        const QsGlBuffer *b = qs_gles_find_buffer(g, g->bound_element_buffer);
        if (b == NULL || b->data == NULL || indices > b->size) {
            return QS_OK;
        }
        src = b->data + indices;
        src_len = b->size - indices;
    } else {
        /* Compatibility path observed in the real guest: glDrawElements with
         * a guest pointer and no bound element buffer. Copy the client-side
         * index bytes from guest memory. */
        uint64_t bytes = (uint64_t)count * ebytes;
        if (g->mem == NULL || indices == 0u || bytes > SOFT_MAX_VERTICES * 4u) {
            return QS_OK;
        }
        client = (uint8_t *)malloc((size_t)bytes);
        if (client == NULL) {
            return QS_ERR_NOMEM;
        }
        if (qs_mem_read(g->mem, indices, client, (uint32_t)bytes) != QS_OK) {
            free(client);
            return QS_OK;
        }
        src = client;
        src_len = (uint32_t)bytes;
    }
    if ((uint64_t)count * ebytes > src_len) {
        free(client);
        return QS_OK;
    }
    idx = (uint32_t *)malloc((size_t)count * sizeof(uint32_t));
    if (idx == NULL) {
        free(client);
        return QS_ERR_NOMEM;
    }
    for (i = 0u; i < count; i++) {
        if (type == GL_UNSIGNED_SHORT) {
            uint16_t v = 0;
            memcpy(&v, src + i * 2u, 2u);
            idx[i] = v;
        } else {
            idx[i] = src[i];
        }
    }
    soft_draw_indices(g, mode, idx, count);
    free(idx);
    free(client);
    return QS_OK;
}
