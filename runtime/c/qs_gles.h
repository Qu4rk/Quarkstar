/* Quarkstar GLES 2.0 / EAGL state and capability shims (C runtime).
 * Original code; no game data. Lifter/runtime counterpart of the reference
 * runtime's runtime/gles.py: coherent capability strings, object naming,
 * shader/program metadata, buffer/texture/framebuffer, viewport/scissor state
 * and draw / texture-upload counters. The host ANGLE -> D3D11 rendering backend
 * replaces the rendering side in a later Phase 6 slice; this layer stays the
 * guest API surface and records observed texture formats (U-06).
 */
#ifndef QS_GLES_H
#define QS_GLES_H

#include <stdint.h>

#include "qs_exec.h"
#include "qs_gles_real.h"
#include "qs_glsl.h"
#include "qs_heap.h"
#include "qs_loader.h"
#include "qs_shader.h"
#include "qs_texture_cache.h"

struct QsSoftGles;
struct QsAngle;

#define QS_GLES_MAX_SHADERS 512u
#define QS_GLES_MAX_PROGRAMS 512u
#define QS_GLES_MAX_BUFFERS 512u
#define QS_GLES_MAX_TEXTURES 512u
#define QS_GLES_MAX_RENDERBUFFERS 128u
#define QS_GLES_MAX_FRAMEBUFFERS 128u
#define QS_GLES_MAX_FORMATS 16u
#define QS_GLES_MAX_STRINGS 8u
#define QS_GLES_MAX_ENABLED 64u
#define QS_GLES_MAX_ATTRIBS 16u
#define QS_GLES_MAX_TEX_UNITS 8u

typedef struct QsGlAttribState {
    int enabled;
    int size;
    uint32_t type;
    int normalized;
    uint32_t stride;
    uint32_t buffer; /* array buffer binding at glVertexAttribPointer time */
    uint32_t ptr;    /* guest VA (buffer == 0) or byte offset into buffer */
    float value[4]; /* generic value when the array is disabled */
    int has_value;
} QsGlAttribState;

typedef struct QsGlShader {
    int used;
    uint32_t name;
    uint32_t real_name;
    uint32_t type;
    uint8_t *source;
    uint32_t source_len;
    uint32_t source_cap;
    int compiled;
    int compile_ok;
    char log[QS_SHADER_LOG_MAX];
    uint32_t log_len;
} QsGlShader;

typedef struct QsGlProgram {
    int used;
    uint32_t name;
    uint32_t real_name;
    int linked;
    int link_ok;
    uint32_t attached[QS_SHADER_MAX_ATTACHED];
    uint32_t attached_count;
    char log[QS_SHADER_LOG_MAX];
    uint32_t log_len;
    QsGlslProgram *glsl; /* linked software-backend shader program */
    float *uniform_values; /* uniform_count * 16 floats */
} QsGlProgram;

typedef struct QsGlBuffer {
    int used;
    uint32_t name;
    uint32_t real_name;
    uint32_t size;
    uint32_t cap;
    uint8_t *data;
    uint32_t map_addr;   /* guest-heap copy while mapped, 0 when unmapped */
    uint32_t map_offset;
    uint32_t map_len;
    uint32_t map_target;
} QsGlBuffer;

typedef struct QsGlTexture {
    int used;
    uint32_t name;
    uint32_t real_name;
    uint32_t width;
    uint32_t height;
    uint32_t internal_format;
    uint32_t format;
    uint32_t type;
    uint32_t bytes;
    int compressed;
    uint8_t *rgba; /* decoded RGBA8888 image (compressed uploads), owned */
    uint32_t rgba_len;
    uint32_t wrap_s; /* GL_TEXTURE_WRAP_S (default GL_REPEAT) */
    uint32_t wrap_t; /* GL_TEXTURE_WRAP_T (default GL_REPEAT) */
    uint32_t min_filter; /* GL_TEXTURE_MIN_FILTER */
    uint32_t mag_filter; /* GL_TEXTURE_MAG_FILTER */
    uint32_t decoded_format;
} QsGlTexture;

