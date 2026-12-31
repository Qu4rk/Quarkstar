/* Quarkstar optional SDL2 host backend (C runtime, Phase 6).
 * Original code; no game data. Lifter/runtime counterpart of the host window,
 * input and audio device layers; SDK function pointers and event offsets are
 * resolved from the documented SDL2 2.0 ABI (probed against SDL2 headers:
 * SDL_Event is 56 bytes, keysym.sym at +20, mouse motion x/y/xrel/yrel at
 * +20/+24/+28/+32, button at +16/+17, window event/data at +12/+16/+20,
 * wheel x/y at +16/+20). No SDL headers are required to build this file. */
#include "qs_host_sdl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#define SDL_INIT_AUDIO 0x00000010u
#define SDL_INIT_VIDEO 0x00000020u
#define SDL_INIT_GAMECONTROLLER 0x00002000u
#define SDL_WINDOW_RESIZABLE 0x00000020u
#define SDL_PIXELFORMAT_RGBA32 0x16762004u
#define SDL_TEXTUREACCESS_STREAMING 1
#define SDL_AUDIO_S16SYS 0x8010u
#define SDL_FLIP_NONE 0

#define SDL_EVENT_QUIT 0x100u
#define SDL_EVENT_WINDOW 0x200u
#define SDL_EVENT_KEYDOWN 0x300u
#define SDL_EVENT_KEYUP 0x301u
#define SDL_EVENT_MOUSEMOTION 0x400u
#define SDL_EVENT_MOUSEBUTTONDOWN 0x401u
#define SDL_EVENT_MOUSEBUTTONUP 0x402u
#define SDL_EVENT_MOUSEWHEEL 0x403u

#define SDL_WINDOWEVENT_RESIZED 5
#define SDL_WINDOWEVENT_SIZE_CHANGED 6
#define SDL_WINDOWEVENT_FOCUS_GAINED 12
#define SDL_WINDOWEVENT_FOCUS_LOST 13
#define SDL_WINDOWEVENT_CLOSE 14

#define SDL_KEY_ESCAPE 27u
#define SDL_KEY_TAB 9u
#define SDL_KEY_RETURN 13u
#define SDL_KEY_SPACE 32u
#define SDL_KEY_BACKSPACE 8u
#define SDL_KEY_LSHIFT 1073742049u
#define SDL_KEY_LCTRL 1073742048u
#define SDL_KEY_LALT 1073742050u
#define SDL_KEY_UP 1073741906u
#define SDL_KEY_DOWN 1073741905u
#define SDL_KEY_LEFT 1073741904u
#define SDL_KEY_RIGHT 1073741903u

#define SDL_MAX_AUDIO_FRAMES 1024u

typedef struct SdlApi {
    int (*init)(uint32_t flags);
    void (*quit)(void);
    const char *(*get_error)(void);
    void *(*create_window)(const char *title, int x, int y, int w, int h,
                            uint32_t flags);
    void (*destroy_window)(void *window);
    void (*set_window_title)(void *window, const char *title);
    void *(*create_renderer)(void *window, int index, uint32_t flags);
    void (*destroy_renderer)(void *renderer);
    void *(*create_texture)(void *renderer, uint32_t format, int access,
                            int w, int h);
    void (*destroy_texture)(void *texture);
    int (*update_texture)(void *texture, const void *rect, const void *pixels,
                          int pitch);
    int (*render_clear)(void *renderer);
    int (*render_copy)(void *renderer, void *texture, const void *srcrect,
                       const void *dstrect);
    void (*render_present)(void *renderer);
    int (*poll_event)(void *event);
    void (*get_window_size)(void *window, int *w, int *h);
    uint32_t (*open_audio_device)(const char *name, int iscapture,
                                  const void *want, void *have,
                                  uint32_t allowed_changes);
    void (*close_audio_device)(uint32_t dev);
    void (*pause_audio_device)(uint32_t dev, int pause_on);
    int (*queue_audio)(uint32_t dev, const void *data, uint32_t len);
    uint32_t (*get_queued_audio_size)(uint32_t dev);
    void *(*controller_open)(int index);
    void (*controller_close)(void *controller);
    int (*controller_get_attached)(void *controller);
    int16_t (*controller_get_axis)(void *controller, int axis);
    uint8_t (*controller_get_button)(void *controller, int button);
    void (*controller_update)(void);
    int (*push_event)(void *event);
} SdlApi;

typedef struct SdlEvent {
    uint8_t raw[56];
} SdlEvent;

typedef struct QsHostSdl {
    SdlApi api;
    int api_loaded;
    void *lib;
    void *window;
    void *renderer;
    void *texture;
    void *controller;
    uint32_t width;
    uint32_t height;
    uint32_t window_w;
    uint32_t window_h;
    uint8_t *scratch;
    uint32_t scratch_len;
    SdlEvent event;
    uint32_t audio_dev;
    int audio_active;
    int audio_enabled;
    uint32_t audio_frames;
    int16_t *pcm;
    uint32_t event_count;
    uint32_t present_count;
    int quit;
    int focused;
    int pointer_down;
    float pointer_last_x;
    float pointer_last_y;
    int stick_active;
    float stick_x;
    float stick_y;
    int look_active;
    int look_idle;
    float look_x;
    float look_y;
    int pause_tap_pending;
    float pause_tap_x;
    float pause_tap_y;
    int action_active;
    float action_x;
    float action_y;
    char error[192];
} QsHostSdl;

static void sdl_error(QsHostSdl *s, const char *msg) {
    const char *e = NULL;
    if (s == NULL) {
        return;
    }
    if (s->api.get_error != NULL) {
        e = s->api.get_error();
    }
    snprintf(s->error, sizeof s->error, "%s%s%s", msg, e != NULL ? ": " : "",
             e != NULL ? e : "");
}

static uint32_t ev_u32(const SdlEvent *e, uint32_t off) {
    uint32_t v = 0u;
    if (off + 4u <= sizeof e->raw) {
        memcpy(&v, e->raw + off, 4u);
    }
    return v;
}

