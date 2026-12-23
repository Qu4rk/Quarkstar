/* Quarkstar GCD / libdispatch and OSAtomic host shims (C runtime). */
#include "qs_gcd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
typedef CRITICAL_SECTION QsGcdLock;
typedef CONDITION_VARIABLE QsGcdCond;
typedef HANDLE QsGcdThread;
static void gcd_lock_init(QsGcdLock *m) { InitializeCriticalSection(m); }
static void gcd_lock_destroy(QsGcdLock *m) { DeleteCriticalSection(m); }
static void gcd_lock(QsGcdLock *m) { EnterCriticalSection(m); }
static void gcd_unlock(QsGcdLock *m) { LeaveCriticalSection(m); }
static void gcd_cond_init(QsGcdCond *c) { InitializeConditionVariable(c); }
static void gcd_cond_destroy(QsGcdCond *c) { (void)c; }
static void gcd_cond_wait(QsGcdCond *c, QsGcdLock *m) {
    (void)SleepConditionVariableCS(c, m, INFINITE);
}
static void gcd_cond_broadcast(QsGcdCond *c) { WakeAllConditionVariable(c); }
static void gcd_sleep_ms(uint32_t ms) { Sleep(ms == 0u ? 1u : ms); }
#define GCD_THREAD_RET DWORD WINAPI
#define GCD_THREAD_END return 0
#else
#include <pthread.h>
#include <time.h>
typedef pthread_mutex_t QsGcdLock;
typedef pthread_cond_t QsGcdCond;
typedef pthread_t QsGcdThread;
static void gcd_lock_init(QsGcdLock *m) { (void)pthread_mutex_init(m, NULL); }
static void gcd_lock_destroy(QsGcdLock *m) { (void)pthread_mutex_destroy(m); }
static void gcd_lock(QsGcdLock *m) { (void)pthread_mutex_lock(m); }
static void gcd_unlock(QsGcdLock *m) { (void)pthread_mutex_unlock(m); }
static void gcd_cond_init(QsGcdCond *c) { (void)pthread_cond_init(c, NULL); }
static void gcd_cond_destroy(QsGcdCond *c) { (void)pthread_cond_destroy(c); }
static void gcd_cond_wait(QsGcdCond *c, QsGcdLock *m) {
    (void)pthread_cond_wait(c, m);
}
static void gcd_cond_broadcast(QsGcdCond *c) { (void)pthread_cond_broadcast(c); }
static void gcd_sleep_ms(uint32_t ms) {
    struct timespec ts;
    if (ms == 0u) {
        ms = 1u;
    }
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    (void)nanosleep(&ts, NULL);
}
#define GCD_THREAD_RET void *
#define GCD_THREAD_END return NULL
#endif

#define QS_GCD_MAX_WORKERS 8u
#define QS_GCD_WORK_QUEUE 64u

typedef struct QsGcdWorkerPool {
    QsGcd *g;
    QsGcdLock lock;
    QsGcdCond cond;
    QsGcdThread threads[QS_GCD_MAX_WORKERS];
    uint32_t thread_count;
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    uint32_t active;
    int stop;
    uint32_t blocks[QS_GCD_WORK_QUEUE];
    uint32_t queues[QS_GCD_WORK_QUEUE];
} QsGcdWorkerPool;

static uint32_t gcd_token(QsGcd *g) {
    int err = 0;
    uint32_t token;
    if (g->next_token == 0u) {
        g->next_token = 0x100u;
    }
    if (g->heap != NULL) {
        token = qs_heap_alloc(g->heap, 4u, 4u, &err);
        if (token != 0u) {
            (void)qs_mem_write32(g->mem, token, g->next_token);
            g->next_token++;
            return token;
        }
    }
    return g->next_token++;
}

static QsGcdQueue *gcd_queue_for(QsGcd *g, uint32_t token) {
    uint32_t i;
    QsGcdQueue *free_slot = NULL;
    for (i = 0u; i < QS_GCD_MAX_QUEUES; i++) {
        if (g->queues[i].used && g->queues[i].token == token) {
            return &g->queues[i];
        }
        if (!g->queues[i].used && free_slot == NULL) {
            free_slot = &g->queues[i];
        }
    }
    if (free_slot != NULL) {
        free_slot->used = 1;
        free_slot->token = token;
        free_slot->pending = 0u;
        free_slot->suspended = 0;
    }
    return free_slot;
}

