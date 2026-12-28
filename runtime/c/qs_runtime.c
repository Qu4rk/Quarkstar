/* Quarkstar runtime core implementation (Phase 3 scaffold).
 * Original code; strict FP semantics; bounds-checked guest arena.
 */
#include "qs_runtime.h"
#include "qs_loader.h"

#include <math.h>
#include <stdio.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#include <stdlib.h>
#include <string.h>

static void qs_watch_store(const char *tag, uint32_t addr, uint32_t nhint, void *caller, uint32_t a, uint32_t b);
static void qs_watch_load(const char *tag, uint32_t addr, uint32_t nhint, uint32_t val, void *caller);
static void *qs_ret_addr(void);

#define QS_FPSCR_CTRL_MASK 0x07FF9F9Fu
#define QS_FPSCR_NZCV_MASK 0xF0000000u

uint8_t qs_arena[QS_ARENA_SIZE];

static QsGuestMemory *qs_bound_memory = NULL;
static QsGuestFaultHook qs_fault_hook = NULL;
static void *qs_fault_user = NULL;
static uint32_t qs_fault_count = 0;

void qs_guest_bind_memory(QsGuestMemory *mem) { qs_bound_memory = mem; }
void qs_guest_unbind_memory(void) { qs_bound_memory = NULL; }
void qs_guest_set_fault_hook(QsGuestFaultHook hook, void *user) {
    qs_fault_hook = hook;
    qs_fault_user = user;
}
uint32_t qs_guest_fault_count(void) { return qs_fault_count; }

static void qs_fault(uint32_t addr, int is_write) {
    qs_fault_count++;
    if (qs_fault_hook != NULL) {
        qs_fault_hook(qs_fault_user, addr, is_write);
    }
    fprintf(stderr, "QS_FAULT MEM %s addr=0x%08x\n", is_write ? "W" : "R",
            (unsigned)addr);
    abort();
}

#define qs_mem_fault(addr) qs_fault((uint32_t)(addr), 0)

void qs_cpu_reset(QsCpu *cpu) { memset(cpu, 0, sizeof *cpu); }

uint32_t qs_fpscr_read(const QsCpu *c) {
    return (c->fpscr & (QS_FPSCR_CTRL_MASK | QS_FPSCR_NZCV_MASK)) |
           ((uint32_t)(c->q & 1u) << 27);
}

void qs_fpscr_write(QsCpu *c, uint32_t w) {
    c->fpscr = w & (QS_FPSCR_CTRL_MASK | QS_FPSCR_NZCV_MASK);
    c->q = (uint8_t)((w >> 27) & 1u);
}

static uint32_t qs_preempt_interval;
static uint32_t qs_preempt_count;

void qs_preempt_set(uint32_t interval) {
    qs_preempt_interval = interval;
    qs_preempt_count = interval;
}

int qs_preempt(QsCpu *c, uint32_t resume_pc) {
    if (qs_preempt_count == 0u) {
        return 0;
    }
    qs_preempt_count--;
    if (qs_preempt_count != 0u) {
        return 0;
    }
    qs_preempt_count = qs_preempt_interval;
    if (c != NULL) {
        c->r[15] = resume_pc;
    }
    return 1;
}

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
    if (qs_bound_memory != NULL) {
        uint32_t v = 0;
        if (qs_mem_read32(qs_bound_memory, addr, &v) != QS_OK) qs_fault(addr, 0);
        qs_watch_load("ld32", addr, 4u, v, qs_ret_addr());
        return v;
    }
    if (addr > QS_ARENA_SIZE - 4u) qs_fault(addr, 0);
    {
        const uint8_t *p = qs_arena + addr;
        uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
                     ((uint32_t)p[3] << 24);
        qs_watch_load("ld32", addr, 4u, v, qs_ret_addr());
        return v;
    }
}

