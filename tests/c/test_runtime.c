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

    qs_ws(&c, 0, 3.75f);
    CHECK(qs_s(&c, 0) == 3.75f);
    qs_wd(&c, 1, -2.5);
    CHECK(qs_d(&c, 1) == -2.5);

    qs_vcmpf(&c, 1.0f, 1.0f);
    CHECK(c.n == 0 && c.z == 1 && c.c == 1 && c.v == 0);
    qs_vcmpf(&c, float_from_bits(0x7fc00000u), 1.0f);
    CHECK(c.n == 0 && c.z == 0 && c.c == 1 && c.v == 1);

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