static int32_t ev_i32(const SdlEvent *e, uint32_t off) {
    int32_t v = 0;
    if (off + 4u <= sizeof e->raw) {
        memcpy(&v, e->raw + off, 4u);
    }
    return v;
}

static void ev_put32(SdlEvent *e, uint32_t off, uint32_t v) {
    if (off + 4u <= sizeof e->raw) {
        memcpy(e->raw + off, &v, 4u);
    }
}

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

static void *sdl_open_library(void) {
    const char *env = getenv("QS_SDL2_LIBRARY");
    static const char *candidates[] = {
#if defined(_WIN32)
        "SDL2.dll",
#elif defined(__APPLE__)
        "libSDL2-2.0.0.dylib", "libSDL2.dylib",
        "/opt/homebrew/lib/libSDL2-2.0.0.dylib",
        "/opt/homebrew/lib/libSDL2.dylib",
        "/usr/local/lib/libSDL2-2.0.0.dylib",
        "/usr/local/lib/libSDL2.dylib",
#else
        "libSDL2-2.0.so.0", "libSDL2.so", "libSDL2-2.0.so",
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
        if (lib != NULL) {
            return lib;
        }
#else
        void *lib = dlopen(candidates[i], RTLD_NOW | RTLD_LOCAL);
        if (lib != NULL) {
            return lib;
        }
#endif
    }
    return NULL;
}

static void sdl_close_library(void *lib) {
    if (lib == NULL) {
        return;
    }
#if defined(_WIN32)
    (void)FreeLibrary((HMODULE)lib);
#else
    (void)dlclose(lib);
#endif
}

static int sdl_load_api(QsHostSdl *s) {
    void *lib = sdl_open_library();
    SdlApi *a = &s->api;
    if (lib == NULL) {
        snprintf(s->error, sizeof s->error,
                 "SDL2 library not found (set QS_SDL2_LIBRARY)");
        return QS_ERR_NOT_FOUND;
    }
    memset(a, 0, sizeof *a);
#define LOAD_FN(field, name)                                                \
    do {                                                                    \
        if (load_sym(lib, name, &a->field, sizeof a->field) != 0) {         \
            snprintf(s->error, sizeof s->error, "SDL2 missing symbol %s",   \
                     name);                                                 \
            sdl_close_library(lib);                                         \
            return QS_ERR_NOT_FOUND;                                        \
        }                                                                   \
    } while (0)
    LOAD_FN(init, "SDL_Init");
    LOAD_FN(quit, "SDL_Quit");
    LOAD_FN(get_error, "SDL_GetError");
    LOAD_FN(create_window, "SDL_CreateWindow");
    LOAD_FN(destroy_window, "SDL_DestroyWindow");
    LOAD_FN(set_window_title, "SDL_SetWindowTitle");
    LOAD_FN(create_renderer, "SDL_CreateRenderer");
    LOAD_FN(destroy_renderer, "SDL_DestroyRenderer");
    LOAD_FN(create_texture, "SDL_CreateTexture");
    LOAD_FN(destroy_texture, "SDL_DestroyTexture");
    LOAD_FN(update_texture, "SDL_UpdateTexture");
    LOAD_FN(render_clear, "SDL_RenderClear");
    LOAD_FN(render_copy, "SDL_RenderCopy");
    LOAD_FN(render_present, "SDL_RenderPresent");
    LOAD_FN(poll_event, "SDL_PollEvent");
    LOAD_FN(get_window_size, "SDL_GetWindowSize");
    LOAD_FN(open_audio_device, "SDL_OpenAudioDevice");
    LOAD_FN(close_audio_device, "SDL_CloseAudioDevice");
    LOAD_FN(pause_audio_device, "SDL_PauseAudioDevice");
    LOAD_FN(queue_audio, "SDL_QueueAudio");
    LOAD_FN(get_queued_audio_size, "SDL_GetQueuedAudioSize");
    /* Gamepad API is optional (older SDL builds may omit it). */
    (void)load_sym(lib, "SDL_GameControllerOpen", &a->controller_open,
                   sizeof a->controller_open);
    (void)load_sym(lib, "SDL_GameControllerClose", &a->controller_close,
                   sizeof a->controller_close);
    (void)load_sym(lib, "SDL_GameControllerGetAttached",
                   &a->controller_get_attached,
                   sizeof a->controller_get_attached);
    (void)load_sym(lib, "SDL_GameControllerGetAxis", &a->controller_get_axis,
                   sizeof a->controller_get_axis);
    (void)load_sym(lib, "SDL_GameControllerGetButton",
                   &a->controller_get_button, sizeof a->controller_get_button);
    (void)load_sym(lib, "SDL_GameControllerUpdate", &a->controller_update,
                   sizeof a->controller_update);
    (void)load_sym(lib, "SDL_PushEvent", &a->push_event,
                   sizeof a->push_event);
#undef LOAD_FN
    s->lib = lib;
    s->api_loaded = 1;
    return QS_OK;
}

int qs_host_sdl_available(void) {
    QsHostSdl tmp;
    memset(&tmp, 0, sizeof tmp);
    if (sdl_load_api(&tmp) != QS_OK) {
        return 0;
    }
    sdl_close_library(tmp.lib);
    return 1;
}

