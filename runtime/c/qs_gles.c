/* Quarkstar GLES 2.0 / EAGL state and capability shims (C runtime).
 * Original code; no game data. Lifter/runtime counterpart of the reference
 * runtime's runtime/gles.py. Capability strings, object naming, shader / program
 * metadata, buffer / texture / framebuffer, viewport / scissor state and draw /
 * texture-upload counters let the original startup path run to its frame-swap
 * call and record observed texture formats (U-06). Rendering through the host
 * ANGLE -> D3D11 backend is a later Phase 6 slice; this module stays the guest
 * API surface.
 */
#include "qs_gles.h"

#include "qs_softgles.h"
#include "qs_texture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GL_ARRAY_BUFFER 0x8892u
#define GL_ELEMENT_ARRAY_BUFFER 0x8893u

#define GL_FRAMEBUFFER_COMPLETE 0x8CD5u
#define GL_COMPILE_STATUS 0x8B81u
#define GL_LINK_STATUS 0x8B82u
#define GL_VALIDATE_STATUS 0x8B83u
#define GL_INFO_LOG_LENGTH 0x8B84u
#define GL_SHADER_TYPE 0x8B4Fu
#define GL_DELETE_STATUS 0x8B80u
#define GL_ACTIVE_UNIFORMS 0x8B86u
#define GL_ACTIVE_UNIFORM_MAX_LENGTH 0x8B87u
#define GL_ACTIVE_ATTRIBUTES 0x8B89u
#define GL_ACTIVE_ATTRIBUTE_MAX_LENGTH 0x8B8Au
#define GL_FLOAT_VEC4 0x8B52u
#define GL_VERTEX_SHADER 0x8B31u
#define GL_RENDERBUFFER_WIDTH_OES 0x8D42u
#define GL_RENDERBUFFER_HEIGHT_OES 0x8D43u
#define GL_RENDERBUFFER_INTERNAL_FORMAT_OES 0x8D44u
#define GL_CONDITION_SATISFIED 0x911Cu

#define QS_GLES_MAX_SOURCE (1u << 20)
#define QS_GLES_MAX_BUFFER (64u << 20)
#define QS_GLES_MAX_PIXELS (64u << 20)
#define QS_GLES_MAX_OBJECTS 4096u

static const char k_attrib_name[] = "a_position";
static const char k_uniform_name[] = "u_color";
static const uint32_t k_read_format_default = 0x1907u;
static const uint32_t k_read_type_default = 0x1401u;

static const struct {
    uint32_t pname;
    const char *text;
} k_gl_strings[] = {
    {0x1F00u, "Quarkstar"},
    {0x1F01u, "Quarkstar Software GLES"},
    {0x1F02u, "OpenGL ES 2.0"},
    {0x8B8Cu, "OpenGL ES GLSL ES 1.00"},
    {0x1F03u,
     "GL_OES_depth_texture GL_OES_packed_depth_stencil GL_OES_depth24 "
     "GL_OES_depth32 GL_OES_stencil8 GL_OES_stencil4 GL_OES_stencil1 "
     "GL_APPLE_framebuffer_multisample GL_EXT_discard_framebuffer "
     "GL_OES_mapbuffer GL_EXT_map_buffer_range GL_APPLE_sync "
     "GL_IMG_texture_compression_pvrtc GL_IMG_texture_compression_pvrtc2 "
     "GL_OES_compressed_ETC1_RGB8_texture GL_EXT_texture_filter_anisotropic "
     "GL_OES_vertex_half_float GL_OES_element_index_uint GL_EXT_blend_minmax "
     "GL_OES_texture_npot GL_OES_rgb8_rgba8 "
     "GL_EXT_texture_compression_s3tc_dxt"},
};

/* ------------------------------------------------------------------ */
/* Guest memory helpers                                                */
/* ------------------------------------------------------------------ */

static void put32(QsGuestMemory *mem, uint32_t addr, uint32_t v) {
    if (addr != 0u) {
        (void)qs_mem_write32(mem, addr, v);
    }
}

static void putf(QsGuestMemory *mem, uint32_t addr, float f) {
    uint32_t bits = 0u;
    if (addr == 0u) {
        return;
    }
    memcpy(&bits, &f, sizeof bits);
    (void)qs_mem_write32(mem, addr, bits);
}

static float getf(uint32_t bits) {
    float f = 0.0f;
    memcpy(&f, &bits, sizeof f);
    return f;
}

static uint32_t stack32(QsGuestMemory *mem, QsCpu *cpu, uint32_t off) {
    uint32_t v = 0u;
    if (cpu->r[13] != 0u) {
        (void)qs_mem_read32(mem, cpu->r[13] + off, &v);
    }
    return v;
}

/* ------------------------------------------------------------------ */
/* Record lookup / creation                                            */
/* ------------------------------------------------------------------ */

static QsGlShader *find_shader(QsGles *g, uint32_t name) {
    uint32_t i;
    if (name == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_SHADERS; i++) {
        if (g->shaders[i].used && g->shaders[i].name == name) {
            return &g->shaders[i];
        }
    }
    return NULL;
}

static QsGlShader *ensure_shader(QsGles *g, uint32_t name) {
    QsGlShader *s = find_shader(g, name);
    uint32_t i;
    if (s != NULL || name == 0u) {
        return s;
    }
    for (i = 0u; i < QS_GLES_MAX_SHADERS; i++) {
        if (!g->shaders[i].used) {
            s = &g->shaders[i];
            memset(s, 0, sizeof *s);
            s->used = 1;
            s->name = name;
            s->type = GL_VERTEX_SHADER;
            return s;
        }
    }
    return NULL;
}

static QsGlProgram *find_program(QsGles *g, uint32_t name) {
    uint32_t i;
    if (name == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_PROGRAMS; i++) {
        if (g->programs[i].used && g->programs[i].name == name) {
            return &g->programs[i];
        }
    }
    return NULL;
}

static QsGlProgram *ensure_program(QsGles *g, uint32_t name) {
    QsGlProgram *p = find_program(g, name);
    uint32_t i;
    if (p != NULL || name == 0u) {
        return p;
    }
    for (i = 0u; i < QS_GLES_MAX_PROGRAMS; i++) {
        if (!g->programs[i].used) {
            p = &g->programs[i];
            memset(p, 0, sizeof *p);
            p->used = 1;
            p->name = name;
            p->linked = 1;
            p->link_ok = 1;
            return p;
        }
    }
    return NULL;
}

static QsGlBuffer *find_buffer(QsGles *g, uint32_t name) {
    uint32_t i;
    if (name == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_BUFFERS; i++) {
        if (g->buffers[i].used && g->buffers[i].name == name) {
            return &g->buffers[i];
        }
    }
    return NULL;
}

static QsGlBuffer *ensure_buffer(QsGles *g, uint32_t name) {
    QsGlBuffer *b = find_buffer(g, name);
    uint32_t i;
    if (b != NULL || name == 0u) {
        return b;
    }
    for (i = 0u; i < QS_GLES_MAX_BUFFERS; i++) {
        if (!g->buffers[i].used) {
            b = &g->buffers[i];
            memset(b, 0, sizeof *b);
            b->used = 1;
            b->name = name;
            return b;
        }
    }
    return NULL;
}

static QsGlTexture *find_texture(QsGles *g, uint32_t name) {
    uint32_t i;
    if (name == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_TEXTURES; i++) {
        if (g->textures[i].used && g->textures[i].name == name) {
            return &g->textures[i];
        }
    }
    return NULL;
}

static QsGlTexture *ensure_texture(QsGles *g, uint32_t name) {
    QsGlTexture *t = find_texture(g, name);
    uint32_t i;
    if (t != NULL || name == 0u) {
        return t;
    }
    for (i = 0u; i < QS_GLES_MAX_TEXTURES; i++) {
        if (!g->textures[i].used) {
            t = &g->textures[i];
            memset(t, 0, sizeof *t);
            t->used = 1;
            t->name = name;
            return t;
        }
    }
    return NULL;
}

static QsGlRenderbuffer *find_renderbuffer(QsGles *g, uint32_t name) {
    uint32_t i;
    if (name == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_RENDERBUFFERS; i++) {
        if (g->renderbuffers[i].used &&
            g->renderbuffers[i].name == name) {
            return &g->renderbuffers[i];
        }
    }
    return NULL;
}

static QsGlRenderbuffer *ensure_renderbuffer(QsGles *g, uint32_t name) {
    QsGlRenderbuffer *r = find_renderbuffer(g, name);
    uint32_t i;
    if (r != NULL || name == 0u) {
        return r;
    }
    for (i = 0u; i < QS_GLES_MAX_RENDERBUFFERS; i++) {
        if (!g->renderbuffers[i].used) {
            r = &g->renderbuffers[i];
            memset(r, 0, sizeof *r);
            r->used = 1;
            r->name = name;
            r->width = 480u;
            r->height = 320u;
            r->format = 0x8D62u;
            return r;
        }
    }
    return NULL;
}

static QsGlFramebuffer *find_framebuffer(QsGles *g, uint32_t name) {
    uint32_t i;
    if (name == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_FRAMEBUFFERS; i++) {
        if (g->framebuffers[i].used &&
            g->framebuffers[i].name == name) {
            return &g->framebuffers[i];
        }
    }
    return NULL;
}

static QsGlFramebuffer *ensure_framebuffer(QsGles *g, uint32_t name) {
    QsGlFramebuffer *f = find_framebuffer(g, name);
    uint32_t i;
    if (f != NULL || name == 0u) {
        return f;
    }
    for (i = 0u; i < QS_GLES_MAX_FRAMEBUFFERS; i++) {
        if (!g->framebuffers[i].used) {
            f = &g->framebuffers[i];
            memset(f, 0, sizeof *f);
            f->used = 1;
            f->name = name;
            return f;
        }
    }
    return NULL;
}

static void record_format(uint32_t *list, uint32_t *count, uint32_t fmt) {
    uint32_t i;
    if (fmt == 0u) {
        return;
    }
    for (i = 0u; i < *count; i++) {
        if (list[i] == fmt) {
            return;
        }
    }
    if (*count < QS_GLES_MAX_FORMATS) {
        list[(*count)++] = fmt;
    }
}

static int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                            */
/* ------------------------------------------------------------------ */

