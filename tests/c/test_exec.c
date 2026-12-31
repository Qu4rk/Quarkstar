/* C tests for FPSCR state, bound guest memory, SJLJ manager, guest heap,
 * ObjC metadata registry, dispatch/import bridge and initializer runner.
 * Synthetic fixtures only; no game data.
 */
#include "qs_cxx.h"
#include "qs_exec.h"
#include "qs_heap.h"
#include "qs_loader.h"
#include "qs_objc.h"
#include "qs_objc_bridge.h"
#include "qs_runtime.h"
#include "qs_sjlj.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void w32(QsGuestMemory *mem, uint32_t addr, uint32_t v) {
    CHECK(qs_mem_write32(mem, addr, v) == QS_OK);
}

static void wstr(QsGuestMemory *mem, uint32_t addr, const char *s) {
    CHECK(qs_mem_write(mem, addr, s, (uint32_t)strlen(s) + 1u) == QS_OK);
}

/* ---- FPSCR + bound guest memory ---------------------------------------- */

static jmp_buf g_fault_jmp;
static int g_fault_active = 0;
static uint32_t g_fault_addr = 0;
static int g_fault_write = -1;

static void fault_hook(void *user, uint32_t addr, int is_write) {
    (void)user;
    g_fault_addr = addr;
    g_fault_write = is_write;
    if (g_fault_active) {
        longjmp(g_fault_jmp, 1);
    }
}

static void test_fpscr_and_guest_memory(void) {
    QsCpu c;
    QsGuestMemory mem;
    uint32_t before;

    qs_cpu_reset(&c);
    CHECK(qs_fpscr_read(&c) == 0u);
    c.fpscr = 0x81C00000u;
    c.q = 1;
    CHECK(qs_fpscr_read(&c) == 0x89C00000u);
    qs_fpscr_write(&c, 0x70000000u);
    CHECK(c.n == 0 && c.z == 0 && c.c == 0 && c.v == 0 && c.q == 0);
    CHECK(c.fpscr == 0x70000000u);
    CHECK(qs_fpscr_read(&c) == 0x70000000u);
    qs_fpscr_write(&c, 0xFFFFFFFFu);
    CHECK(c.fpscr == 0xF7FF9F9Fu);
    CHECK(c.n == 0 && c.z == 0 && c.c == 0 && c.v == 0 && c.q == 1);
    CHECK(qs_fpscr_read(&c) == 0xFFFF9F9Fu);

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x2000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "bind") == QS_OK);
    CHECK(qs_mem_map(&mem, 0x40000u, 0x1000u, NULL, 0u, QS_PROT_READ,
                     "ro") == QS_OK);
    qs_guest_bind_memory(&mem);
    qs_guest_set_fault_hook(fault_hook, NULL);
    g_fault_active = 0;
    before = qs_guest_fault_count();

    qs_st32(0x20000u, 0x11223344u);
    CHECK(qs_ld32(0x20000u) == 0x11223344u);
    qs_st16(0x20004u, 0xABCDu);
    CHECK(qs_ld16(0x20004u) == 0xABCDu);
    CHECK(qs_ld16s(0x20004u) == 0xFFFFABCDu);
    qs_st16(0x20006u, 0x7FFFu);
    CHECK(qs_ld16s(0x20006u) == 0x7FFFu);
    qs_st8(0x20008u, 0x80u);
    CHECK(qs_ld8(0x20008u) == 0x80u);
    CHECK(qs_ld8s(0x20008u) == 0xFFFFFF80u);
    CHECK(qs_ld32(0x20000u) == 0x11223344u);

    CHECK(qs_ld32(0x40000u) == 0u);
    g_fault_active = 1;
    if (setjmp(g_fault_jmp) == 0) {
        (void)qs_st32(0x40000u, 1u);
        CHECK(0);
    } else {
        CHECK(g_fault_write == 1);
        CHECK(g_fault_addr == 0x40000u);
    }
    if (setjmp(g_fault_jmp) == 0) {
        (void)qs_ld32(0x30000u);
        CHECK(0);
    } else {
        CHECK(g_fault_write == 0);
        CHECK(g_fault_addr == 0x30000u);
    }
    g_fault_active = 0;
    CHECK(qs_guest_fault_count() == before + 2u);

    qs_guest_set_fault_hook(NULL, NULL);
    qs_guest_unbind_memory();
    qs_st32(0x120u, 0xCAFEBABEu);
    CHECK(qs_ld32(0x120u) == 0xCAFEBABEu);
    CHECK(qs_ld8s(0x120u) == (uint32_t)(int32_t)(int8_t)0xBEu);

    qs_mem_destroy(&mem);
}

/* ---- SJLJ --------------------------------------------------------------- */

static void test_sjlj(void) {
    QsSjLjManager m;
    QsSjLjContext outer, inner;
    QsCpu cpu;
    uint32_t pc = 0;
    uint32_t lp = 0;

    qs_sjlj_init(&m);
    qs_sjlj_context_init(&outer);
    qs_sjlj_context_init(&inner);
    qs_cpu_reset(&cpu);

    CHECK(qs_sjlj_register(&m, &outer) == QS_OK);
    CHECK(qs_sjlj_register(&m, &outer) == QS_ERR_ARG);
    CHECK(qs_sjlj_register(&m, &inner) == QS_OK);
    CHECK(qs_sjlj_unregister(&m, &outer) == QS_ERR_ARG);
    CHECK(qs_sjlj_unregister(&m, &inner) == QS_OK);
    CHECK(qs_sjlj_unregister(&m, &outer) == QS_OK);
    CHECK(qs_sjlj_unregister(&m, &outer) == QS_ERR_ARG);

    cpu.r[4] = 0x44u;
    cpu.r[5] = 0x55u;
    cpu.r[13] = 0x6FFFF000u;
    cpu.r[14] = 0x1235u;
    CHECK(qs_sjlj_register(&m, &outer) == QS_OK);
    CHECK(qs_sjlj_setjmp(&m, &outer, &cpu) == 0);
    cpu.r[0] = 0x111u;
    cpu.r[1] = 0x222u;
    cpu.r[4] = 0;
    cpu.r[5] = 0;
    cpu.r[13] = 0xDEADu;
    cpu.r[14] = 0xDEADu;
    CHECK(qs_sjlj_longjmp(&m, &outer, &cpu, 0x99u, &pc) == 0x99);
    CHECK(cpu.r[0] == 0x99u);
    CHECK(cpu.r[1] == 0x222u);
    CHECK(cpu.r[4] == 0x44u && cpu.r[5] == 0x55u);
    CHECK(cpu.r[13] == 0x6FFFF000u);
    CHECK(cpu.r[14] == 0x1235u);
    CHECK(pc == 0x1234u);
    CHECK(cpu.r[15] == 0x1235u);

    CHECK(qs_sjlj_add_landing_pad(&outer, 1u, 0xA001u) == QS_OK);
    CHECK(qs_sjlj_add_landing_pad(&outer, 1u, 0xA011u) == QS_OK);
    CHECK(qs_sjlj_add_landing_pad(&outer, 2u, 0xA021u) == QS_OK);
    CHECK(qs_sjlj_register(&m, &inner) == QS_OK);
    CHECK(qs_sjlj_setjmp(&m, &inner, &cpu) == 0);
    CHECK(qs_sjlj_add_landing_pad(&inner, 1u, 0xB001u) == QS_OK);

    CHECK(qs_sjlj_throw(&m, &cpu, 1u, &lp) == QS_OK);
    CHECK(lp == 0xB000u);
    CHECK(cpu.r[15] == 0xB001u);
    CHECK(cpu.r[0] == 1u);
    CHECK(qs_sjlj_throw(&m, &cpu, 2u, &lp) == QS_OK);
    CHECK(lp == 0xA020u && cpu.r[15] == 0xA021u && cpu.r[0] == 2u);
    CHECK(qs_sjlj_throw(&m, &cpu, 3u, &lp) == QS_ERR_NOT_FOUND);
    CHECK(m.unwind_count == 2u);

    CHECK(qs_sjlj_unregister(&m, &inner) == QS_OK);
    CHECK(qs_sjlj_unregister(&m, &outer) == QS_OK);
    qs_sjlj_context_destroy(&outer);
    qs_sjlj_context_destroy(&inner);

    qs_cpu_reset(&cpu);
    CHECK(qs_sjlj_longjmp(&m, &outer, &cpu, 1u, &pc) == QS_ERR_ARG);
    CHECK(qs_sjlj_throw(&m, &cpu, 1u, &lp) == QS_ERR_NOT_FOUND);
    qs_sjlj_context_destroy(NULL);
}

/* ---- guest heap --------------------------------------------------------- */

static void test_lsda_rtti_base_walk(void) {
    QsGuestMemory mem;
    QsGccLsda hdr;
    uint32_t sel = 0u, lp = 0u, act = 0u;
    const uint32_t lsda = 0x20000u;
    static const uint8_t cs[10] = {1, 1, 3, 3, 5, 5, 7, 7, 9, 0};
    uint32_t i;

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x2000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "rtti") == QS_OK);
    CHECK(qs_mem_write8(&mem, lsda + 0u, 0xFFu) == QS_OK);
    CHECK(qs_mem_write8(&mem, lsda + 1u, 0x9Bu) == QS_OK);
    CHECK(qs_mem_write8(&mem, lsda + 2u, 0x24u) == QS_OK);
    CHECK(qs_mem_write8(&mem, lsda + 3u, 0x03u) == QS_OK);
    CHECK(qs_mem_write8(&mem, lsda + 4u, 0x0Au) == QS_OK);
    for (i = 0u; i < 10u; i++) {
        CHECK(qs_mem_write8(&mem, lsda + 5u + i, cs[i]) == QS_OK);
    }
    CHECK(qs_mem_write8(&mem, lsda + 15u, 1u) == QS_OK); /* filter 1 */
    CHECK(qs_mem_write8(&mem, lsda + 16u, 0u) == QS_OK); /* next 0 */
    w32(&mem, 0x20023u, 0x20280u - 0x20023u);
    w32(&mem, 0x20280u, 0x20300u); /* handler typeinfo (base class) */

    /* Thrown typeinfo 0x20200: __si_class_type_info -> base 0x20300. */
    w32(&mem, 0x20200u, 0x21020u);
    w32(&mem, 0x2101Cu, 0x21040u);
    wstr(&mem, 0x21040u, "N10__cxxabiv120__si_class_type_infoE");
    w32(&mem, 0x20208u, 0x20300u);
    /* Thrown typeinfo 0x20400: __vmi_class_type_info with one si base. */
    w32(&mem, 0x20400u, 0x21024u);
    w32(&mem, 0x21020u, 0x21080u);
    wstr(&mem, 0x21080u, "N10__cxxabiv121__vmi_class_type_infoE");
    w32(&mem, 0x20408u, 0u);
    w32(&mem, 0x2040Cu, 1u);
    w32(&mem, 0x20410u, 0x20200u);
    /* Unrelated thrown typeinfo 0x20500 (no vtable). */
    w32(&mem, 0x20500u, 0u);

    CHECK(qs_lsda_parse(&mem, lsda, &hdr) == QS_OK);
    CHECK(qs_lsda_call_site(&mem, &hdr, 1u, &lp, &act) == QS_OK &&
          act == 1u);
    CHECK(qs_lsda_classify(&mem, &hdr, 1u, 0x20300u, &sel) == QS_LSDA_CATCH &&
          sel == 1u);
    CHECK(qs_lsda_classify(&mem, &hdr, 1u, 0x20200u, &sel) == QS_LSDA_CATCH);
    CHECK(qs_lsda_classify(&mem, &hdr, 1u, 0x20400u, &sel) == QS_LSDA_CATCH);
    CHECK(qs_lsda_classify(&mem, &hdr, 1u, 0x20500u, &sel) == 0);
    qs_mem_destroy(&mem);
}

static void test_heap(void) {
    QsGuestMemory mem;
    QsHeap h;
    int err = 1;
    uint32_t a, b, c, d, e, g;

    CHECK(qs_mem_init(&mem) == QS_OK);
    qs_guest_bind_memory(&mem);
    CHECK(qs_heap_init(NULL, &mem, 0x100000u, 0x4000u) == QS_ERR_ARG);
    CHECK(qs_heap_init(&h, &mem, 0x100000u, 0x4000u) == QS_OK);
    CHECK(h.grow_base == QS_HEAP_DEFAULT_GROW_BASE && h.grow_limit == QS_HEAP_DEFAULT_GROW_LIMIT);
    CHECK(h.grow_base < 0x80000000u && h.grow_limit <= 0x80000000u);
    h.grow_base = 0x200000u;
    h.grow_next = 0x200000u;
    h.grow_chunk = 0x10000u;
    h.grow_limit = 0x300000u;

    a = qs_heap_alloc(&h, 64u, 8u, &err);
    CHECK(a == 0x100000u && err == QS_OK);
    b = qs_heap_alloc(&h, 32u, 8u, &err);
    CHECK(b == 0x100040u && err == QS_OK);
    CHECK(qs_heap_live_bytes(&h) == 96u);
    qs_st32(a, 0xA1A1A1A1u);
    qs_st32(b, 0xB2B2B2B2u);
    CHECK(qs_ld32(a) == 0xA1A1A1A1u && qs_ld32(b) == 0xB2B2B2B2u);

    CHECK(qs_heap_free(&h, a) == QS_OK);
    CHECK(qs_heap_live_bytes(&h) == 32u);
    c = qs_heap_alloc(&h, 48u, 8u, &err);
    CHECK(c == 0x100000u && err == QS_OK);
    CHECK(qs_ld32(b) == 0xB2B2B2B2u);
    CHECK(qs_heap_free(&h, b) == QS_OK);
    CHECK(qs_heap_free(&h, c) == QS_OK);

    d = qs_heap_alloc(&h, 24u, 8u, &err);
    CHECK(d == 0x100000u && err == QS_OK);
    /* 64-byte free block split into 24 used + 40 free at 0x100018. */
    e = qs_heap_alloc(&h, 32u, 8u, &err);
    CHECK(e == 0x100018u && err == QS_OK);
    CHECK(qs_heap_free(&h, e) == QS_OK);
    CHECK(qs_heap_free(&h, d) == QS_OK);
    CHECK(qs_heap_live_bytes(&h) == 0u);
    CHECK(qs_heap_free(&h, 0u) == QS_OK);
    CHECK(qs_heap_free(&h, 0x9999u) == QS_OK);

    /* Allocation/free churn exercises the block lookup table. */
    {
        uint32_t blocks[64];
        uint32_t i;
        for (i = 0u; i < 64u; i++) {
            blocks[i] = qs_heap_alloc(&h, 48u, 8u, &err);
            CHECK(blocks[i] != 0u && err == QS_OK);
            qs_st32(blocks[i], 0x1000u + i);
        }
        for (i = 1u; i < 64u; i += 2u) {
            CHECK(qs_heap_free(&h, blocks[i]) == QS_OK);
        }
        for (i = 1u; i < 64u; i += 2u) {
            blocks[i] = qs_heap_alloc(&h, 32u, 8u, &err);
            CHECK(blocks[i] != 0u && err == QS_OK);
            qs_st32(blocks[i], 0x2000u + i);
        }
        for (i = 0u; i < 64u; i++) {
            CHECK(qs_ld32(blocks[i]) ==
                  (i % 2u == 0u ? 0x1000u + i : 0x2000u + i));
        }
        for (i = 0u; i < 64u; i++) {
            CHECK(qs_heap_free(&h, blocks[i]) == QS_OK);
        }
        CHECK(qs_heap_live_bytes(&h) == 0u);
    }

    /* Fill the initial 16 KiB region, then grow into a fresh chunk. */
    c = qs_heap_alloc(&h, 0x400u, 8u, &err);
    while (c != 0u && err == QS_OK && c < 0x200000u) {
        CHECK(c >= h.base && c + 0x400u <= h.base + h.size);
        c = qs_heap_alloc(&h, 0x400u, 8u, &err);
    }
    CHECK(c == 0x200000u && err == QS_OK);
    CHECK(h.grow_calls == 1u);
    g = qs_heap_alloc(&h, 0x100u, 16u, &err);
    CHECK(g == 0x200400u && err == QS_OK);
    qs_st32(g, 0x12345678u);
    CHECK(qs_ld32(g) == 0x12345678u);
    qs_st32(c, 0x87654321u);
    CHECK(qs_ld32(c) == 0x87654321u);
    CHECK((qs_heap_alloc(&h, 16u, 3u, &err) == 0u) && err == QS_ERR_ARG);
    h.grow_next = h.grow_limit;
    h.next = h.base + h.size;
    CHECK((qs_heap_alloc(&h, 0x8000u, 8u, &err) == 0u) && err == QS_ERR_NOMEM);
    qs_heap_destroy(&h);
    /* Heavily fragmented free list: freeing adjacent blocks and then asking
     * for a larger block must coalesce and reuse the space instead of
     * exhausting the chunk. */
    {
        QsHeap h2;
        uint32_t parts[8];
        uint32_t big;
        uint32_t i;
        CHECK(qs_heap_init(&h2, &mem, 0x400000u, 0x10000u) == QS_OK);
        h2.grow_base = 0x500000u;
        h2.grow_next = 0x500000u;
        h2.grow_chunk = 0x10000u;
        h2.grow_limit = 0x500000u;
        for (i = 0u; i < 8u; i++) {
            parts[i] = qs_heap_alloc(&h2, 0x2000u, 8u, &err);
            CHECK(parts[i] != 0u && err == QS_OK);
        }
        for (i = 0u; i < 8u; i++) {
            CHECK(qs_heap_free(&h2, parts[i]) == QS_OK);
        }
        big = qs_heap_alloc(&h2, 0x8000u, 8u, &err);
        CHECK(big == 0x400000u && err == QS_OK);
        CHECK(h2.grow_calls == 0u);
        CHECK(qs_heap_free(&h2, big) == QS_OK);
        qs_heap_destroy(&h2);
    }
    /* Large allocations use a reusable arena separate from the small-object
     * heap, so freed multi-hundred-KiB buffers are reused rather than
     * consuming fresh grow chunks. */
    {
        QsHeap h3;
        uint32_t la, lb, lc;
        int err3 = 1;
        CHECK(qs_heap_init(&h3, &mem, 0x600000u, 0x10000u) == QS_OK);
        la = qs_heap_alloc(&h3, 0x40000u, 8u, &err3);
        CHECK(la == QS_HEAP_LARGE_BASE && err3 == QS_OK);
        lb = qs_heap_alloc(&h3, 0x40000u, 8u, &err3);
        CHECK(lb > la && err3 == QS_OK);
        CHECK(qs_heap_live_bytes(&h3) == 0x80000u);
        CHECK(qs_heap_free(&h3, la) == QS_OK);
        lc = qs_heap_alloc(&h3, 0x40000u, 8u, &err3);
        CHECK(lc == la && err3 == QS_OK);
        CHECK(qs_heap_free(&h3, lb) == QS_OK);
        CHECK(qs_heap_free(&h3, lc) == QS_OK);
        CHECK(qs_heap_live_bytes(&h3) == 0u);
        qs_heap_destroy(&h3);
    }
    qs_heap_destroy(NULL);
    qs_guest_unbind_memory();
    qs_mem_destroy(&mem);
}