static int sdl_audio_backend_open(void *user, uint32_t sample_rate,
                                  uint32_t channels, uint32_t frames) {
    QsHostSdl *s = (QsHostSdl *)user;
    uint8_t want[32];
    uint8_t have[32];
    uint32_t dev;
    uint32_t freq = sample_rate != 0u ? sample_rate : QS_MIXER_SAMPLE_RATE;
    uint32_t samples = frames != 0u ? frames : SDL_MAX_AUDIO_FRAMES;
    uint16_t fmt = (uint16_t)SDL_AUDIO_S16SYS;
    uint8_t ch = channels == 1u ? 1u : 2u;
    if (s == NULL || !s->api_loaded || !s->audio_enabled) {
        return -1;
    }
    if (s->audio_dev != 0u) {
        return 0;
    }
    if (samples > SDL_MAX_AUDIO_FRAMES) {
        samples = SDL_MAX_AUDIO_FRAMES;
    }
    memset(want, 0, sizeof want);
    memset(have, 0, sizeof have);
    memcpy(want + 0u, &freq, 4u);
    memcpy(want + 4u, &fmt, 2u);
    memcpy(want + 6u, &ch, 1u);
    memcpy(want + 8u, &samples, 2u);
    /* callback (+16) and userdata (+24) stay NULL: SDL queues our bytes. */
    dev = s->api.open_audio_device(NULL, 0, want, have, 0u);
    if (dev == 0u) {
        sdl_error(s, "SDL_OpenAudioDevice failed");
        return -1;
    }
    memcpy(&freq, have + 0u, 4u);
    memcpy(&samples, have + 8u, 2u);
    if (freq != sample_rate || samples == 0u ||
        samples > SDL_MAX_AUDIO_FRAMES) {
        /* Refuse a device we would have to resample; the game still runs
         * silently rather than playing at the wrong pitch. */
        s->api.close_audio_device(dev);
        snprintf(s->error, sizeof s->error,
                 "SDL audio device unusable (freq %u samples %u)", freq,
                 samples);
        return -1;
    }
    s->audio_frames = samples;
    s->audio_dev = dev;
    s->api.pause_audio_device(dev, 0);
    return 0;
}

static void sdl_audio_backend_close(void *user) {
    QsHostSdl *s = (QsHostSdl *)user;
    if (s == NULL) {
        return;
    }
    if (s->audio_dev != 0u && s->api.pause_audio_device != NULL) {
        s->api.pause_audio_device(s->audio_dev, 1);
        s->api.close_audio_device(s->audio_dev);
    }
    s->audio_dev = 0u;
}

static int sdl_audio_backend_set_paused(void *user, int paused) {
    QsHostSdl *s = (QsHostSdl *)user;
    if (s == NULL || s->audio_dev == 0u ||
        s->api.pause_audio_device == NULL) {
        return -1;
    }
    s->api.pause_audio_device(s->audio_dev, paused != 0 ? 1 : 0);
    return 0;
}

static uint32_t sdl_audio_backend_queued_bytes(void *user) {
    QsHostSdl *s = (QsHostSdl *)user;
    if (s == NULL || s->audio_dev == 0u ||
        s->api.get_queued_audio_size == NULL) {
        return 0u;
    }
    return s->api.get_queued_audio_size(s->audio_dev);
}

static int sdl_audio_backend_queue(void *user, const void *data,
                                   uint32_t bytes) {
    QsHostSdl *s = (QsHostSdl *)user;
    if (s == NULL || s->audio_dev == 0u || s->api.queue_audio == NULL) {
        return -1;
    }
    return s->api.queue_audio(s->audio_dev, data, bytes) == 0 ? 0 : -1;
}

static const QsAudioDeviceBackend sdl_audio_backend = {
    "sdl2-queue",
    sdl_audio_backend_open,
    sdl_audio_backend_close,
    sdl_audio_backend_set_paused,
    sdl_audio_backend_queued_bytes,
    sdl_audio_backend_queue,
};

int qs_host_sdl_audio_device_open(QsHost *h) {
    QsHostSdl *s;
    int st;
    if (h == NULL || h->sdl == NULL) {
        return QS_ERR_ARG;
    }
    s = h->sdl;
    if (!s->api_loaded || !s->audio_enabled) {
        return QS_ERR_NOT_FOUND;
    }
    if (s->audio_active) {
        return QS_OK;
    }
    st = qs_host_audio_device_open(h, &sdl_audio_backend, s);
    if (st != QS_OK) {
        return st;
    }
    s->audio_active = 1;
    if (h->mixer_initialized) {
        qs_mixer_init(&h->mixer, QS_MIXER_SAMPLE_RATE);
    }
    return QS_OK;
}

int qs_host_sdl_audio_open(QsHost *h) {
    return qs_host_sdl_audio_device_open(h);
}

void qs_host_sdl_audio_close(QsHost *h) {
    QsHostSdl *s;
    if (h == NULL || h->sdl == NULL) {
        return;
    }
    s = h->sdl;
    qs_host_audio_device_close(h);
    if (s->audio_dev != 0u && s->api.pause_audio_device != NULL) {
        s->api.pause_audio_device(s->audio_dev, 1);
        s->api.close_audio_device(s->audio_dev);
    }
    s->audio_dev = 0u;
    s->audio_active = 0;
    free(s->pcm);
    s->pcm = NULL;
}

int qs_host_sdl_audio_active(const QsHost *h) {
    return (h != NULL && h->sdl != NULL) ? h->sdl->audio_active : 0;
}

void qs_host_sdl_set_audio(QsHost *h, int enabled) {
    if (h == NULL || h->sdl == NULL) {
        return;
    }
    h->sdl->audio_enabled = enabled != 0 ? 1 : 0;
    if (!h->sdl->audio_enabled) {
        qs_host_sdl_audio_close(h);
    }
}

