/* Quarkstar PC adaptation policy layer A1-A12 (C runtime, Phase 6 / D-009).
 * Original code; no game data. */
#include "qs_adapt.h"

#include "qs_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Documented supported v1.6.1 executable SHA-256 (AGENTS.md §4.4). */
static const char k_known_fingerprint[] =
    "071dc23adfa06b55371dd689da74a6f5b80279e0dbc4b32cf985e732c4ef9d50";

static int is_hex64(const char *s) {
    size_t i;
    if (s == NULL || strlen(s) != 64u) {
        return 0;
    }
    for (i = 0u; i < 64u; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
              (c >= 'A' && c <= 'F'))) {
            return 0;
        }
    }
    return 1;
}

static char lower_char(char c) {
    if (c >= 'A' && c <= 'F') {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

static int eq_nocase(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') {
            ca = (char)(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char)(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

void qs_adapt_init(QsAdapt *a, const char *fingerprint) {
    size_t i;
    if (a == NULL) {
        return;
    }
    memset(a, 0, sizeof *a);
    a->initialized = 1;
    a->enabled_mask = QS_ADAPT_ALL_MASK;
    a->sensitivity = 1.0f;
    a->invert_y = 0;
    a->deadzone = 0.25f;
    a->fullscreen = 0;
    a->resizable = 1;
    a->auto_pause_on_focus_loss = 1;
    a->in_gameplay = 1;
    a->touch_hud_hidden = 1;
    a->key_hints_enabled = 0;
    a->native_text_entry = 1;
    a->rate_prompt = 0;
    a->max_backups = 3u;
    a->screen_width = 1280u;
    a->screen_height = 720u;
    snprintf(a->device_model, sizeof a->device_model, "Quarkstar-PC");
    if (fingerprint != NULL && is_hex64(fingerprint)) {
        for (i = 0u; i < 64u; i++) {
            a->fingerprint[i] = lower_char(fingerprint[i]);
        }
        a->fingerprint[64] = '\0';
        a->fingerprint_supported =
            strcmp(a->fingerprint, k_known_fingerprint) == 0;
    }
}

static int parse_bool(const char *v, int *out) {
    if (eq_nocase(v, "1") || eq_nocase(v, "on") || eq_nocase(v, "true") ||
        eq_nocase(v, "yes") || eq_nocase(v, "enable")) {
        *out = 1;
        return 1;
    }
    if (eq_nocase(v, "0") || eq_nocase(v, "off") || eq_nocase(v, "false") ||
        eq_nocase(v, "no") || eq_nocase(v, "disable")) {
        *out = 0;
        return 1;
    }
    return 0;
}

static void trim_inplace(char *s) {
    size_t n = strlen(s);
    char *start = s;
    while (*start == ' ' || *start == '\t' || *start == '\r') {
        start++;
    }
    if (start != s) {
        memmove(s, start, strlen(start) + 1u);
    }
    n = strlen(s);
    while (n > 0u &&
           (s[n - 1u] == ' ' || s[n - 1u] == '\t' || s[n - 1u] == '\r')) {
        s[--n] = '\0';
    }
}

int qs_adapt_load_config(QsAdapt *a, const char *text) {
    const char *p;
    uint32_t idx = 0u;
    if (a == NULL || text == NULL) {
        return QS_ERR_ARG;
    }
    p = text;
    while (*p != '\0' && idx < QS_ADAPT_CONFIG_MAX) {
        char line[160];
        size_t n = 0u;
        char *eq;
        char *key;
        char *val;

        while (*p != '\0' && *p != '\n' && n + 1u < sizeof line) {
            line[n++] = *p++;
        }
        while (*p != '\0' && *p != '\n') {
            p++;
        }
        if (*p == '\n') {
            p++;
        }
        line[n] = '\0';
        trim_inplace(line);
        if (line[0] == '\0' || line[0] == '#') {
            continue;
        }
        eq = strchr(line, '=');
        if (eq == NULL) {
            a->config_errors++;
            snprintf(a->last_error, sizeof a->last_error,
                     "config line missing '='");
            continue;
        }
        *eq = '\0';
        key = line;
        val = eq + 1;
        trim_inplace(key);
        trim_inplace(val);
        a->config_lines++;
        idx++;
        if (key[0] == '\0' || val[0] == '\0') {
            a->config_errors++;
            snprintf(a->last_error, sizeof a->last_error,
                     "config line has empty key or value");
            continue;
        }
        if ((strncmp(key, "adapt.a", 7u) == 0) ||
            (key[0] == 'a' && key[1] >= '0' && key[1] <= '9')) {
            const char *num = strncmp(key, "adapt.a", 7u) == 0 ? key + 7
                                                              : key + 1;
            char *end = NULL;
            long id = strtol(num, &end, 10);
            int on = 0;
            if (end != num && *end == '\0' && id >= 1 &&
                id <= (long)QS_ADAPT_COUNT && parse_bool(val, &on)) {
                (void)qs_adapt_set_enabled(a, (uint32_t)id, on);
                a->config_mask |= 1u << (uint32_t)(id - 1);
            } else {
                a->config_errors++;
                snprintf(a->last_error, sizeof a->last_error,
                         "bad adaptation switch");
            }
            continue;
        }
        if (strcmp(key, "sensitivity") == 0) {
            char *end = NULL;
            float f = (float)strtod(val, &end);
            if (end != val && *end == '\0' && f >= 0.1f && f <= 10.0f) {
                a->sensitivity = f;
            } else {
                a->config_errors++;
            }
        } else if (strcmp(key, "invert_y") == 0) {
            int on = 0;
            if (parse_bool(val, &on)) {
                a->invert_y = on;
            } else {
                a->config_errors++;
            }
        } else if (strcmp(key, "deadzone") == 0) {
            char *end = NULL;
            float f = (float)strtod(val, &end);
            if (end != val && *end == '\0' && f >= 0.0f && f < 1.0f) {
                a->deadzone = f;
            } else {
                a->config_errors++;
            }
        } else if (strcmp(key, "fullscreen") == 0) {
            int on = 0;
            if (parse_bool(val, &on)) {
                a->fullscreen = on;
            } else {
                a->config_errors++;
            }
        } else if (strcmp(key, "resizable") == 0) {
            int on = 0;
            if (parse_bool(val, &on)) {
                a->resizable = on;
            } else {
                a->config_errors++;
            }
        } else if (strcmp(key, "auto_pause") == 0) {
            int on = 0;
            if (parse_bool(val, &on)) {
                a->auto_pause_on_focus_loss = on;
            } else {
                a->config_errors++;
            }
        } else if (strcmp(key, "native_text_entry") == 0) {
            int on = 0;
            if (parse_bool(val, &on)) {
                a->native_text_entry = on;
            } else {
                a->config_errors++;
            }
        } else if (strcmp(key, "rate_prompt") == 0) {
            int on = 0;
            if (parse_bool(val, &on)) {
                a->rate_prompt = on;
            } else {
                a->config_errors++;
            }
        } else if (strcmp(key, "key_hints") == 0) {
            int on = 0;
            if (parse_bool(val, &on)) {
                a->key_hints_enabled =
                    (on != 0 && a->in_gameplay &&
                     qs_adapt_enabled(a, QS_ADAPT_A5) &&
                     qs_adapt_enabled(a, QS_ADAPT_A12))
                        ? 1
                        : 0;
            } else {
                a->config_errors++;
            }
        } else if (strcmp(key, "max_backups") == 0) {
            char *end = NULL;
            long v = strtol(val, &end, 10);
            if (end != val && *end == '\0' && v >= 0 && v <= 16) {
                a->max_backups = (uint32_t)v;
            } else {
                a->config_errors++;
            }
        } else if (strcmp(key, "screen") == 0) {
            unsigned w = 0u, h = 0u;
            if (sscanf(val, "%ux%u", &w, &h) == 2 && w >= 320u && h >= 200u &&
                w <= 7680u && h <= 4320u) {
                a->screen_width = w;
                a->screen_height = h;
            } else {
                a->config_errors++;
            }
        } else if (strcmp(key, "device_model") == 0) {
            snprintf(a->device_model, sizeof a->device_model, "%s", val);
        } else {
            a->config_unknown_keys++;
        }
    }
    return QS_OK;
}

int qs_adapt_enabled(const QsAdapt *a, uint32_t id) {
    if (a == NULL || id < 1u || id > QS_ADAPT_COUNT) {
        return 0;
    }
    return (a->enabled_mask & (1u << (id - 1u))) != 0u ? 1 : 0;
}

int qs_adapt_set_enabled(QsAdapt *a, uint32_t id, int on) {
    uint32_t bit;
    if (a == NULL || id < 1u || id > QS_ADAPT_COUNT) {
        return QS_ERR_RANGE;
    }
    bit = 1u << (id - 1u);
    if (on != 0) {
        a->enabled_mask |= bit;
    } else {
        a->enabled_mask &= ~bit;
    }
    return QS_OK;
}

int qs_adapt_allow_store(const QsAdapt *a) {
    return qs_adapt_enabled(a, QS_ADAPT_A1) ? 0 : 1;
}

int qs_adapt_allow_gamecenter(const QsAdapt *a) {
    return qs_adapt_enabled(a, QS_ADAPT_A2) ? 0 : 1;
}

int qs_adapt_allow_ads(const QsAdapt *a) {
    return qs_adapt_enabled(a, QS_ADAPT_A3) ? 0 : 1;
}

int qs_adapt_allow_network(const QsAdapt *a) {
    return qs_adapt_enabled(a, QS_ADAPT_A4) ? 0 : 1;
}

int qs_adapt_allow_external_links(const QsAdapt *a) {
    return qs_adapt_enabled(a, QS_ADAPT_A10) ? 0 : 1;
}

int qs_adapt_allow_push(const QsAdapt *a) {
    return qs_adapt_enabled(a, QS_ADAPT_A10) ? 0 : 1;
}

int qs_adapt_adaptive_hud(const QsAdapt *a) {
    return qs_adapt_enabled(a, QS_ADAPT_A5) ? 1 : 0;
}

void qs_adapt_set_gameplay(QsAdapt *a, int in_gameplay) {
    if (a == NULL) {
        return;
    }
    a->in_gameplay = in_gameplay != 0 ? 1 : 0;
    a->touch_hud_hidden =
        (a->in_gameplay != 0 && qs_adapt_adaptive_hud(a) != 0) ? 1 : 0;
    if (!a->in_gameplay) {
        a->key_hints_enabled = 0;
    }
    a->hud_updates++;
}

int qs_adapt_in_gameplay(const QsAdapt *a) {
    return (a != NULL && a->in_gameplay != 0) ? 1 : 0;
}

int qs_adapt_touch_hud_hidden(const QsAdapt *a) {
    return (a != NULL && qs_adapt_adaptive_hud(a) && a->in_gameplay &&
            a->touch_hud_hidden)
               ? 1
               : 0;
}

void qs_adapt_set_key_hints(QsAdapt *a, int enabled) {
    if (a == NULL) {
        return;
    }
    a->key_hints_enabled =
        (enabled != 0 && a->in_gameplay && qs_adapt_adaptive_hud(a) &&
         qs_adapt_enabled(a, QS_ADAPT_A12))
            ? 1
            : 0;
    a->hud_updates++;
}

int qs_adapt_key_hints_enabled(const QsAdapt *a) {
    return (a != NULL && a->in_gameplay && qs_adapt_adaptive_hud(a) &&
            qs_adapt_enabled(a, QS_ADAPT_A12) && a->key_hints_enabled)
               ? 1
               : 0;
}

int qs_adapt_auto_pause(const QsAdapt *a) {
    return (qs_adapt_enabled(a, QS_ADAPT_A6) &&
            a->auto_pause_on_focus_loss != 0)
               ? 1
               : 0;
}

int qs_adapt_preserve_cadence(const QsAdapt *a) {
    return qs_adapt_enabled(a, QS_ADAPT_A11) ? 1 : 0;
}

int qs_adapt_local_saves(const QsAdapt *a) {
    return qs_adapt_enabled(a, QS_ADAPT_A8) ? 1 : 0;
}

int qs_adapt_grant_nonconsumable(const QsAdapt *a) {
    return (qs_adapt_enabled(a, QS_ADAPT_A1) &&
            qs_adapt_allow_store(a) == 0)
               ? 1
               : 0;
}

int qs_adapt_mint_consumable(void) {
    return 0;
}

float qs_adapt_safe_area_inset(const QsAdapt *a) {
    (void)a;
    return 0.0f;
}

const char *qs_adapt_device_model(const QsAdapt *a) {
    if (a == NULL || a->device_model[0] == '\0') {
        return "Quarkstar-PC";
    }
    return a->device_model;
}

int qs_adapt_run_checks(QsAdapt *a) {
    int passed = 0;
    uint32_t i;
    if (a == NULL) {
        return 0;
    }
    /* A1: no store, non-consumables granted offline, no fabricated currency. */
    a->check_passed[QS_ADAPT_A1 - 1u] =
        (!qs_adapt_allow_store(a) && qs_adapt_grant_nonconsumable(a) &&
         qs_adapt_mint_consumable() == 0)
            ? 1
            : 0;
    a->check_passed[QS_ADAPT_A2 - 1u] = !qs_adapt_allow_gamecenter(a);
    a->check_passed[QS_ADAPT_A3 - 1u] = !qs_adapt_allow_ads(a);
    a->check_passed[QS_ADAPT_A4 - 1u] = !qs_adapt_allow_network(a);
    a->check_passed[QS_ADAPT_A5 - 1u] =
        (qs_adapt_adaptive_hud(a) &&
         (a->in_gameplay ? (qs_adapt_touch_hud_hidden(a) &&
                            a->touch_hud_hidden)
                         : (a->touch_hud_hidden == 0)))
            ? 1
            : 0;
    a->check_passed[QS_ADAPT_A6 - 1u] =
        (qs_adapt_enabled(a, QS_ADAPT_A6) &&
         a->auto_pause_on_focus_loss != 0 && a->resizable != 0 &&
         qs_adapt_safe_area_inset(a) == 0.0f)
            ? 1
            : 0;
    a->check_passed[QS_ADAPT_A7 - 1u] = a->native_text_entry != 0;
    a->check_passed[QS_ADAPT_A8 - 1u] =
        (a->max_backups >= 1u && qs_adapt_local_saves(a)) ? 1 : 0;
    a->check_passed[QS_ADAPT_A9 - 1u] = a->device_model[0] != '\0';
    a->check_passed[QS_ADAPT_A10 - 1u] =
        (!qs_adapt_allow_external_links(a) && !qs_adapt_allow_push(a) &&
         a->rate_prompt == 0)
            ? 1
            : 0;
    a->check_passed[QS_ADAPT_A11 - 1u] = qs_adapt_preserve_cadence(a);
    a->check_passed[QS_ADAPT_A12 - 1u] =
        (qs_adapt_enabled(a, QS_ADAPT_A12) && qs_adapt_adaptive_hud(a) &&
         (a->in_gameplay ? a->touch_hud_hidden : !a->touch_hud_hidden))
            ? 1
            : 0;
    a->checks_run++;
    for (i = 0u; i < QS_ADAPT_COUNT; i++) {
        if (a->check_passed[i]) {
            passed++;
        }
    }
    return passed;
}
