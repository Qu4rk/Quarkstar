/* Guest libc / Darwin / POSIX shims over QsHeap and QsVfs.
 * Original code; no game data. Synthetic behavior only; deterministic clock
 * and RNG. No host syscalls touch the player's files outside the VFS roots.
 */
#include "qs_libc.h"
#include "qs_threads.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#define lc_strcasecmp _stricmp
#else
#include <strings.h>
#define lc_strcasecmp strcasecmp
#endif

#define QS_LIBC_HANDLE_MAGIC 0x51464C45u /* "QFLE" */

/* POSIX strdup is not declared under strict C11 on all hosts (e.g. GCC 15 with
 * -Werror=implicit-function-declaration on Linux). Use a local copy so this
 * runtime builds unchanged on macOS, Linux and MinGW. */
static char *lc_strdup(const char *s) {
    size_t n = strlen(s) + 1u;
    char *p = (char *)malloc(n);
    if (p != NULL) {
        memcpy(p, s, n);
    }
    return p;
}

static int lc_cstr(QsLibc *lc, uint32_t addr, char *out, uint32_t cap) {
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

/* Guest softfp math shims: float bits in r0, double in r0:r1. Results use
 * the ARM default quiet NaN for NaN outputs. */
static float lc_u32_to_f(uint32_t u) {
    float f;
    memcpy(&f, &u, 4u);
    return f;
}
static uint32_t lc_f_to_u32(float f) {
    uint32_t u;
    memcpy(&u, &f, 4u);
    return u;
}
static double lc_u64_to_d(uint64_t u) {
    double d;
    memcpy(&d, &u, 8u);
    return d;
}
static uint64_t lc_d_to_u64(double d) {
    uint64_t u;
    memcpy(&u, &d, 8u);
    return u;
}
static int lc_f_result(QsCpu *cpu, float f) {
    if (isnan(f)) {
        f = lc_u32_to_f(0x7fc00000u);
    }
    cpu->r[0] = lc_f_to_u32(f);
    return QS_OK;
}
static int lc_d_result(QsCpu *cpu, double d) {
    uint64_t u;
    if (isnan(d)) {
        d = lc_u64_to_d(0x7ff8000000000000ULL);
    }
    u = lc_d_to_u64(d);
    cpu->r[0] = (uint32_t)u;
    cpu->r[1] = (uint32_t)(u >> 32);
    return QS_OK;
}
#define LC_F_UNARY(name, expr)                                             \
    static int name(void *user, QsCpu *cpu, QsGuestMemory *mem) {          \
        (void)user;                                                        \
        (void)mem;                                                         \
        return lc_f_result(cpu, (expr));                                   \
    }
LC_F_UNARY(shim_sqrtf, sqrtf(lc_u32_to_f(cpu->r[0])))
LC_F_UNARY(shim_sinf, sinf(lc_u32_to_f(cpu->r[0])))
LC_F_UNARY(shim_cosf, cosf(lc_u32_to_f(cpu->r[0])))
LC_F_UNARY(shim_tanf, tanf(lc_u32_to_f(cpu->r[0])))
LC_F_UNARY(shim_asinf, asinf(lc_u32_to_f(cpu->r[0])))
LC_F_UNARY(shim_acosf, acosf(lc_u32_to_f(cpu->r[0])))
LC_F_UNARY(shim_expf, expf(lc_u32_to_f(cpu->r[0])))
LC_F_UNARY(shim_logf, logf(lc_u32_to_f(cpu->r[0])))
LC_F_UNARY(shim_fabsf, fabsf(lc_u32_to_f(cpu->r[0])))
LC_F_UNARY(shim_floorf, floorf(lc_u32_to_f(cpu->r[0])))
LC_F_UNARY(shim_ceilf, ceilf(lc_u32_to_f(cpu->r[0])))
static int shim_fmodf(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    return lc_f_result(cpu, fmodf(lc_u32_to_f(cpu->r[0]),
                                  lc_u32_to_f(cpu->r[1])));
}
static int shim_atan2f(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    return lc_f_result(cpu, atan2f(lc_u32_to_f(cpu->r[0]),
                                   lc_u32_to_f(cpu->r[1])));
}
static int shim_powf(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    return lc_f_result(cpu, powf(lc_u32_to_f(cpu->r[0]),
                                 lc_u32_to_f(cpu->r[1])));
}
static int shim_sqrt(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    uint64_t u = (uint64_t)cpu->r[0] | ((uint64_t)cpu->r[1] << 32);
    (void)user;
    (void)mem;
    return lc_d_result(cpu, sqrt(lc_u64_to_d(u)));
}

static uint32_t lc_alloc(QsLibc *lc, uint32_t size) {
    int err = 0;
    uint32_t p;
    if (size == 0u) {
        size = 1u;
    }
    p = qs_heap_alloc(lc->heap, size, 8u, &err);
    return p;
}

static uint32_t lc_alloc_cstr(QsLibc *lc, const char *s) {
    uint32_t n = (uint32_t)strlen(s != NULL ? s : "");
    uint32_t p = lc_alloc(lc, n + 1u);
    if (p != 0u) {
        (void)qs_mem_write(lc->mem, p,
                           (const uint8_t *)(s != NULL ? s : ""), n + 1u);
    }
    return p;
}

static void lc_set_errno(QsLibc *lc, int value) {
    if (lc->errno_addr != 0u) {
        (void)qs_mem_write32(lc->mem, lc->errno_addr, (uint32_t)value);
    }
}

/* ---- file handles ------------------------------------------------------- */

static QsLibcFile *lc_find_file(QsLibc *lc, uint32_t handle) {
    uint32_t i;
    if (handle == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_LIBC_MAX_FILES; i++) {
        if (lc->files[i].used && lc->files[i].handle == handle) {
            return &lc->files[i];
        }
    }
    return NULL;
}

static QsLibcFile *lc_new_file(QsLibc *lc, uint32_t *handle_out) {
    uint32_t i;
    uint32_t h;
    for (i = 0u; i < QS_LIBC_MAX_FILES; i++) {
        if (!lc->files[i].used) {
            h = lc_alloc(lc, 8u);
            if (h == 0u) {
                return NULL;
            }
            (void)qs_mem_write32(lc->mem, h, QS_LIBC_HANDLE_MAGIC);
            memset(&lc->files[i], 0, sizeof lc->files[i]);
            lc->files[i].used = 1;
            lc->files[i].handle = h;
            *handle_out = h;
            return &lc->files[i];
        }
    }
    return NULL;
}

static int lc_file_append(QsLibcFile *f, const uint8_t *data, uint32_t n) {
    uint32_t need;
    uint32_t cap;
    uint8_t *p;
    if (n == 0u) {
        return QS_OK;
    }
    need = f->size + n;
    if (need < f->size) {
        return QS_ERR_RANGE;
    }
    if (need > f->cap) {
        cap = f->cap == 0u ? 64u : f->cap;
        while (cap < need) {
            if (cap > 0x7FFFFFFFu) {
                return QS_ERR_NOMEM;
            }
            cap *= 2u;
        }
        p = (uint8_t *)realloc(f->data, cap);
        if (p == NULL) {
            return QS_ERR_NOMEM;
        }
        f->data = p;
        f->cap = cap;
    }
    memcpy(f->data + f->size, data, n);
    f->size = need;
    return QS_OK;
}

static int lc_file_load_vfs(QsLibc *lc, QsLibcFile *f, const char *path) {
    uint8_t *data = NULL;
    uint32_t size = 0u;
    if (qs_vfs_read(lc->vfs, path, &data, &size) == QS_OK) {
        if (size > 0x7FFFFFFFu) {
            free(data);
            return QS_ERR_RANGE;
        }
        f->data = data;
        f->size = size;
        f->cap = size;
        return QS_OK;
    }
    return QS_ERR_NOT_FOUND;
}

static int lc_file_open(QsLibc *lc, const char *path, int writable,
                        int create, int truncate, int append,
                        uint32_t *handle_out) {
    QsLibcFile *f;
    uint32_t h = 0u;
    int st;
    if (path == NULL || path[0] == '\0') {
        lc_set_errno(lc, EINVAL);
        return QS_ERR_ARG;
    }
    f = lc_new_file(lc, &h);
    if (f == NULL) {
        lc_set_errno(lc, ENOMEM);
        return QS_ERR_NOMEM;
    }
    snprintf(f->path, sizeof f->path, "%s", path);
    f->writable = writable;
    st = lc_file_load_vfs(lc, f, path);
    if (st != QS_OK) {
        f->data = NULL;
        f->size = 0u;
        f->cap = 0u;
        if (!create) {
            f->used = 0;
            lc_set_errno(lc, ENOENT);
            return QS_ERR_NOT_FOUND;
        }
    } else if (truncate) {
        f->size = 0u;
    }
    if (append) {
        f->pos = f->size;
    } else {
        f->pos = 0u;
    }
    *handle_out = h;
    return QS_OK;
}

static int lc_file_flush(QsLibc *lc, QsLibcFile *f) {
    if (!f->writable) {
        return QS_OK;
    }
    return qs_vfs_mem_write(lc->vfs, f->path, f->data != NULL ? f->data : NULL,
                            f->size);
}

static int lc_file_close(QsLibc *lc, QsLibcFile *f) {
    int st = lc_file_flush(lc, f);
    free(f->data);
    memset(f, 0, sizeof *f);
    return st;
}

/* ---- allocator shims ---------------------------------------------------- */

static int shim_malloc(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t size = cpu->r[0];
    uint32_t p;
    (void)mem;
    lc->import_calls++;
    if (size == 0u) {
        size = 1u;
    }
    p = lc_alloc(lc, size);
    if (p == 0u) {
        lc_set_errno(lc, ENOMEM);
    }
    cpu->r[0] = p;
    return QS_OK;
}

static int shim_calloc(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t count = cpu->r[0], size = cpu->r[1];
    uint64_t total = (uint64_t)count * (uint64_t)size;
    uint32_t p;
    (void)mem;
    lc->import_calls++;
    if (total == 0u) {
        total = 1u;
    }
    if (total > 0x40000000u) {
        lc_set_errno(lc, ENOMEM);
        cpu->r[0] = 0u;
        return QS_OK;
    }
    p = lc_alloc(lc, (uint32_t)total);
    if (p == 0u) {
        lc_set_errno(lc, ENOMEM);
    } else {
        uint8_t zero[256];
        uint32_t left = (uint32_t)total, off = 0u;
        memset(zero, 0, sizeof zero);
        while (left > 0u) {
            uint32_t n = left > sizeof zero ? (uint32_t)sizeof zero : left;
            if (qs_mem_write(lc->mem, p + off, zero, n) != QS_OK) {
                break;
            }
            off += n;
            left -= n;
        }
    }
    cpu->r[0] = p;
    return QS_OK;
}

static int shim_realloc(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t old = cpu->r[0], size = cpu->r[1];
    uint32_t p;
    uint32_t old_size = 0u;
    (void)mem;
    lc->import_calls++;
    if (old == 0u) {
        p = lc_alloc(lc, size);
        cpu->r[0] = p;
        return QS_OK;
    }
    if (size == 0u) {
        (void)qs_heap_free(lc->heap, old);
        cpu->r[0] = 0u;
        return QS_OK;
    }
    {
        uint32_t i;
        for (i = 0u; i < lc->heap->block_count; i++) {
            if (lc->heap->blocks[i].addr == old) {
                old_size = lc->heap->blocks[i].size;
                break;
            }
        }
    }
    p = lc_alloc(lc, size);
    if (p == 0u) {
        lc_set_errno(lc, ENOMEM);
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (old_size > 0u) {
        uint32_t n = old_size < size ? old_size : size;
        uint8_t tmp[256];
        uint32_t off = 0u;
        while (off < n) {
            uint32_t chunk = n - off > sizeof tmp ? (uint32_t)sizeof tmp : n - off;
            if (qs_mem_read(lc->mem, old + off, tmp, chunk) != QS_OK ||
                qs_mem_write(lc->mem, p + off, tmp, chunk) != QS_OK) {
                break;
            }
            off += chunk;
        }
    }
    (void)qs_heap_free(lc->heap, old);
    cpu->r[0] = p;
    return QS_OK;
}

static int shim_free(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    if (cpu->r[0] != 0u) {
        (void)qs_heap_free(lc->heap, cpu->r[0]);
    }
    return QS_OK;
}

static int shim_posix_memalign(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    int err = 0;
    uint32_t out = cpu->r[0], align = cpu->r[1], size = cpu->r[2];
    uint32_t p;
    (void)mem;
    lc->import_calls++;
    if (align < sizeof(void *) || (align & (align - 1u)) != 0u) {
        cpu->r[0] = EINVAL;
        return QS_OK;
    }
    if (size == 0u) {
        size = 1u;
    }
    p = qs_heap_alloc(lc->heap, size, align, &err);
    if (p == 0u) {
        cpu->r[0] = err != 0 ? ENOMEM : EINVAL;
        return QS_OK;
    }
    if (out != 0u) {
        (void)qs_mem_write32(lc->mem, out, p);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ---- string helpers ----------------------------------------------------- */

static int shim_strlen(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t i = 0u;
    (void)mem;
    lc->import_calls++;
    while (i < 0x100000u) {
        uint32_t ch = 0u;
        if (qs_mem_read8(lc->mem, (cpu->r[0] + i) & 0xFFFFFFFFu, &ch) != QS_OK ||
            ch == 0u) {
            break;
        }
        i++;
    }
    cpu->r[0] = i;
    return QS_OK;
}

static int lc_cmp(QsLibc *lc, uint32_t a, uint32_t b, uint32_t n, int bounded) {
    uint32_t i;
    for (i = 0u; i < n; i++) {
        uint32_t ca = 0u, cb = 0u;
        if (qs_mem_read8(lc->mem, (a + i) & 0xFFFFFFFFu, &ca) != QS_OK ||
            qs_mem_read8(lc->mem, (b + i) & 0xFFFFFFFFu, &cb) != QS_OK) {
            break;
        }
        if (ca != cb) {
            return ca < cb ? -1 : 1;
        }
        if (ca == 0u) {
            return 0;
        }
        if (bounded && i + 1u >= n) {
            return 0;
        }
    }
    return 0;
}

static int shim_strcmp(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t a = cpu->r[0], b = cpu->r[1];
    (void)mem;
    lc->import_calls++;
    if (getenv("QS_TRACE_STRCMP") != NULL) {
        static unsigned long ncmp;
        if (ncmp < 8u || (ncmp % 500000u) == 0u) {
            char sa[96], sb[96];
            uint32_t i;
            for (i = 0u; i < 95u; i++) {
                uint32_t ca = 0u, cb = 0u;
                if (qs_mem_read8(lc->mem, (a + i) & 0xFFFFFFFFu, &ca) != QS_OK || ca == 0u || ca < 32u || ca > 126u) ca = 0u;
                if (qs_mem_read8(lc->mem, (b + i) & 0xFFFFFFFFu, &cb) != QS_OK || cb == 0u || cb < 32u || cb > 126u) cb = 0u;
                sa[i] = (char)ca; sb[i] = (char)cb;
                if (ca == 0u && cb == 0u) { i++; break; }
            }
            if (i > 95u) i = 95u;
            sa[i] = 0; sb[i] = 0;
            fprintf(stderr, "QS_STRCMP n=%lu a=%s b=%s\n", ncmp, sa, sb);
            fflush(stderr);
        }
        ncmp++;
    }
    cpu->r[0] = (uint32_t)(int32_t)lc_cmp(lc, a, b, 0x100000u, 0);
    return QS_OK;
}

static int shim_strncmp(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = (uint32_t)(int32_t)lc_cmp(lc, cpu->r[0], cpu->r[1], cpu->r[2], 1);
    return QS_OK;
}

static int shim_memcmp(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t i, n = cpu->r[2];
    (void)mem;
    lc->import_calls++;
    for (i = 0u; i < n; i++) {
        uint32_t ca = 0u, cb = 0u;
        if (qs_mem_read8(lc->mem, (cpu->r[0] + i) & 0xFFFFFFFFu, &ca) != QS_OK ||
            qs_mem_read8(lc->mem, (cpu->r[1] + i) & 0xFFFFFFFFu, &cb) != QS_OK) {
            break;
        }
        if (ca != cb) {
            cpu->r[0] = ca < cb ? 0xFFFFFFFFu : 1u;
            return QS_OK;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_strcpy(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t dst = cpu->r[0], src = cpu->r[1], i = 0u;
    (void)mem;
    lc->import_calls++;
    while (i < 0x100000u) {
        uint32_t ch = 0u;
        if (qs_mem_read8(lc->mem, (src + i) & 0xFFFFFFFFu, &ch) != QS_OK) {
            break;
        }
        (void)qs_mem_write8(lc->mem, (dst + i) & 0xFFFFFFFFu, ch);
        if (ch == 0u) {
            break;
        }
        i++;
    }
    cpu->r[0] = dst;
    return QS_OK;
}

static int shim_strncpy(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t dst = cpu->r[0], src = cpu->r[1], n = cpu->r[2], i;
    int ended = 0;
    (void)mem;
    lc->import_calls++;
    for (i = 0u; i < n; i++) {
        uint32_t ch = 0u;
        if (!ended) {
            if (qs_mem_read8(lc->mem, (src + i) & 0xFFFFFFFFu, &ch) != QS_OK ||
                ch == 0u) {
                ch = 0u;
                ended = 1;
            } else {
                /* keep copy pending */
            }
        }
        (void)qs_mem_write8(lc->mem, (dst + i) & 0xFFFFFFFFu, ch);
    }
    cpu->r[0] = dst;
    return QS_OK;
}

static int shim_strcat(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t dst = cpu->r[0], src = cpu->r[1], d = 0u, s = 0u;
    (void)mem;
    lc->import_calls++;
    while (d < 0x100000u) {
        uint32_t ch = 0u;
        if (qs_mem_read8(lc->mem, (dst + d) & 0xFFFFFFFFu, &ch) != QS_OK ||
            ch == 0u) {
            break;
        }
        d++;
    }
    while (s < 0x100000u) {
        uint32_t ch = 0u;
        if (qs_mem_read8(lc->mem, (src + s) & 0xFFFFFFFFu, &ch) != QS_OK) {
            break;
        }
        (void)qs_mem_write8(lc->mem, (dst + d + s) & 0xFFFFFFFFu, ch);
        if (ch == 0u) {
            break;
        }
        s++;
    }
    cpu->r[0] = dst;
    return QS_OK;
}

static int shim_strchr(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t base = cpu->r[0], want = cpu->r[1] & 0xFFu, i = 0u;
    (void)mem;
    lc->import_calls++;
    while (i < 0x100000u) {
        uint32_t ch = 0u;
        if (qs_mem_read8(lc->mem, (base + i) & 0xFFFFFFFFu, &ch) != QS_OK) {
            break;
        }
        if (ch == want) {
            cpu->r[0] = base + i;
            return QS_OK;
        }
        if (ch == 0u) {
            break;
        }
        i++;
    }
    cpu->r[0] = want == 0u ? base + i : 0u;
    return QS_OK;
}

static int shim_strstr(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char hay[1025], needle[257];
    char *found;
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], hay, sizeof hay) != QS_OK ||
        lc_cstr(lc, cpu->r[1], needle, sizeof needle) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    found = strstr(hay, needle);
    cpu->r[0] = found != NULL
                    ? cpu->r[0] + (uint32_t)(found - hay)
                    : 0u;
    return QS_OK;
}

static int shim_strdup(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char tmp[1025];
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], tmp, sizeof tmp) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    cpu->r[0] = lc_alloc_cstr(lc, tmp);
    return QS_OK;
}

static int shim_strcasecmp(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char a[512], b[512];
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], a, sizeof a) != QS_OK ||
        lc_cstr(lc, cpu->r[1], b, sizeof b) != QS_OK) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    cpu->r[0] = (uint32_t)(int32_t)lc_strcasecmp(a, b);
    return QS_OK;
}

