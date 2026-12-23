/* Quarkstar GLSL ES 1.00 subset compiler/interpreter for the software GLES
 * backend (C runtime, Phase 6). Original code; no game data.
 *
 * This is a small, self-contained parser and evaluator for the shader subset
 * used by the software rasterizer: attribute/uniform/varying declarations,
 * void functions (including helper functions), vec/mat constructors, scalar
 * and vector arithmetic, swizzles, if/while/for, user calls, texture2D and the
 * common built-in math functions. It is not a general GLSL compiler; a shader
 * outside the subset fails to link with a diagnostic instead of being guessed.
 */
#ifndef QS_GLSL_H
#define QS_GLSL_H

#include <stdint.h>

#define QS_GLSL_LOG_MAX 192u

typedef struct QsGlslProgram QsGlslProgram;

typedef struct QsGlslExec {
    const float *uniform_values; /* uniform_count * 16 floats */
    const float *attrib_values;  /* attrib_count * 4 floats */
    float *varyings;             /* varying_count * 4 floats */
    int (*sample_texture)(void *ctx, int unit, float u, float v,
                          float out_rgba[4]);
    void *texture_ctx;
} QsGlslExec;

/* Compile and link vertex + fragment shader sources. Returns NULL on error and
 * writes a NUL-terminated diagnostic to log/log_len when those are non-NULL. */
QsGlslProgram *qs_glsl_link(const char *vs, uint32_t vs_len, const char *fs,
                            uint32_t fs_len, char *log, uint32_t log_cap,
                            uint32_t *log_len);
void qs_glsl_destroy(QsGlslProgram *p);

uint32_t qs_glsl_uniform_count(const QsGlslProgram *p);
const char *qs_glsl_uniform_name(const QsGlslProgram *p, uint32_t index);
int qs_glsl_uniform_index(const QsGlslProgram *p, const char *name);
int qs_glsl_uniform_type(const QsGlslProgram *p, uint32_t index);
uint32_t qs_glsl_active_uniform_count(const QsGlslProgram *p);
const char *qs_glsl_active_uniform_name(const QsGlslProgram *p,
                                        uint32_t index);
int qs_glsl_active_uniform_type(const QsGlslProgram *p, uint32_t index);
int qs_glsl_active_uniform_size(const QsGlslProgram *p, uint32_t index);

uint32_t qs_glsl_attrib_count(const QsGlslProgram *p);
const char *qs_glsl_attrib_name(const QsGlslProgram *p, uint32_t index);
int qs_glsl_attrib_index(const QsGlslProgram *p, const char *name);
int qs_glsl_attrib_type(const QsGlslProgram *p, uint32_t index);

uint32_t qs_glsl_varying_count(const QsGlslProgram *p);
const char *qs_glsl_varying_name(const QsGlslProgram *p, uint32_t index);
int qs_glsl_varying_components(const QsGlslProgram *p, uint32_t index);

/* Run the linked vertex shader. `pos_out` receives gl_Position (clip space).
 * Returns 0 on success, -1 on an evaluation error. */
int qs_glsl_run_vertex(const QsGlslProgram *p, const QsGlslExec *ex,
                       float pos_out[4]);
/* Run the linked fragment shader. `varyings` and `frag_coord` are inputs; the
 * result is written to rgba[0..3]. Returns 0 on success, 1 when the shader
 * executed `discard` (caller should drop the fragment), -1 on error. */
int qs_glsl_run_fragment(const QsGlslProgram *p, const QsGlslExec *ex,
                         const float *varyings, const float frag_coord[4],
                         float rgba[4]);

#endif