/* ---- ObjC metadata ------------------------------------------------------ */

static void put_section(QsLoadedImage *img, const char *sect, uint32_t addr,
                        uint32_t size) {
    QsSectionInfo *s = &img->sections[img->section_count++];
    memset(s, 0, sizeof *s);
    snprintf(s->sectname, sizeof s->sectname, "%s", sect);
    s->addr = addr;
    s->size = size;
}

static void test_objc(void) {
    QsGuestMemory mem;
    QsLoadedImage img;
    QsObjcRegistry reg;
    QsBindRecord bind;
    static char pool[] = "_OBJC_CLASS_$_NSObject\0";
    int idx_a, idx_b, idx_c, idx_ns;

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x10000u, 0x4000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "objc") == QS_OK);
    memset(&img, 0, sizeof img);
    img.memory = &mem;

    /* Strings. */
    wstr(&mem, 0x11000u, "A");
    wstr(&mem, 0x11004u, "B");
    wstr(&mem, 0x11008u, "C");
    wstr(&mem, 0x11010u, "init:");
    wstr(&mem, 0x11018u, "baseMethod");
    wstr(&mem, 0x11024u, "catMethod");
    wstr(&mem, 0x11030u, "classMethod");
    wstr(&mem, 0x11040u, "BClassMethod");
    wstr(&mem, 0x11050u, "CatB");

    /* Class A (root) at 0x10100, meta 0x10140, ro 0x10120, meta ro 0x10160. */
    w32(&mem, 0x10100u, 0x10140u);
    w32(&mem, 0x10104u, 0u);
    w32(&mem, 0x10110u, 0x10120u);
    w32(&mem, 0x10140u, 0u);
    w32(&mem, 0x10144u, 0u);
    w32(&mem, 0x10150u, 0x10160u);
    w32(&mem, 0x10120u + 8u, 0x40u);
    w32(&mem, 0x10120u + 16u, 0x11000u);
    w32(&mem, 0x10120u + 20u, 0x10180u);
    w32(&mem, 0x10160u + 8u, 0x40u);
    w32(&mem, 0x10160u + 16u, 0x11000u);
    w32(&mem, 0x10160u + 20u, 0x101A0u);
    /* A instance methods: baseMethod -> 0x20001, init: -> 0x20005. */
    w32(&mem, 0x10180u, 12u); /* entsize 12, flags 0 */
    w32(&mem, 0x10184u, 2u);
    w32(&mem, 0x10188u, 0x11018u);
    w32(&mem, 0x10190u, 0x20001u);
    w32(&mem, 0x10194u, 0x11010u);
    w32(&mem, 0x1019Cu, 0x20005u);
    /* A class methods: classMethod -> 0x20009. */
    w32(&mem, 0x101A0u, 12u);
    w32(&mem, 0x101A4u, 1u);
    w32(&mem, 0x101A8u, 0x11030u);
    w32(&mem, 0x101B0u, 0x20009u);

    /* Class B (superclass A) at 0x10200, meta 0x10240, ro 0x10220, meta ro 0x10260. */
    w32(&mem, 0x10200u, 0x10240u);
    w32(&mem, 0x10204u, 0x10100u);
    w32(&mem, 0x10210u, 0x10220u);
    w32(&mem, 0x10240u, 0u);
    w32(&mem, 0x10244u, 0x10140u);
    w32(&mem, 0x10250u, 0x10260u);
    w32(&mem, 0x10220u + 8u, 0x50u);
    w32(&mem, 0x10220u + 16u, 0x11004u);
    w32(&mem, 0x10220u + 20u, 0x101C0u);
    w32(&mem, 0x10260u + 8u, 0x50u);
    w32(&mem, 0x10260u + 16u, 0x11004u);
    w32(&mem, 0x10260u + 20u, 0x101E0u);
    /* B instance methods: init: -> 0x30001 (override). */
    w32(&mem, 0x101C0u, 12u);
    w32(&mem, 0x101C4u, 1u);
    w32(&mem, 0x101C8u, 0x11010u);
    w32(&mem, 0x101D0u, 0x30001u);
    /* B class methods: BClassMethod -> 0x30005 (overridden by category). */
    w32(&mem, 0x101E0u, 12u);
    w32(&mem, 0x101E4u, 1u);
    w32(&mem, 0x101E8u, 0x11040u);
    w32(&mem, 0x101F0u, 0x30005u);

    /* Category on B at 0x10300, instance methods 0x10320, class methods 0x10340. */
    w32(&mem, 0x10300u, 0x11050u);
    w32(&mem, 0x10304u, 0x10200u);
    w32(&mem, 0x10308u, 0x10320u);
    w32(&mem, 0x1030Cu, 0x10340u);
    w32(&mem, 0x10320u, 12u);
    w32(&mem, 0x10324u, 1u);
    w32(&mem, 0x10328u, 0x11024u);
    w32(&mem, 0x10330u, 0x30009u);
    w32(&mem, 0x10340u, 12u);
    w32(&mem, 0x10344u, 1u);
    w32(&mem, 0x10348u, 0x11040u);
    w32(&mem, 0x10350u, 0x3000Du);

    /* Class C at 0x10400 resolves its superclass through a dyld bind. */
    w32(&mem, 0x10400u, 0x10440u);
    w32(&mem, 0x10404u, 0u);
    w32(&mem, 0x10410u, 0x10420u);
    w32(&mem, 0x10440u, 0u);
    w32(&mem, 0x10444u, 0u);
    w32(&mem, 0x10450u, 0x10460u);
    w32(&mem, 0x10420u + 8u, 0x20u);
    w32(&mem, 0x10420u + 16u, 0x11008u);
    w32(&mem, 0x10420u + 20u, 0u);
    w32(&mem, 0x10460u + 16u, 0x11008u);
    w32(&mem, 0x10460u + 20u, 0u);

    /* Class list A, B, C; category list; protocol/selref/classref sections. */
    w32(&mem, 0x10000u, 0x10100u);
    w32(&mem, 0x10004u, 0x10200u);
    w32(&mem, 0x10008u, 0x10400u);
    put_section(&img, "__objc_classlist", 0x10000u, 12u);
    w32(&mem, 0x10010u, 0x10300u);
    put_section(&img, "__objc_catlist", 0x10010u, 4u);
    put_section(&img, "__objc_protolist", 0x10020u, 8u);
    put_section(&img, "__objc_selrefs", 0x10030u, 12u);
    put_section(&img, "__objc_classrefs", 0x10040u, 8u);

    memset(&bind, 0, sizeof bind);
    bind.address = 0x10404u;
    img.name_pool = pool;
    img.name_pool_size = (uint32_t)sizeof pool;
    img.binds = &bind;
    img.bind_count = 1u;

    CHECK(qs_objc_parse(&reg, &mem, &img) == QS_OK);
    CHECK(reg.class_count == 4u);
    CHECK(reg.category_count == 1u);
    CHECK(reg.protocol_count == 2u);
    CHECK(reg.selref_count == 3u);
    CHECK(reg.classref_count == 2u);

    idx_a = qs_objc_find_class_by_name(&reg, "A");
    idx_b = qs_objc_find_class_by_name(&reg, "B");
    idx_c = qs_objc_find_class_by_name(&reg, "C");
    idx_ns = qs_objc_find_class_by_name(&reg, "NSObject");
    CHECK(idx_a >= 0 && idx_b >= 0 && idx_c >= 0 && idx_ns >= 0);
    CHECK(qs_objc_find_class_by_va(&reg, 0x10200u) == idx_b);
    CHECK(qs_objc_find_class_by_va(&reg, 0x10240u) == idx_b);
    CHECK(qs_objc_find_class_by_name(&reg, "Missing") == -1);
    CHECK(qs_objc_find_class_by_va(&reg, 0x99900u) == -1);
    CHECK(qs_objc_class_at(&reg, 0u) != NULL);
    CHECK(qs_objc_class_at(&reg, 99u) == NULL);
    CHECK(qs_objc_class_at(&reg, (uint32_t)idx_b)->super_index == idx_a);
    CHECK(qs_objc_class_at(&reg, (uint32_t)idx_c)->super_index == idx_ns);
    CHECK(qs_objc_class_at(&reg, (uint32_t)idx_ns)->is_host == 1);
    CHECK(qs_objc_class_at(&reg, (uint32_t)idx_b)->instance_size == 0x50u);

    CHECK(qs_objc_lookup_method(&reg, 0x10100u, "baseMethod", 0) == 0x20001u);
    CHECK(qs_objc_lookup_method(&reg, 0x10100u, "init:", 0) == 0x20005u);
    CHECK(qs_objc_lookup_method(&reg, 0x10100u, "classMethod", 1) == 0x20009u);
    CHECK(qs_objc_lookup_method(&reg, 0x10100u, "classMethod", 0) == 0u);
    CHECK(qs_objc_lookup_method(&reg, 0x10200u, "init:", 0) == 0x30001u);
    CHECK(qs_objc_lookup_method(&reg, 0x10200u, "baseMethod", 0) == 0x20001u);
    CHECK(qs_objc_lookup_method(&reg, 0x10200u, "catMethod", 0) == 0x30009u);
    CHECK(qs_objc_lookup_method(&reg, 0x10200u, "BClassMethod", 1) == 0x3000Du);
    CHECK(qs_objc_lookup_method(&reg, 0x10200u, "missing", 0) == 0u);
    CHECK(qs_objc_lookup_method(&reg, 0x99900u, "init:", 0) == 0u);

    qs_objc_destroy(&reg);
    CHECK(reg.class_count == 0u && reg.classes == NULL);
    qs_objc_destroy(&reg);

    /* Empty metadata. */
    memset(&img, 0, sizeof img);
    img.memory = &mem;
    CHECK(qs_objc_parse(&reg, &mem, &img) == QS_OK);
    CHECK(reg.class_count == 0u && reg.category_count == 0u);
    CHECK(qs_objc_parse(NULL, &mem, &img) == QS_ERR_ARG);
    qs_objc_destroy(&reg);
    qs_mem_destroy(&mem);
}

/* ---- dispatch, imports, initializers ----------------------------------- */

static int g_order[4];
static int g_order_n = 0;

static void fn_init_a(QsCpu *c) {
    c->r[0]++;
    if (g_order_n < 4) {
        g_order[g_order_n++] = 0x401;
    }
}

static void fn_init_b(QsCpu *c) {
    c->r[0] += 2u;
    if (g_order_n < 4) {
        g_order[g_order_n++] = 0x403;
    }
}

static uint32_t g_fallback_va = 0;
static int fallback_ok(void *user, QsCpu *c, uint32_t va) {
    (void)user;
    g_fallback_va = va;
    c->r[0] += 7u;
    return QS_OK;
}

static int failing_import(void *user, QsCpu *c, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    c->r[0] = 0xEEu;
    return QS_ERR_UNSUPPORTED;
}

