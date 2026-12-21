/* Quarkstar input layer (C runtime, Phase 6 / A5, A6, A12).
 * Original code; no game data. */
#include "qs_input.h"

#include "qs_loader.h"

#include <math.h>
#include <string.h>

static void bind_action(QsInput *in, uint32_t action, uint32_t key1,
                        uint32_t key2, int pad_axis, int pad_axis_sign,
                        int pad_button) {
    in->key_bind1[action] = (uint16_t)key1;
    in->key_bind2[action] = (uint16_t)key2;
    in->pad_axis[action] = (int8_t)pad_axis;
    in->pad_axis_sign[action] = (int8_t)pad_axis_sign;
    in->pad_button[action] = (uint8_t)pad_button;
}

void qs_input_default_bindings(QsInput *in) {
    uint32_t i;
    if (in == NULL) {
        return;
    }
    for (i = 0u; i < QS_ACT_COUNT; i++) {
        in->key_bind1[i] = (uint16_t)QS_INPUT_NO_KEY;
        in->key_bind2[i] = (uint16_t)QS_INPUT_NO_KEY;
        in->pad_axis[i] = (int8_t)QS_INPUT_NO_PAD;
        in->pad_axis_sign[i] = 1;
        in->pad_button[i] = (uint8_t)QS_INPUT_NO_PAD;
    }
    bind_action(in, QS_ACT_MOVE_FWD, 'W', QS_KEY_UP, QS_PAD_AXIS_LY, -1,
                QS_INPUT_NO_PAD);
    bind_action(in, QS_ACT_MOVE_BACK, 'S', QS_KEY_DOWN, QS_PAD_AXIS_LY, 1,
                QS_INPUT_NO_PAD);
    bind_action(in, QS_ACT_MOVE_LEFT, 'A', QS_KEY_LEFT, QS_PAD_AXIS_LX, -1,
                QS_INPUT_NO_PAD);
    bind_action(in, QS_ACT_MOVE_RIGHT, 'D', QS_KEY_RIGHT, QS_PAD_AXIS_LX, 1,
                QS_INPUT_NO_PAD);
    bind_action(in, QS_ACT_LOOK_X, QS_INPUT_NO_KEY, QS_INPUT_NO_KEY,
                QS_PAD_AXIS_RX, 1, QS_INPUT_NO_PAD);
    bind_action(in, QS_ACT_LOOK_Y, QS_INPUT_NO_KEY, QS_INPUT_NO_KEY,
                QS_PAD_AXIS_RY, 1, QS_INPUT_NO_PAD);
    bind_action(in, QS_ACT_FIRE, QS_KEY_MOUSE_LEFT, QS_INPUT_NO_KEY,
                QS_PAD_AXIS_RT, 1, QS_INPUT_NO_PAD);
    bind_action(in, QS_ACT_AIM, QS_KEY_MOUSE_RIGHT, QS_INPUT_NO_KEY,
                QS_PAD_AXIS_LT, 1, QS_INPUT_NO_PAD);
    bind_action(in, QS_ACT_SPRINT, QS_KEY_SHIFT, QS_INPUT_NO_KEY,
                QS_INPUT_NO_PAD, 1, QS_PAD_LB);
    bind_action(in, QS_ACT_JUMP, QS_KEY_SPACE, QS_INPUT_NO_KEY,
                QS_INPUT_NO_PAD, 1, QS_PAD_A);
    bind_action(in, QS_ACT_INTERACT, 'E', QS_INPUT_NO_KEY, QS_INPUT_NO_PAD, 1,
                QS_PAD_Y);
    bind_action(in, QS_ACT_RELOAD, 'R', QS_INPUT_NO_KEY, QS_INPUT_NO_PAD, 1,
                QS_PAD_X);
    bind_action(in, QS_ACT_CYCLE_WEAPON, 'Q', QS_KEY_MOUSE_MIDDLE,
                QS_INPUT_NO_PAD, 1, QS_PAD_RB);
    bind_action(in, QS_ACT_MAP, 'M', QS_INPUT_NO_KEY, QS_INPUT_NO_PAD, 1,
                QS_PAD_BACK);
    bind_action(in, QS_ACT_PAUSE, QS_KEY_ESCAPE, QS_INPUT_NO_KEY,
                QS_INPUT_NO_PAD, 1, QS_PAD_START);
    bind_action(in, QS_ACT_CAMERA, 'C', QS_INPUT_NO_KEY, QS_INPUT_NO_PAD, 1,
                QS_PAD_LS);
    bind_action(in, QS_ACT_HORN, 'H', QS_INPUT_NO_KEY, QS_INPUT_NO_PAD, 1,
                QS_PAD_DPAD_LEFT);
    bind_action(in, QS_ACT_EXTRA, QS_KEY_TAB, QS_INPUT_NO_KEY, QS_INPUT_NO_PAD,
                1, QS_PAD_DPAD_RIGHT);
}