void qs_st32(uint32_t addr, uint32_t v) {
    qs_watch_store("st32", addr, 4u, qs_ret_addr(), v, 0u);
    if (qs_bound_memory != NULL) {
        if (qs_mem_write32(qs_bound_memory, addr, v) != QS_OK) qs_fault(addr, 1);
        return;
    }
    if (addr > QS_ARENA_SIZE - 4u) qs_fault(addr, 1);
    uint8_t *p = qs_arena + addr;
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

uint32_t qs_ld8(uint32_t addr) {
    if (qs_bound_memory != NULL) {
        uint32_t v = 0;
        if (qs_mem_read8(qs_bound_memory, addr, &v) != QS_OK) qs_fault(addr, 0);
        qs_watch_load("ld8", addr, 1u, v, qs_ret_addr());
        return v;
    }
    if (addr >= QS_ARENA_SIZE) qs_fault(addr, 0);
    {
        uint32_t v = (uint32_t)qs_arena[addr];
        qs_watch_load("ld8", addr, 1u, v, qs_ret_addr());
        return v;
    }
}

uint32_t qs_ld8s(uint32_t addr) {
    return qs_sx8(qs_ld8(addr));
}

void qs_st8(uint32_t addr, uint32_t v) {
    qs_watch_store("st8", addr, 1u, qs_ret_addr(), v, 0u);
    if (qs_bound_memory != NULL) {
        if (qs_mem_write8(qs_bound_memory, addr, v) != QS_OK) qs_fault(addr, 1);
        return;
    }
    if (addr >= QS_ARENA_SIZE) qs_fault(addr, 1);
    qs_arena[addr] = (uint8_t)(v & 0xffu);
}

uint32_t qs_ld16(uint32_t addr) {
    if (qs_bound_memory != NULL) {
        uint32_t v = 0;
        if (qs_mem_read16(qs_bound_memory, addr, &v) != QS_OK) qs_fault(addr, 0);
        qs_watch_load("ld16", addr, 2u, v, qs_ret_addr());
        return v;
    }
    if (addr > QS_ARENA_SIZE - 2u) qs_fault(addr, 0);
    {
        uint32_t v = (uint32_t)qs_arena[addr] | ((uint32_t)qs_arena[addr + 1] << 8);
        qs_watch_load("ld16", addr, 2u, v, qs_ret_addr());
        return v;
    }
}

uint32_t qs_ld16s(uint32_t addr) {
    return qs_sx16(qs_ld16(addr));
}

void qs_st16(uint32_t addr, uint32_t v) {
    qs_watch_store("st16", addr, 2u, qs_ret_addr(), v, 0u);
    if (qs_bound_memory != NULL) {
        if (qs_mem_write16(qs_bound_memory, addr, v) != QS_OK) qs_fault(addr, 1);
        return;
    }
    if (addr > QS_ARENA_SIZE - 2u) qs_fault(addr, 1);
    qs_arena[addr] = (uint8_t)(v & 0xffu);
    qs_arena[addr + 1] = (uint8_t)((v >> 8) & 0xffu);
}

uint32_t qs_lsls_reg(QsCpu *c, uint32_t v, uint32_t shift) {
    uint32_t r;
    shift &= 0xffu;
    if (shift == 0u) {
        r = v;
    } else if (shift < 32u) {
        c->c = (uint8_t)((v >> (32u - shift)) & 1u);
        r = v << shift;
    } else if (shift == 32u) {
        c->c = (uint8_t)(v & 1u);
        r = 0u;
    } else {
        c->c = 0;
        r = 0u;
    }
    qs_nz(c, r);
    return r;
}

uint32_t qs_lsrs_reg(QsCpu *c, uint32_t v, uint32_t shift) {
    uint32_t r;
    shift &= 0xffu;
    if (shift == 0u) {
        r = v;
    } else if (shift < 32u) {
        c->c = (uint8_t)((v >> (shift - 1u)) & 1u);
        r = v >> shift;
    } else if (shift == 32u) {
        c->c = (uint8_t)((v >> 31) & 1u);
        r = 0u;
    } else {
        c->c = 0;
        r = 0u;
    }
    qs_nz(c, r);
    return r;
}

uint32_t qs_asrs_reg(QsCpu *c, uint32_t v, uint32_t shift) {
    uint32_t r;
    shift &= 0xffu;
    if (shift == 0u) {
        r = v;
    } else {
        uint32_t sign = (v >> 31) & 1u;
        if (shift < 32u) {
            c->c = (uint8_t)((v >> (shift - 1u)) & 1u);
            r = (v >> shift) | (sign ? (0xffffffffu << (32u - shift)) : 0u);
        } else {
            c->c = (uint8_t)sign;
            r = sign ? 0xffffffffu : 0u;
        }
    }
    qs_nz(c, r);
    return r;
}

uint32_t qs_rors_reg(QsCpu *c, uint32_t v, uint32_t shift) {
    uint32_t r;
    shift &= 0xffu;
    if (shift == 0u) {
        r = v;
    } else {
        uint32_t amount = shift & 31u;
        if (amount == 0u) {
            r = v;
            c->c = (uint8_t)((v >> 31) & 1u);
        } else {
            r = (v >> amount) | (v << (32u - amount));
            c->c = (uint8_t)((r >> 31) & 1u);
        }
    }
    qs_nz(c, r);
    return r;
}

uint32_t qs_shift_c(uint32_t v, uint32_t type, uint32_t amt, uint32_t cin, uint32_t *cout) {
    uint32_t res, c;
    if (type == 0u) {
        if (amt == 0u) {
            res = v;
            c = cin & 1u;
        } else {
            res = v << amt;
            c = (v >> (32u - amt)) & 1u;
        }
    } else if (type == 1u) {
        if (amt == 0u) {
            res = 0u;
            c = (v >> 31) & 1u;
        } else {
            res = v >> amt;
            c = (v >> (amt - 1u)) & 1u;
        }
    } else if (type == 2u) {
        uint32_t sign = (v >> 31) & 1u;
        if (amt == 0u) {
            res = sign ? 0xffffffffu : 0u;
            c = sign;
        } else {
            res = (v >> amt) | (sign ? (0xffffffffu << (32u - amt)) : 0u);
            c = (v >> (amt - 1u)) & 1u;
        }
    } else {
        if (amt == 0u) {
            res = ((cin & 1u) << 31) | (v >> 1);
            c = v & 1u;
        } else {
            res = (v >> amt) | (v << (32u - amt));
            c = (res >> 31) & 1u;
        }
    }
    *cout = c;
    return res;
}

uint32_t qs_shift_reg(QsCpu *c, uint32_t type, uint32_t v, uint32_t amt, uint32_t setflags) {
    uint32_t res, carry = c->c;
    amt &= 0xffu;
    if (type == 0u) {
        if (amt == 0u) {
            res = v;
        } else if (amt < 32u) {
            carry = (v >> (32u - amt)) & 1u;
            res = v << amt;
        } else if (amt == 32u) {
            carry = v & 1u;
            res = 0u;
        } else {
            carry = 0u;
            res = 0u;
        }
    } else if (type == 1u) {
        if (amt == 0u) {
            res = v;
        } else if (amt < 32u) {
            carry = (v >> (amt - 1u)) & 1u;
            res = v >> amt;
        } else if (amt == 32u) {
            carry = (v >> 31) & 1u;
            res = 0u;
        } else {
            carry = 0u;
            res = 0u;
        }
    } else if (type == 2u) {
        uint32_t sign = (v >> 31) & 1u;
        if (amt == 0u) {
            res = v;
        } else if (amt < 32u) {
            carry = (v >> (amt - 1u)) & 1u;
            res = (v >> amt) | (sign ? (0xffffffffu << (32u - amt)) : 0u);
        } else {
            carry = sign;
            res = sign ? 0xffffffffu : 0u;
        }
    } else {
        if (amt == 0u) {
            res = v;
        } else if ((amt & 31u) == 0u) {
            res = v;
            carry = (v >> 31) & 1u;
        } else {
            uint32_t a = amt & 31u;
            res = (v >> a) | (v << (32u - a));
            carry = (res >> 31) & 1u;
        }
    }
    if (setflags) {
        c->c = (uint8_t)(carry & 1u);
        qs_nz(c, res);
    }
    return res;
}

static void qs_check_vfp(uint32_t byte_off, uint32_t width) {
    if (byte_off > (uint32_t)sizeof(((QsCpu *)0)->vfp) - width) qs_fault(byte_off, 0);
}

uint32_t qs_excl_load(QsCpu *c, uint32_t addr, uint32_t size) {
    c->excl_addr = addr;
    c->excl_valid = 1;
    if (size == 1u) return qs_ld8(addr);
    if (size == 2u) return qs_ld16(addr);
    return qs_ld32(addr);
}

uint32_t qs_excl_store(QsCpu *c, uint32_t addr, uint32_t v, uint32_t size) {
    int ok = c->excl_valid && c->excl_addr == addr;
    c->excl_valid = 0;
    if (!ok) return 1u;
    if (size == 1u) qs_st8(addr, v);
    else if (size == 2u) qs_st16(addr, v);
    else qs_st32(addr, v);
    return 0u;
}

void qs_excl_load8(QsCpu *c, uint32_t addr, uint32_t *lo, uint32_t *hi) {
    c->excl_addr = addr;
    c->excl_valid = 1;
    *lo = qs_ld32(addr);
    *hi = qs_ld32(addr + 4u);
}

uint32_t qs_excl_store8(QsCpu *c, uint32_t addr, uint32_t lo, uint32_t hi) {
    int ok = c->excl_valid && c->excl_addr == addr;
    c->excl_valid = 0;
    if (!ok) return 1u;
    qs_st32(addr, lo);
    qs_st32(addr + 4u, hi);
    return 0u;
}

uint32_t qs_sx8(uint32_t v) {
    uint32_t b = v & 0xffu;
    return (b & 0x80u) ? (b | 0xffffff00u) : b;
}

uint32_t qs_sx16(uint32_t v) {
    uint32_t h = v & 0xffffu;
    return (h & 0x8000u) ? (h | 0xffff0000u) : h;
}

uint32_t qs_rev32(uint32_t v) {
    return (v >> 24) | ((v >> 8) & 0x0000ff00u) | ((v << 8) & 0x00ff0000u) | (v << 24);
}

uint32_t qs_rev16(uint32_t v) {
    return ((v & 0x00ff00ffu) << 8) | ((v >> 8) & 0x00ff00ffu);
}

uint32_t qs_rbit(uint32_t v) {
    v = ((v >> 1) & 0x55555555u) | ((v & 0x55555555u) << 1);
    v = ((v >> 2) & 0x33333333u) | ((v & 0x33333333u) << 2);
    v = ((v >> 4) & 0x0f0f0f0fu) | ((v & 0x0f0f0f0fu) << 4);
    v = ((v >> 8) & 0x00ff00ffu) | ((v & 0x00ff00ffu) << 8);
    return (v >> 16) | (v << 16);
}

uint32_t qs_revsh(uint32_t v) {
    uint32_t h = ((v & 0xffu) << 8) | ((v >> 8) & 0xffu);
    return (h & 0x8000u) ? (h | 0xffff0000u) : h;
}

extern volatile uint32_t qs_diag_pc;
extern volatile uint32_t qs_diag_sp;
extern QsCpu *volatile qs_diag_cpu;

static int qs_watch_overlap(uint32_t addr, uint32_t nhint) {
    static int watch_init = 0;
    static uint32_t watch_lo = 0u, watch_hi = 0u;
    static uint32_t watch_multi[64];
    static int watch_multi_n = 0;
    int wi;
    if (!watch_init) {
        const char *we = getenv("QS_WATCH_ADDR");
        const char *wl = getenv("QS_WATCH_LEN");
        const char *wm = getenv("QS_WATCH_ADDRS");
        uint32_t len = wl != NULL && wl[0] != '\0'
                           ? (uint32_t)strtoul(wl, NULL, 0)
                           : 64u;
        watch_init = 1;
        if (we != NULL && we[0] != '\0') {
            watch_lo = (uint32_t)strtoul(we, NULL, 0);
            watch_hi = watch_lo + (len != 0u ? len : 1u);
        }
        if (wm != NULL && wm[0] != '\0') {
            const char *p = wm;
            while (*p != '\0' && watch_multi_n < 64) {
                char *end = NULL;
                unsigned long v = strtoul(p, &end, 16);
                if (end == p) break;
                if (v != 0ul) watch_multi[watch_multi_n++] = (uint32_t)v;
                p = end;
                while (*p == ',' || *p == ' ') p++;
            }
        }
    }
    if (watch_lo != 0u && addr < watch_hi && addr + nhint > watch_lo) return 1;
    for (wi = 0; wi < watch_multi_n; wi++) {
        if (addr < watch_multi[wi] + 4u && addr + nhint > watch_multi[wi]) return 1;
    }
    return 0;
}

static void qs_watch_store(const char *tag, uint32_t addr, uint32_t nhint, void *caller, uint32_t a, uint32_t b) {
    static int init = 0, wreg = 0;
    static uint32_t wmax = 0u, whits = 0u;
    if (!init) {
        const char *wm = getenv("QS_WATCH_MAX");
        const char *wr = getenv("QS_WREG");
        init = 1;
        if (wm != NULL && wm[0] != '\0') wmax = (uint32_t)strtoul(wm, NULL, 0);
        if (wr != NULL && wr[0] != '\0') wreg = 1;
    }
    if (qs_watch_overlap(addr, nhint)) {
        unsigned long long off = 0ull;
        if (wmax != 0u && whits >= wmax) return;
        whits++;
        if (caller != NULL) {
            off = (unsigned long long)((uintptr_t)caller - (uintptr_t)&qs_st32);
        }
        fprintf(stderr, "QS_WCALL tag=%s pc=0x%08x esp=0x%08x sp=0x%08x lr=0x%08x r4=0x%08x caller=%p off=0x%llx addr=0x%08x a=%u b=%u\n",
                tag, (unsigned)qs_diag_pc, (unsigned)qs_diag_sp,
                qs_diag_cpu != NULL ? (unsigned)qs_diag_cpu->r[13] : 0u,
                qs_diag_cpu != NULL ? (unsigned)qs_diag_cpu->r[14] : 0u,
                qs_diag_cpu != NULL ? (unsigned)qs_diag_cpu->r[4] : 0u,
                caller, off, (unsigned)addr, (unsigned)a, (unsigned)b);
        if (wreg && qs_diag_cpu != NULL) {
            const QsCpu *c = qs_diag_cpu;
            fprintf(stderr, "QS_WREG #%u pc=0x%08x r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x r5=%08x r6=%08x r7=%08x r8=%08x r9=%08x r10=%08x r11=%08x r12=%08x sp=%08x lr=%08x\n",
                    (unsigned)whits, (unsigned)qs_diag_pc,
                    (unsigned)c->r[0], (unsigned)c->r[1], (unsigned)c->r[2], (unsigned)c->r[3],
                    (unsigned)c->r[4], (unsigned)c->r[5], (unsigned)c->r[6], (unsigned)c->r[7],
                    (unsigned)c->r[8], (unsigned)c->r[9], (unsigned)c->r[10], (unsigned)c->r[11],
                    (unsigned)c->r[12], (unsigned)c->r[13], (unsigned)c->r[14]);
        }
    }
}

static void qs_watch_load(const char *tag, uint32_t addr, uint32_t nhint, uint32_t val, void *caller) {
    static int init = 0, done = 0;
    static uint32_t wlo = 0u, whi = 0u, maxhits = 300u, hits = 0u;
    if (!init) {
        const char *wa = getenv("QS_RWATCH_ADDR");
        const char *wl = getenv("QS_RWATCH_LEN");
        const char *wm = getenv("QS_RWATCH_MAX");
        init = 1;
        if (wa != NULL && wa[0] != '\0') {
            uint32_t len = (wl != NULL && wl[0] != '\0')
                               ? (uint32_t)strtoul(wl, NULL, 0)
                               : 1u;
            wlo = (uint32_t)strtoul(wa, NULL, 0);
            whi = wlo + (len != 0u ? len : 1u);
        }
        if (wm != NULL && wm[0] != '\0') maxhits = (uint32_t)strtoul(wm, NULL, 0);
    }
    if (wlo == 0u || done) return;
    if (addr < whi && addr + nhint > wlo) {
        if (hits >= maxhits) {
            done = 1;
            fprintf(stderr, "QS_RWATCH limit=%u reached last_pc=0x%08x\n",
                    (unsigned)maxhits, (unsigned)qs_diag_pc);
            return;
        }
        hits++;
        {
            unsigned long long off = 0ull;
            if (caller != NULL) {
                off = (unsigned long long)((uintptr_t)caller - (uintptr_t)&qs_ld32);
            }
            fprintf(stderr, "QS_RCALL tag=%s pc=0x%08x addr=0x%08x val=0x%08x n=%u off=0x%llx\n",
                    tag, (unsigned)qs_diag_pc, (unsigned)addr, (unsigned)val,
                    (unsigned)hits, off);
            if (hits == maxhits) {
                fprintf(stderr, "QS_RWATCH limit=%u reached last_pc=0x%08x\n",
                        (unsigned)maxhits, (unsigned)qs_diag_pc);
            }
        }
    }
}

static void *qs_ret_addr(void) {
#if defined(_MSC_VER)
    return _ReturnAddress();
#else
    return __builtin_return_address(0);
#endif
}

void qs_vfp_mem(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t elem, uint32_t count, uint32_t load) {
    uint32_t j, k;
    if (!load) {
        qs_watch_store("vfp_mem", addr, count * elem, qs_ret_addr(), vd, count);
        if (qs_watch_overlap(addr, count * elem)) {
            static uint32_t vlr_seen[16]; static int vlr_n;
            int seen = 0, vi;
            for (vi = 0; vi < vlr_n; vi++) if (vlr_seen[vi] == c->r[14]) { seen = 1; break; }
            if (!seen && vlr_n < 16) {
                vlr_seen[vlr_n++] = c->r[14];
                fprintf(stderr, "QS_VLR lr=%08x sp=%08x addr=%08x vd=%u elem=%u count=%u caller=%p\n",
                        (unsigned)c->r[14], (unsigned)c->r[13], (unsigned)addr, (unsigned)vd, (unsigned)elem, (unsigned)count, qs_ret_addr());
            }
        }
    }
    if (vd * elem + count * elem > sizeof c->vfp) qs_mem_fault(addr);
    for (j = 0; j < count; j++)
        for (k = 0; k < elem; k++) {
            uint32_t off = vd * elem + j * elem + k;
            uint32_t a = addr + j * elem + k;
            if (load) c->vfp[off] = qs_ld8(a);
            else qs_st8(a, c->vfp[off]);
        }
}

uint64_t qs_vget(QsCpu *c, uint32_t off, uint32_t width) {
    uint64_t v = 0;
    uint32_t i;
    if (off > sizeof c->vfp - width) qs_mem_fault(off);
    for (i = 0; i < width; i++) v |= (uint64_t)c->vfp[off + i] << (8u * i);
    return v;
}

void qs_vput(QsCpu *c, uint32_t off, uint32_t width, uint64_t v) {
    uint32_t i;
    if (off > sizeof c->vfp - width) qs_mem_fault(off);
    for (i = 0; i < width; i++) c->vfp[off + i] = (uint8_t)((v >> (8u * i)) & 0xffu);
}

void qs_neon_i3(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t kind, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, off;
    uint64_t mask = width < 8u ? ((1ULL << (width * 8u)) - 1ULL) : ~0ULL;
    if (vd * 8u + nbytes > sizeof c->vfp || vn * 8u + nbytes > sizeof c->vfp ||
        vm * 8u + nbytes > sizeof c->vfp) qs_mem_fault(vd);
    for (off = 0; off < nbytes; off += width) {
        uint64_t a = qs_vget(c, vn * 8u + off, width);
        uint64_t b = qs_vget(c, vm * 8u + off, width);
        uint64_t r = kind == 0u ? a + b : (kind == 1u ? a - b : a * b);
        qs_vput(c, vd * 8u + off, width, r & mask);
    }
}

void qs_neon_f3(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    uint32_t nbytes = lanes * 4u;
    if (vd * 8u + nbytes > sizeof c->vfp || vn * 8u + nbytes > sizeof c->vfp ||
        vm * 8u + nbytes > sizeof c->vfp) qs_mem_fault(vd);
    for (lane = 0; lane < lanes; lane++) {
        float a, b, r;
        memcpy(&a, &c->vfp[vn * 8u + lane * 4u], 4);
        memcpy(&b, &c->vfp[vm * 8u + lane * 4u], 4);
        r = kind == 0u ? a + b : (kind == 1u ? a - b : a * b);
        memcpy(&c->vfp[vd * 8u + lane * 4u], &r, 4);
    }
}

void qs_neon_imm(QsCpu *c, uint32_t vd, uint32_t cmode, uint32_t opbit, uint32_t imm8, uint32_t q) {
    uint32_t nwords = q ? 4u : 2u, w, base = vd * 8u;
    uint32_t words[4] = {0u, 0u, 0u, 0u};
    int logic = -1;
    uint32_t logic_val = 0u;
    if (base + nwords * 4u > sizeof c->vfp) qs_mem_fault(vd);
    if (cmode <= 7u) {
        uint32_t val = (imm8 << ((cmode >> 1) * 8u)) & 0xffffffffu;
        if (cmode & 1u) { logic = (int)opbit; logic_val = val; }
        else { if (opbit) val = ~val; for (w = 0; w < nwords; w++) words[w] = val; }
    } else if (cmode <= 11u) {
        uint32_t val16 = (imm8 << ((cmode & 2u) ? 8u : 0u)) & 0xffffu;
        uint32_t val = val16 * 0x00010001u;
        if (cmode & 1u) { logic = (int)opbit; logic_val = val; }
        else { if (opbit) val = ~val; for (w = 0; w < nwords; w++) words[w] = val; }
    } else if (cmode == 12u) {
        uint32_t val = ((imm8 << 8) | 0xffu) & 0xffffffffu;
        if (opbit) val = ~val;
        for (w = 0; w < nwords; w++) words[w] = val;
    } else if (cmode == 13u) {
        uint32_t val = ((imm8 << 16) | 0xffffu) & 0xffffffffu;
        if (opbit) val = ~val;
        for (w = 0; w < nwords; w++) words[w] = val;
    } else if (cmode == 14u) {
        if (opbit == 0u) {
            uint32_t val = imm8 * 0x01010101u;
            for (w = 0; w < nwords; w++) words[w] = val;
        } else {
            uint32_t w0 = 0u, w1 = 0u;
            uint32_t b;
            for (b = 0; b < 8u; b++) {
                if (imm8 & (1u << b)) {
                    if (b < 4u) w0 |= 0xffu << (8u * b);
                    else w1 |= 0xffu << (8u * (b - 4u));
                }
            }
            words[0] = w0; words[1] = w1; words[2] = w0; words[3] = w1;
        }
    } else {
        uint32_t bit6 = (imm8 >> 6) & 1u;
        uint32_t exp = (((bit6 ^ 1u) & 1u) << 7) | ((bit6 ? 0x1fu : 0u) << 2) | ((imm8 >> 4) & 3u);
        uint32_t bits = (((imm8 >> 7) & 1u) << 31) | (exp << 23) | ((imm8 & 0xfu) << 19);
        for (w = 0; w < nwords; w++) words[w] = bits;
    }
    if (logic >= 0) {
        for (w = 0; w < nwords; w++) {
            uint32_t old, out;
            memcpy(&old, &c->vfp[base + 4u * w], 4);
            out = logic == 0 ? (old | logic_val) : (old & ~logic_val);
            memcpy(&c->vfp[base + 4u * w], &out, 4);
        }
    } else {
        for (w = 0; w < nwords; w++) memcpy(&c->vfp[base + 4u * w], &words[w], 4);
    }
}

void qs_neon_vmovl(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t nb_in, uint32_t is_unsigned) {
    uint8_t src[8];
    uint32_t lane, lanes = 8u / nb_in, nb_out = nb_in * 2u, k;
    if (vd * 8u + 16u > sizeof c->vfp || vm * 8u + 8u > sizeof c->vfp) qs_mem_fault(vd);
    /* ARM reads the full 64-bit source before writing the 128-bit destination;
       Vd may equal Vm or Vm+1 (source in the upper half of the destination Q). */
    for (k = 0; k < 8u; k++) src[k] = c->vfp[vm * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        uint32_t in = 0;
        uint64_t out;
        for (k = 0; k < nb_in; k++) in |= (uint32_t)src[lane * nb_in + k] << (8u * k);
        if (!is_unsigned && (in & (1u << (nb_in * 8u - 1u)))) {
            if (nb_in == 4u) out = (uint64_t)(int64_t)(int32_t)in;
            else out = (uint64_t)in | (~(uint64_t)0 << (nb_in * 8u));
        } else out = in;
        for (k = 0; k < nb_out; k++) c->vfp[vd * 8u + lane * nb_out + k] = (uint8_t)(out >> (8u * k));
    }
}

void qs_neon_fminmax(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t is_min, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    if (vd * 8u + (q ? 16u : 8u) > sizeof c->vfp || vn * 8u + (q ? 16u : 8u) > sizeof c->vfp ||
        vm * 8u + (q ? 16u : 8u) > sizeof c->vfp) qs_mem_fault(vd);
    for (lane = 0; lane < lanes; lane++) {
        uint32_t ba = 0, bb = 0, out;
        float fa, fb;
        memcpy(&ba, &c->vfp[vn * 8u + 4u * lane], 4);
        memcpy(&bb, &c->vfp[vm * 8u + 4u * lane], 4);
        memcpy(&fa, &ba, 4);
        memcpy(&fb, &bb, 4);
        if (fa != fa || fb != fb) out = 0x7fc00000u;
        else if (fa == 0.0f && fb == 0.0f) {
            uint32_t sa = ba & 0x80000000u, sb = bb & 0x80000000u;
            out = is_min ? (sa | sb) : (sa & sb);
        } else if (fa > fb) out = is_min ? bb : ba;
        else out = is_min ? ba : bb;
        memcpy(&c->vfp[vd * 8u + 4u * lane], &out, 4);
    }
}

void qs_neon_negabs(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t width, uint32_t q) {
    uint32_t lane, nbytes = q ? 16u : 8u, lanes = nbytes / width;
    uint32_t mask = (width == 4u) ? 0xffffffffu : ((1u << (8u * width)) - 1u);
    if (vd * 8u + nbytes > sizeof c->vfp || vm * 8u + nbytes > sizeof c->vfp) qs_mem_fault(vd);
    for (lane = 0; lane < lanes; lane++) {
        uint32_t k, val = 0, res;
        for (k = 0; k < width; k++) val |= (uint32_t)c->vfp[vm * 8u + lane * width + k] << (8u * k);
        if (kind == 0u) res = val ^ 0x80000000u;
        else if (kind == 1u) res = val & 0x7fffffffu;
        else if (kind == 2u) res = (0u - val) & mask;
        else {
            int32_t sv;
            if (width == 4u) sv = (int32_t)val;
            else if (width == 2u) sv = (int16_t)val;
            else sv = (int8_t)val;
            res = (sv < 0 ? (uint32_t)(-(int64_t)sv) : (uint32_t)sv) & mask;
        }
        for (k = 0; k < width; k++) c->vfp[vd * 8u + lane * width + k] = (uint8_t)(res >> (8u * k));
    }
}

static int64_t qs_asr64(int64_t v, uint32_t s) {
    if (s == 0u) return v;
    return v >= 0 ? (v >> s) : ~((~v) >> s);
}

static int64_t qs_neon_sxw(uint64_t v, uint32_t width) {
    uint32_t bits = 8u * width;
    uint64_t mask = (bits >= 64u) ? ~(uint64_t)0 : (((uint64_t)1 << bits) - 1u);
    uint64_t sign = (uint64_t)1 << (bits - 1u);
    v &= mask;
    return (v & sign) ? (int64_t)(v | ~mask) : (int64_t)v;
}

void qs_arm_parallel(QsCpu *c, uint32_t rd, uint32_t rn, uint32_t rm, uint32_t kind, uint32_t shape) {
    uint32_t a = c->r[rn], b = c->r[rm], res = 0u, ge = 0u;
    uint32_t lanes = (shape == 2u || shape == 3u) ? 4u : 2u;
    uint32_t bw = (lanes == 4u) ? 1u : 2u;
    uint64_t mask = (bw == 1u) ? 0xffu : 0xffffu;
    int64_t smax = (int64_t)(mask >> 1), smin = -smax - 1;
    uint32_t lane;
    if (rd > 15u || rn > 15u || rm > 15u) qs_mem_fault(rd);
    for (lane = 0; lane < lanes; lane++) {
        uint32_t x, y, is_sub, out;
        int64_t sx, sy, sraw, hraw;
        uint32_t ge_bit = (lanes == 4u) ? (1u << lane) : (3u << (2u * lane));
        if (shape == 0u) { x = (a >> (16u * lane)) & 0xffffu; y = (b >> (16u * lane)) & 0xffffu; is_sub = 0u; }
        else if (shape == 1u) { x = (a >> (16u * lane)) & 0xffffu; y = (b >> (16u * lane)) & 0xffffu; is_sub = 1u; }
        else if (shape == 4u) {
            if (lane == 0u) { x = a & 0xffffu; y = (b >> 16) & 0xffffu; is_sub = 1u; }
            else { x = (a >> 16) & 0xffffu; y = b & 0xffffu; is_sub = 0u; }
        } else if (shape == 5u) {
            if (lane == 0u) { x = a & 0xffffu; y = (b >> 16) & 0xffffu; is_sub = 0u; }
            else { x = (a >> 16) & 0xffffu; y = b & 0xffffu; is_sub = 1u; }
        } else { x = (a >> (8u * lane)) & 0xffu; y = (b >> (8u * lane)) & 0xffu; is_sub = (shape == 3u); }
        sx = qs_neon_sxw(x, bw);
        sy = qs_neon_sxw(y, bw);
        sraw = is_sub ? (sx - sy) : (sx + sy);
        if (kind == 0u) {
            if (sraw >= 0) ge |= ge_bit;
            out = (uint32_t)sraw & (uint32_t)mask;
        } else if (kind == 3u) {
            uint32_t ures = is_sub ? (x - y) : (x + y);
            if (is_sub ? (x >= y) : (ures > (uint32_t)mask)) ge |= ge_bit;
            out = ures & (uint32_t)mask;
        } else if (kind == 1u) {
            if (sraw > smax) { out = (uint32_t)smax; c->q = 1; }
            else if (sraw < smin) { out = (uint32_t)smin & (uint32_t)mask; c->q = 1; }
            else out = (uint32_t)sraw & (uint32_t)mask;
        } else if (kind == 4u) {
            if (is_sub) {
                if (x < y) { out = 0u; c->q = 1; } else out = (x - y) & (uint32_t)mask;
            } else {
                uint32_t s = x + y;
                if (s > (uint32_t)mask) { out = (uint32_t)mask; c->q = 1; } else out = s;
            }
        } else {
            if (kind == 5u) hraw = is_sub ? ((int64_t)x - (int64_t)y) : ((int64_t)x + (int64_t)y);
            else hraw = sraw;
            out = (uint32_t)qs_asr64(hraw, 1u) & (uint32_t)mask;
        }
        res |= out << (8u * bw * lane);
    }
    c->r[rd] = res;
    if (kind == 0u || kind == 3u) c->ge = (uint8_t)(ge & 0xFu);
}

void qs_arm_sel(QsCpu *c, uint32_t rd, uint32_t rn, uint32_t rm) {
    uint32_t a = c->r[rn], b = c->r[rm], out = 0u, k;
    if (rd > 15u || rn > 15u || rm > 15u) qs_mem_fault(rd);
    for (k = 0; k < 4u; k++) {
        uint32_t src = ((c->ge >> k) & 1u) ? a : b;
        out |= ((src >> (8u * k)) & 0xffu) << (8u * k);
    }
    c->r[rd] = out;
}

void qs_neon_hqaddsub(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t kind, uint32_t is_unsigned, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, lanes = nbytes / width, lane;
    uint32_t bits = width * 8u;
    uint64_t mask = (bits >= 64u) ? ~(uint64_t)0 : (((uint64_t)1 << bits) - 1u);
    int64_t smax = (int64_t)(mask >> 1), smin = -smax - 1;
    int is_sub = (kind == 1u || kind == 3u), is_sat = (kind == 2u || kind == 3u);
    if (width < 1u || width > 8u || lanes == 0u ||
        vd * 8u + nbytes > sizeof c->vfp || vn * 8u + nbytes > sizeof c->vfp ||
        vm * 8u + nbytes > sizeof c->vfp) qs_mem_fault(vd);
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_vget(c, vn * 8u + lane * width, width);
        uint64_t b = qs_vget(c, vm * 8u + lane * width, width);
        uint64_t out;
        if (is_sat) {
            if (is_unsigned) {
                if (is_sub) {
                    if (a < b) { out = 0u; c->q = 1; } else out = a - b;
                } else {
                    uint64_t s = a + b;
                    if (s < a || s > mask) { out = mask; c->q = 1; } else out = s;
                }
            } else if (bits == 64u) {
                uint64_t r = is_sub ? (a - b) : (a + b);
                int ovf = is_sub
                    ? (int)((((a ^ b) & (a ^ r)) >> 63) & 1u)
                    : (int)(((~(a ^ b) & (a ^ r)) >> 63) & 1u);
                if (ovf) {
                    c->q = 1;
                    out = ((a >> 63) & 1u) ? ((uint64_t)1 << 63) : (mask >> 1);
                } else out = r;
            } else {
                int64_t sa = qs_neon_sxw(a, width), sb = qs_neon_sxw(b, width);
                int64_t raw = is_sub ? (sa - sb) : (sa + sb);
                if (raw > smax) { out = (uint64_t)smax; c->q = 1; }
                else if (raw < smin) { out = (uint64_t)smin & mask; c->q = 1; }
                else out = (uint64_t)raw & mask;
            }
        } else {
            int64_t raw;
            if (is_unsigned) {
                raw = is_sub ? ((int64_t)a - (int64_t)b) : ((int64_t)a + (int64_t)b);
            } else {
                int64_t sa = qs_neon_sxw(a, width), sb = qs_neon_sxw(b, width);
                raw = is_sub ? (sa - sb) : (sa + sb);
            }
            out = (uint64_t)qs_asr64(raw, 1u) & mask;
        }
        qs_vput(c, vd * 8u + lane * width, width, out & mask);
    }
}

