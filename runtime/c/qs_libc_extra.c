/* Extended guest libc / Darwin / pthread / compiler-rt shims (C runtime).
 * Original code; no game data. Synthetic behavior only; deterministic clock
 * and RNG; all guest memory access goes through QsGuestMemory.
 */
#include "qs_libc.h"
#include "qs_threads.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#define lcx_strncasecmp _strnicmp
#else
#include <strings.h>
#define lcx_strncasecmp strncasecmp
#endif
#include <time.h>

/* ---- small guest helpers ------------------------------------------------ */

static int lcx_cstr(QsLibc *lc, uint32_t addr, char *out, uint32_t cap) {
    uint32_t i;
    if (out == NULL || cap == 0u) {
        return QS_ERR_ARG;
    }
    out[0] = '\0';
    if (addr == 0u) {
        return QS_OK;
    }
    for (i = 0u; i + 1u < cap && i < 2048u; i++) {
        uint32_t ch = 0u;
        if (qs_mem_read8(lc->mem, (addr + i) & 0xFFFFFFFFu, &ch) != QS_OK) {
            out[i] = '\0';
            return QS_ERR_UNMAPPED;
        }
        out[i] = (char)ch;
        if (ch == 0u) {
            return QS_OK;
        }
    }
    out[cap - 1u] = '\0';
    return QS_OK;
}

static uint32_t lcx_alloc(QsLibc *lc, uint32_t size) {
    int err = 0;
    uint32_t p;
    if (size == 0u) {
        size = 1u;
    }
    p = qs_heap_alloc(lc->heap, size, 4u, &err);
    return err == 0 ? p : 0u;
}

static uint32_t lcx_alloc_cstr(QsLibc *lc, const char *s) {
    uint32_t n = (uint32_t)strlen(s != NULL ? s : "");
    uint32_t p = lcx_alloc(lc, n + 1u);
    if (p != 0u) {
        (void)qs_mem_write(lc->mem, p,
                           (const uint8_t *)(s != NULL ? s : ""), n + 1u);
    }
    return p;
}

static float lcx_u32_to_f(uint32_t u) {
    float f;
    memcpy(&f, &u, 4u);
    return f;
}
static uint32_t lcx_f_to_u32(float f) {
    uint32_t u;
    memcpy(&u, &f, 4u);
    return u;
}
static double lcx_u64_to_d(uint64_t u) {
    double d;
    memcpy(&d, &u, 8u);
    return d;
}
static uint64_t lcx_d_to_u64(double d) {
    uint64_t u;
    memcpy(&u, &d, 8u);
    return u;
}
static uint64_t lcx_arg64(const QsCpu *cpu, uint32_t lo_reg) {
    return (uint64_t)cpu->r[lo_reg] | ((uint64_t)cpu->r[lo_reg + 1u] << 32);
}
static void lcx_ret64(QsCpu *cpu, uint64_t v) {
    cpu->r[0] = (uint32_t)(v & 0xFFFFFFFFu);
    cpu->r[1] = (uint32_t)(v >> 32);
}
static int lcx_f_result(QsCpu *cpu, float f) {
    if (isnan(f)) {
        f = lcx_u32_to_f(0x7fc00000u);
    }
    cpu->r[0] = lcx_f_to_u32(f);
    return QS_OK;
}
static int lcx_d_result(QsCpu *cpu, double d) {
    uint64_t u;
    if (isnan(d)) {
        d = lcx_u64_to_d(0x7ff8000000000000ULL);
    }
    u = lcx_d_to_u64(d);
    cpu->r[0] = (uint32_t)u;
    cpu->r[1] = (uint32_t)(u >> 32);
    return QS_OK;
}

/* ---- compiler-rt integer/float conversion helpers ----------------------- */

static int shim_divsi3(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    int32_t a = (int32_t)cpu->r[0], b = (int32_t)cpu->r[1];
    (void)u;
    (void)mem;
    cpu->r[0] = b != 0 ? (uint32_t)(a / b) : 0u;
    return QS_OK;
}
static int shim_udivsi3(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t a = cpu->r[0], b = cpu->r[1];
    (void)u;
    (void)mem;
    cpu->r[0] = b != 0u ? a / b : 0u;
    return QS_OK;
}
static int shim_modsi3(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    int32_t a = (int32_t)cpu->r[0], b = (int32_t)cpu->r[1];
    (void)u;
    (void)mem;
    cpu->r[0] = b != 0 ? (uint32_t)(a % b) : 0u;
    return QS_OK;
}
static int shim_umodsi3(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t a = cpu->r[0], b = cpu->r[1];
    (void)u;
    (void)mem;
    cpu->r[0] = b != 0u ? a % b : 0u;
    return QS_OK;
}
static int shim_divmodsi4(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    int32_t a = (int32_t)cpu->r[0], b = (int32_t)cpu->r[1];
    uint32_t remp = cpu->r[2];
    int32_t q = 0, r = 0;
    (void)u;
    if (b != 0) {
        q = a / b;
        r = a % b;
        if (remp != 0u) {
            (void)qs_mem_write32(mem, remp, (uint32_t)r);
        }
    }
    cpu->r[0] = (uint32_t)q;
    cpu->r[1] = (uint32_t)r;
    return QS_OK;
}
static int shim_udivmodsi4(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t a = cpu->r[0], b = cpu->r[1], remp = cpu->r[2];
    uint32_t q = 0u, r = 0u;
    (void)u;
    if (b != 0u) {
        q = a / b;
        r = a % b;
        if (remp != 0u) {
            (void)qs_mem_write32(mem, remp, r);
        }
    }
    cpu->r[0] = q;
    cpu->r[1] = r;
    return QS_OK;
}
static int shim_divdi3(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    int64_t a = (int64_t)lcx_arg64(cpu, 0u);
    int64_t b = (int64_t)lcx_arg64(cpu, 2u);
    (void)u;
    (void)mem;
    lcx_ret64(cpu, b != 0 ? (uint64_t)(a / b) : 0ull);
    return QS_OK;
}
static int shim_udivdi3(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    uint64_t a = lcx_arg64(cpu, 0u), b = lcx_arg64(cpu, 2u);
    (void)u;
    (void)mem;
    lcx_ret64(cpu, b != 0ull ? a / b : 0ull);
    return QS_OK;
}
static int shim_moddi3(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    int64_t a = (int64_t)lcx_arg64(cpu, 0u);
    int64_t b = (int64_t)lcx_arg64(cpu, 2u);
    (void)u;
    (void)mem;
    lcx_ret64(cpu, b != 0 ? (uint64_t)(a % b) : 0ull);
    return QS_OK;
}
static int shim_umoddi3(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    uint64_t a = lcx_arg64(cpu, 0u), b = lcx_arg64(cpu, 2u);
    (void)u;
    (void)mem;
    lcx_ret64(cpu, b != 0ull ? a % b : 0ull);
    return QS_OK;
}
static int64_t lcx_double_to_s64(double d) {
    if (isnan(d)) {
        return 0;
    }
    if (d >= 9223372036854775808.0) {
        return INT64_MAX;
    }
    if (d <= -9223372036854775808.0) {
        return INT64_MIN;
    }
    return (int64_t)d;
}
static uint64_t lcx_double_to_u64(double d) {
    if (isnan(d) || d <= 0.0) {
        return 0ull;
    }
    if (d >= 18446744073709551616.0) {
        return UINT64_MAX;
    }
    return (uint64_t)d;
}
static int shim_fixdfdi(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    double d = lcx_u64_to_d(lcx_arg64(cpu, 0u));
    (void)u;
    (void)mem;
    lcx_ret64(cpu, (uint64_t)lcx_double_to_s64(d));
    return QS_OK;
}
static int shim_fixunsdfdi(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    double d = lcx_u64_to_d(lcx_arg64(cpu, 0u));
    (void)u;
    (void)mem;
    lcx_ret64(cpu, lcx_double_to_u64(d));
    return QS_OK;
}
static int shim_fixsfdi(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    double d = (double)lcx_u32_to_f(cpu->r[0]);
    (void)u;
    (void)mem;
    lcx_ret64(cpu, (uint64_t)lcx_double_to_s64(d));
    return QS_OK;
}
static int shim_fixunssfdi(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    double d = (double)lcx_u32_to_f(cpu->r[0]);
    (void)u;
    (void)mem;
    lcx_ret64(cpu, lcx_double_to_u64(d));
    return QS_OK;
}
static int shim_floatdidf(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    double d = (double)(int64_t)lcx_arg64(cpu, 0u);
    (void)u;
    (void)mem;
    return lcx_d_result(cpu, d);
}
static int shim_floatundidf(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    double d = (double)lcx_arg64(cpu, 0u);
    (void)u;
    (void)mem;
    return lcx_d_result(cpu, d);
}
static int shim_floatdisf(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    float f = (float)(int64_t)lcx_arg64(cpu, 0u);
    (void)u;
    (void)mem;
    return lcx_f_result(cpu, f);
}
static int shim_floatundisf(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    float f = (float)lcx_arg64(cpu, 0u);
    (void)u;
    (void)mem;
    return lcx_f_result(cpu, f);
}

/* ---- ctype / assert ----------------------------------------------------- */

static uint32_t lcx_ctype_mask(uint32_t c) {
    enum {
        A = 0x100u, C = 0x200u, D = 0x400u, G = 0x800u, L = 0x1000u,
        P = 0x2000u, S = 0x4000u, U = 0x8000u, X = 0x10000u,
        B = 0x20000u, R = 0x40000u
    };
    if (c >= 0x80u) {
        return 0u;
    }
    if (c < 0x20u || c == 0x7Fu) {
        uint32_t mask = C;
        if (c == 9u || c == 10u || c == 11u || c == 12u || c == 13u) {
            mask |= S;
        }
        if (c == 9u) {
            mask |= B;
        }
        return mask;
    }
    if (c == 0x20u) {
        return S | B | R;
    }
    if (c >= '0' && c <= '9') {
        return D | X | G | R;
    }
    if (c >= 'A' && c <= 'Z') {
        uint32_t mask = A | U | G | R;
        if (c <= 'F') {
            mask |= X;
        }
        return mask;
    }
    if (c >= 'a' && c <= 'z') {
        uint32_t mask = A | L | G | R;
        if (c <= 'f') {
            mask |= X;
        }
        return mask;
    }
    return P | G | R;
}

static int shim_maskrune(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    cpu->r[0] = lcx_ctype_mask(cpu->r[0] & 0xFFu) & cpu->r[1];
    return QS_OK;
}

static int shim_tolower(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    int c = (int)cpu->r[0];
    (void)u;
    (void)mem;
    if (c >= 'A' && c <= 'Z') {
        c += 'a' - 'A';
    }
    cpu->r[0] = (uint32_t)c;
    return QS_OK;
}
static int shim_toupper(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    int c = (int)cpu->r[0];
    (void)u;
    (void)mem;
    if (c >= 'a' && c <= 'z') {
        c -= 'a' - 'A';
    }
    cpu->r[0] = (uint32_t)c;
    return QS_OK;
}

static int shim_assert_rtn(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    char func[64], expr[128];
    (void)mem;
    lcx_cstr(lc, cpu->r[0], func, sizeof func);
    lcx_cstr(lc, cpu->r[3], expr, sizeof expr);
    snprintf(lc->last_assert, sizeof lc->last_assert, "%s:%u: %s",
             func, cpu->r[2], expr);
    lc->assert_count++;
    return QS_ERR_UNSUPPORTED;
}

/* ---- extra strings / memory -------------------------------------------- */