void qs_input_init(QsInput *in) {
    if (in == NULL) {
        return;
    }
    memset(in, 0, sizeof *in);
    in->initialized = 1;
    in->sensitivity = 1.0f;
    in->deadzone = 0.25f;
    in->invert_y = 0;
    in->logical_width = 480u;
    in->logical_height = 320u;
    qs_input_default_bindings(in);
}

void qs_input_destroy(QsInput *in) {
    if (in != NULL) {
        memset(in, 0, sizeof *in);
    }
}

void qs_input_set_key(QsInput *in, uint32_t key, int down) {
    if (in == NULL || key >= QS_INPUT_MAX_KEYS) {
        return;
    }
    in->keys[key] = down != 0 ? 1u : 0u;
}

void qs_input_set_mouse_button(QsInput *in, uint32_t button, int down) {
    if (in == NULL || button >= QS_INPUT_MAX_MOUSE_BUTTONS) {
        return;
    }
    in->mouse_buttons[button] = down != 0 ? 1u : 0u;
    if (button == 0u) {
        in->keys[QS_KEY_MOUSE_LEFT] = down != 0 ? 1u : 0u;
    } else if (button == 1u) {
        in->keys[QS_KEY_MOUSE_RIGHT] = down != 0 ? 1u : 0u;
    } else if (button == 2u) {
        in->keys[QS_KEY_MOUSE_MIDDLE] = down != 0 ? 1u : 0u;
    }
}

void qs_input_mouse_move(QsInput *in, float dx, float dy) {
    if (in == NULL) {
        return;
    }
    in->pending_dx += dx;
    in->pending_dy += dy;
    if (dx != 0.0f || dy != 0.0f) {
        /* Absolute cursor tracking only applies when not captured. */
        if (!in->cursor_captured) {
            in->cursor_x += dx;
            in->cursor_y += dy;
        }
    }
}

void qs_input_set_gamepad_connected(QsInput *in, int connected) {
    if (in == NULL) {
        return;
    }
    connected = connected != 0 ? 1 : 0;
    if (connected != in->gamepad_connected) {
        in->gamepad_hotplug_events++;
    }
    in->gamepad_connected = connected;
    if (!connected) {
        memset(in->pad_axes, 0, sizeof in->pad_axes);
        memset(in->pad_buttons, 0, sizeof in->pad_buttons);
    }
}

void qs_input_set_gamepad_axis(QsInput *in, uint32_t axis, float value) {
    if (in == NULL || axis >= QS_INPUT_MAX_PAD_AXES) {
        return;
    }
    if (value < -1.0f) {
        value = -1.0f;
    }
    if (value > 1.0f) {
        value = 1.0f;
    }
    in->pad_axes[axis] = value;
}

void qs_input_set_gamepad_button(QsInput *in, uint32_t button, int down) {
    if (in == NULL || button >= QS_INPUT_MAX_PAD_BUTTONS) {
        return;
    }
    in->pad_buttons[button] = down != 0 ? 1u : 0u;
}

static float apply_deadzone(float v, float deadzone) {
    float mag = fabsf(v);
    float scaled;
    if (mag <= deadzone) {
        return 0.0f;
    }
    scaled = (mag - deadzone) / (1.0f - deadzone);
    if (scaled > 1.0f) {
        scaled = 1.0f;
    }
    return v < 0.0f ? -scaled : scaled;
}