static int gcd_enqueue(QsGcd *g, uint32_t queue, uint32_t block,
                       uint64_t due_ms) {
    uint32_t i;
    QsGcdQueue *q = gcd_queue_for(g, queue);
    if (q == NULL) {
        return QS_ERR_TOO_MANY;
    }
    for (i = 0u; i < QS_GCD_MAX_TASKS; i++) {
        if (!g->tasks[i].used) {
            g->tasks[i].used = 1;
            g->tasks[i].queue = queue;
            g->tasks[i].block = block;
            g->tasks[i].due_ms = due_ms;
            g->tasks[i].seq = g->next_seq++;
            q->pending++;
            g->enqueued_tasks++;
            return QS_OK;
        }
    }
    return QS_ERR_TOO_MANY;
}

static int gcd_worker_is_stub(const QsGcd *g, uint32_t pc);

/* Run a guest block to completion.  A block normally calls imports and other
 * guest functions (for example a completion handler that sends an ObjC
 * message), so a single dispatch call is not enough: run the same stub and
 * dispatch loop as the host until the block returns to its zero link
 * register. */
static int gcd_run_guest_block(QsGcd *g, QsCpu *sub, uint32_t max_steps) {
    uint32_t steps = 0u;
    while (steps++ < max_steps) {
        uint32_t pc = sub->r[15] & ~1u;
        int st;
        if (pc == 0u) {
            return QS_OK;
        }
        if (gcd_worker_is_stub(g, pc)) {
            st = qs_stub_call((QsLoadedImage *)g->image, g->imports, g->mem,
                              sub, pc, pc);
            if (st == QS_REDIRECT) {
                continue;
            }
            if (st != QS_OK) {
                return st;
            }
            sub->r[15] = sub->r[14] & ~1u;
            continue;
        }
        st = qs_dispatch_call(g->dispatch, sub, pc);
        if (st == QS_REDIRECT) {
            continue;
        }
        if (st != QS_OK) {
            return st;
        }
    }
    return QS_ERR_TIMEOUT;
}

static int gcd_invoke_queue(QsGcd *g, QsCpu *cpu, uint32_t block,
                            uint32_t arg0, uint32_t queue) {
    uint32_t invoke = 0u;
    QsCpu sub;
    uint32_t saved_queue = g->current_queue;
    int st;
    if (block == 0u) {
        return QS_OK;
    }
    if (qs_mem_read32(g->mem, (block + 12u) & 0xFFFFFFFFu, &invoke) != QS_OK ||
        (invoke & ~1u) == 0u) {
        return QS_OK;
    }
    sub = *cpu;
    sub.r[0] = arg0;
    sub.r[1] = 0u;
    sub.r[2] = 0u;
    sub.r[3] = 0u;
    if (getenv("QS_TRACE_GCD") != NULL) {
        fprintf(stderr, "QS_GCD_INVOKE block=0x%08x invoke=0x%08x arg0=0x%08x queue=0x%08x\n",
                (unsigned)block, (unsigned)invoke, (unsigned)arg0, (unsigned)queue);
        fflush(stderr);
    }
    g->current_queue = queue;
    if (g->imports != NULL && g->image != NULL) {
        sub.r[14] = 0u;
        sub.r[15] = invoke & ~1u;
        st = gcd_run_guest_block(g, &sub, 4000000u);
    } else {
        st = qs_dispatch_call(g->dispatch, &sub, invoke & ~1u);
    }
    g->current_queue = saved_queue;
    if (getenv("QS_TRACE_GCD") != NULL) {
        fprintf(stderr, "QS_GCD_DONE block=0x%08x st=%d r0=0x%08x pc=0x%08x steps_ok=%d\n",
                (unsigned)block, st, (unsigned)sub.r[0], (unsigned)sub.r[15], st == QS_OK);
        fflush(stderr);
    }
    if (st == QS_OK) {
        g->blocks_invoked++;
    }
    return st;
}

static int gcd_invoke(QsGcd *g, QsCpu *cpu, uint32_t block,
                      uint32_t arg0) {
    return gcd_invoke_queue(g, cpu, block, arg0, 0u);
}

static int gcd_worker_enqueue(QsGcd *g, uint32_t queue, uint32_t block);
static int gcd_worker_is_stub(const QsGcd *g, uint32_t pc) {
    uint32_t i;
    if (g->image == NULL) {
        return 0;
    }
    for (i = 0u; i < g->image->stub_count; i++) {
        if ((g->image->stubs[i].addr & ~1u) == pc) {
            return 1;
        }
    }
    return 0;
}