int qs_host_sdl_init(QsHost *h, uint32_t width, uint32_t height,
                     const char *title) {
    QsHostSdl *s;
    uint32_t flags = SDL_INIT_VIDEO | SDL_INIT_AUDIO;
    uint32_t wflags = SDL_WINDOW_RESIZABLE;
    int st;
    if (h == NULL || width == 0u || height == 0u) {
        return QS_ERR_ARG;
    }
    if (h->sdl != NULL) {
        return QS_ERR_ARG;
    }
    s = (QsHostSdl *)calloc(1u, sizeof *s);
    if (s == NULL) {
        return QS_ERR_NOMEM;
    }
    s->width = width;
    s->height = height;
    s->window_w = width;
    s->window_h = height;
    s->audio_enabled = 1;
    s->focused = 1;
    st = sdl_load_api(s);
    if (st != QS_OK) {
        free(s);
        return st;
    }
    if ((s->api.controller_open != NULL ||
         s->api.controller_get_axis != NULL)) {
        flags |= SDL_INIT_GAMECONTROLLER;
    }
    if (s->api.init(flags) != 0) {
        /* Some drivers lack gamepad or audio support; retry narrower. */
        int ok = 0;
        if ((flags & SDL_INIT_GAMECONTROLLER) != 0u) {
            ok = s->api.init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) == 0;
        }
        if (!ok) {
            ok = s->api.init(SDL_INIT_VIDEO) == 0;
        }
        if (!ok) {
            sdl_error(s, "SDL_Init failed");
            sdl_close_library(s->lib);
            free(s);
            return QS_ERR_UNSUPPORTED;
        }
    }
    s->window = s->api.create_window(title != NULL ? title : "Quarkstar",
                                     (int)0x2FFF0000, (int)0x2FFF0000,
                                     (int)width, (int)height, wflags);
    if (s->window == NULL) {
        sdl_error(s, "SDL_CreateWindow failed");
        s->api.quit();
        sdl_close_library(s->lib);
        free(s);
        return QS_ERR_UNSUPPORTED;
    }
    /* Prefer an accelerated renderer, then a software one (dummy driver). */
    s->renderer = s->api.create_renderer(s->window, -1, 0x00000002u);
    if (s->renderer == NULL) {
        s->renderer = s->api.create_renderer(s->window, -1, 0u);
    }
    if (s->renderer == NULL) {
        sdl_error(s, "SDL_CreateRenderer failed");
        s->api.destroy_window(s->window);
        s->api.quit();
        sdl_close_library(s->lib);
        free(s);
        return QS_ERR_UNSUPPORTED;
    }
    s->texture = s->api.create_texture(s->renderer, SDL_PIXELFORMAT_RGBA32,
                                       SDL_TEXTUREACCESS_STREAMING,
                                       (int)width, (int)height);
    if (s->texture == NULL) {
        sdl_error(s, "SDL_CreateTexture failed");
        s->api.destroy_renderer(s->renderer);
        s->api.destroy_window(s->window);
        s->api.quit();
        sdl_close_library(s->lib);
        free(s);
        return QS_ERR_UNSUPPORTED;
    }
    s->scratch_len = width * height * 4u;
    s->scratch = (uint8_t *)malloc(s->scratch_len);
    if (s->scratch == NULL) {
        s->api.destroy_texture(s->texture);
        s->api.destroy_renderer(s->renderer);
        s->api.destroy_window(s->window);
        s->api.quit();
        sdl_close_library(s->lib);
        free(s);
        return QS_ERR_NOMEM;
    }
    if (h->gles_initialized && h->gles.soft == NULL) {
        if (qs_gles_soft_init(&h->gles, width, height) != QS_OK) {
            snprintf(s->error, sizeof s->error,
                     "software GLES init failed for %ux%u", width, height);
        }
    }
    if (h->input_initialized) {
        qs_input_set_logical_size(&h->input, width, height);
    }
    if (h->input_initialized && s->api.controller_open != NULL) {
        s->controller = s->api.controller_open(0);
        if (s->controller != NULL) {
            if (s->api.controller_get_attached != NULL &&
                !s->api.controller_get_attached(s->controller)) {
                s->controller = NULL;
            } else {
                qs_input_set_gamepad_connected(&h->input, 1);
            }
        }
    }
    h->sdl = s;
    /* Audio device failure is non-fatal (host still runs silently). */
    if (h->audio_initialized) {
        (void)qs_host_sdl_audio_open(h);
    }
    return QS_OK;
}

void qs_host_sdl_destroy(QsHost *h) {
    QsHostSdl *s;
    if (h == NULL || h->sdl == NULL) {
        return;
    }
    s = h->sdl;
    qs_host_sdl_audio_close(h);
    if (s->controller != NULL && s->api.controller_close != NULL) {
        s->api.controller_close(s->controller);
    }
    free(s->scratch);
    if (s->texture != NULL && s->api.destroy_texture != NULL) {
        s->api.destroy_texture(s->texture);
    }
    if (s->renderer != NULL && s->api.destroy_renderer != NULL) {
        s->api.destroy_renderer(s->renderer);
    }
    if (s->window != NULL && s->api.destroy_window != NULL) {
        s->api.destroy_window(s->window);
    }
    if (s->api_loaded && s->api.quit != NULL) {
        s->api.quit();
    }
    sdl_close_library(s->lib);
    free(s);
    h->sdl = NULL;
}

const char *qs_host_sdl_last_error(const QsHost *h) {
    if (h == NULL || h->sdl == NULL) {
        return "";
    }
    return h->sdl->error;
}

uint32_t qs_host_sdl_event_count(const QsHost *h) {
    return (h != NULL && h->sdl != NULL) ? h->sdl->event_count : 0u;
}

uint32_t qs_host_sdl_present_count(const QsHost *h) {
    return (h != NULL && h->sdl != NULL) ? h->sdl->present_count : 0u;
}

void qs_host_sdl_window_size(const QsHost *h, uint32_t *width,
                             uint32_t *height) {
    if (width != NULL) {
        *width = (h != NULL && h->sdl != NULL) ? h->sdl->window_w : 0u;
    }
    if (height != NULL) {
        *height = (h != NULL && h->sdl != NULL) ? h->sdl->window_h : 0u;
    }
}

static uint32_t map_key(uint32_t sym) {
    if (sym >= 'a' && sym <= 'z') {
        return sym - 32u;
    }
    if (sym >= '0' && sym <= '9') {
        return sym;
    }
    if (sym >= 32u && sym <= 126u) {
        return sym;
    }
    switch (sym) {
    case SDL_KEY_ESCAPE:
        return QS_KEY_ESCAPE;
    case SDL_KEY_TAB:
        return QS_KEY_TAB;
    case SDL_KEY_RETURN:
        return QS_KEY_ENTER;
    case SDL_KEY_SPACE:
        return QS_KEY_SPACE;
    case SDL_KEY_LSHIFT:
        return QS_KEY_SHIFT;
    case SDL_KEY_LCTRL:
        return QS_KEY_CTRL;
    case SDL_KEY_LALT:
        return QS_KEY_ALT;
    case SDL_KEY_UP:
        return QS_KEY_UP;
    case SDL_KEY_DOWN:
        return QS_KEY_DOWN;
    case SDL_KEY_LEFT:
        return QS_KEY_LEFT;
    case SDL_KEY_RIGHT:
        return QS_KEY_RIGHT;
    case SDL_KEY_BACKSPACE:
        return 8u;
    default:
        return QS_INPUT_NO_KEY;
    }
}