static int shim_strrchr(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    QsLibc *lc = (QsLibc *)u;
    char s[2048];
    uint32_t i, last = 0u;
    uint32_t ch = cpu->r[1] & 0xFFu;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], s, sizeof s) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    for (i = 0u;; i++) {
        if ((uint8_t)s[i] == ch) {
            last = cpu->r[0] + i;
            if (s[i] == '\0') {
                break;
            }
        }
        if (s[i] == '\0') {
            break;
        }
    }
    cpu->r[0] = last;
    return QS_OK;
}
static int shim_strpbrk(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    QsLibc *lc = (QsLibc *)u;
    char s[2048], set[512];
    uint32_t i;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], s, sizeof s) != QS_OK ||
        lcx_cstr(lc, cpu->r[1], set, sizeof set) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    for (i = 0u; s[i] != '\0'; i++) {
        if (strchr(set, s[i]) != NULL) {
            cpu->r[0] = cpu->r[0] + i;
            return QS_OK;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}
static int shim_strcspn(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    QsLibc *lc = (QsLibc *)u;
    char s[2048], set[512];
    uint32_t i;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], s, sizeof s) != QS_OK ||
        lcx_cstr(lc, cpu->r[1], set, sizeof set) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    for (i = 0u; s[i] != '\0'; i++) {
        if (strchr(set, s[i]) != NULL) {
            break;
        }
    }
    cpu->r[0] = i;
    return QS_OK;
}
static int shim_memchr(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t addr = cpu->r[0], n = cpu->r[2], i;
    uint32_t ch = cpu->r[1] & 0xFFu;
    lc->import_calls++;
    for (i = 0u; i < n; i++) {
        uint32_t v = 0u;
        if (qs_mem_read8(mem, (addr + i) & 0xFFFFFFFFu, &v) != QS_OK) {
            break;
        }
        if (v == ch) {
            cpu->r[0] = addr + i;
            return QS_OK;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}
static int shim_strncat(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    char d[2048], s[2048];
    uint32_t n = cpu->r[2], dl, sl, i;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], d, sizeof d) != QS_OK ||
        lcx_cstr(lc, cpu->r[1], s, sizeof s) != QS_OK) {
        return QS_OK;
    }
    dl = (uint32_t)strlen(d);
    sl = (uint32_t)strlen(s);
    if (sl > n) {
        sl = n;
    }
    for (i = 0u; i < sl && dl + i + 1u < sizeof d; i++) {
        d[dl + i] = s[i];
    }
    d[dl + i] = '\0';
    (void)qs_mem_write(mem, cpu->r[0], (const uint8_t *)d,
                       (uint32_t)strlen(d) + 1u);
    cpu->r[0] = cpu->r[0];
    return QS_OK;
}
static int shim_strlcat(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    char d[2048], s[2048];
    uint32_t size = cpu->r[2], dl, sl, i;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], d, sizeof d) != QS_OK ||
        lcx_cstr(lc, cpu->r[1], s, sizeof s) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    dl = (uint32_t)strlen(d);
    sl = (uint32_t)strlen(s);
    if (size != 0u && dl < size - 1u) {
        for (i = 0u; i < sl && dl + i + 1u < size; i++) {
            d[dl + i] = s[i];
        }
        d[dl + i] = '\0';
        (void)qs_mem_write(mem, cpu->r[0], (const uint8_t *)d,
                           (uint32_t)strlen(d) + 1u);
    }
    cpu->r[0] = dl + sl;
    return QS_OK;
}
static int shim_strncasecmp(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    QsLibc *lc = (QsLibc *)u;
    char a[2048], b[2048];
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], a, sizeof a) != QS_OK ||
        lcx_cstr(lc, cpu->r[1], b, sizeof b) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    cpu->r[0] = (uint32_t)(int32_t)lcx_strncasecmp(a, b, cpu->r[2]);
    return QS_OK;
}
static int shim_strtok_r(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    char delims[512];
    uint32_t saveptr = cpu->r[2];
    uint32_t cur = cpu->r[0];
    uint32_t ch = 0u;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[1], delims, sizeof delims) != QS_OK ||
        saveptr == 0u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (cur == 0u) {
        (void)qs_mem_read32(mem, saveptr, &cur);
    }
    if (cur == 0u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    for (;;) {
        if (qs_mem_read8(mem, cur, &ch) != QS_OK || ch == 0u) {
            (void)qs_mem_write32(mem, saveptr, 0u);
            cpu->r[0] = 0u;
            return QS_OK;
        }
        if (strchr(delims, (int)ch) == NULL) {
            break;
        }
        cur = (cur + 1u) & 0xFFFFFFFFu;
    }
    {
        uint32_t start = cur;
        for (;;) {
            if (qs_mem_read8(mem, cur, &ch) != QS_OK) {
                ch = 0u;
            }
            if (ch == 0u) {
                (void)qs_mem_write32(mem, saveptr, 0u);
                cpu->r[0] = start;
                return QS_OK;
            }
            if (strchr(delims, (int)ch) != NULL) {
                (void)qs_mem_write8(mem, cur, 0u);
                (void)qs_mem_write32(mem, saveptr, (cur + 1u) & 0xFFFFFFFFu);
                cpu->r[0] = start;
                return QS_OK;
            }
            cur = (cur + 1u) & 0xFFFFFFFFu;
        }
    }
}
static int shim_strtok(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    if (lc->strtok_slot == 0u) {
        lc->strtok_slot = lcx_alloc(lc, 4u);
        if (lc->strtok_slot == 0u) {
            cpu->r[0] = 0u;
            return QS_OK;
        }
        (void)qs_mem_write32(mem, lc->strtok_slot, 0u);
    }
    cpu->r[2] = lc->strtok_slot;
    return shim_strtok_r(u, cpu, mem);
}
static int shim_basename(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    QsLibc *lc = (QsLibc *)u;
    char raw[2048];
    size_t n;
    const char *base;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], raw, sizeof raw) != QS_OK) {
        raw[0] = '\0';
    }
    n = strlen(raw);
    while (n > 0u && raw[n - 1u] == '/') {
        raw[n - 1u] = '\0';
        n--;
    }
    if (raw[0] == '\0') {
        base = "/";
    } else {
        const char *slash = strrchr(raw, '/');
        base = slash != NULL ? slash + 1 : raw;
        if (base[0] == '\0') {
            base = "/";
        }
    }
    cpu->r[0] = lcx_alloc_cstr(lc, base);
    return QS_OK;
}
static int shim_strerror_r(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    int code = (int)cpu->r[0];
    uint32_t buf = cpu->r[1], size = cpu->r[2];
    char text[128];
    const char *msg = "Unknown error";
    int ac = code < 0 ? -code : code;
    (void)u;
    switch (ac) {
        case 0: msg = "Undefined error: 0"; break;
        case 1: msg = "Operation not permitted"; break;
        case 2: msg = "No such file or directory"; break;
        case 12: msg = "Cannot allocate memory"; break;
        case 13: msg = "Permission denied"; break;
        case 22: msg = "Invalid argument"; break;
        case 35: msg = "Resource temporarily unavailable"; break;
        default: break;
    }
    snprintf(text, sizeof text, "%s", msg);
    if (buf != 0u && size != 0u) {
        uint32_t n = (uint32_t)strlen(text);
        if (n > size - 1u) {
            n = size - 1u;
        }
        (void)qs_mem_write(mem, buf, (const uint8_t *)text, n);
        (void)qs_mem_write8(mem, buf + n, 0u);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

/* Fortify checked string/memory helpers. */
static int shim_memcpy_chk(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    {
        uint32_t dst = cpu->r[0], src = cpu->r[1], n = cpu->r[2];
        uint8_t buf[256];
        uint32_t done = 0u;
        if (getenv("QS_TRACE_BIGCOPY") != NULL && n >= 1024u) {
            fprintf(stderr, "QS_BIGCOPY src=0x%08x dst=0x%08x n=%u lr=0x%08x\n",
                    (unsigned)src, (unsigned)dst, (unsigned)n, (unsigned)cpu->r[14]);
        }
        while (done < n) {
            uint32_t chunk = n - done;
            if (chunk > (uint32_t)sizeof buf) {
                chunk = (uint32_t)sizeof buf;
            }
            if (qs_mem_read(mem, src + done, buf, chunk) != QS_OK ||
                qs_mem_write(mem, dst + done, buf, chunk) != QS_OK) {
                break;
            }
            done += chunk;
        }
        cpu->r[0] = dst;
        return QS_OK;
    }
}
static int shim_memmove_chk(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t dst = cpu->r[0], src = cpu->r[1], n = cpu->r[2];
    uint8_t buf[256];
    uint32_t done = 0u;
    (void)u;
    if (getenv("QS_TRACE_BIGCOPY") != NULL && n >= 1024u) {
        fprintf(stderr, "QS_BIGCOPY src=0x%08x dst=0x%08x n=%u lr=0x%08x\n",
                (unsigned)src, (unsigned)dst, (unsigned)n, (unsigned)cpu->r[14]);
    }
    if (dst > src && dst < src + n) {
        while (done < n) {
            uint32_t chunk = n - done;
            uint32_t off;
            if (chunk > (uint32_t)sizeof buf) {
                chunk = (uint32_t)sizeof buf;
            }
            off = n - done - chunk;
            if (qs_mem_read(mem, src + off, buf, chunk) != QS_OK ||
                qs_mem_write(mem, dst + off, buf, chunk) != QS_OK) {
                break;
            }
            done += chunk;
        }
    } else {
        while (done < n) {
            uint32_t chunk = n - done;
            if (chunk > (uint32_t)sizeof buf) {
                chunk = (uint32_t)sizeof buf;
            }
            if (qs_mem_read(mem, src + done, buf, chunk) != QS_OK ||
                qs_mem_write(mem, dst + done, buf, chunk) != QS_OK) {
                break;
            }
            done += chunk;
        }
    }
    cpu->r[0] = dst;
    return QS_OK;
}
static int shim_memset_chk(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t dst = cpu->r[0], val = cpu->r[1] & 0xFFu, n = cpu->r[2];
    uint8_t buf[256];
    uint32_t done = 0u;
    (void)u;
    memset(buf, (int)val, sizeof buf);
    while (done < n) {
        uint32_t chunk = n - done;
        if (chunk > (uint32_t)sizeof buf) {
            chunk = (uint32_t)sizeof buf;
        }
        if (qs_mem_write(mem, dst + done, buf, chunk) != QS_OK) {
            break;
        }
        done += chunk;
    }
    cpu->r[0] = dst;
    return QS_OK;
}
static int lcx_strcpy_store(QsLibc *lc, uint32_t dst, const char *text) {
    return qs_mem_write(lc->mem, dst, (const uint8_t *)text,
                        (uint32_t)strlen(text) + 1u);
}
static int shim_strcpy_chk(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    QsLibc *lc = (QsLibc *)u;
    char s[2048];
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[1], s, sizeof s) == QS_OK) {
        (void)lcx_strcpy_store(lc, cpu->r[0], s);
    }
    return QS_OK;
}
static int shim_strncpy_chk(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    char s[2048];
    uint32_t n = cpu->r[2], i;
    (void)mem;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[1], s, sizeof s) != QS_OK) {
        s[0] = '\0';
    }
    for (i = 0u; i < n && i < sizeof s; i++) {
        (void)qs_mem_write8(lc->mem, cpu->r[0] + i,
                            (uint8_t)(i < strlen(s) ? s[i] : '\0'));
    }
    return QS_OK;
}
static int shim_strcat_chk(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    QsLibc *lc = (QsLibc *)u;
    char d[2048], s[2048];
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], d, sizeof d) != QS_OK ||
        lcx_cstr(lc, cpu->r[1], s, sizeof s) != QS_OK) {
        return QS_OK;
    }
    if (strlen(d) + strlen(s) + 1u < sizeof d) {
        strcat(d, s);
        (void)lcx_strcpy_store(lc, cpu->r[0], d);
    }
    return QS_OK;
}