static void test_dispatch_and_imports(void) {
    QsDispatch d;
    QsCpu cpu;
    QsImportBridge br;
    QsGuestMemory mem;
    char buf[8];
    uint32_t v = 0;

    CHECK(qs_dispatch_init(NULL) == QS_ERR_ARG);
    CHECK(qs_dispatch_init(&d) == QS_OK);
    CHECK(qs_dispatch_register(&d, 0x401u, fn_init_a) == QS_OK);
    CHECK(qs_dispatch_register(&d, 0x400u, fn_init_a) == QS_ERR_ARG);
    CHECK(qs_dispatch_register(&d, 0x403u, fn_init_b) == QS_OK);
    CHECK(qs_dispatch_find(&d, 0x400u) == fn_init_a);
    CHECK(qs_dispatch_find(&d, 0x401u) == fn_init_a);
    CHECK(qs_dispatch_find(&d, 0x405u) == NULL);

    qs_cpu_reset(&cpu);
    CHECK(qs_dispatch_call(&d, &cpu, 0x401u) == QS_OK);
    CHECK(cpu.r[0] == 1u && d.calls == 1u);
    CHECK(qs_dispatch_call(&d, &cpu, 0x2000u) == QS_ERR_NOT_FOUND);
    CHECK(d.last_missing_va == 0x2000u && d.missing_calls == 1u);
    d.fallback = fallback_ok;
    CHECK(qs_dispatch_call(&d, &cpu, 0x2001u) == QS_OK);
    CHECK(cpu.r[0] == 8u && g_fallback_va == 0x2000u && d.fallback_calls == 1u);
    qs_dispatch_destroy(&d);
    CHECK(qs_dispatch_register(&d, 0x401u, fn_init_a) == QS_OK);
    qs_dispatch_destroy(&d);

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x2000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "imp") == QS_OK);
    CHECK(qs_import_init(&br) == QS_OK);
    CHECK(qs_core_imports_register(&br) == QS_OK);
    CHECK(qs_import_register(&br, "_memset", failing_import, NULL) == QS_ERR_ARG);
    CHECK(qs_import_register(&br, "", failing_import, NULL) == QS_ERR_ARG);
    CHECK(qs_import_register(&br, "_fail", failing_import, NULL) == QS_OK);
    CHECK(qs_import_find(&br, "_memcpy") >= 0);
    CHECK(qs_import_find(&br, "_nope") == -1);

    /* _memset. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20010u;
    cpu.r[1] = 0x1ABu;
    cpu.r[2] = 5u;
    cpu.r[13] = 0x6FFFF800u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_memset", 0x9000u) == QS_OK);
    CHECK(cpu.r[0] == 0x20010u && cpu.r[13] == 0x6FFFF800u);
    CHECK(qs_mem_read(&mem, 0x20010u, buf, 5u) == QS_OK);
    CHECK(memcmp(buf, "\xAB\xAB\xAB\xAB\xAB", 5u) == 0);
    CHECK(qs_mem_read8(&mem, 0x2000Fu, &v) == QS_OK && v == 0u);
    CHECK(br.calls == 1u);
    CHECK(br.log[0].site == 0x9000u && br.log[0].target == 0u &&
          br.log[0].sp == 0x6FFFF800u);

    /* _memcpy and _memmove (overlapping backward copy). */
    CHECK(qs_mem_write(&mem, 0x20020u, "hello", 5u) == QS_OK);
    cpu.r[0] = 0x20030u;
    cpu.r[1] = 0x20020u;
    cpu.r[2] = 5u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_memcpy", 0x9004u) == QS_OK);
    CHECK(cpu.r[0] == 0x20030u);
    CHECK(qs_mem_read(&mem, 0x20030u, buf, 5u) == QS_OK);
    CHECK(memcmp(buf, "hello", 5u) == 0);

    CHECK(qs_mem_write(&mem, 0x20040u, "abcdef", 6u) == QS_OK);
    cpu.r[0] = 0x20042u;
    cpu.r[1] = 0x20040u;
    cpu.r[2] = 6u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_memmove", 0x9008u) == QS_OK);
    CHECK(qs_mem_read(&mem, 0x20040u, buf, 8u) == QS_OK);
    CHECK(memcmp(buf, "ababcdef", 8u) == 0);

    cpu.r[0] = 0u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_getpid", 0x900Cu) == QS_OK);
    CHECK(cpu.r[0] == 0x1234u);
    cpu.r[0] = 0x55u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_sysctl", 0x9010u) == QS_OK);
    CHECK(cpu.r[0] == 0u);
    CHECK(qs_import_call(&br, &mem, &cpu, "___stack_chk_fail", 0x9014u) ==
          QS_ERR_UNSUPPORTED);
    CHECK(qs_import_call(&br, &mem, &cpu, "_fail", 0x9018u) ==
          QS_ERR_UNSUPPORTED);
    CHECK(cpu.r[0] == 0xEEu);
    CHECK(qs_import_call(&br, &mem, &cpu, "_unknown", 0x901Cu) ==
          QS_ERR_NOT_FOUND);
    CHECK(br.missing_calls == 1u && strcmp(br.missing, "_unknown") == 0);
    CHECK(qs_import_call(NULL, &mem, &cpu, "_memset", 0u) == QS_ERR_ARG);

    /* Stub dispatch through the synthetic image's stub table. */
    {
        static char sympool[] = "_memset\0";
        QsStubSymbol stub;
        QsLoadedImage img;
        memset(&img, 0, sizeof img);
        img.memory = &mem;
        img.name_pool = sympool;
        img.name_pool_size = (uint32_t)sizeof sympool;
        stub.addr = 0x1200u;
        stub.name_off = 0u;
        img.stubs = &stub;
        img.stub_count = 1u;
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0x20060u;
        cpu.r[1] = 0x5Au;
        cpu.r[2] = 3u;
        CHECK(qs_stub_call(&img, &br, &mem, &cpu, 0x1200u, 0x9100u) == QS_OK);
        CHECK(qs_mem_read(&mem, 0x20060u, buf, 3u) == QS_OK);
        CHECK(memcmp(buf, "\x5A\x5A\x5A", 3u) == 0);
        CHECK(br.log_count >= 2u);
        {
            QsCallLogEntry *last =
                &br.log[(br.log_count - 1u) % QS_IMPORT_LOG_MAX];
            CHECK(last->site == 0x9100u && last->target == 0x1200u &&
                  last->sp == cpu.r[13]);
        }
        CHECK(qs_stub_call(&img, &br, &mem, &cpu, 0x1204u, 0x9104u) ==
              QS_ERR_NOT_FOUND);
        CHECK(strcmp(br.missing, "<stub@0x00001204>") == 0);
        CHECK(qs_stub_call(NULL, &br, &mem, &cpu, 0x1200u, 0u) == QS_ERR_ARG);
    }
    qs_import_destroy(&br);
    CHECK(qs_import_init(&br) == QS_OK);
    qs_import_destroy(&br);
    qs_mem_destroy(&mem);
}

static void test_initializer_runner(void) {
    QsGuestMemory mem;
    QsLoadedImage img;
    QsDispatch d;
    QsCpu cpu;
    QsSectionInfo sec;
    uint32_t ran = 99u;

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x30000u, 0x1000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "init") == QS_OK);
    memset(&img, 0, sizeof img);
    img.memory = &mem;
    memset(&sec, 0, sizeof sec);
    snprintf(sec.sectname, sizeof sec.sectname, "%s", "__mod_init_func");
    snprintf(sec.segname, sizeof sec.segname, "%s", "__DATA");
    sec.addr = 0x30000u;
    sec.size = 0x10u;
    img.sections[0] = sec;
    img.section_count = 1u;
    w32(&mem, 0x30000u, 0x401u);
    w32(&mem, 0x30004u, 0u); /* zero entries skipped */
    w32(&mem, 0x30008u, 0x403u);

    CHECK(qs_dispatch_init(&d) == QS_OK);
    CHECK(qs_dispatch_register(&d, 0x401u, fn_init_a) == QS_OK);
    CHECK(qs_dispatch_register(&d, 0x403u, fn_init_b) == QS_OK);
    qs_cpu_reset(&cpu);
    g_order_n = 0;

    ran = 99u;
    CHECK(qs_run_initializers(&cpu, &mem, &img, &d, 1u, &ran) ==
          QS_ERR_TOO_MANY);
    CHECK(ran == 0u && g_order_n == 0);
    CHECK(qs_run_initializers(&cpu, &mem, &img, &d, 0u, &ran) == QS_OK);
    CHECK(ran == 2u && cpu.r[0] == 3u);
    CHECK(g_order_n == 2 && g_order[0] == 0x401 && g_order[1] == 0x403);
    CHECK(d.calls == 2u);

    /* Missing lifted function stops at the failing index and reports it. */
    g_order_n = 0;
    cpu.r[0] = 0u;
    qs_dispatch_destroy(&d);
    CHECK(qs_dispatch_init(&d) == QS_OK);
    CHECK(qs_dispatch_register(&d, 0x401u, fn_init_a) == QS_OK);
    ran = 99u;
    CHECK(qs_run_initializers(&cpu, &mem, &img, &d, 0u, &ran) ==
          QS_ERR_NOT_FOUND);
    CHECK(ran == 1u && g_order_n == 1 && g_order[0] == 0x401);
    qs_dispatch_destroy(&d);

    /* No section: zero initializers. */
    img.section_count = 0u;
    CHECK(qs_dispatch_init(&d) == QS_OK);
    ran = 99u;
    CHECK(qs_run_initializers(&cpu, &mem, &img, &d, 0u, &ran) == QS_OK);
    CHECK(ran == 0u);
    CHECK(qs_run_initializers(NULL, &mem, &img, &d, 0u, &ran) == QS_ERR_ARG);
    qs_dispatch_destroy(&d);
    qs_mem_destroy(&mem);
}

/* ---- ObjC message-send bridge ----------------------------------------- */

static void test_objc_bridge(void) {
    QsGuestMemory mem;
    QsLoadedImage img;
    QsObjcRegistry reg;
    QsObjcBridge ob;
    QsImportBridge br;
    QsHeap heap;
    QsCpu cpu;
    uint32_t obj = 0u;
    uint32_t v = 0u;
    uint8_t buf[16];

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x10000u, 0x8000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "objc-bridge") == QS_OK);
    memset(&img, 0, sizeof img);
    img.memory = &mem;

    /* Strings (spaced to avoid overlap). */
    wstr(&mem, 0x11000u, "A");
    wstr(&mem, 0x11004u, "B");
    wstr(&mem, 0x11010u, "init:");
    wstr(&mem, 0x11020u, "baseMethod");
    wstr(&mem, 0x11030u, "alloc");
    wstr(&mem, 0x11040u, "classMethod");
    wstr(&mem, 0x11050u, "missing");
    wstr(&mem, 0x11060u, "fooBar");
    wstr(&mem, 0x11070u, "respondsToSelector:");
    wstr(&mem, 0x11090u, "isKindOfClass:");
    wstr(&mem, 0x110A0u, "isMemberOfClass:");
    wstr(&mem, 0x110C0u, "retain");
    wstr(&mem, 0x110D0u, "release");
    wstr(&mem, 0x110E0u, "class");
    wstr(&mem, 0x110F0u, "hash");
    wstr(&mem, 0x11100u, "isEqual:");
    wstr(&mem, 0x11110u, "copy");

    /* Class A (root) at 0x10100, meta 0x10140, ro 0x10120, meta ro 0x10160. */
    w32(&mem, 0x10100u, 0x10140u);
    w32(&mem, 0x10104u, 0u);
    w32(&mem, 0x10110u, 0x10120u);
    w32(&mem, 0x10140u, 0u);
    w32(&mem, 0x10144u, 0u);
    w32(&mem, 0x10150u, 0x10160u);
    w32(&mem, 0x10120u + 8u, 0x40u);
    w32(&mem, 0x10120u + 16u, 0x11000u);
    w32(&mem, 0x10120u + 20u, 0x10180u);
    w32(&mem, 0x10160u + 8u, 0x40u);
    w32(&mem, 0x10160u + 16u, 0x11000u);
    w32(&mem, 0x10160u + 20u, 0x101A0u);
    w32(&mem, 0x10180u, 12u);
    w32(&mem, 0x10184u, 2u);
    w32(&mem, 0x10188u, 0x11020u);
    w32(&mem, 0x10190u, 0x20001u);
    w32(&mem, 0x10194u, 0x11010u);
    w32(&mem, 0x1019Cu, 0x20005u);
    w32(&mem, 0x101A0u, 12u);
    w32(&mem, 0x101A4u, 1u);
    w32(&mem, 0x101A8u, 0x11040u);
    w32(&mem, 0x101B0u, 0x20009u);

    /* Class B (superclass A) at 0x10200; init: override -> 0x30001. */
    w32(&mem, 0x10200u, 0x10240u);
    w32(&mem, 0x10204u, 0x10100u);
    w32(&mem, 0x10210u, 0x10220u);
    w32(&mem, 0x10240u, 0u);
    w32(&mem, 0x10244u, 0x10140u);
    w32(&mem, 0x10250u, 0x10260u);
    w32(&mem, 0x10220u + 8u, 0x50u);
    w32(&mem, 0x10220u + 16u, 0x11004u);
    w32(&mem, 0x10220u + 20u, 0x101C0u);
    w32(&mem, 0x10260u + 8u, 0x50u);
    w32(&mem, 0x10260u + 16u, 0x11004u);
    w32(&mem, 0x10260u + 20u, 0x101E0u);
    w32(&mem, 0x101C0u, 12u);
    w32(&mem, 0x101C4u, 1u);
    w32(&mem, 0x101C8u, 0x11010u);
    w32(&mem, 0x101D0u, 0x30001u);

    w32(&mem, 0x10000u, 0x10100u);
    w32(&mem, 0x10004u, 0x10200u);
    put_section(&img, "__objc_classlist", 0x10000u, 8u);
    CHECK(qs_objc_parse(&reg, &mem, &img) == QS_OK);
    CHECK(qs_objc_lookup_method_from_index(&reg, 1, "init:", 0) == 0x30001u);
    CHECK(qs_objc_lookup_method_from_index(&reg, 1, "baseMethod", 0) ==
          0x20001u);
    CHECK(qs_objc_lookup_method_from_index(&reg, 1, "classMethod", 1) ==
          0x20009u);
    CHECK(qs_objc_lookup_method_from_index(&reg, -1, "init:", 0) == 0u);

    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    qs_objc_bridge_init(&ob, &reg, &mem, &heap);
    CHECK(qs_import_init(&br) == QS_OK);
    CHECK(qs_objc_bridge_register(NULL, &ob) == QS_ERR_ARG);
    CHECK(qs_objc_bridge_register(&br, NULL) == QS_ERR_ARG);
    CHECK(qs_objc_bridge_register(&br, &ob) == QS_OK);
    CHECK(qs_objc_bridge_msg_send(NULL, &cpu, 0) == QS_ERR_ARG);
    qs_cpu_reset(&cpu);
    CHECK(qs_objc_bridge_msg_send(&ob, &cpu, 9) == QS_ERR_ARG);
    CHECK(qs_import_find(&br, "_objc_msgSend") >= 0);
    CHECK(qs_import_find(&br, "_objc_setProperty_nonatomic") >= 0);

    /* _objc_getClass resolves a guest class by name. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x11004u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_getClass", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0x10200u);
    cpu.r[0] = 0x11050u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_getClass", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0u);

    /* alloc on class B: guest heap object initialized with isa. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x10200u;
    cpu.r[1] = 0x11030u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    obj = cpu.r[0];
    CHECK(obj != 0u);
    CHECK(qs_mem_read32(&mem, obj, &v) == QS_OK && v == 0x10200u);
    CHECK(ob.host_fallbacks >= 1u);

    /* Guest IMP dispatch returns QS_REDIRECT with the IMP in r15. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = obj;
    cpu.r[1] = 0x11010u; /* init: override on B */
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) ==
          QS_REDIRECT);
    CHECK(cpu.r[15] == 0x30000u && cpu.r[0] == obj);
    CHECK(ob.guest_dispatches == 1u);

    qs_cpu_reset(&cpu);
    cpu.r[0] = obj;
    cpu.r[1] = 0x11020u; /* baseMethod inherited from A */
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) ==
          QS_REDIRECT);
    CHECK(cpu.r[15] == 0x20000u);

    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x10200u;
    cpu.r[1] = 0x11040u; /* class method on A's metaclass */
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) ==
          QS_REDIRECT);
    CHECK(cpu.r[15] == 0x20008u);

    /* _objc_msgSendSuper2 starts lookup at the superclass of start_class. */
    w32(&mem, 0x13000u, obj);
    w32(&mem, 0x13004u, 0x10200u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x13000u;
    cpu.r[1] = 0x11020u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSendSuper2", 0u) ==
          QS_REDIRECT);
    CHECK(cpu.r[15] == 0x20000u && cpu.r[0] == obj);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x13000u;
    cpu.r[1] = 0x11010u; /* A's init:, not B's override */
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSendSuper2", 0u) ==
          QS_REDIRECT);
    CHECK(cpu.r[15] == 0x20004u);

    /* stret keeps r0 (the hidden result pointer) and uses r1/r2. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x13100u;
    cpu.r[1] = obj;
    cpu.r[2] = 0x11020u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend_stret", 0u) ==
          QS_REDIRECT);
    CHECK(cpu.r[15] == 0x20000u && cpu.r[0] == 0x13100u);

    /* nil receiver returns nil without a redirect. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    cpu.r[1] = 0x11020u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0u);

    /* Host fallbacks: introspection, identity, missing-selector record. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = obj;
    cpu.r[1] = 0x11070u; /* respondsToSelector: */
    cpu.r[2] = 0x11020u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[0] == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = obj;
    cpu.r[1] = 0x11070u;
    cpu.r[2] = 0x11050u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x10200u;
    cpu.r[1] = 0x11070u;
    cpu.r[2] = 0x11040u; /* classMethod on A's metaclass */
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[0] == 1u);

    qs_cpu_reset(&cpu);
    cpu.r[0] = obj;
    cpu.r[1] = 0x11090u; /* isKindOfClass: */
    cpu.r[2] = 0x10100u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[0] == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = obj;
    cpu.r[1] = 0x11090u;
    cpu.r[2] = 0x10400u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = obj;
    cpu.r[1] = 0x110A0u; /* isMemberOfClass: */
    cpu.r[2] = 0x10200u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[0] == 1u);

    qs_cpu_reset(&cpu);
    cpu.r[0] = obj;
    cpu.r[1] = 0x110E0u; /* class -> isa */
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0x10200u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = obj;
    cpu.r[1] = 0x110C0u; /* retain -> self */
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[0] == obj);
    qs_cpu_reset(&cpu);
    cpu.r[15] = 0xBEEFu;
    cpu.r[0] = obj;
    cpu.r[1] = 0x110D0u; /* release: void, no redirect */
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[15] == 0xBEEFu);
    qs_cpu_reset(&cpu);
    cpu.r[0] = obj;
    cpu.r[1] = 0x110F0u; /* hash */
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[0] == obj);
    qs_cpu_reset(&cpu);
    cpu.r[0] = obj;
    cpu.r[1] = 0x11100u; /* isEqual: */
    cpu.r[2] = obj;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[0] == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = obj;
    cpu.r[1] = 0x11110u; /* copy -> self */
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[0] == obj);

    qs_cpu_reset(&cpu);
    cpu.r[0] = obj;
    cpu.r[1] = 0x11060u; /* fooBar: unmodelled */
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_msgSend", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0u);
    CHECK(ob.missing_selectors == 1u);
    CHECK(strcmp(ob.last_missing, "B.fooBar") == 0);

    /* Runtime helper shims. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x11020u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_sel_registerName", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0x11020u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x13200u;
    cpu.r[1] = obj;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_storeStrong", 0u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x13200u, &v) == QS_OK && v == obj);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x13200u;
    cpu.r[2] = 0x0Cu;
    cpu.r[3] = 0x55u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_setProperty", 0u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x1320Cu, &v) == QS_OK && v == 0x55u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x13200u;
    cpu.r[2] = 0x0Cu;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_getProperty", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0x55u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x13300u;
    cpu.r[1] = obj;
    cpu.r[2] = 4u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_copyStruct", 0u) == QS_OK);
    CHECK(qs_mem_read(&mem, 0x13300u, buf, 4u) == QS_OK);
    CHECK(qs_mem_read(&mem, obj, buf + 4u, 4u) == QS_OK);
    CHECK(memcmp(buf, buf + 4u, 4u) == 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x10200u;
    cpu.r[1] = 0x11020u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_class_getMethodImplementation",
                         0u) == QS_OK);
    CHECK(cpu.r[0] == 0x20001u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x10200u;
    cpu.r[1] = 0x11010u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_class_respondsToSelector",
                         0u) == QS_OK);
    CHECK(cpu.r[0] == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x10200u;
    cpu.r[1] = 0x11050u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_class_respondsToSelector",
                         0u) == QS_OK);
    CHECK(cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_exception_throw", 0u) ==
          QS_ERR_UNSUPPORTED);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x1234u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_retain", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0x1234u);

    /* Recursive sync enter/exit depth and mismatch tracking. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x1234u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_sync_enter", 0u) == QS_OK);
    CHECK(ob.sync_depth == 1u && ob.sync_object == 0x1234u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x1234u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_sync_enter", 0u) == QS_OK);
    CHECK(ob.sync_depth == 2u && ob.sync_mismatches == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x5678u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_sync_enter", 0u) == QS_OK);
    CHECK(ob.sync_depth == 2u && ob.sync_mismatches == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x1234u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_sync_exit", 0u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x1234u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_sync_exit", 0u) == QS_OK);
    CHECK(ob.sync_depth == 0u && ob.sync_exits == 2u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x1234u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_sync_exit", 0u) == QS_OK);
    CHECK(ob.sync_mismatches == 2u && ob.sync_enters == 3u);

    /* Retain/release/autorelease counters and pool push/pop. */
    CHECK(ob.retain_calls == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x2222u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_release", 0u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x2222u;
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_autorelease", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0x2222u);
    CHECK(ob.release_calls == 1u && ob.autorelease_calls == 1u);
    qs_cpu_reset(&cpu);
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_autoreleasePoolPush", 0u) ==
          QS_OK);
    qs_cpu_reset(&cpu);
    CHECK(qs_import_call(&br, &mem, &cpu, "_objc_autoreleasePoolPop", 0u) ==
          QS_OK);
    CHECK(ob.autorelease_pushes == 1u && ob.autorelease_pops == 1u);

    qs_import_destroy(&br);
    qs_heap_destroy(&heap);
    qs_objc_destroy(&reg);
    qs_mem_destroy(&mem);
}

