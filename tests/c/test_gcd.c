/* Synthetic tests for the C runtime GCD / libdispatch and OSAtomic shims. */
#include "qs_gcd.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static int block_calls = 0;
static uint32_t last_block_arg = 0u;
static uint32_t last_block_block = 0u;

static void test_block(QsCpu *cpu) {
    block_calls++;
    last_block_arg = cpu->r[0];
    last_block_block = cpu->r[0];
    cpu->r[0] = 0x1234u;
}

static int worker_calls = 0;

static void worker_block(QsCpu *cpu) {
    worker_calls++;
    cpu->r[0] = 0x4321u;
    cpu->r[15] = 0u;
}

static int call(QsImportBridge *ib, QsGuestMemory *mem, QsCpu *cpu,
                const char *name) {
    return qs_import_call(ib, mem, cpu, name, 0);
}

int main(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsDispatch dispatch;
    QsGcd gcd;
    QsImportBridge ib;
    QsCpu cpu;
    uint32_t block, once = 0x20000u, pred, token, t1;
    uint8_t invoke[4];

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x10000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "gcd") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    CHECK(qs_dispatch_init(&dispatch) == QS_OK);
    CHECK(qs_import_init(&ib) == QS_OK);
    CHECK(qs_gcd_init(&gcd, &mem, &heap, &dispatch) == QS_OK);
    CHECK(qs_gcd_register_imports(&ib, &gcd) == QS_OK);

    /* Synthetic guest block at 0x20100: isa=0, flags=0, invoke=0x5001. */
    block = 0x20100u;
    memset(invoke, 0, sizeof invoke);
    CHECK(qs_mem_write(&mem, block + 8u, invoke, 4u) == QS_OK);
    CHECK(qs_mem_write32(&mem, block + 12u, 0x5001u) == QS_OK);
    CHECK(qs_dispatch_register(&dispatch, 0x5000u, test_block) == QS_OK);

    /* dispatch_sync invokes the block through the dispatch table. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x777u; /* queue token */
    cpu.r[1] = block;
    CHECK(call(&ib, &mem, &cpu, "_dispatch_sync") == QS_OK);
    CHECK(block_calls == 1);
    CHECK(last_block_arg == block);
    CHECK(gcd.blocks_invoked == 1u);

    /* dispatch_async invokes immediately in deterministic mode. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x777u;
    cpu.r[1] = block;
    CHECK(call(&ib, &mem, &cpu, "_dispatch_async") == QS_OK);
    CHECK(block_calls == 2);

    /* dispatch_once runs exactly once and sets the predicate to ~0. */
    CHECK(qs_mem_write32(&mem, once, 0u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = once;
    cpu.r[1] = block;
    CHECK(call(&ib, &mem, &cpu, "_dispatch_once") == QS_OK);
    CHECK(qs_mem_read32(&mem, once, &pred) == QS_OK && pred == 0xFFFFFFFFu);
    CHECK(block_calls == 3);
    qs_cpu_reset(&cpu);
    cpu.r[0] = once;
    cpu.r[1] = block;
    CHECK(call(&ib, &mem, &cpu, "_dispatch_once") == QS_OK);
    CHECK(block_calls == 3);

    /* dispatch_after takes the block in r3 (64-bit when in r0:r1). */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    cpu.r[1] = 1u;
    cpu.r[2] = 0x777u;
    cpu.r[3] = block;
    CHECK(call(&ib, &mem, &cpu, "_dispatch_after") == QS_OK);
    CHECK(block_calls == 4);

    /* dispatch_apply passes the iteration index in r0. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 3u;
    cpu.r[1] = 0x777u;
    cpu.r[2] = block;
    CHECK(call(&ib, &mem, &cpu, "_dispatch_apply") == QS_OK);
    CHECK(block_calls == 7);
    CHECK(last_block_arg == 2u);

    /* Queue tokens. */
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_dispatch_queue_create") == QS_OK);
    token = cpu.r[0];
    CHECK(token != 0u);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_dispatch_get_global_queue") == QS_OK);
    t1 = cpu.r[0];
    CHECK(t1 != 0u);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_dispatch_get_global_queue") == QS_OK);
    CHECK(cpu.r[0] == t1);
    qs_cpu_reset(&cpu);
    cpu.r[0] = token;
    CHECK(call(&ib, &mem, &cpu, "_dispatch_release") == QS_OK);

    /* Groups: enter/leave/notify. */
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_dispatch_group_create") == QS_OK);
    CHECK(cpu.r[0] != 0u);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_dispatch_group_enter") == QS_OK);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_dispatch_group_leave") == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x10u;
    cpu.r[1] = 0x20u;
    cpu.r[2] = block;
    CHECK(call(&ib, &mem, &cpu, "_dispatch_group_notify") == QS_OK);
    CHECK(block_calls == 8);
    CHECK(gcd.group_enters == 1u && gcd.group_leaves == 1u);

    /* Semaphores. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 2u;
    CHECK(call(&ib, &mem, &cpu, "_dispatch_semaphore_create") == QS_OK);
    token = cpu.r[0];
    CHECK(token != 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = token;
    CHECK(call(&ib, &mem, &cpu, "_dispatch_semaphore_wait") == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = token;
    CHECK(call(&ib, &mem, &cpu, "_dispatch_semaphore_signal") == QS_OK);
    CHECK(qs_mem_read32(&mem, token, &t1) == QS_OK && t1 == 2u);

    /* OSAtomic operations. */
    CHECK(qs_mem_write32(&mem, 0x20200u, 10u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 5u;
    cpu.r[1] = 0x20200u;
    CHECK(call(&ib, &mem, &cpu, "_OSAtomicAdd32") == QS_OK && cpu.r[0] == 10u);
    CHECK(qs_mem_read32(&mem, 0x20200u, &t1) == QS_OK && t1 == 15u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20200u;
    CHECK(call(&ib, &mem, &cpu, "_OSAtomicIncrement32") == QS_OK &&
          cpu.r[0] == 15u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20200u;
    CHECK(call(&ib, &mem, &cpu, "_OSAtomicDecrement32") == QS_OK &&
          cpu.r[0] == 16u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 15u;
    cpu.r[1] = 99u;
    cpu.r[2] = 0x20200u;
    CHECK(call(&ib, &mem, &cpu, "_OSAtomicCompareAndSwap32") == QS_OK &&
          cpu.r[0] == 1u);
    CHECK(qs_mem_read32(&mem, 0x20200u, &t1) == QS_OK && t1 == 99u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 1u;
    cpu.r[1] = 7u;
    cpu.r[2] = 0x20200u;
    CHECK(call(&ib, &mem, &cpu, "_OSAtomicCompareAndSwap32") == QS_OK &&
          cpu.r[0] == 0u);
    CHECK(qs_mem_read32(&mem, 0x20200u, &t1) == QS_OK && t1 == 99u);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_OSMemoryBarrier") == QS_OK);

    /* Queued mode: async/after defer until the host pump; same-queue sync
     * reports a deadlock diagnostic instead of recursing. */
    {
        int before_calls = block_calls;
        uint32_t qtoken, ran = 0u;
        qs_cpu_reset(&cpu);
        CHECK(call(&ib, &mem, &cpu, "_dispatch_queue_create") == QS_OK);
        qtoken = cpu.r[0];
        CHECK(qtoken != 0u);
        qs_gcd_set_queued_mode(&gcd, 1);
        qs_gcd_set_time_ms(&gcd, 1000u);
        qs_cpu_reset(&cpu);
        cpu.r[0] = qtoken;
        cpu.r[1] = block;
        CHECK(call(&ib, &mem, &cpu, "_dispatch_async") == QS_OK);
        CHECK(qs_gcd_pending(&gcd) == 1u);
        CHECK(block_calls == before_calls);
        /* after +50 ms: not due at 1000, due at 1060 */
        qs_cpu_reset(&cpu);
        cpu.r[0] = 50000000u; /* low ns */
        cpu.r[1] = 0u;        /* high ns */
        cpu.r[2] = qtoken;
        cpu.r[3] = block;
        CHECK(call(&ib, &mem, &cpu, "_dispatch_after") == QS_OK);
        CHECK(qs_gcd_pending(&gcd) == 2u);
        CHECK(qs_gcd_pump_once(&gcd, &cpu, &ran) == QS_OK && ran == 1u);
        CHECK(block_calls == before_calls + 1);
        CHECK(qs_gcd_pending(&gcd) == 1u);
        qs_gcd_set_time_ms(&gcd, 1060u);
        CHECK(qs_gcd_pump(&gcd, &cpu, 8u, &ran) == QS_OK && ran == 1u);
        CHECK(block_calls == before_calls + 2);
        CHECK(qs_gcd_pending(&gcd) == 0u);
        /* Deadlock diagnostic for dispatch_sync on the current queue. */
        gcd.current_queue = qtoken;
        qs_cpu_reset(&cpu);
        cpu.r[0] = qtoken;
        cpu.r[1] = block;
        CHECK(call(&ib, &mem, &cpu, "_dispatch_sync") == QS_ERR_UNSUPPORTED);
        CHECK(gcd.deadlock_detections == 1u);
        CHECK(strstr(qs_gcd_deadlock_info(&gcd), "current serial queue") !=
              NULL);
        CHECK(block_calls == before_calls + 2);
        gcd.current_queue = 0u;
        qs_gcd_set_queued_mode(&gcd, 0);
    }

    /* Real worker-thread pool for the global concurrent queue. */
    {
        uint32_t gq, mq, wblock;
        int i;
        CHECK(qs_gcd_start_workers(&gcd, 9u) == QS_ERR_RANGE);
        CHECK(qs_gcd_worker_count(&gcd) == 0u);
        CHECK(qs_gcd_start_workers(&gcd, 2u) == QS_OK);
        CHECK(qs_gcd_worker_count(&gcd) == 2u);
        qs_cpu_reset(&cpu);
        CHECK(call(&ib, &mem, &cpu, "_dispatch_get_global_queue") == QS_OK);
        gq = cpu.r[0];
        qs_cpu_reset(&cpu);
        CHECK(call(&ib, &mem, &cpu, "_dispatch_get_main_queue") == QS_OK);
        mq = cpu.r[0];
        CHECK(gq != 0u && mq != 0u && gq != mq);
        wblock = 0x20300u;
        memset(invoke, 0, sizeof invoke);
        CHECK(qs_mem_write(&mem, wblock + 8u, invoke, 4u) == QS_OK);
        CHECK(qs_mem_write32(&mem, wblock + 12u, 0x5101u) == QS_OK);
        CHECK(qs_dispatch_register(&dispatch, 0x5100u, worker_block) == QS_OK);
        for (i = 0; i < 4; i++) {
            qs_cpu_reset(&cpu);
            cpu.r[0] = gq;
            cpu.r[1] = wblock;
            CHECK(call(&ib, &mem, &cpu, "_dispatch_async") == QS_OK);
            CHECK(qs_gcd_wait_idle(&gcd, 4000u) == QS_OK);
        }
        CHECK(worker_calls == 4);
        CHECK(gcd.worker_tasks_done == 4u);
        CHECK(gcd.worker_errors == 0u);
        CHECK(qs_gcd_worker_pending(&gcd) == 0u);
        CHECK(strcmp(qs_gcd_worker_error(&gcd), "") == 0);
        qs_gcd_stop_workers(&gcd);
        CHECK(qs_gcd_worker_count(&gcd) == 0u);
    }

    qs_gcd_destroy(&gcd);
    qs_import_destroy(&ib);
    qs_dispatch_destroy(&dispatch);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
    (void)last_block_block;
    printf("qs_gcd_tests: %d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