/* ---- variadic argument readers ----------------------------------------- */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} LcxBuf;

static void lcx_buf_putn(LcxBuf *b, const char *s, size_t n) {
    if (b->len + n + 1u > b->cap) {
        size_t cap = b->cap != 0u ? b->cap : 64u;
        char *p;
        while (cap < b->len + n + 1u) {
            cap *= 2u;
        }
        p = (char *)realloc(b->data, cap);
        if (p == NULL) {
            return;
        }
        b->data = p;
        b->cap = cap;
    }
    if (n != 0u) {
        memcpy(b->data + b->len, s, n);
    }
    b->len += n;
    b->data[b->len] = '\0';
}

static void lcx_buf_puts(LcxBuf *b, const char *s) {
    lcx_buf_putn(b, s, strlen(s));
}

typedef struct {
    QsLibc *lc;
    QsCpu *cpu;
    uint32_t next_reg;
    uint32_t stack_off;
} LcxRegs;

static uint32_t lcx_regs_word(LcxRegs *r, int align8) {
    uint32_t sp = r->cpu->r[13];
    if (r->next_reg < 4u) {
        if (align8 && (r->next_reg & 1u)) {
            r->next_reg++;
        }
        if (r->next_reg < 4u) {
            return r->cpu->r[r->next_reg++];
        }
        r->stack_off = 0u;
    }
    {
        uint32_t val = 0u;
        if (align8 && (r->stack_off & 7u)) {
            r->stack_off = (r->stack_off + 7u) & ~7u;
        }
        (void)qs_mem_read32(r->lc->mem, (sp + r->stack_off) & 0xFFFFFFFFu,
                            &val);
        r->stack_off += 4u;
        return val;
    }
}

typedef struct {
    QsLibc *lc;
    uint32_t ptr;
} LcxPtr;

static uint32_t lcx_ptr_word(LcxPtr *r, int align8) {
    uint32_t val = 0u;
    if (align8) {
        r->ptr = (r->ptr + 7u) & ~7u;
    }
    (void)qs_mem_read32(r->lc->mem, r->ptr & 0xFFFFFFFFu, &val);
    r->ptr += 4u;
    return val;
}

typedef struct {
    QsLibc *lc;
    int is_ptr;
    LcxRegs regs;
    LcxPtr ptr;
} LcxSrc;

static uint32_t lcx_src_word(LcxSrc *s, int align8) {
    if (s->is_ptr) {
        return lcx_ptr_word(&s->ptr, align8);
    }
    return lcx_regs_word(&s->regs, align8);
}

static uint64_t lcx_src_u64(LcxSrc *s) {
    /* armv7-apple-ios keeps 8-byte varargs on a 4-byte grid; a double may
       start in r3 and continue at [sp] with no alignment padding. */
    uint64_t lo = (uint64_t)lcx_src_word(s, 0);
    uint64_t hi = (uint64_t)lcx_src_word(s, 0);
    return lo | (hi << 32);
}

/* ---- printf formatting ------------------------------------------------- */

static int lcx_format(QsLibc *lc, uint32_t fmt_addr, LcxSrc *src, LcxBuf *out) {
    char fmt[2048];
    size_t i, n;
    if (lcx_cstr(lc, fmt_addr, fmt, sizeof fmt) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    n = strlen(fmt);
    for (i = 0u; i < n; i++) {
        char ch = fmt[i];
        char flags[12];
        uint32_t nf = 0u;
        int has_width = 0, has_prec = 0;
        long width = 0, prec = 0;
        char length[4];
        uint32_t nl = 0u;
        char conv;
        char spec[80];
        int sp = 0;
        char tmp[2048];
        if (ch != '%') {
            lcx_buf_putn(out, &ch, 1u);
            continue;
        }
        i++;
        if (i >= n) {
            break;
        }
        if (fmt[i] == '%') {
            lcx_buf_putn(out, "%", 1u);
            continue;
        }
        while (i < n && strchr("-+0 #'", fmt[i]) != NULL && nf + 1u < sizeof flags) {
            flags[nf++] = fmt[i++];
        }
        flags[nf] = '\0';
        if (i < n && fmt[i] == '*') {
            int32_t w = (int32_t)lcx_src_word(src, 0);
            if (w < 0) {
                if (nf + 1u < sizeof flags) {
                    flags[nf++] = '-';
                    flags[nf] = '\0';
                }
                w = -w;
            }
            width = w;
            has_width = 1;
            i++;
        } else {
            long w = 0;
            int any = 0;
            while (i < n && fmt[i] >= '0' && fmt[i] <= '9') {
                w = w * 10 + (fmt[i] - '0');
                any = 1;
                i++;
            }
            if (any) {
                width = w;
                has_width = 1;
            }
        }
        if (i < n && fmt[i] == '.') {
            long p = 0;
            int any = 0;
            i++;
            if (i < n && fmt[i] == '*') {
                int32_t pv = (int32_t)lcx_src_word(src, 0);
                p = pv > 0 ? pv : 0;
                i++;
                any = 1;
            } else {
                while (i < n && fmt[i] >= '0' && fmt[i] <= '9') {
                    p = p * 10 + (fmt[i] - '0');
                    any = 1;
                    i++;
                }
            }
            if (any) {
                prec = p;
                has_prec = 1;
            }
        }
        while (i < n && strchr("hljztLq", fmt[i]) != NULL) {
            if ((fmt[i] == 'h' || fmt[i] == 'l') && i + 1u < n &&
                fmt[i + 1u] == fmt[i]) {
                if (nl + 2u < sizeof length) {
                    length[nl++] = fmt[i];
                    length[nl++] = fmt[i];
                }
                i += 2u;
            } else {
                if (nl + 1u < sizeof length) {
                    length[nl++] = fmt[i];
                }
                i++;
            }
        }
        length[nl] = '\0';
        if (i >= n) {
            break;
        }
        conv = fmt[i];
        if (width > 1024) {
            width = 1024;
        }
        if (prec > 1024) {
            prec = 1024;
        }
        if (conv == 'c') {
            int v = (int)lcx_src_word(src, 0) & 0xFF;
            if (!has_width) {
                char c = (char)v;
                lcx_buf_putn(out, &c, 1u);
            } else {
                long pad = width > 1 ? width - 1 : 0;
                int left = strchr(flags, '-') != NULL;
                long k;
                if (!left) {
                    for (k = 0; k < pad; k++) {
                        lcx_buf_putn(out, " ", 1u);
                    }
                }
                {
                    char c = (char)v;
                    lcx_buf_putn(out, &c, 1u);
                }
                if (left) {
                    for (k = 0; k < pad; k++) {
                        lcx_buf_putn(out, " ", 1u);
                    }
                }
            }
            continue;
        }
        if (conv == 's') {
            char sbuf[2048];
            size_t slen;
            if (lcx_cstr(lc, lcx_src_word(src, 0), sbuf, sizeof sbuf) != QS_OK) {
                sbuf[0] = '\0';
            }
            slen = strlen(sbuf);
            if (has_prec && (size_t)prec < slen) {
                slen = (size_t)prec;
            }
            if (has_width && (long)slen < width) {
                long pad = width - (long)slen;
                int left = strchr(flags, '-') != NULL;
                long k;
                if (!left) {
                    for (k = 0; k < pad; k++) {
                        lcx_buf_putn(out, " ", 1u);
                    }
                }
                lcx_buf_putn(out, sbuf, slen);
                if (left) {
                    for (k = 0; k < pad; k++) {
                        lcx_buf_putn(out, " ", 1u);
                    }
                }
            } else {
                lcx_buf_putn(out, sbuf, slen);
            }
            continue;
        }
        spec[sp++] = '%';
        {
            uint32_t k;
            for (k = 0u; k < nf && sp < (int)sizeof spec - 8; k++) {
                spec[sp++] = flags[k];
            }
        }
        if (has_width) {
            sp += snprintf(spec + sp, sizeof spec - (size_t)sp,
                           "%ld", width);
        }
        if (has_prec) {
            sp += snprintf(spec + sp, sizeof spec - (size_t)sp,
                           ".%ld", prec);
        }
        if (conv == 'd' || conv == 'i') {
            int is64 = strstr(length, "ll") != NULL ||
                       strchr(length, 'q') != NULL ||
                       strchr(length, 'j') != NULL;
            long long v = is64 ? (long long)(int64_t)lcx_src_u64(src)
                               : (long long)(int32_t)lcx_src_word(src, 0);
            snprintf(spec + sp, sizeof spec - (size_t)sp, "lld");
            snprintf(tmp, sizeof tmp, spec, v);
        } else if (conv == 'u' || conv == 'o' || conv == 'x' || conv == 'X') {
            int is64 = strstr(length, "ll") != NULL ||
                       strchr(length, 'q') != NULL ||
                       strchr(length, 'j') != NULL ||
                       strchr(length, 'z') != NULL ||
                       strchr(length, 't') != NULL;
            unsigned long long v =
                is64 ? (unsigned long long)lcx_src_u64(src)
                     : (unsigned long long)lcx_src_word(src, 0);
            snprintf(spec + sp, sizeof spec - (size_t)sp, "ll%c", conv);
            snprintf(tmp, sizeof tmp, spec, v);
        } else if (conv == 'p') {
            unsigned long long v = (unsigned long long)lcx_src_word(src, 0);
            snprintf(spec + sp, sizeof spec - (size_t)sp, "llx");
            snprintf(tmp, sizeof tmp, spec, v);
        } else if (strchr("fFeEgGaA", conv) != NULL) {
            double v;
            if (getenv("QS_LCX_DBG") != NULL) {
                uint32_t p0 = 0u, p1 = 0u, p2 = 0u, p3 = 0u, s0 = 0u, s1 = 0u;
                if (src->is_ptr) {
                    uint32_t ap = src->ptr.ptr;
                    (void)qs_mem_read32(src->lc->mem, ap, &p0);
                    (void)qs_mem_read32(src->lc->mem, ap + 4u, &p1);
                    (void)qs_mem_read32(src->lc->mem, ap + 8u, &p2);
                    (void)qs_mem_read32(src->lc->mem, ap + 12u, &p3);
                }
                {
                    uint32_t spv = src->regs.cpu->r[13];
                    uint32_t sm4 = 0u;
                    (void)qs_mem_read32(src->lc->mem, spv, &s0);
                    (void)qs_mem_read32(src->lc->mem, spv + 4u, &s1);
                    (void)qs_mem_read32(src->lc->mem, spv - 4u, &sm4);
                    p3 = sm4;
                }
                fprintf(stderr, "QS_LCXDBG fmt=%s conv=%c is_ptr=%d next_reg=%u stack_off=%u ptr=%08x ap=%08x,%08x,%08x,%08x r0=%08x r1=%08x r2=%08x r3=%08x lr=%08x sp=%08x spm4=%08x sp0=%08x,%08x\n",
                        fmt, conv, src->is_ptr, (unsigned)src->regs.next_reg,
                        (unsigned)src->regs.stack_off, (unsigned)src->ptr.ptr,
                        (unsigned)p0, (unsigned)p1, (unsigned)p2, (unsigned)p3,
                        (unsigned)src->regs.cpu->r[0],
                        (unsigned)src->regs.cpu->r[1],
                        (unsigned)src->regs.cpu->r[2],
                        (unsigned)src->regs.cpu->r[3],
                        (unsigned)src->regs.cpu->r[14],
                        (unsigned)src->regs.cpu->r[13], (unsigned)p3, (unsigned)s0, (unsigned)s1);
            }
            v = lcx_u64_to_d(lcx_src_u64(src));
            snprintf(spec + sp, sizeof spec - (size_t)sp, "%c", conv);
            snprintf(tmp, sizeof tmp, spec, v);
        } else {
            lcx_buf_putn(out, "%", 1u);
            lcx_buf_putn(out, &conv, 1u);
            continue;
        }
        lcx_buf_puts(out, tmp);
    }
    return QS_OK;
}

static uint32_t lcx_sink(QsLibc *lc, uint32_t dst, uint32_t size,
                         const LcxBuf *out, int write_dst) {
    if (write_dst && dst != 0u && size != 0u) {
        uint32_t n = (uint32_t)out->len;
        if (n > size - 1u) {
            n = size - 1u;
        }
        if (n != 0u) {
            (void)qs_mem_write(lc->mem, dst, (const uint8_t *)out->data, n);
        }
        (void)qs_mem_write8(lc->mem, dst + n, 0u);
    }
    return (uint32_t)out->len;
}

static int lcx_do_format(QsLibc *lc, QsCpu *cpu, uint32_t dst, uint32_t size,
                         uint32_t fmt_addr, uint32_t first_reg,
                         uint32_t stack_off, int is_ptr, uint32_t ap,
                         int write_dst) {
    LcxSrc src;
    LcxBuf out;
    int st;
    memset(&src, 0, sizeof src);
    memset(&out, 0, sizeof out);
    src.lc = lc;
    src.is_ptr = is_ptr;
    src.regs.lc = lc;
    src.regs.cpu = cpu;
    src.regs.next_reg = first_reg;
    src.regs.stack_off = stack_off;
    src.ptr.lc = lc;
    src.ptr.ptr = ap;
    if (getenv("QS_TRACE_LOG") != NULL) {
        char fmtbuf[400];
        fmtbuf[0] = '\0';
        if (lcx_cstr(lc, fmt_addr, fmtbuf, sizeof fmtbuf) == QS_OK) {
            fprintf(stderr, "[GFMT] %s\n", fmtbuf);
            if (strstr(fmtbuf, "canBeMade") != NULL ||
                strstr(fmtbuf, "SNS_REQUEST") != NULL ||
                strstr(fmtbuf, "call_method") != NULL ||
                strstr(fmtbuf, "tag loader") != NULL) {
                fprintf(stderr,
                        "[GFMTLR] lr=0x%08x r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x "
                        "r4=0x%08x r5=0x%08x r6=0x%08x r7=0x%08x\n",
                        (unsigned)cpu->r[14], (unsigned)cpu->r[0],
                        (unsigned)cpu->r[1], (unsigned)cpu->r[2],
                        (unsigned)cpu->r[3], (unsigned)cpu->r[4],
                        (unsigned)cpu->r[5], (unsigned)cpu->r[6],
                        (unsigned)cpu->r[7]);
            }
            {
                static uint32_t qs_sns_this = 0u;
                static unsigned long qs_sns_calls = 0ul;
                if (strstr(fmtbuf, "canBeMade") != NULL) {
                    qs_sns_this = cpu->r[6];
                    qs_sns_calls = 0ul;
                    fprintf(stderr, "[QS_SNS_PTR] r6=0x%08x r4=0x%08x\n",
                            (unsigned)qs_sns_this, (unsigned)cpu->r[4]);
                } else if (qs_sns_this != 0u) {
                    qs_sns_calls++;
                    if (qs_sns_calls <= 3ul || (qs_sns_calls % 50ul) == 0ul) {
                        uint32_t head = 0u, node;
                        int ok = qs_mem_read32(lc->mem, qs_sns_this + 0x1cu,
                                               &head) == QS_OK;
                        fprintf(stderr,
                                "[QS_SNS_DUMP] call=%lu this=0x%08x ok=%d head=0x%08x fmt=%.24s\n",
                                qs_sns_calls, (unsigned)qs_sns_this, ok,
                                (unsigned)head, fmtbuf);
                        if (ok) {
                            unsigned k;
                            node = head;
                            for (k = 0u;
                                 k < 8u && node != 0u &&
                                 node != qs_sns_this + 0x1cu;
                                 k++) {
                                uint32_t next = 0u, prev = 0u, val = 0u, w[8];
                                uint32_t f14 = 0u, fc8 = 0u;
                                unsigned j;
                                (void)qs_mem_read32(lc->mem, node, &next);
                                (void)qs_mem_read32(lc->mem, node + 4u, &prev);
                                (void)qs_mem_read32(lc->mem, node + 8u, &val);
                                memset(w, 0, sizeof w);
                                if (val != 0u) {
                                    for (j = 0u; j < 8u; j++) {
                                        (void)qs_mem_read32(lc->mem, val + j * 4u,
                                                            &w[j]);
                                    }
                                    (void)qs_mem_read32(lc->mem, val + 0x14u,
                                                        &f14);
                                    (void)qs_mem_read32(lc->mem, val + 0xc8u,
                                                        &fc8);
                                }
                                fprintf(stderr,
                                        "[QS_SNS_NODE] k=%u node=0x%08x next=0x%08x prev=0x%08x val=0x%08x w=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x f14=%08x fc8=%08x\n",
                                        k, (unsigned)node, (unsigned)next,
                                        (unsigned)prev, (unsigned)val,
                                        (unsigned)w[0], (unsigned)w[1],
                                        (unsigned)w[2], (unsigned)w[3],
                                        (unsigned)w[4], (unsigned)w[5],
                                        (unsigned)w[6], (unsigned)w[7],
                                        (unsigned)f14, (unsigned)fc8);
                                node = next;
                            }
                        }
                    }
                }
            }
            fflush(stderr);
        }
    }
    st = lcx_format(lc, fmt_addr, &src, &out);
    if (st == QS_OK) {
        if (getenv("QS_TRACE_LOG") != NULL && out.data != NULL) {
            size_t n = out.len < 500u ? out.len : 500u;
            fprintf(stderr, "[GLOG] %.*s\n", (int)n, out.data);
            fflush(stderr);
        }
        cpu->r[0] = lcx_sink(lc, dst, size, &out, write_dst);
    }
    free(out.data);
    return st;
}

static int shim_sprintf(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    (void)mem;
    lc->import_calls++;
    return lcx_do_format(lc, cpu, cpu->r[0], 0x10000000u, cpu->r[1], 2u, 0u,
                         0, 0u, 1);
}
static int shim_snprintf(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    (void)mem;
    lc->import_calls++;
    return lcx_do_format(lc, cpu, cpu->r[0], cpu->r[1], cpu->r[2], 3u, 0u,
                         0, 0u, 1);
}
static int shim_sprintf_chk(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    (void)mem;
    lc->import_calls++;
    return lcx_do_format(lc, cpu, cpu->r[0], 0x10000000u, cpu->r[3], 4u, 0u,
                         0, 0u, 1);
}
static int shim_snprintf_chk(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t fmt_addr = 0u;
    lc->import_calls++;
    (void)qs_mem_read32(mem, cpu->r[13], &fmt_addr);
    return lcx_do_format(lc, cpu, cpu->r[0], cpu->r[1], fmt_addr, 4u, 4u, 0,
                         0u, 1);
}
static int shim_vsnprintf(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    (void)mem;
    lc->import_calls++;
    return lcx_do_format(lc, cpu, cpu->r[0], cpu->r[1], cpu->r[2], 0u, 0u, 1,
                         cpu->r[3], 1);
}
static int shim_printf(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    (void)mem;
    lc->import_calls++;
    if (lcx_do_format(lc, cpu, 0u, 0u, cpu->r[0], 1u, 0u, 0, 0u, 0) == QS_OK) {
        lc->stdout_bytes += cpu->r[0];
    }
    return QS_OK;
}
static int shim_fprintf(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    (void)mem;
    lc->import_calls++;
    if (lcx_do_format(lc, cpu, 0u, 0u, cpu->r[1], 2u, 0u, 0, 0u, 0) == QS_OK) {
        lc->stdout_bytes += cpu->r[0];
    }
    return QS_OK;
}
static int shim_vfprintf(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    (void)mem;
    lc->import_calls++;
    if (lcx_do_format(lc, cpu, 0u, 0u, cpu->r[1], 0u, 0u, 1, cpu->r[2], 0) ==
        QS_OK) {
        lc->stdout_bytes += cpu->r[0];
    }
    return QS_OK;
}

/* ---- numeric parsing --------------------------------------------------- */

static int lcx_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' ||
           c == '\v';
}

