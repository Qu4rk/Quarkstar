/* Quarkstar optional ANGLE/EGL graphics backend abstraction (C runtime).
 * Original code; no game data. Provides an injectable backend vtable for tests
 * and a dynamic EGL pbuffer loader for an installed ANGLE runtime
 * (QS_ANGLE_LIBRARY overrides the library path). When no backend is active the
 * host falls back to the software GLES rasterizer. No ANGLE library is required
 * at build time.
 */
#ifndef QS_ANGLE_H
#define QS_ANGLE_H

#include <stdint.h>

typedef struct QsAngleBackend {
    void *user;
    int (*init)(void *user, uint32_t width, uint32_t height,
                const char *title);
    void (*shutdown)(void *user);
    int (*make_current)(void *user);
    int (*swap)(void *user);
    int (*resize)(void *user, uint32_t width, uint32_t height);
} QsAngleBackend;

typedef struct QsAngle {
    int initialized;
    int active;
    int using_backend;
    int window_surface;
    uint32_t width;
    uint32_t height;
    const QsAngleBackend *backend;
    void *dyn_state;
    uint32_t backend_init_calls;
    uint32_t backend_shutdown_calls;
    uint32_t make_current_calls;
    uint32_t swap_calls;
    uint32_t resize_calls;
    uint32_t swap_failures;
    uint32_t fallback_count;
    char backend_name[32];
    char error[192];
} QsAngle;

void qs_angle_init(QsAngle *a, uint32_t width, uint32_t height);
void qs_angle_destroy(QsAngle *a);

/* Activate an injected backend. On failure the backend is not active,
 * fallback_count increments, and the status is returned. */
int qs_angle_start(QsAngle *a, const QsAngleBackend *backend,
                   const char *name);
/* Try to load libEGL dynamically and create a headless ES2 pbuffer context.
 * Returns QS_ERR_NOT_FOUND when no EGL library is installed and keeps the
 * software fallback usable. */
int qs_angle_try_dynamic(QsAngle *a, uint32_t width, uint32_t height,
                         const char *title);
/* Like qs_angle_try_dynamic, but uses eglCreateWindowSurface with the supplied
 * native window handle when it is non-NULL (a HWND on Windows). NULL keeps the
 * headless pbuffer path. */
int qs_angle_try_dynamic_window(QsAngle *a, uint32_t width, uint32_t height,
                                const char *title, void *native_window);
void qs_angle_shutdown(QsAngle *a);
int qs_angle_make_current(QsAngle *a);
int qs_angle_swap(QsAngle *a);
int qs_angle_resize(QsAngle *a, uint32_t width, uint32_t height);
void *qs_angle_get_proc(QsAngle *a, const char *name);

#endif