typedef struct QsGlRenderbuffer {
    int used;
    uint32_t name;
    uint32_t real_name;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint8_t *color; /* software backing (RGBA8888), owned */
    uint32_t color_w;
    uint32_t color_h;
} QsGlRenderbuffer;

typedef struct QsGlFramebuffer {
    int used;
    uint32_t name;
    uint32_t real_name;
    uint32_t color_texture;
    uint32_t color_rb;
    uint32_t depth_rb;
    uint32_t width;
    uint32_t height;
    uint8_t *color; /* software backing (RGBA8888), owned */
    float *depth;   /* software depth (0..1), owned */
    uint32_t alloc_w;
    uint32_t alloc_h;
} QsGlFramebuffer;

typedef struct QsGles {
    QsGuestMemory *mem;
    QsHeap *heap;
    uint32_t next_shader;
    uint32_t next_program;
    uint32_t next_texture;
    uint32_t next_buffer;
    uint32_t next_framebuffer;
    uint32_t next_renderbuffer;
    uint32_t next_query;
    uint32_t next_sync;
    QsGlShader shaders[QS_GLES_MAX_SHADERS];
    QsGlProgram programs[QS_GLES_MAX_PROGRAMS];
    QsGlBuffer buffers[QS_GLES_MAX_BUFFERS];
    QsGlTexture textures[QS_GLES_MAX_TEXTURES];
    QsGlRenderbuffer renderbuffers[QS_GLES_MAX_RENDERBUFFERS];
    QsGlFramebuffer framebuffers[QS_GLES_MAX_FRAMEBUFFERS];
    uint32_t current_program;
    uint32_t bound_texture;
    uint32_t bound_array_buffer;
    uint32_t bound_element_buffer;
    uint32_t bound_framebuffer;
    uint32_t bound_renderbuffer;
    int32_t viewport[4];
    int32_t scissor[4];
    float clear_color[4];
    float clear_depth;
    uint32_t clear_stencil;
    uint32_t enabled[QS_GLES_MAX_ENABLED];
    uint32_t enabled_count;
    uint32_t string_pnames[QS_GLES_MAX_STRINGS];
    uint32_t string_addrs[QS_GLES_MAX_STRINGS];
    uint32_t string_count;
    uint32_t observed_formats[QS_GLES_MAX_FORMATS];
    uint32_t observed_format_count;
    uint32_t compressed_formats[QS_GLES_MAX_FORMATS];
    uint32_t compressed_format_count;
    uint32_t import_calls;
    uint32_t draw_calls;
    uint32_t draw_arrays_calls;
    uint32_t draw_elements_calls;
    uint32_t clear_calls;
    uint32_t shader_creates;
    uint32_t program_creates;
    uint32_t shader_sources;
    uint32_t program_links;
    uint32_t tex_image_calls;
    uint32_t tex_sub_image_calls;
    uint32_t compressed_tex_calls;
    uint32_t compressed_tex_sub_calls;
    uint32_t texture_binds;
    uint32_t buffer_data_calls;
    uint32_t buffer_sub_data_calls;
    uint32_t map_calls;
    uint32_t uniform_calls;
    uint32_t attrib_calls;
    uint32_t state_calls;
    uint32_t framebuffer_checks;
    uint32_t read_pixels_calls;
    uint32_t read_pixels_bytes;
    uint32_t shader_compiles;
    uint32_t shader_compile_failures;
    uint32_t program_link_checks;
    uint32_t program_link_failures;
    uint32_t tex_decode_attempts;
    uint32_t tex_decode_ok;
    uint32_t tex_decode_failures;
    uint32_t texture_cache_hits;
    uint32_t texture_cache_misses;
    uint32_t texture_cache_stores;
    QsTextureCache texture_cache;
    /* Software backend state (used when soft != NULL). */
    struct QsSoftGles *soft;
    QsGlAttribState attribs[QS_GLES_MAX_ATTRIBS];
    uint32_t active_texture;
    uint32_t bound_textures[QS_GLES_MAX_TEX_UNITS];
    uint32_t depth_func;
    int depth_mask;
    uint32_t blend_src;
    uint32_t blend_dst;
    uint32_t cull_face;
    uint32_t front_face;
    uint32_t present_calls;
    /* Real GPU backend (ANGLE/D3D11 via qs_angle_get_proc or injected API). */
    int real_active;
    QsGlesRealApi real;
    struct QsAngle *angle;
} QsGles;

