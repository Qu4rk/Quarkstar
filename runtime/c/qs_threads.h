/* Quarkstar guest pthread registry (cooperative single-host-thread model).
 *
 * Guest pthread_create threads are recorded here with their own QsCpu and a
 * dedicated mapped stack. The host pumps them cooperatively between guest
 * frames; a guest usleep yields back to the host loop so other guest work can
 * continue. No host concurrency is introduced. */
#ifndef QS_THREADS_H
#define QS_THREADS_H

#include "qs_loader.h"
#include "qs_runtime.h"

#define QS_MAX_GUEST_THREADS 64
#define QS_THREAD_STACK_SIZE 0x00100000u
#define QS_THREAD_STACK_BASE 0x50000000u
#define QS_THREAD_DEFAULT_BUDGET 200000u

typedef struct QsGuestThread {
    uint32_t tid;
    uint32_t start_va;
    uint32_t arg;
    uint32_t stack_base;
    uint32_t stack_size;
    uint64_t wake_ms;
    int active;
    int finished;
    int started;
    uint32_t exit_value;
    uint32_t tls[64];
    QsCpu cpu;
} QsGuestThread;

void qs_threads_reset(QsGuestMemory *mem);
int qs_threads_create(QsGuestMemory *mem, uint32_t start, uint32_t arg,
                      uint32_t *out_tid);
/* Start a thread directly at a guest entry with r0/r1/r2 preset (used for
 * Objective-C performSelectorInBackground:withObject:). */
int qs_threads_create_dispatch(QsGuestMemory *mem, uint32_t entry,
                               uint32_t r0, uint32_t r1, uint32_t r2,
                               uint32_t *out_tid);
int qs_threads_active(void);
int qs_threads_count(void);
QsGuestThread *qs_threads_at(int index);
int qs_threads_current(void);
void qs_threads_set_current(int tid);
/* Called by guest-thread usleep: records the delay and requests a yield. */
int qs_threads_usleep(QsCpu *cpu, uint32_t usec);
uint32_t qs_threads_last_yield_us(void);

/* Cooperative guest pthread synchronization. */
void qs_threads_set_now_ms(uint64_t ms);
uint64_t qs_threads_now_ms(void);
void qs_threads_wake_all(void);
uint32_t qs_threads_self_id(void);
QsGuestThread *qs_threads_find(uint32_t tid);
int qs_threads_tls_get(uint32_t key, uint32_t *out);
int qs_threads_tls_set(uint32_t key, uint32_t value);
int qs_sync_mutex_init(uint32_t addr, uint32_t attr);
int qs_sync_mutex_destroy(uint32_t addr);
int qs_sync_mutexattr_init(uint32_t addr);
int qs_sync_mutexattr_settype(uint32_t addr, int type);
int qs_sync_mutexattr_destroy(uint32_t addr);
/* Return 0 when the operation completed (with *out = guest result), or 1
 * when the calling guest thread must be retried later (QS_BLOCKED). */
int qs_sync_mutex_lock(uint32_t addr, int try_only, uint32_t *out);
int qs_sync_mutex_unlock(uint32_t addr, uint32_t *out);
int qs_sync_cond_wait(uint32_t cond, uint32_t mutex, int timed,
                      uint64_t deadline_ms, uint32_t *out);
int qs_sync_cond_signal(uint32_t cond, int broadcast);

#endif
