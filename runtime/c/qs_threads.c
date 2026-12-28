/* Quarkstar guest pthread registry implementation. */
#include "qs_threads.h"

#include <string.h>

#define QS_SYNC_MAX_MUTEXES 32768u
#define QS_SYNC_MAX_ATTRS 1024u
#define QS_SYNC_MAX_WAITERS (QS_MAX_GUEST_THREADS + 1)
#define QS_MAIN_SELF_ID 0x5001u

typedef struct QsSyncMutex {
    uint32_t addr;
    int used;
    int recursive;
    int32_t owner; /* guest pthread_self id, -1 when unlocked */
    uint32_t depth;
} QsSyncMutex;

typedef struct QsSyncAttr {
    uint32_t addr;
    int used;
    int type;
} QsSyncAttr;

typedef struct QsSyncWaiter {
    int used;
    uint32_t self;
    uint32_t cond;
    int wake;
    int timed;
    int timed_out;
    uint64_t deadline_ms;
} QsSyncWaiter;

static QsGuestThread g_threads[QS_MAX_GUEST_THREADS];
static int g_thread_count = 0;
static uint32_t g_next_tid = 0x1002u;
static int g_current_tid = 0;
static uint32_t g_last_yield_us = 0u;
static uint64_t g_now_ms = 0u;
static uint32_t g_main_tls[64];
static QsSyncMutex g_mutexes[QS_SYNC_MAX_MUTEXES];
static QsSyncAttr g_attrs[QS_SYNC_MAX_ATTRS];
static QsSyncWaiter g_waiters[QS_SYNC_MAX_WAITERS];

void qs_threads_reset(QsGuestMemory *mem) {
    int i;
    (void)mem;
    memset(g_threads, 0, sizeof g_threads);
    g_thread_count = 0;
    g_next_tid = 0x1002u;
    g_current_tid = 0;
    g_last_yield_us = 0u;
    g_now_ms = 0u;
    memset(g_main_tls, 0, sizeof g_main_tls);
    memset(g_mutexes, 0, sizeof g_mutexes);
    memset(g_attrs, 0, sizeof g_attrs);
    memset(g_waiters, 0, sizeof g_waiters);
    (void)i;
}

static int qs_threads_create_regs(QsGuestMemory *mem, uint32_t entry,
                                  uint32_t r0, uint32_t r1, uint32_t r2,
                                  uint32_t *out_tid) {
    QsGuestThread *t;
    uint32_t base, sp;
    int st;
    if (mem == NULL || entry == 0u || out_tid == NULL) {
        return QS_ERR_ARG;
    }
    if (g_thread_count >= QS_MAX_GUEST_THREADS) {
        return QS_ERR_TOO_MANY;
    }
    base = QS_THREAD_STACK_BASE + (uint32_t)g_thread_count * QS_THREAD_STACK_SIZE;
    st = qs_mem_map(mem, base, QS_THREAD_STACK_SIZE, NULL, 0u,
                    QS_PROT_READ | QS_PROT_WRITE, "__QSTHREAD");
    if (st != QS_OK) {
        return st;
    }
    t = &g_threads[g_thread_count];
    memset(t, 0, sizeof *t);
    t->tid = g_next_tid++;
    t->start_va = entry;
    t->arg = r0;
    t->stack_base = base;
    t->stack_size = QS_THREAD_STACK_SIZE;
    sp = (base + QS_THREAD_STACK_SIZE - 16u) & ~7u;
    t->cpu.r[0] = r0;
    t->cpu.r[1] = r1;
    t->cpu.r[2] = r2;
    t->cpu.r[13] = sp;
    t->cpu.r[14] = 0u;
    t->cpu.r[15] = entry;
    t->active = 1;
    t->finished = 0;
    t->started = 0;
    t->wake_ms = 0u;
    g_thread_count++;
    *out_tid = t->tid;
    return QS_OK;
}

int qs_threads_create(QsGuestMemory *mem, uint32_t start, uint32_t arg,
                      uint32_t *out_tid) {
    return qs_threads_create_regs(mem, start, arg, 0u, 0u, out_tid);
}

int qs_threads_create_dispatch(QsGuestMemory *mem, uint32_t entry,
                               uint32_t r0, uint32_t r1, uint32_t r2,
                               uint32_t *out_tid) {
    return qs_threads_create_regs(mem, entry, r0, r1, r2, out_tid);
}

int qs_threads_active(void) {
    int i;
    for (i = 0; i < g_thread_count; i++) {
        if (g_threads[i].active && !g_threads[i].finished) {
            return 1;
        }
    }
    return 0;
}

int qs_threads_count(void) {
    return g_thread_count;
}

QsGuestThread *qs_threads_at(int index) {
    if (index < 0 || index >= g_thread_count) {
        return NULL;
    }
    return &g_threads[index];
}

int qs_threads_current(void) {
    return g_current_tid;
}

void qs_threads_set_current(int tid) {
    g_current_tid = tid;
}

int qs_threads_usleep(QsCpu *cpu, uint32_t usec) {
    (void)cpu;
    if (g_current_tid == 0) {
        return 0;
    }
    g_last_yield_us = usec;
    return 1;
}