/* ---- C++/libstdc++ import shims ---------------------------------------- */

static uint32_t cxx_expect_bytes(QsGuestMemory *mem, uint32_t obj,
                                 const uint8_t *want, uint32_t n) {
    uint32_t data = 0u, len = 0u, cap = 0u, ref = 0u;
    uint8_t bytes[64];
    CHECK(qs_mem_read32(mem, obj, &data) == QS_OK);
    CHECK(data != 0u);
    if (data == 0u) {
        return 0u;
    }
    CHECK(qs_mem_read32(mem, data - 12u, &len) == QS_OK);
    CHECK(qs_mem_read32(mem, data - 8u, &cap) == QS_OK);
    CHECK(qs_mem_read32(mem, data - 4u, &ref) == QS_OK);
    CHECK(len == n);
    CHECK(cap >= len);
    if (n < (uint32_t)sizeof bytes) {
        CHECK(qs_mem_read(mem, data, bytes, n + 1u) == QS_OK);
        CHECK(memcmp(bytes, want, n) == 0);
        CHECK(bytes[n] == 0u);
    }
    return data;
}

static uint32_t cxx_expect_str(QsGuestMemory *mem, uint32_t obj,
                               const char *text) {
    return cxx_expect_bytes(mem, obj, (const uint8_t *)text,
                            (uint32_t)strlen(text));
}

static int cxx_ctor(QsImportBridge *br, QsGuestMemory *mem, QsCpu *cpu,
                    uint32_t obj, uint32_t cstr) {
    qs_cpu_reset(cpu);
    cpu->r[0] = obj;
    cpu->r[1] = cstr;
    return qs_import_call(br, mem, cpu, "__ZNSsC1EPKcRKSaIcE", 0u);
}

static int cxx_dtor(QsImportBridge *br, QsGuestMemory *mem, QsCpu *cpu,
                    uint32_t obj) {
    qs_cpu_reset(cpu);
    cpu->r[0] = obj;
    return qs_import_call(br, mem, cpu, "__ZNSsD1Ev", 0u);
}

static uint32_t cxx_r0(QsImportBridge *br, QsGuestMemory *mem, QsCpu *cpu,
                       const char *sym, uint32_t r0, uint32_t r1,
                       uint32_t r2, uint32_t r3) {
    qs_cpu_reset(cpu);
    cpu->r[0] = r0;
    cpu->r[1] = r1;
    cpu->r[2] = r2;
    cpu->r[3] = r3;
    CHECK(qs_import_call(br, mem, cpu, sym, 0u) == QS_OK);
    return cpu->r[0];
}