void qs_neon_minmax_i(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t is_min, uint32_t is_unsigned, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, lanes = nbytes / width, lane;
    if (width < 1u || width > 8u || lanes == 0u ||
        vd * 8u + nbytes > sizeof c->vfp || vn * 8u + nbytes > sizeof c->vfp ||
        vm * 8u + nbytes > sizeof c->vfp) qs_mem_fault(vd);
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_vget(c, vn * 8u + lane * width, width);
        uint64_t b = qs_vget(c, vm * 8u + lane * width, width);
        int take_a;
        if (is_unsigned) take_a = is_min ? (a <= b) : (a >= b);
        else {
            int64_t sa = qs_neon_sxw(a, width), sb = qs_neon_sxw(b, width);
            take_a = is_min ? (sa <= sb) : (sa >= sb);
        }
        qs_vput(c, vd * 8u + lane * width, width, take_a ? a : b);
    }
}

void qs_neon_qdmulh(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t round, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, lanes = nbytes / width, lane, bits = width * 8u;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    int64_t smax = (int64_t)(mask >> 1), smin = -smax - 1;
    if (width < 1u || width > 4u || lanes == 0u ||
        vd * 8u + nbytes > sizeof c->vfp || vn * 8u + nbytes > sizeof c->vfp ||
        vm * 8u + nbytes > sizeof c->vfp) qs_mem_fault(vd);
    for (lane = 0; lane < lanes; lane++) {
        int64_t a = qs_neon_sxw(qs_vget(c, vn * 8u + lane * width, width), width);
        int64_t b = qs_neon_sxw(qs_vget(c, vm * 8u + lane * width, width), width);
        int64_t prod = a * b;
        int64_t r = round ? qs_asr64(prod + ((int64_t)1 << (bits - 2u)), bits - 1u)
                          : qs_asr64(prod, bits - 1u);
        if (r > smax) { r = smax; c->q = 1; }
        else if (r < smin) { r = smin; c->q = 1; }
        qs_vput(c, vd * 8u + lane * width, width, (uint64_t)r & mask);
    }
}

