/* Quarkstar Foundation / CoreFoundation / UIKit host shims (C runtime).
 * Original code; no game data. Lifter/runtime counterpart of the reference
 * runtime FoundationRuntime and geometry/callback parts of UIKitRuntime.
 *
 * Host objects live in the guest heap with an isa pointing at a host class VA
 * registered in QsObjcRegistry. Their host-side state lives in QsFoundation.
 * Host message fallbacks are installed as a QsObjcBridge host hook, so guest
 * IMP dispatch still wins before any host behavior runs.
 */
#ifndef QS_FOUNDATION_H
#define QS_FOUNDATION_H

#include <stdint.h>

#include "qs_exec.h"
#include "qs_heap.h"
#include "qs_loader.h"
#include "qs_objc.h"
#include "qs_objc_bridge.h"
#include "qs_vfs.h"

typedef enum QsHostKind {
    QS_HOST_GENERIC = 0,
    QS_HOST_STRING = 1,
    QS_HOST_ARRAY = 2,
    QS_HOST_DICT = 3,
    QS_HOST_DATA = 4,
    QS_HOST_URL = 5,
    QS_HOST_UUID = 6,
    QS_HOST_RUNLOOP = 7,
    QS_HOST_REACH = 8,
    QS_HOST_APPLICATION = 9,
    QS_HOST_DEVICE = 10,
    QS_HOST_SCREEN = 11,
    QS_HOST_VIEW = 12,
    QS_HOST_LAYER = 13,
    QS_HOST_BUNDLE = 14,
    QS_HOST_NUMBER = 15,
    QS_HOST_FILEMANAGER = 16,
    QS_HOST_TIMER = 17,
    QS_HOST_CONTEXT = 18,
    QS_HOST_TOUCH = 19,
    QS_HOST_EVENT = 20
} QsHostKind;

typedef struct QsHostObject {
    uint32_t obj;
    char cls[QS_OBJC_MAX_NAME];
    int kind;
    uint8_t *bytes;
    uint32_t len;
    uint32_t cap;
    uint32_t *items;
    uint32_t item_count;
    uint32_t item_cap;
    uint8_t uuid[16];
    uint64_t scalar;
    uint32_t c_buffer;
    uint32_t target;
    uint32_t selector_ptr;
    uint32_t parent;
    uint32_t root_vc;
    uint32_t view_obj;
    uint32_t layer_obj;
    uint32_t window_obj;
    uint32_t delegate;
    int flag;
    /* UIKit responder/view state (frames are in parent coordinates). */
    float frame_x, frame_y, frame_w, frame_h;
    float alpha;
    uint32_t tag;
    uint32_t responder_next;
    int hidden;
    int user_interaction;
    uint32_t touch_phase;
    float touch_x, touch_y, touch_prev_x, touch_prev_y;
    uint64_t timer_due_ms;
    uint64_t timer_interval_ms;
    int timer_repeats;
    int timer_scheduled;
} QsHostObject;

typedef struct QsDefaultsEntry {
    char *key;
    uint32_t value;
} QsDefaultsEntry;

#define QS_FOUNDATION_MAX_SOURCES 16u
#define QS_FOUNDATION_MAX_TOUCHES 8u

typedef struct QsRunLoopSource {
    int used;
    int kind; /* 1 = port, 2 = CF source / observer */
    uint32_t object;
    uint32_t fires;
    char mode[64];
} QsRunLoopSource;

typedef struct QsPendingCallback {
    uint32_t target;
    uint32_t selector;
    uint32_t arg0;
    uint32_t arg1;
    int is_block; /* target = block, selector = invoke fn, arg0/arg1 = args */
} QsPendingCallback;

#define QS_FOUNDATION_MAX_PENDING 16u
#define QS_FOUNDATION_MAX_BLOCK_COPIES 8u