static void test_cxx_shims(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsCxx cx;
    QsImportBridge br;
    QsCpu cpu;
    uint32_t v = 0u, live = 0u, live2 = 0u, dat = 0u, dat2 = 0u, base = 0u;
    static const uint8_t bin3[3] = {0x61u, 0x00u, 0x62u};
    static const uint8_t mutated[6] = {0x68u, 0x00u, 0x00u, 0x00u, 0x6cu,
                                       0x6fu};
    int i;

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x20000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "cxx") == QS_OK);
    CHECK(qs_mem_map(&mem, 0x60000u, 0x1000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "stack") == QS_OK);
    wstr(&mem, 0x21000u, "hello");
    wstr(&mem, 0x21100u, " world");
    wstr(&mem, 0x21200u, "there");
    wstr(&mem, 0x21300u, "!!");
    CHECK(qs_mem_write(&mem, 0x21400u, bin3, 3u) == QS_OK);
    wstr(&mem, 0x21500u, "hello world");
    wstr(&mem, 0x21600u, "world");
    wstr(&mem, 0x21620u, "elm");
    wstr(&mem, 0x21630u, "elx");
    wstr(&mem, 0x21640u, "aeiou");
    wstr(&mem, 0x21650u, "dlrow");
    wstr(&mem, 0x21660u, "helo");
    wstr(&mem, 0x21670u, "xyz");
    wstr(&mem, 0x21680u, "hell");

    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    qs_cxx_init(&cx, &mem, &heap);
    CHECK(qs_import_init(&br) == QS_OK);
    CHECK(qs_cxx_register(NULL, &cx) == QS_ERR_ARG);
    CHECK(qs_cxx_register(&br, NULL) == QS_ERR_ARG);
    CHECK(qs_cxx_register(&br, &cx) == QS_OK);
    CHECK(qs_import_find(&br, "__ZNSsC1EPKcRKSaIcE") >= 0);
    CHECK(qs_import_find(&br, "__ZNSs4_Rep9_S_createEmmRKSaIcE") >= 0);

    /* operator new/delete over the guest heap. */
    CHECK(qs_heap_live_bytes(&heap) == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 64u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__Znwm", 0u) == QS_OK);
    dat = cpu.r[0];
    CHECK(dat != 0u && (dat & 7u) == 0u);
    CHECK(qs_heap_live_bytes(&heap) >= 64u);
    w32(&mem, dat, 0xDEADBEEFu);
    CHECK(qs_mem_read32(&mem, dat, &v) == QS_OK && v == 0xDEADBEEFu);
    CHECK(cx.alloc_calls == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = dat;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZdlPv", 0u) == QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == 0u);
    CHECK(cx.free_calls == 1u);

    /* size 0 allocates; nothrow new returns a pointer; huge sizes fail. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__Znam", 0u) == QS_OK);
    dat = cpu.r[0];
    CHECK(dat != 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 16u;
    cpu.r[1] = 0u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZnwmRKSt9nothrow_t", 0u) ==
          QS_OK);
    dat2 = cpu.r[0];
    CHECK(dat2 != 0u && dat2 != dat);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x7FFFFFF0u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__Znwm", 0u) != QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x7FFFFFF0u;
    cpu.r[1] = 0u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZnwmRKSt9nothrow_t", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = dat;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZdaPv", 0u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = dat2;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZdlPvRKSt9nothrow_t", 0u) ==
          QS_OK);
    qs_cpu_reset(&cpu);
    CHECK(qs_heap_live_bytes(&heap) == 0u);

    /* __cxa_allocate_exception / free_exception. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 8u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_allocate_exception", 0u) ==
          QS_OK);
    dat = cpu.r[0];
    CHECK(dat != 0u);
    CHECK(qs_heap_live_bytes(&heap) >= 16u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = dat;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_free_exception", 0u) ==
          QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == 0u);

    /* __cxa_guard_acquire/release/abort. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x22000u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_guard_acquire", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 1u);
    CHECK(qs_mem_read8(&mem, 0x22001u, &v) == QS_OK && v == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x22000u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_guard_release", 0u) ==
          QS_OK);
    CHECK(qs_mem_read8(&mem, 0x22000u, &v) == QS_OK && v == 1u);
    CHECK(qs_mem_read8(&mem, 0x22001u, &v) == QS_OK && v == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x22000u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_guard_acquire", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x22010u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_guard_acquire", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x22010u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_guard_abort", 0u) ==
          QS_OK);
    CHECK(qs_mem_read8(&mem, 0x22010u, &v) == QS_OK && v == 0u);
    CHECK(qs_mem_read8(&mem, 0x22011u, &v) == QS_OK && v == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x22010u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_guard_acquire", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_guard_acquire", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_guard_release", 0u) ==
          QS_OK);
    qs_cpu_reset(&cpu);
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_guard_abort", 0u) ==
          QS_OK);

    /* __cxa_atexit grows its table and preserves order; finalize is a hook. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x5000u;
    cpu.r[1] = 0x5004u;
    cpu.r[2] = 0xD50u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_atexit", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0u && cx.atexit_count == 1u);
    CHECK(cx.atexit_entries[0].fn == 0x5000u &&
          cx.atexit_entries[0].arg == 0x5004u &&
          cx.atexit_entries[0].dso == 0xD50u);
    for (i = 1; i < 20; i++) {
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0x6000u + (uint32_t)i;
        cpu.r[1] = 0x7000u + (uint32_t)i;
        cpu.r[2] = 1u;
        CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_atexit", 0u) ==
              QS_OK);
    }
    CHECK(cx.atexit_count == 20u && cx.atexit_cap >= 20u);
    CHECK(cx.atexit_entries[0].fn == 0x5000u);
    CHECK(cx.atexit_entries[19].fn == 0x6000u + 19u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x1234u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_finalize", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0u);

    /* ios_base/locale no-ops and sync_with_stdio. */
    qs_cpu_reset(&cpu);
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSt8ios_base4InitC1Ev", 0u) ==
          QS_OK);
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSt6localeC1Ev", 0u) ==
          QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    CHECK(qs_import_call(&br, &mem, &cpu,
                         "__ZNSt8ios_base15sync_with_stdioEb", 0u) == QS_OK);
    CHECK(cpu.r[0] == 1u);
    qs_cpu_reset(&cpu);
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZSt17__throw_bad_allocv", 0u) ==
          QS_ERR_UNSUPPORTED);

    /* std::string ctor(cstr) allocates a unique COW rep. */
    CHECK(cxx_ctor(&br, &mem, &cpu, 0x20300u, 0x21000u) == QS_OK);
    dat = cxx_expect_str(&mem, 0x20300u, "hello");
    CHECK(qs_mem_read32(&mem, 0x20300u, &v) == QS_OK && v == dat);
    CHECK(qs_mem_read32(&mem, dat - 12u, &v) == QS_OK && v == 5u);
    CHECK(qs_mem_read32(&mem, dat - 8u, &v) == QS_OK && v == 5u);
    CHECK(qs_mem_read32(&mem, dat - 4u, &v) == QS_OK && v == 0u);
    live = qs_heap_live_bytes(&heap);
    CHECK(live >= 18u);

    /* Copy ctor shares the rep; refcount 0 -> 1 -> 0 -> free. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20304u;
    cpu.r[1] = 0x20300u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSsC1ERKSs", 0u) == QS_OK);
    dat2 = cxx_expect_str(&mem, 0x20304u, "hello");
    CHECK(dat2 == dat);
    CHECK(qs_mem_read32(&mem, dat - 4u, &v) == QS_OK && v == 1u);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20300u) == QS_OK);
    CHECK(qs_mem_read32(&mem, dat - 4u, &v) == QS_OK && v == 0u);
    CHECK(qs_mem_read32(&mem, 0x20300u, &v) == QS_OK && v == 0u);
    cxx_expect_str(&mem, 0x20304u, "hello");
    CHECK(qs_heap_live_bytes(&heap) == live);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20304u) == QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == 0u);

    /* _M_leak_hard marks a unique rep NPOS; copying a leaked rep clones. */
    CHECK(cxx_ctor(&br, &mem, &cpu, 0x20320u, 0x21000u) == QS_OK);
    dat = cxx_expect_str(&mem, 0x20320u, "hello");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20320u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs12_M_leak_hardEv", 0u) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, dat - 4u, &v) == QS_OK && v == QS_CXX_NPOS);
    live = qs_heap_live_bytes(&heap);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20324u;
    cpu.r[1] = 0x20320u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSsC1ERKSs", 0u) == QS_OK);
    dat2 = cxx_expect_str(&mem, 0x20324u, "hello");
    CHECK(dat2 != dat);
    CHECK(qs_mem_read32(&mem, dat2 - 4u, &v) == QS_OK && v == 0u);
    CHECK(qs_mem_read32(&mem, dat - 4u, &v) == QS_OK && v == QS_CXX_NPOS);
    CHECK(qs_heap_live_bytes(&heap) > live);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20324u) == QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == live);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20320u) == QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == live); /* leaked rep stays */
    /* Release the leaked rep through _M_destroy for clean accounting. */
    w32(&mem, dat - 4u, 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = dat - 12u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs4_Rep10_M_destroyERKSaIcE",
                         0u) == QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == 0u);

    /* ctor(ptr, len) keeps embedded NUL bytes. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20308u;
    cpu.r[1] = 0x21400u;
    cpu.r[2] = 3u;
    cpu.r[3] = 0x21600u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSsC1EPKcmRKSaIcE", 0u) ==
          QS_OK);
    dat = cxx_expect_bytes(&mem, 0x20308u, bin3, 3u);
    CHECK(qs_mem_read32(&mem, dat - 12u, &v) == QS_OK && v == 3u);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20308u) == QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == 0u);

    /* ctor(range) copies a substring; positions/counts clamp. */
    CHECK(cxx_ctor(&br, &mem, &cpu, 0x20330u, 0x21500u) == QS_OK);
    cxx_expect_str(&mem, 0x20330u, "hello world");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x2030cu;
    cpu.r[1] = 0x20330u;
    cpu.r[2] = 6u;
    cpu.r[3] = 5u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSsC1ERKSsmm", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x2030cu, "world");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20310u;
    cpu.r[1] = 0x20330u;
    cpu.r[2] = 100u;
    cpu.r[3] = 5u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSsC1ERKSsmm", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x20310u, "");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20314u;
    cpu.r[1] = 0x20330u;
    cpu.r[2] = 6u;
    cpu.r[3] = 50u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSsC1ERKSsmm", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x20314u, "world");
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x2030cu) == QS_OK);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20310u) == QS_OK);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20314u) == QS_OK);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20330u) == QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == 0u);

    /* ctor(count, char). */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20318u;
    cpu.r[1] = 4u;
    cpu.r[2] = (uint32_t)'x';
    cpu.r[3] = 0x21600u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSsC1EmcRKSaIcE", 0u) == QS_OK);
    dat = cxx_expect_str(&mem, 0x20318u, "xxxx");
    CHECK(qs_mem_read32(&mem, dat - 8u, &v) == QS_OK && v == 4u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x2031cu;
    cpu.r[1] = 0u;
    cpu.r[2] = (uint32_t)'x';
    cpu.r[3] = 0u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSsC1EmcRKSaIcE", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x2031cu, "");
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20318u) == QS_OK);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x2031cu) == QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == 0u);

    /* assign/append/push_back. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 0x21000u;
    cpu.r[2] = 5u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6assignEPKcm", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x20330u, "hello");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 0x21100u;
    cpu.r[2] = 6u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6appendEPKcm", 0u) == QS_OK);
    dat = cxx_expect_str(&mem, 0x20330u, "hello world");
    CHECK(qs_mem_read32(&mem, dat - 12u, &v) == QS_OK && v == 11u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = (uint32_t)'!';
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs9push_backEc", 0u) == QS_OK);
    dat = cxx_expect_str(&mem, 0x20330u, "hello world!");
    CHECK(qs_mem_read32(&mem, dat - 12u, &v) == QS_OK && v == 12u);
    CHECK(qs_mem_read32(&mem, dat - 8u, &v) == QS_OK && v >= 12u);
    CHECK(qs_mem_read32(&mem, dat - 4u, &v) == QS_OK && v == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20334u;
    cpu.r[1] = 0x20330u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6assignERKSs", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x20334u, "hello world!");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 0x20334u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6appendERKSs", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x20330u, "hello world!hello world!");
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20330u) == QS_OK);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20334u) == QS_OK);
    CHECK(cxx_ctor(&br, &mem, &cpu, 0x20338u, 0x21000u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20338u;
    cpu.r[1] = 3u;
    cpu.r[2] = (uint32_t)'*';
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6appendEmc", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x20338u, "hello***");
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20338u) == QS_OK);
    /* push_back on a zeroed object (data == NULL). */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x2033cu;
    cpu.r[1] = (uint32_t)'z';
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs9push_backEc", 0u) == QS_OK);
    dat = cxx_expect_str(&mem, 0x2033cu, "z");
    CHECK(qs_mem_read32(&mem, dat - 8u, &v) == QS_OK && v == 8u);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x2033cu) == QS_OK);
    /* reserve on a zeroed object; push_back then appends in place. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20340u;
    cpu.r[1] = 20u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs7reserveEm", 0u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20340u, &dat) == QS_OK && dat != 0u);
    CHECK(qs_mem_read32(&mem, dat - 8u, &v) == QS_OK && v == 20u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20340u;
    cpu.r[1] = (uint32_t)'q';
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs9push_backEc", 0u) == QS_OK);
    dat2 = cxx_expect_str(&mem, 0x20340u, "q");
    CHECK(dat2 == dat);
    CHECK(qs_mem_read32(&mem, dat - 12u, &v) == QS_OK && v == 1u);
    CHECK(qs_mem_read32(&mem, dat - 8u, &v) == QS_OK && v == 20u);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20340u) == QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == 0u);

    /* insert/erase/replace/replace_safe. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 0x21500u;
    cpu.r[2] = 11u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6assignEPKcm", 0u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 11u;
    cpu.r[2] = 0x21300u;
    cpu.r[3] = 2u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6insertEmPKcm", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x20330u, "hello world!!");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 0x21500u;
    cpu.r[2] = 11u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6assignEPKcm", 0u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 5u;
    cpu.r[2] = 0x21300u;
    cpu.r[3] = 2u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6insertEmPKcm", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x20330u, "hello!! world");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 5u;
    cpu.r[2] = 2u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs5eraseEmm", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x20330u, "hello world");
    w32(&mem, 0x60000u, 5u);
    qs_cpu_reset(&cpu);
    cpu.r[13] = 0x60000u;
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 6u;
    cpu.r[2] = 5u;
    cpu.r[3] = 0x21200u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs7replaceEmmPKcm", 0u) ==
          QS_OK);
    cxx_expect_str(&mem, 0x20330u, "hello there");
    /* Length argument above 255 must not be truncated to one byte. */
    {
        uint8_t fill[300];
        uint8_t chk[4] = {0, 0, 0, 0};
        uint32_t data = 0u, slen = 0u;
        memset(fill, 'a', sizeof fill);
        CHECK(qs_mem_write(&mem, 0x21700u, fill, (uint32_t)sizeof fill) ==
              QS_OK);
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0x20330u;
        cpu.r[1] = 0x21000u;
        cpu.r[2] = 5u;
        CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6assignEPKcm", 0u) ==
              QS_OK);
        w32(&mem, 0x60000u, 300u);
        qs_cpu_reset(&cpu);
        cpu.r[13] = 0x60000u;
        cpu.r[0] = 0x20330u;
        cpu.r[1] = 1u;
        cpu.r[2] = 3u;
        cpu.r[3] = 0x21700u;
        CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs7replaceEmmPKcm",
                             0u) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x20330u, &data) == QS_OK);
        CHECK(data != 0u);
        CHECK(qs_mem_read32(&mem, data - 12u, &slen) == QS_OK);
        CHECK(slen == 302u);
        CHECK(qs_mem_read(&mem, data, chk, 1u) == QS_OK && chk[0] == 'h');
        CHECK(qs_mem_read(&mem, data + 1u, chk, 1u) == QS_OK &&
              chk[0] == 'a');
        CHECK(qs_mem_read(&mem, data + 301u, chk, 1u) == QS_OK &&
              chk[0] == 'o');
    }
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 0x21500u;
    cpu.r[2] = 11u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6assignEPKcm", 0u) == QS_OK);
    w32(&mem, 0x60000u, 5u);
    qs_cpu_reset(&cpu);
    cpu.r[13] = 0x60000u;
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 6u;
    cpu.r[2] = 5u;
    cpu.r[3] = 0x21000u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs15_M_replace_safeEmmPKcm",
                         0u) == QS_OK);
    cxx_expect_str(&mem, 0x20330u, "hello hello");
    /* _M_replace_aux: r1=pos, r2=replace count, r3=fill count, stack=char. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 0x21000u;
    cpu.r[2] = 5u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6assignEPKcm", 0u) == QS_OK);
    w32(&mem, 0x60000u, (uint32_t)'-');
    qs_cpu_reset(&cpu);
    cpu.r[13] = 0x60000u;
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 1u;
    cpu.r[2] = 2u;
    cpu.r[3] = 3u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs14_M_replace_auxEmmmc",
                         0u) == QS_OK);
    cxx_expect_str(&mem, 0x20330u, "h---lo");
    /* _M_mutate replaces a range with zero bytes. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 0x21000u;
    cpu.r[2] = 5u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6assignEPKcm", 0u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 1u;
    cpu.r[2] = 2u;
    cpu.r[3] = 3u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs9_M_mutateEmmm", 0u) ==
          QS_OK);
    cxx_expect_bytes(&mem, 0x20330u, mutated, 6u);
    /* resize shrink and grow. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 0x21000u;
    cpu.r[2] = 5u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6assignEPKcm", 0u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 3u;
    cpu.r[2] = (uint32_t)'x';
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6resizeEmc", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x20330u, "hel");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 6u;
    cpu.r[2] = (uint32_t)'y';
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs6resizeEmc", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x20330u, "helyyy");
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20330u) == QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == 0u);

    /* reserve on a shared rep clones; swap and at. */
    CHECK(cxx_ctor(&br, &mem, &cpu, 0x20338u, 0x21000u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x2033cu;
    cpu.r[1] = 0x20338u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSsC1ERKSs", 0u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20338u, &dat) == QS_OK);
    CHECK(qs_mem_read32(&mem, dat - 4u, &v) == QS_OK && v == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20338u;
    cpu.r[1] = 1u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs2atEm", 0u) == QS_OK);
    CHECK(cpu.r[0] == dat + 1u);
    CHECK(qs_mem_read8(&mem, cpu.r[0], &v) == QS_OK && v == (uint32_t)'e');
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20338u;
    cpu.r[1] = 100u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs7reserveEm", 0u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20338u, &dat2) == QS_OK);
    CHECK(dat2 != dat);
    cxx_expect_str(&mem, 0x20338u, "hello");
    CHECK(qs_mem_read32(&mem, dat2 - 8u, &v) == QS_OK && v >= 100u);
    CHECK(qs_mem_read32(&mem, dat2 - 4u, &v) == QS_OK && v == 0u);
    CHECK(qs_mem_read32(&mem, dat - 4u, &v) == QS_OK && v == 0u);
    cxx_expect_str(&mem, 0x2033cu, "hello");
    CHECK(qs_mem_read32(&mem, 0x2033cu, &v) == QS_OK && v == dat);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20338u;
    cpu.r[1] = 10u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs7reserveEm", 0u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20338u, &v) == QS_OK && v == dat2);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20338u;
    cpu.r[1] = 0x2033cu;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs4swapERSs", 0u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20338u, &v) == QS_OK && v == dat);
    CHECK(qs_mem_read32(&mem, 0x2033cu, &v) == QS_OK && v == dat2);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20338u) == QS_OK);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x2033cu) == QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == 0u);

    /* substr writes through the sret pointer in r0. */
    CHECK(cxx_ctor(&br, &mem, &cpu, 0x20330u, 0x21500u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20334u;
    cpu.r[1] = 0x20330u;
    cpu.r[2] = 6u;
    cpu.r[3] = 5u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs6substrEmm", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x20334u, "world");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20348u;
    cpu.r[1] = 0x20330u;
    cpu.r[2] = 100u;
    cpu.r[3] = 5u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs6substrEmm", 0u) == QS_OK);
    cxx_expect_str(&mem, 0x20348u, "");
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20348u) == QS_OK);
    CHECK(cxx_ctor(&br, &mem, &cpu, 0x20338u, 0x21000u) == QS_OK);
    CHECK(cxx_ctor(&br, &mem, &cpu, 0x2033cu, 0x21680u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20338u;
    cpu.r[1] = 0x20338u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareERKSs", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20338u;
    cpu.r[1] = 0x2033cu;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareERKSs", 0u) == QS_OK);
    CHECK(cpu.r[0] == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x2033cu;
    cpu.r[1] = 0x20338u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareERKSs", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0xFFFFFFFFu);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20338u;
    cpu.r[1] = 0x21000u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareEPKc", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20338u;
    cpu.r[1] = 0x21630u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareEPKc", 0u) == QS_OK);
    CHECK(cpu.r[0] == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20338u;
    cpu.r[1] = 0x21670u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareEPKc", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0xFFFFFFFFu);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 6u;
    cpu.r[2] = 5u;
    cpu.r[3] = 0x21600u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareEmmPKc", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 6u;
    cpu.r[2] = 50u;
    cpu.r[3] = 0x21600u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareEmmPKc", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 6u;
    cpu.r[2] = 5u;
    cpu.r[3] = 0x21620u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareEmmPKc", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 1u);
    w32(&mem, 0x60000u, 5u);
    qs_cpu_reset(&cpu);
    cpu.r[13] = 0x60000u;
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 6u;
    cpu.r[2] = 5u;
    cpu.r[3] = 0x21600u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareEmmPKcm", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 0u);
    w32(&mem, 0x60000u, 3u);
    qs_cpu_reset(&cpu);
    cpu.r[13] = 0x60000u;
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 1u;
    cpu.r[2] = 3u;
    cpu.r[3] = 0x21620u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareEmmPKcm", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 0xFFFFFFFFu);
    w32(&mem, 0x60000u, 0u);
    qs_cpu_reset(&cpu);
    cpu.r[13] = 0x60000u;
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 1u;
    cpu.r[2] = 3u;
    cpu.r[3] = 0x21620u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareEmmPKcm", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 1u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 0u;
    cpu.r[2] = 5u;
    cpu.r[3] = 0x20338u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareEmmRKSs", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20330u;
    cpu.r[1] = 6u;
    cpu.r[2] = 5u;
    cpu.r[3] = 0x2033cu;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareEmmRKSs", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 1u);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20334u) == QS_OK);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20338u) == QS_OK);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x2033cu) == QS_OK);

    /* find/rfind/find_*_of over "hello world". */
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs4findEPKcmm", 0x20330u, 0x21600u,
                 0u, 5u) == 6u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs4findEPKcmm", 0x20330u, 0x21600u,
                 7u, 5u) == QS_CXX_NPOS);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs4findEPKcmm", 0x20330u, 0x21600u,
                 100u, 5u) == QS_CXX_NPOS);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs4findEPKcmm", 0x20330u, 0x21600u,
                 4u, 0u) == 4u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs4findEPKcmm", 0x20330u, 0x21670u,
                 0u, 3u) == QS_CXX_NPOS);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs4findEcm", 0x20330u, (uint32_t)'l',
                 0u, 0u) == 2u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs4findEcm", 0x20330u, (uint32_t)'o',
                 5u, 0u) == 7u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs4findEcm", 0x20330u, (uint32_t)'z',
                 0u, 0u) == QS_CXX_NPOS);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs4findEcm", 0x20330u, (uint32_t)'o',
                 100u, 0u) == QS_CXX_NPOS);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs5rfindEPKcmm", 0x20330u, 0x21600u,
                 QS_CXX_NPOS, 5u) == 6u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs5rfindEPKcmm", 0x20330u, 0x21600u,
                 5u, 5u) == QS_CXX_NPOS);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs5rfindEcm", 0x20330u,
                 (uint32_t)'o', QS_CXX_NPOS, 0u) == 7u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs5rfindEcm", 0x20330u,
                 (uint32_t)'o', 4u, 0u) == 4u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs5rfindEcm", 0x20330u,
                 (uint32_t)'h', 0u, 0u) == 0u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs5rfindEcm", 0x20330u,
                 (uint32_t)'z', 100u, 0u) == QS_CXX_NPOS);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs13find_first_ofEPKcmm", 0x20330u,
                 0x21640u, 0u, 5u) == 1u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs13find_first_ofEPKcmm", 0x20330u,
                 0x21640u, 2u, 5u) == 4u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs13find_first_ofEPKcmm", 0x20330u,
                 0x21640u, 100u, 5u) == QS_CXX_NPOS);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs13find_first_ofEPKcmm", 0x20330u,
                 0x21670u, 0u, 3u) == QS_CXX_NPOS);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs12find_last_ofEPKcmm", 0x20330u,
                 0x21640u, QS_CXX_NPOS, 5u) == 7u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs12find_last_ofEPKcmm", 0x20330u,
                 0x21640u, 3u, 5u) == 1u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs12find_last_ofEPKcmm", 0x20330u,
                 0x21640u, 0u, 5u) == QS_CXX_NPOS);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs12find_last_ofEPKcmm", 0x20330u,
                 0x21670u, 100u, 3u) == QS_CXX_NPOS);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs17find_first_not_ofEPKcmm",
                 0x20330u, 0x21660u, 0u, 4u) == 5u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs17find_first_not_ofEPKcmm",
                 0x20330u, 0x21660u, 6u, 4u) == 6u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs17find_first_not_ofEPKcmm",
                 0x20330u, 0x21670u, 0u, 3u) == 0u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs17find_first_not_ofEPKcmm",
                 0x20330u, 0x21660u, 100u, 4u) == QS_CXX_NPOS);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs17find_first_not_ofEcm", 0x20330u,
                 (uint32_t)'h', 0u, 0u) == 1u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs17find_first_not_ofEcm", 0x20330u,
                 (uint32_t)'o', 0u, 0u) == 0u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs17find_first_not_ofEcm", 0x20330u,
                 (uint32_t)'z', 100u, 0u) == QS_CXX_NPOS);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs16find_last_not_ofEPKcmm",
                 0x20330u, 0x21650u, QS_CXX_NPOS, 5u) == 5u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs16find_last_not_ofEPKcmm",
                 0x20330u, 0x21650u, 4u, 5u) == 1u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs16find_last_not_ofEPKcmm",
                 0x20330u, 0x21670u, QS_CXX_NPOS, 3u) == 10u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs16find_last_not_ofEcm", 0x20330u,
                 (uint32_t)'l', QS_CXX_NPOS, 0u) == 10u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNKSs16find_last_not_ofEcm", 0x20330u,
                 (uint32_t)'l', 3u, 0u) == 1u);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0x20330u) == QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == 0u);

    /* Implausible string length is rejected with a recorded error. */
    w32(&mem, 0x23000u, 0x7FFFFFFFu);
    w32(&mem, 0x23004u, 0u);
    w32(&mem, 0x23008u, 0u);
    w32(&mem, 0x20400u, 0x2300Cu);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20400u;
    cpu.r[1] = 0x20400u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSs7compareERKSs", 0u) ==
          QS_ERR_RANGE);
    CHECK(strstr(cx.error, "implausible") != NULL);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20400u;
    cpu.r[1] = 10u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs7reserveEm", 0u) ==
          QS_ERR_RANGE);

    /* Oversized reserve and rep capacity are rejected. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20404u;
    cpu.r[1] = QS_CXX_STRING_MAX + 1u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs7reserveEm", 0u) ==
          QS_ERR_RANGE);
    qs_cpu_reset(&cpu);
    cpu.r[0] = QS_CXX_STRING_MAX + 1u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs4_Rep9_S_createEmmRKSaIcE",
                         0u) == QS_ERR_RANGE);

    /* NULL object arguments are rejected; NULL guard/delete/destroy are OK. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    cpu.r[1] = 0x21000u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSsC1EPKcRKSaIcE", 0u) ==
          QS_ERR_ARG);
    CHECK(cxx_dtor(&br, &mem, &cpu, 0u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZdlPv", 0u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs4_Rep10_M_destroyERKSaIcE",
                         0u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x2040cu;
    cpu.r[1] = 2u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs2atEm", 0u) == QS_OK);
    CHECK(cpu.r[0] == 0u);

    /* Unmapped guest pointer fails with a read fault. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20408u;
    cpu.r[1] = 0xDEAD0000u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSsC1EPKcRKSaIcE", 0u) !=
          QS_OK);
    CHECK(strstr(cx.error, "read fault") != NULL);

    /* Unmapped stack pointer fails with a stack read fault. */
    qs_cpu_reset(&cpu);
    cpu.r[13] = 0xDEAD0000u;
    cpu.r[0] = 0x2040cu;
    cpu.r[1] = 0u;
    cpu.r[2] = 0u;
    cpu.r[3] = 0x21000u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs7replaceEmmPKcm", 0u) !=
          QS_OK);
    CHECK(strstr(cx.error, "stack read fault") != NULL);

    /* _Rep::_S_create allocates; _M_destroy always deallocates when called.
     * Inline _M_dispose() leaves a unique rep at refcount -1 (NPOS) before
     * calling _M_destroy(), so NPOS must not suppress the free. */
    live = qs_heap_live_bytes(&heap);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 16u;
    cpu.r[1] = 0u;
    cpu.r[2] = 0x21600u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs4_Rep9_S_createEmmRKSaIcE",
                         0u) == QS_OK);
    base = cpu.r[0];
    CHECK(base != 0u);
    CHECK(qs_mem_read32(&mem, base, &v) == QS_OK && v == 0u);
    CHECK(qs_mem_read32(&mem, base + 4u, &v) == QS_OK && v == 16u);
    CHECK(qs_mem_read32(&mem, base + 8u, &v) == QS_OK && v == 0u);
    CHECK(qs_mem_read8(&mem, base + 12u, &v) == QS_OK && v == 0u);
    live2 = qs_heap_live_bytes(&heap);
    CHECK(live2 >= live + 29u);
    w32(&mem, base + 8u, QS_CXX_NPOS);
    qs_cpu_reset(&cpu);
    cpu.r[0] = base;
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNSs4_Rep10_M_destroyERKSaIcE",
                         0u) == QS_OK);
    CHECK(qs_heap_live_bytes(&heap) == live);

    /* bad_alloc::what returns a cached "std::bad_alloc" string. */
    qs_cpu_reset(&cpu);
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSt9bad_alloc4whatEv", 0u) ==
          QS_OK);
    dat = cpu.r[0];
    CHECK(dat != 0u);
    {
        uint8_t msg[16];
        CHECK(qs_mem_read(&mem, dat, msg, 15u) == QS_OK);
        CHECK(memcmp(msg, "std::bad_alloc", 14u) == 0);
        CHECK(msg[14] == 0u);
    }
    qs_cpu_reset(&cpu);
    CHECK(qs_import_call(&br, &mem, &cpu, "__ZNKSt9bad_alloc4whatEv", 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == dat);

    /* Wide std::wstring shims (COW header, 4-byte elements). */
    w32(&mem, 0x23100u, 2u);
    w32(&mem, 0x23104u, 8u);
    w32(&mem, 0x23108u, QS_CXX_NPOS);
    w32(&mem, 0x2310cu, 0x41u);
    w32(&mem, 0x23110u, 0x42u);
    w32(&mem, 0x23114u, 0u);
    w32(&mem, 0x20420u, 0x2310cu);
    w32(&mem, 0x20424u, 0u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNSbIwSt11char_traitsIwESaIwEEC1ERKS2_",
                 0x20424u, 0x20420u, 0u, 0u) == 0x20424u);
    CHECK(qs_mem_read32(&mem, 0x20424u, &v) == QS_OK);
    dat = v;
    CHECK(dat != 0u && dat != 0x2310cu);
    CHECK(qs_mem_read32(&mem, dat - 12u, &v) == QS_OK && v == 2u);
    CHECK(qs_mem_read32(&mem, dat - 4u, &v) == QS_OK && v == 0u);
    CHECK(qs_mem_read32(&mem, dat, &v) == QS_OK && v == 0x41u);
    CHECK(qs_mem_read32(&mem, dat + 4u, &v) == QS_OK && v == 0x42u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNSbIwSt11char_traitsIwESaIwEE9push_backEw",
                 0x20424u, 0x43u, 0u, 0u) == 0x20424u);
    CHECK(qs_mem_read32(&mem, 0x20424u, &v) == QS_OK && v == dat);
    CHECK(qs_mem_read32(&mem, dat - 12u, &v) == QS_OK && v == 3u);
    CHECK(qs_mem_read32(&mem, dat + 8u, &v) == QS_OK && v == 0x43u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNSbIwSt11char_traitsIwESaIwEE6assignERKS2_",
                 0x20424u, 0x20420u, 0u, 0u) == 0x20424u);
    CHECK(qs_mem_read32(&mem, 0x20424u, &v) == QS_OK);
    dat = v;
    CHECK(qs_mem_read32(&mem, dat - 12u, &v) == QS_OK && v == 2u);
    CHECK(qs_mem_read32(&mem, dat, &v) == QS_OK && v == 0x41u);
    CHECK(qs_mem_read32(&mem, dat + 4u, &v) == QS_OK && v == 0x42u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNSbIwSt11char_traitsIwESaIwEE9_M_mutateEmmm",
                 0x20424u, 1u, 1u, 0u) == 0x20424u);
    CHECK(qs_mem_read32(&mem, 0x20424u, &v) == QS_OK);
    dat = v;
    CHECK(qs_mem_read32(&mem, dat - 12u, &v) == QS_OK && v == 1u);
    CHECK(qs_mem_read32(&mem, dat, &v) == QS_OK && v == 0x41u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNSbIwSt11char_traitsIwESaIwEE4_Rep10_M_destroyERKS1_",
                 0u, 0u, 0u, 0u) == 0u);

    /* RB-tree helpers: insert/fixup, increment/decrement, erase red leaf. */
    {
        uint32_t hdr = 0x22000u, n1 = 0x22100u, n2 = 0x22110u, n3 = 0x22120u;
        uint32_t out = 0u;
        memset(&v, 0, sizeof v);
        for (i = 0; i < 0x60; i += 4) {
            w32(&mem, hdr + (uint32_t)i, 0u);
        }
        /* Init header and insert three nodes through the real shim. */
        for (i = 0; i < 0x60; i += 4) {
            w32(&mem, hdr + (uint32_t)i, 0u);
            w32(&mem, n1 + (uint32_t)i, 0u);
            w32(&mem, n2 + (uint32_t)i, 0u);
            w32(&mem, n3 + (uint32_t)i, 0u);
        }
        w32(&mem, hdr + 4u, 0u);
        qs_cpu_reset(&cpu);
        cpu.r[0] = 1u;
        cpu.r[1] = n1;
        cpu.r[2] = hdr;
        cpu.r[3] = hdr;
        CHECK(qs_import_call(&br, &mem, &cpu,
                             "__ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_",
                             0u) == QS_OK);
        CHECK(qs_mem_read32(&mem, hdr + 4u, &v) == QS_OK && v == n1);
        CHECK(qs_mem_read32(&mem, hdr + 8u, &v) == QS_OK && v == n1);
        CHECK(qs_mem_read32(&mem, hdr + 12u, &v) == QS_OK && v == n1);
        CHECK(qs_mem_read32(&mem, n1, &v) == QS_OK && v == 1u);
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0u;
        cpu.r[1] = n2;
        cpu.r[2] = n1;
        cpu.r[3] = hdr;
        CHECK(qs_import_call(&br, &mem, &cpu,
                             "__ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_",
                             0u) == QS_OK);
        CHECK(qs_mem_read32(&mem, n1 + 12u, &v) == QS_OK && v == n2);
        CHECK(qs_mem_read32(&mem, hdr + 12u, &v) == QS_OK && v == n2);
        qs_cpu_reset(&cpu);
        cpu.r[0] = 1u;
        cpu.r[1] = n3;
        cpu.r[2] = n2;
        cpu.r[3] = hdr;
        CHECK(qs_import_call(&br, &mem, &cpu,
                             "__ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_",
                             0u) == QS_OK);
        /* Red uncle rotation: n3 becomes root, n1/n2 its red children. */
        CHECK(qs_mem_read32(&mem, hdr + 4u, &v) == QS_OK && v == n3);
        CHECK(qs_mem_read32(&mem, hdr + 8u, &v) == QS_OK && v == n1);
        CHECK(qs_mem_read32(&mem, hdr + 12u, &v) == QS_OK && v == n2);
        CHECK(qs_mem_read32(&mem, n3 + 8u, &v) == QS_OK && v == n1);
        CHECK(qs_mem_read32(&mem, n3 + 12u, &v) == QS_OK && v == n2);
        CHECK(qs_mem_read32(&mem, n3 + 4u, &v) == QS_OK && v == hdr);
        CHECK(qs_mem_read32(&mem, n3, &v) == QS_OK && v == 1u);
        CHECK(qs_mem_read32(&mem, n1, &v) == QS_OK && v == 0u);
        CHECK(qs_mem_read32(&mem, n2, &v) == QS_OK && v == 0u);
        /* Increment/decrement over n1 < n3 < n2. */
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base",
                     n1, 0u, 0u, 0u) == n3);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZSt18_Rb_tree_incrementPKSt18_Rb_tree_node_base",
                     n3, 0u, 0u, 0u) == n2);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base",
                     n2, 0u, 0u, 0u) == hdr);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZSt18_Rb_tree_decrementPSt18_Rb_tree_node_base",
                     n2, 0u, 0u, 0u) == n3);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZSt18_Rb_tree_decrementPKSt18_Rb_tree_node_base",
                     n3, 0u, 0u, 0u) == n1);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZSt18_Rb_tree_decrementPSt18_Rb_tree_node_base",
                     n1, 0u, 0u, 0u) == hdr);
        /* Header node: decrement returns rightmost. */
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZSt18_Rb_tree_decrementPSt18_Rb_tree_node_base",
                     hdr, 0u, 0u, 0u) == n2);
        /* Erase red leaf n1 -> returns n1, updates leftmost. */
        out = cxx_r0(&br, &mem, &cpu,
                     "__ZSt28_Rb_tree_rebalance_for_erasePSt18_Rb_tree_node_baseRS_",
                     n1, hdr, 0u, 0u);
        CHECK(out == n1);
        CHECK(qs_mem_read32(&mem, n3 + 8u, &v) == QS_OK && v == 0u);
        CHECK(qs_mem_read32(&mem, hdr + 8u, &v) == QS_OK && v == n3);
    }

    /* Intrusive list helpers: hook, transfer, unhook, swap. */
    {
        uint32_t s = 0x22200u, x = 0x22210u, y = 0x22220u;
        w32(&mem, s, s);
        w32(&mem, s + 4u, s);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSt15_List_node_base4hookEPS_",
                     x, s, 0u, 0u) == x);
        CHECK(qs_mem_read32(&mem, s, &v) == QS_OK && v == x);
        CHECK(qs_mem_read32(&mem, s + 4u, &v) == QS_OK && v == x);
        CHECK(qs_mem_read32(&mem, x, &v) == QS_OK && v == s);
        CHECK(qs_mem_read32(&mem, x + 4u, &v) == QS_OK && v == s);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSt15_List_node_base4hookEPS_",
                     y, s, 0u, 0u) == y);
        /* hook inserts before pos: list is s -> x -> y -> s. */
        CHECK(qs_mem_read32(&mem, s, &v) == QS_OK && v == x);
        CHECK(qs_mem_read32(&mem, x, &v) == QS_OK && v == y);
        CHECK(qs_mem_read32(&mem, y, &v) == QS_OK && v == s);
        CHECK(qs_mem_read32(&mem, s + 4u, &v) == QS_OK && v == y);
        CHECK(qs_mem_read32(&mem, y + 4u, &v) == QS_OK && v == x);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt15_List_node_base8transferEPS_S0_",
                     s, x, y, 0u) == s);
        /* Move [x, y) to before s: list is s -> y -> x -> s. */
        CHECK(qs_mem_read32(&mem, s, &v) == QS_OK && v == y);
        CHECK(qs_mem_read32(&mem, y, &v) == QS_OK && v == x);
        CHECK(qs_mem_read32(&mem, x, &v) == QS_OK && v == s);
        CHECK(qs_mem_read32(&mem, s + 4u, &v) == QS_OK && v == x);
        CHECK(qs_mem_read32(&mem, x + 4u, &v) == QS_OK && v == y);
        CHECK(qs_mem_read32(&mem, y + 4u, &v) == QS_OK && v == s);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSt15_List_node_base6unhookEv",
                     y, 0u, 0u, 0u) == y);
        CHECK(qs_mem_read32(&mem, s, &v) == QS_OK && v == x);
        CHECK(qs_mem_read32(&mem, x, &v) == QS_OK && v == s);
        CHECK(qs_mem_read32(&mem, s + 4u, &v) == QS_OK && v == x);
        CHECK(qs_mem_read32(&mem, x + 4u, &v) == QS_OK && v == s);
        CHECK(qs_mem_read32(&mem, y, &v) == QS_OK && v == y);
        CHECK(qs_mem_read32(&mem, y + 4u, &v) == QS_OK && v == y);
        /* Swap a one-node list with an empty sentinel. */
        {
            uint32_t a = 0x22230u, b = 0x22240u, p = 0x22250u;
            w32(&mem, a, p);
            w32(&mem, a + 4u, p);
            w32(&mem, p, a);
            w32(&mem, p + 4u, a);
            w32(&mem, b, b);
            w32(&mem, b + 4u, b);
            CHECK(cxx_r0(&br, &mem, &cpu,
                         "__ZNSt15_List_node_base4swapERS_S0_", a, b, 0u,
                         0u) == a);
            CHECK(qs_mem_read32(&mem, a, &v) == QS_OK && v == a);
            CHECK(qs_mem_read32(&mem, a + 4u, &v) == QS_OK && v == a);
            CHECK(qs_mem_read32(&mem, b, &v) == QS_OK && v == p);
            CHECK(qs_mem_read32(&mem, b + 4u, &v) == QS_OK && v == p);
            CHECK(qs_mem_read32(&mem, p, &v) == QS_OK && v == b);
            CHECK(qs_mem_read32(&mem, p + 4u, &v) == QS_OK && v == b);
        }
    }

    /* Stringstream/ostream/istream shims. */
    {
        uint32_t base1 = 0x20500u, base2 = 0x20700u, base3 = 0x20800u;
        uint32_t s1 = 0x20440u, s2 = 0x20450u, s3 = 0x20460u, s4 = 0x20470u;
        uint32_t s5 = 0x20474u, out = 0x60000u;
        wstr(&mem, 0x21800u, "hello");
        wstr(&mem, 0x21820u, " world");
        wstr(&mem, 0x21840u, "abc");
        wstr(&mem, 0x21850u, "XYZ");
        wstr(&mem, 0x21860u,
             "12 -7 3.5 2.25 x hello\nline1\nline2");
        w32(&mem, s1, 0u);
        w32(&mem, s4, 0u);
        w32(&mem, s5, 0u);
        /* The guest basic_stringstream is 0xF0 bytes; the next stack local
           (often a std::string) begins at base+0xF0 and must stay intact. */
        w32(&mem, base1 + 0xF0u, 0x11223344u);
        w32(&mem, base1 + 0xF4u, 0x55667788u);
        w32(&mem, base1 + 0xF8u, 0x99AABBCCu);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEEC1ESt13_Ios_Openmode",
                     base1, 0u, 0u, 0u) == base1);
        CHECK(qs_mem_read32(&mem, base1 + 0xF0u, &v) == QS_OK && v == 0x11223344u);
        CHECK(qs_mem_read32(&mem, base1 + 0xF4u, &v) == QS_OK && v == 0x55667788u);
        CHECK(qs_mem_read32(&mem, base1 + 0xF8u, &v) == QS_OK && v == 0x99AABBCCu);
        CHECK(qs_mem_read32(&mem, base1, &v) == QS_OK && v != 0u);
        {
            uint32_t vt = v, v4 = 0u, v8 = 0u, empty = 0u, vboff = 0u;
            CHECK(qs_mem_read32(&mem, base1 + 4u, &v4) == QS_OK && v4 == vt);
            CHECK(qs_mem_read32(&mem, base1 + 8u, &v8) == QS_OK &&
                  v8 != 0u && v8 != vt);
            CHECK(qs_mem_read32(&mem, v8 - 12u, &vboff) == QS_OK &&
                  vboff == 0x78u);
            CHECK(qs_mem_read32(&mem, base1 + 0x80u + 8u, &v) == QS_OK &&
                  v == 0u);
            CHECK(qs_mem_read32(&mem, base1 + 0x80u + 0x0cu, &v) == QS_OK &&
                  v == 0x1002u);
            CHECK(qs_mem_read8(&mem, base1 + 0x80u + 0x14u, &v) == QS_OK &&
                  v == 0u);
            CHECK(qs_mem_read32(&mem, base1 + 0x30u, &empty) == QS_OK &&
                  empty != 0u);
            {
                uint32_t pb = 0u, pp = 0u, p3 = 0u, p4 = 0u, p5 = 0u, p6 = 0u;
                CHECK(qs_mem_read32(&mem, base1 + 0x10u, &pb) == QS_OK &&
                      pb == empty);
                CHECK(qs_mem_read32(&mem, base1 + 0x14u, &pp) == QS_OK &&
                      pp == empty);
                CHECK(qs_mem_read32(&mem, base1 + 0x18u, &p3) == QS_OK &&
                      p3 == empty);
                CHECK(qs_mem_read32(&mem, base1 + 0x1cu, &p4) == QS_OK &&
                      p4 == empty);
                CHECK(qs_mem_read32(&mem, base1 + 0x20u, &p5) == QS_OK &&
                      p5 == empty);
                CHECK(qs_mem_read32(&mem, base1 + 0x24u, &p6) == QS_OK &&
                      p6 == empty);
            }
        }
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i",
                     base1 + 4u, 0x21800u, 5u, 0u) == base1 + 4u);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i",
                     base1 + 12u, 0x21820u, 6u, 0u) == base1 + 12u);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSolsEi", base1 + 4u,
                     0xFFFFFFD6u, 0u, 0u) == base1 + 4u);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSolsEs", base1, 0xFFF9u, 0u,
                     0u) == base1);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSo9_M_insertIjEERSoT_",
                     base1 + 8u, 4000000000u, 0u, 0u) == base1 + 8u);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSo9_M_insertImEERSoT_",
                     base1 + 16u, 7u, 0u, 0u) == base1 + 16u);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSo9_M_insertIlEERSoT_",
                     base1 + 4u, 0xFFFFFFFFu, 0u, 0u) == base1 + 4u);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSo9_M_insertIiEERSoT_",
                     base1 + 4u, 5u, 0u, 0u) == base1 + 4u);
        {
            uint32_t ib = 0u, ic = 0u, ie = 0u, ob = 0u, oc = 0u, oe = 0u;
            uint32_t so = 0u, sl = 0u;
            CHECK(qs_mem_read32(&mem, base1 + 0x10u, &ib) == QS_OK);
            CHECK(qs_mem_read32(&mem, base1 + 0x14u, &ic) == QS_OK);
            CHECK(qs_mem_read32(&mem, base1 + 0x18u, &ie) == QS_OK);
            CHECK(qs_mem_read32(&mem, base1 + 0x1cu, &ob) == QS_OK);
            CHECK(qs_mem_read32(&mem, base1 + 0x20u, &oc) == QS_OK);
            CHECK(qs_mem_read32(&mem, base1 + 0x24u, &oe) == QS_OK);
            CHECK(qs_mem_read32(&mem, base1 + 0x30u, &so) == QS_OK &&
                  so >= 12u);
            CHECK(qs_mem_read32(&mem, so - 12u, &sl) == QS_OK && sl == 30u);
            CHECK(ib == so && ic == so && ie == so + sl);
            CHECK(ob == so && oc == so + sl && oe == so + sl);
        }
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNKSt15basic_stringbufIcSt11char_traitsIcESaIcEE3strEv",
                     s1, base1 + 8u, 0u, 0u) == s1);
        cxx_expect_str(&mem, s1, "hello world-42-740000000007-15");
        CHECK(cxx_dtor(&br, &mem, &cpu, s1) == QS_OK);

        /* stringbuf assign + xsputn. */
        CHECK(cxx_ctor(&br, &mem, &cpu, s2, 0x21840u) == QS_OK);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt15basic_stringbufIcSt11char_traitsIcESaIcEE3strERKSs",
                     base1 + 8u, s2, 0u, 0u) == base1 + 8u);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt15basic_streambufIcSt11char_traitsIcEE6xsputnEPKci",
                     base1 + 8u, 0x21850u, 3u, 0u) == 3u);
        w32(&mem, s1, 0u);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNKSt15basic_stringbufIcSt11char_traitsIcESaIcEE3strEv",
                     s1, base1 + 8u, 0u, 0u) == s1);
        cxx_expect_str(&mem, s1, "abcXYZ");
        CHECK(cxx_dtor(&br, &mem, &cpu, s1) == QS_OK);
        CHECK(cxx_dtor(&br, &mem, &cpu, s2) == QS_OK);

        /* basic_ios clear/widen/narrow and no-op stream ctors. */
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt9basic_iosIcSt11char_traitsIcEE5clearESt12_Ios_Iostate",
                     base1 + 16u, 6u, 0u, 0u) == base1 + 16u);
        CHECK(qs_mem_read8(&mem, base1 + 0x94u, &v) == QS_OK && v == 6u);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt9basic_iosIcSt11char_traitsIcEE5clearESt12_Ios_Iostate",
                     base1, 0u, 0u, 0u) == base1);
        CHECK(qs_mem_read8(&mem, base1 + 0x94u, &v) == QS_OK && v == 0u);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNKSt9basic_iosIcSt11char_traitsIcEE5widenEc",
                     base1, 0x1FFu, 0u, 0u) == 0xFFu);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNKSt9basic_iosIcSt11char_traitsIcEE6narrowEcc",
                     base1, 0x141u, 0u, 0u) == 0x41u);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSdC2EPSt15basic_streambufIcSt11char_traitsIcEE",
                     base1 + 4u, 0u, 0u, 0u) == base1 + 4u);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSiC1EPSt15basic_streambufIcSt11char_traitsIcEE",
                     base1 + 4u, 0u, 0u, 0u) == base1 + 4u);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSoC1EPSt15basic_streambufIcSt11char_traitsIcEE",
                     base1 + 4u, 0u, 0u, 0u) == base1 + 4u);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSolsEPSt15basic_streambufIcSt11char_traitsIcEE",
                     base1 + 4u, 0u, 0u, 0u) == base1 + 4u);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt9basic_iosIcSt11char_traitsIcEE4initEPSt15basic_streambufIcS1_E",
                     base1, 0u, 0u, 0u) == base1);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt9basic_iosIcSt11char_traitsIcEE5imbueERKSt6locale",
                     base1, 0u, 0u, 0u) == base1);

        /* istringstream extraction: int, float, double, uchar, string, getline. */
        CHECK(cxx_ctor(&br, &mem, &cpu, s3, 0x21860u) == QS_OK);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt19basic_istringstreamIcSt11char_traitsIcESaIcEEC1ERKSsSt13_Ios_Openmode",
                     base2, s3, 0u, 0u) == base2);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSirsERi", base2 + 4u,
                     out, 0u, 0u) == base2 + 4u);
        CHECK(qs_mem_read32(&mem, out, &v) == QS_OK && v == 12u);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSi10_M_extractIiEERSiRT_",
                     base2 + 4u, out, 0u, 0u) == base2 + 4u);
        CHECK(qs_mem_read32(&mem, out, &v) == QS_OK && v == 0xFFFFFFF9u);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSi10_M_extractIfEERSiRT_",
                     base2, out + 0x10u, 0u, 0u) == base2);
        CHECK(qs_mem_read32(&mem, out + 0x10u, &v) == QS_OK &&
              v == 0x40600000u);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSi10_M_extractIdEERSiRT_",
                     base2 + 4u, out + 0x18u, 0u, 0u) == base2 + 4u);
        CHECK(qs_mem_read32(&mem, out + 0x18u, &v) == QS_OK && v == 0u);
        CHECK(qs_mem_read32(&mem, out + 0x1Cu, &v) == QS_OK &&
              v == 0x40020000u);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZStrsIcSt11char_traitsIcEERSt13basic_istreamIT_T0_ES6_RS3_",
                     base2 + 4u, out, 0u, 0u) == base2 + 4u);
        CHECK(qs_mem_read32(&mem, out, &v) == QS_OK && v == (uint32_t)'x');
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZStrsIcSt11char_traitsIcESaIcEERSt13basic_istreamIT_T0_ES7_RSbIS4_S5_T1_E",
                     base2, s4, 0u, 0u) == base2);
        cxx_expect_str(&mem, s4, "hello");
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSi7getlineEPcic", base2 + 4u,
                     out + 0x40u, 16u, (uint32_t)'\n') == base2 + 4u);
        CHECK(qs_mem_read8(&mem, out + 0x40u, &v) == QS_OK && v == 0u);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSi7getlineEPcic", base2 + 4u,
                     out + 0x40u, 16u, (uint32_t)'\n') == base2 + 4u);
        CHECK(qs_mem_read32(&mem, out + 0x40u, &v) == QS_OK &&
              v == 0x656E696Cu);
        CHECK(qs_mem_read8(&mem, out + 0x45u, &v) == QS_OK && v == 0u);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZSt7getlineIcSt11char_traitsIcESaIcEERSt13basic_istreamIT_T0_ES7_RSbIS4_S5_T1_ES4_",
                     base2 + 4u, s5, (uint32_t)'\n', 0u) == base2 + 4u);
        cxx_expect_str(&mem, s5, "line2");
        CHECK(qs_mem_read8(&mem, base2 + 0x94u, &v) == QS_OK && v == 2u);
        CHECK(cxx_dtor(&br, &mem, &cpu, s3) == QS_OK);
        CHECK(cxx_dtor(&br, &mem, &cpu, s4) == QS_OK);
        CHECK(cxx_dtor(&br, &mem, &cpu, s5) == QS_OK);

        /* Empty ostringstream extraction sets fail|eof and zeroes output. */
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEEC1ESt13_Ios_Openmode",
                     base3, 0u, 0u, 0u) == base3);
        w32(&mem, out, 0xDEADBEEFu);
        CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSirsERi", base3,
                     out, 0u, 0u) == base3);
        CHECK(qs_mem_read32(&mem, out, &v) == QS_OK && v == 0u);
        CHECK(qs_mem_read8(&mem, base3 + 0x94u, &v) == QS_OK && v == 6u);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEED1Ev",
                     base1, 0u, 0u, 0u) == base1);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEED2Ev",
                     base1, 0u, 0u, 0u) == base1);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt19basic_istringstreamIcSt11char_traitsIcESaIcEED1Ev",
                     base2, 0u, 0u, 0u) == base2);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt19basic_istringstreamIcSt11char_traitsIcESaIcEED2Ev",
                     base2, 0u, 0u, 0u) == base2);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEED1Ev",
                     base3, 0u, 0u, 0u) == base3);
        CHECK(cxx_r0(&br, &mem, &cpu,
                     "__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEED2Ev",
                     base3, 0u, 0u, 0u) == base3);
    }

    qs_cxx_destroy(&cx);
    qs_import_destroy(&br);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
}