void qs_gles_init(QsGles *g, QsGuestMemory *mem, QsHeap *heap) {
    if (g == NULL) {
        return;
    }
    memset(g, 0, sizeof *g);
    g->mem = mem;
    g->heap = heap;
    g->next_shader = 1u;
    g->next_program = 1u;
    g->next_texture = 1u;
    g->next_buffer = 1u;
    g->next_framebuffer = 1u;
    g->next_renderbuffer = 1u;
    g->next_query = 1u;
    g->next_sync = 1u;
    g->viewport[0] = 0;
    g->viewport[1] = 0;
    g->viewport[2] = 480;
    g->viewport[3] = 320;
    g->scissor[0] = 0;
    g->scissor[1] = 0;
    g->scissor[2] = 480;
    g->scissor[3] = 320;
    g->clear_depth = 1.0f;
    g->depth_func = 0x0201u; /* GL_LESS */
    g->depth_mask = 1;
    g->blend_src = 1u; /* GL_ONE */
    g->blend_dst = 0u; /* GL_ZERO */
    g->cull_face = 0x0405u; /* GL_BACK */
    g->front_face = 0x0901u; /* GL_CCW */
    {
        uint32_t i;
        for (i = 0u; i < QS_GLES_MAX_ATTRIBS; i++) {
            g->attribs[i].value[0] = 0.0f;
            g->attribs[i].value[1] = 0.0f;
            g->attribs[i].value[2] = 0.0f;
            g->attribs[i].value[3] = 1.0f;
        }
    }
    qs_texture_cache_init(&g->texture_cache,
                          QS_TEXTURE_CACHE_DEFAULT_ENTRIES,
                          QS_TEXTURE_CACHE_DEFAULT_BYTES);
}

void qs_gles_destroy(QsGles *g) {
    uint32_t i;
    if (g == NULL) {
        return;
    }
    qs_gles_soft_destroy(g);
    qs_texture_cache_destroy(&g->texture_cache);
    for (i = 0u; i < QS_GLES_MAX_SHADERS; i++) {
        free(g->shaders[i].source);
    }
    for (i = 0u; i < QS_GLES_MAX_PROGRAMS; i++) {
        qs_glsl_destroy(g->programs[i].glsl);
        free(g->programs[i].uniform_values);
    }
    for (i = 0u; i < QS_GLES_MAX_BUFFERS; i++) {
        free(g->buffers[i].data);
    }
    for (i = 0u; i < QS_GLES_MAX_TEXTURES; i++) {
        free(g->textures[i].rgba);
    }
    memset(g, 0, sizeof *g);
}

const QsGlShader *qs_gles_find_shader(const QsGles *g, uint32_t name) {
    uint32_t i;
    if (g == NULL || name == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_SHADERS; i++) {
        if (g->shaders[i].used && g->shaders[i].name == name) {
            return &g->shaders[i];
        }
    }
    return NULL;
}

const QsGlProgram *qs_gles_find_program(const QsGles *g, uint32_t name) {
    uint32_t i;
    if (g == NULL || name == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_PROGRAMS; i++) {
        if (g->programs[i].used && g->programs[i].name == name) {
            return &g->programs[i];
        }
    }
    return NULL;
}

const QsGlBuffer *qs_gles_find_buffer(const QsGles *g, uint32_t name) {
    uint32_t i;
    if (g == NULL || name == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_BUFFERS; i++) {
        if (g->buffers[i].used && g->buffers[i].name == name) {
            return &g->buffers[i];
        }
    }
    return NULL;
}

const QsGlTexture *qs_gles_find_texture(const QsGles *g, uint32_t name) {
    uint32_t i;
    if (g == NULL || name == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_TEXTURES; i++) {
        if (g->textures[i].used && g->textures[i].name == name) {
            return &g->textures[i];
        }
    }
    return NULL;
}

const QsGlRenderbuffer *qs_gles_find_renderbuffer(const QsGles *g,
                                                  uint32_t name) {
    uint32_t i;
    if (g == NULL || name == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_RENDERBUFFERS; i++) {
        if (g->renderbuffers[i].used &&
            g->renderbuffers[i].name == name) {
            return &g->renderbuffers[i];
        }
    }
    return NULL;
}

const QsGlFramebuffer *qs_gles_find_framebuffer(const QsGles *g,
                                                uint32_t name) {
    uint32_t i;
    if (g == NULL || name == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_GLES_MAX_FRAMEBUFFERS; i++) {
        if (g->framebuffers[i].used && g->framebuffers[i].name == name) {
            return &g->framebuffers[i];
        }
    }
    return NULL;
}

QsGlProgram *qs_gles_program_mut(QsGles *g, uint32_t name) {
    return find_program(g, name);
}

QsGlTexture *qs_gles_texture_mut(QsGles *g, uint32_t name) {
    return find_texture(g, name);
}

QsGlFramebuffer *qs_gles_framebuffer_mut(QsGles *g, uint32_t name) {
    return find_framebuffer(g, name);
}

QsGlRenderbuffer *qs_gles_renderbuffer_mut(QsGles *g, uint32_t name) {
    return find_renderbuffer(g, name);
}

/* ------------------------------------------------------------------ */
/* No-op state shims (still counted)                                   */
/* ------------------------------------------------------------------ */

static int gles_noop(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)cpu;
    (void)mem;
    g->import_calls++;
    g->state_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ------------------------------------------------------------------ */
/* Queries                                                             */
/* ------------------------------------------------------------------ */

static int gles_get_string(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t pname = cpu->r[0];
    const char *text = "";
    uint32_t i, n, addr = 0u;

    g->import_calls++;
    for (i = 0u; i < sizeof k_gl_strings / sizeof k_gl_strings[0]; i++) {
        if (k_gl_strings[i].pname == pname) {
            text = k_gl_strings[i].text;
            break;
        }
    }
    for (i = 0u; i < g->string_count; i++) {
        if (g->string_pnames[i] == pname) {
            cpu->r[0] = g->string_addrs[i];
            return QS_OK;
        }
    }
    n = (uint32_t)strlen(text);
    {
        int alloc_err = 0;
        addr = qs_heap_alloc(g->heap, n + 1u, 8u, &alloc_err);
    }
    if (addr != 0u) {
        if (n > 0u) {
            (void)qs_mem_write(mem, addr, text, n);
        }
        (void)qs_mem_write8(mem, addr + n, 0u);
        if (g->string_count < QS_GLES_MAX_STRINGS) {
            g->string_pnames[g->string_count] = pname;
            g->string_addrs[g->string_count] = addr;
            g->string_count++;
        }
    }
    cpu->r[0] = addr;
    return QS_OK;
}

static int gles_get_error(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_get_integerv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t pname = cpu->r[0];
    uint32_t out = cpu->r[1];
    uint32_t vals[4];
    uint32_t n = 1u, i;

    g->import_calls++;
    vals[0] = 0u;
    switch (pname) {
    case 0x0D33u: /* GL_MAX_TEXTURE_SIZE */
    case 0x851Cu: /* GL_MAX_CUBE_MAP_TEXTURE_SIZE */
    case 0x84E8u: /* GL_MAX_RENDERBUFFER_SIZE */
        vals[0] = 4096u;
        break;
    case 0x8872u: /* GL_MAX_TEXTURE_IMAGE_UNITS */
    case 0x8B4Du: /* GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS */
        vals[0] = 8u;
        break;
    case 0x8869u: /* GL_MAX_VERTEX_ATTRIBS */
        vals[0] = 16u;
        break;
    case 0x8DFBu: /* GL_MAX_VERTEX_UNIFORM_VECTORS */
        vals[0] = 128u;
        break;
    case 0x8DFCu: /* GL_MAX_VARYING_VECTORS */
        vals[0] = 8u;
        break;
    case 0x8DFDu: /* GL_MAX_FRAGMENT_UNIFORM_VECTORS */
        vals[0] = 64u;
        break;
    case 0x8D57u: /* GL_MAX_SAMPLES */
        vals[0] = 4u;
        break;
    case 0x84FFu: /* GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT */
        vals[0] = 16u;
        break;
    case 0x86A2u: /* GL_NUM_COMPRESSED_TEXTURE_FORMATS */
        vals[0] = 2u;
        break;
    case 0x86A3u: /* GL_COMPRESSED_TEXTURE_FORMATS */
        vals[0] = 0x8D64u;
        vals[1] = 0x8C00u;
        n = 2u;
        break;
    case 0x0BA2u: /* GL_VIEWPORT */
        vals[0] = (uint32_t)g->viewport[0];
        vals[1] = (uint32_t)g->viewport[1];
        vals[2] = (uint32_t)g->viewport[2];
        vals[3] = (uint32_t)g->viewport[3];
        n = 4u;
        break;
    case 0x0C10u: /* GL_SCISSOR_BOX */
        vals[0] = (uint32_t)g->scissor[0];
        vals[1] = (uint32_t)g->scissor[1];
        vals[2] = (uint32_t)g->scissor[2];
        vals[3] = (uint32_t)g->scissor[3];
        n = 4u;
        break;
    case 0x84E0u: /* GL_ACTIVE_TEXTURE */
        vals[0] = 0x84C0u + g->active_texture;
        break;
    case 0x8B8Du: /* GL_CURRENT_PROGRAM */
        vals[0] = g->current_program;
        break;
    case 0x8CA6u: /* GL_FRAMEBUFFER_BINDING */
        vals[0] = g->bound_framebuffer;
        break;
    case 0x8CA7u: /* GL_RENDERBUFFER_BINDING */
        vals[0] = g->bound_renderbuffer;
        break;
    case 0x8069u: /* GL_TEXTURE_BINDING_2D */
        vals[0] = g->bound_texture;
        break;
    case 0x8894u: /* GL_ARRAY_BUFFER_BINDING */
        vals[0] = g->bound_array_buffer;
        break;
    case 0x8895u: /* GL_ELEMENT_ARRAY_BUFFER_BINDING */
        vals[0] = g->bound_element_buffer;
        break;
    case 0x0D50u: /* GL_SUBPIXEL_BITS */
        vals[0] = 4u;
        break;
    case 0x0D52u: /* GL_RED_BITS */
    case 0x0D53u: /* GL_GREEN_BITS */
    case 0x0D54u: /* GL_BLUE_BITS */
    case 0x0D55u: /* GL_ALPHA_BITS */
    case 0x0D57u: /* GL_STENCIL_BITS */
        vals[0] = 8u;
        break;
    case 0x0D56u: /* GL_DEPTH_BITS */
        vals[0] = 24u;
        break;
    case 0x80A8u: /* GL_SAMPLE_BUFFERS */
    case 0x80A9u: /* GL_SAMPLES */
        vals[0] = 0u;
        break;
    case 0x80E8u: /* GL_MAX_ELEMENTS_VERTICES */
    case 0x80E9u: /* GL_MAX_ELEMENTS_INDICES */
        vals[0] = 4096u;
        break;
    case 0x8B9Bu: /* GL_IMPLEMENTATION_COLOR_READ_FORMAT_OES */
        vals[0] = k_read_format_default;
        break;
    case 0x8B9Au: /* GL_IMPLEMENTATION_COLOR_READ_TYPE_OES */
        vals[0] = k_read_type_default;
        break;
    case 0x0B70u: /* GL_DEPTH_RANGE is float-only in the reference shim */
        n = 0u;
        break;
    default:
        break;
    }
    for (i = 0u; i < n; i++) {
        put32(mem, out + 4u * i, vals[i]);
    }
    return QS_OK;
}