static void lcx_store_int(QsLibc *lc, uint32_t ptr, uint64_t v, int lc_class) {
    if (ptr == 0u) {
        return;
    }
    if (lc_class == 1) {
        (void)qs_mem_write8(lc->mem, ptr, (uint8_t)(v & 0xFFu));
    } else if (lc_class == 2) {
        (void)qs_mem_write16(lc->mem, ptr, (uint16_t)(v & 0xFFFFu));
    } else if (lc_class == 3) {
        (void)qs_mem_write32(lc->mem, ptr, (uint32_t)(v & 0xFFFFFFFFu));
        (void)qs_mem_write32(lc->mem, ptr + 4u, (uint32_t)(v >> 32));
    } else {
        (void)qs_mem_write32(lc->mem, ptr, (uint32_t)(v & 0xFFFFFFFFu));
    }
}

static int shim_sscanf(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    QsLibc *lc = (QsLibc *)u;
    char src[4096], fmt[1024];
    size_t si = 0u, fi = 0u, sn, fn;
    LcxRegs regs;
    int assigned = 0;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], src, sizeof src) != QS_OK ||
        lcx_cstr(lc, cpu->r[1], fmt, sizeof fmt) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    sn = strlen(src);
    fn = strlen(fmt);
    regs.lc = lc;
    regs.cpu = cpu;
    regs.next_reg = 2u;
    regs.stack_off = 0u;
    while (fi < fn) {
        char fc = fmt[fi];
        if (lcx_ws(fc)) {
            while (fi < fn && lcx_ws(fmt[fi])) {
                fi++;
            }
            while (si < sn && lcx_ws(src[si])) {
                si++;
            }
            continue;
        }
        if (fc != '%') {
            if (si < sn && src[si] == fc) {
                si++;
                fi++;
                continue;
            }
            break;
        }
        fi++;
        if (fi >= fn) {
            break;
        }
        if (fmt[fi] == '%') {
            if (si < sn && src[si] == '%') {
                si++;
                fi++;
                continue;
            }
            break;
        }
        {
            int suppress = 0, has_width = 0;
            long width = 0;
            char length[4];
            uint32_t nl = 0u;
            char conv;
            if (fi < fn && fmt[fi] == '*') {
                suppress = 1;
                fi++;
            }
            while (fi < fn && fmt[fi] >= '0' && fmt[fi] <= '9') {
                width = width * 10 + (fmt[fi] - '0');
                has_width = 1;
                fi++;
            }
            while (fi < fn && strchr("hljztLq", fmt[fi]) != NULL) {
                if ((fmt[fi] == 'h' || fmt[fi] == 'l') && fi + 1u < fn &&
                    fmt[fi + 1u] == fmt[fi]) {
                    if (nl + 2u < sizeof length) {
                        length[nl++] = fmt[fi];
                        length[nl++] = fmt[fi];
                    }
                    fi += 2u;
                } else {
                    if (nl + 1u < sizeof length) {
                        length[nl++] = fmt[fi];
                    }
                    fi++;
                }
            }
            length[nl] = '\0';
            if (fi >= fn) {
                break;
            }
            conv = fmt[fi++];
            if (conv == 'n') {
                if (!suppress) {
                    lcx_store_int(lc, lcx_regs_word(&regs, 0),
                                  (uint64_t)si, 0);
                }
                continue;
            }
            if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'o' ||
                conv == 'x' || conv == 'X') {
                char field[1024];
                size_t k = 0u, avail;
                char *end = NULL;
                int base = 10, is_signed = (conv == 'd' || conv == 'i');
                uint64_t v64;
                int lc_class = 0;
                while (si < sn && lcx_ws(src[si])) {
                    si++;
                }
                avail = sn - si;
                if (has_width && (size_t)width < avail) {
                    avail = (size_t)width;
                }
                while (k < avail && k + 1u < sizeof field) {
                    field[k] = src[si + k];
                    k++;
                }
                field[k] = '\0';
                if (conv == 'i') {
                    base = 0;
                } else if (conv == 'o') {
                    base = 8;
                } else if (conv == 'x' || conv == 'X') {
                    base = 16;
                }
                if (is_signed) {
                    long long sv = strtoll(field, &end, base);
                    v64 = (uint64_t)sv;
                } else {
                    v64 = strtoull(field, &end, base);
                }
                if (end == field) {
                    break;
                }
                si += (size_t)(end - field);
                if (strcmp(length, "hh") == 0) {
                    lc_class = 1;
                } else if (strcmp(length, "h") == 0) {
                    lc_class = 2;
                } else if (strstr(length, "ll") != NULL ||
                           strchr(length, 'q') != NULL ||
                           strchr(length, 'j') != NULL) {
                    lc_class = 3;
                }
                if (!suppress) {
                    lcx_store_int(lc, lcx_regs_word(&regs, 0), v64, lc_class);
                    assigned++;
                }
                continue;
            }
            if (conv == 'f' || conv == 'F' || conv == 'e' || conv == 'E' ||
                conv == 'g' || conv == 'G' || conv == 'a' || conv == 'A') {
                char field[1024];
                size_t k = 0u, avail;
                char *end = NULL;
                double dv;
                while (si < sn && lcx_ws(src[si])) {
                    si++;
                }
                avail = sn - si;
                if (has_width && (size_t)width < avail) {
                    avail = (size_t)width;
                }
                while (k < avail && k + 1u < sizeof field) {
                    field[k] = src[si + k];
                    k++;
                }
                field[k] = '\0';
                dv = strtod(field, &end);
                if (end == field) {
                    break;
                }
                si += (size_t)(end - field);
                if (!suppress) {
                    uint32_t ptr = lcx_regs_word(&regs, 0);
                    if (strcmp(length, "l") == 0 ||
                        strcmp(length, "L") == 0) {
                        uint64_t bits = lcx_d_to_u64(dv);
                        if (ptr != 0u) {
                            (void)qs_mem_write32(lc->mem, ptr,
                                                 (uint32_t)(bits & 0xFFFFFFFFu));
                            (void)qs_mem_write32(lc->mem, ptr + 4u,
                                                 (uint32_t)(bits >> 32));
                        }
                    } else {
                        if (ptr != 0u) {
                            (void)qs_mem_write32(lc->mem, ptr,
                                                 lcx_f_to_u32((float)dv));
                        }
                    }
                    assigned++;
                }
                continue;
            }
            if (conv == 's') {
                size_t start;
                while (si < sn && lcx_ws(src[si])) {
                    si++;
                }
                start = si;
                while (si < sn && !lcx_ws(src[si]) &&
                       (!has_width || (size_t)(si - start) < (size_t)width)) {
                    si++;
                }
                if (si == start) {
                    break;
                }
                if (!suppress) {
                    uint32_t ptr = lcx_regs_word(&regs, 0);
                    uint32_t n = (uint32_t)(si - start);
                    if (ptr != 0u) {
                        (void)qs_mem_write(lc->mem, ptr,
                                           (const uint8_t *)(src + start), n);
                        (void)qs_mem_write8(lc->mem, ptr + n, 0u);
                    }
                    assigned++;
                }
                continue;
            }
            if (conv == 'c') {
                size_t count = has_width ? (size_t)width : 1u;
                if (si + count > sn) {
                    break;
                }
                if (!suppress) {
                    uint32_t ptr = lcx_regs_word(&regs, 0);
                    if (ptr != 0u) {
                        (void)qs_mem_write(lc->mem, ptr,
                                           (const uint8_t *)(src + si),
                                           (uint32_t)count);
                    }
                    assigned++;
                }
                si += count;
                continue;
            }
            break;
        }
    }
    cpu->r[0] = (uint32_t)assigned;
    return QS_OK;
}

