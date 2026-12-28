/* Quarkstar guest execution dispatcher, import bridge, and initializer runner
 * (C runtime). Original code; no game data.
 */
#ifndef QS_EXEC_H
#define QS_EXEC_H

#include <stdint.h>

#include "qs_loader.h"
#include "qs_runtime.h"

typedef struct QsDispatchEntry {
    uint32_t va;
    uint32_t end_va; /* exclusive end of the function range, 0 = exact only */
    QsFn fn;
} QsDispatchEntry;

/* Fallback for VAs without a lifted function (for example an interpreter).
 * Returns QS_OK when it handled the call. */
typedef int (*QsInterpFallback)(void *user, QsCpu *cpu, uint32_t va);

typedef struct QsDispatch {
    QsDispatchEntry *entries;
    uint32_t count;
    uint32_t cap;
    QsInterpFallback fallback;
    void *fallback_user;
    uint32_t calls;
    uint32_t fallback_calls;
    uint32_t missing_calls;
    uint32_t last_missing_va;
    int sorted; /* entries are nondecreasing by va; enables binary search */
} QsDispatch;

int qs_dispatch_init(QsDispatch *d);
void qs_dispatch_destroy(QsDispatch *d);
/* Register a lifted function at a guest VA (Thumb bit ignored). */
int qs_dispatch_register(QsDispatch *d, uint32_t va, QsFn fn);
/* Register a lifted function and its exclusive end VA so returns into the
 * middle of the function can be dispatched back to its entry with r[15] set
 * to the continuation PC. */
int qs_dispatch_register_range(QsDispatch *d, uint32_t va, uint32_t size,
                               QsFn fn);
QsFn qs_dispatch_find(const QsDispatch *d, uint32_t va);
/* Find the registered entry containing va (exact or within [va, end_va)). */
int qs_dispatch_find_containing(const QsDispatch *d, uint32_t va,
                                uint32_t *entry_va, uint32_t *end_va,
                                QsFn *fn_out);
/* Call the lifted function at va (or its containing range entry with r[15]
 * left at va), or the fallback interpreter hook. */
int qs_dispatch_call(QsDispatch *d, QsCpu *cpu, uint32_t va);

/* Import shims receive guest CPU state and memory; set cpu->r[0] for the
 * result and return QS_OK, or a QsStatus error. An import that forwards
 * execution to a guest address (for example objc_msgSend to a guest IMP)
 * sets cpu->r[15] (and any argument registers) and returns QS_REDIRECT; the
 * host dispatch loop then continues at r[15] & ~1 with LR untouched. */
typedef int (*QsImportFn)(void *user, QsCpu *cpu, QsGuestMemory *mem);

#define QS_REDIRECT 1
/* Cooperative guest-thread yield: the import finished at LR and control
 * returns to the host loop so the thread can resume later. */
#define QS_YIELD 2
/* Cooperative guest-thread block: the import did not complete and must be
 * retried at the same PC later (registers r0-r3 are preserved). */
#define QS_BLOCKED 3

#define QS_IMPORT_NAME_MAX 96u
#define QS_IMPORT_LOG_MAX 32u

typedef struct QsImportEntry {
    char name[QS_IMPORT_NAME_MAX];
    QsImportFn fn;
    void *user;
} QsImportEntry;

typedef struct QsCallLogEntry {
    uint32_t site;
    uint32_t target;
    uint32_t sp;
} QsCallLogEntry;

typedef struct QsImportBridge {
    QsImportEntry *entries;
    uint32_t count;
    uint32_t cap;
    uint32_t *slots;
    uint32_t slot_cap;
    uint32_t calls;
    uint32_t missing_calls;
    char missing[QS_IMPORT_NAME_MAX];
    QsCallLogEntry log[QS_IMPORT_LOG_MAX];
    uint32_t log_count;
} QsImportBridge;

int qs_import_init(QsImportBridge *b);
void qs_import_destroy(QsImportBridge *b);
int qs_import_register(QsImportBridge *b, const char *name, QsImportFn fn,
                       void *user);
int qs_import_find(const QsImportBridge *b, const char *name);
/* Call a registered import by symbol name. Missing imports are recorded and
 * return QS_ERR_NOT_FOUND (never a silent success). */
int qs_import_call(QsImportBridge *b, QsGuestMemory *mem, QsCpu *cpu,
                   const char *symbol, uint32_t site);
/* Invoke a cached import index directly (no name lookup). symbol is used only
 * for tracing/missing diagnostics. */
int qs_import_call_index(QsImportBridge *b, QsGuestMemory *mem, QsCpu *cpu,
                         int idx, const char *symbol, uint32_t site,
                         uint32_t target);
/* Toggle per-call _gl* symbol tracing (in addition to QS_TRACE_GL). Used by
 * the host driver to trace selected frames only. */
void qs_exec_set_gl_trace(int on);
/* Resolve a guest import stub VA to its symbol and dispatch it. */
int qs_stub_call(const QsLoadedImage *img, QsImportBridge *b,
                 QsGuestMemory *mem, QsCpu *cpu, uint32_t stub_va,
                 uint32_t site);

/* Register the core memory/system import shims (_memset, _memcpy, _memmove,
 * _getpid, _syscall, _sysctl, ___stack_chk_fail). */
int qs_core_imports_register(QsImportBridge *b);

/* Run __mod_init_func entries in section order through the dispatch table.
 * max_entries == 0 runs all entries. ran_out receives the number completed. */
int qs_run_initializers(QsCpu *cpu, QsGuestMemory *mem,
                        const QsLoadedImage *img, QsDispatch *dispatch,
                        uint32_t max_entries, uint32_t *ran_out);

#endif
