/* Synthetic Spike 5 runtime library header (original test fixture; no game code). */
#ifndef QS_RUNTIME_H
#define QS_RUNTIME_H
#include <stdint.h>

typedef struct {
    uint32_t r[16];
    uint8_t n, z, c, v;
    uint8_t vfp[128];
} QsCpu;

extern uint8_t qs_mem[65536];

void qs_nz(QsCpu *c, uint32_t x);
uint32_t qs_add(QsCpu *c, uint32_t a, uint32_t b, uint32_t cin);
uint32_t qs_ld32(uint32_t a);
void qs_st32(uint32_t a, uint32_t v);
float qs_s(QsCpu *c, uint32_t n);
void qs_ws(QsCpu *c, uint32_t n, float f);
double qs_d(QsCpu *c, uint32_t n);
void qs_wd(QsCpu *c, uint32_t n, double d);
void qs_vcmpf(QsCpu *c, float a, float b);
void qs_vcmpd(QsCpu *c, double a, double b);
void qs_mem_poke(uint32_t addr, uint32_t v);
uint32_t qs_mem_peek(uint32_t addr);
uint32_t qs_mem_cksum(void);
int qs_preempt(QsCpu *c, uint32_t resume_pc);
#endif