/* Fake fstream vtables must hold callable guest thunks for libstdc++ stream
 * virtual calls made inline by guest code (pubsetbuf -> setbuf at slot 3). */
static void test_cxx_stream_vtable(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsCxx cx;
    QsImportBridge br;
    QsDispatch disp;
    QsCpu cpu;
    uint32_t v = 0u, vt = 0u, target = 0u, base = 0x24000u;

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x20000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "cxxvt") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    qs_cxx_init(&cx, &mem, &heap);
    CHECK(qs_import_init(&br) == QS_OK);
    CHECK(qs_dispatch_init(&disp) == QS_OK);
    qs_cxx_set_dispatch(&cx, &disp);
    CHECK(cx.dispatch == &disp);
    CHECK(qs_cxx_register(&br, &cx) == QS_OK);
    wstr(&mem, 0x21800u, "WV");

    /* Construct an ofstream: slot 3 setbuf and slot 12 xsputn must resolve. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = base;
    CHECK(qs_import_call(&br, &mem, &cpu,
                         "__ZNSt14basic_ofstreamIcSt11char_traitsIcEEC1Ev", 0u) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, base + 8u, &vt) == QS_OK && vt != 0u);
    CHECK(qs_mem_read32(&mem, vt + 12u, &target) == QS_OK && target != 0u);
    CHECK(qs_dispatch_find(&disp, target) != NULL);
    qs_cpu_reset(&cpu);
    cpu.r[0] = base + 8u; /* this = basic_filebuf subobject */
    cpu.r[14] = 0x24010u;
    CHECK(qs_dispatch_call(&disp, &cpu, target) == QS_OK);
    CHECK(cpu.r[15] == 0x24010u && cpu.r[0] == base + 8u);

    /* xsputn (slot 12) appends the guest bytes to the registered stream. */
    CHECK(qs_mem_read32(&mem, vt + 48u, &target) == QS_OK && target != 0u);
    CHECK(qs_dispatch_find(&disp, target) != NULL);
    qs_cpu_reset(&cpu);
    cpu.r[0] = base + 8u;
    cpu.r[1] = 0x21800u;
    cpu.r[2] = 2u;
    cpu.r[14] = 0x24020u;
    CHECK(qs_dispatch_call(&disp, &cpu, target) == QS_OK);
    CHECK(cpu.r[15] == 0x24020u && cpu.r[0] == 2u);
    CHECK(cx.stream_count >= 1u);
    CHECK(cx.streams[0].len == 2u && cx.streams[0].buf != NULL &&
          cx.streams[0].buf[0] == 'W' && cx.streams[0].buf[1] == 'V');
    (void)v;

    qs_dispatch_destroy(&disp);
    qs_cxx_destroy(&cx);
    qs_import_destroy(&br);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
}

