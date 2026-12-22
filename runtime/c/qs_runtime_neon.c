/* Quarkstar runtime NEON/VFP helper extensions (C runtime).
 * Original code shared with lifter/emit_c.py; strict-FP guest helpers
 * that were previously emitted only into self-contained differential tests.
 * No game data. */
#include "qs_runtime.h"

#include <string.h>

void qs_neon_cvt_fix(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t fbits, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    double scale = (double)((uint64_t)1u << fbits);
    for (lane = 0; lane < lanes; lane++) {
        uint32_t in = 0, out = 0;
        memcpy(&in, &c->vfp[vm * 8u + lane * 4u], 4);
        if (kind == 0u) {
            float f;
            int32_t v;
            memcpy(&f, &in, 4);
            if (f != f) v = 0;
            else {
                double scaled = (double)f * scale;
                if (scaled >= 2147483648.0) v = 0x7fffffff;
                else if (scaled <= -2147483648.0) v = (int32_t)-2147483648LL;
                else v = (int32_t)scaled;
            }
            out = (uint32_t)v;
        } else if (kind == 1u) {
            float f;
            memcpy(&f, &in, 4);
            if (f != f) out = 0u;
            else {
                double scaled = (double)f * scale;
                if (scaled <= 0.0) out = 0u;
                else if (scaled >= 4294967296.0) out = 0xffffffffu;
                else out = (uint32_t)scaled;
            }
        } else if (kind == 2u) {
            float f = (float)((double)(int32_t)in / scale);
            memcpy(&out, &f, 4);
        } else {
            float f = (float)((double)in / scale);
            memcpy(&out, &f, 4);
        }
        memcpy(&c->vfp[vd * 8u + lane * 4u], &out, 4);
    }
}

uint32_t qs_ror32(uint32_t v, uint32_t n) {
    n &= 31u;
    return n ? ((v >> n) | (v << (32u - n))) : v;
}

static uint64_t qs_sext(uint64_t v, uint32_t bytes) {
    uint32_t bits = bytes * 8u;
    if (bits >= 64u) return v;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    uint64_t sign = (uint64_t)1 << (bits - 1u);
    v &= mask;
    return (v & sign) ? (v | ~mask) : v;
}

void qs_neon_vmvn(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t q) {
    uint32_t nb = q ? 16u : 8u, k;
    for (k = 0; k < nb; k++) c->vfp[vd * 8u + k] = (uint8_t)~c->vfp[vm * 8u + k];
}

void qs_neon_vrev(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t eb, uint32_t revb, uint32_t q) {
    uint8_t src[16];
    uint32_t nb = q ? 16u : 8u, k, chunk_bytes = revb / 8u, elems = revb / (eb * 8u), chunks = nb / chunk_bytes, ci, ei;
    for (k = 0; k < nb; k++) src[k] = c->vfp[vm * 8u + k];
    for (ci = 0; ci < chunks; ci++) {
        for (ei = 0; ei < elems; ei++) {
            uint32_t src_elem = ci * elems + (elems - 1u - ei);
            for (k = 0; k < eb; k++)
                c->vfp[vd * 8u + ci * chunk_bytes + ei * eb + k] = src[src_elem * eb + k];
        }
    }
}

void qs_neon_recpe(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    for (lane = 0; lane < lanes; lane++) {
        uint32_t bits = 0, out, sign, ab;
        memcpy(&bits, &c->vfp[vm * 8u + lane * 4u], 4);
        sign = bits & 0x80000000u;
        ab = bits & 0x7fffffffu;
        if (ab == 0u) out = sign | 0x7f800000u;
        else if (ab >= 0x7f800000u) out = (ab > 0x7f800000u) ? 0x7fc00000u : sign;
        else if (kind == 1u && sign) out = 0x7fc00000u;
        else {
            uint32_t gb = ((kind == 0u) ? (0x7ef311c3u - ab) : (0x5f3759dfu - (ab >> 1u))) | sign;
            float x, y;
            memcpy(&x, &bits, 4);
            memcpy(&y, &gb, 4);
            if (kind == 0u) { y = y * (2.0f - x * y); y = y * (2.0f - x * y); }
            else { y = y * (1.5f - 0.5f * x * y * y); y = y * (1.5f - 0.5f * x * y * y); }
            memcpy(&out, &y, 4);
        }
        memcpy(&c->vfp[vd * 8u + lane * 4u], &out, 4);
    }
}