static void poll_gamepad(QsHost *h) {
    QsHostSdl *s = h->sdl;
    int axis;
    if (!h->input_initialized || s->controller == NULL ||
        s->api.controller_get_axis == NULL ||
        s->api.controller_get_button == NULL) {
        return;
    }
    if (s->api.controller_update != NULL) {
        s->api.controller_update();
    }
    if (s->api.controller_get_attached != NULL &&
        !s->api.controller_get_attached(s->controller)) {
        qs_input_set_gamepad_connected(&h->input, 0);
        return;
    }
    for (axis = 0; axis < 6; axis++) {
        int16_t raw = s->api.controller_get_axis(s->controller, axis);
        float v = (float)raw / 32767.0f;
        if (v < -1.0f) {
            v = -1.0f;
        }
        if (v > 1.0f) {
            v = 1.0f;
        }
        qs_input_set_gamepad_axis(&h->input, (uint32_t)axis, v);
    }
    /* SDL controller button order -> QsInput pad button order. */
    {
        static const int map[14] = {0, 1, 2, 3, 9, 10, 4, 6, 7, 8, 11, 12, 13,
                                    14};
        uint32_t i;
        for (i = 0u; i < 14u; i++) {
            int down = s->api.controller_get_button(s->controller, map[i]) != 0;
            qs_input_set_gamepad_button(&h->input, i, down);
        }
    }
}

static void handle_event(QsHost *h, const SdlEvent *e) {
    QsHostSdl *s = h->sdl;
    uint32_t type = ev_u32(e, 0u);
    s->event_count++;
    switch (type) {
    case SDL_EVENT_QUIT:
        s->quit = 1;
        break;
    case SDL_EVENT_WINDOW: {
        /* SDL_WindowEvent.event is Uint8 at +12 followed by 3 padding bytes;
         * read only the byte so padding garbage cannot alias other events. */
        uint32_t wev = e->raw[12];
        if (wev == SDL_WINDOWEVENT_CLOSE) {
            s->quit = 1;
        } else if (wev == SDL_WINDOWEVENT_FOCUS_LOST) {
            s->focused = 0;
            if (getenv("QS_TRACE_TOUCH") != NULL) {
                fprintf(stderr, "QS_HOST_SDL_FOCUS lost\n");
                fflush(stderr);
            }
            if (h->input_initialized) {
                qs_input_focus_lost(&h->input);
            }
            if (h->adapt_initialized && qs_adapt_auto_pause(&h->adapt)) {
                if (h->audio_initialized) {
                    qs_audio_set_paused(&h->audio, 1);
                }
                if (h->mixer_initialized) {
                    qs_mixer_set_paused(&h->mixer, 1);
                }
                if (h->audio_device_initialized && h->audio_device.opened) {
                    (void)qs_audio_device_set_paused(&h->audio_device, 1);
                }
            }
        } else if (wev == SDL_WINDOWEVENT_FOCUS_GAINED) {
            s->focused = 1;
            if (getenv("QS_TRACE_TOUCH") != NULL) {
                fprintf(stderr, "QS_HOST_SDL_FOCUS gained\n");
                fflush(stderr);
            }
            if (h->input_initialized) {
                qs_input_focus_gained(&h->input);
            }
            if (h->adapt_initialized && qs_adapt_auto_pause(&h->adapt)) {
                if (h->audio_initialized) {
                    qs_audio_set_paused(&h->audio, 0);
                }
                if (h->mixer_initialized) {
                    qs_mixer_set_paused(&h->mixer, 0);
                }
                if (h->audio_device_initialized && h->audio_device.opened) {
                    (void)qs_audio_device_set_paused(&h->audio_device, 0);
                }
            }
        } else if (wev == SDL_WINDOWEVENT_RESIZED ||
                   wev == SDL_WINDOWEVENT_SIZE_CHANGED) {
            uint32_t w = ev_u32(e, 16u), hh = ev_u32(e, 20u);
            if (w != 0u && hh != 0u) {
                s->window_w = w;
                s->window_h = hh;
            }
        }
        break;
    }
    case SDL_EVENT_KEYDOWN:
    case SDL_EVENT_KEYUP: {
        uint32_t sym = ev_u32(e, 20u);
        uint32_t key = map_key(sym);
        /* SDL_KeyboardEvent.state is Uint8 at +12; padding at +13..+15 must
         * not turn a key-up into a key-down. */
        int down = e->raw[12] != 0u;
        if (h->input_initialized && key != QS_INPUT_NO_KEY) {
            qs_input_set_key(&h->input, key, down);
        }
        break;
    }
    case SDL_EVENT_MOUSEMOTION: {
        int32_t x = ev_i32(e, 20u), y = ev_i32(e, 24u);
        int32_t dx = ev_i32(e, 28u), dy = ev_i32(e, 32u);
        if (h->input_initialized) {
            h->input.cursor_x = (float)x;
            h->input.cursor_y = (float)y;
            if (dx != 0 || dy != 0) {
                qs_input_mouse_move(&h->input, (float)dx, (float)dy);
            }
        }
        break;
    }
    case SDL_EVENT_MOUSEBUTTONDOWN:
    case SDL_EVENT_MOUSEBUTTONUP: {
        /* SDL_MouseButtonEvent: button is Uint8 at +16, state Uint8 at +17
         * (clicks at +18); read single bytes so clicks/padding cannot
         * corrupt the button number or a release state. */
        uint32_t button = e->raw[16];
        int down = e->raw[17] != 0u;
        uint32_t mapped = 0u;
        if (button == 1u) {
            mapped = 0u;
        } else if (button == 3u) {
            mapped = 1u;
        } else if (button == 2u) {
            mapped = 2u;
        } else {
            break;
        }
        if (h->input_initialized) {
            qs_input_set_mouse_button(&h->input, mapped, down);
            if (down && mapped == 0u && !h->input.cursor_captured &&
                h->adapt_initialized && qs_adapt_adaptive_hud(&h->adapt)) {
                /* Menus use absolute pointer->touch; capture (recapture) a
                 * click in the game area. */
            }
        }
        break;
    }
    case SDL_EVENT_MOUSEWHEEL: {
        int32_t wheel_y = ev_i32(e, 20u);
        if (h->input_initialized) {
            h->input.mouse_wheel = (float)wheel_y;
        }
        break;
    }
    default:
        break;
    }
}