/* U-29: standard output stream globals bind to valid guest std::ostream
 * objects: vptr with [vptr-12] virtual-base offset to a fake basic_ios
 * subobject; widen/insert/put/flush/state shims succeed without faulting. */
static void test_cxx_std_streams(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsCxx cx;
    QsImportBridge br;
    QsDispatch disp;
    QsCpu cpu;
    uint32_t cout_addr = 0u, cerr_addr = 0u, clog_addr = 0u, wcout_addr = 0u;
    uint32_t v = 0u, vt = 0u, off = 0u, ios = 0u, bad = 0u;

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x20000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "stdstream") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    qs_cxx_init(&cx, &mem, &heap);
    CHECK(qs_import_init(&br) == QS_OK);
    CHECK(qs_dispatch_init(&disp) == QS_OK);
    qs_cxx_set_dispatch(&cx, &disp);
    CHECK(qs_cxx_register(&br, &cx) == QS_OK);
    wstr(&mem, 0x21800u, "log line");

    CHECK(qs_cxx_init_std_stream(&cx, "__ZSt4cout", &cout_addr) == QS_OK &&
          cout_addr != 0u);
    CHECK(qs_cxx_init_std_stream(&cx, "__ZSt4cout", &v) == QS_OK &&
          v == cout_addr);
    CHECK(qs_cxx_init_std_stream(&cx, "__ZSt4cerr", &cerr_addr) == QS_OK &&
          cerr_addr != 0u && cerr_addr != cout_addr);
    CHECK(qs_cxx_init_std_stream(&cx, "__ZSt4clog", &clog_addr) == QS_OK &&
          clog_addr != 0u && clog_addr != cout_addr && clog_addr != cerr_addr);
    CHECK(qs_cxx_init_std_stream(&cx, "__ZSt5wcout", &wcout_addr) == QS_OK &&
          wcout_addr != 0u && wcout_addr != cout_addr);
    CHECK(cx.std_stream_count == 4u);
    CHECK(qs_cxx_init_std_stream(&cx, "__ZNSsC1EPKcRKSaIcE", &bad) ==
          QS_ERR_NOT_FOUND);
    CHECK(qs_cxx_init_std_stream(&cx, NULL, &bad) == QS_ERR_ARG);
    CHECK(qs_cxx_init_std_stream(&cx, "__ZSt4cout", NULL) == QS_ERR_ARG);

    /* [cout] is a vptr and [vptr-12] is the virtual-base offset +0x80. */
    CHECK(qs_mem_read32(&mem, cout_addr, &vt) == QS_OK && vt != 0u);
    CHECK(qs_mem_read32(&mem, vt - 12u, &off) == QS_OK && off == 0x80u);
    ios = cout_addr + off;
    CHECK(qs_mem_read32(&mem, ios, &v) == QS_OK && v == vt);
    CHECK(qs_mem_read32(&mem, ios + 0x0cu, &v) == QS_OK && v == 0x1002u);
    CHECK(qs_mem_read8(&mem, ios + 0x14u, &v) == QS_OK && v == 0u);
    CHECK(qs_mem_read32(&mem, vt + 48u, &v) == QS_OK && v != 0u);
    CHECK(qs_dispatch_find(&disp, v) != NULL);

    /* widen returns the char unchanged (low byte). */
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNKSt9basic_iosIcSt11char_traitsIcEE5widenEc", ios, 8u, 0u,
                 0u) == 8u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNKSt9basic_iosIcSt11char_traitsIcEE5widenEc", ios, 0x1FFu,
                 0u, 0u) == 0xFFu);

    /* ostream insert/put/write on cout/cerr/clog discard bytes via counters. */
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i",
                 cout_addr, 0x21800u, 8u, 0u) == cout_addr);
    CHECK(cx.std_stream_inserts == 1u && cx.std_stream_bytes == 8u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i",
                 ios, 0x21800u, 3u, 0u) == ios);
    CHECK(cx.std_stream_inserts == 2u && cx.std_stream_bytes == 11u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i",
                 cerr_addr, 0x21800u, 2u, 0u) == cerr_addr);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i",
                 clog_addr, 0x21800u, 1u, 0u) == clog_addr);
    CHECK(cx.std_stream_inserts == 4u && cx.std_stream_bytes == 14u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSo3putEc", cout_addr, (uint32_t)'x',
                 0u, 0u) == cout_addr);
    CHECK(cx.std_stream_puts == 1u && cx.std_stream_bytes == 15u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSo5writeEPKci", cout_addr, 0x21800u,
                 4u, 0u) == cout_addr);
    CHECK(cx.std_stream_inserts == 5u && cx.std_stream_bytes == 19u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSolsEi", cout_addr, 42u, 0u, 0u) ==
          cout_addr);
    CHECK(cx.std_stream_bytes == 21u);
    CHECK(cxx_r0(&br, &mem, &cpu, "__ZNSo5flushEv", cout_addr, 0u, 0u, 0u) ==
          cout_addr);
    CHECK(cx.std_stream_flushes == 1u);

    /* basic_ios state: clear sets iostate; good/fail/bad/eof read it. */
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNKSt9basic_iosIcSt11char_traitsIcEE4goodEv", ios, 0u, 0u,
                 0u) == 1u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNKSt9basic_iosIcSt11char_traitsIcEE4failEv", ios, 0u, 0u,
                 0u) == 0u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNSt9basic_iosIcSt11char_traitsIcEE5clearESt12_Ios_Iostate",
                 ios, 4u, 0u, 0u) == ios);
    CHECK(qs_mem_read8(&mem, ios + 0x14u, &v) == QS_OK && v == 4u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNKSt9basic_iosIcSt11char_traitsIcEE4goodEv", ios, 0u, 0u,
                 0u) == 0u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNKSt9basic_iosIcSt11char_traitsIcEE3badEv", ios, 0u, 0u,
                 0u) == 1u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNKSt9basic_iosIcSt11char_traitsIcEE4failEv", ios, 0u, 0u,
                 0u) == 1u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNSt9basic_iosIcSt11char_traitsIcEE5clearESt12_Ios_Iostate",
                 ios, 2u, 0u, 0u) == ios);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNKSt9basic_iosIcSt11char_traitsIcEE3eofEv", ios, 0u, 0u,
                 0u) == 1u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNKSt9basic_iosIcSt11char_traitsIcEE3badEv", ios, 0u, 0u,
                 0u) == 0u);
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZNSt9basic_iosIcSt11char_traitsIcEE5clearESt12_Ios_Iostate",
                 ios, 0u, 0u, 0u) == ios);
    CHECK(qs_mem_read8(&mem, ios + 0x14u, &v) == QS_OK && v == 0u);

    /* Error paths: null source/zero count are accepted and do not count;
     * an oversized guest source returns an error. */
    CHECK(cxx_r0(&br, &mem, &cpu,
                 "__ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i",
                 cout_addr, 0u, 4u, 0u) == cout_addr);
    CHECK(cx.std_stream_bytes == 21u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = cout_addr;
    cpu.r[1] = 0x21800u;
    cpu.r[2] = 0x2000000u; /* over the libstdc++ string size limit */
    CHECK(qs_import_call(&br, &mem, &cpu,
                         "__ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i",
                         0u) != QS_OK);
    CHECK(cx.std_stream_bytes == 21u);

    qs_dispatch_destroy(&disp);
    qs_cxx_destroy(&cx);
    qs_import_destroy(&br);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
}