void qs_neon_vdup(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t bits, uint32_t index, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, k;
    uint64_t val = qs_vget(c, vm * 8u + index * eb, eb);
    for (k = 0; k < total; k += eb) qs_vput(c, vd * 8u + k, eb, val);
}

void qs_neon_vmovn(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t bits) {
    unsigned char src[16];
    uint32_t lanes = 128u / bits, srcb = bits / 8u, dstb = srcb / 2u, lane, k;
    for (k = 0; k < 16u; k++) src[k] = c->vfp[vm * 8u + k];
    for (lane = 0; lane < lanes; lane++)
        for (k = 0; k < dstb; k++)
            c->vfp[vd * 8u + lane * dstb + k] = src[lane * srcb + k];
}

void qs_neon_cmp0(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    for (lane = 0; lane < lanes; lane++) {
        float a;
        uint32_t out;
        int cond;
        memcpy(&a, &c->vfp[vm * 8u + lane * 4u], 4);
        if (kind == 0u) cond = (a > 0.0f);
        else if (kind == 1u) cond = (a >= 0.0f);
        else if (kind == 2u) cond = (a == 0.0f);
        else if (kind == 3u) cond = (a <= 0.0f);
        else cond = (a < 0.0f);
        out = cond ? 0xffffffffu : 0u;
        memcpy(&c->vfp[vd * 8u + lane * 4u], &out, 4);
    }
}

void qs_neon_cmp0_i(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t bits, uint32_t kind, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, lanes = total / eb, lane;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_vget(c, vm * 8u + lane * eb, eb);
        int64_t sa = (int64_t)qs_sext(a, eb);
        int cond;
        if (kind == 2u) cond = (a == 0u);
        else if (kind == 0u) cond = (sa > 0);
        else if (kind == 1u) cond = (sa >= 0);
        else if (kind == 3u) cond = (sa <= 0);
        else cond = (sa < 0);
        qs_vput(c, vd * 8u + lane * eb, eb, cond ? mask : 0u);
    }
}

void qs_neon_perm(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t bits, uint32_t q) {
    uint8_t a[16], b[16], da[16], db[16];
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, n = total / eb, i, k;
    for (i = 0; i < n; i++) {
        for (k = 0; k < eb; k++) {
            a[i * eb + k] = c->vfp[vd * 8u + i * eb + k];
            b[i * eb + k] = c->vfp[vm * 8u + i * eb + k];
        }
    }
    if (kind == 0u) {
        uint32_t chunk = 8u / eb, pairs = chunk / 2u, chunks = n / chunk, ci, p;
        for (ci = 0; ci < chunks; ci++) {
            for (p = 0; p < pairs; p++) {
                uint32_t i0 = ci * chunk + 2u * p, i1 = i0 + 1u;
                for (k = 0; k < eb; k++) {
                    da[i0 * eb + k] = a[i0 * eb + k];
                    da[i1 * eb + k] = b[i0 * eb + k];
                    db[i0 * eb + k] = a[i1 * eb + k];
                    db[i1 * eb + k] = b[i1 * eb + k];
                }
            }
        }
    } else if (kind == 1u) {
        for (i = 0; i < n; i++) {
            uint32_t pos = 2u * i;
            for (k = 0; k < eb; k++) {
                if (pos < n) {
                    da[pos * eb + k] = a[i * eb + k];
                    da[(pos + 1u) * eb + k] = b[i * eb + k];
                } else {
                    db[(pos - n) * eb + k] = a[i * eb + k];
                    db[(pos - n + 1u) * eb + k] = b[i * eb + k];
                }
            }
        }
    } else {
        for (i = 0; i < n; i++) {
            uint32_t je = 2u * i, jo = je + 1u;
            const uint8_t *se = (je < n) ? &a[je * eb] : &b[(je - n) * eb];
            const uint8_t *so = (jo < n) ? &a[jo * eb] : &b[(jo - n) * eb];
            for (k = 0; k < eb; k++) { da[i * eb + k] = se[k]; db[i * eb + k] = so[k]; }
        }
    }
    for (i = 0; i < total; i++) { c->vfp[vd * 8u + i] = da[i]; c->vfp[vm * 8u + i] = db[i]; }
}