void qs_neon_qdmulh_scalar(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t lane_idx, uint32_t round, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, lanes = nbytes / width, lane, bits = width * 8u;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    int64_t smax = (int64_t)(mask >> 1), smin = -smax - 1;
    int64_t sb;
    if (width < 1u || width > 4u || lanes == 0u || vm * 8u + (lane_idx + 1u) * width > sizeof c->vfp ||
        vd * 8u + nbytes > sizeof c->vfp || vn * 8u + nbytes > sizeof c->vfp) qs_mem_fault(vd);
    sb = qs_neon_sxw(qs_vget(c, vm * 8u + lane_idx * width, width), width);
    for (lane = 0; lane < lanes; lane++) {
        int64_t a = qs_neon_sxw(qs_vget(c, vn * 8u + lane * width, width), width);
        int64_t prod = a * sb;
        int64_t r = round ? qs_asr64(prod + ((int64_t)1 << (bits - 2u)), bits - 1u)
                          : qs_asr64(prod, bits - 1u);
        if (r > smax) { r = smax; c->q = 1; }
        else if (r < smin) { r = smin; c->q = 1; }
        qs_vput(c, vd * 8u + lane * width, width, (uint64_t)r & mask);
    }
}

void qs_neon_qnegabs_i(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t width, uint32_t is_neg, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, lanes = nbytes / width, lane, bits = width * 8u;
    uint64_t mask = (bits >= 64u) ? ~(uint64_t)0 : (((uint64_t)1 << bits) - 1u);
    int64_t smax = (int64_t)(mask >> 1), smin = -smax - 1;
    if (width < 1u || width > 8u || lanes == 0u ||
        vd * 8u + nbytes > sizeof c->vfp || vm * 8u + nbytes > sizeof c->vfp) qs_mem_fault(vd);
    for (lane = 0; lane < lanes; lane++) {
        int64_t v = qs_neon_sxw(qs_vget(c, vm * 8u + lane * width, width), width);
        int64_t r = is_neg ? -v : (v < 0 ? -v : v);
        if (r > smax) { r = smax; c->q = 1; }
        else if (r < smin) { r = smin; c->q = 1; }
        qs_vput(c, vd * 8u + lane * width, width, (uint64_t)r & mask);
    }
}