static int shim_bzero(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t n = cpu->r[1], off = 0u;
    uint8_t zero[128];
    (void)mem;
    lc->import_calls++;
    memset(zero, 0, sizeof zero);
    while (off < n) {
        uint32_t chunk = n - off > sizeof zero ? (uint32_t)sizeof zero : n - off;
        (void)qs_mem_write(lc->mem, (cpu->r[0] + off) & 0xFFFFFFFFu, zero, chunk);
        off += chunk;
    }
    return QS_OK;
}

/* ---- stdlib / env ------------------------------------------------------- */

static int shim_atoi(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char tmp[128];
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], tmp, sizeof tmp) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    cpu->r[0] = (uint32_t)(int32_t)strtol(tmp, NULL, 10);
    return QS_OK;
}

static int shim_strtol(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char tmp[128];
    char *end = NULL;
    long v;
    uint32_t base = cpu->r[0], endp = cpu->r[1];
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, base, tmp, sizeof tmp) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    v = strtol(tmp, &end, (int)cpu->r[2]);
    cpu->r[0] = (uint32_t)(int32_t)v;
    if (endp != 0u) {
        uint32_t off = end != NULL ? (uint32_t)(end - tmp) : 0u;
        (void)qs_mem_write32(lc->mem, endp, base + off);
    }
    return QS_OK;
}