void qs_neon_vext(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t off, uint32_t q) {
    uint8_t src[32];
    uint32_t nb = q ? 16u : 8u, k;
    for (k = 0; k < nb; k++) { src[k] = c->vfp[vn * 8u + k]; src[nb + k] = c->vfp[vm * 8u + k]; }
    for (k = 0; k < nb; k++) c->vfp[vd * 8u + k] = src[off + k];
}

static uint64_t qs_le_get(const unsigned char *buf, uint32_t off, uint32_t n) {
    uint64_t v = 0;
    uint32_t k;
    for (k = 0; k < n; k++) v |= (uint64_t)buf[off + k] << (8u * k);
    return v;
}

void qs_neon_diff(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t bits, uint32_t is_unsigned, uint32_t kind) {
    unsigned char sn[16], sm[8];
    uint32_t sb = bits / 8u, db = sb * 2u, lanes = 64u / bits, lane, k;
    uint64_t mask = (db == 8u) ? ~(uint64_t)0 : (((uint64_t)1 << (db * 8u)) - 1u);
    uint32_t nbytes = (kind == 1u || kind == 3u) ? 16u : 8u;
    for (k = 0; k < nbytes; k++) sn[k] = c->vfp[vn * 8u + k];
    for (k = 0; k < 8u; k++) sm[k] = c->vfp[vm * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a, b, res;
        if (kind == 0u || kind == 2u) {
            a = qs_le_get(sn, lane * sb, sb);
            b = qs_le_get(sm, lane * sb, sb);
            if (!is_unsigned) { a = qs_sext(a, sb); b = qs_sext(b, sb); }
        } else {
            a = qs_le_get(sn, lane * db, db);
            b = qs_le_get(sm, lane * sb, sb);
            if (!is_unsigned) b = qs_sext(b, sb);
        }
        res = (kind == 0u || kind == 1u) ? (a + b) : (a - b);
        qs_vput(c, vd * 8u + lane * db, db, res & mask);
    }
}

void qs_neon_long_mul(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t bits, uint32_t is_unsigned, uint32_t kind) {
    unsigned char sn[8], sm[8], sd[16];
    uint32_t sb = bits / 8u, db = sb * 2u, lanes = 64u / bits, lane, k;
    uint64_t mask = (db == 8u) ? ~(uint64_t)0 : (((uint64_t)1 << (db * 8u)) - 1u);
    for (k = 0; k < 8u; k++) { sn[k] = c->vfp[vn * 8u + k]; sm[k] = c->vfp[vm * 8u + k]; }
    for (k = 0; k < 16u; k++) sd[k] = c->vfp[vd * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_le_get(sn, lane * sb, sb);
        uint64_t b = qs_le_get(sm, lane * sb, sb);
        uint64_t prod, dval, res;
        if (!is_unsigned) { a = qs_sext(a, sb); b = qs_sext(b, sb); }
        prod = a * b;
        if (kind == 0u) res = prod;
        else {
            dval = qs_le_get(sd, lane * db, db);
            res = (kind == 1u) ? (dval + prod) : (dval - prod);
        }
        qs_vput(c, vd * 8u + lane * db, db, res & mask);
    }
}