void qs_gles_init(QsGles *g, QsGuestMemory *mem, QsHeap *heap);
void qs_gles_destroy(QsGles *g);
/* Internal helper also used by qs_softgles.c to find records. */
QsGlProgram *qs_gles_program_mut(QsGles *g, uint32_t name);
QsGlTexture *qs_gles_texture_mut(QsGles *g, uint32_t name);
QsGlFramebuffer *qs_gles_framebuffer_mut(QsGles *g, uint32_t name);
QsGlRenderbuffer *qs_gles_renderbuffer_mut(QsGles *g, uint32_t name);
/* Register the 123 callable GLES 2.0 import names on bridge b. */
int qs_gles_register_imports(QsImportBridge *b, QsGles *g);

/* Enable the software rendering backend (qs_softgles.c): allocates a default
 * RGBA8888/depth framebuffer of width x height and executes linked GLSL ES
 * shaders on the CPU. Without this call the shim stays headless/recording. */
int qs_gles_soft_init(QsGles *g, uint32_t width, uint32_t height);
int qs_gles_soft_resize(QsGles *g, uint32_t width, uint32_t height);
void qs_gles_soft_destroy(QsGles *g);
/* Present the default framebuffer (flush + flip counter). Returns QS_OK. */
int qs_gles_present(QsGles *g);
/* Read-only access to the default framebuffer, bottom-up RGBA8888 rows. */
const uint8_t *qs_gles_default_pixels(const QsGles *g, uint32_t *width,
                                      uint32_t *height);
uint32_t qs_gles_soft_draws(const QsGles *g);
uint32_t qs_gles_soft_fragments(const QsGles *g);
uint32_t qs_gles_soft_vertices(const QsGles *g);
uint32_t qs_gles_soft_presents(const QsGles *g);

/* Record accessors (read-only views for tests and host tools). */
const QsGlShader *qs_gles_find_shader(const QsGles *g, uint32_t name);
const QsGlProgram *qs_gles_find_program(const QsGles *g, uint32_t name);
const QsGlBuffer *qs_gles_find_buffer(const QsGles *g, uint32_t name);
const QsGlTexture *qs_gles_find_texture(const QsGles *g, uint32_t name);
const QsGlRenderbuffer *qs_gles_find_renderbuffer(const QsGles *g,
                                                  uint32_t name);
const QsGlFramebuffer *qs_gles_find_framebuffer(const QsGles *g,
                                                uint32_t name);
/* Host readback of a guest framebuffer (0 = default framebuffer) as
 * bottom-up RGBA8888 rows. Uses the active real GLES backend (bind + read
 * pixels, restoring the prior binding) or the software framebuffer backing
 * when no real backend is active. */
int qs_gles_readback_rgba(QsGles *g, uint32_t fbo_name, uint32_t x,
                          uint32_t y, uint32_t width, uint32_t height,
                          uint8_t *out, uint32_t out_size);
/* EAGL drawable backing: give the bound renderbuffer RGBA8 storage at the
 * drawable size (called from the EAGLContext renderbufferStorage:fromDrawable:
 * shim, which on iOS allocates storage for the bound renderbuffer). */
int qs_gles_drawable_storage(QsGles *g, uint32_t target, uint32_t width,
                             uint32_t height);

#endif