static int gcd_worker_exec(QsGcd *g, uint32_t block, uint32_t queue,
                           uint32_t *invoked_out) {
    uint32_t invoke = 0u, steps = 0u;
    QsCpu sub;
    int st = QS_OK;
    (void)queue;
    *invoked_out = 0u;
    if (block == 0u ||
        qs_mem_read32(g->mem, (block + 12u) & 0xFFFFFFFFu, &invoke) != QS_OK ||
        (invoke & ~1u) == 0u) {
        return QS_OK;
    }
    memset(&sub, 0, sizeof sub);
    sub.r[0] = block;
    sub.r[15] = invoke & ~1u;
    *invoked_out = 1u;
    while (steps++ < 100000u) {
        uint32_t pc = sub.r[15] & ~1u;
        if (pc == 0u) {
            break;
        }
        if (g->imports != NULL && gcd_worker_is_stub(g, pc)) {
            st = qs_stub_call((QsLoadedImage *)g->image, g->imports, g->mem,
                              &sub, pc, pc);
            if (st == QS_REDIRECT) {
                continue;
            }
            if (st != QS_OK) {
                return st;
            }
            sub.r[15] = sub.r[14] & ~1u;
            continue;
        }
        if (qs_dispatch_find_containing(g->dispatch, pc, NULL, NULL, NULL) !=
            QS_OK) {
            return QS_ERR_NOT_FOUND;
        }
        st = qs_dispatch_call(g->dispatch, &sub, pc);
        if (st == QS_REDIRECT) {
            continue;
        }
        if (st != QS_OK) {
            return st;
        }
        if ((sub.r[15] & ~1u) == pc) {
            break;
        }
    }
    return QS_OK;
}

static GCD_THREAD_RET gcd_worker_main(void *arg) {
    QsGcdWorkerPool *pool = (QsGcdWorkerPool *)arg;
    QsGcd *g = pool->g;
    for (;;) {
        uint32_t block = 0u, queue = 0u;
        uint32_t invoked = 0u;
        int st;
        gcd_lock(&pool->lock);
        while (pool->count == 0u && !pool->stop) {
            gcd_cond_wait(&pool->cond, &pool->lock);
        }
        if (pool->stop) {
            gcd_unlock(&pool->lock);
            break;
        }
        block = pool->blocks[pool->head];
        queue = pool->queues[pool->head];
        pool->head = (pool->head + 1u) % QS_GCD_WORK_QUEUE;
        pool->count--;
        pool->active++;
        gcd_unlock(&pool->lock);
        st = gcd_worker_exec(g, block, queue, &invoked);
        gcd_lock(&pool->lock);
        pool->active--;
        if (st == QS_OK) {
            if (invoked) {
                g->blocks_invoked++;
                g->worker_tasks_done++;
            }
        } else {
            g->worker_errors++;
            snprintf(g->last_worker_error, sizeof g->last_worker_error,
                     "worker block 0x%08x failed status %d", (unsigned)block,
                     st);
        }
        gcd_unlock(&pool->lock);
    }
    GCD_THREAD_END;
}

static int gcd_worker_enqueue(QsGcd *g, uint32_t queue, uint32_t block) {
    QsGcdWorkerPool *pool = (QsGcdWorkerPool *)g->worker_pool;
    int st = QS_OK;
    if (block == 0u) {
        return QS_OK;
    }
    if (pool == NULL) {
        return QS_ERR_NOT_FOUND;
    }
    gcd_lock(&pool->lock);
    if (pool->count >= QS_GCD_WORK_QUEUE) {
        st = QS_ERR_TOO_MANY;
    } else {
        pool->blocks[pool->tail] = block;
        pool->queues[pool->tail] = queue;
        pool->tail = (pool->tail + 1u) % QS_GCD_WORK_QUEUE;
        pool->count++;
        gcd_cond_broadcast(&pool->cond);
    }
    gcd_unlock(&pool->lock);
    return st;
}

static int shim_dispatch_async(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t queue = cpu->r[0];
    uint32_t block = cpu->r[1];
    int st;
    (void)mem;
    g->import_calls++;
    if (g->worker_pool != NULL && queue != 0u && queue != g->main_queue &&
        queue == g->global_queue) {
        st = gcd_worker_enqueue(g, queue, block);
    } else if (g->queued_mode) {
        st = gcd_enqueue(g, queue, block, g->now_ms);
    } else {
        st = gcd_invoke_queue(g, cpu, block, block, queue);
    }
    cpu->r[0] = 0u;
    return st;
}