void qs_neon_vshrn(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t width, uint32_t imm) {
    unsigned char src[16];
    uint32_t sb = width / 8u, db = sb / 2u, lanes = 128u / width, lane, k;
    for (k = 0; k < 16u; k++) src[k] = c->vfp[vm * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        uint32_t offv = lane * sb, offd = vd * 8u + lane * db;
        uint64_t in = 0, sh;
        for (k = 0; k < sb; k++) in |= (uint64_t)src[offv + k] << (8u * k);
        sh = in >> imm;
        for (k = 0; k < db; k++) c->vfp[offd + k] = (uint8_t)(sh >> (8u * k));
    }
}

void qs_neon_scalar_fma(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t lane_idx, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    uint32_t bb = 0;
    float b;
    memcpy(&bb, &c->vfp[vm * 8u + lane_idx * 4u], 4);
    memcpy(&b, &bb, 4);
    for (lane = 0; lane < lanes; lane++) {
        float a, d, p, r;
        uint32_t ab = 0, db = 0;
        memcpy(&ab, &c->vfp[vn * 8u + lane * 4u], 4);
        memcpy(&db, &c->vfp[vd * 8u + lane * 4u], 4);
        memcpy(&a, &ab, 4);
        memcpy(&d, &db, 4);
        p = a * b;
        if (kind == 0u) r = d + p;
        else if (kind == 1u) r = d - p;
        else r = p;
        memcpy(&db, &r, 4);
        memcpy(&c->vfp[vd * 8u + lane * 4u], &db, 4);
    }
}

void qs_neon_scalar_mul_i(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t bits, uint32_t lane_idx, uint32_t kind, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, lanes = total / eb, lane;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    uint64_t b = qs_vget(c, vm * 8u + lane_idx * eb, eb);
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_vget(c, vn * 8u + lane * eb, eb);
        uint64_t d = (kind == 2u) ? 0u : qs_vget(c, vd * 8u + lane * eb, eb);
        uint64_t p = (a * b) & mask;
        uint64_t res = (kind == 0u) ? (d + p) : (kind == 1u) ? (d - p) : p;
        qs_vput(c, vd * 8u + lane * eb, eb, res & mask);
    }
}

void qs_neon_vshl_reg(QsCpu *c, uint32_t vd, uint32_t shift_vn, uint32_t data_vm, uint32_t bits, uint32_t is_unsigned, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, lanes = total / eb, lane;
    uint64_t mask = (eb == 8u) ? ~(uint64_t)0 : (((uint64_t)1 << (eb * 8u)) - 1u);
    for (lane = 0; lane < lanes; lane++) {
        uint64_t data = qs_vget(c, data_vm * 8u + lane * eb, eb);
        uint64_t shbits = qs_vget(c, shift_vn * 8u + lane * eb, eb);
        uint64_t res;
        if (is_unsigned) {
            res = (shbits >= bits) ? 0u : ((data << shbits) & mask);
        } else {
            int64_t sh = (int64_t)qs_sext(shbits, eb);
            if (sh >= 0) {
                res = ((uint64_t)sh >= bits) ? 0u : ((data << (uint32_t)sh) & mask);
            } else {
                uint64_t r = (uint64_t)(-sh);
                if (r >= bits) res = ((data >> (bits - 1u)) & 1u) ? mask : 0u;
                else res = ((uint64_t)((int64_t)(qs_sext(data, eb)) >> r)) & mask;
            }
        }
        qs_vput(c, vd * 8u + lane * eb, eb, res & mask);
    }
}

void qs_neon_cmp_i(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t bits, uint32_t kind, uint32_t is_unsigned, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, lanes = total / eb, lane;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_vget(c, vn * 8u + lane * eb, eb);
        uint64_t b = qs_vget(c, vm * 8u + lane * eb, eb);
        uint64_t out;
        int cond;
        if (kind == 0u || kind == 1u) {
            if (is_unsigned) cond = (kind == 0u) ? (a > b) : (a >= b);
            else {
                int64_t sa = (int64_t)qs_sext(a, eb), sb = (int64_t)qs_sext(b, eb);
                cond = (kind == 0u) ? (sa > sb) : (sa >= sb);
            }
        } else if (kind == 2u) cond = (a == b);
        else cond = ((a & b) != 0u);
        out = cond ? mask : 0u;
        qs_vput(c, vd * 8u + lane * eb, eb, out);
    }
}