static int shim_atof(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    char s[2048];
    double d;
    (void)mem;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], s, sizeof s) != QS_OK) {
        s[0] = '\0';
    }
    d = strtod(s, NULL);
    return lcx_d_result(cpu, d);
}
static int shim_strtod(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    char s[2048];
    char *end = NULL;
    double d;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], s, sizeof s) != QS_OK) {
        s[0] = '\0';
    }
    d = strtod(s, &end);
    if (cpu->r[1] != 0u) {
        uint32_t off = (uint32_t)(end != NULL ? (end - s) : 0);
        (void)qs_mem_write32(mem, cpu->r[1], cpu->r[0] + off);
    }
    return lcx_d_result(cpu, d);
}
static int shim_atol(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    char s[2048];
    (void)mem;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], s, sizeof s) != QS_OK) {
        s[0] = '\0';
    }
    cpu->r[0] = (uint32_t)(int32_t)strtol(s, NULL, 10);
    return QS_OK;
}
static int shim_strtoll(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    char s[2048];
    char *end = NULL;
    long long v;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], s, sizeof s) != QS_OK) {
        s[0] = '\0';
    }
    v = strtoll(s, &end, (int)cpu->r[2]);
    if (cpu->r[1] != 0u) {
        uint32_t off = (uint32_t)(end != NULL ? (end - s) : 0);
        (void)qs_mem_write32(mem, cpu->r[1], cpu->r[0] + off);
    }
    lcx_ret64(cpu, (uint64_t)v);
    return QS_OK;
}
static int shim_strtoul(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    char s[2048];
    char *end = NULL;
    unsigned long long v;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], s, sizeof s) != QS_OK) {
        s[0] = '\0';
    }
    v = strtoull(s, &end, (int)cpu->r[2]);
    if (cpu->r[1] != 0u) {
        uint32_t off = (uint32_t)(end != NULL ? (end - s) : 0);
        (void)qs_mem_write32(mem, cpu->r[1], cpu->r[0] + off);
    }
    cpu->r[0] = (uint32_t)(v & 0xFFFFFFFFu);
    cpu->r[1] = 0u;
    return QS_OK;
}
static int shim_strtoull(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    char s[2048];
    char *end = NULL;
    unsigned long long v;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], s, sizeof s) != QS_OK) {
        s[0] = '\0';
    }
    v = strtoull(s, &end, (int)cpu->r[2]);
    if (cpu->r[1] != 0u) {
        uint32_t off = (uint32_t)(end != NULL ? (end - s) : 0);
        (void)qs_mem_write32(mem, cpu->r[1], cpu->r[0] + off);
    }
    lcx_ret64(cpu, (uint64_t)v);
    return QS_OK;
}

/* ---- double-precision math --------------------------------------------- */

#define LCX_D_UNARY(name, expr)                                            \
    static int name(void *u, QsCpu *cpu, QsGuestMemory *mem) {             \
        (void)u;                                                           \
        (void)mem;                                                         \
        return lcx_d_result(cpu, (expr));                                  \
    }
#define LCX_D_BINARY(name, expr)                                           \
    static int name(void *u, QsCpu *cpu, QsGuestMemory *mem) {             \
        double a = lcx_u64_to_d(lcx_arg64(cpu, 0u));                       \
        double b = lcx_u64_to_d(lcx_arg64(cpu, 2u));                       \
        (void)u;                                                           \
        (void)mem;                                                         \
        return lcx_d_result(cpu, (expr));                                  \
    }

