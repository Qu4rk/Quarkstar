/* Quarkstar GCD / libdispatch and OSAtomic host shims (C runtime).
 * Original code; no game data. Lifter/runtime counterpart of the reference
 * runtime's deterministic dispatch shims: blocks run synchronously on the
 * current guest CPU state, queues are opaque tokens, and once predicates,
 * groups and semaphores keep simple host-side state.
 */
#ifndef QS_GCD_H
#define QS_GCD_H

#include <stdint.h>

#include "qs_exec.h"
#include "qs_heap.h"
#include "qs_loader.h"

#define QS_GCD_MAX_QUEUES 16u
#define QS_GCD_MAX_TASKS 64u

typedef struct QsGcdQueue {
    uint32_t token;
    uint32_t pending;
    int suspended;
    int used;
} QsGcdQueue;

typedef struct QsGcdTask {
    int used;
    uint32_t queue;
    uint32_t block;
    uint64_t due_ms;
    uint64_t seq;
} QsGcdTask;

typedef struct QsGcd {
    QsGuestMemory *mem;
    QsHeap *heap;
    QsDispatch *dispatch;
    uint32_t global_queue;
    uint32_t next_token;
    uint32_t queues_created;
    uint32_t blocks_invoked;
    uint32_t group_enters;
    uint32_t group_leaves;
    uint32_t sem_signals;
    uint32_t sem_waits;
    uint32_t import_calls;
    /* Optional queued/host-pumped mode. Default off keeps the synchronous
     * deterministic behavior expected by existing tests and bring-up. */
    int queued_mode;
    uint64_t now_ms;
    uint64_t next_seq;
    uint32_t current_queue;
    uint32_t enqueued_tasks;
    uint32_t pumped_tasks;
    uint32_t deadlock_detections;
    char last_deadlock[160];
    uint32_t main_queue;
    /* Optional worker-thread pool (opt-in); global concurrent queues route here
     * when started, while the main queue stays host-pumped. */
    void *worker_pool; /* QsGcdWorkerPool (opaque) */
    uint32_t worker_count;
    uint32_t worker_tasks_done;
    uint32_t worker_errors;
    char last_worker_error[160];
    QsImportBridge *imports;      /* optional, for worker import dispatch */
    const QsLoadedImage *image;   /* optional, for worker stub lookup */
    QsGcdQueue queues[QS_GCD_MAX_QUEUES];
    QsGcdTask tasks[QS_GCD_MAX_TASKS];
} QsGcd;

int qs_gcd_init(QsGcd *g, QsGuestMemory *mem, QsHeap *heap,
                QsDispatch *dispatch);
void qs_gcd_destroy(QsGcd *g);
/* Register _dispatch_* and _OSAtomic* / _OSMemoryBarrier import shims. */
int qs_gcd_register_imports(QsImportBridge *b, QsGcd *g);

/* Host-pumped queued mode: dispatch_async/after enqueue FIFO tasks instead of
 * invoking immediately. The host loop calls qs_gcd_pump to run due tasks.
 * Default mode is synchronous (queued_mode == 0). */
void qs_gcd_set_queued_mode(QsGcd *g, int enabled);
void qs_gcd_set_time_ms(QsGcd *g, uint64_t now_ms);
uint32_t qs_gcd_pending(const QsGcd *g);
int qs_gcd_pump_once(QsGcd *g, QsCpu *cpu, uint32_t *ran_out);
int qs_gcd_pump(QsGcd *g, QsCpu *cpu, uint32_t max_tasks, uint32_t *ran_out);
/* Last deadlock diagnostic (same-serial-queue dispatch_sync), or "". */
const char *qs_gcd_deadlock_info(const QsGcd *g);
/* Real worker-thread pool: returns QS_OK after starting 1..8 threads. Global
 * concurrent queue async tasks run on workers; main queue stays host-pumped.
 * qs_gcd_wait_idle waits (bounded) until workers have no queued/active tasks. */
int qs_gcd_start_workers(QsGcd *g, uint32_t count);
void qs_gcd_stop_workers(QsGcd *g);
uint32_t qs_gcd_worker_count(const QsGcd *g);
uint32_t qs_gcd_worker_pending(const QsGcd *g);
int qs_gcd_wait_idle(QsGcd *g, uint32_t timeout_ms);
const char *qs_gcd_worker_error(const QsGcd *g);
/* Let worker tasks resolve guest import stubs if configured. */
void qs_gcd_set_imports(QsGcd *g, QsImportBridge *imports,
                        const QsLoadedImage *image);

#endif