void qs_input_update(QsInput *in) {
    uint32_t a;
    float look_x = 0.0f, look_y = 0.0f;
    if (in == NULL) {
        return;
    }
    /* Mouse look: movement deltas feed LOOK_X / LOOK_Y (scaled by sensitivity,
     * Y optionally inverted). This path only applies while the cursor is
     * captured; menus use absolute cursor -> touch instead. */
    if (in->cursor_captured) {
        look_x = in->pending_dx * in->sensitivity;
        look_y = in->pending_dy * in->sensitivity;
        if (in->invert_y) {
            look_y = -look_y;
        }
    }
    in->mouse_dx = in->cursor_captured ? in->pending_dx : 0.0f;
    in->mouse_dy = in->cursor_captured ? in->pending_dy : 0.0f;
    in->pending_dx = 0.0f;
    in->pending_dy = 0.0f;

    for (a = 0u; a < QS_ACT_COUNT; a++) {
        float state = 0.0f;
        float prev = in->prev_state[a];
        if (a == QS_ACT_LOOK_X || a == QS_ACT_LOOK_Y) {
            state = a == QS_ACT_LOOK_X ? look_x : look_y;
            if (in->gamepad_connected) {
                int8_t ax = in->pad_axis[a];
                int sign = in->pad_axis_sign[a];
                if (ax >= 0 && ax < (int8_t)QS_INPUT_MAX_PAD_AXES) {
                    float v = apply_deadzone(in->pad_axes[ax], in->deadzone) *
                              (float)sign;
                    if (a == QS_ACT_LOOK_Y && in->invert_y) {
                        v = -v;
                    }
                    state += v;
                }
            }
        } else {
            uint32_t k1 = in->key_bind1[a], k2 = in->key_bind2[a];
            if (k1 < QS_INPUT_MAX_KEYS && in->keys[k1]) {
                state = 1.0f;
            }
            if (k2 < QS_INPUT_MAX_KEYS && in->keys[k2]) {
                state = 1.0f;
            }
            if (in->gamepad_connected) {
                uint8_t pb = in->pad_button[a];
                int8_t ax = in->pad_axis[a];
                if (pb < QS_INPUT_MAX_PAD_BUTTONS && in->pad_buttons[pb]) {
                    state = 1.0f;
                }
                if (ax >= 0 && ax < (int8_t)QS_INPUT_MAX_PAD_AXES) {
                    float v = in->pad_axes[ax];
                    if (ax == QS_PAD_AXIS_LT || ax == QS_PAD_AXIS_RT) {
                        if (v > 0.0f) {
                            state = v > state ? v : state;
                        }
                    } else {
                        float d = apply_deadzone(v, in->deadzone) *
                                  (float)in->pad_axis_sign[a];
                        if (fabsf(d) > fabsf(state)) {
                            state = d;
                        }
                    }
                }
            }
        }
        in->action_state[a] = state;
        in->down[a] = state > 0.5f ? 1u : 0u;
        in->just_pressed[a] =
            (state > 0.5f && prev <= 0.5f) ? 1u : 0u;
        in->just_released[a] =
            (state <= 0.5f && prev > 0.5f) ? 1u : 0u;
        in->prev_state[a] = state;
    }
    in->frames++;
}

void qs_input_end_frame(QsInput *in) {
    if (in == NULL) {
        return;
    }
    memset(in->just_pressed, 0, sizeof in->just_pressed);
    memset(in->just_released, 0, sizeof in->just_released);
    in->mouse_dx = 0.0f;
    in->mouse_dy = 0.0f;
    in->pending_dx = 0.0f;
    in->pending_dy = 0.0f;
    in->mouse_wheel = 0.0f;
}

int qs_input_action_down(const QsInput *in, uint32_t action) {
    if (in == NULL || action >= QS_ACT_COUNT) {
        return 0;
    }
    return in->down[action] != 0u ? 1 : 0;
}

int qs_input_action_just_pressed(const QsInput *in, uint32_t action) {
    if (in == NULL || action >= QS_ACT_COUNT) {
        return 0;
    }
    return in->just_pressed[action] != 0u ? 1 : 0;
}

int qs_input_action_just_released(const QsInput *in, uint32_t action) {
    if (in == NULL || action >= QS_ACT_COUNT) {
        return 0;
    }
    return in->just_released[action] != 0u ? 1 : 0;
}

float qs_input_action_axis(const QsInput *in, uint32_t action) {
    if (in == NULL || action >= QS_ACT_COUNT) {
        return 0.0f;
    }
    return in->action_state[action];
}

