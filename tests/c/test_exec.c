/* C tests for FPSCR state, bound guest memory, SJLJ manager, guest heap,
 * ObjC metadata registry, dispatch/import bridge and initializer runner.
 * Synthetic fixtures only; no game data.
 */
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
    c.fpscr = 0x01C00000u;
    c.n = 1;
    c.q = 1;
    CHECK(qs_fpscr_read(&c) == 0x89C00000u);
    qs_fpscr_write(&c, 0x70000000u);
    CHECK(c.n == 0 && c.z == 1 && c.c == 1 && c.v == 1 && c.q == 0);
    CHECK(c.fpscr == 0x00000000u);
    qs_fpscr_write(&c, 0xFFFFFFFFu);
    CHECK(c.fpscr == 0x07FF9F9Fu);
    CHECK(c.n == 1 && c.z == 1 && c.c == 1 && c.v == 1 && c.q == 1);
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

static void test_heap(void) {
    QsGuestMemory mem;
    QsHeap h;
    int err = 1;
    uint32_t a, b, c, d, e, g;

    CHECK(qs_mem_init(&mem) == QS_OK);
    qs_guest_bind_memory(&mem);
    CHECK(qs_heap_init(NULL, &mem, 0x100000u, 0x4000u) == QS_ERR_ARG);
    CHECK(qs_heap_init(&h, &mem, 0x100000u, 0x4000u) == QS_OK);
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

    qs_import_destroy(&br);
    qs_heap_destroy(&heap);
    qs_objc_destroy(&reg);
    qs_mem_destroy(&mem);
}

int main(void) {
    test_fpscr_and_guest_memory();
    test_sjlj();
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