static int gles_get_floatv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t pname = cpu->r[0];
    uint32_t out = cpu->r[1];
    float vals[4];
    uint32_t n = 1u, i;

    g->import_calls++;
    vals[0] = 0.0f;
    switch (pname) {
    case 0x0BA2u: /* GL_VIEWPORT */
        vals[0] = (float)g->viewport[0];
        vals[1] = (float)g->viewport[1];
        vals[2] = (float)g->viewport[2];
        vals[3] = (float)g->viewport[3];
        n = 4u;
        break;
    case 0x0C10u: /* GL_SCISSOR_BOX */
        vals[0] = (float)g->scissor[0];
        vals[1] = (float)g->scissor[1];
        vals[2] = (float)g->scissor[2];
        vals[3] = (float)g->scissor[3];
        n = 4u;
        break;
    case 0x0B70u: /* GL_DEPTH_RANGE */
        vals[0] = 0.0f;
        vals[1] = 1.0f;
        n = 2u;
        break;
    case 0x846Eu: /* GL_ALIASED_LINE_WIDTH_RANGE */
        vals[0] = 1.0f;
        vals[1] = 1.0f;
        n = 2u;
        break;
    case 0x846Du: /* GL_ALIASED_POINT_SIZE_RANGE */
        vals[0] = 1.0f;
        vals[1] = 64.0f;
        n = 2u;
        break;
    case 0x84FFu: /* GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT */
        vals[0] = 16.0f;
        break;
    default:
        break;
    }
    for (i = 0u; i < n; i++) {
        putf(mem, out + 4u * i, vals[i]);
    }
    return QS_OK;
}

/* ------------------------------------------------------------------ */
/* Object names and deletes                                            */
/* ------------------------------------------------------------------ */

static void gen_names(uint32_t *counter, QsCpu *cpu, QsGuestMemory *mem) {
    int32_t count = clamp_i32((int32_t)cpu->r[0], 0,
                              (int32_t)QS_GLES_MAX_OBJECTS);
    uint32_t out = cpu->r[1], i;
    for (i = 0u; i < (uint32_t)count; i++) {
        put32(mem, out + 4u * i, (*counter)++);
    }
}

