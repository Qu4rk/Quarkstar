/* Quarkstar software GLES 2.0 backend declarations (C runtime, Phase 6).
 * Original code; no game data. Lifter/runtime counterpart of the headless
 * software rasterizer; public entry points are declared in qs_gles.h. */
#ifndef QS_SOFTGLES_H
#define QS_SOFTGLES_H

#include <stdint.h>

#include "qs_gles.h"

int qs_gles_soft_clear(QsGles *g, uint32_t mask);
int qs_gles_soft_draw_arrays(QsGles *g, uint32_t mode, int32_t first,
                             uint32_t count);
int qs_gles_soft_draw_elements(QsGles *g, uint32_t mode, uint32_t count,
                               uint32_t type, uint32_t indices);
int qs_gles_soft_read_pixels(QsGles *g, int32_t x, int32_t y, uint32_t w,
                             uint32_t h, uint8_t *out, uint32_t out_len);

#endif