void qs_neon_cmp_f32(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    for (lane = 0; lane < lanes; lane++) {
        float a, b;
        uint32_t out;
        int cond;
        memcpy(&a, &c->vfp[vn * 8u + lane * 4u], 4);
        memcpy(&b, &c->vfp[vm * 8u + lane * 4u], 4);
        if (kind == 0u) cond = (a > b);
        else if (kind == 1u) cond = (a >= b);
        else cond = (a == b);
        out = cond ? 0xffffffffu : 0u;
        memcpy(&c->vfp[vd * 8u + lane * 4u], &out, 4);
    }
}

void qs_neon_recps(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    for (lane = 0; lane < lanes; lane++) {
        float a, b, p, r;
        uint32_t out;
        memcpy(&a, &c->vfp[vn * 8u + lane * 4u], 4);
        memcpy(&b, &c->vfp[vm * 8u + lane * 4u], 4);
        p = a * b;
        r = (kind == 0u) ? (2.0f - p) : ((3.0f - p) * 0.5f);
        memcpy(&out, &r, 4);
        memcpy(&c->vfp[vd * 8u + lane * 4u], &out, 4);
    }
}

void qs_neon_pair_i(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t bits, uint32_t kind, uint32_t is_unsigned) {
    uint32_t eb = bits / 8u, src_lanes = 64u / bits, pairs = src_lanes / 2u, p;
    uint64_t mask = ((uint64_t)1 << bits) - 1u, out[8];
    for (p = 0; p < pairs; p++) {
        int side;
        for (side = 0; side < 2; side++) {
            uint32_t base = side ? vm : vn;
            uint64_t a = qs_vget(c, base * 8u + (2u * p) * eb, eb);
            uint64_t b = qs_vget(c, base * 8u + (2u * p + 1u) * eb, eb);
            uint64_t res;
            if (kind == 0u) res = (a + b) & mask;
            else if (is_unsigned) res = (kind == 1u) ? (a > b ? a : b) : (a < b ? a : b);
            else {
                int64_t sa = (int64_t)qs_sext(a, eb), sb = (int64_t)qs_sext(b, eb);
                res = (kind == 1u) ? ((sa > sb) ? a : b) : ((sa < sb) ? a : b);
            }
            out[side * pairs + p] = res;
        }
    }
    for (p = 0; p < src_lanes; p++) qs_vput(c, vd * 8u + p * eb, eb, out[p]);
}

static uint32_t qs_fminmax_pair_bits(uint32_t ba, uint32_t bb, uint32_t is_min) {
    float fa, fb;
    memcpy(&fa, &ba, 4);
    memcpy(&fb, &bb, 4);
    if (fa != fa || fb != fb) return 0x7fc00000u;
    if (fa == 0.0f && fb == 0.0f) {
        uint32_t sa = ba & 0x80000000u, sb = bb & 0x80000000u;
        return is_min ? (sa | sb) : (sa & sb);
    }
    if (fa > fb) return is_min ? bb : ba;
    return is_min ? ba : bb;
}

void qs_neon_pair_f32(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t kind) {
    uint32_t a0, a1, b0, b1, r0, r1;
    memcpy(&a0, &c->vfp[vn * 8u], 4);
    memcpy(&a1, &c->vfp[vn * 8u + 4u], 4);
    memcpy(&b0, &c->vfp[vm * 8u], 4);
    memcpy(&b1, &c->vfp[vm * 8u + 4u], 4);
    if (kind == 0u) {
        float fa0, fa1, fb0, fb1, fr0, fr1;
        memcpy(&fa0, &a0, 4); memcpy(&fa1, &a1, 4);
        memcpy(&fb0, &b0, 4); memcpy(&fb1, &b1, 4);
        fr0 = fa0 + fa1; fr1 = fb0 + fb1;
        memcpy(&r0, &fr0, 4); memcpy(&r1, &fr1, 4);
    } else {
        uint32_t is_min = (kind == 2u) ? 1u : 0u;
        r0 = qs_fminmax_pair_bits(a0, a1, is_min);
        r1 = qs_fminmax_pair_bits(b0, b1, is_min);
    }
    memcpy(&c->vfp[vd * 8u], &r0, 4);
    memcpy(&c->vfp[vd * 8u + 4u], &r1, 4);
}

