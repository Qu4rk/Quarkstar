/* Synthetic tests for the optional SDL2 host backend (qs_host_sdl) using the
 * SDL dummy video/audio drivers and a tiny hand-built ARMv7 Mach-O in memory.
 * Skips (exit 0) when SDL2 is not installed on the test host. No game data. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qs_host_sdl.h"
#include "qs_softgles.h"

#if defined(_WIN32)
static void set_env(const char *name, const char *value) {
    _putenv_s(name, value);
}
#else
static void set_env(const char *name, const char *value) {
    setenv(name, value, 1);
}
#endif

static int checks = 0;
static int failures = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            failures++;                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
        }                                                                    \
    } while (0)

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint8_t *lcmdp(uint8_t *p, uint32_t cmd, uint32_t size, uint32_t off) {
    put32(p + 0, cmd);
    put32(p + 4, size);
    put32(p + 8, off);
    return p + size;
}

static void put_seg(uint8_t *p, const char *name, uint32_t vm, uint32_t vm_size,
                    uint32_t fileoff, uint32_t filesize, uint32_t maxprot,
                    uint32_t initprot) {
    strncpy((char *)p + 8, name, 15);
    put32(p + 24, vm);
    put32(p + 28, vm_size);
    put32(p + 32, fileoff);
    put32(p + 36, filesize);
    put32(p + 40, maxprot);
    put32(p + 44, initprot);
    put32(p + 48, 0);
    put32(p + 52, 0);
}

static void put_sect(uint8_t *p, const char *name, const char *seg,
                     uint32_t addr, uint32_t size, uint32_t off,
                     uint32_t align, uint32_t flags, uint32_t r1,
                     uint32_t r2) {
    strncpy((char *)p + 0, name, 15);
    strncpy((char *)p + 16, seg, 15);
    put32(p + 32, addr);
    put32(p + 36, size);
    put32(p + 40, off);
    put32(p + 44, align);
    put32(p + 48, 0);
    put32(p + 52, 0);
    put32(p + 56, flags);
    put32(p + 60, r1);
    put32(p + 64, r2);
}

static void build_macho(uint8_t *buf, size_t size) {
    uint8_t *p;
    memset(buf, 0, size);
    put32(buf + 0, 0xFEEDFACEu);
    put32(buf + 4, 12u);
    put32(buf + 8, 9u);
    put32(buf + 12, 2u);
    put32(buf + 16, 7u);
    put32(buf + 20, 536u);
    put32(buf + 24, 0u);
    p = buf + 28;
    p = lcmdp(p, 0x1u, 72u, 0);
    put_seg(p - 72, "__PAGEZERO", 0u, 0x1000u, 0u, 0u, 0u, 0u);
    p = lcmdp(p, 0x1u, 192u, 0);
    put_seg(p - 192, "__TEXT", 0x1000u, 0x2000u, 0u, 0x400u, 5u, 5u);
    put32(p - 192 + 48, 2u);
    put_sect(p - 192 + 56, "__text", "__TEXT", 0x1134u, 0x100u, 0x134u, 2u,
             0x80000400u, 0u, 0u);
    put_sect(p - 192 + 124, "__symbol_stub4", "__TEXT", 0x1200u, 0x8u, 0x200u,
             2u, 0x8u, 0u, 8u);
    p = lcmdp(p, 0x1u, 124u, 0);
    put_seg(p - 124, "__DATA", 0x3000u, 0x1000u, 0x400u, 0x100u, 3u, 3u);
    put32(p - 124 + 48, 1u);
    put_sect(p - 124 + 56, "__mod_init_func", "__DATA", 0x3000u, 4u, 0x400u,
             2u, 0u, 0u, 0u);
    p = lcmdp(p, 0x21u, 20u, 0);
    put32(p - 20 + 8, 0x400u);
    put32(p - 20 + 12, 0x100u);
    put32(p - 20 + 16, 0u);
    p = lcmdp(p, 0x80000028u, 24u, 0);
    put32(p - 24 + 8, 0x135u);
    put32(p - 24 + 12, 0u);
    p = lcmdp(p, 0x2u, 24u, 0);
    put32(p - 24 + 8, 0x500u);
    put32(p - 24 + 12, 1u);
    put32(p - 24 + 16, 0x520u);
    put32(p - 24 + 20, 0x20u);
    p = lcmdp(p, 0xBu, 80u, 0);
    put32(p - 80 + 56, 0x540u);
    put32(p - 80 + 60, 1u);
    put32(buf + 0x400, 0x1121u);
    buf[0x500] = 1u;
    buf[0x504] = 0x01u;
    buf[0x520] = 0u;
    strcpy((char *)buf + 0x521, "_CFBundleGetMainBundle");
    put32(buf + 0x540, 0u);
}

int main(void) {
    uint8_t buf[0x600];
    QsHost h;
    const uint8_t *px;
    uint32_t w = 0u, hh = 0u, ww = 0u, wh = 0u;
    int st;
    if (getenv("SDL_VIDEODRIVER") == NULL) {
        set_env("SDL_VIDEODRIVER", "dummy");
    }
    if (getenv("SDL_AUDIODRIVER") == NULL) {
        set_env("SDL_AUDIODRIVER", "dummy");
    }
    if (!qs_host_sdl_available()) {
        printf("qs_host_sdl_tests: SDL2 not available; skipped\n");
        return 0;
    }
    build_macho(buf, sizeof buf);
    st = qs_host_init(&h, buf, (uint32_t)sizeof buf, NULL, NULL, "gangstar4");
    CHECK(st == QS_OK);
    if (st != QS_OK) {
        printf("host init failed: %d %s\n", st, h.last_error);
        return 1;
    }
    st = qs_host_sdl_init(&h, 160u, 90u, "Quarkstar Test");
    CHECK(st == QS_OK);
    if (st != QS_OK) {
        printf("sdl init failed: %d %s\n", st, qs_host_sdl_last_error(&h));
        qs_host_destroy(&h);
        return 1;
    }
    CHECK(h.sdl != NULL);
    CHECK(h.gles_initialized && h.gles.soft != NULL);
    CHECK(h.audio_device_initialized);
    /* Guest would set this via AudioOutputUnitStart; enable the A/V clock. */
    if (qs_host_sdl_audio_active(&h)) {
        h.audio.started = 1;
        CHECK(h.audio_device.opened == 1);
        CHECK(h.audio_device.backend != NULL);
        CHECK(strcmp(h.audio_device.backend->name, "sdl2-queue") == 0);
    }
    qs_host_sdl_window_size(&h, &ww, &wh);
    CHECK(ww == 160u && wh == 90u);
    px = qs_gles_default_pixels(&h.gles, &w, &hh);
    CHECK(px != NULL && w == 160u && hh == 90u);
    /* Clear the software framebuffer red and present it through the pump. */
    h.gles.clear_color[0] = 1.0f;
    h.gles.clear_color[1] = 0.0f;
    h.gles.clear_color[2] = 0.0f;
    h.gles.clear_color[3] = 1.0f;
    CHECK(qs_gles_soft_clear(&h.gles, 0x4000u) == QS_OK);
    CHECK(qs_host_sdl_pump(&h) == 1);
    CHECK(qs_host_sdl_present_count(&h) >= 1u);
    CHECK(qs_gles_soft_presents(&h.gles) >= 1u);
    px = qs_gles_default_pixels(&h.gles, &w, &hh);
    CHECK(px != NULL && px[0] == 255u && px[1] == 0u && px[2] == 0u &&
          px[3] == 255u);
    /* Input state and action mapping stay live alongside SDL events. */
    qs_input_set_key(&h.input, 'W', 1);
    qs_input_update(&h.input);
    CHECK(qs_input_action_down(&h.input, QS_ACT_MOVE_FWD) == 1);
    qs_input_set_key(&h.input, 'W', 0);
    qs_input_update(&h.input);
    CHECK(qs_input_action_down(&h.input, QS_ACT_MOVE_FWD) == 0);
    CHECK(qs_input_set_cursor_captured(&h.input, 1) == QS_OK);
    qs_input_focus_lost(&h.input);
    CHECK(h.input.cursor_captured == 0);
    qs_input_focus_gained(&h.input);
    {
        uint32_t ev0 = qs_host_sdl_event_count(&h);
        CHECK(qs_host_sdl_pump(&h) == 1);
        CHECK(qs_host_sdl_event_count(&h) >= ev0);
    }
    /* The SDL pump presents through the window and reports SDL as backend. */
    {
        QsHostFrameStats fs;
        memset(&fs, 0, sizeof fs);
        CHECK(qs_host_frame(&h, 50u, &fs) == QS_OK);
        CHECK(fs.present_backend == 1 && fs.presents == 1u);
    }
    /* Raw SDL2 event layout: padding bytes must not alias other events. */
    {
        uint8_t raw[56];
        uint32_t fl0 = h.input.focus_losses;
        memset(raw, 0xFF, sizeof raw);
        put32(raw + 0, 0x200u);
        put32(raw + 4, 0u);
        put32(raw + 8, 0u);
        raw[12] = 13u; /* SDL_WINDOWEVENT_FOCUS_LOST */
        CHECK(qs_host_sdl_inject_event(&h, raw, 56u) == 1);
        CHECK(h.input.focus_losses == fl0 + 1u);
        raw[12] = 12u; /* SDL_WINDOWEVENT_FOCUS_GAINED */
        CHECK(qs_host_sdl_inject_event(&h, raw, 56u) == 1);
        CHECK(h.input.focus_losses == fl0 + 1u);
        /* Key down/up with 0xFF padding: 'w' maps to key 'W' (87). */
        memset(raw, 0xFF, sizeof raw);
        put32(raw + 0, 0x300u);
        raw[12] = 1u;
        put32(raw + 20, 'w');
        CHECK(qs_host_sdl_inject_event(&h, raw, 56u) == 1);
        CHECK(h.input.keys['W'] == 1u);
        put32(raw + 0, 0x301u);
        raw[12] = 0u;
        CHECK(qs_host_sdl_inject_event(&h, raw, 56u) == 1);
        CHECK(h.input.keys['W'] == 0u);
        /* Mouse button: button at +16, state +17, clicks +18 (padding +19). */
        memset(raw, 0xFF, sizeof raw);
        put32(raw + 0, 0x401u);
        raw[16] = 1u;
        raw[17] = 1u;
        raw[18] = 1u;
        put32(raw + 20, 20u);
        put32(raw + 24, 10u);
        CHECK(qs_host_sdl_inject_event(&h, raw, 56u) == 1);
        CHECK(h.input.mouse_buttons[0] == 1u);
        put32(raw + 0, 0x402u);
        raw[17] = 0u;
        CHECK(qs_host_sdl_inject_event(&h, raw, 56u) == 1);
        CHECK(h.input.mouse_buttons[0] == 0u);
    }
    /* Pointer -> guest touch bridge (synthetic window + view). */
    {
        uint32_t win = qs_foundation_make_view(&h.foundation, "UIWindow", 0u,
                                               0.0f, 0.0f, 480.0f, 320.0f);
        uint32_t view = qs_foundation_make_view(&h.foundation, "QsGLView", win,
                                                0.0f, 0.0f, 480.0f, 320.0f);
        uint8_t raw[56];
        uint32_t t0;
        int k;
        CHECK(win != 0u && view != 0u);
        h.foundation.key_window = win;
        memset(raw, 0, sizeof raw);
        put32(raw + 0, 0x200u);
        raw[12] = 12u; /* focus gained */
        CHECK(qs_host_sdl_inject_event(&h, raw, 56u) == 1);
        h.input.cursor_x = 40.0f;
        h.input.cursor_y = 20.0f;
        h.input.mouse_buttons[0] = 1u;
        t0 = h.foundation.touches_delivered;
        CHECK(qs_host_sdl_bridge_input(&h) == 1);
        CHECK(h.foundation.touches_delivered == t0 + 1u);
        CHECK(h.foundation.last_touch_phase == 0u);
        CHECK(h.foundation.last_touch_target != 0u);
        h.input.cursor_x = 50.0f;
        CHECK(qs_host_sdl_bridge_input(&h) == 1);
        CHECK(h.foundation.last_touch_phase == 1u);
        CHECK(qs_host_sdl_bridge_input(&h) == 0); /* no move, no repeat */
        h.input.mouse_buttons[0] = 0u;
        CHECK(qs_host_sdl_bridge_input(&h) == 1);
        CHECK(h.foundation.last_touch_phase == 2u);
        /* Captured cursor (gameplay): keyboard move actions drive the
         * virtual stick touch (begins at the stick base, moves with input). */
        CHECK(qs_input_set_cursor_captured(&h.input, 1) == QS_OK);
        h.input.mouse_buttons[0] = 1u;
        CHECK(qs_host_sdl_bridge_input(&h) == 0);
        h.input.mouse_buttons[0] = 0u;
        qs_input_set_key(&h.input, 'W', 1);
        qs_input_update(&h.input);
        CHECK(qs_input_action_down(&h.input, QS_ACT_MOVE_FWD) == 1);
        CHECK(qs_host_sdl_bridge_input(&h) == 2); /* began at base + moved */
        CHECK(h.foundation.last_touch_phase == 1u);
        CHECK(h.foundation.last_touch_target == view);
        CHECK(qs_host_sdl_bridge_input(&h) == 0); /* held, no new move */
        qs_input_set_key(&h.input, 'W', 0);
        qs_input_update(&h.input);
        CHECK(qs_host_sdl_bridge_input(&h) == 1); /* ended */
        CHECK(h.foundation.last_touch_phase == 2u);
        /* Mouse look in captured mode drags on the right half from the look
         * base (the first move must not jump to the clamp corner). */
        qs_input_mouse_move(&h.input, 10.0f, 0.0f);
        qs_input_update(&h.input);
        CHECK(qs_input_action_axis(&h.input, QS_ACT_LOOK_X) > 0.5f);
        CHECK(qs_host_sdl_bridge_input(&h) == 2);
        CHECK(h.foundation.last_touch_phase == 1u);
        CHECK(h.foundation.last_touch_target == view);
        CHECK(h.foundation.last_touch_x > 369.0f &&
              h.foundation.last_touch_x < 371.0f);
        CHECK(h.foundation.last_touch_y > 159.0f &&
              h.foundation.last_touch_y < 161.0f);
        qs_input_update(&h.input);
        for (k = 0; k < 5; k++) {
            CHECK(qs_host_sdl_bridge_input(&h) == 0);
        }
        CHECK(qs_host_sdl_bridge_input(&h) == 1); /* look drag ended */
        CHECK(h.foundation.last_touch_phase == 2u);
        /* The stick touch uses its own slot and no longer interrupts an
         * active look drag; a later look starts again from the look base. */
        qs_input_mouse_move(&h.input, 6.0f, 0.0f);
        qs_input_update(&h.input);
        CHECK(qs_host_sdl_bridge_input(&h) == 2); /* look began + moved */
        CHECK(h.foundation.last_touch_phase == 1u);
        CHECK(h.foundation.active_touches[1] != 0u);
        qs_input_set_key(&h.input, 'W', 1);
        qs_input_update(&h.input);
        CHECK(qs_host_sdl_bridge_input(&h) == 2); /* stick began + moved */
        CHECK(h.foundation.last_touch_phase == 1u);
        CHECK(h.foundation.last_touch_x > 59.0f &&
              h.foundation.last_touch_x < 61.0f);
        CHECK(h.foundation.last_touch_y > 236.0f &&
              h.foundation.last_touch_y < 238.0f);
        CHECK(h.foundation.active_touches[0] != 0u &&
              h.foundation.active_touches[1] != 0u);
        qs_input_set_key(&h.input, 'W', 0);
        qs_input_update(&h.input);
        CHECK(qs_host_sdl_bridge_input(&h) == 1); /* stick ended */
        CHECK(h.foundation.last_touch_phase == 2u);
        CHECK(h.foundation.active_touches[0] == 0u);
        CHECK(h.foundation.active_touches[1] != 0u);
        /* The W key-down and key-up bridge calls above already counted as
         * look-drag idle frames 1 and 2. Frames 3-5 return 0; frame 6 ends
         * the touch. */
        for (k = 0; k < 3; k++) {
            CHECK(qs_host_sdl_bridge_input(&h) == 0);
        }
        CHECK(h.foundation.active_touches[1] != 0u);
        CHECK(qs_host_sdl_bridge_input(&h) == 1); /* look drag ended on frame 6 */
        CHECK(h.foundation.last_touch_phase == 2u);
        qs_input_mouse_move(&h.input, 10.0f, 0.0f);
        qs_input_update(&h.input);
        CHECK(qs_host_sdl_bridge_input(&h) == 2); /* look begins at base */
        CHECK(h.foundation.last_touch_x > 369.0f &&
              h.foundation.last_touch_x < 371.0f);
        CHECK(h.foundation.last_touch_y > 159.0f &&
              h.foundation.last_touch_y < 161.0f);
        qs_input_update(&h.input);
        for (k = 0; k < 5; k++) {
            CHECK(qs_host_sdl_bridge_input(&h) == 0);
        }
        CHECK(qs_host_sdl_bridge_input(&h) == 1);
        CHECK(h.foundation.last_touch_phase == 2u);
        /* Pause action (Esc/Start): taps the HUD pause icon, then releases
         * cursor capture so menu clicks use the pointer. */
        set_env("QS_SDL_PAUSE_X", "17");
        set_env("QS_SDL_PAUSE_Y", "15");
        qs_input_set_key(&h.input, QS_KEY_ESCAPE, 1);
        qs_input_update(&h.input);
        CHECK(qs_input_action_just_pressed(&h.input, QS_ACT_PAUSE) == 1);
        CHECK(qs_host_sdl_bridge_input(&h) == 1);
        CHECK(h.foundation.last_touch_phase == 0u);
        CHECK(h.foundation.last_touch_x > 16.0f &&
              h.foundation.last_touch_x < 18.0f);
        CHECK(h.foundation.last_touch_y > 14.0f &&
              h.foundation.last_touch_y < 16.0f);
        CHECK(h.input.cursor_captured == 0);
        qs_input_set_key(&h.input, QS_KEY_ESCAPE, 0);
        qs_input_update(&h.input);
        CHECK(qs_host_sdl_bridge_input(&h) == 1);
        CHECK(h.foundation.last_touch_phase == 2u);
        CHECK(h.foundation.last_touch_x > 16.0f &&
              h.foundation.last_touch_x < 18.0f);
        CHECK(qs_host_sdl_bridge_input(&h) == 0);
        CHECK(qs_input_set_cursor_captured(&h.input, 1) == QS_OK);
        /* Pausing while movement and camera touches are active ends both
         * touches before cursor capture is released. */
        qs_input_set_key(&h.input, 'W', 1);
        qs_input_update(&h.input);
        CHECK(qs_host_sdl_bridge_input(&h) == 2); /* stick began + moved */
        qs_input_mouse_move(&h.input, 6.0f, 0.0f);
        qs_input_update(&h.input);
        CHECK(qs_host_sdl_bridge_input(&h) == 2); /* look began + moved */
        CHECK(h.foundation.active_touches[0] != 0u);
        CHECK(h.foundation.active_touches[1] != 0u);
        qs_input_set_key(&h.input, QS_KEY_ESCAPE, 1);
        qs_input_update(&h.input);
        CHECK(qs_input_action_just_pressed(&h.input, QS_ACT_PAUSE) == 1);
        CHECK(qs_host_sdl_bridge_input(&h) == 3); /* stick end + look end + pause */
        CHECK(h.foundation.active_touches[0] == 0u);
        CHECK(h.foundation.active_touches[1] == 0u);
        CHECK(h.foundation.last_touch_phase == 0u);
        CHECK(h.foundation.last_touch_x > 16.0f &&
              h.foundation.last_touch_x < 18.0f);
        CHECK(h.foundation.last_touch_y > 14.0f &&
              h.foundation.last_touch_y < 16.0f);
        CHECK(h.input.cursor_captured == 0);
        qs_input_set_key(&h.input, 'W', 0);
        qs_input_set_key(&h.input, QS_KEY_ESCAPE, 0);
        qs_input_update(&h.input);
        CHECK(qs_host_sdl_bridge_input(&h) == 1); /* pause tap ended */
        CHECK(h.foundation.last_touch_phase == 2u);
        CHECK(qs_host_sdl_bridge_input(&h) == 0);
        CHECK(qs_input_set_cursor_captured(&h.input, 1) == QS_OK);
        /* Fire/attack action: left mouse (and RT) holds a touch at the
         * configured HUD button, and releases it when the button is up. */
        set_env("QS_SDL_FIRE_X", "430");
        set_env("QS_SDL_FIRE_Y", "280");
        qs_input_set_mouse_button(&h.input, 0u, 1);
        qs_input_update(&h.input);
        CHECK(qs_input_action_down(&h.input, QS_ACT_FIRE) == 1);
        CHECK(qs_host_sdl_bridge_input(&h) == 1);
        CHECK(h.foundation.last_touch_phase == 0u);
        CHECK(h.foundation.last_touch_x > 429.0f &&
              h.foundation.last_touch_x < 431.0f);
        CHECK(h.foundation.last_touch_y > 279.0f &&
              h.foundation.last_touch_y < 281.0f);
        CHECK(qs_host_sdl_bridge_input(&h) == 0);
        qs_input_set_mouse_button(&h.input, 0u, 0);
        qs_input_update(&h.input);
        CHECK(qs_host_sdl_bridge_input(&h) == 1);
        CHECK(h.foundation.last_touch_phase == 2u);
        /* Simultaneous move (steer) + fire (gas pedal) hold two distinct
         * touch slots and deliver together. */
        qs_input_set_key(&h.input, 'D', 1);
        qs_input_set_mouse_button(&h.input, 0u, 1);
        qs_input_update(&h.input);
        CHECK(qs_host_sdl_bridge_input(&h) == 3); /* stick x2 + action */
        CHECK(h.foundation.active_touches[0] != 0u);
        CHECK(h.foundation.active_touches[2] != 0u);
        CHECK(h.foundation.last_touch_phase == 0u);
        CHECK(h.foundation.last_touch_x > 429.0f &&
              h.foundation.last_touch_x < 431.0f);
        CHECK(h.foundation.last_touch_y > 279.0f &&
              h.foundation.last_touch_y < 281.0f);
        CHECK(qs_host_sdl_bridge_input(&h) == 0);
        qs_input_set_key(&h.input, 'D', 0);
        qs_input_set_mouse_button(&h.input, 0u, 0);
        qs_input_update(&h.input);
        CHECK(qs_host_sdl_bridge_input(&h) == 2); /* stick + action ended */
        CHECK(h.foundation.active_touches[0] == 0u);
        CHECK(h.foundation.active_touches[2] == 0u);
        set_env("QS_SDL_FIRE_X", "");
        set_env("QS_SDL_FIRE_Y", "");
        /* Gamepad left stick drives the same move actions and stick touch. */
        qs_input_set_gamepad_connected(&h.input, 1);
        qs_input_set_gamepad_axis(&h.input, QS_PAD_AXIS_LX, 1.0f);
        qs_input_update(&h.input);
        CHECK(qs_input_action_down(&h.input, QS_ACT_MOVE_RIGHT) == 1);
        CHECK(qs_host_sdl_bridge_input(&h) == 2);
        CHECK(h.foundation.last_touch_phase == 1u);
        qs_input_set_gamepad_axis(&h.input, QS_PAD_AXIS_LX, 0.0f);
        qs_input_update(&h.input);
        CHECK(qs_host_sdl_bridge_input(&h) == 1);
        qs_input_set_gamepad_connected(&h.input, 0);
        qs_input_update(&h.input);
        CHECK(qs_input_set_cursor_captured(&h.input, 0) == QS_OK);
        h.foundation.key_window = 0u;
    }
    /* Synthetic SDL2 event push helpers (needs SDL_PushEvent). */
    {
        uint32_t ev0 = qs_host_sdl_event_count(&h);
        int pushed = qs_host_sdl_push_mouse_motion(&h, 10, 10, 0, 0, 0u);
        pushed += qs_host_sdl_push_mouse_button(&h, 10, 10, 1u, 1);
        pushed += qs_host_sdl_push_mouse_button(&h, 10, 10, 1u, 0);
        pushed += qs_host_sdl_push_key(&h, 'w', 1);
        pushed += qs_host_sdl_push_key(&h, 'w', 0);
        pushed += qs_host_sdl_push_focus(&h, 1);
        if (pushed > 0) {
            CHECK(qs_host_sdl_pump(&h) == 1);
            CHECK(qs_host_sdl_event_count(&h) >= ev0 + (uint32_t)pushed);
        } else {
            printf("qs_host_sdl_tests: SDL_PushEvent unavailable; push skipped\n");
        }
    }
    /* Audio: when the dummy device opens, pump refills the queue/clock. */
    if (qs_host_sdl_audio_active(&h)) {
        /* The earlier pump already refilled the device queue and clock. */
        CHECK(qs_audio_clock_frames(&h.audio) > 0u);
        CHECK(h.audio.render_calls > 0u &&
              h.audio.rendered_audio_frames > 0u);
        CHECK(h.audio_device.pump_calls > 0u);
        CHECK(h.audio_device.chunks_queued > 0u);
        CHECK(h.audio_device.frames_queued > 0u);
        CHECK(h.audio_device.queue_failures == 0u);
        qs_host_sdl_audio_close(&h);
        CHECK(!qs_host_sdl_audio_active(&h));
        CHECK(!h.audio_device.opened);
        CHECK(qs_host_sdl_audio_device_open(&h) == QS_OK);
        CHECK(qs_host_sdl_audio_active(&h));
        CHECK(h.audio_device.opened == 1);
        qs_host_sdl_audio_close(&h);
        CHECK(!h.audio_device.opened);
        CHECK(qs_host_sdl_audio_open(&h) == QS_OK);
        CHECK(qs_host_sdl_audio_active(&h));
        CHECK(h.audio_device.opened == 1);
    } else {
        printf("qs_host_sdl_tests: dummy audio device unavailable (%s); audio skipped\n",
               qs_host_sdl_last_error(&h));
    }
    qs_host_sdl_set_audio(&h, 0);
    CHECK(!qs_host_sdl_audio_active(&h));
    CHECK(!h.audio_device.opened);
    qs_host_destroy(&h);
    CHECK(h.sdl == NULL);
    printf("qs_host_sdl_tests: %d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
