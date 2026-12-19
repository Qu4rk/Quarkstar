/* Quarkstar runtime core implementation (Phase 3 scaffold).
 * Original code; strict FP semantics; bounds-checked guest arena.
 */
#include "qs_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t qs_arena[QS_ARENA_SIZE];

static void qs_mem_fault(uint32_t addr) {
    fprintf(stderr, "QS_FAULT MEM addr=0x%08x\n", (unsigned)addr);
    abort();
}

void qs_cpu_reset(QsCpu *cpu) { memset(cpu, 0, sizeof *cpu); }

void qs_nz(QsCpu *c, uint32_t x) {
    c->n = (uint8_t)((x >> 31) & 1u);
    c->z = (uint8_t)(x == 0u);
}

uint32_t qs_add(QsCpu *c, uint32_t a, uint32_t b, uint32_t cin) {
    uint64_t s = (uint64_t)a + (uint64_t)b + (uint64_t)cin;
    uint32_t res = (uint32_t)s;
    uint32_t cin31 = ((a & 0x7fffffffu) + (b & 0x7fffffffu) + cin) >> 31;
    c->n = (uint8_t)((res >> 31) & 1u);
    c->z = (uint8_t)(res == 0u);
    c->c = (uint8_t)((s >> 32) & 1u);
    c->v = (uint8_t)((cin31 ^ c->c) & 1u);
    return res;
}

uint32_t qs_ld32(uint32_t addr) {
    if (addr > QS_ARENA_SIZE - 4u) qs_mem_fault(addr);
    const uint8_t *p = qs_arena + addr;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

void qs_st32(uint32_t addr, uint32_t v) {
    if (addr > QS_ARENA_SIZE - 4u) qs_mem_fault(addr);
    uint8_t *p = qs_arena + addr;
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void qs_check_vfp(uint32_t byte_off, uint32_t width) {
    if (byte_off > (uint32_t)sizeof(((QsCpu *)0)->vfp) - width) qs_mem_fault(byte_off);
}

float qs_s(QsCpu *c, uint32_t n) {
    float f;
    uint32_t off = n * 4u;
    qs_check_vfp(off, 4u);
    memcpy(&f, &c->vfp[off], 4);
    return f;
}

void qs_ws(QsCpu *c, uint32_t n, float f) {
    uint32_t off = n * 4u;
    qs_check_vfp(off, 4u);
    memcpy(&c->vfp[off], &f, 4);
}

double qs_d(QsCpu *c, uint32_t n) {
    double d;
    uint32_t off = n * 8u;
    qs_check_vfp(off, 8u);
    memcpy(&d, &c->vfp[off], 8);
    return d;
}

void qs_wd(QsCpu *c, uint32_t n, double d) {
    uint32_t off = n * 8u;
    qs_check_vfp(off, 8u);
    memcpy(&c->vfp[off], &d, 8);
}

void qs_vcmpf(QsCpu *c, float a, float b) {
    if (a != a || b != b) {
        c->n = 0; c->z = 0; c->c = 1; c->v = 1;
    } else if (a == b) {
        c->n = 0; c->z = 1; c->c = 1; c->v = 0;
    } else if (a > b) {
        c->n = 0; c->z = 0; c->c = 1; c->v = 0;
    } else {
        c->n = 1; c->z = 0; c->c = 0; c->v = 0;
    }
}

void qs_vcmpd(QsCpu *c, double a, double b) {
    if (a != a || b != b) {
        c->n = 0; c->z = 0; c->c = 1; c->v = 1;
    } else if (a == b) {
        c->n = 0; c->z = 1; c->c = 1; c->v = 0;
    } else if (a > b) {
        c->n = 0; c->z = 0; c->c = 1; c->v = 0;
    } else {
        c->n = 1; c->z = 0; c->c = 0; c->v = 0;
    }
}

uint32_t qs_arena_cksum(void) {
    uint32_t h = 0x811c9dc5u;
    for (uint32_t i = 0; i < QS_ARENA_SIZE; i++) {
        h ^= qs_arena[i];
        h *= 0x01000193u;
    }
    return h;
}