/* ---- LSDA parsing + guest SjLj unwind -------------------------------- */

static void test_lsda_and_guest_sjlj(void) {
    QsGuestMemory mem;
    QsSjLjManager m;
    QsImportBridge br;
    QsCxx cx;
    QsCpu cpu;
    QsGccLsda hdr;
    uint32_t lp = 0u, act = 0u, sel = 0u, v = 0u;
    const uint32_t lsda = 0x20100u;
    const uint32_t fc_out = 0x21000u, fc_mid = 0x21040u, fc_in = 0x21080u;
    const uint32_t fc_ter = 0x210C0u;

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x4000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "lsda") == QS_OK);

    /* LSDA header: LPStart omitted, TType indirect|pcrel|sdata4 (0x9b),
     * offset 0x24 -> ttype_base 0x20127, call-site encoding 0x03,
     * 5 call-site records, action table at 0x2010f. */
    CHECK(qs_mem_write8(&mem, lsda + 0u, 0xFFu) == QS_OK);
    CHECK(qs_mem_write8(&mem, lsda + 1u, 0x9Bu) == QS_OK);
    CHECK(qs_mem_write8(&mem, lsda + 2u, 0x24u) == QS_OK);
    CHECK(qs_mem_write8(&mem, lsda + 3u, 0x03u) == QS_OK);
    CHECK(qs_mem_write8(&mem, lsda + 4u, 0x0Au) == QS_OK);
    {
        static const uint8_t cs[10] = {1, 1, 3, 3, 5, 5, 7, 7, 9, 0};
        uint32_t i;
        for (i = 0; i < 10u; i++) {
            CHECK(qs_mem_write8(&mem, lsda + 5u + i, cs[i]) == QS_OK);
        }
    }
    /* action1: cleanup -> action2 (type1); action2: type1;
     * action3: type2; action4: negative filter (terminate). */
    CHECK(qs_mem_write8(&mem, 0x2010Fu, 0u) == QS_OK);
    CHECK(qs_mem_write8(&mem, 0x20110u, 1u) == QS_OK);
    CHECK(qs_mem_write8(&mem, 0x20111u, 1u) == QS_OK);
    CHECK(qs_mem_write8(&mem, 0x20112u, 0u) == QS_OK);
    CHECK(qs_mem_write8(&mem, 0x20113u, 2u) == QS_OK);
    CHECK(qs_mem_write8(&mem, 0x20114u, 0u) == QS_OK);
    CHECK(qs_mem_write8(&mem, 0x20115u, 0x7Fu) == QS_OK); /* SLEB -1 */
    CHECK(qs_mem_write8(&mem, 0x20116u, 0u) == QS_OK);
    /* Type table: entry1 at 0x20123 -> pointer slot 0x20200 (typeinfo1);
     * entry2 at 0x2011f -> pointer slot 0x20204 (typeinfo2). */
    w32(&mem, 0x20123u, 0x20200u - 0x20123u);
    w32(&mem, 0x2011Fu, 0x20204u - 0x2011Fu);
    w32(&mem, 0x20200u, 0x30100u);
    w32(&mem, 0x20204u, 0x30200u);

    CHECK(qs_lsda_parse(&mem, lsda, &hdr) == QS_OK);
    CHECK(hdr.ttype_encoding == 0x9Bu && hdr.ttype_base == 0x20127u);
    CHECK(hdr.call_site_table == 0x20105u && hdr.call_site_len == 0x0Au);
    CHECK(hdr.action_table == 0x2010Fu);
    CHECK(qs_lsda_call_site(&mem, &hdr, 1u, &lp, &act) == QS_OK &&
          lp == 1u && act == 1u);
    CHECK(qs_lsda_call_site(&mem, &hdr, 4u, &lp, &act) == QS_OK &&
          lp == 7u && act == 7u);
    CHECK(qs_lsda_call_site(&mem, &hdr, 6u, &lp, &act) == QS_ERR_NOT_FOUND);
    CHECK(qs_lsda_classify(&mem, &hdr, 3u, 0x30100u, &sel) == QS_LSDA_CATCH &&
          sel == 1u);
    CHECK(qs_lsda_classify(&mem, &hdr, 3u, 0x30200u, &sel) == 0);
    CHECK(qs_lsda_classify(&mem, &hdr, 1u, 0x30200u, &sel) == QS_LSDA_CLEANUP &&
          sel == 0u);
    CHECK(qs_lsda_classify(&mem, &hdr, 5u, 0x30200u, &sel) == QS_LSDA_CATCH &&
          sel == 2u);
    CHECK(qs_lsda_classify(&mem, &hdr, 7u, 0x30100u, &sel) == QS_LSDA_TERMINATE);

    /* Guest SjLj function contexts. */
    w32(&mem, fc_out + 0x04u, 3u); /* action3: catch type2 */
    w32(&mem, fc_out + 0x1Cu, lsda);
    w32(&mem, fc_out + 0x20u, 0x7000u);
    w32(&mem, fc_out + 0x24u, 0x40001u);
    w32(&mem, fc_out + 0x28u, 0x6FFF0000u);
    w32(&mem, fc_mid + 0x04u, 5u); /* cleanup-only */
    w32(&mem, fc_mid + 0x1Cu, lsda);
    w32(&mem, fc_mid + 0x20u, 0x7100u);
    w32(&mem, fc_mid + 0x24u, 0x41001u);
    w32(&mem, fc_mid + 0x28u, 0x6FFF0040u);
    w32(&mem, fc_in + 0x04u, 2u); /* action2: catch type1 */
    w32(&mem, fc_in + 0x1Cu, lsda);
    w32(&mem, fc_in + 0x20u, 0x7200u);
    w32(&mem, fc_in + 0x24u, 0x42001u);
    w32(&mem, fc_in + 0x28u, 0x6FFF0080u);
    w32(&mem, fc_ter + 0x04u, 4u);
    w32(&mem, fc_ter + 0x1Cu, lsda);
    w32(&mem, fc_ter + 0x20u, 0u);
    w32(&mem, fc_ter + 0x24u, 0x43001u);
    w32(&mem, fc_ter + 0x28u, 0x6FFF00C0u);

    qs_sjlj_init(&m);
    CHECK(qs_import_init(&br) == QS_OK);
    CHECK(qs_sjlj_register_imports(&br, &m) == QS_OK);
    qs_cxx_init(&cx, &mem, NULL);
    qs_cxx_set_sjlj(&cx, &m);
    CHECK(qs_cxx_register(&br, &cx) == QS_OK);

    /* Register out, mid, in -> list head is in, then mid, then out. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = fc_out;
    CHECK(qs_import_call(&br, &mem, &cpu, "__Unwind_SjLj_Register", 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, fc_out, &v) == QS_OK && v == 0u);
    cpu.r[0] = fc_mid;
    CHECK(qs_import_call(&br, &mem, &cpu, "__Unwind_SjLj_Register", 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, fc_mid, &v) == QS_OK && v == fc_out);
    cpu.r[0] = fc_in;
    CHECK(qs_import_call(&br, &mem, &cpu, "__Unwind_SjLj_Register", 0) ==
          QS_OK);
    CHECK(m.guest_head == fc_in && m.guest_registers == 3u);

    /* Type1 is caught by the innermost context through __cxa_throw. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x5000u;
    cpu.r[1] = 0x30100u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_throw", 0) == QS_REDIRECT);
    CHECK(cpu.r[15] == 0x42000u && cpu.r[0] == 0x5000u && cpu.r[1] == 1u);
    CHECK(cpu.r[13] == 0x6FFF0080u && cpu.r[7] == 0x7200u);
    CHECK(qs_mem_read32(&mem, fc_in + 0x04u, &v) == QS_OK && v == 3u);
    CHECK(qs_mem_read32(&mem, fc_in + 0x08u, &v) == QS_OK && v == 0x5000u);
    CHECK(qs_mem_read32(&mem, fc_in + 0x0Cu, &v) == QS_OK && v == 1u);
    CHECK(m.guest_catches == 1u && m.guest_unwinds == 1u);
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_begin_catch", 0) == QS_OK);
    CHECK(cpu.r[0] == 0x5000u);
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_end_catch", 0) == QS_OK);
    CHECK(!m.exception_active);
    w32(&mem, fc_in + 0x04u, 2u); /* next guest call site re-stores index 2 */

    /* Type2: inner skips, mid cleanup runs, __Unwind_SjLj_Resume finds outer
     * catch, which restores outer r7/sp and selector=2. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x6000u;
    cpu.r[1] = 0x30200u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_throw", 0) == QS_REDIRECT);
    CHECK(cpu.r[15] == 0x41000u && cpu.r[1] == 0u);
    CHECK(cpu.r[13] == 0x6FFF0040u && cpu.r[7] == 0x7100u);
    CHECK(qs_mem_read32(&mem, fc_mid + 0x04u, &v) == QS_OK && v == 9u);
    CHECK(m.guest_cleanups == 1u && m.guest_catches == 1u);
    cpu.r[0] = 0x6000u;
    CHECK(qs_import_call(&br, &mem, &cpu, "__Unwind_SjLj_Resume", 0) ==
          QS_REDIRECT);
    CHECK(cpu.r[15] == 0x40000u && cpu.r[1] == 2u && cpu.r[0] == 0x6000u);
    CHECK(cpu.r[13] == 0x6FFF0000u && cpu.r[7] == 0x7000u);
    CHECK(qs_mem_read32(&mem, fc_out + 0x04u, &v) == QS_OK && v == 5u);
    CHECK(qs_mem_read32(&mem, fc_out + 0x0Cu, &v) == QS_OK && v == 2u);
    CHECK(m.guest_catches == 2u && m.guest_resumes == 1u && m.guest_unwinds == 3u);
    w32(&mem, fc_mid + 0x04u, 5u);
    w32(&mem, fc_out + 0x04u, 3u);

    /* Rethrow from the outer catch continues with no further context. */
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_rethrow", 0) ==
          QS_ERR_NOT_FOUND);
    CHECK(!m.exception_active);

    /* Unmatched type eventually runs cleanup at mid then exhausts. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x7000u;
    cpu.r[1] = 0x99999u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_throw", 0) == QS_REDIRECT);
    CHECK(cpu.r[15] == 0x41000u && m.guest_cleanups == 2u);
    CHECK(qs_import_call(&br, &mem, &cpu, "__Unwind_SjLj_Resume", 0) ==
          QS_ERR_NOT_FOUND);
    CHECK(!m.exception_active && m.exception == 0u);

    /* Violated exception specification terminates (call_site=4, filter<0). */
    qs_cpu_reset(&cpu);
    cpu.r[0] = fc_ter;
    CHECK(qs_import_call(&br, &mem, &cpu, "__Unwind_SjLj_Register", 0) ==
          QS_OK);
    CHECK(m.guest_head == fc_ter);
    cpu.r[0] = 0x8000u;
    cpu.r[1] = 0x30100u;
    CHECK(qs_import_call(&br, &mem, &cpu, "___cxa_throw", 0) ==
          QS_LSDA_TERMINATE);
    CHECK(!m.exception_active);
    /* Unregister out-of-order middle context and head context. */
    cpu.r[0] = fc_mid;
    CHECK(qs_import_call(&br, &mem, &cpu, "__Unwind_SjLj_Unregister", 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, fc_in, &v) == QS_OK && v == fc_out);
    cpu.r[0] = fc_ter;
    CHECK(qs_import_call(&br, &mem, &cpu, "__Unwind_SjLj_Unregister", 0) ==
          QS_OK);
    CHECK(m.guest_head == fc_in);
    cpu.r[0] = fc_in;
    CHECK(qs_import_call(&br, &mem, &cpu, "__Unwind_SjLj_Unregister", 0) ==
          QS_OK);
    CHECK(m.guest_head == fc_out);

    qs_cxx_destroy(&cx);
    qs_import_destroy(&br);
    qs_mem_destroy(&mem);
}

int main(void) {
    test_cxx_shims();
    test_cxx_stream_vtable();
    test_cxx_std_streams();
    test_fpscr_and_guest_memory();
    test_sjlj();
    test_lsda_and_guest_sjlj();
    test_lsda_rtti_base_walk();
    test_heap();
    test_objc();
    test_objc_bridge();
    test_dispatch_and_imports();
    test_initializer_runner();

    if (failures != 0) {
        fprintf(stderr, "qs_exec_tests: %d failure(s)\n", failures);
        return 1;
    }
    printf("qs_exec_tests: OK\n");
    return 0;
}