void qs_neon_mla_i(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t bits, uint32_t kind, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, lanes = total / eb, lane;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_vget(c, vn * 8u + lane * eb, eb);
        uint64_t b = qs_vget(c, vm * 8u + lane * eb, eb);
        uint64_t d = qs_vget(c, vd * 8u + lane * eb, eb);
        uint64_t res = (kind == 0u) ? (d + a * b) : (d - a * b);
        qs_vput(c, vd * 8u + lane * eb, eb, res & mask);
    }
}

void qs_neon_replicate(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t eb, uint32_t count) {
    uint32_t k;
    uint64_t val = 0;
    for (k = 0; k < eb; k++) val |= (uint64_t)qs_ld8(addr + k) << (8u * k);
    for (k = 0; k < count * 8u; k += eb) qs_vput(c, vd * 8u + k, eb, val);
}

void qs_neon_struct(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t streams,
                           uint32_t spacing, uint32_t pairs, uint32_t eb, uint32_t load) {
    uint32_t elements = 8u / eb, pair, e, s, k;
    for (pair = 0; pair < pairs; pair++)
        for (e = 0; e < elements; e++)
            for (s = 0; s < streams; s++) {
                uint32_t dreg = vd + s * spacing + pair;
                uint32_t off = dreg * 8u + e * eb;
                for (k = 0; k < eb; k++) {
                    if (load) c->vfp[off + k] = (uint8_t)qs_ld8(addr + k);
                    else qs_st8(addr + k, c->vfp[off + k]);
                }
                addr += eb;
            }
}

void qs_neon_addhn(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm,
                          uint32_t bits, uint32_t is_sub, uint32_t round) {
    unsigned char sn[16], sm[16];
    uint32_t sb = bits / 8u, db = sb / 2u, lanes = 128u / bits, lane, k;
    uint64_t src_mask = (bits == 64u) ? ~(uint64_t)0 : (((uint64_t)1 << bits) - 1u);
    uint64_t dst_mask = ((uint64_t)1 << (db * 8u)) - 1u;
    uint64_t rnd = round ? ((uint64_t)1 << (db * 8u - 1u)) : 0u;
    for (k = 0; k < sb * lanes; k++) { sn[k] = c->vfp[vn * 8u + k]; sm[k] = c->vfp[vm * 8u + k]; }
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_le_get(sn, lane * sb, sb);
        uint64_t b = qs_le_get(sm, lane * sb, sb);
        uint64_t raw = (is_sub ? (a - b) : (a + b)) + rnd;
        raw &= src_mask;
        qs_vput(c, vd * 8u + lane * db, db, (raw >> (db * 8u)) & dst_mask);
    }
}

static int64_t qs_neon_asr64(int64_t v, uint32_t s) {
    if (s == 0u) return v;
    if (s >= 64u) return v < 0 ? -1 : 0;
    return v >= 0 ? (v >> s) : ~((~v) >> s);
}