void qs_neon_cvt(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    if (vd * 8u + lanes * 4u > sizeof c->vfp || vm * 8u + lanes * 4u > sizeof c->vfp)
        qs_mem_fault(vd);
    for (lane = 0; lane < lanes; lane++) {
        uint32_t in = 0, out = 0;
        memcpy(&in, &c->vfp[vm * 8u + lane * 4u], 4);
        if (kind == 0u) {
            float f;
            int32_t v;
            memcpy(&f, &in, 4);
            if (f != f) v = 0;
            else if (f >= 2147483648.0f) v = 0x7fffffff;
            else if (f <= -2147483648.0f) v = (int32_t)-2147483648LL;
            else v = (int32_t)f;
            out = (uint32_t)v;
        } else if (kind == 1u) {
            float f;
            memcpy(&f, &in, 4);
            if (f != f || f <= 0.0f) out = 0u;
            else if (f >= 4294967296.0f) out = 0xffffffffu;
            else out = (uint32_t)f;
        } else if (kind == 2u) {
            float f = (float)(int32_t)in;
            memcpy(&out, &f, 4);
        } else {
            float f = (float)in;
            memcpy(&out, &f, 4);
        }
        memcpy(&c->vfp[vd * 8u + lane * 4u], &out, 4);
    }
}