LCX_D_UNARY(shim_sin, sin(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_UNARY(shim_cos, cos(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_UNARY(shim_tan, tan(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_UNARY(shim_asin, asin(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_UNARY(shim_acos, acos(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_UNARY(shim_atan, atan(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_UNARY(shim_sinh, sinh(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_UNARY(shim_exp, exp(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_UNARY(shim_log, log(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_UNARY(shim_log10, log10(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_UNARY(shim_fabs, fabs(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_UNARY(shim_floor, floor(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_UNARY(shim_ceil, ceil(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_UNARY(shim_round, round(lcx_u64_to_d(lcx_arg64(cpu, 0u))))
LCX_D_BINARY(shim_atan2, atan2(a, b))
LCX_D_BINARY(shim_pow, pow(a, b))
LCX_D_BINARY(shim_fmod, fmod(a, b))
LCX_D_BINARY(shim_fmax, fmax(a, b))
LCX_D_BINARY(shim_fmin, fmin(a, b))
LCX_D_BINARY(shim_ldexp, ldexp(a, (int)b))

static int shim_roundf(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    return lcx_f_result(cpu, roundf(lcx_u32_to_f(cpu->r[0])));
}
static int shim_modff(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    float ip = 0.0f;
    float fr = modff(lcx_u32_to_f(cpu->r[0]), &ip);
    (void)u;
    if (cpu->r[1] != 0u) {
        (void)qs_mem_write32(mem, cpu->r[1], lcx_f_to_u32(ip));
    }
    return lcx_f_result(cpu, fr);
}

/* ---- time / clocks ------------------------------------------------------ */

static void lcx_write_tm(QsLibc *lc, uint32_t addr, const struct tm *tt) {
    int32_t fields[11];
    int i;
    fields[0] = tt->tm_sec;
    fields[1] = tt->tm_min;
    fields[2] = tt->tm_hour;
    fields[3] = tt->tm_mday;
    fields[4] = tt->tm_mon;
    fields[5] = tt->tm_year;
    fields[6] = tt->tm_wday;
    fields[7] = tt->tm_yday;
    fields[8] = tt->tm_isdst;
    fields[9] = 0;
    fields[10] = 0;
    for (i = 0; i < 11; i++) {
        (void)qs_mem_write32(lc->mem, addr + (uint32_t)i * 4u,
                             (uint32_t)fields[i]);
    }
}

static void lcx_read_tm(QsLibc *lc, uint32_t addr, struct tm *tt) {
    uint32_t v[9];
    int i;
    memset(tt, 0, sizeof *tt);
    for (i = 0; i < 9; i++) {
        v[i] = 0u;
        if (qs_mem_read32(lc->mem, addr + (uint32_t)i * 4u, &v[i]) !=
            QS_OK) {
            v[i] = 0u;
        }
    }
    tt->tm_sec = (int)(int32_t)v[0];
    tt->tm_min = (int)(int32_t)v[1];
    tt->tm_hour = (int)(int32_t)v[2];
    tt->tm_mday = (int)(int32_t)v[3];
    tt->tm_mon = (int)(int32_t)v[4];
    tt->tm_year = (int)(int32_t)v[5];
    tt->tm_wday = (int)(int32_t)v[6];
    tt->tm_yday = (int)(int32_t)v[7];
    tt->tm_isdst = (int)(int32_t)v[8];
}

static int lcx_time_common(QsLibc *lc, QsCpu *cpu, int local) {
    time_t t = (time_t)(int32_t)cpu->r[0];
    struct tm tt;
    struct tm *p = local ? localtime(&t) : gmtime(&t);
    if (p != NULL) {
        tt = *p;
    } else {
        memset(&tt, 0, sizeof tt);
    }
    if (lc->tm_addr == 0u) {
        lc->tm_addr = lcx_alloc(lc, 64u);
    }
    lcx_write_tm(lc, lc->tm_addr, &tt);
    cpu->r[0] = lc->tm_addr;
    return QS_OK;
}
static int shim_localtime(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    (void)mem;
    lc->import_calls++;
    return lcx_time_common(lc, cpu, 1);
}
static int shim_gmtime(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    (void)mem;
    lc->import_calls++;
    return lcx_time_common(lc, cpu, 0);
}
static int lcx_time_r_common(QsLibc *lc, QsCpu *cpu, QsGuestMemory *mem,
                             int local) {
    uint32_t tv = 0u;
    uint32_t out = cpu->r[1];
    time_t t;
    struct tm tt;
    struct tm *p;
    lc->import_calls++;
    (void)qs_mem_read32(mem, cpu->r[0], &tv);
    t = (time_t)(int32_t)tv;
    p = local ? localtime(&t) : gmtime(&t);
    if (p != NULL) {
        tt = *p;
    } else {
        memset(&tt, 0, sizeof tt);
    }
    if (out != 0u) {
        lcx_write_tm(lc, out, &tt);
    }
    cpu->r[0] = out;
    return QS_OK;
}
static int shim_localtime_r(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    return lcx_time_r_common((QsLibc *)u, cpu, mem, 1);
}
static int shim_gmtime_r(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    return lcx_time_r_common((QsLibc *)u, cpu, mem, 0);
}
static int shim_mktime(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    struct tm tt;
    time_t ts;
    (void)mem;
    lc->import_calls++;
    lcx_read_tm(lc, cpu->r[0], &tt);
    tt.tm_isdst = -1;
    ts = mktime(&tt);
    if (ts != (time_t)-1) {
        struct tm *p = localtime(&ts);
        if (p != NULL) {
            tt = *p;
        }
        lcx_write_tm(lc, cpu->r[0], &tt);
        cpu->r[0] = (uint32_t)(int32_t)ts;
    } else {
        cpu->r[0] = 0u;
    }
    return QS_OK;
}
static int shim_difftime(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    return lcx_d_result(cpu, difftime((time_t)(int32_t)cpu->r[0],
                                      (time_t)(int32_t)cpu->r[1]));
}
static int shim_clock(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = (uint32_t)(lc->elapsed_us > 0xFFFFFFFFu ? 0xFFFFFFFFu
                                                         : lc->elapsed_us);
    return QS_OK;
}
static int shim_strftime(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t out = cpu->r[0], maxsize = cpu->r[1];
    char fmt[1024], buf[1024];
    struct tm tt;
    size_t n;
    lc->import_calls++;
    if (out == 0u || maxsize == 0u ||
        lcx_cstr(lc, cpu->r[2], fmt, sizeof fmt) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    lcx_read_tm(lc, cpu->r[3], &tt);
    buf[0] = '\0';
    n = strftime(buf, sizeof buf, fmt, &tt);
    if (n > maxsize - 1u) {
        n = maxsize - 1u;
    }
    if (n != 0u) {
        (void)qs_mem_write(mem, out, (const uint8_t *)buf, (uint32_t)n);
    }
    (void)qs_mem_write8(mem, out + (uint32_t)n, 0u);
    cpu->r[0] = (uint32_t)n;
    return QS_OK;
}
static int shim_host_get_clock_service(void *u, QsCpu *cpu,
                                       QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    lc->import_calls++;
    if (cpu->r[2] != 0u) {
        (void)qs_mem_write32(mem, cpu->r[2], 0x9001u);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}
static int shim_clock_get_time(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint64_t t = lc->wall_base_us + lc->elapsed_us;
    lc->import_calls++;
    if (cpu->r[1] != 0u) {
        (void)qs_mem_write32(mem, cpu->r[1], (uint32_t)(t / 1000000u));
        (void)qs_mem_write32(mem, cpu->r[1] + 4u,
                             (uint32_t)((t % 1000000u) * 1000u));
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ---- directories and stat ---------------------------------------------- */

typedef struct {
    QsLibcDir *d;
} LcxDirCollect;

static int lcx_dir_collect(void *user, const char *name, uint32_t name_len,
                           int is_dir) {
    QsLibcDir *d = (QsLibcDir *)user;
    if (d->count >= d->cap) {
        uint32_t cap = d->cap != 0u ? d->cap * 2u : 8u;
        char **names = (char **)realloc(d->names, cap * sizeof *names);
        uint8_t *types;
        if (names == NULL) {
            return 1;
        }
        d->names = names;
        types = (uint8_t *)realloc(d->types, cap * sizeof *types);
        if (types == NULL) {
            return 1;
        }
        d->types = types;
        d->cap = cap;
    }
    {
        char *copy = (char *)malloc((size_t)name_len + 1u);
        if (copy == NULL) {
            return 1;
        }
        memcpy(copy, name, name_len);
        copy[name_len] = '\0';
        d->names[d->count] = copy;
        d->types[d->count] = is_dir ? 4u : 8u;
        d->count++;
    }
    return 0;
}

static void lcx_dir_clear(QsLibcDir *d) {
    uint32_t i;
    for (i = 0u; i < d->count; i++) {
        free(d->names[i]);
        d->names[i] = NULL;
    }
    d->count = 0u;
    d->idx = 0u;
}

static QsLibcDir *lcx_dir_find(QsLibc *lc, uint32_t handle) {
    uint32_t i;
    if (lc->dirs == NULL || handle == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_LIBC_MAX_DIRS; i++) {
        if (lc->dirs[i].used && lc->dirs[i].handle == handle) {
            return &lc->dirs[i];
        }
    }
    return NULL;
}

static int lcx_dirent_write(QsLibc *lc, uint32_t dst, QsLibcDir *d,
                            uint32_t idx, int max_rec) {
    size_t len = strlen(d->names[idx]);
    size_t rec = (21u + len + 1u + 3u) & ~(size_t)3u;
    uint32_t i;
    if (dst == 0u) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < (uint32_t)rec; i += 4u) {
        (void)qs_mem_write32(lc->mem, dst + i, 0u);
    }
    (void)qs_mem_write32(lc->mem, dst, lc->next_ino + idx + 1u);
    (void)qs_mem_write8(lc->mem, dst + 16u, (uint8_t)(rec & 0xFFu));
    (void)qs_mem_write8(lc->mem, dst + 17u, (uint8_t)((rec >> 8) & 0xFFu));
    (void)qs_mem_write8(lc->mem, dst + 18u, (uint8_t)(len & 0xFFu));
    (void)qs_mem_write8(lc->mem, dst + 19u, (uint8_t)((len >> 8) & 0xFFu));
    (void)qs_mem_write32(lc->mem, dst + 20u, d->types[idx]);
    (void)qs_mem_write(lc->mem, dst + 21u, (const uint8_t *)d->names[idx],
                       (uint32_t)len);
    (void)max_rec;
    return QS_OK;
}

static int shim_opendir(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    char path[QS_LIBC_PATH_MAX];
    uint32_t i;
    QsLibcDir *d = NULL;
    int st;
    lc->import_calls++;
    if (lcx_cstr(lc, cpu->r[0], path, sizeof path) != QS_OK ||
        path[0] == '\0') {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (lc->dirs == NULL) {
        lc->dirs = (QsLibcDir *)calloc(QS_LIBC_MAX_DIRS, sizeof *lc->dirs);
        if (lc->dirs == NULL) {
            cpu->r[0] = 0u;
            return QS_OK;
        }
    }
    for (i = 0u; i < QS_LIBC_MAX_DIRS; i++) {
        if (!lc->dirs[i].used) {
            d = &lc->dirs[i];
            break;
        }
    }
    if (d == NULL) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    memset(d, 0, sizeof *d);
    d->used = 1;
    st = qs_vfs_listdir(lc->vfs, path, lcx_dir_collect, d);
    if (st != QS_OK) {
        lcx_dir_clear(d);
        d->used = 0;
        cpu->r[0] = 0u;
        return QS_OK;
    }
    d->handle = lcx_alloc(lc, 4u);
    d->buf = lcx_alloc(lc, 1056u);
    if (d->handle == 0u || d->buf == 0u) {
        lcx_dir_clear(d);
        d->used = 0;
        cpu->r[0] = 0u;
        return QS_OK;
    }
    (void)qs_mem_write32(mem, d->handle, d->buf);
    cpu->r[0] = d->handle;
    return QS_OK;
}

static int shim_readdir(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    QsLibc *lc = (QsLibc *)u;
    QsLibcDir *d = lcx_dir_find(lc, cpu->r[0]);
    lc->import_calls++;
    if (d == NULL || d->idx >= d->count) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (lcx_dirent_write(lc, d->buf, d, d->idx, 1) == QS_OK) {
        cpu->r[0] = d->buf;
    } else {
        cpu->r[0] = 0u;
    }
    d->idx++;
    lc->next_ino++;
    return QS_OK;
}

static int shim_readdir_r(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    QsLibcDir *d = lcx_dir_find(lc, cpu->r[0]);
    uint32_t ent = cpu->r[1], resultp = cpu->r[2];
    lc->import_calls++;
    if (d == NULL || d->count == 0u) {
        if (resultp != 0u) {
            (void)qs_mem_write32(mem, resultp, 0u);
        }
        cpu->r[0] = d == NULL ? 22u : 0u;
        return QS_OK;
    }
    if (d->idx >= d->count) {
        if (resultp != 0u) {
            (void)qs_mem_write32(mem, resultp, 0u);
        }
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (lcx_dirent_write(lc, ent, d, d->idx, 0) != QS_OK) {
        if (resultp != 0u) {
            (void)qs_mem_write32(mem, resultp, 0u);
        }
        cpu->r[0] = 22u;
        return QS_OK;
    }
    if (resultp != 0u) {
        (void)qs_mem_write32(mem, resultp, ent);
    }
    d->idx++;
    lc->next_ino++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_closedir(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    QsLibcDir *d = lcx_dir_find(lc, cpu->r[0]);
    (void)mem;
    lc->import_calls++;
    if (d != NULL) {
        lcx_dir_clear(d);
        d->used = 0;
        cpu->r[0] = 0u;
    } else {
        cpu->r[0] = (uint32_t)-1;
    }
    return QS_OK;
}

static int lcx_stat_common(QsLibc *lc, QsCpu *cpu, QsGuestMemory *mem,
                           int mode) {
    uint32_t buf = cpu->r[1];
    uint32_t i;
    int st = QS_ERR_NOT_FOUND;
    uint32_t size = 0u;
    int is_dir = 0;
    lc->import_calls++;
    if (buf == 0u) {
        cpu->r[0] = (uint32_t)-1;
        return QS_OK;
    }
    for (i = 0u; i < 64u; i += 4u) {
        (void)qs_mem_write32(mem, buf + i, 0u);
    }
    if (mode == 0) {
        char path[QS_LIBC_PATH_MAX];
        if (lcx_cstr(lc, cpu->r[0], path, sizeof path) == QS_OK &&
            path[0] != '\0') {
            st = qs_vfs_stat(lc->vfs, path, &size, &is_dir);
        }
    } else {
        uint32_t j;
        for (j = 0u; j < QS_LIBC_MAX_FILES; j++) {
            if (lc->files[j].used && lc->files[j].handle == cpu->r[0]) {
                size = lc->files[j].size;
                is_dir = 0;
                st = QS_OK;
                break;
            }
        }
    }
    if (st == QS_OK) {
        (void)qs_mem_write32(mem, buf + 4u, is_dir ? 0040755u : 0100644u);
        (void)qs_mem_write32(mem, buf + 48u, size);
        cpu->r[0] = 0u;
    } else {
        cpu->r[0] = (uint32_t)-1;
    }
    return QS_OK;
}

static int shim_stat(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    return lcx_stat_common((QsLibc *)u, cpu, mem, 0);
}
static int shim_lstat(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    return lcx_stat_common((QsLibc *)u, cpu, mem, 0);
}
static int shim_fstat(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    return lcx_stat_common((QsLibc *)u, cpu, mem, 1);
}
static int shim_statfs(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t buf = cpu->r[1];
    uint32_t i;
    lc->import_calls++;
    if (buf != 0u) {
        for (i = 0u; i < 64u; i += 4u) {
            (void)qs_mem_write32(mem, buf + i, 0u);
        }
        /* Darwin 32-bit struct statfs: f_bsize at +0, f_blocks at +8,
         * f_bfree at +16, f_bavail at +24. Report an iPhone-like 16 GiB
         * volume with 8 GiB free (consistent with NSFileSystemSize /
         * NSFileSystemFreeSize). */
        (void)qs_mem_write32(mem, buf + 0u, 4096u);
        (void)qs_mem_write32(mem, buf + 4u, 4096u);
        (void)qs_mem_write32(mem, buf + 8u, 0x00100000u);
        (void)qs_mem_write32(mem, buf + 12u, 0u);
        (void)qs_mem_write32(mem, buf + 16u, 0x00080000u);
        (void)qs_mem_write32(mem, buf + 20u, 0u);
        (void)qs_mem_write32(mem, buf + 24u, 0x00080000u);
        (void)qs_mem_write32(mem, buf + 28u, 0u);
        (void)qs_mem_write32(mem, buf + 32u, 100000u);
        (void)qs_mem_write32(mem, buf + 36u, 0u);
        (void)qs_mem_write32(mem, buf + 40u, 50000u);
        (void)qs_mem_write32(mem, buf + 44u, 0u);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}
static int shim_getifaddrs(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    lc->import_calls++;
    if (cpu->r[0] != 0u) {
        (void)qs_mem_write32(mem, cpu->r[0], 0u);
    }
    cpu->r[0] = (uint32_t)-1;
    return QS_OK;
}
static int shim_freeifaddrs(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ---- callbacks (qsort/bsearch) ----------------------------------------- */

static int lcx_cmp_call(QsLibc *lc, QsCpu *cpu, uint32_t fn, uint32_t a,
                        uint32_t b, int32_t *out) {
    uint32_t res = 0u, args[2];
    int st;
    if (lc->invoke == NULL || fn == 0u) {
        return QS_ERR_UNSUPPORTED;
    }
    args[0] = a;
    args[1] = b;
    st = lc->invoke(lc->invoke_user, cpu, fn, args, 2u, &res);
    if (st != QS_OK) {
        return st;
    }
    *out = (int32_t)res;
    return QS_OK;
}

static int shim_qsort(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t base = cpu->r[0], nmemb = cpu->r[1], size = cpu->r[2];
    uint32_t compar = cpu->r[3];
    uint32_t total, gbuf, gkey, i;
    uint8_t *tmp, *key;
    lc->import_calls++;
    if (base == 0u || nmemb == 0u || size == 0u || compar == 0u ||
        nmemb > 4096u || size > 1024u) {
        return QS_OK;
    }
    total = nmemb * size;
    tmp = (uint8_t *)malloc(total);
    key = (uint8_t *)malloc(size);
    if (tmp == NULL || key == NULL) {
        free(tmp);
        free(key);
        return QS_ERR_ARG;
    }
    if (qs_mem_read(mem, base, tmp, total) != QS_OK) {
        free(tmp);
        free(key);
        return QS_ERR_UNMAPPED;
    }
    gbuf = lcx_alloc(lc, total);
    gkey = lcx_alloc(lc, size);
    if (gbuf == 0u || gkey == 0u) {
        free(tmp);
        free(key);
        return QS_ERR_ARG;
    }
    (void)qs_mem_write(mem, gbuf, tmp, total);
    for (i = 1u; i < nmemb; i++) {
        uint32_t j = i;
        memcpy(key, tmp + (size_t)i * size, size);
        (void)qs_mem_write(mem, gkey, key, size);
        while (j > 0u) {
            int32_t res = 0;
            int st = lcx_cmp_call(lc, cpu, compar, gkey,
                                  gbuf + (j - 1u) * size, &res);
            if (st != QS_OK || res >= 0) {
                break;
            }
            memcpy(tmp + (size_t)j * size, tmp + (size_t)(j - 1u) * size,
                   size);
            (void)qs_mem_write(mem, gbuf + j * size,
                               tmp + (size_t)j * size, size);
            j--;
        }
        memcpy(tmp + (size_t)j * size, key, size);
        (void)qs_mem_write(mem, gbuf + j * size, key, size);
    }
    (void)qs_mem_write(mem, base, tmp, total);
    free(tmp);
    free(key);
    return QS_OK;
}

static int shim_bsearch(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t key = cpu->r[0], base = cpu->r[1], nmemb = cpu->r[2];
    uint32_t size = cpu->r[3], compar = 0u;
    uint32_t lo = 0u, hi = nmemb;
    lc->import_calls++;
    (void)qs_mem_read32(mem, cpu->r[13], &compar);
    if (key == 0u || base == 0u || size == 0u || compar == 0u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        int32_t res = 0;
        if (lcx_cmp_call(lc, cpu, compar, key, base + mid * size, &res) !=
            QS_OK) {
            cpu->r[0] = 0u;
            return QS_OK;
        }
        if (res == 0) {
            cpu->r[0] = base + mid * size;
            return QS_OK;
        }
        if (res < 0) {
            hi = mid;
        } else {
            lo = mid + 1u;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ---- wide strings ------------------------------------------------------- */

static int shim_wcslen(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t p = cpu->r[0], n = 0u, w = 0u;
    lc->import_calls++;
    while (n < 65536u && qs_mem_read32(mem, p + n * 4u, &w) == QS_OK &&
           w != 0u) {
        n++;
    }
    cpu->r[0] = n;
    return QS_OK;
}
static int shim_wcscmp(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t a = cpu->r[0], b = cpu->r[1], n = 0u, wa = 0u, wb = 0u;
    lc->import_calls++;
    while (n < 65536u) {
        (void)qs_mem_read32(mem, a + n * 4u, &wa);
        (void)qs_mem_read32(mem, b + n * 4u, &wb);
        if (wa != wb || wa == 0u) {
            break;
        }
        n++;
    }
    cpu->r[0] = (uint32_t)(wa < wb ? -1 : (wa > wb ? 1 : 0));
    return QS_OK;
}
static int shim_wcscpy(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t dst = cpu->r[0], src = cpu->r[1], n = 0u, w = 0u;
    lc->import_calls++;
    while (n < 65536u && qs_mem_read32(mem, src + n * 4u, &w) == QS_OK) {
        (void)qs_mem_write32(mem, dst + n * 4u, w);
        if (w == 0u) {
            break;
        }
        n++;
    }
    cpu->r[0] = dst;
    return QS_OK;
}
static int lcx_wmem_op(QsLibc *lc, QsCpu *cpu, QsGuestMemory *mem, int op) {
    uint32_t a = cpu->r[0], b = cpu->r[1], n = cpu->r[2], i;
    lc->import_calls++;
    if (op == 0) { /* memcpy */
        for (i = 0u; i < n && i < 65536u; i++) {
            uint32_t w = 0u;
            (void)qs_mem_read32(mem, b + i * 4u, &w);
            (void)qs_mem_write32(mem, a + i * 4u, w);
        }
        cpu->r[0] = a;
    } else if (op == 1) { /* memmove */
        if (a <= b) {
            for (i = 0u; i < n && i < 65536u; i++) {
                uint32_t w = 0u;
                (void)qs_mem_read32(mem, b + i * 4u, &w);
                (void)qs_mem_write32(mem, a + i * 4u, w);
            }
        } else {
            for (i = 0u; i < n && i < 65536u; i++) {
                uint32_t w = 0u;
                uint32_t k = n - 1u - i;
                (void)qs_mem_read32(mem, b + k * 4u, &w);
                (void)qs_mem_write32(mem, a + k * 4u, w);
            }
        }
        cpu->r[0] = a;
    } else if (op == 2) { /* memcmp */
        int32_t res = 0;
        for (i = 0u; i < n && i < 65536u; i++) {
            uint32_t wa = 0u, wb = 0u;
            (void)qs_mem_read32(mem, a + i * 4u, &wa);
            (void)qs_mem_read32(mem, b + i * 4u, &wb);
            if (wa != wb) {
                res = wa < wb ? -1 : 1;
                break;
            }
        }
        cpu->r[0] = (uint32_t)res;
    } else { /* memchr */
        uint32_t found = 0u;
        for (i = 0u; i < n && i < 65536u; i++) {
            uint32_t w = 0u;
            (void)qs_mem_read32(mem, a + i * 4u, &w);
            if (w == b) {
                found = a + i * 4u;
                break;
            }
        }
        cpu->r[0] = found;
    }
    return QS_OK;
}
static int shim_wmemcpy(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    return lcx_wmem_op((QsLibc *)u, cpu, mem, 0);
}
static int shim_wmemmove(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    return lcx_wmem_op((QsLibc *)u, cpu, mem, 1);
}
static int shim_wmemcmp(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    return lcx_wmem_op((QsLibc *)u, cpu, mem, 2);
}
static int shim_wmemchr(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    return lcx_wmem_op((QsLibc *)u, cpu, mem, 3);
}
static int shim_swprintf(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t dst = cpu->r[0], cap = cpu->r[1], fmt = cpu->r[2];
    uint32_t n = 0u, w = 0u;
    lc->import_calls++;
    if (dst == 0u || cap == 0u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    while (n + 1u < cap && n < 65536u) {
        if (qs_mem_read32(mem, fmt + n * 4u, &w) != QS_OK || w == 0u) {
            break;
        }
        (void)qs_mem_write32(mem, dst + n * 4u, w);
        n++;
    }
    (void)qs_mem_write32(mem, dst + n * 4u, 0u);
    cpu->r[0] = n;
    return QS_OK;
}

/* ---- misc process / pthread stubs -------------------------------------- */

static int shim_return_zero(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    cpu->r[0] = 0u;
    return QS_OK;
}
static int shim_perror(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)cpu;
    (void)mem;
    return QS_OK;
}
static int shim_exit(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)cpu;
    (void)mem;
    return QS_ERR_UNSUPPORTED;
}
static int shim_mach_port_deallocate(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    cpu->r[0] = 0u;
    return QS_OK;
}
static int shim_mach_host_self(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    cpu->r[0] = 0x100u;
    return QS_OK;
}
static int shim_mach_thread_self(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    cpu->r[0] = 0x1001u;
    return QS_OK;
}
static int shim_setlocale(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    (void)mem;
    lc->import_calls++;
    if (lc->locale_addr == 0u) {
        lc->locale_addr = lcx_alloc_cstr(lc, "C");
    }
    cpu->r[0] = lc->locale_addr;
    return QS_OK;
}
static int shim_pthread_create(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    if (getenv("QS_TRACE_PTHREAD") != NULL) {
        fprintf(stderr, "QS_PTHREAD_CREATE thread_out=0x%08x attr=0x%08x start=0x%08x arg=0x%08x lr=0x%08x\n",
                (unsigned)cpu->r[0], (unsigned)cpu->r[1], (unsigned)cpu->r[2],
                (unsigned)cpu->r[3], (unsigned)cpu->r[14]);
        {
            uint32_t aa = cpu->r[3], w[6] = {0u,0u,0u,0u,0u,0u}, so = 0u;
            char sbuf[96];
            unsigned wi;
            for (wi = 0u; wi < 6u; wi++) (void)qs_mem_read32(mem, aa + wi * 4u, &w[wi]);
            (void)qs_mem_read32(mem, aa + 0x1cu, &so);
            sbuf[0] = '\0';
            if (so != 0u) {
                for (wi = 0u; wi + 1u < sizeof sbuf; wi++) {
                    uint32_t c = 0u;
                    if (qs_mem_read8(mem, so + wi, &c) != QS_OK || c == 0u) break;
                    sbuf[wi] = (char)(c & 0xffu);
                    sbuf[wi + 1u] = '\0';
                }
            }
            fprintf(stderr, "QS_PTHREAD_OBJ w0=%08x w1=%08x w2=%08x w3=%08x tval=%08x,%08x sptr=%08x name=%s\n",
                    (unsigned)w[0], (unsigned)w[1], (unsigned)w[2], (unsigned)w[3],
                    (unsigned)w[4], (unsigned)w[5], (unsigned)so, sbuf);
        }
        fflush(stderr);
    }
    {
        uint32_t tid = 0u;
        int st = qs_threads_create(mem, cpu->r[2], cpu->r[3], &tid);
        if (st == QS_OK) {
            if (cpu->r[0] != 0u) {
                (void)qs_mem_write32(mem, cpu->r[0], tid);
            }
            if (getenv("QS_TRACE_PTHREAD") != NULL) {
                fprintf(stderr, "QS_PTHREAD_RUN tid=0x%08x start=0x%08x arg=0x%08x\n",
                        (unsigned)tid, (unsigned)cpu->r[2], (unsigned)cpu->r[3]);
                fflush(stderr);
            }
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}
static int shim_pthread_equal(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    cpu->r[0] = cpu->r[0] == cpu->r[1] ? 1u : 0u;
    return QS_OK;
}
static int shim_pthread_getname_np(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t buf = cpu->r[1], len = cpu->r[2];
    (void)mem;
    lc->import_calls++;
    if (buf != 0u && len != 0u) {
        uint32_t n = len > 5u ? 4u : len - 1u;
        (void)qs_mem_write(mem, buf, (const uint8_t *)"main", n);
        (void)qs_mem_write8(mem, buf + n, 0u);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}
static int shim_pthread_getschedparam(void *u, QsCpu *cpu,
                                      QsGuestMemory *mem) {
    (void)u;
    /* int pthread_getschedparam(pthread_t, int *policy, struct sched_param *) */
    if (cpu->r[1] != 0u) {
        (void)qs_mem_write32(mem, cpu->r[1], 0u);
    }
    if (cpu->r[2] != 0u) {
        (void)qs_mem_write32(mem, cpu->r[2], 0u);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}
static int shim_cond_timedwait(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t result = 0u;
    uint32_t cond = cpu->r[0], mutex = cpu->r[1], ts = cpu->r[2];
    int st;
    if (lc != NULL) {
        lc->import_calls++;
    }
    if (ts != 0u && mem != NULL) {
        uint32_t sec = 0u, nsec = 0u;
        uint64_t now_us = lc != NULL ? lc->wall_base_us + lc->elapsed_us : 0u;
        uint64_t target_us, remain_ms, deadline;
        (void)qs_mem_read32(mem, ts, &sec);
        (void)qs_mem_read32(mem, ts + 4u, &nsec);
        target_us = (uint64_t)sec * 1000000ull + (uint64_t)nsec / 1000ull;
        remain_ms = target_us > now_us ? (target_us - now_us + 999ull) / 1000ull : 0ull;
        deadline = qs_threads_now_ms() + remain_ms;
        st = qs_sync_cond_wait(cond, mutex, 1, deadline, &result);
    } else {
        st = qs_sync_cond_wait(cond, mutex, 0, 0u, &result);
    }
    if (st == 1) {
        return QS_BLOCKED;
    }
    cpu->r[0] = result;
    return QS_OK;
}

static int shim_pthread_join(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t tid = cpu->r[0], retptr = cpu->r[1];
    uint32_t self = qs_threads_self_id();
    QsGuestThread *t;
    if (lc != NULL) {
        lc->import_calls++;
    }
    if (tid == 0u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (tid == self) {
        cpu->r[0] = 11u; /* EDEADLK */
        return QS_OK;
    }
    t = qs_threads_find(tid);
    if (t == NULL) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (!t->finished) {
        return QS_BLOCKED;
    }
    if (retptr != 0u && mem != NULL) {
        (void)qs_mem_write32(mem, retptr, t->exit_value);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}
static int shim_ferror(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    cpu->r[0] = 0u;
    return QS_OK;
}
static int shim_fileno(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)cpu;
    (void)mem;
    (void)u;
    (void)mem;
    return QS_OK;
}

/* ---- registration ------------------------------------------------------- */

void qs_libc_set_invoke(QsLibc *lc,
                        int (*fn)(void *user, QsCpu *cpu, uint32_t entry,
                                  const uint32_t *args, uint32_t nargs,
                                  uint32_t *result),
                        void *user) {
    if (lc != NULL) {
        lc->invoke = fn;
        lc->invoke_user = user;
    }
}

int qs_libc_register_extra_imports(QsImportBridge *b, QsLibc *lc) {
    struct Entry {
        const char *name;
        QsImportFn fn;
    };
    static const struct Entry table[] = {
        /* compiler-rt */
        {"___divsi3", shim_divsi3}, {"___udivsi3", shim_udivsi3},
        {"___modsi3", shim_modsi3}, {"___umodsi3", shim_umodsi3},
        {"___divmodsi4", shim_divmodsi4},
        {"___udivmodsi4", shim_udivmodsi4},
        {"___divdi3", shim_divdi3}, {"___udivdi3", shim_udivdi3},
        {"___moddi3", shim_moddi3}, {"___umoddi3", shim_umoddi3},
        {"___fixdfdi", shim_fixdfdi}, {"___fixunsdfdi", shim_fixunsdfdi},
        {"___fixsfdi", shim_fixsfdi}, {"___fixunssfdi", shim_fixunssfdi},
        {"___floatdidf", shim_floatdidf},
        {"___floatundidf", shim_floatundidf},
        {"___floatdisf", shim_floatdisf},
        {"___floatundisf", shim_floatundisf},
        /* ctype / fortify / diagnostics */
        {"___maskrune", shim_maskrune}, {"__maskrune", shim_maskrune},
        {"___tolower", shim_tolower}, {"___toupper", shim_toupper},
        {"___assert_rtn", shim_assert_rtn},
        {"___memcpy_chk", shim_memcpy_chk},
        {"___memmove_chk", shim_memmove_chk},
        {"___memset_chk", shim_memset_chk},
        {"___strcpy_chk", shim_strcpy_chk},
        {"___strncpy_chk", shim_strncpy_chk},
        {"___strcat_chk", shim_strcat_chk},
        /* strings */
        {"_strrchr", shim_strrchr}, {"_strpbrk", shim_strpbrk},
        {"_strcspn", shim_strcspn}, {"_memchr", shim_memchr},
        {"_strncat", shim_strncat}, {"_strlcat", shim_strlcat},
        {"_strncasecmp", shim_strncasecmp},
        {"_strtok_r", shim_strtok_r}, {"_strtok", shim_strtok},
        {"_basename", shim_basename},
        {"_strerror_r", shim_strerror_r},
        /* formatted I/O */
        {"_sprintf", shim_sprintf}, {"_snprintf", shim_snprintf},
        {"_sprintf_chk", shim_sprintf_chk},
        {"_snprintf_chk", shim_snprintf_chk},
        {"___sprintf_chk", shim_sprintf_chk},
        {"___snprintf_chk", shim_snprintf_chk},
        {"_vsnprintf", shim_vsnprintf}, {"_printf", shim_printf},
        {"_fprintf", shim_fprintf}, {"_vfprintf", shim_vfprintf},
        {"_sscanf", shim_sscanf},
        /* numeric parsing */
        {"_atof", shim_atof}, {"_strtod", shim_strtod},
        {"_atol", shim_atol}, {"_strtoll", shim_strtoll},
        {"_strtoul", shim_strtoul}, {"_strtoull", shim_strtoull},
        /* double math */
        {"_sin", shim_sin}, {"_cos", shim_cos}, {"_tan", shim_tan},
        {"_asin", shim_asin}, {"_acos", shim_acos},
        {"_atan", shim_atan}, {"_atan2", shim_atan2},
        {"_sinh", shim_sinh}, {"_exp", shim_exp}, {"_log", shim_log},
        {"_log10", shim_log10}, {"_pow", shim_pow},
        {"_fabs", shim_fabs}, {"_floor", shim_floor},
        {"_ceil", shim_ceil}, {"_round", shim_round},
        {"_roundf", shim_roundf}, {"_fmod", shim_fmod},
        {"_fmax", shim_fmax}, {"_fmin", shim_fmin},
        {"_ldexp", shim_ldexp}, {"_modff", shim_modff},
        /* time */
        {"_localtime", shim_localtime},
        {"_localtime_r", shim_localtime_r}, {"_gmtime", shim_gmtime},
        {"_gmtime_r", shim_gmtime_r}, {"_mktime", shim_mktime},
        {"_difftime", shim_difftime}, {"_clock", shim_clock},
        {"_strftime", shim_strftime},
        {"_host_get_clock_service", shim_host_get_clock_service},
        {"_clock_get_time", shim_clock_get_time},
        /* directories / stat */
        {"_opendir", shim_opendir},
        {"_readdir", shim_readdir}, {"_readdir$INODE64", shim_readdir},
        {"_readdir_r", shim_readdir_r}, {"_closedir", shim_closedir},
        {"_stat", shim_stat}, {"_lstat", shim_lstat},
        {"_fstat", shim_fstat}, {"_statfs", shim_statfs},
        {"_getifaddrs", shim_getifaddrs},
        {"_freeifaddrs", shim_freeifaddrs},
        /* callbacks */
        {"_qsort", shim_qsort}, {"_bsearch", shim_bsearch},
        /* wide strings */
        {"_wcslen", shim_wcslen}, {"_wcscmp", shim_wcscmp},
        {"_wcscpy", shim_wcscpy}, {"_wmemcpy", shim_wmemcpy},
        {"_wmemmove", shim_wmemmove}, {"_wmemcmp", shim_wmemcmp},
        {"_wmemchr", shim_wmemchr}, {"_swprintf", shim_swprintf},
        /* process / mach / pthread */
        {"_exit", shim_exit}, {"_perror", shim_perror},
        {"_fsync", shim_return_zero},
        {"_sched_get_priority_max", shim_return_zero},
        {"_sched_get_priority_min", shim_return_zero},
        {"_setlocale", shim_setlocale},
        {"_mach_port_deallocate", shim_mach_port_deallocate},
        {"_mach_host_self", shim_mach_host_self},
        {"_mach_thread_self", shim_mach_thread_self},
        {"_pthread_attr_init", shim_return_zero},
        {"_pthread_attr_destroy", shim_return_zero},
        {"_pthread_attr_setdetachstate", shim_return_zero},
        {"_pthread_attr_setstacksize", shim_return_zero},
        {"_pthread_cond_timedwait", shim_cond_timedwait},
        {"_pthread_create", shim_pthread_create},
        {"_pthread_detach", shim_return_zero},
        {"_pthread_equal", shim_pthread_equal},
        {"_pthread_getname_np", shim_pthread_getname_np},
        {"_pthread_getschedparam", shim_pthread_getschedparam},
        {"_pthread_join", shim_pthread_join},
        {"_pthread_key_delete", shim_return_zero},
        {"_pthread_mach_thread_np", shim_mach_thread_self},
        {"_pthread_setname_np", shim_return_zero},
        {"_pthread_setschedparam", shim_return_zero},
        {"_ferror", shim_ferror}, {"_fileno", shim_fileno}
    };
    size_t i;
    if (b == NULL || lc == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < sizeof table / sizeof table[0]; i++) {
        int st = qs_import_register(b, table[i].name, table[i].fn, lc);
        if (st != QS_OK) {
            return st;
        }
    }
    return QS_OK;
}