int qs_host_sdl_present(QsHost *h) {
    QsHostSdl *s;
    const uint8_t *px;
    uint32_t w = 0u, hh = 0u, y;
    if (h == NULL || h->sdl == NULL) {
        return QS_ERR_ARG;
    }
    s = h->sdl;
    {
        const char *np = getenv("QS_GL_NO_PRESENT");
        if (np != NULL && np[0] != '\0' && np[0] != '0') {
            /* Diagnostic logic replay: skip the GPU swap/readback. */
            s->present_count++;
            return QS_OK;
        }
    }
    if (h->angle_initialized && h->angle.active) {
        if (qs_angle_make_current(&h->angle) == QS_OK &&
            qs_angle_swap(&h->angle) == QS_OK) {
            s->present_count++;
            return QS_OK;
        }
    }
    if (!h->gles_initialized || h->gles.soft == NULL) {
        (void)qs_gles_present(&h->gles);
        return QS_OK;
    }
    (void)qs_gles_present(&h->gles);
    px = qs_gles_default_pixels(&h->gles, &w, &hh);
    if (px == NULL || w != s->width || hh != s->height) {
        return QS_OK;
    }
    /* Software framebuffer rows are bottom-up; SDL textures are top-down. */
    for (y = 0u; y < hh; y++) {
        memcpy(s->scratch + (size_t)y * w * 4u,
               px + (size_t)(hh - 1u - y) * w * 4u, (size_t)w * 4u);
    }
    (void)s->api.update_texture(s->texture, NULL, s->scratch, (int)(w * 4u));
    (void)s->api.render_clear(s->renderer);
    (void)s->api.render_copy(s->renderer, s->texture, NULL, NULL);
    s->api.render_present(s->renderer);
    s->present_count++;
    return QS_OK;
}

int qs_host_sdl_pump(QsHost *h) {
    QsHostSdl *s;
    if (h == NULL || h->sdl == NULL) {
        return 0;
    }
    s = h->sdl;
    if (s->api.get_window_size != NULL && s->window != NULL) {
        int ww = 0, wh = 0;
        s->api.get_window_size(s->window, &ww, &wh);
        if (ww > 0 && wh > 0) {
            s->window_w = (uint32_t)ww;
            s->window_h = (uint32_t)wh;
        }
    }
    while (s->api.poll_event(&s->event) != 0) {
        handle_event(h, &s->event);
    }
    poll_gamepad(h);
    if (h->input_initialized) {
        qs_input_update(&h->input);
    }
    if (s->audio_active && h->audio_device_initialized &&
        h->audio_device.opened && h->audio_initialized) {
        uint32_t chunks = 0u;
        (void)qs_audio_device_pump(&h->audio_device, &h->audio, 4u, &chunks);
        if (h->audio.guest_ring_count > 0u &&
            h->audio_device.frames_per_chunk > 0u) {
            /* Large frame steps make the guest AudioUnit callback produce a
             * whole backlog of PCM per frame. Queue that backlog in one pump
             * instead of letting the bounded guest ring drop it. */
            uint32_t need = (h->audio.guest_ring_count +
                             h->audio_device.frames_per_chunk - 1u) /
                            h->audio_device.frames_per_chunk;
            uint32_t extra = 0u;
            if (need > 64u) {
                need = 64u;
            }
            (void)qs_audio_device_pump_to(&h->audio_device, &h->audio,
                                          need, need + 2u, &extra);
        }
    }
    (void)qs_host_sdl_present(h);
    return s->quit ? 0 : 1;
}

/* Gameplay touch regions in logical view coordinates (480x320 mode), from the
 * observed gameplay HUD: virtual stick at bottom-left, camera drag area on the
 * right half. */
#define QS_SDL_STICK_X 60.0f
#define QS_SDL_STICK_Y 259.0f
#define QS_SDL_STICK_RADIUS 22.0f
#define QS_SDL_LOOK_X 360.0f
#define QS_SDL_LOOK_Y 160.0f
/* HUD touch targets in 480x320 mode (pause icon top-left is visible in
 * angle17_f520/f700; action icon coordinates are set from observed gameplay
 * frames and can be overridden for calibration). */
#define QS_SDL_PAUSE_X 17.0f
#define QS_SDL_PAUSE_Y 15.0f
/* Distinct touch slots so stick, look drag, action button and pause tap can be
 * active at the same time (vehicle steering needs stick + gas pedal). */
#define QS_SDL_TOUCH_STICK 0u
#define QS_SDL_TOUCH_LOOK 1u
#define QS_SDL_TOUCH_ACTION 2u
#define QS_SDL_TOUCH_PAUSE 3u

static float sdl_clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static float sdl_env_coord(const char *name, float fallback) {
    const char *v = getenv(name);
    if (v != NULL && v[0] != '\0') {
        return (float)atof(v);
    }
    return fallback;
}

