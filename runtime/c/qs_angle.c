/* Quarkstar optional ANGLE/EGL backend abstraction (C runtime). Original code. */
#include "qs_angle.h"

#include "qs_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

typedef void *EglDisplay;
typedef void *EglConfig;
typedef void *EglSurface;
typedef void *EglContext;

typedef struct EglApi {
    EglDisplay (*get_display)(void *native);
    unsigned int (*initialize)(EglDisplay dpy, int *major, int *minor);
    unsigned int (*choose_config)(EglDisplay dpy, const int *attribs,
                                  EglConfig *configs, int config_size,
                                  int *num_config);
    EglSurface (*create_pbuffer_surface)(EglDisplay dpy, EglConfig config,
                                         const int *attribs);
    EglSurface (*create_window_surface)(EglDisplay dpy, EglConfig config,
                                        void *native_window,
                                        const int *attribs);
    EglContext (*create_context)(EglDisplay dpy, EglConfig config,
                                 EglContext share, const int *attribs);
    unsigned int (*make_current)(EglDisplay dpy, EglSurface draw,
                                 EglSurface read, EglContext ctx);
    unsigned int (*swap_buffers)(EglDisplay dpy, EglSurface surface);
    unsigned int (*destroy_context)(EglDisplay dpy, EglContext ctx);
    unsigned int (*destroy_surface)(EglDisplay dpy, EglSurface surface);
    unsigned int (*terminate)(EglDisplay dpy);
    unsigned int (*bind_api)(unsigned int api);
    void *(*get_proc)(const char *name);
    EglDisplay (*get_platform_display_ext)(unsigned int platform,
                                           void *native_display,
                                           const int *attribs);
} EglApi;

typedef struct DynEgl {
    void *lib;
    EglApi api;
    EglDisplay display;
    EglSurface surface;
    EglContext context;
} DynEgl;

#define EGL_OPENGL_ES_API 0x30A0
#define EGL_SURFACE_TYPE 0x3033
#define EGL_PBUFFER_BIT 0x0001
#define EGL_WINDOW_BIT 0x0004
#define EGL_PLATFORM_ANGLE_ANGLE 0x3202
#define EGL_PLATFORM_ANGLE_TYPE_ANGLE 0x3203
#define EGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE 0x3207
#define EGL_PLATFORM_ANGLE_DEVICE_TYPE_ANGLE 0x3209
#define EGL_PLATFORM_ANGLE_DEVICE_TYPE_HARDWARE_ANGLE 0x320A
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_OPENGL_ES2_BIT 0x0004
#define EGL_RED_SIZE 0x3024
#define EGL_GREEN_SIZE 0x3023
#define EGL_BLUE_SIZE 0x3022
#define EGL_ALPHA_SIZE 0x3021
#define EGL_DEPTH_SIZE 0x3025
#define EGL_NONE 0x3038
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056
#define EGL_CONTEXT_CLIENT_VERSION 0x3098

static int load_sym(void *lib, const char *name, void *dst, size_t dst_size) {
    void *sym = NULL;
    if (dst == NULL || dst_size == 0u) {
        return -1;
    }
#if defined(_WIN32)
    sym = (void *)GetProcAddress((HMODULE)lib, name);
#else
    sym = dlsym(lib, name);
#endif
    if (sym == NULL) {
        return -1;
    }
    memset(dst, 0, dst_size);
    memcpy(dst, &sym, dst_size < sizeof sym ? dst_size : sizeof sym);
    return 0;
}

static void *open_angle_library(void) {
    const char *env = getenv("QS_ANGLE_LIBRARY");
    static const char *candidates[] = {
#if defined(_WIN32)
        "libEGL.dll", "EGL.dll",
#elif defined(__APPLE__)
        "libEGL.dylib", "/opt/homebrew/lib/libEGL.dylib",
        "/usr/local/lib/libEGL.dylib",
#else
        "libEGL.so.1", "libEGL.so",
#endif
    };
    size_t i;
    if (env != NULL && env[0] != '\0') {
#if defined(_WIN32)
        return (void *)LoadLibraryA(env);
#else
        return dlopen(env, RTLD_NOW | RTLD_LOCAL);
#endif
    }
    for (i = 0u; i < sizeof candidates / sizeof candidates[0]; i++) {
#if defined(_WIN32)
        void *lib = (void *)LoadLibraryA(candidates[i]);
#else
        void *lib = dlopen(candidates[i], RTLD_NOW | RTLD_LOCAL);
#endif
        if (lib != NULL) {
            return lib;
        }
    }
    return NULL;
}