void qs_neon_shiftimm(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t q, uint32_t kind, uint32_t width, uint32_t imm, uint32_t uns) {
    uint32_t nbytes = width / 8u, total = q ? 128u : 64u, lanes = total / width, lane;
    uint64_t mask = (width == 64u) ? ~(uint64_t)0 : (((uint64_t)1 << width) - 1u);
    if (vd * 8u + total / 8u > sizeof c->vfp || vn * 8u + total / 8u > sizeof c->vfp) qs_mem_fault(vd);
    for (lane = 0; lane < lanes; lane++) {
        uint32_t k;
        uint64_t a = 0, d = 0, res = 0;
        uint8_t *dp = &c->vfp[vd * 8u + lane * nbytes];
        const uint8_t *sp = &c->vfp[vn * 8u + lane * nbytes];
        for (k = 0; k < nbytes; k++) {
            a |= (uint64_t)sp[k] << (8u * k);
            d |= (uint64_t)dp[k] << (8u * k);
        }
        if (kind == 0u) {
            res = (imm >= 64u) ? 0u : ((a << imm) & mask);
        } else if (kind == 3u) {
            uint64_t lowmask = (imm == 0u) ? 0u : ((imm >= 64u) ? mask : (((uint64_t)1 << imm) - 1u));
            res = (((imm >= 64u) ? 0u : (a << imm)) & mask) | (d & lowmask);
        } else if (kind == 1u) {
            if (uns) res = (imm >= 64u) ? 0u : (a >> imm);
            else {
                uint64_t sign = (a >> (width - 1u)) & 1u;
                if (imm >= width) res = sign ? mask : 0u;
                else {
                    res = (imm >= 64u) ? 0u : (a >> imm);
                    if (sign && imm > 0u) res |= mask & ~(((uint64_t)1 << (width - imm)) - 1u);
                }
            }
            res &= mask;
        } else if (kind == 2u) {
            uint64_t sh;
            if (uns) sh = (imm >= 64u) ? 0u : (a >> imm);
            else {
                uint64_t sign = (a >> (width - 1u)) & 1u;
                if (imm >= width) sh = sign ? mask : 0u;
                else {
                    sh = (imm >= 64u) ? 0u : (a >> imm);
                    if (sign && imm > 0u) sh |= mask & ~(((uint64_t)1 << (width - imm)) - 1u);
                }
            }
            res = (d + (sh & mask)) & mask;
        } else {
            uint32_t shbits = (imm < width) ? (width - imm) : 0u;
            uint64_t lowmask = (shbits >= 64u) ? mask : (((uint64_t)1 << shbits) - 1u);
            uint64_t topmask = mask ^ (lowmask & mask);
            res = (((imm >= 64u) ? 0u : (a >> imm)) & mask) | (d & topmask);
        }
        for (k = 0; k < nbytes; k++) dp[k] = (uint8_t)((res & mask) >> (8u * k));
    }
}

void qs_neon_b3(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, k;
    if (vd * 8u + nbytes > sizeof c->vfp || vn * 8u + nbytes > sizeof c->vfp ||
        vm * 8u + nbytes > sizeof c->vfp) qs_mem_fault(vd);
    for (k = 0; k < nbytes; k++) {
        uint8_t a = c->vfp[vn * 8u + k], b = c->vfp[vm * 8u + k], r;
        if (kind == 0u) r = (uint8_t)(a & b);
        else if (kind == 1u) r = (uint8_t)(a | b);
        else if (kind == 2u) r = (uint8_t)(a ^ b);
        else if (kind == 3u) r = (uint8_t)(a & (uint8_t)~b);
        else if (kind == 4u) r = (uint8_t)(a | (uint8_t)~b);
        else {
            uint8_t d = c->vfp[vd * 8u + k];
            if (kind == 5u) r = (uint8_t)((a & d) | (b & (uint8_t)~d));
            else if (kind == 6u) r = (uint8_t)((d & (uint8_t)~b) | (a & b));
            else r = (uint8_t)((d & b) | (a & (uint8_t)~b));
        }
        c->vfp[vd * 8u + k] = r;
    }
}