typedef struct QsFoundation {
    QsObjcBridge *bridge;
    QsObjcRegistry *reg;
    QsGuestMemory *mem;
    QsHeap *heap;
    QsVfs *vfs;
    const QsLoadedImage *image;
    QsHostObject *objects;
    uint32_t object_count;
    uint32_t object_cap;
    uint8_t *scratch;
    uint32_t scratch_cap;
    QsDefaultsEntry *defaults;
    uint32_t default_count;
    uint32_t default_cap;
    uint32_t main_bundle;
    uint32_t runloop;
    uint32_t application;
    uint32_t ui_delegate;
    uint32_t key_window;
    uint32_t root_vc;
    uint32_t device;
    uint32_t screen;
    uint32_t file_manager;
    uint32_t notification_center;
    uint32_t user_defaults;
    uint32_t accelerometer;
    uint32_t as_identifier_manager;
    uint32_t ad_client;
    uint32_t current_context;
    uint32_t image_text_va;
    uint32_t dyld_name_va;
    uint32_t uuid_counter;
    uint32_t gk_local_player;
    uint32_t pasteboard;
    QsPendingCallback pending[QS_FOUNDATION_MAX_PENDING];
    uint32_t pending_count;
    uint32_t block_copies[QS_FOUNDATION_MAX_BLOCK_COPIES];
    uint32_t block_copy_count;
    uint32_t cfstring_va;
    uint32_t cfstring_size;
    uint32_t import_calls;
    uint32_t host_messages;
    uint32_t missing_selectors;
    uint32_t present_calls;
    uint32_t first_responder;
    uint32_t touches_delivered;
    uint32_t last_touch_target;
    uint32_t last_touch_phase;
    float last_touch_x;
    float last_touch_y;
    uint32_t active_touch;
    uint32_t active_touches[QS_FOUNDATION_MAX_TOUCHES];
    uint32_t touch_targets[QS_FOUNDATION_MAX_TOUCHES];
    float touch_last_x[QS_FOUNDATION_MAX_TOUCHES];
    float touch_last_y[QS_FOUNDATION_MAX_TOUCHES];
    uint32_t last_touch_object;
    uint32_t timer_fires;
    int became_active;
    uint32_t layout_pending[64];
    uint32_t layout_count;
    uint32_t runloop_runs;
    uint32_t runloop_timers_added;
    uint32_t runloop_timers_removed;
    uint32_t runloop_sources_changed;
    uint32_t runloop_source_fires;
    QsRunLoopSource sources[QS_FOUNDATION_MAX_SOURCES];
    int runloop_stopped;
    uint64_t now_ms;
    int (*guest_call)(void *user, uint32_t entry, const uint32_t *args,
                      uint32_t nargs, uint32_t *result);
    void *guest_call_user;
    /* Optional EAGL drawable hook for renderbufferStorage:fromDrawable:. */
    int (*drawable_storage)(void *user, uint32_t target);
    void *drawable_storage_user;
    char last_missing[QS_OBJC_MAX_NAME + QS_OBJC_MAX_SELECTOR + 4];
    char last_log[256];
} QsFoundation;

int qs_foundation_init(QsFoundation *f, QsObjcBridge *br, QsObjcRegistry *reg,
                       QsGuestMemory *mem, QsHeap *heap, QsVfs *vfs,
                       const QsLoadedImage *image);
void qs_foundation_destroy(QsFoundation *f);
/* Optional synchronous guest-call hook (used by the host to run -init from
 * UIApplicationMain while preserving the interrupted CPU state). */
void qs_foundation_set_guest_call(QsFoundation *f, int (*fn)(void *user,
                                                             uint32_t entry,
                                                             const uint32_t *args,
                                                             uint32_t nargs,
                                                             uint32_t *result),
                                  void *user);
/* Optional EAGL drawable hook: called for -[EAGLContext
 * renderbufferStorage:fromDrawable:] with the bound renderbuffer target so the
 * host can allocate drawable-sized storage for the bound renderbuffer. */