uint32_t qs_threads_last_yield_us(void) {
    return g_last_yield_us;
}

void qs_threads_set_now_ms(uint64_t ms) {
    g_now_ms = ms;
}

uint64_t qs_threads_now_ms(void) {
    return g_now_ms;
}

void qs_threads_wake_all(void) {
    int i;
    for (i = 0; i < g_thread_count; i++) {
        if (g_threads[i].active && !g_threads[i].finished) {
            g_threads[i].wake_ms = 0u;
        }
    }
}

uint32_t qs_threads_self_id(void) {
    if (g_current_tid == 0) {
        return QS_MAIN_SELF_ID;
    }
    return (uint32_t)g_current_tid;
}

QsGuestThread *qs_threads_find(uint32_t tid) {
    int i;
    for (i = 0; i < g_thread_count; i++) {
        if (g_threads[i].tid == tid) {
            return &g_threads[i];
        }
    }
    return NULL;
}

int qs_threads_tls_get(uint32_t key, uint32_t *out) {
    if (out == NULL || key >= 64u) {
        return 0;
    }
    if (g_current_tid == 0) {
        *out = g_main_tls[key];
        return 1;
    }
    {
        QsGuestThread *t = qs_threads_find((uint32_t)g_current_tid);
        if (t == NULL) {
            return 0;
        }
        *out = t->tls[key];
        return 1;
    }
}

int qs_threads_tls_set(uint32_t key, uint32_t value) {
    if (key >= 64u) {
        return 0;
    }
    if (g_current_tid == 0) {
        g_main_tls[key] = value;
        return 1;
    }
    {
        QsGuestThread *t = qs_threads_find((uint32_t)g_current_tid);
        if (t == NULL) {
            return 0;
        }
        t->tls[key] = value;
        return 1;
    }
}

static QsSyncMutex *sync_find_mutex(uint32_t addr, int create) {
    uint32_t start, probe;
    QsSyncMutex *tomb = NULL;
    if (addr == 0u) {
        return NULL;
    }
    start = (addr * 2654435761u) & (QS_SYNC_MAX_MUTEXES - 1u);
    for (probe = 0u; probe < QS_SYNC_MAX_MUTEXES; probe++) {
        QsSyncMutex *m = &g_mutexes[(start + probe) &
                                    (QS_SYNC_MAX_MUTEXES - 1u)];
        if (m->used == 0) {
            if (!create) {
                return NULL;
            }
            if (tomb != NULL) {
                m = tomb;
            }
            m->addr = addr;
            m->used = 1;
            m->recursive = 0;
            m->owner = -1;
            m->depth = 0u;
            return m;
        }
        if (m->used == 1 && m->addr == addr) {
            return m;
        }
        if (m->used == 2 && tomb == NULL) {
            tomb = m;
        }
    }
    if (create && tomb != NULL) {
        tomb->addr = addr;
        tomb->used = 1;
        tomb->recursive = 0;
        tomb->owner = -1;
        tomb->depth = 0u;
        return tomb;
    }
    return NULL;
}

static QsSyncAttr *sync_find_attr(uint32_t addr, int create) {
    uint32_t start, probe;
    QsSyncAttr *tomb = NULL;
    if (addr == 0u) {
        return NULL;
    }
    start = (addr * 2654435761u) & (QS_SYNC_MAX_ATTRS - 1u);
    for (probe = 0u; probe < QS_SYNC_MAX_ATTRS; probe++) {
        QsSyncAttr *a = &g_attrs[(start + probe) &
                                 (QS_SYNC_MAX_ATTRS - 1u)];
        if (a->used == 0) {
            if (!create) {
                return NULL;
            }
            if (tomb != NULL) {
                a = tomb;
            }
            a->addr = addr;
            a->used = 1;
            a->type = 0;
            return a;
        }
        if (a->used == 1 && a->addr == addr) {
            return a;
        }
        if (a->used == 2 && tomb == NULL) {
            tomb = a;
        }
    }
    if (create && tomb != NULL) {
        tomb->addr = addr;
        tomb->used = 1;
        tomb->type = 0;
        return tomb;
    }
    return NULL;
}

int qs_sync_mutexattr_init(uint32_t addr) {
    QsSyncAttr *a = sync_find_attr(addr, 1);
    if (a == NULL) {
        return addr == 0u ? 0 : -1;
    }
    a->type = 0;
    return 0;
}

int qs_sync_mutexattr_settype(uint32_t addr, int type) {
    QsSyncAttr *a = sync_find_attr(addr, 1);
    if (a == NULL) {
        return addr == 0u ? 0 : -1;
    }
    a->type = type;
    return 0;
}

int qs_sync_mutexattr_destroy(uint32_t addr) {
    QsSyncAttr *a = sync_find_attr(addr, 0);
    if (a != NULL) {
        a->used = 2;
    }
    return 0;
}

