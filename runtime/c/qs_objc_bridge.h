/* Quarkstar Objective-C message-send bridge (C runtime).
 * Original code; no game data. Lifter/runtime counterpart of the reference
 * runtime's objc_msgSend/Super2/stret and runtime helper shims.
 *
 * Guest IMP dispatch returns QS_REDIRECT with cpu->r[15] set to the guest
 * IMP (Thumb bit cleared); the host dispatch loop continues there with the
 * caller's LR intact. Host-class fallbacks implement the common NSObject /
 * allocation semantics that do not need guest code. Unmodelled selectors are
 * counted and reported in last_missing (never a silent trap).
 */
#ifndef QS_OBJC_BRIDGE_H
#define QS_OBJC_BRIDGE_H

#include <stdint.h>

#include "qs_exec.h"
#include "qs_heap.h"
#include "qs_objc.h"

#define QS_OBJC_MSG_SEND 0
#define QS_OBJC_MSG_SEND_STRET 1
#define QS_OBJC_MSG_SEND_SUPER2 2

typedef struct QsObjcBridge {
    QsObjcRegistry *reg;
    QsGuestMemory *mem;
    QsHeap *heap; /* optional; supplies guest objects for alloc/new */
    uint32_t msg_calls;
    uint32_t guest_dispatches;
    uint32_t host_fallbacks;
    uint32_t missing_selectors;
    char last_missing[QS_OBJC_MAX_NAME + QS_OBJC_MAX_SELECTOR + 4];
} QsObjcBridge;

/* reg, mem and heap are borrowed; the caller keeps them alive. heap may be
 * NULL (alloc/new then return 0). */
void qs_objc_bridge_init(QsObjcBridge *br, QsObjcRegistry *reg,
                         QsGuestMemory *mem, QsHeap *heap);

/* Resolve one message send for kind QS_OBJC_MSG_SEND*.
 * Returns QS_REDIRECT (guest IMP in cpu->r[15]) or QS_OK (host fallback
 * result in cpu->r[0], or nil). */
int qs_objc_bridge_msg_send(QsObjcBridge *br, QsCpu *cpu, int kind);

/* Register the Objective-C runtime imports on bridge b. */
int qs_objc_bridge_register(QsImportBridge *b, QsObjcBridge *br);

#endif