int qs_host_sdl_bridge_input(QsHost *h) {
    QsHostSdl *s;
    float lx = 0.0f, ly = 0.0f;
    int down, delivered = 0, st;
    if (h == NULL || h->sdl == NULL || !h->input_initialized ||
        !h->foundation_initialized) {
        return 0;
    }
    s = h->sdl;
    if (!s->focused) {
        return 0;
    }
    if (s->pause_tap_pending) {
        /* Finish the pause-icon tap begun on the previous frame. */
        st = qs_host_deliver_touch_slot(h, QS_SDL_TOUCH_PAUSE,
                                        s->pause_tap_x, s->pause_tap_y, 2u);
        if (st == QS_OK) {
            delivered++;
        }
        s->pause_tap_pending = 0;
        if (!h->input.cursor_captured) {
            return delivered;
        }
    }
    if (h->input.cursor_captured &&
        qs_input_action_just_pressed(&h->input, QS_ACT_PAUSE)) {
        /* Pause/Start ends any active gameplay touches, taps the observed
         * HUD pause icon and releases cursor capture so the menu uses
         * pointer clicks. The uncaptured path does not end stick or look
         * touches, so release them before capture is switched off. */
        float px = sdl_env_coord("QS_SDL_PAUSE_X", QS_SDL_PAUSE_X);
        float py = sdl_env_coord("QS_SDL_PAUSE_Y", QS_SDL_PAUSE_Y);
        if (s->stick_active) {
            st = qs_host_deliver_touch_slot(h, QS_SDL_TOUCH_STICK,
                                            s->stick_x, s->stick_y, 2u);
            if (st == QS_OK) {
                delivered++;
            }
            s->stick_active = 0;
        }
        if (s->look_active) {
            st = qs_host_deliver_touch_slot(h, QS_SDL_TOUCH_LOOK,
                                            s->look_x, s->look_y, 2u);
            if (st == QS_OK) {
                delivered++;
            }
            s->look_active = 0;
            s->look_idle = 0;
        }
        if (s->action_active) {
            st = qs_host_deliver_touch_slot(h, QS_SDL_TOUCH_ACTION,
                                            s->action_x, s->action_y, 2u);
            if (st == QS_OK) {
                delivered++;
            }
            s->action_active = 0;
        }
        st = qs_host_deliver_touch_slot(h, QS_SDL_TOUCH_PAUSE, px, py, 0u);
        if (st == QS_OK) {
            delivered++;
        }
        s->pause_tap_pending = 1;
        s->pause_tap_x = px;
        s->pause_tap_y = py;
        (void)qs_input_set_cursor_captured(&h->input, 0);
        if (h->adapt_initialized) {
            qs_adapt_set_gameplay(&h->adapt, 0);
        }
        return delivered;
    }
    if (h->input.cursor_captured) {
        /* Gameplay: keyboard/gamepad move actions drive the virtual stick as
         * a touch that begins at the stick base and moves with the input;
         * mouse/right-stick look drives a drag on the right half; action
         * buttons drive the HUD button. Each uses its own touch slot so they
         * can overlap (vehicle steering + gas pedal). */
        float mx = qs_input_action_axis(&h->input, QS_ACT_MOVE_RIGHT) -
                   qs_input_action_axis(&h->input, QS_ACT_MOVE_LEFT);
        float my = qs_input_action_axis(&h->input, QS_ACT_MOVE_FWD) -
                   qs_input_action_axis(&h->input, QS_ACT_MOVE_BACK);
        float lookx = qs_input_action_axis(&h->input, QS_ACT_LOOK_X);
        float looky = qs_input_action_axis(&h->input, QS_ACT_LOOK_Y);
        float ax = 0.0f, ay = 0.0f;
        int move_down, act = 0;
        mx = sdl_clampf(mx, -1.0f, 1.0f);
        my = sdl_clampf(my, -1.0f, 1.0f);
        move_down = (mx > 0.05f || mx < -0.05f || my > 0.05f || my < -0.05f);
        /* Stick slot. */
        if (move_down) {
            float tx = QS_SDL_STICK_X + mx * QS_SDL_STICK_RADIUS;
            float ty = QS_SDL_STICK_Y - my * QS_SDL_STICK_RADIUS;
            if (!s->stick_active) {
                st = qs_host_deliver_touch_slot(h, QS_SDL_TOUCH_STICK,
                                                QS_SDL_STICK_X, QS_SDL_STICK_Y,
                                                0u);
                if (st == QS_OK) {
                    delivered++;
                }
                s->stick_active = 1;
                s->stick_x = QS_SDL_STICK_X;
                s->stick_y = QS_SDL_STICK_Y;
            }
            if (s->stick_active &&
                (tx - s->stick_x > 0.5f || tx - s->stick_x < -0.5f ||
                 ty - s->stick_y > 0.5f || ty - s->stick_y < -0.5f)) {
                st = qs_host_deliver_touch_slot(h, QS_SDL_TOUCH_STICK, tx, ty,
                                                1u);
                if (st == QS_OK) {
                    delivered++;
                }
                s->stick_x = tx;
                s->stick_y = ty;
            }
        } else if (s->stick_active) {
            st = qs_host_deliver_touch_slot(h, QS_SDL_TOUCH_STICK, s->stick_x,
                                            s->stick_y, 2u);
            if (st == QS_OK) {
                delivered++;
            }
            s->stick_active = 0;
        }
        /* Look drag slot. */
        if (lookx > 0.01f || lookx < -0.01f || looky > 0.01f ||
            looky < -0.01f) {
            float nx, ny;
            if (!s->look_active) {
                st = qs_host_deliver_touch_slot(h, QS_SDL_TOUCH_LOOK,
                                                QS_SDL_LOOK_X, QS_SDL_LOOK_Y,
                                                0u);
                if (st == QS_OK) {
                    delivered++;
                }
                s->look_active = 1;
                s->look_x = QS_SDL_LOOK_X;
                s->look_y = QS_SDL_LOOK_Y;
            }
            nx = sdl_clampf(s->look_x + lookx, 240.0f, 470.0f);
            ny = sdl_clampf(s->look_y + looky, 10.0f, 310.0f);
            if (s->look_active &&
                (nx - s->look_x > 0.5f || nx - s->look_x < -0.5f ||
                 ny - s->look_y > 0.5f || ny - s->look_y < -0.5f)) {
                st = qs_host_deliver_touch_slot(h, QS_SDL_TOUCH_LOOK, nx, ny,
                                                1u);
                if (st == QS_OK) {
                    delivered++;
                }
                s->look_x = nx;
                s->look_y = ny;
            }
            s->look_idle = 0;
        } else if (s->look_active) {
            s->look_idle++;
            if (s->look_idle > 5) {
                st = qs_host_deliver_touch_slot(h, QS_SDL_TOUCH_LOOK,
                                                s->look_x, s->look_y, 2u);
                if (st == QS_OK) {
                    delivered++;
                }
                s->look_active = 0;
                s->look_idle = 0;
            }
        }
        /* Action button slot: fire/attack, jump and interact tap the
         * configured HUD button coordinates. */
        if (qs_input_action_down(&h->input, QS_ACT_FIRE)) {
            ax = sdl_env_coord("QS_SDL_FIRE_X", 0.0f);
            ay = sdl_env_coord("QS_SDL_FIRE_Y", 0.0f);
            act = (ax > 0.0f && ay > 0.0f);
        } else if (qs_input_action_down(&h->input, QS_ACT_JUMP)) {
            ax = sdl_env_coord("QS_SDL_JUMP_X", 0.0f);
            ay = sdl_env_coord("QS_SDL_JUMP_Y", 0.0f);
            act = (ax > 0.0f && ay > 0.0f);
        } else if (qs_input_action_down(&h->input, QS_ACT_INTERACT)) {
            ax = sdl_env_coord("QS_SDL_INTERACT_X", 0.0f);
            ay = sdl_env_coord("QS_SDL_INTERACT_Y", 0.0f);
            act = (ax > 0.0f && ay > 0.0f);
        }
        if (act) {
            if (!s->action_active) {
                st = qs_host_deliver_touch_slot(h, QS_SDL_TOUCH_ACTION, ax, ay,
                                                0u);
                if (st == QS_OK) {
                    delivered++;
                }
                s->action_active = 1;
                s->action_x = ax;
                s->action_y = ay;
            }
        } else if (s->action_active) {
            st = qs_host_deliver_touch_slot(h, QS_SDL_TOUCH_ACTION,
                                            s->action_x, s->action_y, 2u);
            if (st == QS_OK) {
                delivered++;
            }
            s->action_active = 0;
        }
        return delivered;
    }
    if (qs_input_map_pointer(&h->input, (float)s->window_w,
                             (float)s->window_h, h->input.cursor_x,
                             h->input.cursor_y, &lx, &ly) != QS_OK) {
        return 0;
    }
    down = h->input.mouse_buttons[0] != 0u;
    if (down && !s->pointer_down) {
        st = qs_host_deliver_touch(h, lx, ly, 0u);
        if (st == QS_OK) {
            delivered++;
        }
        s->pointer_down = 1;
        s->pointer_last_x = lx;
        s->pointer_last_y = ly;
    } else if (down && s->pointer_down) {
        if (lx != s->pointer_last_x || ly != s->pointer_last_y) {
            st = qs_host_deliver_touch(h, lx, ly, 1u);
            if (st == QS_OK) {
                delivered++;
            }
            s->pointer_last_x = lx;
            s->pointer_last_y = ly;
        }
    } else if (!down && s->pointer_down) {
        st = qs_host_deliver_touch(h, lx, ly, 2u);
        if (st == QS_OK) {
            delivered++;
        }
        s->pointer_down = 0;
    }
    return delivered;
}

