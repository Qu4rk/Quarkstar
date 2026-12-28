/* C tests for the Phase 3 runtime core and crash symbolizer. */
#include "qs_crash.h"
#include "qs_runtime.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static float float_from_bits(uint32_t bits) {
    float f;
    memcpy(&f, &bits, 4);
    return f;
}

int main(int argc, char **argv) {
    QsCpu c;
    uint32_t r;
    char out[160];

    qs_cpu_reset(&c);
    r = qs_add(&c, 0x7fffffffu, 1u, 0u);
    CHECK(r == 0x80000000u);
    CHECK(c.n == 1 && c.z == 0 && c.c == 0 && c.v == 1);

    r = qs_add(&c, 0xffffffffu, 1u, 0u);
    CHECK(r == 0u);
    CHECK(c.n == 0 && c.z == 1 && c.c == 1 && c.v == 0);

    memset(qs_arena, 0, sizeof qs_arena);
    qs_st32(0x104u, 0xdeadbeefu);
    CHECK(qs_ld32(0x104u) == 0xdeadbeefu);
    qs_st32(0x108u, 10u);
    CHECK(qs_ld32(0x108u) == 10u);
    qs_st8(0x200u, 0xabu);
    CHECK(qs_ld8(0x200u) == 0xabu);
    qs_st8(0x210u, 0x80u);
    CHECK(qs_ld8s(0x210u) == 0xffffff80u);
    qs_st8(0x211u, 0x7fu);
    CHECK(qs_ld8s(0x211u) == 0x7fu);
    qs_st16(0x202u, 0x1234u);
    CHECK(qs_ld16(0x202u) == 0x1234u);
    CHECK(qs_ld8(0x203u) == 0x12u);
    qs_st16(0x212u, 0xfffeu);
    CHECK(qs_ld16s(0x212u) == 0xfffffffeu);
    qs_st16(0x214u, 0x7fffu);
    CHECK(qs_ld16s(0x214u) == 0x7fffu);

    r = qs_lsls_reg(&c, 0x80000001u, 1u);
    CHECK(r == 2u && c.c == 1 && c.n == 0 && c.z == 0);
    r = qs_lsrs_reg(&c, 0x80000001u, 32u);
    CHECK(r == 0u && c.c == 1 && c.z == 1);
    r = qs_asrs_reg(&c, 0x80000000u, 32u);
    CHECK(r == 0xffffffffu && c.c == 1 && c.n == 1);
    r = qs_rors_reg(&c, 0x00000001u, 1u);
    CHECK(r == 0x80000000u && c.c == 1 && c.n == 1);

    qs_st32(0x220u, 0x12345678u);
    CHECK(qs_excl_store(&c, 0x220u, 0x0u, 4u) == 1u);
    CHECK(qs_excl_load(&c, 0x220u, 4u) == 0x12345678u);
    CHECK(qs_excl_store(&c, 0x220u, 0xdeadbeefu, 4u) == 0u);
    CHECK(qs_ld32(0x220u) == 0xdeadbeefu);
    CHECK(qs_sx8(0x80u) == 0xffffff80u && qs_sx16(0x8000u) == 0xffff8000u);
    CHECK(qs_rev32(0x12345678u) == 0x78563412u);
    CHECK(qs_rev16(0x12345678u) == 0x34127856u);
    CHECK(qs_rbit(0x00000001u) == 0x80000000u);
    CHECK(qs_revsh(0x000080ffu) == 0xffffff80u);

    uint32_t cc = 0;
    r = qs_shift_c(0x80000001u, 0u, 1u, 0u, &cc);
    CHECK(r == 2u && cc == 1u);
    r = qs_shift_c(0x80000001u, 1u, 0u, 0u, &cc);
    CHECK(r == 0u && cc == 1u);
    r = qs_shift_c(0x80000000u, 2u, 0u, 0u, &cc);
    CHECK(r == 0xffffffffu && cc == 1u);
    r = qs_shift_c(0x00000001u, 3u, 0u, 1u, &cc);
    CHECK(r == 0x80000000u && cc == 1u);
    r = qs_shift_c(0x12345678u, 0u, 0u, 1u, &cc);
    CHECK(r == 0x12345678u && cc == 1u);

    qs_cpu_reset(&c);
    c.c = 1; c.n = 1; c.z = 1; c.v = 1;
    r = qs_shift_reg(&c, 0u, 0x80000001u, 1u, 0u);
    CHECK(r == 2u && c.c == 1 && c.n == 1 && c.z == 1 && c.v == 1);
    r = qs_shift_reg(&c, 0u, 0x80000001u, 1u, 1u);
    CHECK(r == 2u && c.c == 1 && c.n == 0 && c.z == 0 && c.v == 1);
    r = qs_shift_reg(&c, 1u, 0x80000000u, 32u, 1u);
    CHECK(r == 0u && c.c == 1 && c.z == 1);
    r = qs_shift_reg(&c, 2u, 0x80000000u, 32u, 1u);
    CHECK(r == 0xffffffffu && c.c == 1 && c.n == 1);
    r = qs_shift_reg(&c, 3u, 0x00000001u, 1u, 1u);
    CHECK(r == 0x80000000u && c.c == 1 && c.n == 1);
    r = qs_shift_reg(&c, 3u, 0x12345678u, 0u, 0u);
    CHECK(r == 0x12345678u && c.c == 1);

    qs_cpu_reset(&c);
    memset(qs_arena, 0, sizeof qs_arena);
    c.vfp[8 * 8 + 0] = 0x11u;
    c.vfp[8 * 8 + 7] = 0x88u;
    c.vfp[11 * 8 + 7] = 0x44u;
    qs_vst1_multi(&c, 0x300u, 8u, 4u);
    CHECK(qs_ld8(0x300u) == 0x11u);
    CHECK(qs_ld8(0x307u) == 0x88u);
    CHECK(qs_ld8(0x31fu) == 0x44u);
    memset(c.vfp + 64, 0, 64);
    qs_vld1_multi(&c, 0x300u, 8u, 4u);
    CHECK(c.vfp[64] == 0x11u && c.vfp[71] == 0x88u && c.vfp[95] == 0x44u);

    qs_cpu_reset(&c);
    memset(qs_arena, 0, sizeof qs_arena);
    qs_st32(0x400u, 0x11223344u);
    qs_st32(0x404u, 0x55667788u);
    qs_vfp_mem(&c, 0x400u, 3u, 4u, 2u, 1u);
    CHECK(c.vfp[12] == 0x44u && c.vfp[15] == 0x11u);
    CHECK(c.vfp[16] == 0x88u && c.vfp[19] == 0x55u);
    c.vfp[32] = 0xaau;
    c.vfp[39] = 0xbbu;
    qs_vfp_mem(&c, 0x500u, 4u, 8u, 1u, 0u);
    CHECK(qs_ld8(0x500u) == 0xaau && qs_ld8(0x507u) == 0xbbu);

    qs_cpu_reset(&c);
    memset(qs_arena, 0, sizeof qs_arena);
    qs_st32(0x600u, 0x12345678u);
    qs_st32(0x604u, 0x9abcdef0u);
    qs_vfp_mem(&c, 0x600u, 16u, 4u, 2u, 1u);
    CHECK(c.vfp[64] == 0x78u && c.vfp[67] == 0x12u);
    CHECK(c.vfp[68] == 0xf0u && c.vfp[71] == 0x9au);
    qs_st32(0x600u, 0u);
    qs_st32(0x604u, 0u);
    qs_vfp_mem(&c, 0x600u, 16u, 4u, 2u, 0u);
    CHECK(qs_ld32(0x600u) == 0x12345678u && qs_ld32(0x604u) == 0x9abcdef0u);

    qs_cpu_reset(&c);
    c.vfp[0] = 0xffu; c.vfp[1] = 0x00u;
    c.vfp[8] = 0x01u; c.vfp[9] = 0x01u;
    qs_neon_i3(&c, 2u, 0u, 1u, 1u, 0u, 0u);
    CHECK(c.vfp[16] == 0x00u && c.vfp[17] == 0x01u);
    qs_neon_b3(&c, 3u, 0u, 1u, 3u, 0u);
    CHECK(c.vfp[24] == 0xfeu && c.vfp[25] == 0x00u);
    qs_cpu_reset(&c);
    c.vfp[0] = 0x00u; c.vfp[1] = 0x00u; c.vfp[2] = 0x80u; c.vfp[3] = 0x3fu; /* 1.0f */
    c.vfp[8] = 0x00u; c.vfp[9] = 0x00u; c.vfp[10] = 0x00u; c.vfp[11] = 0x40u; /* 2.0f */
    qs_neon_f3(&c, 2u, 0u, 1u, 2u, 0u);
    CHECK(c.vfp[16] == 0x00u && c.vfp[19] == 0x40u); /* 2.0f */

    qs_cpu_reset(&c);
    c.r[2] = 0x7f802010u;
    c.r[3] = 0x0101e005u;
    c.r[5] = 0xaabbccddu;
    qs_arm_parallel(&c, 1u, 2u, 3u, 0u, 2u);
    CHECK(c.r[1] == 0x80810015u && c.ge == 0xbu);
    qs_arm_sel(&c, 4u, 1u, 5u);
    CHECK(c.r[4] == 0x80bb0015u);

    qs_cpu_reset(&c);
    c.r[2] = 0x7f802010u;
    c.r[3] = 0x0101e005u;
    c.ge = 0xau;
    qs_arm_parallel(&c, 1u, 2u, 3u, 1u, 2u);
    CHECK(c.r[1] == 0x7f810015u && c.q == 1u && c.ge == 0xau);
    qs_arm_parallel(&c, 4u, 2u, 3u, 4u, 3u);
    CHECK(c.r[4] == 0x7e7f000bu && c.q == 1u && c.ge == 0xau);

    qs_cpu_reset(&c);
    c.vfp[0] = 0xffu;
    c.vfp[8] = 0x01u;
    qs_neon_hqaddsub(&c, 2u, 0u, 1u, 1u, 2u, 1u, 0u);
    CHECK(c.vfp[16] == 0xffu && c.q == 1u);
    qs_cpu_reset(&c);
    c.vfp[0] = 0x00u; c.vfp[1] = 0x40u; /* 0x4000 (s16) */
    c.vfp[8] = 0x00u; c.vfp[9] = 0x40u;
    qs_neon_qdmulh(&c, 2u, 0u, 1u, 2u, 0u, 0u);
    CHECK(c.vfp[16] == 0x00u && c.vfp[17] == 0x20u);
    qs_cpu_reset(&c);
    c.vfp[0] = 0x80u;
    qs_neon_qnegabs_i(&c, 2u, 0u, 1u, 0u, 0u);
    CHECK(c.vfp[16] == 0x7fu && c.q == 1u);

    CHECK(qs_ror32(0x12345678u, 8u) == 0x78123456u);
    qs_cpu_reset(&c);
    c.vfp[8 * 8 + 0] = 0x11u; c.vfp[8 * 8 + 1] = 0x22u;
    c.vfp[8 * 8 + 2] = 0x33u; c.vfp[8 * 8 + 3] = 0x44u;
    c.vfp[8 * 8 + 4] = 0x55u; c.vfp[8 * 8 + 5] = 0x66u;
    c.vfp[8 * 8 + 6] = 0x77u; c.vfp[8 * 8 + 7] = 0x88u;
    qs_neon_vrev(&c, 2u, 8u, 1u, 32u, 0u);
    CHECK(c.vfp[16 + 0] == 0x44u && c.vfp[16 + 3] == 0x11u);
    CHECK(c.vfp[16 + 4] == 0x88u && c.vfp[16 + 7] == 0x55u);
    qs_neon_vmvn(&c, 4u, 8u, 0u);
    CHECK(c.vfp[32 + 0] == 0xeeu && c.vfp[32 + 7] == 0x77u);
    qs_cpu_reset(&c);
    c.vfp[8 * 8 + 4] = 0x34u; c.vfp[8 * 8 + 5] = 0x12u;
    qs_neon_vdup(&c, 3u, 8u, 16u, 2u, 0u);
    CHECK(c.vfp[24 + 0] == 0x34u && c.vfp[24 + 1] == 0x12u);
    CHECK(c.vfp[24 + 6] == 0x34u && c.vfp[24 + 7] == 0x12u);

    /* VMOVL reads the full 64-bit source before writing the Q destination:
       in-place (Vd == Vm) and upper-half source (Vd == Vm-1) must not clobber lanes. */
    qs_cpu_reset(&c);
    c.vfp[16 * 8 + 0] = 0x01u; c.vfp[16 * 8 + 1] = 0x00u;
    c.vfp[16 * 8 + 2] = 0x02u; c.vfp[16 * 8 + 3] = 0x00u;
    c.vfp[16 * 8 + 4] = 0x03u; c.vfp[16 * 8 + 5] = 0x00u;
    c.vfp[16 * 8 + 6] = 0x04u; c.vfp[16 * 8 + 7] = 0x00u;
    qs_neon_vmovl(&c, 16u, 16u, 2u, 1u);
    CHECK(c.vfp[16 * 8 + 0] == 0x01u && c.vfp[16 * 8 + 1] == 0x00u &&
          c.vfp[16 * 8 + 2] == 0x00u && c.vfp[16 * 8 + 3] == 0x00u);
    CHECK(c.vfp[16 * 8 + 4] == 0x02u && c.vfp[16 * 8 + 12] == 0x04u);
    CHECK(c.vfp[16 * 8 + 8] == 0x03u && c.vfp[16 * 8 + 9] == 0x00u);
    qs_cpu_reset(&c);
    c.vfp[19 * 8 + 0] = 0x05u; c.vfp[19 * 8 + 1] = 0x00u;
    c.vfp[19 * 8 + 2] = 0x06u; c.vfp[19 * 8 + 3] = 0x00u;
    c.vfp[19 * 8 + 4] = 0x07u; c.vfp[19 * 8 + 5] = 0x00u;
    c.vfp[19 * 8 + 6] = 0xf8u; c.vfp[19 * 8 + 7] = 0xffu;
    qs_neon_vmovl(&c, 18u, 19u, 2u, 0u);
    CHECK(c.vfp[18 * 8 + 0] == 0x05u && c.vfp[18 * 8 + 4] == 0x06u);
    CHECK(c.vfp[18 * 8 + 8] == 0x07u && c.vfp[18 * 8 + 9] == 0x00u);
    CHECK(c.vfp[18 * 8 + 12] == 0xf8u && c.vfp[18 * 8 + 13] == 0xffu &&
          c.vfp[18 * 8 + 14] == 0xffu && c.vfp[18 * 8 + 15] == 0xffu);

    qs_ws(&c, 0, 3.75f);
    CHECK(qs_s(&c, 0) == 3.75f);
    qs_wd(&c, 1, -2.5);
    CHECK(qs_d(&c, 1) == -2.5);

    c.fpscr = 0x01C00000u;
    c.n = 1; c.z = 0; c.c = 1; c.v = 0;
    qs_vcmpf(&c, 1.0f, 1.0f);
    CHECK(c.fpscr == 0x61C00000u);
    CHECK(c.n == 1 && c.z == 0 && c.c == 1 && c.v == 0);
    CHECK(qs_fpscr_read(&c) == 0x61C00000u);
    qs_vcmpf(&c, float_from_bits(0x7fc00000u), 1.0f);
    CHECK(c.fpscr == 0x31C00000u);
    CHECK(c.n == 1 && c.z == 0 && c.c == 1 && c.v == 0);
    qs_vcmpd(&c, 2.0, 1.0);
    CHECK(c.fpscr == 0x21C00000u);
    qs_vcmpd(&c, 1.0, 2.0);
    CHECK(c.fpscr == 0x81C00000u);

    if (argc > 1) {
        static QsSymbol syms[8];
        int n = qs_crash_load_map(argv[1], syms, 8);
        CHECK(n == 3);
        CHECK(qs_crash_format(syms, n, 0x5014u, out, (int)sizeof out) == 0);
        CHECK(strstr(out, "qs_fn_5000+0x14") != NULL);
        CHECK(strstr(out, "[shard_000]") != NULL);
        CHECK(qs_crash_format(syms, n, 0x5100u, out, (int)sizeof out) == 0);
        CHECK(strstr(out, "qs_fn_5100+0x0") != NULL);
        CHECK(qs_crash_format(syms, n, 0x4000u, out, (int)sizeof out) == -1);
    } else {
        QsSymbol syms[2];
        memset(syms, 0, sizeof syms);
        syms[0].va = 0x5000u;
        strcpy(syms[0].symbol, "qs_fn_5000");
        strcpy(syms[0].shard, "shard_000");
        CHECK(qs_crash_format(syms, 1, 0x5002u, out, (int)sizeof out) == 0);
        CHECK(strstr(out, "qs_fn_5000+0x2") != NULL);
    }

    if (failures != 0) {
        fprintf(stderr, "qs_runtime_tests: %d failure(s)\n", failures);
        return 1;
    }
    printf("qs_runtime_tests: OK\n");
    return 0;
}