void qs_neon_qdml(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm,
                         uint32_t bits, uint32_t kind) {
    unsigned char sn[8], sm[8], sd[16];
    uint32_t sb = bits / 8u, db = sb * 2u, dbits = db * 8u, lanes = 64u / bits, lane, k;
    uint64_t dmask = (dbits == 64u) ? ~(uint64_t)0 : (((uint64_t)1 << dbits) - 1u);
    int64_t dmax = (dbits == 64u) ? INT64_MAX : INT32_MAX;
    int64_t dmin = (dbits == 64u) ? INT64_MIN : INT32_MIN;
    uint64_t pos_limit = (dbits == 64u) ? (uint64_t)INT64_MAX : (uint64_t)INT32_MAX;
    uint64_t neg_limit = (dbits == 64u) ? ((uint64_t)1 << 63) : ((uint64_t)1 << 31);
    for (k = 0; k < 8u; k++) { sn[k] = c->vfp[vn * 8u + k]; sm[k] = c->vfp[vm * 8u + k]; }
    for (k = 0; k < 16u; k++) sd[k] = c->vfp[vd * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        int64_t a = (int64_t)qs_sext(qs_le_get(sn, lane * sb, sb), sb);
        int64_t b = (int64_t)qs_sext(qs_le_get(sm, lane * sb, sb), sb);
        uint64_t ua = a < 0 ? (uint64_t)(-a) : (uint64_t)a;
        uint64_t ub = b < 0 ? (uint64_t)(-b) : (uint64_t)b;
        uint64_t mag = ua * ub * 2u;
        int neg = (a < 0) != (b < 0);
        int sat = 0;
        int64_t res;
        if (mag > (neg ? neg_limit : pos_limit)) {
            res = neg ? dmin : dmax;
            sat = 1;
        } else {
            res = neg ? -(int64_t)mag : (int64_t)mag;
        }
        if (kind != 0u) {
            int64_t dval = (int64_t)qs_sext(qs_le_get(sd, lane * db, db), db);
            if (kind == 1u) {
                if (res > 0 && dval > INT64_MAX - res) { res = INT64_MAX; sat = 1; }
                else if (res < 0 && dval < INT64_MIN - res) { res = INT64_MIN; sat = 1; }
                else res = dval + res;
            } else {
                if (res < 0 && dval > INT64_MAX + res) { res = INT64_MAX; sat = 1; }
                else if (res > 0 && dval < INT64_MIN + res) { res = INT64_MIN; sat = 1; }
                else res = dval - res;
            }
            if (res > dmax) { res = dmax; sat = 1; }
            else if (res < dmin) { res = dmin; sat = 1; }
        }
        if (sat) c->q = 1u;
        qs_vput(c, vd * 8u + lane * db, db, (uint64_t)res & dmask);
    }
}

void qs_neon_shrn(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t width,
                         uint32_t imm, uint32_t kind) {
    unsigned char src[16];
    uint32_t sb = width / 8u, db = sb / 2u, lanes = 128u / width, lane, k;
    uint32_t rounded = (kind == 1u || kind == 3u || kind == 5u || kind == 7u);
    uint32_t signed_src = (kind == 2u || kind == 3u || kind == 6u || kind == 7u);
    uint32_t saturating = (kind >= 2u);
    uint32_t unsigned_dst = (kind == 4u || kind == 5u || kind == 6u || kind == 7u);
    uint64_t dmask = (db * 8u == 64u) ? ~(uint64_t)0 : (((uint64_t)1 << (db * 8u)) - 1u);
    int64_t dsmax = (int64_t)(dmask >> 1);
    int64_t dsmin = -dsmax - 1;
    for (k = 0; k < sb * lanes; k++) src[k] = c->vfp[vm * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        uint64_t raw = qs_le_get(src, lane * sb, sb);
        uint64_t out = 0;
        uint32_t sat = 0;
        if (signed_src) {
            uint64_t sbits = (uint64_t)(int64_t)qs_sext(raw, sb);
            int64_t val = qs_neon_asr64((int64_t)sbits, imm);
            if (rounded && imm > 0u) val += (int64_t)((sbits >> (imm - 1u)) & 1u);
            if (saturating) {
                if (unsigned_dst) {
                    if (val < 0) { out = 0; sat = 1; }
                    else if ((uint64_t)val > dmask) { out = dmask; sat = 1; }
                    else out = (uint64_t)val;
                } else {
                    if (val > dsmax) { out = (uint64_t)dsmax; sat = 1; }
                    else if (val < dsmin) { out = (uint64_t)dsmin; sat = 1; }
                    else out = (uint64_t)val;
                }
            } else {
                out = (uint64_t)val & dmask;
            }
        } else {
            uint64_t val = raw >> imm;
            if (rounded && imm > 0u) val += (raw >> (imm - 1u)) & 1u;
            if (saturating) {
                if (unsigned_dst) {
                    if (val > dmask) { out = dmask; sat = 1; }
                    else out = val;
                } else {
                    if (val > (uint64_t)dsmax) { out = (uint64_t)dsmax; sat = 1; }
                    else out = val;
                }
            } else {
                out = val & dmask;
            }
        }
        if (sat) c->q = 1u;
        qs_vput(c, vd * 8u + lane * db, db, out & dmask);
    }
}

