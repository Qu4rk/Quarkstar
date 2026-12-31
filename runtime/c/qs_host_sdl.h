/* Quarkstar optional SDL2 host backend (C runtime, Phase 6 / D-007, D-012).
 * Original code; no game data.
 *
 * SDL2 is loaded dynamically at runtime (no build-time link dependency) so the
 * runtime and CI keep working on hosts without SDL. When present it provides:
 *   - a resizable window and a streaming RGBA texture fed by the software GLES
 *     default framebuffer (qs_softgles.c), scaled to the window;
 *   - keyboard/mouse/window events mapped to qs_input (cursor, focus, pointer
 *     mapping, gamepad via SDL_GameController);
 *   - a queued PCM16 48 kHz stereo audio device fed by qs_audio_render /
 *     qs_mixer (no audio callback thread; the host pump refills the queue).
 * The library can be overridden with the QS_SDL2_LIBRARY environment variable.
 */
#ifndef QS_HOST_SDL_H
#define QS_HOST_SDL_H

#include <stdint.h>

#include "qs_host.h"

/* Create the SDL window/renderer/texture and enable the software GLES backend
 * at width x height when it is not already active. Audio and gamepad are
 * optional and stay disabled when their subsystem is unavailable. Returns
 * QS_OK, QS_ERR_NOT_FOUND when SDL cannot be loaded, or another error with
 * qs_host_sdl_last_error(h) set. */
int qs_host_sdl_init(QsHost *h, uint32_t width, uint32_t height,
                     const char *title);
void qs_host_sdl_destroy(QsHost *h);
/* 1 when the SDL2 shared library can be loaded and the core API resolved. */
int qs_host_sdl_available(void);

/* Poll input/events, refill the audio queue and blit the current software
 * framebuffer. Returns 1 to continue, 0 when the user closed the window. */
int qs_host_sdl_pump(QsHost *h);
/* Present the software GLES framebuffer to the window and count a flip. */
int qs_host_sdl_present(QsHost *h);

int qs_host_sdl_audio_open(QsHost *h);
/* Open the SDL queued audio device through the host audio-device abstraction
 * (qs_audio_device); qs_host_sdl_audio_open delegates here. */
int qs_host_sdl_audio_device_open(QsHost *h);
void qs_host_sdl_audio_close(QsHost *h);
int qs_host_sdl_audio_active(const QsHost *h);
void qs_host_sdl_set_audio(QsHost *h, int enabled);

const char *qs_host_sdl_last_error(const QsHost *h);
uint32_t qs_host_sdl_event_count(const QsHost *h);
uint32_t qs_host_sdl_present_count(const QsHost *h);
void qs_host_sdl_window_size(const QsHost *h, uint32_t *width,
                             uint32_t *height);

/* Deliver absolute pointer input (left mouse button and motion) as guest
 * touches while the pointer is not captured: press/move/release become
 * touch phases 0/1/2 at the mapped logical view coordinates. Call once per
 * host frame after qs_host_sdl_pump. Returns the number of guest touch
 * events generated. */
int qs_host_sdl_bridge_input(QsHost *h);

/* Push synthetic SDL2 input events through the loaded SDL2 library (tests
 * and scripted runs): mouse motion/button, key and focus events. Return 1
 * when SDL accepted the event. */
int qs_host_sdl_push_mouse_motion(QsHost *h, int32_t x, int32_t y,
                                  int32_t xrel, int32_t yrel,
                                  uint32_t buttons);
int qs_host_sdl_push_mouse_button(QsHost *h, int32_t x, int32_t y,
                                  uint32_t button, int down);
int qs_host_sdl_push_key(QsHost *h, uint32_t sym, int down);
int qs_host_sdl_push_focus(QsHost *h, int gained);
/* Feed one raw 56-byte SDL2 event through the same handler as polled events
 * (synthetic regression tests for the event layout). */
int qs_host_sdl_inject_event(QsHost *h, const void *raw, uint32_t len);

#endif
