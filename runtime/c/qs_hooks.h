/* Quarkstar verified-adaptation hook registry (C runtime, Phase 6 / D-010).
 * Original code; no game data. Hooks are only resolved when both the supported
 * executable fingerprint and an explicit verified evidence string match.
 * No game VAs are preloaded here: real hook addresses must be added only after
 * a verified trace/evidence record (Rule Zero). Unknown fingerprints resolve
 * nothing.
 */
#ifndef QS_HOOKS_H
#define QS_HOOKS_H

#include <stdint.h>

#define QS_HOOKS_MAX 32u
#define QS_HOOK_TAG_MAX 32u
#define QS_HOOK_EVIDENCE_MAX 64u

typedef struct QsHook {
    uint32_t va;
    int verified;
    char tag[QS_HOOK_TAG_MAX];
    char fingerprint[65];
    char evidence[QS_HOOK_EVIDENCE_MAX];
    uint32_t uses;
} QsHook;

typedef struct QsHooks {
    int initialized;
    char fingerprint[65];
    int fingerprint_supported;
    QsHook hooks[QS_HOOKS_MAX];
    uint32_t count;
    uint32_t rejected;
    uint32_t lookups;
    uint32_t hits;
} QsHooks;

void qs_hooks_init(QsHooks *h, const char *fingerprint);
/* Register one verified hook. Rejects unsupported/mismatched fingerprints,
 * zero VAs, duplicate tags/VAs, empty evidence, or verified == 0. */
int qs_hooks_register(QsHooks *h, uint32_t va, const char *tag,
                      const char *fingerprint, const char *evidence,
                      int verified);
int qs_hooks_lookup(QsHooks *h, const char *tag, uint32_t *va_out);
int qs_hooks_active(const QsHooks *h, const char *tag);
uint32_t qs_hooks_count(const QsHooks *h);

#endif
