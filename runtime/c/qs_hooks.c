/* Quarkstar verified-adaptation hook registry (C runtime, Phase 6). Original. */
#include "qs_hooks.h"

#include "qs_loader.h"

#include <stdio.h>
#include <string.h>

static const char k_hook_fingerprint[] =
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

static char lower_hex(char c) {
    if (c >= 'A' && c <= 'F') {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

void qs_hooks_init(QsHooks *h, const char *fingerprint) {
    size_t i;
    if (h == NULL) {
        return;
    }
    memset(h, 0, sizeof *h);
    h->initialized = 1;
    if (fingerprint != NULL && is_hex64(fingerprint)) {
        for (i = 0u; i < 64u; i++) {
            h->fingerprint[i] = lower_hex(fingerprint[i]);
        }
        h->fingerprint[64] = '\0';
        h->fingerprint_supported = strcmp(h->fingerprint,
                                          k_hook_fingerprint) == 0;
    }
}

static int same_fingerprint(const char *stored, const char *given) {
    size_t i;
    if (stored == NULL || given == NULL || !is_hex64(given)) {
        return 0;
    }
    for (i = 0u; i < 64u; i++) {
        if (stored[i] != lower_hex(given[i])) {
            return 0;
        }
    }
    return 1;
}

int qs_hooks_register(QsHooks *h, uint32_t va, const char *tag,
                      const char *fingerprint, const char *evidence,
                      int verified) {
    uint32_t i;
    size_t tag_len, ev_len;
    if (h == NULL || !h->initialized) {
        return QS_ERR_ARG;
    }
    if (!verified || !h->fingerprint_supported || va == 0u || tag == NULL ||
        fingerprint == NULL || evidence == NULL ||
        !same_fingerprint(h->fingerprint, fingerprint)) {
        h->rejected++;
        return QS_ERR_ARG;
    }
    tag_len = strlen(tag);
    ev_len = strlen(evidence);
    if (tag_len == 0u || tag_len >= QS_HOOK_TAG_MAX || ev_len == 0u ||
        ev_len >= QS_HOOK_EVIDENCE_MAX) {
        h->rejected++;
        return QS_ERR_RANGE;
    }
    for (i = 0u; i < h->count; i++) {
        if (strcmp(h->hooks[i].tag, tag) == 0 || h->hooks[i].va == va) {
            h->rejected++;
            return QS_ERR_ARG;
        }
    }
    if (h->count >= QS_HOOKS_MAX) {
        h->rejected++;
        return QS_ERR_TOO_MANY;
    }
    {
        QsHook *hook = &h->hooks[h->count];
        memset(hook, 0, sizeof *hook);
        hook->va = va;
        hook->verified = 1;
        memcpy(hook->tag, tag, tag_len + 1u);
        memcpy(hook->fingerprint, h->fingerprint, 65u);
        memcpy(hook->evidence, evidence, ev_len + 1u);
    }
    h->count++;
    return QS_OK;
}

int qs_hooks_lookup(QsHooks *h, const char *tag, uint32_t *va_out) {
    uint32_t i;
    if (va_out != NULL) {
        *va_out = 0u;
    }
    if (h == NULL || !h->initialized || tag == NULL || va_out == NULL) {
        return QS_ERR_ARG;
    }
    h->lookups++;
    if (!h->fingerprint_supported) {
        return QS_ERR_NOT_FOUND;
    }
    for (i = 0u; i < h->count; i++) {
        QsHook *hook = &h->hooks[i];
        if (hook->verified && hook->va != 0u &&
            strcmp(hook->tag, tag) == 0 &&
            strcmp(hook->fingerprint, h->fingerprint) == 0) {
            hook->uses++;
            h->hits++;
            *va_out = hook->va;
            return QS_OK;
        }
    }
    return QS_ERR_NOT_FOUND;
}

int qs_hooks_active(const QsHooks *h, const char *tag) {
    uint32_t i;
    if (h == NULL || !h->initialized || !h->fingerprint_supported ||
        tag == NULL) {
        return 0;
    }
    for (i = 0u; i < h->count; i++) {
        const QsHook *hook = &h->hooks[i];
        if (hook->verified && strcmp(hook->tag, tag) == 0 &&
            strcmp(hook->fingerprint, h->fingerprint) == 0) {
            return 1;
        }
    }
    return 0;
}

uint32_t qs_hooks_count(const QsHooks *h) {
    if (h == NULL || !h->initialized) {
        return 0u;
    }
    return h->count;
}