static int shim_abs(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    int32_t v = (int32_t)cpu->r[0];
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = (uint32_t)(v < 0 ? -v : v);
    return QS_OK;
}

static int shim_rand(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    lc->rand_state = lc->rand_state * 1103515245u + 12345u;
    cpu->r[0] = (lc->rand_state >> 16) & 0x7FFFu;
    return QS_OK;
}

static int shim_srand(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    lc->rand_state = cpu->r[0];
    return QS_OK;
}

static int shim_arc4random(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t v;
    (void)mem;
    lc->import_calls++;
    lc->rand_state = lc->rand_state * 1664525u + 1013904223u;
    v = lc->rand_state;
    v ^= v >> 16;
    v *= 0x7FEB352Du;
    v ^= v >> 15;
    cpu->r[0] = v;
    return QS_OK;
}

static int shim_arc4random_uniform(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t bound = cpu->r[0];
    (void)mem;
    lc->import_calls++;
    if (bound == 0u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    lc->rand_state = lc->rand_state * 1664525u + 1013904223u;
    cpu->r[0] = (lc->rand_state >> 8) % bound;
    return QS_OK;
}

static int lc_env_index(QsLibc *lc, const char *name) {
    uint32_t i;
    size_t n = strlen(name);
    for (i = 0u; i < lc->env_count; i++) {
        if (strncmp(lc->env[i], name, n) == 0 && lc->env[i][n] == '=') {
            return (int)i;
        }
    }
    return -1;
}

static int shim_getenv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char name[128];
    int idx;
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], name, sizeof name) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    idx = lc_env_index(lc, name);
    if (idx < 0) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    {
        const char *eq = strchr(lc->env[idx], '=');
        cpu->r[0] = lc_alloc_cstr(lc, eq != NULL ? eq + 1 : "");
    }
    return QS_OK;
}

