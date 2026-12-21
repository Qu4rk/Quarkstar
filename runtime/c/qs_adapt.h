/* Quarkstar PC adaptation policy layer A1-A12 (C runtime, Phase 6 / D-009).
 * Original code; no game data. Holds the default PC policy matrix keyed to a
 * supported executable fingerprint, a small key=value configuration parser,
 * per-adaptation enable switches, policy queries used by the runtime shims and
 * A1-A12 acceptance checks. The documented v1.6.1 executable fingerprint from
 * AGENTS.md §4.4 is the only registered supported fingerprint here.
 */
#ifndef QS_ADAPT_H
#define QS_ADAPT_H

#include <stdint.h>

#define QS_ADAPT_A1 1u
#define QS_ADAPT_A2 2u
#define QS_ADAPT_A3 3u
#define QS_ADAPT_A4 4u
#define QS_ADAPT_A5 5u
#define QS_ADAPT_A6 6u
#define QS_ADAPT_A7 7u
#define QS_ADAPT_A8 8u
#define QS_ADAPT_A9 9u
#define QS_ADAPT_A10 10u
#define QS_ADAPT_A11 11u
#define QS_ADAPT_A12 12u
#define QS_ADAPT_COUNT 12u
#define QS_ADAPT_ALL_MASK 0x0FFFu
#define QS_ADAPT_CONFIG_MAX 4096u

typedef struct QsAdapt {
    int initialized;
    char fingerprint[65];
    int fingerprint_supported;
    uint32_t enabled_mask;
    uint32_t config_mask;
    float sensitivity;
    int invert_y;
    float deadzone;
    int fullscreen;
    int resizable;
    int auto_pause_on_focus_loss;
    int in_gameplay;
    int touch_hud_hidden;
    int key_hints_enabled;
    uint32_t hud_updates;
    int native_text_entry;
    int rate_prompt;
    uint32_t max_backups;
    uint32_t screen_width;
    uint32_t screen_height;
    char device_model[64];
    int check_passed[QS_ADAPT_COUNT];
    uint32_t checks_run;
    uint32_t config_lines;
    uint32_t config_unknown_keys;
    uint32_t config_errors;
    char last_error[128];
} QsAdapt;

void qs_adapt_init(QsAdapt *a, const char *fingerprint);
/* Parse key=value configuration lines:
 *   adapt.a1 .. adapt.a12 = on|off
 *   sensitivity=1.0 invert_y=0 deadzone=0.25 fullscreen=1 resizable=1
 *   auto_pause=1 native_text_entry=1 rate_prompt=0 max_backups=3 key_hints=0
 *   screen=1280x720 device_model=Desktop-PC
 * Unknown keys are counted, not fatal. Returns QS_OK or QS_ERR_ARG. */
int qs_adapt_load_config(QsAdapt *a, const char *text);

int qs_adapt_enabled(const QsAdapt *a, uint32_t id);
int qs_adapt_set_enabled(QsAdapt *a, uint32_t id, int on);

/* Policy queries used by runtime shims. */
int qs_adapt_allow_store(const QsAdapt *a);
int qs_adapt_allow_gamecenter(const QsAdapt *a);
int qs_adapt_allow_ads(const QsAdapt *a);
int qs_adapt_allow_network(const QsAdapt *a);
int qs_adapt_allow_external_links(const QsAdapt *a);
int qs_adapt_allow_push(const QsAdapt *a);
int qs_adapt_adaptive_hud(const QsAdapt *a);
/* A5/A12 HUD state: touch controls hide during gameplay while menus keep
 * pointer/touch input; optional key hints require gameplay + A5 + A12. */
void qs_adapt_set_gameplay(QsAdapt *a, int in_gameplay);
int qs_adapt_in_gameplay(const QsAdapt *a);
int qs_adapt_touch_hud_hidden(const QsAdapt *a);
void qs_adapt_set_key_hints(QsAdapt *a, int enabled);
int qs_adapt_key_hints_enabled(const QsAdapt *a);
int qs_adapt_auto_pause(const QsAdapt *a);
int qs_adapt_preserve_cadence(const QsAdapt *a);
int qs_adapt_local_saves(const QsAdapt *a);
int qs_adapt_grant_nonconsumable(const QsAdapt *a);
/* Never fabricate consumable currency (A1): always 0. */
int qs_adapt_mint_consumable(void);
float qs_adapt_safe_area_inset(const QsAdapt *a);
const char *qs_adapt_device_model(const QsAdapt *a);

/* Evaluate A1-A12 acceptance checks against the active policy. Returns the
 * number of passing checks and fills check_passed[0..11]. */
int qs_adapt_run_checks(QsAdapt *a);

#endif
