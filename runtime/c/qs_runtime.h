/* Quarkstar runtime core (Phase 3 scaffold).
 * Strict-FP guest CPU helpers shared by lifted shards and the host.
 * Original code; no game data. See AGENTS.md D-004/D-005 and ADR-0003.
 */
#ifndef QS_RUNTIME_H
#define QS_RUNTIME_H

#include <stdint.h>

#define QS_ARENA_SIZE (64u * 1024u)

typedef struct QsCpu {
    uint32_t r[16];
    uint8_t n, z, c, v;
    uint8_t vfp[128]; /* s0-s31 / d0-d15, little-endian */
} QsCpu;

typedef void (*QsFn)(QsCpu *cpu);

extern uint8_t qs_arena[QS_ARENA_SIZE];

void qs_cpu_reset(QsCpu *cpu);
void qs_nz(QsCpu *c, uint32_t x);
uint32_t qs_add(QsCpu *c, uint32_t a, uint32_t b, uint32_t cin);
uint32_t qs_ld32(uint32_t addr);
void qs_st32(uint32_t addr, uint32_t v);
float qs_s(QsCpu *c, uint32_t n);
void qs_ws(QsCpu *c, uint32_t n, float f);
double qs_d(QsCpu *c, uint32_t n);
void qs_wd(QsCpu *c, uint32_t n, double d);
void qs_vcmpf(QsCpu *c, float a, float b);
void qs_vcmpd(QsCpu *c, double a, double b);
uint32_t qs_arena_cksum(void);

#endif
