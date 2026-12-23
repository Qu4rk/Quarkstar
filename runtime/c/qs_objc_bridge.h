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

struct QsObjcBridge;
typedef struct QsObjcBridge QsObjcBridge;

/* Host fallback hook called for a message send whose selector has no guest
 * IMP. Set handled = 1 when the hook produced a result (r0 or redirect). */
typedef struct QsObjcHostCall {
    QsObjcBridge *bridge;
    QsCpu *cpu;
    int kind; /* QS_OBJC_MSG_SEND* */
    uint32_t receiver;
    int cls_idx;
    int is_class;
    const QsObjcClass *cls;
    const char *selector;
    int handled;
} QsObjcHostCall;

typedef int (*QsObjcHostHook)(void *user, QsObjcHostCall *call);

struct QsObjcBridge {
    QsObjcRegistry *reg;
    QsGuestMemory *mem;
    QsHeap *heap; /* optional; supplies guest objects for alloc/new */
    uint32_t msg_calls;
    uint32_t guest_dispatches;
    uint32_t host_fallbacks;
    uint32_t missing_selectors;
    uint32_t retain_calls;
    uint32_t release_calls;
    uint32_t autorelease_calls;
    uint32_t autorelease_pushes;
    uint32_t autorelease_pops;
    uint32_t sync_object;
    uint32_t sync_depth;
    uint32_t sync_enters;
    uint32_t sync_exits;
    uint32_t sync_mismatches;
    char last_missing[QS_OBJC_MAX_NAME + QS_OBJC_MAX_SELECTOR + 4];
    QsObjcHostHook host_hook;
    void *host_hook_user;
    /* Guest __cfstring section range, so constant strings map to NSString. */
    uint32_t cfstring_va;
    uint32_t cfstring_size;
};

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

/* True when the bridge's generic host fallback handles this selector. */
int qs_objc_bridge_selector_is_generic(const char *selector);
void qs_objc_bridge_set_host_hook(QsObjcBridge *br, QsObjcHostHook hook,
                                  void *user);
void qs_objc_bridge_set_cfstring_range(QsObjcBridge *br, uint32_t va,
                                       uint32_t size);
/* Explicit argument index for msgSend / msgSend_stret (0-based). */
uint32_t qs_objc_bridge_arg(const QsObjcBridge *br, const QsCpu *cpu,
                            int kind, int index);

/* Copy a stack/global block into the guest heap (as __Block_copy does) so a
 * host callback may hold it past the caller's stack frame. Returns the copied
 * block address (or the original for global/heap blocks), 0 on failure. */
uint32_t qs_objc_bridge_block_copy(QsObjcBridge *br, uint32_t block);
/* Release a block previously copied with qs_objc_bridge_block_copy. */
void qs_objc_bridge_block_release(QsObjcBridge *br, uint32_t block);

#endif