void qs_neon_qmovn(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t bits, uint32_t kind) {
    unsigned char src[16];
    uint32_t sb = bits / 8u, db = sb / 2u, lanes = 128u / bits, lane, k;
    uint64_t dmask = ((uint64_t)1 << (db * 8u)) - 1u;
    int64_t dsmax = (int64_t)(dmask >> 1);
    int64_t dsmin = -dsmax - 1;
    for (k = 0; k < sb * lanes; k++) src[k] = c->vfp[vm * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        uint64_t raw = qs_le_get(src, lane * sb, sb);
        int64_t val;
        uint64_t out;
        if (kind == 1u) {
            val = (int64_t)qs_sext(raw, sb);
            if (val > dsmax) { val = dsmax; c->q = 1u; }
            else if (val < dsmin) { val = dsmin; c->q = 1u; }
            out = (uint64_t)val & dmask;
        } else if (kind == 2u) {
            if (raw > dmask) { out = dmask; c->q = 1u; }
            else out = raw;
        } else {
            val = (int64_t)qs_sext(raw, sb);
            if (val < 0) { out = 0; c->q = 1u; }
            else if ((uint64_t)val > dmask) { out = dmask; c->q = 1u; }
            else out = (uint64_t)val;
        }
        qs_vput(c, vd * 8u + lane * db, db, out);
    }
}

void qs_neon_tbl(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm,
                        uint32_t length, uint32_t is_tbx) {
    uint8_t idx[8], old[8], table[32], out[8];
    uint32_t k, r, nbytes = 8u * length;
    for (k = 0; k < 8u; k++) { idx[k] = c->vfp[vm * 8u + k]; old[k] = c->vfp[vd * 8u + k]; }
    for (r = 0; r < length; r++)
        for (k = 0; k < 8u; k++) table[r * 8u + k] = c->vfp[(vn + r) * 8u + k];
    for (k = 0; k < 8u; k++) {
        if (idx[k] < nbytes) out[k] = table[idx[k]];
        else out[k] = is_tbx ? old[k] : 0u;
    }
    for (k = 0; k < 8u; k++) c->vfp[vd * 8u + k] = out[k];
}

void qs_neon_long_mul_scalar(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm,
                                    uint32_t lane_idx, uint32_t bits, uint32_t is_unsigned,
                                    uint32_t kind) {
    unsigned char sn[8], sm[8], sd[16];
    uint32_t sb = bits / 8u, db = sb * 2u, lanes = 64u / bits, lane, k;
    uint64_t mask = (db == 8u) ? ~(uint64_t)0 : (((uint64_t)1 << (db * 8u)) - 1u);
    uint64_t b;
    for (k = 0; k < 8u; k++) { sn[k] = c->vfp[vn * 8u + k]; sm[k] = c->vfp[vm * 8u + k]; }
    for (k = 0; k < 16u; k++) sd[k] = c->vfp[vd * 8u + k];
    b = qs_le_get(sm, lane_idx * sb, sb);
    if (!is_unsigned) b = qs_sext(b, sb);
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_le_get(sn, lane * sb, sb);
        uint64_t prod, res;
        if (!is_unsigned) a = qs_sext(a, sb);
        prod = a * b;
        if (kind == 0u) res = prod;
        else {
            uint64_t dval = qs_le_get(sd, lane * db, db);
            res = (kind == 1u) ? (dval + prod) : (dval - prod);
        }
        qs_vput(c, vd * 8u + lane * db, db, res & mask);
    }
}