static int shim_setenv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char name[128], value[512];
    char line[768];
    int idx;
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], name, sizeof name) != QS_OK ||
        lc_cstr(lc, cpu->r[1], value, sizeof value) != QS_OK ||
        name[0] == '\0' || strchr(name, '=') != NULL) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    snprintf(line, sizeof line, "%s=%s", name, value);
    idx = lc_env_index(lc, name);
    if (idx >= 0) {
        char *p = lc_strdup(line);
        if (p == NULL) {
            cpu->r[0] = 0xFFFFFFFFu;
            return QS_OK;
        }
        free(lc->env[idx]);
        lc->env[idx] = p;
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (lc->env_count >= QS_LIBC_MAX_ENV) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    lc->env[lc->env_count] = lc_strdup(line);
    if (lc->env[lc->env_count] == NULL) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    lc->env_count++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_unsetenv(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char name[128];
    int idx;
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], name, sizeof name) != QS_OK) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    idx = lc_env_index(lc, name);
    if (idx >= 0) {
        uint32_t i;
        free(lc->env[idx]);
        for (i = (uint32_t)idx + 1u; i < lc->env_count; i++) {
            lc->env[i - 1u] = lc->env[i];
        }
        lc->env_count--;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ---- time / process ----------------------------------------------------- */

static uint64_t lc_wall_us(const QsLibc *lc) {
    return lc->wall_base_us + lc->elapsed_us;
}

static int shim_gettimeofday(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint64_t t;
    (void)mem;
    lc->import_calls++;
    t = lc_wall_us(lc);
    if (cpu->r[0] != 0u) {
        (void)qs_mem_write32(lc->mem, cpu->r[0], (uint32_t)(t / 1000000u));
        (void)qs_mem_write32(lc->mem, cpu->r[0] + 4u,
                             (uint32_t)(t % 1000000u));
    }
    if (cpu->r[1] != 0u) {
        (void)qs_mem_write32(lc->mem, cpu->r[1], 0u);
        (void)qs_mem_write32(lc->mem, cpu->r[1] + 4u, 0u);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_clock_gettime(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t clk = cpu->r[0], out = cpu->r[1];
    uint64_t t;
    (void)mem;
    lc->import_calls++;
    t = clk == 0u ? lc_wall_us(lc) : lc->elapsed_us;
    if (out != 0u) {
        (void)qs_mem_write32(lc->mem, out, (uint32_t)(t / 1000000u));
        (void)qs_mem_write32(lc->mem, out + 4u, (uint32_t)((t % 1000000u) * 1000u));
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_time(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t sec = (uint32_t)(lc_wall_us(lc) / 1000000u);
    (void)mem;
    lc->import_calls++;
    if (cpu->r[0] != 0u) {
        (void)qs_mem_write32(lc->mem, cpu->r[0], sec);
    }
    cpu->r[0] = sec;
    return QS_OK;
}

static int shim_mach_absolute_time(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint64_t t = lc->elapsed_us * 1000u + 1000000000ull;
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = (uint32_t)(t & 0xFFFFFFFFu);
    cpu->r[1] = (uint32_t)(t >> 32);
    return QS_OK;
}

static int shim_mach_timebase_info(void *user, QsCpu *cpu,
                                   QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    if (cpu->r[0] != 0u) {
        (void)qs_mem_write32(lc->mem, cpu->r[0], 1u);
        (void)qs_mem_write32(lc->mem, cpu->r[0] + 4u, 1u);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_sleep(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t sec = cpu->r[0];
    (void)mem;
    lc->import_calls++;
    lc->elapsed_us += (uint64_t)sec * 1000000u;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_usleep(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t us = cpu->r[0];
    (void)mem;
    lc->import_calls++;
    if (qs_threads_usleep(cpu, us)) {
        cpu->r[0] = 0u;
        return QS_YIELD;
    }
    lc->elapsed_us += us;
    cpu->r[0] = 0u;
    return QS_OK;
}

/* Cooperative sched_yield. Guest spin-waits (a lock acquire loop built on
 * mach_absolute_time + sched_yield) need virtual time to advance so their
 * timeout expires and other guest threads to get a chance to run. Advance
 * the virtual clock by 1 ms and return QS_BLOCKED once when guest threads
 * are active so the host pumps them; the stub is re-entered right after, so
 * a per-thread pending flag makes the second call complete with QS_OK. */
static int shim_sched_yield(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    static unsigned char yield_pending[QS_MAX_GUEST_THREADS + 1];
    static int trace = -1;
    static unsigned long yields = 0ul;
    QsLibc *lc = (QsLibc *)user;
    int cur, idx, i;
    (void)mem;
    if (lc != NULL) {
        lc->import_calls++;
        lc->elapsed_us += 1000u;
    }
    if (cpu != NULL) {
        cpu->r[0] = 0u;
    }
    if (trace < 0) {
        trace = getenv("QS_TRACE_YIELD") != NULL ? 1 : 0;
    }
    yields++;
    if (trace != 0 && (yields <= 8ul || (yields % 500ul) == 0ul)) {
        fprintf(stderr, "QS_YIELD n=%lu tid=%d active=%d elapsed_us=%llu\n",
                yields, qs_threads_current(), qs_threads_active(),
                (unsigned long long)(lc != NULL ? lc->elapsed_us : 0u));
        fflush(stderr);
    }
    if (!qs_threads_active()) {
        return QS_OK;
    }
    cur = qs_threads_current();
    idx = 0;
    if (cur != 0) {
        for (i = 0; i < qs_threads_count(); i++) {
            QsGuestThread *t = qs_threads_at(i);
            if (t != NULL && t->tid == (uint32_t)cur) {
                idx = i + 1;
                break;
            }
        }
    }
    if (yield_pending[idx] == 0u) {
        yield_pending[idx] = 1u;
        return QS_BLOCKED;
    }
    yield_pending[idx] = 0u;
    return QS_OK;
}

static int shim_getuid(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = 501u;
    return QS_OK;
}

static int shim_isatty(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_abort(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)cpu;
    (void)mem;
    lc->import_calls++;
    return QS_ERR_UNSUPPORTED;
}

static int shim_errno_location(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = lc->errno_addr;
    return QS_OK;
}

static int shim_strerror(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    int e = (int)cpu->r[0];
    const char *msg = "unknown error";
    (void)mem;
    lc->import_calls++;
    switch (e) {
        case 0: msg = "Success"; break;
        case ENOENT: msg = "No such file or directory"; break;
        case EINVAL: msg = "Invalid argument"; break;
        case ENOMEM: msg = "Cannot allocate memory"; break;
        case EACCES: msg = "Permission denied"; break;
        case EEXIST: msg = "File exists"; break;
        case ENOTDIR: msg = "Not a directory"; break;
        case EISDIR: msg = "Is a directory"; break;
        default: break;
    }
    cpu->r[0] = lc_alloc_cstr(lc, msg);
    return QS_OK;
}

/* ---- stdio / descriptors ------------------------------------------------ */

static int lc_mode_flags(const char *mode, int *writable, int *create,
                         int *truncate, int *append) {
    *writable = 0;
    *create = 0;
    *truncate = 0;
    *append = 0;
    if (mode == NULL || mode[0] == '\0') {
        return QS_ERR_ARG;
    }
    switch (mode[0]) {
        case 'r':
            *writable = strchr(mode, '+') != NULL;
            break;
        case 'w':
            *writable = 1;
            *create = 1;
            *truncate = 1;
            break;
        case 'a':
            *writable = 1;
            *create = 1;
            *append = 1;
            break;
        default:
            return QS_ERR_ARG;
    }
    return QS_OK;
}

static int shim_fopen(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char path[QS_LIBC_PATH_MAX], mode[16];
    int writable = 0, create = 0, truncate = 0, append = 0;
    uint32_t h = 0u;
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], path, sizeof path) != QS_OK ||
        lc_cstr(lc, cpu->r[1], mode, sizeof mode) != QS_OK ||
        lc_mode_flags(mode, &writable, &create, &truncate, &append) != QS_OK) {
        lc_set_errno(lc, EINVAL);
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (lc_file_open(lc, path, writable, create, truncate, append, &h) !=
        QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    cpu->r[0] = h;
    return QS_OK;
}

static int shim_fclose(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    QsLibcFile *f = lc_find_file(lc, cpu->r[0]);
    (void)mem;
    lc->import_calls++;
    if (f == NULL) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    cpu->r[0] = lc_file_close(lc, f) == QS_OK ? 0u : 0xFFFFFFFFu;
    return QS_OK;
}

static int shim_fflush(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    QsLibcFile *f = lc_find_file(lc, cpu->r[0]);
    (void)mem;
    lc->import_calls++;
    if (f == NULL) {
        cpu->r[0] = cpu->r[0] == 0u ? 0u : 0xFFFFFFFFu;
        return QS_OK;
    }
    cpu->r[0] = lc_file_flush(lc, f) == QS_OK ? 0u : 0xFFFFFFFFu;
    return QS_OK;
}

static int shim_fread(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t ptr = cpu->r[0], size = cpu->r[1], nmemb = cpu->r[2];
    QsLibcFile *f = lc_find_file(lc, cpu->r[3]);
    uint64_t want;
    uint32_t avail, n;
    (void)mem;
    lc->import_calls++;
    if (f == NULL || size == 0u || nmemb == 0u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    want = (uint64_t)size * (uint64_t)nmemb;
    if (want > 0x10000000u) {
        want = 0x10000000u;
    }
    avail = f->pos < f->size ? f->size - f->pos : 0u;
    n = (uint32_t)want < avail ? (uint32_t)want : avail;
    if (n > 0u) {
        (void)qs_mem_write(lc->mem, ptr, f->data + f->pos, n);
        f->pos += n;
    }
    cpu->r[0] = n / size;
    return QS_OK;
}

static int shim_fwrite(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t ptr = cpu->r[0], size = cpu->r[1], nmemb = cpu->r[2];
    QsLibcFile *f = lc_find_file(lc, cpu->r[3]);
    uint64_t total;
    uint8_t *tmp;
    int st;
    (void)mem;
    lc->import_calls++;
    if (f == NULL || !f->writable || size == 0u || nmemb == 0u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    total = (uint64_t)size * (uint64_t)nmemb;
    if (total > 0x10000000u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    tmp = (uint8_t *)malloc((size_t)total);
    if (tmp == NULL) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (qs_mem_read(lc->mem, ptr, tmp, (uint32_t)total) != QS_OK) {
        free(tmp);
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (f->pos > f->size) {
        f->pos = f->size;
    }
    if (f->pos < f->size) {
        uint32_t n = (uint32_t)total;
        uint32_t overwrite = f->size - f->pos < n ? f->size - f->pos : n;
        memcpy(f->data + f->pos, tmp, overwrite);
        f->pos += overwrite;
        if (overwrite < n) {
            st = lc_file_append(f, tmp + overwrite, n - overwrite);
            if (st != QS_OK) {
                free(tmp);
                cpu->r[0] = 0u;
                return QS_OK;
            }
            f->pos = f->size;
        }
        free(tmp);
        cpu->r[0] = nmemb;
        return QS_OK;
    }
    st = lc_file_append(f, tmp, (uint32_t)total);
    free(tmp);
    if (st != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    f->pos = f->size;
    cpu->r[0] = nmemb;
    return QS_OK;
}

static int shim_fseek(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    QsLibcFile *f = lc_find_file(lc, cpu->r[0]);
    int32_t off = (int32_t)cpu->r[1];
    int whence = (int)cpu->r[2];
    int64_t base, target;
    (void)mem;
    lc->import_calls++;
    if (f == NULL) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    base = whence == 0 ? 0 : (whence == 1 ? (int64_t)f->pos : (int64_t)f->size);
    target = base + off;
    if (target < 0) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    f->pos = (uint32_t)target;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_ftell(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    QsLibcFile *f = lc_find_file(lc, cpu->r[0]);
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = f != NULL ? f->pos : 0xFFFFFFFFu;
    return QS_OK;
}

static int shim_feof(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    QsLibcFile *f = lc_find_file(lc, cpu->r[0]);
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = f != NULL && f->pos >= f->size ? 1u : 0u;
    return QS_OK;
}

static int shim_fgets(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t buf = cpu->r[0], n = cpu->r[1];
    QsLibcFile *f = lc_find_file(lc, cpu->r[2]);
    uint32_t i = 0u;
    (void)mem;
    lc->import_calls++;
    if (f == NULL || n == 0u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    while (i + 1u < n && f->pos < f->size) {
        uint8_t ch = f->data[f->pos++];
        (void)qs_mem_write8(lc->mem, (buf + i) & 0xFFFFFFFFu, ch);
        i++;
        if (ch == '\n') {
            break;
        }
    }
    (void)qs_mem_write8(lc->mem, (buf + i) & 0xFFFFFFFFu, 0u);
    cpu->r[0] = i > 0u ? buf : 0u;
    return QS_OK;
}

static int shim_fputs(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char tmp[1025];
    QsLibcFile *f = lc_find_file(lc, cpu->r[1]);
    (void)mem;
    lc->import_calls++;
    if (f == NULL || !f->writable ||
        lc_cstr(lc, cpu->r[0], tmp, sizeof tmp) != QS_OK) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    {
        uint32_t n = (uint32_t)strlen(tmp);
        int st;
        if (f->pos > f->size) {
            f->pos = f->size;
        }
        if (f->pos < f->size) {
            uint32_t overwrite = f->size - f->pos;
            if (overwrite > n) {
                overwrite = n;
            }
            memcpy(f->data + f->pos, tmp, overwrite);
            f->pos += overwrite;
            if (overwrite < n) {
                st = lc_file_append(f, (const uint8_t *)tmp + overwrite,
                                    n - overwrite);
                if (st != QS_OK) {
                    cpu->r[0] = 0xFFFFFFFFu;
                    return QS_OK;
                }
                f->pos = f->size;
            }
        } else {
            st = lc_file_append(f, (const uint8_t *)tmp, n);
            if (st != QS_OK) {
                cpu->r[0] = 0xFFFFFFFFu;
                return QS_OK;
            }
            f->pos = f->size;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int lc_open_flags(int flags, int *writable, int *create, int *truncate,
                         int *append) {
    *writable = (flags & 3) != 0;
    *create = (flags & 0x200) != 0;
    *truncate = (flags & 0x400) != 0;
    *append = (flags & 0x8) != 0;
    return QS_OK;
}

static int shim_open(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char path[QS_LIBC_PATH_MAX];
    int writable = 0, create = 0, truncate = 0, append = 0;
    uint32_t h = 0u;
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], path, sizeof path) != QS_OK) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    (void)lc_open_flags((int)cpu->r[1], &writable, &create, &truncate, &append);
    if (lc_file_open(lc, path, writable, create, truncate, append, &h) !=
        QS_OK) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    cpu->r[0] = h;
    return QS_OK;
}

static int shim_close(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return shim_fclose(user, cpu, mem);
}

static int shim_read(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    QsLibcFile *f = lc_find_file(lc, cpu->r[0]);
    uint32_t buf = cpu->r[1], n = cpu->r[2];
    uint32_t avail, take;
    (void)mem;
    lc->import_calls++;
    if (f == NULL || buf == 0u) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    avail = f->pos < f->size ? f->size - f->pos : 0u;
    take = n < avail ? n : avail;
    if (take > 0u) {
        (void)qs_mem_write(lc->mem, buf, f->data + f->pos, take);
        f->pos += take;
    }
    cpu->r[0] = take;
    return QS_OK;
}

static int shim_write(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    QsLibcFile *f = lc_find_file(lc, cpu->r[0]);
    uint32_t buf = cpu->r[1], n = cpu->r[2];
    uint8_t *tmp;
    int st;
    (void)mem;
    lc->import_calls++;
    if (f == NULL || !f->writable || n > 0x10000000u) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    tmp = n > 0u ? (uint8_t *)malloc(n) : NULL;
    if (n > 0u && tmp == NULL) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    if (n > 0u && qs_mem_read(lc->mem, buf, tmp, n) != QS_OK) {
        free(tmp);
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    if (f->pos > f->size) {
        f->pos = f->size;
    }
    if (f->pos + n > f->size) {
        uint32_t old_size = f->size;
        uint32_t need = f->pos + n;
        if (need > f->cap) {
            uint32_t cap = f->cap == 0u ? 64u : f->cap;
            uint8_t *p;
            while (cap < need) {
                cap *= 2u;
            }
            p = (uint8_t *)realloc(f->data, cap);
            if (p == NULL) {
                free(tmp);
                cpu->r[0] = 0xFFFFFFFFu;
                return QS_OK;
            }
            f->data = p;
            f->cap = cap;
        }
        if (f->pos > old_size) {
            memset(f->data + old_size, 0, f->pos - old_size);
        }
        f->size = need;
    }
    if (n > 0u) {
        memcpy(f->data + f->pos, tmp, n);
        f->pos += n;
    }
    free(tmp);
    st = lc_file_flush(lc, f);
    cpu->r[0] = st == QS_OK ? n : 0xFFFFFFFFu;
    return QS_OK;
}

static int shim_lseek(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    QsLibcFile *f = lc_find_file(lc, cpu->r[0]);
    int32_t off = (int32_t)cpu->r[1];
    int whence = (int)cpu->r[2];
    int64_t base, target;
    (void)mem;
    lc->import_calls++;
    if (f == NULL) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    base = whence == 0 ? 0 : (whence == 1 ? (int64_t)f->pos : (int64_t)f->size);
    target = base + off;
    if (target < 0) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    f->pos = (uint32_t)target;
    cpu->r[0] = f->pos;
    return QS_OK;
}

static int shim_access(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char path[QS_LIBC_PATH_MAX];
    uint32_t size = 0u;
    int is_dir = 0;
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], path, sizeof path) != QS_OK ||
        qs_vfs_stat(lc->vfs, path, &size, &is_dir) != QS_OK) {
        lc_set_errno(lc, ENOENT);
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_mkdir(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char path[QS_LIBC_PATH_MAX];
    int st;
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], path, sizeof path) != QS_OK) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    st = qs_vfs_mem_mkdir(lc->vfs, path);
    cpu->r[0] = st == QS_OK ? 0u : 0xFFFFFFFFu;
    return QS_OK;
}

static int shim_unlink(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char path[QS_LIBC_PATH_MAX];
    int st;
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], path, sizeof path) != QS_OK) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    st = qs_vfs_mem_remove(lc->vfs, path);
    cpu->r[0] = st == QS_OK ? 0u : 0xFFFFFFFFu;
    return QS_OK;
}

static int shim_rename(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char from[QS_LIBC_PATH_MAX], to[QS_LIBC_PATH_MAX];
    uint8_t *data = NULL;
    uint32_t size = 0u;
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], from, sizeof from) != QS_OK ||
        lc_cstr(lc, cpu->r[1], to, sizeof to) != QS_OK ||
        qs_vfs_read(lc->vfs, from, &data, &size) != QS_OK) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    if (qs_vfs_mem_write(lc->vfs, to, data, size) != QS_OK) {
        free(data);
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    free(data);
    (void)qs_vfs_mem_remove(lc->vfs, from);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_getcwd(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t buf = cpu->r[0], size = cpu->r[1];
    const char *cwd = lc->vfs->cwd[0] != '\0' ? lc->vfs->cwd : "/";
    uint32_t n = (uint32_t)strlen(cwd) + 1u;
    (void)mem;
    lc->import_calls++;
    if (buf == 0u || size < n) {
        lc_set_errno(lc, EINVAL);
        cpu->r[0] = 0u;
        return QS_OK;
    }
    (void)qs_mem_write(lc->mem, buf, (const uint8_t *)cwd, n);
    cpu->r[0] = buf;
    return QS_OK;
}

static int shim_chdir(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char path[QS_LIBC_PATH_MAX];
    int st;
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], path, sizeof path) != QS_OK) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    st = qs_vfs_set_cwd(lc->vfs, path);
    cpu->r[0] = st == QS_OK ? 0u : 0xFFFFFFFFu;
    return QS_OK;
}

static int shim_realpath(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    char in[QS_LIBC_PATH_MAX], out[QS_LIBC_PATH_MAX];
    (void)mem;
    lc->import_calls++;
    if (lc_cstr(lc, cpu->r[0], in, sizeof in) != QS_OK ||
        qs_vfs_resolve_guest(lc->vfs, in, out, sizeof out) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (cpu->r[1] != 0u) {
        (void)qs_mem_write(lc->mem, cpu->r[1], (const uint8_t *)out,
                           (uint32_t)strlen(out) + 1u);
        cpu->r[0] = cpu->r[1];
    } else {
        cpu->r[0] = lc_alloc_cstr(lc, out);
    }
    return QS_OK;
}

/* ---- pthread / TLS / signals / misc stubs ------------------------------- */

static int shim_pthread_key_create(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t key;
    (void)mem;
    lc->import_calls++;
    if (cpu->r[0] == 0u || lc->next_key >= QS_LIBC_MAX_KEYS) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    key = lc->next_key++;
    lc->tls[key] = 0u;
    (void)qs_threads_tls_set(key, 0u);
    (void)qs_mem_write32(lc->mem, cpu->r[0], key);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_pthread_getspecific(void *user, QsCpu *cpu,
                                    QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t key = cpu->r[0];
    uint32_t val = 0u;
    (void)mem;
    lc->import_calls++;
    if (key < QS_LIBC_MAX_KEYS && qs_threads_tls_get(key, &val)) {
        cpu->r[0] = val;
    } else {
        cpu->r[0] = key < QS_LIBC_MAX_KEYS ? lc->tls[key] : 0u;
    }
    return QS_OK;
}

static int shim_pthread_setspecific(void *user, QsCpu *cpu,
                                    QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t key = cpu->r[0], val = cpu->r[1];
    (void)mem;
    lc->import_calls++;
    if (key >= QS_LIBC_MAX_KEYS) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_OK;
    }
    lc->tls[key] = val;
    (void)qs_threads_tls_set(key, val);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_zero_ok(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)cpu;
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_cond_wait(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t result = 0u;
    (void)mem;
    lc->import_calls++;
    if (qs_sync_cond_wait(cpu->r[0], cpu->r[1], 0, 0u, &result) == 1) {
        return QS_BLOCKED;
    }
    cpu->r[0] = result;
    return QS_OK;
}

static int shim_mutex_init(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    (void)qs_sync_mutex_init(cpu->r[0], cpu->r[1]);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_mutex_destroy(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    (void)qs_sync_mutex_destroy(cpu->r[0]);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_mutex_lock(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t result = 0u;
    (void)mem;
    lc->import_calls++;
    if (qs_sync_mutex_lock(cpu->r[0], 0, &result) == 1) {
        return QS_BLOCKED;
    }
    if (result != 0u && getenv("QS_TRACE_SYNC") != NULL) {
        fprintf(stderr, "QS_MUTEX_LOCK_FAIL tid=%d addr=0x%08x ret=%u lr=0x%08x\n",
                qs_threads_current(), (unsigned)cpu->r[0],
                (unsigned)result, (unsigned)cpu->r[14]);
        fflush(stderr);
    }
    cpu->r[0] = result;
    return QS_OK;
}

static int shim_mutex_trylock(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t result = 0u;
    (void)mem;
    lc->import_calls++;
    (void)qs_sync_mutex_lock(cpu->r[0], 1, &result);
    cpu->r[0] = result;
    return QS_OK;
}

static int shim_mutex_unlock(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    uint32_t result = 0u;
    (void)mem;
    lc->import_calls++;
    (void)qs_sync_mutex_unlock(cpu->r[0], &result);
    cpu->r[0] = result;
    return QS_OK;
}

static int shim_mutexattr_init(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    (void)qs_sync_mutexattr_init(cpu->r[0]);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_mutexattr_settype(void *user, QsCpu *cpu,
                                  QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    (void)qs_sync_mutexattr_settype(cpu->r[0], (int)(int32_t)cpu->r[1]);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_mutexattr_destroy(void *user, QsCpu *cpu,
                                  QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    (void)qs_sync_mutexattr_destroy(cpu->r[0]);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_cond_signal(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    (void)qs_sync_cond_signal(cpu->r[0], 0);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_cond_broadcast(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    (void)qs_sync_cond_signal(cpu->r[0], 1);
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_cond_init(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_one(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = 1u;
    return QS_OK;
}

static int shim_self(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = qs_threads_self_id();
    return QS_OK;
}

static int shim_null_zero(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)user;
    (void)mem;
    lc->import_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ---- init / registration ------------------------------------------------ */

void qs_libc_set_wall_us(QsLibc *lc, uint64_t wall_us) {
    if (lc != NULL) {
        lc->wall_base_us = wall_us;
        lc->elapsed_us = 0u;
    }
}

void qs_libc_advance_us(QsLibc *lc, uint64_t us) {
    if (lc != NULL) {
        lc->elapsed_us += us;
    }
}

int qs_libc_init(QsLibc *lc, QsGuestMemory *mem, QsHeap *heap, QsVfs *vfs) {
    int err = 0;
    if (lc == NULL || mem == NULL || heap == NULL || vfs == NULL) {
        return QS_ERR_ARG;
    }
    memset(lc, 0, sizeof *lc);
    lc->mem = mem;
    lc->heap = heap;
    lc->vfs = vfs;
    lc->errno_addr = qs_heap_alloc(heap, 8u, 8u, &err);
    if (lc->errno_addr == 0u) {
        return err != 0 ? err : QS_ERR_NOMEM;
    }
    lc->rand_state = 0x12345678u;
    lc->wall_base_us = 1700000000000000ull; /* 2023-11-14T22:13:20Z */
    return QS_OK;
}

void qs_libc_destroy(QsLibc *lc) {
    uint32_t i;
    if (lc == NULL) {
        return;
    }
    for (i = 0u; i < QS_LIBC_MAX_FILES; i++) {
        free(lc->files[i].data);
    }
    for (i = 0u; i < lc->env_count; i++) {
        free(lc->env[i]);
    }
    if (lc->dirs != NULL) {
        for (i = 0u; i < QS_LIBC_MAX_DIRS; i++) {
            uint32_t k;
            for (k = 0u; k < lc->dirs[i].count; k++) {
                free(lc->dirs[i].names[k]);
            }
            free(lc->dirs[i].names);
            free(lc->dirs[i].types);
        }
        free(lc->dirs);
    }
    memset(lc, 0, sizeof *lc);
}

int qs_libc_register_imports(QsImportBridge *b, QsLibc *lc) {
    struct Entry {
        const char *name;
        QsImportFn fn;
    };
    static const struct Entry table[] = {
        {"_malloc", shim_malloc},
        {"_calloc", shim_calloc},
        {"_realloc", shim_realloc},
        {"_free", shim_free},
        {"_posix_memalign", shim_posix_memalign},
        {"_strlen", shim_strlen},
        {"_strcmp", shim_strcmp},
        {"_strncmp", shim_strncmp},
        {"_memcmp", shim_memcmp},
        {"_strcpy", shim_strcpy},
        {"_strncpy", shim_strncpy},
        {"_strcat", shim_strcat},
        {"_strchr", shim_strchr},
        {"_strstr", shim_strstr},
        {"_strdup", shim_strdup},
        {"_strcasecmp", shim_strcasecmp},
        {"_bzero", shim_bzero},
        {"_atoi", shim_atoi},
        {"_strtol", shim_strtol},
        {"_abs", shim_abs},
        {"_rand", shim_rand},
        {"_srand", shim_srand},
        {"_arc4random", shim_arc4random},
        {"_arc4random_uniform", shim_arc4random_uniform},
        {"_getenv", shim_getenv},
        {"_setenv", shim_setenv},
        {"_unsetenv", shim_unsetenv},
        {"_gettimeofday", shim_gettimeofday},
        {"_clock_gettime", shim_clock_gettime},
        {"_time", shim_time},
        {"_mach_absolute_time", shim_mach_absolute_time},
        {"_mach_timebase_info", shim_mach_timebase_info},
        {"_sleep", shim_sleep},
        {"_usleep", shim_usleep},
        {"_sched_yield", shim_sched_yield},
        {"_getuid", shim_getuid},
        {"_geteuid", shim_getuid},
        {"_isatty", shim_isatty},
        {"_abort", shim_abort},
        {"___error", shim_errno_location},
        {"_strerror", shim_strerror},
        {"_fopen", shim_fopen},
        {"_fclose", shim_fclose},
        {"_fflush", shim_fflush},
        {"_fread", shim_fread},
        {"_fwrite", shim_fwrite},
        {"_fseek", shim_fseek},
        {"_ftell", shim_ftell},
        {"_feof", shim_feof},
        {"_fgets", shim_fgets},
        {"_fputs", shim_fputs},
        {"_open", shim_open},
        {"_close", shim_close},
        {"_read", shim_read},
        {"_write", shim_write},
        {"_lseek", shim_lseek},
        {"_access", shim_access},
        {"_mkdir", shim_mkdir},
        {"_rmdir", shim_unlink},
        {"_unlink", shim_unlink},
        {"_remove", shim_unlink},
        {"_rename", shim_rename},
        {"_getcwd", shim_getcwd},
        {"_chdir", shim_chdir},
        {"_realpath", shim_realpath},
        {"_pthread_key_create", shim_pthread_key_create},
        {"_pthread_getspecific", shim_pthread_getspecific},
        {"_pthread_setspecific", shim_pthread_setspecific},
        {"_pthread_self", shim_self},
        {"_pthread_main_np", shim_one},
        {"_pthread_mutex_init", shim_mutex_init},
        {"_pthread_mutex_destroy", shim_mutex_destroy},
        {"_pthread_mutex_lock", shim_mutex_lock},
        {"_pthread_mutex_unlock", shim_mutex_unlock},
        {"_pthread_mutex_trylock", shim_mutex_trylock},
        {"_pthread_mutexattr_init", shim_mutexattr_init},
        {"_pthread_mutexattr_settype", shim_mutexattr_settype},
        {"_pthread_mutexattr_destroy", shim_mutexattr_destroy},
        {"_pthread_cond_init", shim_cond_init},
        {"_pthread_cond_destroy", shim_zero_ok},
        {"_pthread_cond_signal", shim_cond_signal},
        {"_pthread_cond_broadcast", shim_cond_broadcast},
        {"_pthread_cond_wait", shim_cond_wait},
        {"_pthread_rwlock_init", shim_zero_ok},
        {"_pthread_rwlock_destroy", shim_zero_ok},
        {"_pthread_rwlock_rdlock", shim_zero_ok},
        {"_pthread_rwlock_wrlock", shim_zero_ok},
        {"_pthread_rwlock_unlock", shim_zero_ok},
        {"_signal", shim_zero_ok},
        {"_sigaction", shim_zero_ok},
        {"_sigprocmask", shim_zero_ok},
        {"_raise", shim_zero_ok},
        {"_arc4random_stir", shim_zero_ok},
        {"_openlog", shim_zero_ok},
        {"_syslog", shim_null_zero},
        {"_closefrom", shim_zero_ok},
        {"_sqrtf", shim_sqrtf},
        {"_sqrt", shim_sqrt},
        {"_sinf", shim_sinf},
        {"_cosf", shim_cosf},
        {"_tanf", shim_tanf},
        {"_asinf", shim_asinf},
        {"_acosf", shim_acosf},
        {"_expf", shim_expf},
        {"_logf", shim_logf},
        {"_fabsf", shim_fabsf},
        {"_floorf", shim_floorf},
        {"_ceilf", shim_ceilf},
        {"_fmodf", shim_fmodf},
        {"_atan2f", shim_atan2f},
        {"_powf", shim_powf},
        {"_fopen$DARWIN_EXTSN", shim_fopen}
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
    return qs_libc_register_extra_imports(b, lc);
}