void qs_neon_lane(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t eb, uint32_t index, uint32_t load) {
    uint32_t k, off = vd * 8u + index * eb;
    if (off > sizeof c->vfp || eb > sizeof c->vfp - off) qs_mem_fault(addr);
    if (load) {
        for (k = 0; k < eb; k++) c->vfp[off + k] = (uint8_t)qs_ld8(addr + k);
    } else {
        for (k = 0; k < eb; k++) qs_st8(addr + k, c->vfp[off + k]);
    }
}

void qs_vld1_multi(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t count) {
    uint32_t i, k;
    for (i = 0; i < count; i++) {
        uint32_t off = (vd + i) * 8u;
        qs_check_vfp(off, 8u);
        for (k = 0; k < 8u; k++) {
            c->vfp[off + k] = (uint8_t)qs_ld8(addr + i * 8u + k);
        }
    }
}

void qs_vst1_multi(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t count) {
    uint32_t i, k;
    qs_watch_store("vst1_multi", addr, count * 8u, qs_ret_addr(), vd, count);
    if (getenv("QS_VST_DBG") != NULL && addr == 0x60227ed0u) {
        static int dbgn = 0;
        if (dbgn < 2000) {
            uint32_t v[16];
            uint32_t bi;
            dbgn++;
            for (bi = 0u; bi < 4u; bi++) {
                (void)qs_mem_read32(qs_bound_memory, c->r[6] + 0xbd0u + bi * 4u, &v[bi]);
                (void)qs_mem_read32(qs_bound_memory, c->r[6] + 0xc10u + bi * 4u, &v[4u + bi]);
                (void)qs_mem_read32(qs_bound_memory, c->r[6] + 0xc00u + bi * 4u, &v[8u + bi]);
                (void)qs_mem_read32(qs_bound_memory, c->r[6] + 0xc40u + bi * 4u, &v[12u + bi]);
            }
            fprintf(stderr, "V5 %d s2=%08x,%08x,%08x,%08x s3=%08x,%08x,%08x,%08x d2=%08x,%08x,%08x,%08x d3=%08x,%08x,%08x,%08x\n",
                    dbgn, (unsigned)v[0], (unsigned)v[1], (unsigned)v[2], (unsigned)v[3],
                    (unsigned)v[4], (unsigned)v[5], (unsigned)v[6], (unsigned)v[7],
                    (unsigned)v[8], (unsigned)v[9], (unsigned)v[10], (unsigned)v[11],
                    (unsigned)v[12], (unsigned)v[13], (unsigned)v[14], (unsigned)v[15]);
            fflush(stderr);
        }
    }
    if (qs_watch_overlap(addr, count * 8u)) {
        uint32_t r6 = c->r[6];
        { uint32_t vt = 0u, s50 = 0u; (void)qs_mem_read32(qs_bound_memory, r6, &vt); if (vt) (void)qs_mem_read32(qs_bound_memory, vt + 0x50u, &s50);
        fprintf(stderr, "QS_WCTX r0=%08x r1=%08x r2=%08x r3=%08x r6=%08x r13=%08x r14=%08x vt=%08x s50=%08x\n",
                (unsigned)c->r[0], (unsigned)c->r[1], (unsigned)c->r[2], (unsigned)c->r[3],
                (unsigned)r6, (unsigned)c->r[13], (unsigned)c->r[14], (unsigned)vt, (unsigned)s50);
        if (c->r[14] == 0xa66b11u) {
            uint32_t sr = 0u, sp = c->r[13], sw[16], lr2 = 0u;
            (void)qs_mem_read32(qs_bound_memory, sp + 140u, &sr);
            (void)qs_mem_read32(qs_bound_memory, sp + 212u, &lr2);
            if (sr >= 0x10000u && sr < 0xf0000000u && (sr & 3u) == 0u) {
                uint32_t oi; int z = 1;
                for (oi = 0u; oi < 16u; ++oi) { uint32_t w = 0u; (void)qs_mem_read32(qs_bound_memory, sr + oi * 4u, &w); sw[oi] = w; if (oi < 15u && w != 0u && w != 0x80000000u) z = 0; }
                if (z) {
                    static int obj_dumped = 0;
                    uint32_t sk;
                    fprintf(stderr, "QS_SRZ ptr=%08x sp=%08x lr2=%08x src:", (unsigned)sr, (unsigned)sp, (unsigned)lr2);
                    for (oi = 0u; oi < 16u; ++oi) fprintf(stderr, " %08x", (unsigned)sw[oi]);
                    fprintf(stderr, "\nQS_STK");
                    for (sk = 128u; sk < 236u; sk += 4u) { uint32_t w = 0u; (void)qs_mem_read32(qs_bound_memory, sp + sk, &w); fprintf(stderr, " %u:%08x", (unsigned)sk, (unsigned)w); }
                    fprintf(stderr, "\n");
                    if (!obj_dumped) {
                        uint32_t ob = sr - 512u;
                        obj_dumped = 1;
                        fprintf(stderr, "QS_OBJ %08x:", (unsigned)ob);
                        for (sk = 0u; sk < 0x380u; sk += 4u) { uint32_t w = 0u; (void)qs_mem_read32(qs_bound_memory, ob + sk, &w); fprintf(stderr, " %03x:%08x", (unsigned)sk, (unsigned)w); }
                        fprintf(stderr, "\n");
                    }
                }
            }
        } }
        if (r6 >= 0x10000u && r6 < 0xf0000000u) {
            static int dump_count = 0;
            if (dump_count < 400) {
                uint32_t off, sv = 0u;
                (void)qs_mem_read32(qs_bound_memory, r6 + 0x11d0u, &sv);
                fprintf(stderr, "QS_FLAG %08x\n", (unsigned)sv);
                fprintf(stderr, "QS_WOBJ");
                for (off = 0xb50u; off <= 0xd50u; off += 4u) {
                    uint32_t v = 0u;
                    (void)qs_mem_read32(qs_bound_memory, r6 + off, &v);
                    fprintf(stderr, " %08x", (unsigned)v);
                }
                fprintf(stderr, "\n");
                dump_count++;
            }
        }
    }
    for (i = 0; i < count; i++) {
        uint32_t off = (vd + i) * 8u;
        qs_check_vfp(off, 8u);
        for (k = 0; k < 8u; k++) {
            qs_st8(addr + i * 8u + k, c->vfp[off + k]);
        }
    }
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

static void qs_fpscr_set_nzcv(QsCpu *c, uint32_t bits) {
    c->fpscr = (c->fpscr & ~QS_FPSCR_NZCV_MASK) | (bits & QS_FPSCR_NZCV_MASK);
}

void qs_vcmpf(QsCpu *c, float a, float b) {
    if (a != a || b != b) qs_fpscr_set_nzcv(c, 0x30000000u);
    else if (a == b)      qs_fpscr_set_nzcv(c, 0x60000000u);
    else if (a > b)       qs_fpscr_set_nzcv(c, 0x20000000u);
    else                  qs_fpscr_set_nzcv(c, 0x80000000u);
}

void qs_vcmpd(QsCpu *c, double a, double b) {
    if (a != a || b != b) qs_fpscr_set_nzcv(c, 0x30000000u);
    else if (a == b)      qs_fpscr_set_nzcv(c, 0x60000000u);
    else if (a > b)       qs_fpscr_set_nzcv(c, 0x20000000u);
    else                  qs_fpscr_set_nzcv(c, 0x80000000u);
}

static float qs_vf_frombits(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t qs_vf_bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static double qs_vd_frombits(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static uint64_t qs_vd_bits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }

float qs_vaddf(float a, float b) {
    float r;
    if (a != a) return a;
    if (b != b) return b;
    r = a + b;
    return r != r ? qs_vf_frombits(0x7fc00000u) : r;
}

float qs_vsubf(float a, float b) {
    float r;
    if (a != a) return a;
    if (b != b) return b;
    r = a - b;
    return r != r ? qs_vf_frombits(0x7fc00000u) : r;
}

float qs_vmulf(float a, float b) {
    float r;
    if (a != a) return a;
    if (b != b) return b;
    r = a * b;
    return r != r ? qs_vf_frombits(0x7fc00000u) : r;
}

float qs_vnmulf(float a, float b) {
    float r;
    if (a != a) return a;
    if (b != b) return b;
    r = -(a * b);
    return r != r ? qs_vf_frombits(0x7fc00000u) : r;
}

float qs_vdivf(float a, float b) {
    float r;
    if (a != a) return a;
    if (b != b) return b;
    if (b == 0.0f) {
        if (a == 0.0f) return qs_vf_frombits(0x7fc00000u);
        return qs_vf_frombits(((qs_vf_bits(a) ^ qs_vf_bits(b)) & 0x80000000u) | 0x7f800000u);
    }
    r = a / b;
    return r != r ? qs_vf_frombits(0x7fc00000u) : r;
}

double qs_vaddd(double a, double b) {
    double r;
    if (a != a) return a;
    if (b != b) return b;
    r = a + b;
    return r != r ? qs_vd_frombits(0x7ff8000000000000ULL) : r;
}

double qs_vsubd(double a, double b) {
    double r;
    if (a != a) return a;
    if (b != b) return b;
    r = a - b;
    return r != r ? qs_vd_frombits(0x7ff8000000000000ULL) : r;
}

double qs_vmuld(double a, double b) {
    double r;
    if (a != a) return a;
    if (b != b) return b;
    r = a * b;
    return r != r ? qs_vd_frombits(0x7ff8000000000000ULL) : r;
}

double qs_vnmuld(double a, double b) {
    double r;
    if (a != a) return a;
    if (b != b) return b;
    r = -(a * b);
    return r != r ? qs_vd_frombits(0x7ff8000000000000ULL) : r;
}

double qs_vdivd(double a, double b) {
    double r;
    if (a != a) return a;
    if (b != b) return b;
    if (b == 0.0) {
        if (a == 0.0) return qs_vd_frombits(0x7ff8000000000000ULL);
        return qs_vd_frombits(((qs_vd_bits(a) ^ qs_vd_bits(b)) & 0x8000000000000000ULL) | 0x7ff0000000000000ULL);
    }
    r = a / b;
    return r != r ? qs_vd_frombits(0x7ff8000000000000ULL) : r;
}

float qs_vsqrtf(float a) {
    if (a != a) return a;
    if (a == 0.0f) return a;
    if (a < 0.0f) return qs_vf_frombits(0x7fc00000u);
#if defined(_MSC_VER)
    return sqrtf(a);
#else
    return __builtin_sqrtf(a);
#endif
}

double qs_vsqrtd(double a) {
    if (a != a) return a;
    if (a == 0.0) return a;
    if (a < 0.0) return qs_vd_frombits(0x7ff8000000000000ULL);
#if defined(_MSC_VER)
    return sqrt(a);
#else
    return __builtin_sqrt(a);
#endif
}

void qs_vneg_f32(QsCpu *c, uint32_t vd, uint32_t vm) {
    uint32_t w; qs_check_vfp(vm * 4u, 4u); qs_check_vfp(vd * 4u, 4u);
    memcpy(&w, &c->vfp[vm * 4u], 4); w ^= 0x80000000u;
    memcpy(&c->vfp[vd * 4u], &w, 4);
}
void qs_vabs_f32(QsCpu *c, uint32_t vd, uint32_t vm) {
    uint32_t w; qs_check_vfp(vm * 4u, 4u); qs_check_vfp(vd * 4u, 4u);
    memcpy(&w, &c->vfp[vm * 4u], 4); w &= 0x7fffffffu;
    memcpy(&c->vfp[vd * 4u], &w, 4);
}
void qs_vneg_f64(QsCpu *c, uint32_t vd, uint32_t vm) {
    uint64_t w; qs_check_vfp(vm * 8u, 8u); qs_check_vfp(vd * 8u, 8u);
    memcpy(&w, &c->vfp[vm * 8u], 8); w ^= (uint64_t)1 << 63;
    memcpy(&c->vfp[vd * 8u], &w, 8);
}
void qs_vabs_f64(QsCpu *c, uint32_t vd, uint32_t vm) {
    uint64_t w; qs_check_vfp(vm * 8u, 8u); qs_check_vfp(vd * 8u, 8u);
    memcpy(&w, &c->vfp[vm * 8u], 8); w &= ~((uint64_t)1 << 63);
    memcpy(&c->vfp[vd * 8u], &w, 8);
}

static uint32_t qs_vf2i(double x, uint32_t is_signed) {
    if (x != x) return 0x80000000u;
    if (is_signed) {
        if (x >= 2147483648.0 || x <= -2147483649.0) return 0x80000000u;
        return (uint32_t)(int32_t)x;
    }
    if (x >= 4294967296.0 || x <= -1.0) return 0x80000000u;
    return (uint32_t)x;
}

void qs_vcvt_scalar(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind) {
    uint32_t raw = 0;
    switch (kind) {
    case 0u: qs_wd(c, vd, (double)qs_s(c, vm)); break;
    case 1u: qs_ws(c, vd, (float)qs_d(c, vm)); break;
    case 2u: qs_check_vfp(vm * 4u, 4u); memcpy(&raw, &c->vfp[vm * 4u], 4); qs_ws(c, vd, (float)(int32_t)raw); break;
    case 3u: qs_check_vfp(vm * 4u, 4u); memcpy(&raw, &c->vfp[vm * 4u], 4); qs_ws(c, vd, (float)raw); break;
    case 4u: qs_check_vfp(vm * 4u, 4u); memcpy(&raw, &c->vfp[vm * 4u], 4); qs_wd(c, vd, (double)(int32_t)raw); break;
    case 5u: qs_check_vfp(vm * 4u, 4u); memcpy(&raw, &c->vfp[vm * 4u], 4); qs_wd(c, vd, (double)raw); break;
    case 6u: raw = qs_vf2i((double)qs_s(c, vm), 1u); qs_check_vfp(vd * 4u, 4u); memcpy(&c->vfp[vd * 4u], &raw, 4); break;
    case 7u: raw = qs_vf2i((double)qs_s(c, vm), 0u); qs_check_vfp(vd * 4u, 4u); memcpy(&c->vfp[vd * 4u], &raw, 4); break;
    case 8u: raw = qs_vf2i(qs_d(c, vm), 1u); qs_check_vfp(vd * 4u, 4u); memcpy(&c->vfp[vd * 4u], &raw, 4); break;
    case 9u: raw = qs_vf2i(qs_d(c, vm), 0u); qs_check_vfp(vd * 4u, 4u); memcpy(&c->vfp[vd * 4u], &raw, 4); break;
    default: break;
    }
}

uint32_t qs_vfp_get_lane(QsCpu *c, uint32_t vd, uint32_t idx, uint32_t bytes) {
    uint32_t off = vd * 8u + idx * bytes, v = 0;
    qs_check_vfp(off, bytes);
    for (uint32_t k = 0; k < bytes; k++) v |= (uint32_t)c->vfp[off + k] << (8u * k);
    return v;
}
void qs_vfp_set_lane(QsCpu *c, uint32_t vd, uint32_t idx, uint32_t bytes, uint32_t val) {
    uint32_t off = vd * 8u + idx * bytes;
    qs_check_vfp(off, bytes);
    for (uint32_t k = 0; k < bytes; k++) c->vfp[off + k] = (uint8_t)(val >> (8u * k));
}
void qs_vdup_core(QsCpu *c, uint32_t vd, uint32_t val, uint32_t bits, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u;
    qs_check_vfp(vd * 8u, total);
    for (uint32_t k = 0; k < total; k += eb)
        for (uint32_t j = 0; j < eb; j++)
            c->vfp[vd * 8u + k + j] = (uint8_t)(val >> (8u * j));
}

uint32_t qs_arena_cksum(void) {
    uint32_t h = 0x811c9dc5u;
    for (uint32_t i = 0; i < QS_ARENA_SIZE; i++) {
        h ^= qs_arena[i];
        h *= 0x01000193u;
    }
    return h;
}