static void close_angle_library(void *lib) {
    if (lib == NULL) {
        return;
    }
#if defined(_WIN32)
    (void)FreeLibrary((HMODULE)lib);
#else
    (void)dlclose(lib);
#endif
}

static int load_egl_api(DynEgl *d) {
    EglApi *a = &d->api;
#define LOAD_EGL(field, name)                                               \
    do {                                                                    \
        if (load_sym(d->lib, name, &a->field, sizeof a->field) != 0) {      \
            return QS_ERR_NOT_FOUND;                                        \
        }                                                                   \
    } while (0)
    LOAD_EGL(get_display, "eglGetDisplay");
    LOAD_EGL(initialize, "eglInitialize");
    LOAD_EGL(choose_config, "eglChooseConfig");
    LOAD_EGL(create_pbuffer_surface, "eglCreatePbufferSurface");
    (void)load_sym(d->lib, "eglCreateWindowSurface",
                   &a->create_window_surface, sizeof a->create_window_surface);
    (void)load_sym(d->lib, "eglGetPlatformDisplayEXT",
                   &a->get_platform_display_ext,
                   sizeof a->get_platform_display_ext);
    LOAD_EGL(create_context, "eglCreateContext");
    LOAD_EGL(make_current, "eglMakeCurrent");
    LOAD_EGL(swap_buffers, "eglSwapBuffers");
    LOAD_EGL(destroy_context, "eglDestroyContext");
    LOAD_EGL(destroy_surface, "eglDestroySurface");
    LOAD_EGL(terminate, "eglTerminate");
    LOAD_EGL(bind_api, "eglBindAPI");
    LOAD_EGL(get_proc, "eglGetProcAddress");
#undef LOAD_EGL
    return QS_OK;
}

static void dyn_cleanup(DynEgl *d) {
    if (d == NULL) {
        return;
    }
    if (d->display != NULL) {
        if (d->context != NULL && d->api.destroy_context != NULL) {
            (void)d->api.destroy_context(d->display, d->context);
        }
        if (d->surface != NULL && d->api.destroy_surface != NULL) {
            (void)d->api.destroy_surface(d->display, d->surface);
        }
        if (d->api.terminate != NULL) {
            (void)d->api.terminate(d->display);
        }
    }
    close_angle_library(d->lib);
    d->lib = NULL;
    free(d);
}