static int shim_dispatch_sync(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t queue = cpu->r[0];
    uint32_t block = cpu->r[1];
    int st;
    (void)mem;
    g->import_calls++;
    if (g->queued_mode && queue != 0u && queue == g->current_queue) {
        g->deadlock_detections++;
        snprintf(g->last_deadlock, sizeof g->last_deadlock,
                 "dispatch_sync on current serial queue 0x%08x",
                 (unsigned)queue);
        cpu->r[0] = 0u;
        return QS_ERR_UNSUPPORTED;
    }
    st = gcd_invoke_queue(g, cpu, block, block, queue);
    cpu->r[0] = 0u;
    return st;
}

static int shim_dispatch_once(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t pred = cpu->r[0], block = cpu->r[1], value = 0u;
    int st;
    (void)mem;
    g->import_calls++;
    if (pred == 0u) {
        return QS_OK;
    }
    if (qs_mem_read32(g->mem, pred, &value) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    if (value != 0xFFFFFFFFu) {
        if (qs_mem_write32(g->mem, pred, 0xFFFFFFFFu) != QS_OK) {
            return QS_ERR_UNMAPPED;
        }
        st = gcd_invoke(g, cpu, block, block);
        cpu->r[0] = 0u;
        return st;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_dispatch_after(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t block = cpu->r[3];
    int st;
    (void)mem;
    g->import_calls++;
    if (g->queued_mode) {
        uint64_t ns = ((uint64_t)cpu->r[1] << 32) | cpu->r[0];
        uint64_t delay_ms = ns / 1000000u;
        st = gcd_enqueue(g, cpu->r[2], block, g->now_ms + delay_ms);
    } else {
        st = gcd_invoke(g, cpu, block, block);
    }
    cpu->r[0] = 0u;
    return st;
}

static int shim_dispatch_apply(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t n = cpu->r[0], block = cpu->r[2], i;
    int st;
    (void)mem;
    g->import_calls++;
    for (i = 0u; i < n; i++) {
        st = gcd_invoke(g, cpu, block, i);
        if (st != QS_OK) {
            cpu->r[0] = 0u;
            return st;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_dispatch_queue_create(void *user, QsCpu *cpu,
                                      QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    (void)mem;
    g->import_calls++;
    g->queues_created++;
    cpu->r[0] = gcd_token(g);
    return QS_OK;
}

static int shim_dispatch_get_global_queue(void *user, QsCpu *cpu,
                                          QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    (void)mem;
    g->import_calls++;
    if (g->global_queue == 0u) {
        g->global_queue = gcd_token(g);
    }
    cpu->r[0] = g->global_queue;
    return QS_OK;
}

static int shim_dispatch_get_main_queue(void *user, QsCpu *cpu,
                                        QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    (void)mem;
    g->import_calls++;
    if (g->main_queue == 0u) {
        g->main_queue = gcd_token(g);
        if (g->main_queue == g->global_queue) {
            g->main_queue = gcd_token(g);
        }
    }
    cpu->r[0] = g->main_queue;
    return QS_OK;
}

static int shim_dispatch_noop(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    (void)mem;
    g->import_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_dispatch_suspend(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    QsGcdQueue *q;
    (void)mem;
    g->import_calls++;
    q = gcd_queue_for(g, cpu->r[0]);
    if (q != NULL) {
        q->suspended = 1;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_dispatch_resume(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    QsGcdQueue *q;
    (void)mem;
    g->import_calls++;
    q = gcd_queue_for(g, cpu->r[0]);
    if (q != NULL) {
        q->suspended = 0;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_dispatch_group_create(void *user, QsCpu *cpu,
                                      QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    (void)mem;
    g->import_calls++;
    cpu->r[0] = gcd_token(g);
    return QS_OK;
}

static int shim_dispatch_group_enter(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    (void)cpu;
    (void)mem;
    g->import_calls++;
    g->group_enters++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_dispatch_group_leave(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    (void)mem;
    g->import_calls++;
    g->group_leaves++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_dispatch_group_notify(void *user, QsCpu *cpu,
                                      QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t block = cpu->r[2];
    int st;
    (void)mem;
    g->import_calls++;
    st = gcd_invoke(g, cpu, block, block);
    cpu->r[0] = 0u;
    return st;
}

static int shim_dispatch_semaphore_create(void *user, QsCpu *cpu,
                                          QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t token = gcd_token(g);
    (void)mem;
    g->import_calls++;
    if (token != 0u) {
        (void)qs_mem_write32(g->mem, token, cpu->r[0]);
    }
    cpu->r[0] = token;
    return QS_OK;
}

static int shim_dispatch_semaphore_signal(void *user, QsCpu *cpu,
                                          QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t token = cpu->r[0], value = 0u;
    (void)mem;
    g->import_calls++;
    g->sem_signals++;
    if (token != 0u && qs_mem_read32(g->mem, token, &value) == QS_OK) {
        (void)qs_mem_write32(g->mem, token, value + 1u);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_dispatch_semaphore_wait(void *user, QsCpu *cpu,
                                        QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t token = cpu->r[0], value = 0u;
    (void)mem;
    g->import_calls++;
    g->sem_waits++;
    if (token != 0u && qs_mem_read32(g->mem, token, &value) == QS_OK &&
        value > 0u) {
        (void)qs_mem_write32(g->mem, token, value - 1u);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_dispatch_semaphore_create_signal(void *user, QsCpu *cpu,
                                                 QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t token = gcd_token(g);
    (void)mem;
    g->import_calls++;
    if (token != 0u) {
        (void)qs_mem_write32(g->mem, token, 0u);
    }
    cpu->r[0] = token;
    return QS_OK;
}

/* ---- OSAtomic / barriers ----------------------------------------------- */

static int shim_osatomic_add32(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t amount = cpu->r[0], ptr = cpu->r[1], old = 0u;
    (void)mem;
    g->import_calls++;
    if (ptr == 0u || qs_mem_read32(g->mem, ptr, &old) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    (void)qs_mem_write32(g->mem, ptr, old + amount);
    cpu->r[0] = old;
    return QS_OK;
}

static int shim_osatomic_inc32(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t ptr = cpu->r[0], old = 0u;
    (void)mem;
    g->import_calls++;
    if (ptr == 0u || qs_mem_read32(g->mem, ptr, &old) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    (void)qs_mem_write32(g->mem, ptr, old + 1u);
    cpu->r[0] = old;
    return QS_OK;
}

static int shim_osatomic_dec32(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t ptr = cpu->r[0], old = 0u;
    (void)mem;
    g->import_calls++;
    if (ptr == 0u || qs_mem_read32(g->mem, ptr, &old) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    (void)qs_mem_write32(g->mem, ptr, old - 1u);
    cpu->r[0] = old;
    return QS_OK;
}

static int shim_osatomic_cas32(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsGcd *g = (QsGcd *)user;
    uint32_t old = cpu->r[0], next = cpu->r[1], ptr = cpu->r[2], cur = 0u;
    (void)mem;
    g->import_calls++;
    if (ptr == 0u || qs_mem_read32(g->mem, ptr, &cur) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (cur == old) {
        (void)qs_mem_write32(g->mem, ptr, next);
        cpu->r[0] = 1u;
    } else {
        cpu->r[0] = 0u;
    }
    return QS_OK;
}

int qs_gcd_init(QsGcd *g, QsGuestMemory *mem, QsHeap *heap,
                QsDispatch *dispatch) {
    if (g == NULL || mem == NULL || dispatch == NULL) {
        return QS_ERR_ARG;
    }
    memset(g, 0, sizeof *g);
    g->mem = mem;
    g->heap = heap;
    g->dispatch = dispatch;
    return QS_OK;
}

void qs_gcd_stop_workers(QsGcd *g) {
    QsGcdWorkerPool *pool;
    uint32_t i;
    if (g == NULL || g->worker_pool == NULL) {
        return;
    }
    pool = (QsGcdWorkerPool *)g->worker_pool;
    gcd_lock(&pool->lock);
    pool->stop = 1;
    gcd_cond_broadcast(&pool->cond);
    gcd_unlock(&pool->lock);
    for (i = 0u; i < pool->thread_count; i++) {
#if defined(_WIN32)
        WaitForSingleObject(pool->threads[i], INFINITE);
        CloseHandle(pool->threads[i]);
#else
        (void)pthread_join(pool->threads[i], NULL);
#endif
    }
    gcd_cond_destroy(&pool->cond);
    gcd_lock_destroy(&pool->lock);
    free(pool);
    g->worker_pool = NULL;
    g->worker_count = 0u;
}

int qs_gcd_start_workers(QsGcd *g, uint32_t count) {
    QsGcdWorkerPool *pool;
    uint32_t i;
    if (g == NULL) {
        return QS_ERR_ARG;
    }
    if (count == 0u) {
        qs_gcd_stop_workers(g);
        return QS_OK;
    }
    if (count > QS_GCD_MAX_WORKERS) {
        return QS_ERR_RANGE;
    }
    if (g->worker_pool != NULL) {
        qs_gcd_stop_workers(g);
    }
    pool = (QsGcdWorkerPool *)calloc(1u, sizeof *pool);
    if (pool == NULL) {
        return QS_ERR_NOMEM;
    }
    pool->g = g;
    gcd_lock_init(&pool->lock);
    gcd_cond_init(&pool->cond);
    g->worker_pool = pool;
    g->worker_count = count;
    g->worker_errors = 0u;
    g->last_worker_error[0] = '\0';
    for (i = 0u; i < count; i++) {
#if defined(_WIN32)
        pool->threads[i] = CreateThread(NULL, 0, gcd_worker_main, pool, 0, NULL);
        if (pool->threads[i] == NULL) {
            break;
        }
#else
        if (pthread_create(&pool->threads[i], NULL, gcd_worker_main, pool) !=
            0) {
            break;
        }
#endif
        pool->thread_count++;
    }
    if (pool->thread_count == 0u) {
        gcd_cond_destroy(&pool->cond);
        gcd_lock_destroy(&pool->lock);
        free(pool);
        g->worker_pool = NULL;
        g->worker_count = 0u;
        return QS_ERR_NOMEM;
    }
    return QS_OK;
}

uint32_t qs_gcd_worker_count(const QsGcd *g) {
    return g != NULL ? g->worker_count : 0u;
}

uint32_t qs_gcd_worker_pending(const QsGcd *g) {
    QsGcdWorkerPool *pool;
    uint32_t n;
    if (g == NULL || g->worker_pool == NULL) {
        return 0u;
    }
    pool = (QsGcdWorkerPool *)g->worker_pool;
    gcd_lock(&pool->lock);
    n = pool->count + pool->active;
    gcd_unlock(&pool->lock);
    return n;
}

int qs_gcd_wait_idle(QsGcd *g, uint32_t timeout_ms) {
    QsGcdWorkerPool *pool;
    uint32_t waited = 0u;
    if (g == NULL || g->worker_pool == NULL) {
        return QS_OK;
    }
    pool = (QsGcdWorkerPool *)g->worker_pool;
    for (;;) {
        uint32_t pending;
        gcd_lock(&pool->lock);
        pending = pool->count + pool->active;
        gcd_unlock(&pool->lock);
        if (pending == 0u) {
            return QS_OK;
        }
        if (waited >= timeout_ms) {
            return QS_ERR_TIMEOUT;
        }
        gcd_sleep_ms(1u);
        waited++;
    }
}

const char *qs_gcd_worker_error(const QsGcd *g) {
    return g != NULL ? g->last_worker_error : "";
}

void qs_gcd_set_imports(QsGcd *g, QsImportBridge *imports,
                        const QsLoadedImage *image) {
    if (g != NULL) {
        g->imports = imports;
        g->image = image;
    }
}

void qs_gcd_destroy(QsGcd *g) {
    if (g != NULL) {
        qs_gcd_stop_workers(g);
        memset(g, 0, sizeof *g);
    }
}

void qs_gcd_set_queued_mode(QsGcd *g, int enabled) {
    if (g != NULL) {
        g->queued_mode = enabled != 0;
    }
}

void qs_gcd_set_time_ms(QsGcd *g, uint64_t now_ms) {
    if (g != NULL) {
        g->now_ms = now_ms;
    }
}

uint32_t qs_gcd_pending(const QsGcd *g) {
    uint32_t i, n = 0u;
    if (g == NULL) {
        return 0u;
    }
    for (i = 0u; i < QS_GCD_MAX_TASKS; i++) {
        if (g->tasks[i].used) {
            n++;
        }
    }
    return n;
}

const char *qs_gcd_deadlock_info(const QsGcd *g) {
    return g != NULL ? g->last_deadlock : "";
}

int qs_gcd_pump_once(QsGcd *g, QsCpu *cpu, uint32_t *ran_out) {
    uint32_t i, chosen = QS_GCD_MAX_TASKS;
    uint64_t best = 0u;
    QsGcdTask task;
    QsGcdQueue *q;
    int st;
    if (ran_out != NULL) {
        *ran_out = 0u;
    }
    if (g == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < QS_GCD_MAX_TASKS; i++) {
        QsGcdQueue *tq;
        if (!g->tasks[i].used || g->tasks[i].due_ms > g->now_ms) {
            continue;
        }
        tq = gcd_queue_for(g, g->tasks[i].queue);
        if (tq != NULL && tq->suspended) {
            continue;
        }
        if (chosen == QS_GCD_MAX_TASKS || g->tasks[i].seq < best) {
            chosen = i;
            best = g->tasks[i].seq;
        }
    }
    if (chosen == QS_GCD_MAX_TASKS) {
        return QS_OK;
    }
    task = g->tasks[chosen];
    g->tasks[chosen].used = 0;
    q = gcd_queue_for(g, task.queue);
    if (q != NULL && q->pending > 0u) {
        q->pending--;
    }
    st = gcd_invoke_queue(g, cpu, task.block, task.block, task.queue);
    if (ran_out != NULL) {
        *ran_out = 1u;
    }
    if (st == QS_OK) {
        g->pumped_tasks++;
    }
    return st;
}

int qs_gcd_pump(QsGcd *g, QsCpu *cpu, uint32_t max_tasks, uint32_t *ran_out) {
    uint32_t ran = 0u, one = 0u;
    int st = QS_OK;
    if (ran_out != NULL) {
        *ran_out = 0u;
    }
    if (g == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    while (max_tasks == 0u || ran < max_tasks) {
        st = qs_gcd_pump_once(g, cpu, &one);
        if (st != QS_OK) {
            break;
        }
        if (one == 0u) {
            break;
        }
        ran += one;
    }
    if (ran_out != NULL) {
        *ran_out = ran;
    }
    return st;
}

int qs_gcd_register_imports(QsImportBridge *b, QsGcd *g) {
    struct {
        const char *name;
        QsImportFn fn;
    } table[] = {
        {"_dispatch_async", shim_dispatch_async},
        {"_dispatch_sync", shim_dispatch_sync},
        {"_dispatch_barrier_async", shim_dispatch_async},
        {"_dispatch_barrier_sync", shim_dispatch_sync},
        {"_dispatch_once", shim_dispatch_once},
        {"_dispatch_after", shim_dispatch_after},
        {"_dispatch_apply", shim_dispatch_apply},
        {"_dispatch_queue_create", shim_dispatch_queue_create},
        {"_dispatch_get_global_queue", shim_dispatch_get_global_queue},
        {"_dispatch_get_main_queue", shim_dispatch_get_main_queue},
        {"_dispatch_set_target_queue", shim_dispatch_noop},
        {"_dispatch_suspend", shim_dispatch_suspend},
        {"_dispatch_resume", shim_dispatch_resume},
        {"_dispatch_release", shim_dispatch_noop},
        {"_dispatch_retain", shim_dispatch_noop},
        {"_dispatch_group_create", shim_dispatch_group_create},
        {"_dispatch_group_enter", shim_dispatch_group_enter},
        {"_dispatch_group_leave", shim_dispatch_group_leave},
        {"_dispatch_group_wait", shim_dispatch_noop},
        {"_dispatch_group_notify", shim_dispatch_group_notify},
        {"_dispatch_semaphore_create", shim_dispatch_semaphore_create},
        {"_dispatch_semaphore_create_signal",
         shim_dispatch_semaphore_create_signal},
        {"_dispatch_semaphore_signal", shim_dispatch_semaphore_signal},
        {"_dispatch_semaphore_wait", shim_dispatch_semaphore_wait},
        {"_OSAtomicAdd32", shim_osatomic_add32},
        {"_OSAtomicIncrement32", shim_osatomic_inc32},
        {"_OSAtomicDecrement32", shim_osatomic_dec32},
        {"_OSAtomicCompareAndSwap32", shim_osatomic_cas32},
        {"_OSMemoryBarrier", shim_dispatch_noop},
    };
    size_t i;
    if (b == NULL || g == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < sizeof table / sizeof table[0]; i++) {
        int st = qs_import_register(b, table[i].name, table[i].fn, g);
        if (st != QS_OK) {
            return st;
        }
    }
    return QS_OK;
}
