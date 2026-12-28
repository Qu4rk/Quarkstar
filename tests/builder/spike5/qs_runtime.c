/* Synthetic Spike 5 runtime library implementation (original test fixture). */
#include "qs_runtime.h"
#include <string.h>

uint8_t qs_mem[65536];

void qs_nz(QsCpu *c, uint32_t x) {
    c->n = (uint8_t)((x >> 31) & 1u);
    c->z = (uint8_t)(x == 0u);
}
uint32_t qs_add(QsCpu *c, uint32_t a, uint32_t b, uint32_t cin) {
    uint64_t s = (uint64_t)a + (uint64_t)b + (uint64_t)cin;
    uint32_t res = (uint32_t)s;
    c->n = (uint8_t)((res >> 31) & 1u);
    c->z = (uint8_t)(res == 0u);
    c->c = (uint8_t)((s >> 32) & 1u);
    c->v = (uint8_t)(((((a & 0x7fffffffu) + (b & 0x7fffffffu) + cin) >> 31) ^ c->c) & 1u);
    return res;
}
uint32_t qs_ld32(uint32_t a) {
    return (uint32_t)qs_mem[a] | ((uint32_t)qs_mem[a + 1] << 8) |
           ((uint32_t)qs_mem[a + 2] << 16) | ((uint32_t)qs_mem[a + 3] << 24);
}
void qs_st32(uint32_t a, uint32_t v) {
    qs_mem[a] = (uint8_t)(v & 0xffu);
    qs_mem[a + 1] = (uint8_t)((v >> 8) & 0xffu);
    qs_mem[a + 2] = (uint8_t)((v >> 16) & 0xffu);
    qs_mem[a + 3] = (uint8_t)((v >> 24) & 0xffu);
}
float qs_s(QsCpu *c, uint32_t n) { float f; memcpy(&f, &c->vfp[n * 4], 4); return f; }
void qs_ws(QsCpu *c, uint32_t n, float f) { memcpy(&c->vfp[n * 4], &f, 4); }
double qs_d(QsCpu *c, uint32_t n) { double d; memcpy(&d, &c->vfp[n * 8], 8); return d; }
void qs_wd(QsCpu *c, uint32_t n, double d) { memcpy(&c->vfp[n * 8], &d, 8); }
void qs_vcmpf(QsCpu *c, float a, float b) {
    if (a != a || b != b) { c->n = 0; c->z = 0; c->c = 1; c->v = 1; }
    else if (a == b)      { c->n = 0; c->z = 1; c->c = 1; c->v = 0; }
    else if (a > b)       { c->n = 0; c->z = 0; c->c = 1; c->v = 0; }
    else                  { c->n = 1; c->z = 0; c->c = 0; c->v = 0; }
}
void qs_vcmpd(QsCpu *c, double a, double b) {
    if (a != a || b != b) { c->n = 0; c->z = 0; c->c = 1; c->v = 1; }
    else if (a == b)      { c->n = 0; c->z = 1; c->c = 1; c->v = 0; }
    else if (a > b)       { c->n = 0; c->z = 0; c->c = 1; c->v = 0; }
    else                  { c->n = 1; c->z = 0; c->c = 0; c->v = 0; }
}
void qs_mem_poke(uint32_t addr, uint32_t v) { qs_st32(addr, v); }
uint32_t qs_mem_peek(uint32_t addr) { return qs_ld32(addr); }
uint32_t qs_mem_cksum(void) {
    uint32_t h = 0x811c9dc5u;
    for (uint32_t i = 0; i < (uint32_t)sizeof(qs_mem); i++) {
        h ^= qs_mem[i];
        h *= 0x01000193u;
    }
    return h;
}
int qs_preempt(QsCpu *c, uint32_t resume_pc) {
    (void)c;
    (void)resume_pc;
    return 0;
}