static int dyn_start(QsAngle *a, uint32_t width, uint32_t height,
                     void *native_window) {
    DynEgl *d;
    int major = 0, minor = 0, num_configs = 0;
    int surface_type = EGL_PBUFFER_BIT |
                       (native_window != NULL ? EGL_WINDOW_BIT : 0);
    int config_attribs[] = {
        EGL_SURFACE_TYPE, surface_type,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 16,
        EGL_NONE,
    };
    int pbuffer_attribs[] = {
        EGL_WIDTH, (int)width,
        EGL_HEIGHT, (int)height,
        EGL_NONE,
    };
    int context_attribs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 2,
        EGL_NONE,
    };
    EglConfig configs[1];
    d = (DynEgl *)calloc(1u, sizeof *d);
    if (d == NULL) {
        return QS_ERR_NOMEM;
    }
    d->lib = open_angle_library();
    if (d->lib == NULL) {
        snprintf(a->error, sizeof a->error,
                 "ANGLE libEGL not found (set QS_ANGLE_LIBRARY)");
        free(d);
        return QS_ERR_NOT_FOUND;
    }
    if (load_egl_api(d) != QS_OK) {
        snprintf(a->error, sizeof a->error,
                 "ANGLE libEGL is missing required EGL symbols");
        dyn_cleanup(d);
        return QS_ERR_NOT_FOUND;
    }
    /* Prefer the ANGLE D3D11 hardware platform display; fall back to the
     * default EGL display when the platform extension is unavailable. */
    if (d->api.get_platform_display_ext != NULL) {
        int plat_attribs[] = {
            EGL_PLATFORM_ANGLE_TYPE_ANGLE,
            EGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE,
            EGL_PLATFORM_ANGLE_DEVICE_TYPE_ANGLE,
            EGL_PLATFORM_ANGLE_DEVICE_TYPE_HARDWARE_ANGLE,
            EGL_NONE,
        };
        d->display = d->api.get_platform_display_ext(
            EGL_PLATFORM_ANGLE_ANGLE, NULL, plat_attribs);
        if (d->display != NULL &&
            !d->api.initialize(d->display, &major, &minor)) {
            d->display = NULL;
        }
    }
    if (d->display == NULL) {
        d->display = d->api.get_display(NULL);
        if (d->display == NULL ||
            !d->api.initialize(d->display, &major, &minor)) {
            snprintf(a->error, sizeof a->error,
                     "ANGLE eglInitialize failed (EGL display unavailable)");
            dyn_cleanup(d);
            return QS_ERR_UNSUPPORTED;
        }
    }
    (void)d->api.bind_api(EGL_OPENGL_ES_API);
    if (!d->api.choose_config(d->display, config_attribs, configs, 1,
                              &num_configs) ||
        num_configs < 1) {
        snprintf(a->error, sizeof a->error,
                 "ANGLE eglChooseConfig found no ES2 RGB8888+DS16 config");
        dyn_cleanup(d);
        return QS_ERR_UNSUPPORTED;
    }
    if (native_window != NULL) {
        int win_attribs[] = {EGL_NONE};
        if (d->api.create_window_surface == NULL) {
            snprintf(a->error, sizeof a->error,
                     "ANGLE libEGL has no eglCreateWindowSurface");
            dyn_cleanup(d);
            return QS_ERR_NOT_FOUND;
        }
        d->surface = d->api.create_window_surface(d->display, configs[0],
                                                  native_window, win_attribs);
        if (d->surface == NULL) {
            snprintf(a->error, sizeof a->error,
                     "ANGLE eglCreateWindowSurface failed");
            dyn_cleanup(d);
            return QS_ERR_UNSUPPORTED;
        }
    } else {
        d->surface = d->api.create_pbuffer_surface(d->display, configs[0],
                                                   pbuffer_attribs);
        if (d->surface == NULL) {
            snprintf(a->error, sizeof a->error,
                     "ANGLE eglCreatePbufferSurface failed");
            dyn_cleanup(d);
            return QS_ERR_UNSUPPORTED;
        }
    }
    d->context = d->api.create_context(d->display, configs[0], NULL,
                                       context_attribs);
    if (d->context == NULL) {
        snprintf(a->error, sizeof a->error,
                 "ANGLE eglCreateContext failed");
        dyn_cleanup(d);
        return QS_ERR_UNSUPPORTED;
    }
    if (!d->api.make_current(d->display, d->surface, d->surface,
                             d->context)) {
        snprintf(a->error, sizeof a->error,
                 "ANGLE eglMakeCurrent failed");
        dyn_cleanup(d);
        return QS_ERR_UNSUPPORTED;
    }
    a->dyn_state = d;
    a->active = 1;
    a->using_backend = 0;
    a->window_surface = native_window != NULL ? 1 : 0;
    a->backend = NULL;
    snprintf(a->backend_name, sizeof a->backend_name, "%s",
             native_window != NULL ? "angle-egl-window"
                                   : "angle-egl-pbuffer");
    a->error[0] = '\0';
    a->backend_init_calls++;
    return QS_OK;
}

void qs_angle_init(QsAngle *a, uint32_t width, uint32_t height) {
    if (a == NULL) {
        return;
    }
    memset(a, 0, sizeof *a);
    a->width = width != 0u ? width : 640u;
    a->height = height != 0u ? height : 360u;
    snprintf(a->backend_name, sizeof a->backend_name, "none");
    a->initialized = 1;
}

int qs_angle_start(QsAngle *a, const QsAngleBackend *backend,
                   const char *name) {
    int st;
    if (a == NULL || !a->initialized || backend == NULL ||
        backend->init == NULL) {
        return QS_ERR_ARG;
    }
    if (a->active) {
        qs_angle_shutdown(a);
    }
    st = backend->init(backend->user, a->width, a->height,
                       name != NULL ? name : "Quarkstar");
    if (st != QS_OK) {
        a->active = 0;
        a->using_backend = 0;
        a->backend = NULL;
        snprintf(a->backend_name, sizeof a->backend_name, "none");
        snprintf(a->error, sizeof a->error,
                 "ANGLE backend init failed (%d), software fallback active",
                 st);
        a->fallback_count++;
        return st;
    }
    a->backend = backend;
    a->using_backend = 1;
    a->window_surface = 0;
    a->active = 1;
    snprintf(a->backend_name, sizeof a->backend_name, "%s",
             name != NULL && name[0] != '\0' ? name : "custom");
    a->error[0] = '\0';
    a->backend_init_calls++;
    return QS_OK;
}

int qs_angle_try_dynamic(QsAngle *a, uint32_t width, uint32_t height,
                         const char *title) {
    return qs_angle_try_dynamic_window(a, width, height, title, NULL);
}

