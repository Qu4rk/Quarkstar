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
    uint8_t n, z, c, v, ge, q;
    uint32_t fpscr; /* FPSCR control/exception bits (NZCV and QC live in flags) */
    uint8_t vfp[256]; /* s0-s31 / d0-d31, little-endian */
    uint32_t excl_addr; /* guest exclusive-monitor reservation */
    uint8_t excl_valid;
} QsCpu;

typedef void (*QsFn)(QsCpu *cpu);

extern uint8_t qs_arena[QS_ARENA_SIZE];

void qs_cpu_reset(QsCpu *cpu);
uint32_t qs_fpscr_read(const QsCpu *c);
void qs_fpscr_write(QsCpu *c, uint32_t w);
void qs_nz(QsCpu *c, uint32_t x);
uint32_t qs_add(QsCpu *c, uint32_t a, uint32_t b, uint32_t cin);
uint32_t qs_ld32(uint32_t addr);
void qs_st32(uint32_t addr, uint32_t v);
uint32_t qs_ld8(uint32_t addr);
uint32_t qs_ld8s(uint32_t addr);
void qs_st8(uint32_t addr, uint32_t v);
uint32_t qs_ld16(uint32_t addr);
uint32_t qs_ld16s(uint32_t addr);
void qs_st16(uint32_t addr, uint32_t v);
uint32_t qs_lsls_reg(QsCpu *c, uint32_t v, uint32_t shift);
uint32_t qs_lsrs_reg(QsCpu *c, uint32_t v, uint32_t shift);
uint32_t qs_asrs_reg(QsCpu *c, uint32_t v, uint32_t shift);
uint32_t qs_rors_reg(QsCpu *c, uint32_t v, uint32_t shift);
uint32_t qs_shift_c(uint32_t v, uint32_t type, uint32_t amt, uint32_t cin, uint32_t *cout);
uint32_t qs_shift_reg(QsCpu *c, uint32_t type, uint32_t v, uint32_t amt, uint32_t setflags);
uint32_t qs_excl_load(QsCpu *c, uint32_t addr, uint32_t size);
uint32_t qs_excl_store(QsCpu *c, uint32_t addr, uint32_t v, uint32_t size);
void qs_excl_load8(QsCpu *c, uint32_t addr, uint32_t *lo, uint32_t *hi);
uint32_t qs_excl_store8(QsCpu *c, uint32_t addr, uint32_t lo, uint32_t hi);
uint32_t qs_sx8(uint32_t v);
uint32_t qs_sx16(uint32_t v);
uint32_t qs_rev32(uint32_t v);
uint32_t qs_rev16(uint32_t v);
uint32_t qs_rbit(uint32_t v);
uint32_t qs_revsh(uint32_t v);
void qs_vfp_mem(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t elem, uint32_t count, uint32_t load);
void qs_neon_i3(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t kind, uint32_t q);
void qs_neon_f3(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t kind, uint32_t q);
void qs_neon_b3(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t kind, uint32_t q);
void qs_neon_cvt(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t q);
void qs_neon_imm(QsCpu *c, uint32_t vd, uint32_t cmode, uint32_t opbit, uint32_t imm8, uint32_t q);
void qs_neon_lane(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t eb, uint32_t index, uint32_t load);
void qs_neon_vmovl(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t nb_in, uint32_t is_unsigned);
void qs_neon_negabs(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t width, uint32_t q);
void qs_arm_parallel(QsCpu *c, uint32_t rd, uint32_t rn, uint32_t rm, uint32_t kind, uint32_t shape);
void qs_arm_sel(QsCpu *c, uint32_t rd, uint32_t rn, uint32_t rm);
void qs_neon_hqaddsub(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t kind, uint32_t is_unsigned, uint32_t q);
void qs_neon_minmax_i(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t is_min, uint32_t is_unsigned, uint32_t q);
void qs_neon_qdmulh(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t round, uint32_t q);
void qs_neon_qdmulh_scalar(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t lane, uint32_t round, uint32_t q);
void qs_neon_qnegabs_i(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t width, uint32_t is_neg, uint32_t q);
void qs_neon_fminmax(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t is_min, uint32_t q);
void qs_neon_shiftimm(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t q, uint32_t kind, uint32_t width, uint32_t imm, uint32_t uns);
void qs_vld1_multi(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t count);
void qs_vst1_multi(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t count);
float qs_s(QsCpu *c, uint32_t n);
void qs_ws(QsCpu *c, uint32_t n, float f);
double qs_d(QsCpu *c, uint32_t n);
void qs_wd(QsCpu *c, uint32_t n, double d);
void qs_vcmpf(QsCpu *c, float a, float b);
void qs_vcmpd(QsCpu *c, double a, double b);
float qs_vaddf(float a, float b);
float qs_vsubf(float a, float b);
float qs_vmulf(float a, float b);
float qs_vnmulf(float a, float b);
float qs_vdivf(float a, float b);
double qs_vaddd(double a, double b);
double qs_vsubd(double a, double b);
double qs_vmuld(double a, double b);
double qs_vnmuld(double a, double b);
double qs_vdivd(double a, double b);
float qs_vsqrtf(float a);
double qs_vsqrtd(double a);
void qs_vneg_f32(QsCpu *c, uint32_t vd, uint32_t vm);
void qs_vabs_f32(QsCpu *c, uint32_t vd, uint32_t vm);
void qs_vneg_f64(QsCpu *c, uint32_t vd, uint32_t vm);
void qs_vabs_f64(QsCpu *c, uint32_t vd, uint32_t vm);
void qs_vcvt_scalar(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind);
uint32_t qs_vfp_get_lane(QsCpu *c, uint32_t vd, uint32_t idx, uint32_t bytes);
void qs_vfp_set_lane(QsCpu *c, uint32_t vd, uint32_t idx, uint32_t bytes, uint32_t val);
void qs_vdup_core(QsCpu *c, uint32_t vd, uint32_t val, uint32_t bits, uint32_t q);
uint32_t qs_arena_cksum(void);

#endif
