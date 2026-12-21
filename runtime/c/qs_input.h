/* Quarkstar input layer (C runtime, Phase 6 / A5, A6, A12).
 * Original code; no game data. Keyboard/mouse/gamepad state mapped to the
 * default PC bindings from AGENTS.md §5.15, per-action rebinding, sensitivity,
 * deadzone, Y-invert, cursor capture/release, focus-loss release-all, controller
 * hot-plug and cursor -> touch translation into the UIKit responder chain.
 */
#ifndef QS_INPUT_H
#define QS_INPUT_H

#include <stdint.h>

#include "qs_foundation.h"

#define QS_INPUT_MAX_KEYS 512u
#define QS_INPUT_MAX_MOUSE_BUTTONS 8u
#define QS_INPUT_MAX_PAD_AXES 6u
#define QS_INPUT_MAX_PAD_BUTTONS 16u

typedef enum QsInputAction {
    QS_ACT_MOVE_FWD = 0,
    QS_ACT_MOVE_BACK,
    QS_ACT_MOVE_LEFT,
    QS_ACT_MOVE_RIGHT,
    QS_ACT_LOOK_X,
    QS_ACT_LOOK_Y,
    QS_ACT_FIRE,
    QS_ACT_AIM,
    QS_ACT_SPRINT,
    QS_ACT_JUMP,
    QS_ACT_INTERACT,
    QS_ACT_RELOAD,
    QS_ACT_CYCLE_WEAPON,
    QS_ACT_MAP,
    QS_ACT_PAUSE,
    QS_ACT_CAMERA,
    QS_ACT_HORN,
    QS_ACT_EXTRA,
    QS_ACT_COUNT
} QsInputAction;

/* Printable ASCII keys use their ASCII code (A-Z 65..90, 0-9 48..57). */
#define QS_KEY_ESCAPE 256u
#define QS_KEY_TAB 257u
#define QS_KEY_ENTER 258u
#define QS_KEY_SPACE 259u
#define QS_KEY_SHIFT 260u
#define QS_KEY_CTRL 261u
#define QS_KEY_ALT 262u
#define QS_KEY_UP 263u
#define QS_KEY_DOWN 264u
#define QS_KEY_LEFT 265u
#define QS_KEY_RIGHT 266u
#define QS_KEY_MOUSE_LEFT 270u
#define QS_KEY_MOUSE_RIGHT 271u
#define QS_KEY_MOUSE_MIDDLE 272u

#define QS_PAD_A 0
#define QS_PAD_B 1
#define QS_PAD_X 2
#define QS_PAD_Y 3
#define QS_PAD_LB 4
#define QS_PAD_RB 5
#define QS_PAD_BACK 6
#define QS_PAD_START 7
#define QS_PAD_LS 8
#define QS_PAD_RS 9
#define QS_PAD_DPAD_UP 10
#define QS_PAD_DPAD_DOWN 11
#define QS_PAD_DPAD_LEFT 12
#define QS_PAD_DPAD_RIGHT 13

#define QS_PAD_AXIS_LX 0
#define QS_PAD_AXIS_LY 1
#define QS_PAD_AXIS_RX 2
#define QS_PAD_AXIS_RY 3
#define QS_PAD_AXIS_LT 4
#define QS_PAD_AXIS_RT 5

#define QS_INPUT_NO_KEY 0xFFFFu
#define QS_INPUT_NO_PAD 0xFF

typedef struct QsInput {
    int initialized;
    uint8_t keys[QS_INPUT_MAX_KEYS];
    uint8_t mouse_buttons[QS_INPUT_MAX_MOUSE_BUTTONS];
    int gamepad_connected;
    uint32_t gamepad_hotplug_events;
    float pad_axes[QS_INPUT_MAX_PAD_AXES];
    uint8_t pad_buttons[QS_INPUT_MAX_PAD_BUTTONS];
    uint16_t key_bind1[QS_ACT_COUNT];
    uint16_t key_bind2[QS_ACT_COUNT];
    int8_t pad_axis[QS_ACT_COUNT];
    int8_t pad_axis_sign[QS_ACT_COUNT];
    uint8_t pad_button[QS_ACT_COUNT];
    float action_state[QS_ACT_COUNT];
    float prev_state[QS_ACT_COUNT];
    uint8_t down[QS_ACT_COUNT];
    uint8_t just_pressed[QS_ACT_COUNT];
    uint8_t just_released[QS_ACT_COUNT];
    float sensitivity;
    float deadzone;
    int invert_y;
    int cursor_captured;
    float cursor_x;
    float cursor_y;
    int cursor_down;
    float mouse_dx;
    float mouse_dy;
    float pending_dx;
    float pending_dy;
    float mouse_wheel; /* accumulated wheel notches for the current frame */
    uint32_t logical_width;
    uint32_t logical_height;
    uint32_t capture_events;
    uint32_t focus_losses;
    uint32_t focus_regains;
    uint64_t frames;
} QsInput;

void qs_input_init(QsInput *in);
void qs_input_destroy(QsInput *in);
/* Apply the default PC bindings (AGENTS.md §5.15). */
void qs_input_default_bindings(QsInput *in);

/* Physical input events. key uses printable ASCII or QS_KEY_* (including the
 * mouse buttons represented as keys); mouse buttons also have a dedicated
 * setter for convenience. */
void qs_input_set_key(QsInput *in, uint32_t key, int down);
void qs_input_set_mouse_button(QsInput *in, uint32_t button, int down);
void qs_input_mouse_move(QsInput *in, float dx, float dy);
void qs_input_set_gamepad_connected(QsInput *in, int connected);
void qs_input_set_gamepad_axis(QsInput *in, uint32_t axis, float value);
void qs_input_set_gamepad_button(QsInput *in, uint32_t button, int down);

/* Recompute actions from physical state; call once per frame before reading. */
void qs_input_update(QsInput *in);
/* Clear per-frame edges and accumulated mouse deltas; call after game update. */
void qs_input_end_frame(QsInput *in);

int qs_input_action_down(const QsInput *in, uint32_t action);
int qs_input_action_just_pressed(const QsInput *in, uint32_t action);
int qs_input_action_just_released(const QsInput *in, uint32_t action);
float qs_input_action_axis(const QsInput *in, uint32_t action);

int qs_input_set_binding(QsInput *in, uint32_t action, uint32_t key1,
                         uint32_t key2);
int qs_input_set_gamepad_binding(QsInput *in, uint32_t action, int axis,
                                 int axis_sign, int button);
int qs_input_set_sensitivity(QsInput *in, float sensitivity);
int qs_input_set_deadzone(QsInput *in, float deadzone);
void qs_input_set_invert_y(QsInput *in, int invert);
int qs_input_set_cursor_captured(QsInput *in, int captured);
/* Focus loss releases every held key/button/axis and the cursor capture. */
void qs_input_focus_lost(QsInput *in);
void qs_input_focus_gained(QsInput *in);
void qs_input_set_logical_size(QsInput *in, uint32_t width, uint32_t height);

/* Map window pixel coordinates to the logical guest view coordinates. */
int qs_input_map_pointer(const QsInput *in, float window_w, float window_h,
                         float px, float py, float *lx_out, float *ly_out);
/* Deliver a cursor position as a guest touch through qs_foundation_deliver_touch
 * (phase: 0 began, 1 moved, 2 ended, 3 cancelled). Menus use this absolute
 * pointer -> touch path while gameplay captures the cursor. */
int qs_input_deliver_pointer(QsInput *in, QsFoundation *f, QsCpu *cpu,
                             float window_w, float window_h, float px, float py,
                             uint32_t phase);

#endif