int qs_input_set_binding(QsInput *in, uint32_t action, uint32_t key1,
                         uint32_t key2) {
    if (in == NULL || action >= QS_ACT_COUNT || key1 >= QS_INPUT_MAX_KEYS ||
        (key2 != QS_INPUT_NO_KEY && key2 >= QS_INPUT_MAX_KEYS)) {
        return QS_ERR_RANGE;
    }
    in->key_bind1[action] = (uint16_t)key1;
    in->key_bind2[action] = (uint16_t)key2;
    return QS_OK;
}

int qs_input_set_gamepad_binding(QsInput *in, uint32_t action, int axis,
                                 int axis_sign, int button) {
    if (in == NULL || action >= QS_ACT_COUNT ||
        axis >= (int)QS_INPUT_MAX_PAD_AXES ||
        button >= (int)QS_INPUT_MAX_PAD_BUTTONS) {
        return QS_ERR_RANGE;
    }
    in->pad_axis[action] = (int8_t)axis;
    in->pad_axis_sign[action] = (int8_t)(axis_sign < 0 ? -1 : 1);
    in->pad_button[action] = (uint8_t)button;
    return QS_OK;
}

int qs_input_set_sensitivity(QsInput *in, float sensitivity) {
    if (in == NULL || sensitivity < 0.05f || sensitivity > 20.0f) {
        return QS_ERR_RANGE;
    }
    in->sensitivity = sensitivity;
    return QS_OK;
}

int qs_input_set_deadzone(QsInput *in, float deadzone) {
    if (in == NULL || deadzone < 0.0f || deadzone >= 1.0f) {
        return QS_ERR_RANGE;
    }
    in->deadzone = deadzone;
    return QS_OK;
}

void qs_input_set_invert_y(QsInput *in, int invert) {
    if (in != NULL) {
        in->invert_y = invert != 0 ? 1 : 0;
    }
}

int qs_input_set_cursor_captured(QsInput *in, int captured) {
    if (in == NULL) {
        return QS_ERR_ARG;
    }
    captured = captured != 0 ? 1 : 0;
    if (captured != in->cursor_captured) {
        in->capture_events++;
    }
    in->cursor_captured = captured;
    if (captured) {
        /* Click-to-recapture must not feed the movement of the click frame. */
        in->pending_dx = 0.0f;
        in->pending_dy = 0.0f;
    }
    return QS_OK;
}

void qs_input_focus_lost(QsInput *in) {
    if (in == NULL) {
        return;
    }
    memset(in->keys, 0, sizeof in->keys);
    memset(in->mouse_buttons, 0, sizeof in->mouse_buttons);
    memset(in->pad_axes, 0, sizeof in->pad_axes);
    memset(in->pad_buttons, 0, sizeof in->pad_buttons);
    in->cursor_captured = 0;
    in->pending_dx = 0.0f;
    in->pending_dy = 0.0f;
    in->focus_losses++;
    qs_input_update(in);
}

void qs_input_focus_gained(QsInput *in) {
    if (in == NULL) {
        return;
    }
    in->focus_regains++;
}

void qs_input_set_logical_size(QsInput *in, uint32_t width, uint32_t height) {
    if (in != NULL && width > 0u && height > 0u) {
        in->logical_width = width;
        in->logical_height = height;
    }
}

int qs_input_map_pointer(const QsInput *in, float window_w, float window_h,
                         float px, float py, float *lx_out, float *ly_out) {
    if (in == NULL || lx_out == NULL || ly_out == NULL || window_w <= 0.0f ||
        window_h <= 0.0f) {
        return QS_ERR_ARG;
    }
    *lx_out = px * (float)in->logical_width / window_w;
    *ly_out = py * (float)in->logical_height / window_h;
    return QS_OK;
}

int qs_input_deliver_pointer(QsInput *in, QsFoundation *f, QsCpu *cpu,
                             float window_w, float window_h, float px, float py,
                             uint32_t phase) {
    float lx = 0.0f, ly = 0.0f;
    int st = qs_input_map_pointer(in, window_w, window_h, px, py, &lx, &ly);
    if (st != QS_OK) {
        return st;
    }
    if (f == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    if (phase == 0u) {
        in->cursor_down = 1;
    } else if (phase == 2u || phase == 3u) {
        in->cursor_down = 0;
    }
    in->cursor_x = lx;
    in->cursor_y = ly;
    return qs_foundation_deliver_touch(f, cpu, lx, ly, phase);
}