int qs_angle_try_dynamic_window(QsAngle *a, uint32_t width, uint32_t height,
                                const char *title, void *native_window) {
    int st;
    (void)title;
    if (a == NULL || !a->initialized) {
        return QS_ERR_ARG;
    }
    if (a->active) {
        qs_angle_shutdown(a);
    }
    if (width != 0u && height != 0u) {
        a->width = width;
        a->height = height;
    }
    st = dyn_start(a, a->width, a->height, native_window);
    if (st != QS_OK) {
        if (a->error[0] == '\0') {
            snprintf(a->error, sizeof a->error,
                     "ANGLE dynamic init failed (%d), software fallback active",
                     st);
        }
        a->window_surface = 0;
        a->fallback_count++;
        return st;
    }
    return QS_OK;
}

void qs_angle_shutdown(QsAngle *a) {
    if (a == NULL) {
        return;
    }
    if (a->using_backend && a->backend != NULL) {
        if (a->backend->shutdown != NULL) {
            a->backend->shutdown(a->backend->user);
        }
        a->backend_shutdown_calls++;
    }
    if (a->dyn_state != NULL) {
        DynEgl *d = (DynEgl *)a->dyn_state;
        dyn_cleanup(d);
        a->dyn_state = NULL;
        a->backend_shutdown_calls++;
    }
    a->active = 0;
    a->using_backend = 0;
    a->window_surface = 0;
    a->backend = NULL;
    snprintf(a->backend_name, sizeof a->backend_name, "none");
}

void qs_angle_destroy(QsAngle *a) {
    if (a == NULL) {
        return;
    }
    qs_angle_shutdown(a);
    memset(a, 0, sizeof *a);
}

int qs_angle_make_current(QsAngle *a) {
    int st;
    if (a == NULL || !a->active) {
        return QS_ERR_NOT_FOUND;
    }
    if (a->using_backend && a->backend != NULL) {
        if (a->backend->make_current != NULL) {
            st = a->backend->make_current(a->backend->user);
            if (st != QS_OK) {
                a->swap_failures++;
                return st;
            }
        }
    } else if (a->dyn_state != NULL) {
        DynEgl *d = (DynEgl *)a->dyn_state;
        if (!d->api.make_current(d->display, d->surface, d->surface,
                                 d->context)) {
            snprintf(a->error, sizeof a->error, "ANGLE eglMakeCurrent failed");
            a->swap_failures++;
            return QS_ERR_UNSUPPORTED;
        }
    }
    a->make_current_calls++;
    return QS_OK;
}

int qs_angle_swap(QsAngle *a) {
    int st = QS_OK;
    if (a == NULL || !a->active) {
        return QS_ERR_NOT_FOUND;
    }
    if (a->using_backend && a->backend != NULL) {
        if (a->backend->swap != NULL) {
            st = a->backend->swap(a->backend->user);
        }
    } else if (a->dyn_state != NULL) {
        DynEgl *d = (DynEgl *)a->dyn_state;
        if (!d->api.swap_buffers(d->display, d->surface)) {
            snprintf(a->error, sizeof a->error, "ANGLE eglSwapBuffers failed");
            st = QS_ERR_UNSUPPORTED;
        }
    }
    if (st != QS_OK) {
        a->swap_failures++;
        return st;
    }
    a->swap_calls++;
    return QS_OK;
}

int qs_angle_resize(QsAngle *a, uint32_t width, uint32_t height) {
    int st;
    if (a == NULL || !a->initialized || width == 0u || height == 0u) {
        return QS_ERR_ARG;
    }
    if (!a->active) {
        a->width = width;
        a->height = height;
        return QS_OK;
    }
    if (a->using_backend && a->backend != NULL) {
        if (a->backend->resize != NULL) {
            st = a->backend->resize(a->backend->user, width, height);
            if (st != QS_OK) {
                return st;
            }
        }
        a->width = width;
        a->height = height;
        a->resize_calls++;
        return QS_OK;
    }
    /* A headless EGL pbuffer is fixed at creation; callers can still resize
     * the software target without breaking the active context. */
    a->width = width;
    a->height = height;
    a->resize_calls++;
    return QS_OK;
}

void *qs_angle_get_proc(QsAngle *a, const char *name) {
    if (a == NULL || name == NULL || a->dyn_state == NULL) {
        return NULL;
    }
    {
        DynEgl *d = (DynEgl *)a->dyn_state;
        return d->api.get_proc(name);
    }
}