void qs_foundation_set_drawable_storage(QsFoundation *f,
                                        int (*fn)(void *user, uint32_t target),
                                        void *user);

/* Register the Foundation/CoreFoundation (47) and UIKit geometry (14) import
 * names on bridge b. */
int qs_foundation_register_imports(QsImportBridge *b, QsFoundation *f);

/* Create a guest NSString host object. */
uint32_t qs_foundation_make_nsstring(QsFoundation *f, const char *text);
uint32_t qs_foundation_make_nsstring_len(QsFoundation *f, const uint8_t *data,
                                         uint32_t len);
const QsHostObject *qs_foundation_find_host(const QsFoundation *f,
                                            uint32_t obj);
QsHostObject *qs_foundation_ensure_host(QsFoundation *f, uint32_t obj,
                                        const char *cls_name);
/* Read any guest string-like value (host string, CFString constant, raw guest
 * C string) into a NUL-terminated buffer. Returns QS_OK. */
int qs_foundation_read_string(QsFoundation *f, uint32_t addr, char *out,
                              uint32_t cap);

/* Create a guest host-backed view (class ensured if absent), optionally as a
 * child of `parent`, with a frame in parent coordinates. */
uint32_t qs_foundation_make_view(QsFoundation *f, const char *cls_name,
                                 uint32_t parent, float x, float y, float w,
                                 float h);
/* Recursively hit-test a point in `root`'s bounds against visible,
 * interaction-enabled host views; returns the deepest target or 0. */
int qs_foundation_hit_test(const QsFoundation *f, uint32_t root, float x,
                           float y, uint32_t *hit_out);
/* Create a host UITouch / UIEvent guest object. phase: 0 began, 1 moved,
 * 2 ended, 3 cancelled. */
uint32_t qs_foundation_make_touch(QsFoundation *f, float x, float y,
                                  uint32_t phase, uint32_t view);
uint32_t qs_foundation_make_event(QsFoundation *f, uint32_t touch);
/* Deliver one synthetic touch through the responder chain of the key window
 * (or first root view). Sets cpu->r[15] and returns QS_REDIRECT when a guest
 * IMP handles the touch; otherwise records the delivery and returns QS_OK. */
int qs_foundation_deliver_touch(QsFoundation *f, QsCpu *cpu, float x, float y,
                                uint32_t phase);
/* Same, for a fixed touch slot 0..QS_FOUNDATION_MAX_TOUCHES-1 so several
 * simultaneous touches (e.g. virtual stick + action button) stay distinct. */
int qs_foundation_deliver_touch_slot(QsFoundation *f, QsCpu *cpu, float x,
                                     float y, uint32_t phase, uint32_t slot);
/* Fire due host NSTimer/CADisplayLink objects up to max_fires; returns
 * QS_REDIRECT with cpu registers set when a guest target handles a timer. */
int qs_foundation_pump_timers(QsFoundation *f, QsCpu *cpu, uint64_t now_ms,
                              uint32_t max_fires, uint32_t *fired_out);
/* Deliver one due UIKit run-loop callback: applicationDidBecomeActive: once,
 * pending layoutSubviews, or a due NSTimer/CADisplayLink target. Sets guest
 * registers and returns QS_REDIRECT so the host can run the callback. */
int qs_foundation_pump_run_loop(QsFoundation *f, QsCpu *cpu, uint64_t now_ms,
                                uint32_t max_fires, uint32_t *fired_out);

/* Run-loop source tracking helpers (port/observer/CF source add/remove/fire). */
int qs_foundation_add_runloop_source(QsFoundation *f, int kind,
                                     uint32_t object, const char *mode);
int qs_foundation_remove_runloop_source(QsFoundation *f, uint32_t object);
uint32_t qs_foundation_pending_runloop_sources(const QsFoundation *f);

/* Objective-C bridge host hook (registered by qs_foundation_init). */
int qs_foundation_host_hook(void *user, QsObjcHostCall *call);

#endif