int qs_sync_mutex_init(uint32_t addr, uint32_t attr) {
    QsSyncMutex *m;
    QsSyncAttr *a;
    if (addr == 0u) {
        return 0;
    }
    m = sync_find_mutex(addr, 1);
    if (m == NULL) {
        return -1;
    }
    m->owner = -1;
    m->depth = 0u;
    m->recursive = 0;
    a = sync_find_attr(attr, 0);
    if (a != NULL && a->type == 2) {
        m->recursive = 1;
    }
    return 0;
}

int qs_sync_mutex_destroy(uint32_t addr) {
    QsSyncMutex *m = sync_find_mutex(addr, 0);
    if (m != NULL) {
        m->used = 2;
        m->owner = -1;
        m->depth = 0u;
    }
    return 0;
}

int qs_sync_mutex_lock(uint32_t addr, int try_only, uint32_t *out) {
    uint32_t self = qs_threads_self_id();
    QsSyncMutex *m;
    if (addr == 0u) {
        if (out != NULL) {
            *out = 0u;
        }
        return 0;
    }
    m = sync_find_mutex(addr, 1);
    if (m == NULL) {
        if (out != NULL) {
            *out = 11u;
        }
        return 0;
    }
    if (m->owner == -1 || (uint32_t)m->owner == self) {
        m->owner = (int32_t)self;
        m->depth++;
        if (out != NULL) {
            *out = 0u;
        }
        return 0;
    }
    if (try_only) {
        if (out != NULL) {
            *out = 16u; /* EBUSY */
        }
        return 0;
    }
    return 1;
}

int qs_sync_mutex_unlock(uint32_t addr, uint32_t *out) {
    uint32_t self = qs_threads_self_id();
    QsSyncMutex *m;
    if (addr == 0u) {
        if (out != NULL) {
            *out = 0u;
        }
        return 0;
    }
    m = sync_find_mutex(addr, 0);
    if (m == NULL) {
        if (out != NULL) {
            *out = 0u;
        }
        return 0;
    }
    if (m->owner == (int32_t)self) {
        if (m->depth > 1u) {
            m->depth--;
        } else {
            m->depth = 0u;
            m->owner = -1;
        }
    }
    if (out != NULL) {
        *out = 0u;
    }
    return 0;
}

static QsSyncWaiter *sync_find_waiter(uint32_t self, int create) {
    int i, free_slot = -1;
    for (i = 0; i < QS_SYNC_MAX_WAITERS; i++) {
        if (g_waiters[i].used && g_waiters[i].self == self) {
            return &g_waiters[i];
        }
        if (!g_waiters[i].used && free_slot < 0) {
            free_slot = i;
        }
    }
    if (!create || free_slot < 0) {
        return NULL;
    }
    memset(&g_waiters[free_slot], 0, sizeof g_waiters[free_slot]);
    g_waiters[free_slot].used = 1;
    g_waiters[free_slot].self = self;
    return &g_waiters[free_slot];
}

int qs_sync_cond_wait(uint32_t cond, uint32_t mutex, int timed,
                      uint64_t deadline_ms, uint32_t *out) {
    uint32_t self = qs_threads_self_id();
    QsSyncWaiter *w = sync_find_waiter(self, 0);
    if (cond == 0u) {
        if (out != NULL) {
            *out = 0u;
        }
        return 0;
    }
    if (w == NULL) {
        QsSyncMutex *m;
        w = sync_find_waiter(self, 1);
        if (w == NULL) {
            if (out != NULL) {
                *out = 11u;
            }
            return 0;
        }
        m = sync_find_mutex(mutex, 0);
        if (m != NULL && m->owner == (int32_t)self) {
            if (m->depth > 1u) {
                m->depth--;
            } else {
                m->depth = 0u;
                m->owner = -1;
            }
        }
        w->cond = cond;
        w->wake = 0;
        w->timed = timed;
        w->timed_out = 0;
        w->deadline_ms = deadline_ms;
        return 1;
    }
    if (!w->wake) {
        if (w->timed && qs_threads_now_ms() >= w->deadline_ms) {
            w->wake = 1;
            w->timed_out = 1;
        } else {
            return 1;
        }
    }
    if (mutex != 0u) {
        QsSyncMutex *m = sync_find_mutex(mutex, 1);
        if (m != NULL && m->owner != -1 && (uint32_t)m->owner != self) {
            return 1;
        }
        if (m != NULL) {
            if (m->owner == (int32_t)self) {
                m->depth++;
            } else {
                m->owner = (int32_t)self;
                m->depth = 1u;
            }
        }
    }
    {
        uint32_t result = w->timed_out ? 60u : 0u; /* ETIMEDOUT */
        w->used = 0;
        if (out != NULL) {
            *out = result;
        }
    }
    return 0;
}

int qs_sync_cond_signal(uint32_t cond, int broadcast) {
    int i;
    if (cond == 0u) {
        return 0;
    }
    for (i = 0; i < QS_SYNC_MAX_WAITERS; i++) {
        if (g_waiters[i].used && g_waiters[i].cond == cond &&
            !g_waiters[i].wake) {
            g_waiters[i].wake = 1;
            if (!broadcast) {
                break;
            }
        }
    }
    return 0;
}