static int gles_gen_textures(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    g->import_calls++;
    gen_names(&g->next_texture, cpu, mem);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_gen_buffers(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    g->import_calls++;
    gen_names(&g->next_buffer, cpu, mem);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_gen_framebuffers(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    g->import_calls++;
    gen_names(&g->next_framebuffer, cpu, mem);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_gen_renderbuffers(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    g->import_calls++;
    gen_names(&g->next_renderbuffer, cpu, mem);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_gen_queries(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    g->import_calls++;
    gen_names(&g->next_query, cpu, mem);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_delete_textures(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    int32_t count = clamp_i32((int32_t)cpu->r[0], 0,
                              (int32_t)QS_GLES_MAX_OBJECTS);
    uint32_t names = cpu->r[1], i;
    g->import_calls++;
    for (i = 0u; i < (uint32_t)count; i++) {
        uint32_t name = 0u;
        QsGlTexture *t;
        if (names == 0u ||
            qs_mem_read32(mem, names + 4u * i, &name) != QS_OK) {
            continue;
        }
        t = find_texture(g, name);
        if (t != NULL) {
            free(t->rgba);
            memset(t, 0, sizeof *t);
        }
        if (g->bound_texture == name) {
            g->bound_texture = 0u;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_delete_buffers(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    int32_t count = clamp_i32((int32_t)cpu->r[0], 0,
                              (int32_t)QS_GLES_MAX_OBJECTS);
    uint32_t names = cpu->r[1], i;
    g->import_calls++;
    for (i = 0u; i < (uint32_t)count; i++) {
        uint32_t name = 0u;
        QsGlBuffer *b;
        if (names == 0u ||
            qs_mem_read32(mem, names + 4u * i, &name) != QS_OK) {
            continue;
        }
        b = find_buffer(g, name);
        if (b != NULL) {
            free(b->data);
            memset(b, 0, sizeof *b);
        }
        if (g->bound_array_buffer == name) {
            g->bound_array_buffer = 0u;
        }
        if (g->bound_element_buffer == name) {
            g->bound_element_buffer = 0u;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_delete_renderbuffers(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    int32_t count = clamp_i32((int32_t)cpu->r[0], 0,
                              (int32_t)QS_GLES_MAX_OBJECTS);
    uint32_t names = cpu->r[1], i;
    g->import_calls++;
    for (i = 0u; i < (uint32_t)count; i++) {
        uint32_t name = 0u;
        QsGlRenderbuffer *r;
        if (names == 0u ||
            qs_mem_read32(mem, names + 4u * i, &name) != QS_OK) {
            continue;
        }
        r = find_renderbuffer(g, name);
        if (r != NULL) {
            free(r->color);
            memset(r, 0, sizeof *r);
        }
        if (g->bound_renderbuffer == name) {
            g->bound_renderbuffer = 0u;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_delete_framebuffers(void *user, QsCpu *cpu,
                                    QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    int32_t count = clamp_i32((int32_t)cpu->r[0], 0,
                              (int32_t)QS_GLES_MAX_OBJECTS);
    uint32_t names = cpu->r[1], i;
    g->import_calls++;
    for (i = 0u; i < (uint32_t)count; i++) {
        uint32_t name = 0u;
        QsGlFramebuffer *f;
        if (names == 0u ||
            qs_mem_read32(mem, names + 4u * i, &name) != QS_OK) {
            continue;
        }
        f = find_framebuffer(g, name);
        if (f != NULL) {
            free(f->color);
            free(f->depth);
            memset(f, 0, sizeof *f);
        }
        if (g->bound_framebuffer == name) {
            g->bound_framebuffer = 0u;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_delete_shader(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    QsGlShader *s;
    (void)mem;
    g->import_calls++;
    s = find_shader(g, cpu->r[0]);
    if (s != NULL) {
        free(s->source);
        memset(s, 0, sizeof *s);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_delete_program(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    QsGlProgram *p;
    (void)mem;
    g->import_calls++;
    p = find_program(g, cpu->r[0]);
    if (p != NULL) {
        qs_glsl_destroy(p->glsl);
        free(p->uniform_values);
        memset(p, 0, sizeof *p);
    }
    if (g->current_program == cpu->r[0]) {
        g->current_program = 0u;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ------------------------------------------------------------------ */
/* Shaders and programs                                                */
/* ------------------------------------------------------------------ */

static int gles_create_shader(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t name = g->next_shader++;
    QsGlShader *s;
    (void)mem;
    g->import_calls++;
    g->shader_creates++;
    s = ensure_shader(g, name);
    if (s != NULL) {
        s->type = cpu->r[0] != 0u ? cpu->r[0] : GL_VERTEX_SHADER;
    }
    cpu->r[0] = name;
    return QS_OK;
}

static int gles_create_program(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t name = g->next_program++;
    (void)mem;
    g->import_calls++;
    g->program_creates++;
    (void)ensure_program(g, name);
    cpu->r[0] = name;
    return QS_OK;
}

static int append_source(QsGlShader *s, const uint8_t *data, uint32_t len) {
    if (len == 0u) {
        return QS_OK;
    }
    if (len > QS_GLES_MAX_SOURCE ||
        s->source_len + len > QS_GLES_MAX_SOURCE) {
        return QS_ERR_RANGE;
    }
    if (s->source_len + len + 1u > s->source_cap) {
        uint32_t cap = s->source_cap != 0u ? s->source_cap : 64u;
        uint8_t *p;
        while (cap < s->source_len + len + 1u) {
            cap *= 2u;
        }
        p = (uint8_t *)realloc(s->source, cap);
        if (p == NULL) {
            return QS_ERR_RANGE;
        }
        s->source = p;
        s->source_cap = cap;
    }
    memcpy(s->source + s->source_len, data, len);
    s->source_len += len;
    s->source[s->source_len] = 0u;
    return QS_OK;
}

static void append_guest_cstr(QsGlShader *s, QsGuestMemory *mem,
                              uint32_t ptr) {
    uint8_t chunk[256];
    uint32_t off = 0u;
    if (ptr == 0u) {
        return;
    }
    while (off < QS_GLES_MAX_SOURCE) {
        uint32_t n = 0u, i;
        for (i = 0u; i < (uint32_t)sizeof chunk; i++) {
            uint32_t ch = 0u;
            if (qs_mem_read8(mem, ptr + off + i, &ch) != QS_OK) {
                (void)append_source(s, chunk, n);
                return;
            }
            if (ch == 0u) {
                (void)append_source(s, chunk, n);
                return;
            }
            chunk[n++] = (uint8_t)ch;
        }
        (void)append_source(s, chunk, n);
        off += n;
    }
}

static void append_guest_span(QsGlShader *s, QsGuestMemory *mem,
                              uint32_t ptr, uint32_t len) {
    uint8_t chunk[256];
    uint32_t off = 0u;
    if (ptr == 0u) {
        return;
    }
    while (off < len) {
        uint32_t n = len - off;
        if (n > (uint32_t)sizeof chunk) {
            n = (uint32_t)sizeof chunk;
        }
        if (qs_mem_read(mem, ptr + off, chunk, n) != QS_OK) {
            return;
        }
        if (append_source(s, chunk, n) != QS_OK) {
            return;
        }
        off += n;
    }
}

static int gles_shader_source(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t name = cpu->r[0];
    int32_t count = clamp_i32((int32_t)cpu->r[1], 0, 256);
    uint32_t strings = cpu->r[2];
    uint32_t lengths = cpu->r[3];
    QsGlShader *s;
    int32_t i;

    g->import_calls++;
    g->shader_sources++;
    s = ensure_shader(g, name);
    if (s == NULL) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    for (i = 0; i < count; i++) {
        uint32_t sp = 0u, lp = 0u;
        if (strings == 0u ||
            qs_mem_read32(mem, strings + 4u * (uint32_t)i, &sp) != QS_OK) {
            continue;
        }
        if (lengths != 0u) {
            (void)qs_mem_read32(mem, lengths + 4u * (uint32_t)i, &lp);
        } else {
            lp = 0xFFFFFFFFu;
        }
        if (lp == 0xFFFFFFFFu || (int32_t)lp < 0) {
            append_guest_cstr(s, mem, sp);
        } else {
            append_guest_span(s, mem, sp, lp);
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_compile_shader(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    QsGlShader *s;
    QsShaderResult res;
    (void)mem;
    g->import_calls++;
    g->shader_compiles++;
    s = ensure_shader(g, cpu->r[0]);
    if (s != NULL) {
        (void)qs_shader_preflight(s->type, s->source, s->source_len, &res);
        s->compiled = 1;
        s->compile_ok = res.ok;
        memcpy(s->log, res.log, sizeof s->log);
        s->log_len = res.log_len;
        if (!res.ok) {
            g->shader_compile_failures++;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_attach_shader(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    QsGlProgram *p;
    uint32_t prog = cpu->r[0];
    uint32_t shader = cpu->r[1];
    uint32_t i;
    (void)mem;
    g->import_calls++;
    p = ensure_program(g, prog);
    if (p != NULL && find_shader(g, shader) != NULL) {
        int present = 0;
        for (i = 0u; i < p->attached_count; i++) {
            if (p->attached[i] == shader) {
                present = 1;
                break;
            }
        }
        if (!present && p->attached_count < QS_SHADER_MAX_ATTACHED) {
            p->attached[p->attached_count++] = shader;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_link_program(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    QsGlProgram *p;
    uint32_t i, n = 0u;
    QsShaderResult results[QS_SHADER_MAX_ATTACHED];
    uint32_t types[QS_SHADER_MAX_ATTACHED];
    char log[QS_SHADER_LOG_MAX];
    uint32_t log_len = 0u;
    int ok;
    (void)mem;
    g->import_calls++;
    g->program_links++;
    p = ensure_program(g, cpu->r[0]);
    if (p == NULL) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (p->attached_count == 0u) {
        /* No attached shaders: keep the permissive default used before the
         * preflight layer existed. */
        p->linked = 1;
        p->link_ok = 1;
        p->log[0] = '\0';
        p->log_len = 0u;
        cpu->r[0] = 0u;
        return QS_OK;
    }
    g->program_link_checks++;
    memset(results, 0, sizeof results);
    memset(types, 0, sizeof types);
    for (i = 0u; i < p->attached_count && n < QS_SHADER_MAX_ATTACHED; i++) {
        QsGlShader *s = find_shader(g, p->attached[i]);
        if (s == NULL) {
            memset(&results[n], 0, sizeof results[n]);
            snprintf(results[n].log, sizeof results[n].log,
                     "link: attached shader %u missing",
                     (unsigned)p->attached[i]);
            results[n].log_len = (uint32_t)strlen(results[n].log);
            types[n] = 0u;
        } else {
            results[n].ok = s->compiled ? s->compile_ok : 0;
            memcpy(results[n].log, s->log, sizeof results[n].log);
            results[n].log_len = s->log_len;
            if (!s->compiled) {
                snprintf(results[n].log, sizeof results[n].log,
                         "link: attached shader %u was not compiled",
                         (unsigned)p->attached[i]);
                results[n].log_len = (uint32_t)strlen(results[n].log);
            }
            types[n] = s->type;
        }
        n++;
    }
    ok = qs_shader_link_check(results, types, n, log, sizeof log, &log_len);
    if (ok) {
        const char *vsrc = NULL, *fsrc = NULL;
        uint32_t vlen = 0u, flen = 0u;
        for (i = 0u; i < p->attached_count; i++) {
            QsGlShader *s = find_shader(g, p->attached[i]);
            if (s == NULL || s->source == NULL) {
                continue;
            }
            if (s->type == GL_VERTEX_SHADER) {
                vsrc = (const char *)s->source;
                vlen = s->source_len;
            } else if (s->type == 0x8B30u) { /* GL_FRAGMENT_SHADER */
                fsrc = (const char *)s->source;
                flen = s->source_len;
            }
        }
        if (vsrc != NULL && fsrc != NULL) {
            char glog[QS_GLSL_LOG_MAX];
            uint32_t glog_len = 0u;
            QsGlslProgram *gp = qs_glsl_link(vsrc, vlen, fsrc, flen, glog,
                                             sizeof glog, &glog_len);
            if (gp == NULL) {
                ok = 0;
                snprintf(log, sizeof log, "glsl: %.153s", glog);
                log_len = (uint32_t)strlen(log);
                if (log_len >= sizeof log) {
                    log_len = (uint32_t)sizeof log - 1u;
                }
            } else {
                uint32_t uc = qs_glsl_uniform_count(gp);
                qs_glsl_destroy(p->glsl);
                free(p->uniform_values);
                p->glsl = gp;
                p->uniform_values = (float *)calloc(
                    (size_t)(uc > 0u ? uc : 1u), 16u * sizeof(float));
            }
        }
    }
    p->linked = ok;
    p->link_ok = ok;
    memcpy(p->log, log, sizeof p->log);
    p->log_len = log_len;
    if (!ok) {
        g->program_link_failures++;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_get_shader_iv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t name = cpu->r[0];
    uint32_t pname = cpu->r[1];
    uint32_t out = cpu->r[2];
    QsGlShader *s;
    uint32_t val = 0u;

    g->import_calls++;
    s = find_shader(g, name);
    switch (pname) {
    case GL_COMPILE_STATUS:
        val = (s != NULL && s->compiled) ? (uint32_t)(s->compile_ok ? 1 : 0)
                                         : 1u;
        break;
    case GL_DELETE_STATUS:
        val = 0u;
        break;
    case GL_SHADER_TYPE:
        val = s != NULL ? s->type : 0u;
        break;
    case GL_INFO_LOG_LENGTH:
        val = s != NULL ? s->log_len + 1u : 1u;
        break;
    default:
        val = 0u;
        break;
    }
    put32(mem, out, val);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_get_program_iv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    QsGlProgram *p = find_program(g, cpu->r[0]);
    uint32_t pname = cpu->r[1];
    uint32_t out = cpu->r[2];
    uint32_t val = 0u;
    int link_ok = (p != NULL && p->attached_count > 0u)
                      ? (p->link_ok != 0)
                      : 1;

    g->import_calls++;
    switch (pname) {
    case GL_LINK_STATUS:
    case GL_VALIDATE_STATUS:
        val = link_ok ? 1u : 0u;
        break;
    case GL_DELETE_STATUS:
        val = 0u;
        break;
    case GL_INFO_LOG_LENGTH:
        val = p != NULL ? p->log_len + 1u : 1u;
        break;
    case GL_ACTIVE_UNIFORMS:
        val = (p != NULL && p->glsl != NULL)
                  ? qs_glsl_uniform_count(p->glsl)
                  : 1u;
        break;
    case GL_ACTIVE_ATTRIBUTES:
        val = (p != NULL && p->glsl != NULL)
                  ? qs_glsl_attrib_count(p->glsl)
                  : 1u;
        break;
    case GL_ACTIVE_UNIFORM_MAX_LENGTH:
        if (p != NULL && p->glsl != NULL) {
            uint32_t k, best = 1u;
            for (k = 0u; k < qs_glsl_uniform_count(p->glsl); k++) {
                const char *nm = qs_glsl_uniform_name(p->glsl, k);
                uint32_t l = nm != NULL ? (uint32_t)strlen(nm) + 1u : 1u;
                if (l > best) {
                    best = l;
                }
            }
            val = best;
        } else {
            val = (uint32_t)sizeof(k_uniform_name);
        }
        break;
    case GL_ACTIVE_ATTRIBUTE_MAX_LENGTH:
        if (p != NULL && p->glsl != NULL) {
            uint32_t k, best = 1u;
            for (k = 0u; k < qs_glsl_attrib_count(p->glsl); k++) {
                const char *nm = qs_glsl_attrib_name(p->glsl, k);
                uint32_t l = nm != NULL ? (uint32_t)strlen(nm) + 1u : 1u;
                if (l > best) {
                    best = l;
                }
            }
            val = best;
        } else {
            val = (uint32_t)sizeof(k_attrib_name);
        }
        break;
    default:
        val = 0u;
        break;
    }
    put32(mem, out, val);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_info_log_common(QsGles *g, QsCpu *cpu, QsGuestMemory *mem,
                                int want_shader) {
    int32_t buf_size = (int32_t)cpu->r[1];
    uint32_t length = cpu->r[2];
    uint32_t log = cpu->r[3];
    const char *text = NULL;
    uint32_t text_len = 0u, copy = 0u;
    QsGlShader *s;
    QsGlProgram *p;

    if (want_shader) {
        s = find_shader(g, cpu->r[0]);
        if (s != NULL) {
            text = s->log;
            text_len = s->log_len;
        }
    } else {
        p = find_program(g, cpu->r[0]);
        if (p != NULL) {
            text = p->log;
            text_len = p->log_len;
        }
    }
    if (log != 0u && buf_size > 0) {
        if (text != NULL && text_len > 0u) {
            copy = text_len;
            if (copy > (uint32_t)buf_size - 1u) {
                copy = (uint32_t)buf_size - 1u;
            }
            (void)qs_mem_write(mem, log, (const uint8_t *)text, copy);
        }
        (void)qs_mem_write8(mem, log + copy, 0u);
    }
    put32(mem, length, text_len);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_get_shader_info_log(void *user, QsCpu *cpu,
                                    QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    g->import_calls++;
    return gles_info_log_common(g, cpu, mem, 1);
}

static int gles_get_program_info_log(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    g->import_calls++;
    return gles_info_log_common(g, cpu, mem, 0);
}

static int gles_get_shader_source(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t name = cpu->r[0];
    int32_t buf_size = (int32_t)cpu->r[1];
    uint32_t out = cpu->r[2];
    uint32_t length = cpu->r[3];
    QsGlShader *s;
    uint32_t len = 0u, copy;

    g->import_calls++;
    s = find_shader(g, name);
    if (s != NULL) {
        len = s->source_len;
    }
    if (out != 0u && buf_size > 0) {
        copy = len;
        if (copy > (uint32_t)buf_size - 1u) {
            copy = (uint32_t)buf_size - 1u;
        }
        if (copy > 0u && s != NULL && s->source != NULL) {
            (void)qs_mem_write(mem, out, s->source, copy);
        }
        (void)qs_mem_write8(mem, out + copy, 0u);
    }
    put32(mem, length, len);
    cpu->r[0] = 0u;
    return QS_OK;
}

static uint32_t glsl_gl_type(int t) {
    switch (t) {
    case 1:
        return 0x1406u; /* FLOAT */
    case 2:
        return 0x1404u; /* INT */
    case 3:
        return 0x8B56u; /* BOOL */
    case 4:
        return 0x8B50u; /* FLOAT_VEC2 */
    case 5:
        return 0x8B51u; /* FLOAT_VEC3 */
    case 6:
        return 0x8B52u; /* FLOAT_VEC4 */
    case 7:
        return 0x8B53u; /* INT_VEC2 */
    case 8:
        return 0x8B54u; /* INT_VEC3 */
    case 9:
        return 0x8B55u; /* INT_VEC4 */
    case 10:
        return 0x8B5Au; /* FLOAT_MAT2 */
    case 11:
        return 0x8B5Bu; /* FLOAT_MAT3 */
    case 12:
        return 0x8B5Cu; /* FLOAT_MAT4 */
    case 13:
        return 0x8B5Eu; /* SAMPLER_2D */
    default:
        return 0x1406u;
    }
}

static int active_info(QsGles *g, QsCpu *cpu, QsGuestMemory *mem,
                       int is_uniform) {
    uint32_t index = cpu->r[1];
    uint32_t buf_size = cpu->r[2];
    uint32_t length_ptr = cpu->r[3];
    uint32_t size_ptr = stack32(mem, cpu, 0u);
    uint32_t type_ptr = stack32(mem, cpu, 4u);
    uint32_t name_ptr = stack32(mem, cpu, 8u);
    const char *name = is_uniform ? k_uniform_name : k_attrib_name;
    uint32_t n = (uint32_t)strlen(name);
    uint32_t type = 0x8B52u;
    QsGlProgram *p = find_program(g, cpu->r[0]);

    if (p != NULL && p->glsl != NULL) {
        const char *gn = NULL;
        if (is_uniform) {
            if (index >= qs_glsl_uniform_count(p->glsl)) {
                gn = NULL;
            } else {
                gn = qs_glsl_uniform_name(p->glsl, index);
                type = glsl_gl_type(qs_glsl_uniform_type(p->glsl, index));
            }
        } else {
            if (index >= qs_glsl_attrib_count(p->glsl)) {
                gn = NULL;
            } else {
                gn = qs_glsl_attrib_name(p->glsl, index);
                type = glsl_gl_type(qs_glsl_attrib_type(p->glsl, index));
            }
        }
        if (gn == NULL) {
            if (name_ptr != 0u && buf_size > 0u) {
                (void)qs_mem_write8(mem, name_ptr, 0u);
            }
            put32(mem, length_ptr, 0u);
            put32(mem, size_ptr, 0u);
            put32(mem, type_ptr, 0u);
        } else {
            uint32_t gl = (uint32_t)strlen(gn);
            if (name_ptr != 0u && buf_size > 0u) {
                uint32_t copy = gl;
                if (copy > buf_size - 1u) {
                    copy = buf_size - 1u;
                }
                (void)qs_mem_write(mem, name_ptr, (const uint8_t *)gn, copy);
                (void)qs_mem_write8(mem, name_ptr + copy, 0u);
            }
            put32(mem, length_ptr, gl);
            put32(mem, size_ptr, 1u);
            put32(mem, type_ptr, type);
        }
        cpu->r[0] = 0u;
        return QS_OK;
    }

    if (index == 0u) {
        if (name_ptr != 0u && buf_size > 0u) {
            uint32_t copy = n;
            if (copy > buf_size - 1u) {
                copy = buf_size - 1u;
            }
            (void)qs_mem_write(mem, name_ptr, name, copy);
            (void)qs_mem_write8(mem, name_ptr + copy, 0u);
        }
        put32(mem, length_ptr, n);
        put32(mem, size_ptr, 1u);
        put32(mem, type_ptr, GL_FLOAT_VEC4);
    } else {
        if (name_ptr != 0u && buf_size > 0u) {
            (void)qs_mem_write8(mem, name_ptr, 0u);
        }
        put32(mem, length_ptr, 0u);
        put32(mem, size_ptr, 0u);
        put32(mem, type_ptr, 0u);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_get_active_attrib(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    g->import_calls++;
    return active_info(g, cpu, mem, 0);
}

static int gles_get_active_uniform(void *user, QsCpu *cpu,
                                   QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    g->import_calls++;
    return active_info(g, cpu, mem, 1);
}

static void read_guest_name(QsGuestMemory *mem, uint32_t ptr, char *out,
                            uint32_t cap) {
    uint32_t i = 0u;
    if (out == NULL || cap == 0u) {
        return;
    }
    out[0] = '\0';
    if (ptr == 0u) {
        return;
    }
    while (i + 1u < cap) {
        uint32_t ch = 0u;
        if (qs_mem_read8(mem, ptr + i, &ch) != QS_OK || ch == 0u) {
            break;
        }
        out[i++] = (char)ch;
    }
    out[i] = '\0';
}

static int gles_get_uniform_location(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    QsGlProgram *p = find_program(g, cpu->r[0]);
    g->import_calls++;
    if (p != NULL && p->glsl != NULL) {
        char name[96];
        int idx;
        read_guest_name(mem, cpu->r[1], name, sizeof name);
        idx = qs_glsl_uniform_index(p->glsl, name);
        cpu->r[0] = idx >= 0 ? (uint32_t)idx : 0xFFFFFFFFu;
    } else {
        cpu->r[0] = 1u;
    }
    return QS_OK;
}

static int gles_get_attrib_location(void *user, QsCpu *cpu,
                                    QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    QsGlProgram *p = find_program(g, cpu->r[0]);
    g->import_calls++;
    if (p != NULL && p->glsl != NULL) {
        char name[96];
        int idx;
        read_guest_name(mem, cpu->r[1], name, sizeof name);
        idx = qs_glsl_attrib_index(p->glsl, name);
        cpu->r[0] = idx >= 0 ? (uint32_t)idx : 0xFFFFFFFFu;
    } else {
        cpu->r[0] = 0u;
    }
    return QS_OK;
}

static int gles_use_program(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->current_program = cpu->r[0];
    if (g->current_program != 0u) {
        (void)ensure_program(g, g->current_program);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ------------------------------------------------------------------ */
/* Bindings                                                            */
/* ------------------------------------------------------------------ */

static int gles_bind_texture(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->bound_texture = cpu->r[1];
    if (g->active_texture < QS_GLES_MAX_TEX_UNITS) {
        g->bound_textures[g->active_texture] = cpu->r[1];
    }
    g->texture_binds++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_bind_buffer(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t target = cpu->r[0];
    uint32_t buffer = cpu->r[1];
    (void)mem;
    g->import_calls++;
    if (target == GL_ELEMENT_ARRAY_BUFFER) {
        g->bound_element_buffer = buffer;
    } else {
        g->bound_array_buffer = buffer;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_bind_framebuffer(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->bound_framebuffer = cpu->r[1];
    if (g->bound_framebuffer != 0u) {
        (void)ensure_framebuffer(g, g->bound_framebuffer);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_bind_renderbuffer(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->bound_renderbuffer = cpu->r[1];
    if (g->bound_renderbuffer != 0u) {
        (void)ensure_renderbuffer(g, g->bound_renderbuffer);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ------------------------------------------------------------------ */
/* Buffers                                                             */
/* ------------------------------------------------------------------ */

static QsGlBuffer *bound_buffer_for_target(QsGles *g, uint32_t target) {
    if (target == GL_ELEMENT_ARRAY_BUFFER) {
        return ensure_buffer(g, g->bound_element_buffer);
    }
    return ensure_buffer(g, g->bound_array_buffer);
}

static int gles_buffer_data(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t target = cpu->r[0];
    uint32_t size = cpu->r[1];
    uint32_t data = cpu->r[2];
    QsGlBuffer *b;

    g->import_calls++;
    g->buffer_data_calls++;
    b = bound_buffer_for_target(g, target);
    if (b == NULL) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (size > QS_GLES_MAX_BUFFER) {
        size = QS_GLES_MAX_BUFFER;
    }
    if (size == 0u) {
        free(b->data);
        b->data = NULL;
        b->size = 0u;
        b->cap = 0u;
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (size > b->cap) {
        uint8_t *p = (uint8_t *)realloc(b->data, size);
        if (p == NULL) {
            cpu->r[0] = 0u;
            return QS_ERR_RANGE;
        }
        b->data = p;
        b->cap = size;
    }
    b->size = size;
    if (data != 0u) {
        if (qs_mem_read(mem, data, b->data, size) != QS_OK) {
            memset(b->data, 0, size);
        }
    } else {
        memset(b->data, 0, size);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_buffer_sub_data(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t target = cpu->r[0];
    uint32_t offset = cpu->r[1];
    uint32_t size = cpu->r[2];
    uint32_t data = cpu->r[3];
    QsGlBuffer *b;

    g->import_calls++;
    g->buffer_sub_data_calls++;
    b = bound_buffer_for_target(g, target);
    if (b != NULL && offset < b->size && size > 0u && data != 0u) {
        if (size > b->size - offset) {
            size = b->size - offset;
        }
        if (qs_mem_read(mem, data, b->data + offset, size) != QS_OK) {
            memset(b->data + offset, 0, size);
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static uint32_t map_slice_to_guest(QsGles *g, QsGuestMemory *mem,
                                   const uint8_t *src, uint32_t len) {
    uint32_t alloc = len > 0u ? len : 1u;
    int alloc_err = 0;
    uint32_t addr = qs_heap_alloc(g->heap, alloc, 8u, &alloc_err);
    if (addr == 0u) {
        return 0u;
    }
    if (len > 0u && src != NULL) {
        (void)qs_mem_write(mem, addr, src, len);
    } else if (len > 0u) {
        uint32_t i;
        for (i = 0u; i < len; i++) {
            (void)qs_mem_write8(mem, addr + i, 0u);
        }
    }
    return addr;
}

static int gles_map_buffer(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    QsGlBuffer *b;
    uint32_t len, addr;
    const uint8_t *src = NULL;

    g->import_calls++;
    g->map_calls++;
    b = bound_buffer_for_target(g, cpu->r[0]);
    len = b != NULL ? b->size : 0u;
    if (b != NULL) {
        src = b->data;
    }
    addr = map_slice_to_guest(g, mem, src, len);
    cpu->r[0] = addr;
    return QS_OK;
}

static int gles_map_buffer_range(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    QsGlBuffer *b;
    uint32_t offset = cpu->r[1];
    uint32_t length = cpu->r[2];
    uint32_t addr, avail = 0u;
    const uint8_t *src = NULL;

    g->import_calls++;
    g->map_calls++;
    b = bound_buffer_for_target(g, cpu->r[0]);
    if (b != NULL) {
        avail = b->size;
        if (offset > avail) {
            offset = avail;
        }
        if (length > avail - offset) {
            length = avail - offset;
        }
        if (b->data != NULL) {
            src = b->data + offset;
        }
    } else {
        length = 0u;
    }
    addr = map_slice_to_guest(g, mem, src, length);
    cpu->r[0] = addr;
    return QS_OK;
}

static int gles_unmap_buffer(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    cpu->r[0] = 1u;
    return QS_OK;
}

/* ------------------------------------------------------------------ */
/* Textures, renderbuffers, framebuffers                               */
/* ------------------------------------------------------------------ */

static int gles_tex_image_2d(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t internal_format = cpu->r[2];
    uint32_t width = cpu->r[3];
    uint32_t height = stack32(mem, cpu, 0u);
    uint32_t format = stack32(mem, cpu, 8u);
    uint32_t type = stack32(mem, cpu, 12u);
    uint32_t pixels = stack32(mem, cpu, 16u);
    QsGlTexture *t;

    g->import_calls++;
    g->tex_image_calls++;
    record_format(g->observed_formats, &g->observed_format_count,
                  internal_format);
    t = ensure_texture(g, g->bound_texture);
    if (t != NULL) {
        uint64_t bytes64 = (uint64_t)width * (uint64_t)height * 4u;
        free(t->rgba);
        t->rgba = NULL;
        t->rgba_len = 0u;
        t->decoded_format = 0u;
        t->width = width;
        t->height = height;
        t->internal_format = internal_format;
        t->format = format;
        t->type = type;
        t->compressed = 0;
        t->bytes = bytes64 <= QS_GLES_MAX_PIXELS ? width * height * 4u : 0u;
        if (pixels != 0u && bytes64 <= QS_GLES_MAX_PIXELS &&
            type == 0x1401u && (format == 0x1908u || format == 0x1907u)) {
            uint8_t *rgba = (uint8_t *)calloc((size_t)bytes64, 1u);
            if (rgba != NULL) {
                uint32_t i, n = width * height;
                if (format == 0x1908u) {
                    if (qs_mem_read(mem, pixels, rgba, (uint32_t)bytes64) ==
                        QS_OK) {
                        t->rgba = rgba;
                        t->rgba_len = (uint32_t)bytes64;
                        t->decoded_format = 0x1908u;
                    } else {
                        free(rgba);
                    }
                } else {
                    uint8_t *rgb = (uint8_t *)malloc((size_t)n * 3u);
                    if (rgb != NULL &&
                        qs_mem_read(mem, pixels, rgb, n * 3u) == QS_OK) {
                        for (i = 0u; i < n; i++) {
                            rgba[i * 4u + 0u] = rgb[i * 3u + 0u];
                            rgba[i * 4u + 1u] = rgb[i * 3u + 1u];
                            rgba[i * 4u + 2u] = rgb[i * 3u + 2u];
                            rgba[i * 4u + 3u] = 255u;
                        }
                        t->rgba = rgba;
                        t->rgba_len = (uint32_t)bytes64;
                        t->decoded_format = 0x1908u;
                    } else {
                        free(rgba);
                    }
                    free(rgb);
                }
            }
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_compressed_tex_image_2d(void *user, QsCpu *cpu,
                                        QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t internal_format = cpu->r[2];
    uint32_t width = cpu->r[3];
    uint32_t height = stack32(mem, cpu, 0u);
    uint32_t image_size = stack32(mem, cpu, 8u);
    uint32_t data_ptr = stack32(mem, cpu, 12u);
    QsGlTexture *t;

    g->import_calls++;
    g->compressed_tex_calls++;
    record_format(g->observed_formats, &g->observed_format_count,
                  internal_format);
    record_format(g->compressed_formats, &g->compressed_format_count,
                  internal_format);
    t = ensure_texture(g, g->bound_texture);
    if (t != NULL) {
        uint32_t out_len = qs_texture_decoded_size(internal_format, width,
                                                   height);
        free(t->rgba);
        t->rgba = NULL;
        t->rgba_len = 0u;
        t->decoded_format = 0u;
        t->width = width;
        t->height = height;
        t->internal_format = internal_format;
        t->format = internal_format;
        t->type = 0u;
        t->compressed = 1;
        t->bytes = image_size;
        if (data_ptr != 0u && image_size > 0u && image_size <= (64u << 20) &&
            out_len > 0u) {
            uint8_t *src = (uint8_t *)malloc(image_size);
            uint8_t *rgba = (uint8_t *)malloc(out_len);
            g->tex_decode_attempts++;
            if (src != NULL && rgba != NULL &&
                qs_mem_read(mem, data_ptr, src, image_size) == QS_OK) {
                int hit = 0;
                int lk = qs_texture_cache_lookup(
                    &g->texture_cache, internal_format, src, image_size,
                    width, height, rgba, out_len, &hit);
                if (lk == QS_OK && hit) {
                    g->texture_cache_hits++;
                    t->rgba = rgba;
                    t->rgba_len = out_len;
                    t->decoded_format = internal_format;
                    rgba = NULL;
                    g->tex_decode_ok++;
                } else {
                    if (lk == QS_OK) {
                        g->texture_cache_misses++;
                    }
                    if (qs_texture_transcode(internal_format, src,
                                             image_size, width, height, rgba,
                                             out_len) == QS_OK) {
                        t->rgba = rgba;
                        t->rgba_len = out_len;
                        t->decoded_format = internal_format;
                        rgba = NULL;
                        g->tex_decode_ok++;
                        if (qs_texture_cache_store(
                                &g->texture_cache, internal_format, src,
                                image_size, width, height, t->rgba,
                                out_len) == QS_OK) {
                            g->texture_cache_stores++;
                        }
                    } else {
                        g->tex_decode_failures++;
                    }
                }
            } else {
                g->tex_decode_failures++;
            }
            free(src);
            free(rgba);
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_tex_sub_image_2d(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t xoff = cpu->r[2];
    uint32_t yoff = cpu->r[3];
    uint32_t width = stack32(mem, cpu, 0u);
    uint32_t height = stack32(mem, cpu, 4u);
    uint32_t format = stack32(mem, cpu, 8u);
    uint32_t type = stack32(mem, cpu, 12u);
    uint32_t pixels = stack32(mem, cpu, 16u);
    QsGlTexture *t;

    g->import_calls++;
    g->tex_sub_image_calls++;
    t = find_texture(g, g->bound_texture);
    if (t != NULL && t->rgba != NULL && pixels != 0u && type == 0x1401u &&
        format == 0x1908u && xoff + width <= t->width &&
        yoff + height <= t->height) {
        uint32_t row, row_bytes = width * 4u;
        for (row = 0u; row < height; row++) {
            (void)qs_mem_read(
                mem, pixels + row * row_bytes,
                t->rgba + ((size_t)(yoff + row) * t->width + xoff) * 4u,
                row_bytes);
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_compressed_tex_sub_image_2d(void *user, QsCpu *cpu,
                                            QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->tex_sub_image_calls++;
    g->compressed_tex_sub_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_tex_storage_2d(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t internal_format = cpu->r[2];
    uint32_t width = cpu->r[3];
    uint32_t height = stack32(mem, cpu, 0u);
    QsGlTexture *t;

    g->import_calls++;
    record_format(g->observed_formats, &g->observed_format_count,
                  internal_format);
    t = ensure_texture(g, g->bound_texture);
    if (t != NULL) {
        free(t->rgba);
        t->rgba = NULL;
        t->rgba_len = 0u;
        t->decoded_format = 0u;
        t->width = width;
        t->height = height;
        t->internal_format = internal_format;
        t->format = internal_format;
        t->type = 0u;
        t->compressed = 0;
        t->bytes = 0u;
        if ((uint64_t)width * (uint64_t)height * 4u <= QS_GLES_MAX_PIXELS &&
            width > 0u && height > 0u) {
            t->rgba = (uint8_t *)calloc((size_t)width * height, 4u);
            t->rgba_len = t->rgba != NULL ? width * height * 4u : 0u;
            t->decoded_format = t->rgba != NULL ? 0x1908u : 0u;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_check_framebuffer_status(void *user, QsCpu *cpu,
                                         QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->framebuffer_checks++;
    cpu->r[0] = GL_FRAMEBUFFER_COMPLETE;
    return QS_OK;
}

static int gles_renderbuffer_storage(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    QsGlRenderbuffer *r;
    (void)mem;
    g->import_calls++;
    r = ensure_renderbuffer(g, g->bound_renderbuffer);
    if (r != NULL) {
        r->format = cpu->r[1];
        r->width = cpu->r[2];
        r->height = cpu->r[3];
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_renderbuffer_storage_multisample(void *user, QsCpu *cpu,
                                                 QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    QsGlRenderbuffer *r;
    g->import_calls++;
    r = ensure_renderbuffer(g, g->bound_renderbuffer);
    if (r != NULL) {
        r->format = cpu->r[2];
        r->width = cpu->r[3];
        r->height = stack32(mem, cpu, 0u);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_get_renderbuffer_parameter_iv(void *user, QsCpu *cpu,
                                              QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t pname = cpu->r[1];
    uint32_t out = cpu->r[2];
    QsGlRenderbuffer *r;
    uint32_t width = 480u, height = 320u, format = 0x8D62u, val = 0u;

    g->import_calls++;
    r = find_renderbuffer(g, g->bound_renderbuffer);
    if (r != NULL) {
        width = r->width;
        height = r->height;
        format = r->format;
    }
    switch (pname) {
    case GL_RENDERBUFFER_WIDTH_OES:
        val = width;
        break;
    case GL_RENDERBUFFER_HEIGHT_OES:
        val = height;
        break;
    case GL_RENDERBUFFER_INTERNAL_FORMAT_OES:
        val = format;
        break;
    default:
        val = 0u;
        break;
    }
    put32(mem, out, val);
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ------------------------------------------------------------------ */
/* State and draw calls                                                */
/* ------------------------------------------------------------------ */

static int gles_viewport(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->viewport[0] = (int32_t)cpu->r[0];
    g->viewport[1] = (int32_t)cpu->r[1];
    g->viewport[2] = (int32_t)cpu->r[2];
    g->viewport[3] = (int32_t)cpu->r[3];
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_scissor(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->scissor[0] = (int32_t)cpu->r[0];
    g->scissor[1] = (int32_t)cpu->r[1];
    g->scissor[2] = (int32_t)cpu->r[2];
    g->scissor[3] = (int32_t)cpu->r[3];
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_enable(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t cap = cpu->r[0], i;
    (void)mem;
    g->import_calls++;
    for (i = 0u; i < g->enabled_count; i++) {
        if (g->enabled[i] == cap) {
            cpu->r[0] = 0u;
            return QS_OK;
        }
    }
    if (g->enabled_count < QS_GLES_MAX_ENABLED) {
        g->enabled[g->enabled_count++] = cap;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_disable(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t cap = cpu->r[0], i;
    (void)mem;
    g->import_calls++;
    for (i = 0u; i < g->enabled_count; i++) {
        if (g->enabled[i] == cap) {
            g->enabled[i] = g->enabled[g->enabled_count - 1u];
            g->enabled_count--;
            break;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_clear_color(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->clear_color[0] = getf(cpu->r[0]);
    g->clear_color[1] = getf(cpu->r[1]);
    g->clear_color[2] = getf(cpu->r[2]);
    g->clear_color[3] = getf(cpu->r[3]);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_clear_depthf(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->clear_depth = getf(cpu->r[0]);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_clear_stencil(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->clear_stencil = cpu->r[0];
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_clear(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->clear_calls++;
    if (g->soft != NULL) {
        (void)qs_gles_soft_clear(g, cpu->r[0]);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_draw_arrays(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->draw_calls++;
    g->draw_arrays_calls++;
    if (g->soft != NULL) {
        (void)qs_gles_soft_draw_arrays(g, cpu->r[0], (int32_t)cpu->r[1],
                                       cpu->r[2]);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_draw_elements(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->draw_calls++;
    g->draw_elements_calls++;
    if (g->soft != NULL) {
        (void)qs_gles_soft_draw_elements(g, cpu->r[0], cpu->r[1], cpu->r[2],
                                         cpu->r[3]);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_read_pixels(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t width = cpu->r[2];
    uint32_t height = cpu->r[3];
    uint32_t format = stack32(mem, cpu, 0u);
    uint32_t type = stack32(mem, cpu, 4u);
    uint32_t pixels = stack32(mem, cpu, 8u);
    uint64_t total = (uint64_t)width * (uint64_t)height * 4u;
    uint32_t done = 0u;

    g->import_calls++;
    g->read_pixels_calls++;
    if (pixels == 0u || total == 0u || total > QS_GLES_MAX_PIXELS) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (g->soft != NULL && width > 0u && height > 0u &&
        (uint32_t)total <= QS_GLES_MAX_PIXELS) {
        uint8_t *rgba = (uint8_t *)malloc((size_t)total);
        if (rgba != NULL) {
            (void)qs_gles_soft_read_pixels(g, (int32_t)cpu->r[0],
                                           (int32_t)cpu->r[1], width, height,
                                           rgba, (uint32_t)total);
            if (type == 0x1401u && (format == 0x1908u || format == 0x1907u)) {
                if (format == 0x1908u) {
                    (void)qs_mem_write(mem, pixels, rgba, (uint32_t)total);
                } else {
                    uint32_t i, n = width * height;
                    uint8_t *rgb = (uint8_t *)malloc((size_t)n * 3u);
                    if (rgb != NULL) {
                        for (i = 0u; i < n; i++) {
                            rgb[i * 3u + 0u] = rgba[i * 4u + 0u];
                            rgb[i * 3u + 1u] = rgba[i * 4u + 1u];
                            rgb[i * 3u + 2u] = rgba[i * 4u + 2u];
                        }
                        (void)qs_mem_write(mem, pixels, rgb, n * 3u);
                        free(rgb);
                    }
                }
                g->read_pixels_bytes += (uint32_t)total;
                free(rgba);
                cpu->r[0] = 0u;
                return QS_OK;
            }
            free(rgba);
        }
    }
    while (done < (uint32_t)total) {
        uint32_t chunk = (uint32_t)total - done;
        uint32_t i;
        if (chunk > 2048u) {
            chunk = 2048u;
        }
        for (i = 0u; i < chunk; i++) {
            (void)qs_mem_write8(mem, pixels + done + i, 0u);
        }
        done += chunk;
    }
    g->read_pixels_bytes += (uint32_t)total;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_fence_sync(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    cpu->r[0] = g->next_sync++;
    return QS_OK;
}

static int gles_client_wait_sync(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    cpu->r[0] = GL_CONDITION_SATISFIED;
    return QS_OK;
}

static int gles_get_query_object(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    g->import_calls++;
    put32(mem, cpu->r[2], 0u);
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ------------------------------------------------------------------ */
/* Software-backend state, uniforms, attributes and FBO attachments    */
/* ------------------------------------------------------------------ */

static int gles_active_texture(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t t = cpu->r[0];
    (void)mem;
    g->import_calls++;
    if (t >= 0x84C0u && t < 0x84C0u + QS_GLES_MAX_TEX_UNITS) {
        g->active_texture = t - 0x84C0u;
        g->bound_texture = g->bound_textures[g->active_texture];
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_depth_func(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->depth_func = cpu->r[0];
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_depth_mask(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->state_calls++;
    g->depth_mask = cpu->r[0] != 0u ? 1 : 0;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_blend_func(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->blend_src = cpu->r[0];
    g->blend_dst = cpu->r[1];
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_cull_face(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->cull_face = cpu->r[0];
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_front_face(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    (void)mem;
    g->import_calls++;
    g->front_face = cpu->r[0];
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_enable_attrib(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t idx = cpu->r[0];
    (void)mem;
    g->import_calls++;
    g->attrib_calls++;
    if (idx < QS_GLES_MAX_ATTRIBS) {
        g->attribs[idx].enabled = 1;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_disable_attrib(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t idx = cpu->r[0];
    (void)mem;
    g->import_calls++;
    g->attrib_calls++;
    if (idx < QS_GLES_MAX_ATTRIBS) {
        g->attribs[idx].enabled = 0;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_vertex_attrib_pointer(void *user, QsCpu *cpu,
                                      QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t idx = cpu->r[0];
    uint32_t size = cpu->r[1];
    uint32_t type = cpu->r[2];
    uint32_t normalized = cpu->r[3];
    uint32_t stride = stack32(mem, cpu, 0u);
    uint32_t pointer = stack32(mem, cpu, 4u);
    g->import_calls++;
    g->attrib_calls++;
    if (idx < QS_GLES_MAX_ATTRIBS) {
        QsGlAttribState *a = &g->attribs[idx];
        a->size = size >= 1u && size <= 4u ? (int)size : 4;
        a->type = type;
        a->normalized = normalized != 0u ? 1 : 0;
        a->stride = stride;
        a->buffer = g->bound_array_buffer;
        a->ptr = pointer;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_vertex_attrib_4f(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t idx = cpu->r[0];
    (void)mem;
    g->import_calls++;
    g->attrib_calls++;
    if (idx < QS_GLES_MAX_ATTRIBS) {
        QsGlAttribState *a = &g->attribs[idx];
        a->value[0] = getf(cpu->r[1]);
        a->value[1] = getf(cpu->r[2]);
        a->value[2] = getf(cpu->r[3]);
        a->value[3] = getf(stack32(mem, cpu, 0u));
        a->has_value = 1;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static float *uniform_slot(QsGlProgram *p, uint32_t loc) {
    if (p == NULL || p->glsl == NULL || p->uniform_values == NULL) {
        return NULL;
    }
    if (loc >= qs_glsl_uniform_count(p->glsl)) {
        return NULL;
    }
    return p->uniform_values + (size_t)loc * 16u;
}

static void store_uniform_elems(QsGlProgram *p, uint32_t loc, uint32_t count,
                                uint32_t comps, QsGuestMemory *mem,
                                uint32_t ptr, int is_int) {
    uint32_t k, i;
    for (k = 0u; k < count; k++) {
        float *slot = uniform_slot(p, loc + k);
        if (slot == NULL) {
            break;
        }
        memset(slot, 0, 16u * sizeof(float));
        for (i = 0u; i < comps && i < 16u; i++) {
            if (is_int) {
                int32_t iv = 0;
                if (qs_mem_read32(mem, ptr + (k * comps + i) * 4u,
                                  (uint32_t *)&iv) == QS_OK) {
                    slot[i] = (float)iv;
                }
            } else {
                uint32_t bits = 0u;
                if (qs_mem_read32(mem, ptr + (k * comps + i) * 4u, &bits) ==
                    QS_OK) {
                    slot[i] = getf(bits);
                }
            }
        }
    }
}

static int gles_uniform_scalar(void *user, QsCpu *cpu, QsGuestMemory *mem,
                               int is_int) {
    QsGles *g = (QsGles *)user;
    QsGlProgram *p;
    float *slot;
    (void)mem;
    g->import_calls++;
    g->uniform_calls++;
    p = find_program(g, g->current_program);
    slot = uniform_slot(p, cpu->r[0]);
    if (slot != NULL) {
        memset(slot, 0, 16u * sizeof(float));
        slot[0] = is_int ? (float)(int32_t)cpu->r[1] : getf(cpu->r[1]);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_uniform1f(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return gles_uniform_scalar(user, cpu, mem, 0);
}

static int gles_uniform1i(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return gles_uniform_scalar(user, cpu, mem, 1);
}

static int gles_uniform_vec(void *user, QsCpu *cpu, QsGuestMemory *mem,
                            uint32_t comps, int is_int) {
    QsGles *g = (QsGles *)user;
    QsGlProgram *p;
    g->import_calls++;
    g->uniform_calls++;
    p = find_program(g, g->current_program);
    store_uniform_elems(p, cpu->r[0], cpu->r[1], comps, mem, cpu->r[2],
                        is_int);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_uniform1fv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return gles_uniform_vec(user, cpu, mem, 1u, 0);
}

static int gles_uniform1iv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return gles_uniform_vec(user, cpu, mem, 1u, 1);
}

static int gles_uniform2fv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return gles_uniform_vec(user, cpu, mem, 2u, 0);
}

static int gles_uniform2iv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return gles_uniform_vec(user, cpu, mem, 2u, 1);
}

static int gles_uniform3fv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return gles_uniform_vec(user, cpu, mem, 3u, 0);
}

static int gles_uniform3iv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return gles_uniform_vec(user, cpu, mem, 3u, 1);
}

static int gles_uniform4fv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return gles_uniform_vec(user, cpu, mem, 4u, 0);
}

static int gles_uniform4iv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return gles_uniform_vec(user, cpu, mem, 4u, 1);
}

static int gles_uniform_matrix(void *user, QsCpu *cpu, QsGuestMemory *mem,
                               uint32_t n) {
    QsGles *g = (QsGles *)user;
    QsGlProgram *p;
    uint32_t loc = cpu->r[0], count = cpu->r[1];
    uint32_t transpose = cpu->r[2], ptr = cpu->r[3];
    uint32_t k, r, c;
    g->import_calls++;
    g->uniform_calls++;
    p = find_program(g, g->current_program);
    for (k = 0u; k < count; k++) {
        float *slot = uniform_slot(p, loc + k);
        if (slot == NULL) {
            break;
        }
        memset(slot, 0, 16u * sizeof(float));
        for (r = 0u; r < n; r++) {
            for (c = 0u; c < n; c++) {
                uint32_t bits = 0u;
                uint32_t src = transpose != 0u ? (c * n + r) : (r * n + c);
                if (qs_mem_read32(mem, ptr + (k * n * n + src) * 4u, &bits) ==
                    QS_OK) {
                    slot[r * n + c] = getf(bits);
                }
            }
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_uniform_matrix2fv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return gles_uniform_matrix(user, cpu, mem, 2u);
}

static int gles_uniform_matrix3fv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return gles_uniform_matrix(user, cpu, mem, 3u);
}

static int gles_uniform_matrix4fv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return gles_uniform_matrix(user, cpu, mem, 4u);
}

static int gles_framebuffer_texture_2d(void *user, QsCpu *cpu,
                                       QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t attachment = cpu->r[1];
    uint32_t texture = cpu->r[3];
    QsGlFramebuffer *fb;
    (void)mem;
    g->import_calls++;
    fb = ensure_framebuffer(g, g->bound_framebuffer);
    if (fb != NULL && attachment == 0x8CE0u) { /* GL_COLOR_ATTACHMENT0 */
        QsGlTexture *t = find_texture(g, texture);
        fb->color_texture = texture;
        if (t != NULL) {
            fb->width = t->width;
            fb->height = t->height;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int gles_framebuffer_renderbuffer(void *user, QsCpu *cpu,
                                         QsGuestMemory *mem) {
    QsGles *g = (QsGles *)user;
    uint32_t attachment = cpu->r[1];
    uint32_t rb_name = cpu->r[3];
    QsGlFramebuffer *fb;
    QsGlRenderbuffer *rb;
    (void)mem;
    g->import_calls++;
    fb = ensure_framebuffer(g, g->bound_framebuffer);
    if (fb == NULL) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (attachment == 0x8CE0u) { /* GL_COLOR_ATTACHMENT0 */
        fb->color_rb = rb_name;
    } else if (attachment == 0x8D00u) { /* GL_DEPTH_ATTACHMENT */
        fb->depth_rb = rb_name;
    }
    rb = find_renderbuffer(g, rb_name);
    if (rb != NULL && rb->width != 0u && rb->height != 0u) {
        fb->width = rb->width;
        fb->height = rb->height;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ------------------------------------------------------------------ */
/* Import table                                                        */
/* ------------------------------------------------------------------ */

typedef struct QsGlesImport {
    const char *name;
    QsImportFn fn;
} QsGlesImport;

static const QsGlesImport k_gles_imports[] = {
    {"_glActiveTexture", gles_active_texture},
    {"_glAttachShader", gles_attach_shader},
    {"_glBeginQueryEXT", gles_noop},
    {"_glBindBuffer", gles_bind_buffer},
    {"_glBindFramebuffer", gles_bind_framebuffer},
    {"_glBindFramebufferOES", gles_bind_framebuffer},
    {"_glBindRenderbuffer", gles_bind_renderbuffer},
    {"_glBindRenderbufferOES", gles_bind_renderbuffer},
    {"_glBindTexture", gles_bind_texture},
    {"_glBlendColor", gles_noop},
    {"_glBlendEquation", gles_noop},
    {"_glBlendFunc", gles_blend_func},
    {"_glBlitFramebuffer", gles_noop},
    {"_glBufferData", gles_buffer_data},
    {"_glBufferSubData", gles_buffer_sub_data},
    {"_glCheckFramebufferStatus", gles_check_framebuffer_status},
    {"_glCheckFramebufferStatusOES", gles_check_framebuffer_status},
    {"_glClear", gles_clear},
    {"_glClearColor", gles_clear_color},
    {"_glClearDepthf", gles_clear_depthf},
    {"_glClearStencil", gles_clear_stencil},
    {"_glClientWaitSyncAPPLE", gles_client_wait_sync},
    {"_glColorMask", gles_noop},
    {"_glCompileShader", gles_compile_shader},
    {"_glCompressedTexImage2D", gles_compressed_tex_image_2d},
    {"_glCompressedTexSubImage2D", gles_compressed_tex_sub_image_2d},
    {"_glCopyTexSubImage2D", gles_noop},
    {"_glCreateProgram", gles_create_program},
    {"_glCreateShader", gles_create_shader},
    {"_glCullFace", gles_cull_face},
    {"_glDeleteBuffers", gles_delete_buffers},
    {"_glDeleteFramebuffers", gles_delete_framebuffers},
    {"_glDeleteFramebuffersOES", gles_delete_framebuffers},
    {"_glDeleteProgram", gles_delete_program},
    {"_glDeleteQueriesEXT", gles_noop},
    {"_glDeleteRenderbuffers", gles_delete_renderbuffers},
    {"_glDeleteRenderbuffersOES", gles_delete_renderbuffers},
    {"_glDeleteShader", gles_delete_shader},
    {"_glDeleteSyncAPPLE", gles_noop},
    {"_glDeleteTextures", gles_delete_textures},
    {"_glDepthFunc", gles_depth_func},
    {"_glDepthMask", gles_depth_mask},
    {"_glDepthRangef", gles_noop},
    {"_glDisable", gles_disable},
    {"_glDisableVertexAttribArray", gles_disable_attrib},
    {"_glDiscardFramebufferEXT", gles_noop},
    {"_glDrawArrays", gles_draw_arrays},
    {"_glDrawElements", gles_draw_elements},
    {"_glEnable", gles_enable},
    {"_glEnableVertexAttribArray", gles_enable_attrib},
    {"_glEndQueryEXT", gles_noop},
    {"_glFenceSyncAPPLE", gles_fence_sync},
    {"_glFinish", gles_noop},
    {"_glFlush", gles_noop},
    {"_glFramebufferRenderbuffer", gles_framebuffer_renderbuffer},
    {"_glFramebufferRenderbufferOES", gles_framebuffer_renderbuffer},
    {"_glFramebufferTexture2D", gles_framebuffer_texture_2d},
    {"_glFrontFace", gles_front_face},
    {"_glGenBuffers", gles_gen_buffers},
    {"_glGenFramebuffers", gles_gen_framebuffers},
    {"_glGenFramebuffersOES", gles_gen_framebuffers},
    {"_glGenQueriesEXT", gles_gen_queries},
    {"_glGenRenderbuffers", gles_gen_renderbuffers},
    {"_glGenRenderbuffersOES", gles_gen_renderbuffers},
    {"_glGenTextures", gles_gen_textures},
    {"_glGenerateMipmap", gles_noop},
    {"_glGetActiveAttrib", gles_get_active_attrib},
    {"_glGetActiveUniform", gles_get_active_uniform},
    {"_glGetAttribLocation", gles_get_attrib_location},
    {"_glGetError", gles_get_error},
    {"_glGetFloatv", gles_get_floatv},
    {"_glGetIntegerv", gles_get_integerv},
    {"_glGetProgramInfoLog", gles_get_program_info_log},
    {"_glGetProgramiv", gles_get_program_iv},
    {"_glGetQueryObjectuivEXT", gles_get_query_object},
    {"_glGetRenderbufferParameterivOES", gles_get_renderbuffer_parameter_iv},
    {"_glGetShaderInfoLog", gles_get_shader_info_log},
    {"_glGetShaderSource", gles_get_shader_source},
    {"_glGetShaderiv", gles_get_shader_iv},
    {"_glGetString", gles_get_string},
    {"_glGetUniformLocation", gles_get_uniform_location},
    {"_glInvalidateFramebuffer", gles_noop},
    {"_glLineWidth", gles_noop},
    {"_glLinkProgram", gles_link_program},
    {"_glMapBufferOES", gles_map_buffer},
    {"_glMapBufferRangeEXT", gles_map_buffer_range},
    {"_glPixelStorei", gles_noop},
    {"_glPolygonOffset", gles_noop},
    {"_glReadPixels", gles_read_pixels},
    {"_glRenderbufferStorage", gles_renderbuffer_storage},
    {"_glRenderbufferStorageMultisample", gles_renderbuffer_storage_multisample},
    {"_glRenderbufferStorageMultisampleAPPLE",
     gles_renderbuffer_storage_multisample},
    {"_glRenderbufferStorageOES", gles_renderbuffer_storage},
    {"_glResolveMultisampleFramebufferAPPLE", gles_noop},
    {"_glSampleCoverage", gles_noop},
    {"_glScissor", gles_scissor},
    {"_glShaderSource", gles_shader_source},
    {"_glStencilFunc", gles_noop},
    {"_glStencilMask", gles_noop},
    {"_glStencilOp", gles_noop},
    {"_glTexImage2D", gles_tex_image_2d},
    {"_glTexParameterf", gles_noop},
    {"_glTexParameteri", gles_noop},
    {"_glTexStorage2DEXT", gles_tex_storage_2d},
    {"_glTexSubImage2D", gles_tex_sub_image_2d},
    {"_glUniform1f", gles_uniform1f},
    {"_glUniform1fv", gles_uniform1fv},
    {"_glUniform1i", gles_uniform1i},
    {"_glUniform1iv", gles_uniform1iv},
    {"_glUniform2fv", gles_uniform2fv},
    {"_glUniform2iv", gles_uniform2iv},
    {"_glUniform3fv", gles_uniform3fv},
    {"_glUniform3iv", gles_uniform3iv},
    {"_glUniform4fv", gles_uniform4fv},
    {"_glUniform4iv", gles_uniform4iv},
    {"_glUniformMatrix2fv", gles_uniform_matrix2fv},
    {"_glUniformMatrix3fv", gles_uniform_matrix3fv},
    {"_glUniformMatrix4fv", gles_uniform_matrix4fv},
    {"_glUnmapBufferOES", gles_unmap_buffer},
    {"_glUseProgram", gles_use_program},
    {"_glVertexAttrib4f", gles_vertex_attrib_4f},
    {"_glVertexAttribPointer", gles_vertex_attrib_pointer},
    {"_glViewport", gles_viewport},
};

int qs_gles_register_imports(QsImportBridge *b, QsGles *g) {
    uint32_t i;
    if (b == NULL || g == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < (uint32_t)(sizeof k_gles_imports /
                                sizeof k_gles_imports[0]); i++) {
        int rc = qs_import_register(b, k_gles_imports[i].name,
                                    k_gles_imports[i].fn, g);
        if (rc != QS_OK) {
            return rc;
        }
    }
    return QS_OK;
}
