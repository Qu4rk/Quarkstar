/* Quarkstar GLSL ES preflight (C runtime, Phase 6).
 * Original code; no game data. A small structural preflight of guest GLSL ES
 * 1.00 shader sources before they reach a host compiler: non-empty source,
 * valid shader type, a `void main(...)` entry point, balanced braces, parens
 * and brackets outside comments, terminated block comments and balanced
 * #if/#endif directives. The host ANGLE -> D3D11 shader compiler is still the
 * real validator; this layer catches malformed/empty sources early and feeds
 * guest glGetShaderInfoLog / glGetProgramInfoLog diagnostics (U-06).
 */
#ifndef QS_SHADER_H
#define QS_SHADER_H

#include <stdint.h>

#define QS_SHADER_LOG_MAX 160u
#define QS_SHADER_VERTEX 0x8B31u
#define QS_SHADER_FRAGMENT 0x8B30u
#define QS_SHADER_MAX_ATTACHED 8u

typedef struct QsShaderResult {
    int ok;
    char log[QS_SHADER_LOG_MAX];
    uint32_t log_len;
} QsShaderResult;

/* Preflight one shader source. `out->log` always holds a NUL-terminated
 * message (empty when ok). */
int qs_shader_preflight(uint32_t type, const uint8_t *src, uint32_t len,
                        QsShaderResult *out);
/* Link preflight for attached shaders: all must be ok and at least one vertex
 * (QS_SHADER_VERTEX) and one fragment (QS_SHADER_FRAGMENT) shader must be
 * present. Returns 1 when the link preflight passes, 0 on failure with a
 * NUL-terminated message in `log` and its length in `log_len`. */
int qs_shader_link_check(const QsShaderResult *shaders, const uint32_t *types,
                         uint32_t count, char *log, uint32_t log_cap,
                         uint32_t *log_len);

#endif