static int sdl_push(QsHostSdl *s, SdlEvent *e) {
    if (s == NULL || !s->api_loaded || s->api.push_event == NULL) {
        return 0;
    }
    return s->api.push_event(e) != 0 ? 1 : 0;
}

int qs_host_sdl_push_mouse_motion(QsHost *h, int32_t x, int32_t y,
                                  int32_t xrel, int32_t yrel,
                                  uint32_t buttons) {
    SdlEvent e;
    if (h == NULL || h->sdl == NULL) {
        return 0;
    }
    memset(&e, 0, sizeof e);
    ev_put32(&e, 0u, SDL_EVENT_MOUSEMOTION);
    ev_put32(&e, 16u, buttons);
    ev_put32(&e, 20u, (uint32_t)x);
    ev_put32(&e, 24u, (uint32_t)y);
    ev_put32(&e, 28u, (uint32_t)xrel);
    ev_put32(&e, 32u, (uint32_t)yrel);
    return sdl_push(h->sdl, &e);
}

int qs_host_sdl_push_mouse_button(QsHost *h, int32_t x, int32_t y,
                                  uint32_t button, int down) {
    SdlEvent e;
    if (h == NULL || h->sdl == NULL) {
        return 0;
    }
    memset(&e, 0, sizeof e);
    ev_put32(&e, 0u, down != 0 ? SDL_EVENT_MOUSEBUTTONDOWN
                               : SDL_EVENT_MOUSEBUTTONUP);
    e.raw[16] = (uint8_t)button;
    e.raw[17] = down != 0 ? 1u : 0u;
    e.raw[18] = 1u;
    ev_put32(&e, 20u, (uint32_t)x);
    ev_put32(&e, 24u, (uint32_t)y);
    return sdl_push(h->sdl, &e);
}

int qs_host_sdl_push_key(QsHost *h, uint32_t sym, int down) {
    SdlEvent e;
    if (h == NULL || h->sdl == NULL) {
        return 0;
    }
    memset(&e, 0, sizeof e);
    ev_put32(&e, 0u, down != 0 ? SDL_EVENT_KEYDOWN : SDL_EVENT_KEYUP);
    e.raw[12] = down != 0 ? 1u : 0u;
    ev_put32(&e, 20u, sym);
    return sdl_push(h->sdl, &e);
}

int qs_host_sdl_push_focus(QsHost *h, int gained) {
    SdlEvent e;
    if (h == NULL || h->sdl == NULL) {
        return 0;
    }
    memset(&e, 0, sizeof e);
    ev_put32(&e, 0u, SDL_EVENT_WINDOW);
    e.raw[12] = gained != 0 ? (uint8_t)SDL_WINDOWEVENT_FOCUS_GAINED
                            : (uint8_t)SDL_WINDOWEVENT_FOCUS_LOST;
    return sdl_push(h->sdl, &e);
}

int qs_host_sdl_inject_event(QsHost *h, const void *raw, uint32_t len) {
    SdlEvent e;
    if (h == NULL || h->sdl == NULL || raw == NULL || len < sizeof e.raw) {
        return 0;
    }
    memset(&e, 0, sizeof e);
    memcpy(e.raw, raw, sizeof e.raw);
    handle_event(h, &e);
    return 1;
}
