/* Extended platform import shims (C runtime). Original code; no game data. */
#include "qs_platform_extra.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- small helpers ------------------------------------------------------ */

static int pe_read_cstr(QsGuestMemory *mem, uint32_t addr, char *out,
                        uint32_t cap) {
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
        if (qs_mem_read8(mem, addr + i, &ch) != QS_OK) {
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

static uint32_t pe_stack_word(QsFoundation *f, const QsCpu *cpu, uint32_t i) {
    uint32_t v = 0u;
    (void)qs_mem_read32(f->mem, cpu->r[13] + i * 4u, &v);
    return v;
}

static uint32_t pe_fake_object(QsFoundation *f) {
    int err = 0;
    uint8_t zeros[16];
    uint32_t p;
    if (f == NULL || f->heap == NULL) {
        return 0u;
    }
    p = qs_heap_alloc(f->heap, (uint32_t)sizeof zeros, 4u, &err);
    if (err != 0) {
        return 0u;
    }
    memset(zeros, 0, sizeof zeros);
    (void)qs_mem_write(f->mem, p, zeros, (uint32_t)sizeof zeros);
    return p;
}

/* ---- CoreGraphics geometry --------------------------------------------- */

typedef struct PeTransform {
    float a, b, c, d, tx, ty;
} PeTransform;

static float pe_ubits(uint32_t u) {
    float v;
    memcpy(&v, &u, 4u);
    return v;
}

/* Read a CGAffineTransform passed by value in the AAPCS32 split layout:
 * r1..r3 hold a,b,c and stack[0..2] hold d,tx,ty (clang-verified). */
static PeTransform pe_get_t(QsFoundation *f, const QsCpu *cpu) {
    PeTransform t;
    t.a = pe_ubits(cpu->r[1]);
    t.b = pe_ubits(cpu->r[2]);
    t.c = pe_ubits(cpu->r[3]);
    t.d = pe_ubits(pe_stack_word(f, cpu, 0u));
    t.tx = pe_ubits(pe_stack_word(f, cpu, 1u));
    t.ty = pe_ubits(pe_stack_word(f, cpu, 2u));
    return t;
}

static int pe_put_t(QsFoundation *f, uint32_t dest, PeTransform t) {
    float words[6];
    words[0] = t.a;
    words[1] = t.b;
    words[2] = t.c;
    words[3] = t.d;
    words[4] = t.tx;
    words[5] = t.ty;
    if (dest == 0u) {
        return QS_OK;
    }
    return qs_mem_write(f->mem, dest, (const uint8_t *)words,
                        (uint32_t)sizeof words) == QS_OK
               ? QS_OK
               : QS_ERR_UNMAPPED;
}

static int shim_cg_make_translation(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    PeTransform t;
    (void)mem;
    t.a = 1.0f;
    t.b = 0.0f;
    t.c = 0.0f;
    t.d = 1.0f;
    t.tx = pe_ubits(cpu->r[1]);
    t.ty = pe_ubits(cpu->r[2]);
    return pe_put_t(f, cpu->r[0], t);
}

static int shim_cg_make_rotation(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    float angle = pe_ubits(cpu->r[1]);
    PeTransform t;
    (void)mem;
    t.a = cosf(angle);
    t.b = sinf(angle);
    t.c = -t.b;
    t.d = t.a;
    t.tx = 0.0f;
    t.ty = 0.0f;
    return pe_put_t(f, cpu->r[0], t);
}

static int shim_cg_make_scale(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    PeTransform t;
    (void)mem;
    t.a = pe_ubits(cpu->r[1]);
    t.b = 0.0f;
    t.c = 0.0f;
    t.d = pe_ubits(cpu->r[2]);
    t.tx = 0.0f;
    t.ty = 0.0f;
    return pe_put_t(f, cpu->r[0], t);
}

static int shim_cg_translate(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    PeTransform t = pe_get_t(f, cpu);
    float tx = pe_ubits(pe_stack_word(f, cpu, 3u));
    float ty = pe_ubits(pe_stack_word(f, cpu, 4u));
    PeTransform r = t;
    (void)mem;
    r.tx = t.tx + tx * t.a + ty * t.c;
    r.ty = t.ty + tx * t.b + ty * t.d;
    return pe_put_t(f, cpu->r[0], r);
}

static int shim_cg_scale(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    PeTransform t = pe_get_t(f, cpu);
    float sx = pe_ubits(pe_stack_word(f, cpu, 3u));
    float sy = pe_ubits(pe_stack_word(f, cpu, 4u));
    PeTransform r;
    (void)mem;
    r.a = t.a * sx;
    r.b = t.b * sx;
    r.c = t.c * sy;
    r.d = t.d * sy;
    r.tx = t.tx;
    r.ty = t.ty;
    return pe_put_t(f, cpu->r[0], r);
}

static int shim_cg_rotate(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    PeTransform t = pe_get_t(f, cpu);
    float angle = pe_ubits(pe_stack_word(f, cpu, 3u));
    float cs = cosf(angle), sn = sinf(angle);
    PeTransform r;
    (void)mem;
    r.a = t.a * cs - t.b * sn;
    r.b = t.a * sn + t.b * cs;
    r.c = t.c * cs - t.d * sn;
    r.d = t.c * sn + t.d * cs;
    r.tx = t.tx;
    r.ty = t.ty;
    return pe_put_t(f, cpu->r[0], r);
}

static int shim_cg_concat(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    PeTransform t1 = pe_get_t(f, cpu);
    PeTransform t2;
    PeTransform r;
    (void)mem;
    t2.a = pe_ubits(pe_stack_word(f, cpu, 3u));
    t2.b = pe_ubits(pe_stack_word(f, cpu, 4u));
    t2.c = pe_ubits(pe_stack_word(f, cpu, 5u));
    t2.d = pe_ubits(pe_stack_word(f, cpu, 6u));
    t2.tx = pe_ubits(pe_stack_word(f, cpu, 7u));
    t2.ty = pe_ubits(pe_stack_word(f, cpu, 8u));
    r.a = t1.a * t2.a + t1.c * t2.b;
    r.b = t1.b * t2.a + t1.d * t2.b;
    r.c = t1.a * t2.c + t1.c * t2.d;
    r.d = t1.b * t2.c + t1.d * t2.d;
    r.tx = t1.tx * t2.a + t1.ty * t2.c + t2.tx;
    r.ty = t1.tx * t2.b + t1.ty * t2.d + t2.ty;
    return pe_put_t(f, cpu->r[0], r);
}

/* ---- generic stubs ------------------------------------------------------ */

static int pe_ret0(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int pe_noop(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)cpu;
    (void)mem;
    return QS_OK;
}

static int pe_ret_m1(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    cpu->r[0] = 0xFFFFFFFFu;
    return QS_OK;
}

static int pe_fake_ctx(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    cpu->r[0] = pe_fake_object((QsFoundation *)u);
    return QS_OK;
}

/* ---- libc / Darwin / Mach extras --------------------------------------- */

static int shim_puts(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    char buf[512];
    (void)mem;
    if (pe_read_cstr(lc->mem, cpu->r[0], buf, sizeof buf) == QS_OK) {
        lc->stdout_bytes += (uint32_t)strlen(buf);
    }
    cpu->r[0] = 1u;
    return QS_OK;
}

static int shim_pread(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t handle = cpu->r[0], dst = cpu->r[1], count = cpu->r[2];
    uint32_t off = cpu->r[3], i;
    (void)mem;
    for (i = 0u; i < QS_LIBC_MAX_FILES; i++) {
        QsLibcFile *f = &lc->files[i];
        uint32_t avail, n;
        if (!f->used || f->handle != handle) {
            continue;
        }
        if (off >= f->size) {
            cpu->r[0] = 0u;
            return QS_OK;
        }
        avail = f->size - off;
        n = count < avail ? count : avail;
        if (n != 0u &&
            qs_mem_write(lc->mem, dst, f->data + off, n) != QS_OK) {
            return QS_ERR_UNMAPPED;
        }
        cpu->r[0] = n;
        return QS_OK;
    }
    cpu->r[0] = 0xFFFFFFFFu;
    return QS_OK;
}

static int shim_random(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsLibc *lc = (QsLibc *)u;
    uint32_t s = lc->rand_state;
    (void)mem;
    s = s * 1103515245u + 12345u;
    lc->rand_state = s;
    cpu->r[0] = (s >> 16) & 0x7FFFu;
    return QS_OK;
}

static int shim_kqueue(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    /* Virtual kqueue descriptor: the guest's Boost.Asio kqueue_reactor
     * treats kqueue() failure as fatal (terminate path), and the host does
     * not use kernel event queues.  Return a non-negative synthetic fd;
     * _kevent is a no-event success shim. */
    (void)u;
    (void)cpu;
    (void)mem;
    cpu->r[0] = 0x2000u;
    return QS_OK;
}

static int shim_kevent(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    static unsigned long kv_calls;
    static unsigned long kv_changes;
    static unsigned long kv_logs;
    static int kv_diag = -1;
    uint32_t kq = cpu->r[0];
    uint32_t ch = cpu->r[1];
    int32_t nch = (int32_t)cpu->r[2];
    uint32_t ev = cpu->r[3];
    uint32_t nev = 0u, tmo = 0u, w0 = 0u, w1 = 0u, w2 = 0u, w3 = 0u, w4 = 0u;
    int logit = 0;
    (void)u;
    kv_calls++;
    if (kv_diag < 0) {
        kv_diag = getenv("QS_KEVENT_DIAG") != NULL ? 1 : 0;
    }
    (void)qs_mem_read32(mem, cpu->r[13] + 0u, &nev);
    (void)qs_mem_read32(mem, cpu->r[13] + 4u, &tmo);
    if (kv_diag && nch > 0) {
        kv_changes += (unsigned long)nch;
        logit = kv_logs < 64ul;
    } else if (kv_diag && kv_logs < 8ul) {
        logit = 1;
    }
    if (kv_diag && logit) {
        kv_logs++;
        fprintf(stderr,
                "QS_KEVENT n=%lu kq=%08x ch=%08x nch=%d ev=%08x nev=%u tmo=%08x calls=%lu changes=%lu\n",
                kv_logs, (unsigned)kq, (unsigned)ch, (int)nch,
                (unsigned)ev, (unsigned)nev, (unsigned)tmo,
                kv_calls, kv_changes);
        if (nch > 0 && ch >= 0x1000u && nch <= 4) {
            int ci;
            for (ci = 0; ci < nch; ci++) {
                (void)qs_mem_read32(mem, ch + (uint32_t)ci * 20u + 0u, &w0);
                (void)qs_mem_read32(mem, ch + (uint32_t)ci * 20u + 4u, &w1);
                (void)qs_mem_read32(mem, ch + (uint32_t)ci * 20u + 8u, &w2);
                (void)qs_mem_read32(mem, ch + (uint32_t)ci * 20u + 12u, &w3);
                (void)qs_mem_read32(mem, ch + (uint32_t)ci * 20u + 16u, &w4);
                fprintf(stderr,
                        "QS_KCHG i=%d ident=%08x filt_flags=%08x fflags=%08x data=%08x udata=%08x\n",
                        ci, (unsigned)w0, (unsigned)w1, (unsigned)w2,
                        (unsigned)w3, (unsigned)w4);
            }
        }
        fflush(stderr);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_pipe(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t fds[2];
    (void)u;
    fds[0] = 0x1000u;
    fds[1] = 0x1001u;
    if (cpu->r[0] != 0u) {
        if (qs_mem_write(mem, cpu->r[0], (const uint8_t *)fds, 8u) != QS_OK) {
            return QS_ERR_UNMAPPED;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_inet_pton(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    char src[64];
    uint8_t out[4];
    unsigned a, b, c, d;
    (void)u;
    if (cpu->r[1] == 0u ||
        pe_read_cstr(mem, cpu->r[1], src, sizeof src) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (sscanf(src, "%u.%u.%u.%u", &a, &b, &c, &d) == 4 && a < 256u &&
        b < 256u && c < 256u && d < 256u) {
        out[0] = (uint8_t)a;
        out[1] = (uint8_t)b;
        out[2] = (uint8_t)c;
        out[3] = (uint8_t)d;
        if (cpu->r[2] != 0u &&
            qs_mem_write(mem, cpu->r[2], out, 4u) != QS_OK) {
            return QS_ERR_UNMAPPED;
        }
        cpu->r[0] = 1u;
        return QS_OK;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_inet_ntop(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    uint8_t in[4];
    char out[32];
    uint32_t size = cpu->r[3];
    (void)u;
    if (cpu->r[1] == 0u || cpu->r[2] == 0u || size < 8u ||
        qs_mem_read(mem, cpu->r[1], in, 4u) != QS_OK) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    snprintf(out, sizeof out, "%u.%u.%u.%u", (unsigned)in[0], (unsigned)in[1],
             (unsigned)in[2], (unsigned)in[3]);
    if (qs_mem_write(mem, cpu->r[2], (const uint8_t *)out,
                     (uint32_t)strlen(out) + 1u) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    cpu->r[0] = cpu->r[2];
    return QS_OK;
}

static int shim_host_page_size(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t page = 4096u;
    (void)u;
    if (cpu->r[1] != 0u &&
        qs_mem_write(mem, cpu->r[1], (const uint8_t *)&page, 4u) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_times(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t zeros[4];
    (void)u;
    memset(zeros, 0, sizeof zeros);
    if (cpu->r[0] != 0u &&
        qs_mem_write(mem, cpu->r[0], (const uint8_t *)zeros, 16u) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_protocol_conforms(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    cpu->r[0] = cpu->r[0] == cpu->r[1] ? 1u : 0u;
    return QS_OK;
}

static int shim_protocol_copy_list(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t zero = 0u;
    (void)u;
    if (cpu->r[1] != 0u &&
        qs_mem_write(mem, cpu->r[1], (const uint8_t *)&zero, 4u) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_binder_unimplemented(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)cpu;
    (void)mem;
    return QS_ERR_UNSUPPORTED;
}

static int shim_uttype_create(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    char tag[128];
    (void)mem;
    tag[0] = '\0';
    if (cpu->r[1] != 0u) {
        (void)qs_foundation_read_string(f, cpu->r[1], tag, sizeof tag);
    }
    if (tag[0] == '\0') {
        snprintf(tag, sizeof tag, "public.data");
    }
    cpu->r[0] = qs_foundation_make_nsstring(f, tag);
    return QS_OK;
}

static int shim_uttype_copy_tag(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    char tag[128];
    (void)mem;
    tag[0] = '\0';
    if (cpu->r[1] != 0u) {
        (void)qs_foundation_read_string(f, cpu->r[1], tag, sizeof tag);
    }
    if (tag[0] == '\0') {
        snprintf(tag, sizeof tag, "public.data");
    }
    cpu->r[0] = qs_foundation_make_nsstring(f, tag);
    return QS_OK;
}

static int shim_protocol_copy_method_desc(void *u, QsCpu *cpu,
                                          QsGuestMemory *mem) {
    uint32_t zero = 0u;
    uint32_t count_ptr = cpu->r[2];
    (void)u;
    if (count_ptr != 0u &&
        qs_mem_write(mem, count_ptr, (const uint8_t *)&zero, 4u) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_cc_unimpl(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)mem;
    cpu->r[0] = 0xFFFFEF34u; /* kCCUnimplemented */
    return QS_OK;
}

static int shim_cc_md5(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    uint8_t digest[16];
    (void)u;
    memset(digest, 0, sizeof digest);
    if (cpu->r[2] != 0u &&
        qs_mem_write(mem, cpu->r[2], digest, 16u) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

/* ---- selectors ---------------------------------------------------------- */

static int shim_nsselector_from_string(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    char buf[QS_OBJC_MAX_SELECTOR + 4];
    int err = 0;
    uint32_t p, len;
    (void)mem;
    if (qs_foundation_read_string(f, cpu->r[0], buf, sizeof buf) != QS_OK) {
        buf[0] = '\0';
    }
    len = (uint32_t)strlen(buf);
    p = qs_heap_alloc(f->heap, len + 1u, 4u, &err);
    if (err != 0) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    if (qs_mem_write(f->mem, p, (const uint8_t *)buf, len + 1u) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    cpu->r[0] = p;
    return QS_OK;
}

static int shim_nsstring_from_selector(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    char buf[QS_OBJC_MAX_SELECTOR + 4];
    (void)mem;
    if (pe_read_cstr(f->mem, cpu->r[0], buf, sizeof buf) != QS_OK) {
        buf[0] = '\0';
    }
    cpu->r[0] = qs_foundation_make_nsstring(f, buf);
    return QS_OK;
}

/* ---- CFString / CFURL / CFNetwork / CFStream --------------------------- */

static int shim_cf_make_collectable(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    (void)u;
    (void)cpu;
    (void)mem;
    return QS_OK; /* return value unchanged in r0 */
}

static int shim_cf_string_append_chars(void *u, QsCpu *cpu,
                                       QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    QsHostObject *h = qs_foundation_ensure_host(f, cpu->r[0], "NSMutableString");
    uint32_t chars = cpu->r[1], count = cpu->r[2], i;
    (void)mem;
    if (h == NULL) {
        return QS_OK;
    }
    for (i = 0u; i < count && i < 65536u; i++) {
        uint32_t lo = 0u, hi = 0u, cp;
        uint8_t enc[3];
        uint32_t n = 0u, need;
        if (qs_mem_read8(f->mem, chars + i * 2u, &lo) != QS_OK ||
            qs_mem_read8(f->mem, chars + i * 2u + 1u, &hi) != QS_OK) {
            break;
        }
        cp = lo | (hi << 8);
        if (cp < 0x80u) {
            enc[0] = (uint8_t)cp;
            n = 1u;
        } else if (cp < 0x800u) {
            enc[0] = (uint8_t)(0xC0u | (cp >> 6));
            enc[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
            n = 2u;
        } else {
            enc[0] = (uint8_t)(0xE0u | (cp >> 12));
            enc[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
            enc[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
            n = 3u;
        }
        if (h->len + n + 1u > h->cap) {
            uint32_t ncap = h->cap == 0u ? 32u : h->cap * 2u;
            uint8_t *nb;
            while (ncap < h->len + n + 1u) {
                ncap *= 2u;
            }
            nb = (uint8_t *)realloc(h->bytes, (size_t)ncap);
            if (nb == NULL) {
                return QS_ERR_NOMEM;
            }
            h->bytes = nb;
            h->cap = ncap;
        }
        need = n;
        memcpy(h->bytes + h->len, enc, need);
        h->len += n;
        h->bytes[h->len] = 0u;
    }
    return QS_OK;
}

static int pe_hexval(char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

static int shim_cf_url_percent_escape(void *u, QsCpu *cpu, QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    char src[1024], leave[256], out[4096];
    uint32_t n = 0u, i;
    (void)mem;
    if (qs_foundation_read_string(f, cpu->r[1], src, sizeof src) != QS_OK) {
        src[0] = '\0';
    }
    if (cpu->r[2] != 0u) {
        (void)qs_foundation_read_string(f, cpu->r[2], leave, sizeof leave);
    } else {
        leave[0] = '\0';
    }
    for (i = 0u; src[i] != '\0' && n + 4u < (uint32_t)sizeof out; i++) {
        unsigned char ch = (unsigned char)src[i];
        if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~' ||
            strchr(leave, (int)ch) != NULL) {
            out[n++] = (char)ch;
        } else {
            n += (uint32_t)snprintf(out + n, sizeof out - n, "%%%02X", ch);
        }
    }
    out[n] = '\0';
    cpu->r[0] = qs_foundation_make_nsstring(f, out);
    return QS_OK;
}

static int shim_cf_url_percent_unescape(void *u, QsCpu *cpu,
                                        QsGuestMemory *mem) {
    QsFoundation *f = (QsFoundation *)u;
    char src[1024], out[1024];
    uint32_t n = 0u, i;
    (void)mem;
    if (qs_foundation_read_string(f, cpu->r[1], src, sizeof src) != QS_OK) {
        src[0] = '\0';
    }
    for (i = 0u; src[i] != '\0' && n + 2u < (uint32_t)sizeof out; i++) {
        if (src[i] == '%' && src[i + 1u] != '\0' && src[i + 2u] != '\0') {
            int h = pe_hexval(src[i + 1u]), l = pe_hexval(src[i + 2u]);
            if (h >= 0 && l >= 0) {
                out[n++] = (char)((h << 4) | l);
                i += 2u;
                continue;
            }
        }
        out[n++] = src[i];
    }
    out[n] = '\0';
    cpu->r[0] = qs_foundation_make_nsstring(f, out);
    return QS_OK;
}

/* ---- public API --------------------------------------------------------- */

int qs_platform_register_extra(QsImportBridge *b, QsFoundation *f, QsLibc *lc) {
    struct Entry {
        const char *name;
        QsImportFn fn;
        void *user;
    };
    static const struct Entry table[] = {
        /* libc / Darwin / Mach extras */
        {"_puts", shim_puts, NULL},
        {"_pread", shim_pread, NULL},
        {"_random", shim_random, NULL},
        {"_pipe", shim_pipe, NULL},
        {"_system", pe_ret_m1, NULL},
        {"_kqueue", shim_kqueue, NULL},
        {"_kevent", shim_kevent, NULL},
        {"_alarm", pe_ret0, NULL},
        {"_dladdr", pe_ret0, NULL},
        {"_strptime", pe_ret0, NULL},
        {"_getservbyname", pe_ret0, NULL},
        {"_freehostent", pe_noop, NULL},
        {"_getsockname", pe_ret_m1, NULL},
        {"_getpeername", pe_ret_m1, NULL},
        {"_shutdown", pe_ret0, NULL},
        {"_inet_pton", shim_inet_pton, NULL},
        {"_inet_ntop", shim_inet_ntop, NULL},
        {"_tcgetattr", pe_ret0, NULL},
        {"_tcsetattr", pe_ret0, NULL},
        {"_getpwuid", pe_ret0, NULL},
        {"_host_page_size", shim_host_page_size, NULL},
        {"_host_statistics", pe_ret_m1, NULL},
        {"_munmap", pe_ret0, NULL},
        {"_setvbuf", pe_ret0, NULL},
        {"_task_info", pe_ret_m1, NULL},
        {"_thread_info", pe_ret0, NULL},
        {"_thread_policy_set", pe_ret0, NULL},
        {"_thread_policy_get", pe_ret0, NULL},
        {"_times", shim_times, NULL},
        {"_thread_resume", pe_ret0, NULL},
        {"_thread_suspend", pe_ret0, NULL},
        {"_freeaddrinfo", pe_noop, NULL},
        {"_getipnodebyname", pe_ret0, NULL},
        {"_protocol_conformsToProtocol", shim_protocol_conforms, NULL},
        {"_protocol_copyMethodDescriptionList", shim_protocol_copy_method_desc,
         NULL},
        {"_UTTypeCreatePreferredIdentifierForTag", shim_uttype_create, NULL},
        {"_UTTypeCopyPreferredTagWithClass", shim_uttype_copy_tag, NULL},
        {"___gxx_personality_sj0", pe_ret0, NULL},
        {"___objc_personality_v0", pe_ret0, NULL},
        {"_protocol_copyProtocolList", shim_protocol_copy_list, NULL},
        {"dyld_stub_binder", shim_binder_unimplemented, NULL},
        {"_CC_MD5", shim_cc_md5, NULL},
        {"_CCCrypt", shim_cc_unimpl, NULL},
        {"_CCHmac", shim_cc_unimpl, NULL},
        /* CoreGraphics geometry and context stubs */
        {"_CGAffineTransformMakeTranslation", shim_cg_make_translation, NULL},
        {"_CGAffineTransformMakeRotation", shim_cg_make_rotation, NULL},
        {"_CGAffineTransformMakeScale", shim_cg_make_scale, NULL},
        {"_CGAffineTransformTranslate", shim_cg_translate, NULL},
        {"_CGAffineTransformScale", shim_cg_scale, NULL},
        {"_CGAffineTransformRotate", shim_cg_rotate, NULL},
        {"_CGAffineTransformConcat", shim_cg_concat, NULL},
        {"_CGContextAddArcToPoint", pe_noop, NULL},
        {"_CGContextStrokeLineSegments", pe_noop, NULL},
        {"_CGContextRestoreGState", pe_noop, NULL},
        {"_CGContextSaveGState", pe_noop, NULL},
        {"_CGContextAddArc", pe_noop, NULL},
        {"_CGContextClosePath", pe_noop, NULL},
        {"_CGContextFillPath", pe_noop, NULL},
        {"_CGContextMoveToPoint", pe_noop, NULL},
        {"_CGContextTranslateCTM", pe_noop, NULL},
        {"_CGContextBeginPath", pe_noop, NULL},
        {"_CGContextScaleCTM", pe_noop, NULL},
        {"_CGContextSetFillColor", pe_noop, NULL},
        {"_CGContextSetLineWidth", pe_noop, NULL},
        {"_CGContextAddLineToPoint", pe_noop, NULL},
        {"_CGContextAddRect", pe_noop, NULL},
        {"_CGContextFillRect", pe_noop, NULL},
        {"_CGContextSetRGBFillColor", pe_noop, NULL},
        {"_CGContextSetStrokeColor", pe_noop, NULL},
        {"_CGContextSetStrokeColorSpace", pe_noop, NULL},
        {"_CGContextDrawImage", pe_noop, NULL},
        {"_CGContextDrawRadialGradient", pe_noop, NULL},
        {"_CGContextFillEllipseInRect", pe_noop, NULL},
        {"_CGContextRotateCTM", pe_noop, NULL},
        {"_CGContextSetGrayFillColor", pe_noop, NULL},
        {"_CGContextSetRGBStrokeColor", pe_noop, NULL},
        {"_CGContextStrokeEllipseInRect", pe_noop, NULL},
        {"_CGColorSpaceCreateDeviceRGB", pe_fake_ctx, NULL},
        {"_CGColorSpaceRelease", pe_noop, NULL},
        {"_CGContextRelease", pe_noop, NULL},
        {"_CGBitmapContextCreate", pe_fake_ctx, NULL},
        {"_CGBitmapContextCreateImage", pe_ret0, NULL},
        {"_CGColorGetComponents", pe_ret0, NULL},
        {"_CGGradientCreateWithColorComponents", pe_fake_ctx, NULL},
        {"_CGGradientRelease", pe_noop, NULL},
        {"_CGImageGetBytesPerRow", pe_ret0, NULL},
        {"_CGImageGetHeight", pe_ret0, NULL},
        {"_CGImageRelease", pe_noop, NULL},
        {"_UIGraphicsGetCurrentContext", pe_fake_ctx, NULL},
        {"_UIGraphicsBeginImageContext", pe_noop, NULL},
        {"_UIGraphicsEndImageContext", pe_noop, NULL},
        {"_UIGraphicsGetImageFromCurrentImageContext", pe_ret0, NULL},
        {"_UIImagePNGRepresentation", pe_ret0, NULL},
        {"_UIImageJPEGRepresentation", pe_ret0, NULL},
        /* Foundation / CoreFoundation / CoreNetwork */
        {"_NSSelectorFromString", shim_nsselector_from_string, NULL},
        {"_NSStringFromSelector", shim_nsstring_from_selector, NULL},
        {"_CFMakeCollectable", shim_cf_make_collectable, NULL},
        {"_CFStringAppendCharacters", shim_cf_string_append_chars, NULL},
        {"_CFURLCreateStringByAddingPercentEscapes", shim_cf_url_percent_escape,
         NULL},
        {"_CFURLCreateStringByReplacingPercentEscapesUsingEncoding",
         shim_cf_url_percent_unescape, NULL},
        {"_CFReadStreamCopyProperty", pe_ret0, NULL},
        {"_CFReadStreamSetProperty", pe_ret0, NULL},
        {"_CFReadStreamSetClient", pe_ret0, NULL},
        {"_CFReadStreamCopyError", pe_ret0, NULL},
        {"_CFReadStreamHasBytesAvailable", pe_ret0, NULL},
        {"_CFReadStreamOpen", pe_ret0, NULL},
        {"_CFReadStreamCreateForHTTPRequest", pe_ret0, NULL},
        {"_CFReadStreamCreateForStreamedHTTPRequest", pe_ret0, NULL},
        {"_CFHTTPAuthenticationRequiresAccountDomain", pe_ret0, NULL},
        {"_CFHTTPMessageApplyCredentialDictionary", pe_ret0, NULL},
        {"_CFHTTPAuthenticationCopyMethod", pe_ret0, NULL},
        {"_CFHTTPAuthenticationCopyRealm", pe_ret0, NULL},
        {"_CFHTTPAuthenticationCreateFromResponse", pe_ret0, NULL},
        {"_CFHTTPAuthenticationIsValid", pe_ret0, NULL},
        {"_CFHTTPAuthenticationRequiresUserNameAndPassword", pe_ret0, NULL},
        {"_CFHTTPMessageSetHeaderFieldValue", pe_noop, NULL},
        {"_CFHTTPMessageCopyAllHeaderFields", pe_ret0, NULL},
        {"_CFHTTPMessageCopyResponseStatusLine", pe_ret0, NULL},
        {"_CFHTTPMessageCopyVersion", pe_ret0, NULL},
        {"_CFHTTPMessageGetResponseStatusCode", pe_ret0, NULL},
        {"_CFHTTPMessageIsHeaderComplete", pe_ret0, NULL}
    };
    size_t i;
    if (b == NULL || f == NULL || lc == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < sizeof table / sizeof table[0]; i++) {
        void *user = NULL;
        int st;
        if (table[i].fn == NULL) {
            continue; /* handled in qs_libc_extra.c via alias */
        }
        if (table[i].name[0] == '_' &&
            (strncmp(table[i].name, "_CG", 3) == 0 ||
             strncmp(table[i].name, "_UIImage", 7) == 0 ||
             strncmp(table[i].name, "_CFString", 9) == 0 ||
             strncmp(table[i].name, "_CFURL", 6) == 0 ||
             strncmp(table[i].name, "_NSSelector", 11) == 0 ||
             strncmp(table[i].name, "_NSStringFrom", 13) == 0 ||
             strncmp(table[i].name, "_UTType", 7) == 0)) {
            user = f;
        } else if (strncmp(table[i].name, "_CF", 3) == 0) {
            user = f; /* CFMakeCollectable / CFStream / CFHTTP: f unused */
        } else {
            user = lc;
        }
        st = qs_import_register(b, table[i].name, table[i].fn, user);
        if (st != QS_OK) {
            return st;
        }
    }
    return QS_OK;
}
