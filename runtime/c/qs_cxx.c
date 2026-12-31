/* Quarkstar guest libstdc++ C++ import shim implementation. */
#include "qs_cxx.h"
#include "qs_exec.h"
#include "qs_sjlj.h"
#include "qs_threads.h"
#include "qs_vfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CXX_REP_HEADER QS_CXX_STRING_REP_HEADER
#define CXX_NPOS QS_CXX_NPOS
#define CXX_MAX QS_CXX_STRING_MAX

/* ---- guest memory helpers ---------------------------------------------- */

static int cxx_rd32(QsCxx *cx, uint32_t addr, uint32_t *out) {
    int st = qs_mem_read32(cx->mem, addr, out);
    if (st != QS_OK) {
        snprintf(cx->error, sizeof cx->error, "cxx read fault at 0x%08x",
                 (unsigned)addr);
    }
    return st;
}

static int cxx_wr32(QsCxx *cx, uint32_t addr, uint32_t value) {
    int st = qs_mem_write32(cx->mem, addr, value);
    if (st != QS_OK) {
        snprintf(cx->error, sizeof cx->error, "cxx write fault at 0x%08x",
                 (unsigned)addr);
    }
    return st;
}

static int cxx_wr8(QsCxx *cx, uint32_t addr, uint32_t value) {
    int st = qs_mem_write8(cx->mem, addr, value & 0xFFu);
    if (st != QS_OK) {
        snprintf(cx->error, sizeof cx->error, "cxx write fault at 0x%08x",
                 (unsigned)addr);
    }
    return st;
}

static int buf_new(uint32_t len, uint8_t **out) {
    *out = NULL;
    if (len == 0u) {
        return QS_OK;
    }
    if (len > CXX_MAX) {
        return QS_ERR_RANGE;
    }
    *out = (uint8_t *)malloc((size_t)len);
    return *out != NULL ? QS_OK : QS_ERR_NOMEM;
}

/* Read n guest bytes into a host buffer; NULL/0 length gives no buffer. */
static int guest_bytes(QsCxx *cx, uint32_t ptr, uint32_t n, uint8_t **out) {
    uint8_t *p;
    int st;
    *out = NULL;
    if (n == 0u || ptr == 0u) {
        return QS_OK;
    }
    if (n > CXX_MAX) {
        snprintf(cx->error, sizeof cx->error, "guest byte count %u too large",
                 (unsigned)n);
        return QS_ERR_RANGE;
    }
    p = (uint8_t *)malloc((size_t)n);
    if (p == NULL) {
        return QS_ERR_NOMEM;
    }
    st = qs_mem_read(cx->mem, ptr, p, n);
    if (st != QS_OK) {
        snprintf(cx->error, sizeof cx->error, "cxx read fault at 0x%08x",
                 (unsigned)ptr);
        free(p);
        return st;
    }
    *out = p;
    return QS_OK;
}

/* Read a NUL-terminated guest string (excludes the NUL). */
static int guest_cstr(QsCxx *cx, uint32_t ptr, uint8_t **out,
                      uint32_t *len_out) {
    uint32_t n = 0;
    uint8_t *p;
    int st;
    *out = NULL;
    *len_out = 0u;
    if (ptr == 0u) {
        return QS_OK;
    }
    for (;;) {
        uint32_t ch = 0;
        if (n >= CXX_MAX) {
            snprintf(cx->error, sizeof cx->error,
                     "guest string exceeds maximum length");
            return QS_ERR_RANGE;
        }
        st = qs_mem_read8(cx->mem, ptr + n, &ch);
        if (st != QS_OK) {
            snprintf(cx->error, sizeof cx->error,
                     "cxx read fault at 0x%08x", (unsigned)(ptr + n));
            return st;
        }
        if (ch == 0u) {
            break;
        }
        n++;
    }
    if (n == 0u) {
        return QS_OK;
    }
    p = (uint8_t *)malloc((size_t)n);
    if (p == NULL) {
        return QS_ERR_NOMEM;
    }
    st = qs_mem_read(cx->mem, ptr, p, n);
    if (st != QS_OK) {
        free(p);
        return st;
    }
    *out = p;
    *len_out = n;
    return QS_OK;
}

/* ---- COW std::string helpers ------------------------------------------- */

typedef struct CxxStr {
    uint32_t obj;
    uint32_t data;
    uint32_t len;
    uint32_t cap;
    uint32_t ref;
} CxxStr;

static int str_info(QsCxx *cx, uint32_t obj, CxxStr *s) {
    int st;
    memset(s, 0, sizeof *s);
    s->obj = obj;
    if (obj == 0u) {
        return QS_OK;
    }
    st = cxx_rd32(cx, obj, &s->data);
    if (st != QS_OK || s->data == 0u) {
        return st;
    }
    if (s->data < CXX_REP_HEADER) {
        snprintf(cx->error, sizeof cx->error, "invalid string rep data 0x%08x",
                 (unsigned)s->data);
        return QS_ERR_RANGE;
    }
    st = cxx_rd32(cx, s->data - 12u, &s->len);
    if (st == QS_OK) {
        st = cxx_rd32(cx, s->data - 8u, &s->cap);
    }
    if (st == QS_OK) {
        st = cxx_rd32(cx, s->data - 4u, &s->ref);
    }
    if (st != QS_OK) {
        return st;
    }
    if (s->len > CXX_MAX) {
        snprintf(cx->error, sizeof cx->error,
                 "implausible guest std::string length %u", (unsigned)s->len);
        return QS_ERR_RANGE;
    }
    return QS_OK;
}

static int str_payload(QsCxx *cx, const CxxStr *s, uint8_t **buf_out,
                       uint32_t *len_out) {
    uint8_t *p;
    int st;
    *buf_out = NULL;
    *len_out = 0u;
    if (s->data == 0u || s->len == 0u) {
        return QS_OK;
    }
    p = (uint8_t *)malloc((size_t)s->len);
    if (p == NULL) {
        return QS_ERR_NOMEM;
    }
    st = qs_mem_read(cx->mem, s->data, p, s->len);
    if (st != QS_OK) {
        snprintf(cx->error, sizeof cx->error, "cxx read fault at 0x%08x",
                 (unsigned)s->data);
        free(p);
        return st;
    }
    *buf_out = p;
    *len_out = s->len;
    return QS_OK;
}

static int str_alloc(QsCxx *cx, uint32_t len, uint32_t cap,
                     uint32_t *data_out) {
    uint32_t base;
    uint32_t size;
    int err = 0;
    int st = QS_OK;
    if (len > CXX_MAX) {
        return QS_ERR_RANGE;
    }
    if (cap < len) {
        cap = len;
    }
    if (cap > CXX_MAX) {
        snprintf(cx->error, sizeof cx->error, "string capacity %u too large",
                 (unsigned)cap);
        return QS_ERR_RANGE;
    }
    if (cx->heap == NULL) {
        return QS_ERR_ARG;
    }
    size = CXX_REP_HEADER + cap + 1u;
    base = qs_heap_alloc(cx->heap, size, 8u, &err);
    if (base == 0u) {
        return err != 0 ? err : QS_ERR_NOMEM;
    }
    st = cxx_wr32(cx, base, len);
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 4u, cap);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 8u, 0u);
    }
    if (st == QS_OK) {
        st = cxx_wr8(cx, base + CXX_REP_HEADER + len, 0u);
    }
    if (st != QS_OK) {
        (void)qs_heap_free(cx->heap, base);
        return st;
    }
    *data_out = base + CXX_REP_HEADER;
    return QS_OK;
}

static int str_write_payload(QsCxx *cx, uint32_t data, const uint8_t *buf,
                             uint32_t len) {
    int st;
    if (len == 0u || buf == NULL) {
        return QS_OK;
    }
    st = qs_mem_write(cx->mem, data, buf, len);
    if (st != QS_OK) {
        snprintf(cx->error, sizeof cx->error, "cxx write fault at 0x%08x",
                 (unsigned)data);
    }
    return st;
}

static int str_dispose(QsCxx *cx, uint32_t data) {
    uint32_t ref = 0;
    if (data == 0u || cx->heap == NULL || data < CXX_REP_HEADER) {
        return QS_OK;
    }
    if (qs_mem_read32(cx->mem, data - 4u, &ref) != QS_OK) {
        return QS_OK;
    }
    if (ref == CXX_NPOS) {
        return QS_OK;
    }
    if (ref == 0u) {
        (void)qs_heap_free(cx->heap, data - CXX_REP_HEADER);
    } else if (ref < CXX_MAX) {
        (void)qs_mem_write32(cx->mem, data - 4u, ref - 1u);
    }
    return QS_OK;
}

static void str_inc_ref(QsCxx *cx, uint32_t data) {
    uint32_t ref = 0;
    if (data == 0u || qs_mem_read32(cx->mem, data - 4u, &ref) != QS_OK) {
        return;
    }
    if (ref != CXX_NPOS && ref < CXX_MAX) {
        (void)qs_mem_write32(cx->mem, data - 4u, ref + 1u);
    }
}

static int str_set(QsCxx *cx, uint32_t obj, const uint8_t *buf, uint32_t len,
                   uint32_t cap, int dispose) {
    uint32_t old_data = 0u;
    uint32_t new_data = 0u;
    int st;
    if (obj == 0u) {
        return QS_ERR_ARG;
    }
    if (dispose && cxx_rd32(cx, obj, &old_data) != QS_OK) {
        old_data = 0u;
    }
    st = str_alloc(cx, len, cap, &new_data);
    if (st != QS_OK) {
        return st;
    }
    st = str_write_payload(cx, new_data, buf, len);
    if (st != QS_OK) {
        (void)qs_heap_free(cx->heap, new_data - CXX_REP_HEADER);
        return st;
    }
    st = cxx_wr32(cx, obj, new_data);
    if (st != QS_OK) {
        return st;
    }
    if (dispose && old_data != 0u) {
        return str_dispose(cx, old_data);
    }
    return QS_OK;
}

static int str_grab(QsCxx *cx, uint32_t this_obj, uint32_t other_obj) {
    uint32_t data = 0u, len = 0u, cap = 0u, ref = 0u;
    int st;
    if (this_obj == 0u || other_obj == 0u) {
        return QS_ERR_ARG;
    }
    st = cxx_rd32(cx, other_obj, &data);
    if (st != QS_OK) {
        return st;
    }
    if (data == 0u) {
        return cxx_wr32(cx, this_obj, 0u);
    }
    if (data < CXX_REP_HEADER) {
        return QS_ERR_RANGE;
    }
    st = cxx_rd32(cx, data - 12u, &len);
    if (st == QS_OK) {
        st = cxx_rd32(cx, data - 8u, &cap);
    }
    if (st == QS_OK) {
        st = cxx_rd32(cx, data - 4u, &ref);
    }
    if (st != QS_OK) {
        return st;
    }
    if (len > CXX_MAX) {
        snprintf(cx->error, sizeof cx->error,
                 "implausible guest std::string length %u", (unsigned)len);
        return QS_ERR_RANGE;
    }
    if ((ref & 0x80000000u) != 0u) {
        uint8_t *payload = NULL;
        uint32_t new_data = 0u;
        if (len != 0u) {
            payload = (uint8_t *)malloc((size_t)len);
            if (payload == NULL) {
                return QS_ERR_NOMEM;
            }
            st = qs_mem_read(cx->mem, data, payload, len);
            if (st != QS_OK) {
                free(payload);
                return st;
            }
        }
        if (cap < len || cap > CXX_MAX) {
            cap = len;
        }
        st = str_alloc(cx, len, cap, &new_data);
        if (st == QS_OK) {
            st = str_write_payload(cx, new_data, payload, len);
        }
        free(payload);
        if (st != QS_OK) {
            return st;
        }
        return cxx_wr32(cx, this_obj, new_data);
    }
    str_inc_ref(cx, data);
    return cxx_wr32(cx, this_obj, data);
}

static int str_append_buf(QsCxx *cx, uint32_t obj, const uint8_t *extra,
                          uint32_t elen) {
    CxxStr s;
    uint8_t *old = NULL;
    uint8_t *nbuf = NULL;
    uint32_t oldlen = 0u, newlen, newcap;
    int st;
    if (elen > CXX_MAX) {
        return QS_ERR_RANGE;
    }
    st = str_info(cx, obj, &s);
    if (st != QS_OK) {
        return st;
    }
    if (s.len > CXX_MAX - elen) {
        return QS_ERR_RANGE;
    }
    newlen = s.len + elen;
    if (elen == 0u) {
        return QS_OK;
    }
    /* Reuse the existing unique buffer when it already has enough room. Both
     * refcount 0 and the leaked marker (NPOS) mean this object owns the rep
     * exclusively; copied reps are cloned by _grab_rep. This avoids cloning
     * the whole string on every char-by-char append. */
    if (s.data != 0u && (s.ref == 0u || s.ref == CXX_NPOS) &&
        s.cap >= newlen) {
        st = qs_mem_write(cx->mem, s.data + s.len, extra, elen);
        if (st == QS_OK) {
            (void)qs_mem_write8(cx->mem, s.data + newlen, 0u);
            st = cxx_wr32(cx, s.data - 12u, newlen);
        }
        return st;
    }
    st = str_payload(cx, &s, &old, &oldlen);
    if (st != QS_OK) {
        free(old);
        return st;
    }
    if (oldlen != s.len || oldlen > CXX_MAX - elen) {
        free(old);
        return QS_ERR_RANGE;
    }
    newlen = oldlen + elen;
    st = buf_new(newlen, &nbuf);
    if (st == QS_OK) {
        if (oldlen != 0u) {
            memcpy(nbuf, old, oldlen);
        }
        if (elen != 0u) {
            memcpy(nbuf + oldlen, extra, elen);
        }
        newcap = s.cap;
        if (newcap < newlen) {
            if (newcap == 0u) {
                newcap = 8u;
            }
            while (newcap < newlen) {
                if (newcap > CXX_MAX / 2u) {
                    newcap = newlen;
                    break;
                }
                newcap *= 2u;
            }
        }
        if (newcap < 8u) {
            newcap = 8u;
        }
        if (newcap > CXX_MAX) {
            newcap = CXX_MAX;
        }
        st = str_set(cx, obj, nbuf, newlen, newcap, 1);
    }
    free(nbuf);
    free(old);
    return st;
}

static int str_replace_buf(QsCxx *cx, uint32_t obj, uint32_t pos,
                           uint32_t count, const uint8_t *mid,
                           uint32_t midlen) {
    CxxStr s;
    uint8_t *old = NULL;
    uint8_t *nbuf = NULL;
    uint32_t oldlen = 0u, newlen;
    int st;
    st = str_info(cx, obj, &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &old, &oldlen);
    }
    if (st != QS_OK) {
        free(old);
        return st;
    }
    if (midlen > CXX_MAX) {
        free(old);
        return QS_ERR_RANGE;
    }
    if (pos > oldlen) {
        pos = oldlen;
    }
    if (count > oldlen - pos) {
        count = oldlen - pos;
    }
    if (oldlen - count > CXX_MAX - midlen) {
        free(old);
        return QS_ERR_RANGE;
    }
    newlen = oldlen - count + midlen;
    st = buf_new(newlen, &nbuf);
    if (st == QS_OK) {
        if (pos != 0u) {
            memcpy(nbuf, old, pos);
        }
        if (midlen != 0u) {
            memcpy(nbuf + pos, mid, midlen);
        }
        if (oldlen > pos + count) {
            memcpy(nbuf + pos + midlen, old + pos + count,
                   oldlen - pos - count);
        }
        st = str_set(cx, obj, nbuf, newlen, newlen, 1);
    }
    free(nbuf);
    free(old);
    return st;
}

static void slice_clamp(uint32_t len, uint32_t pos, uint32_t count,
                        uint32_t *start, uint32_t *slen) {
    if (pos > len) {
        pos = len;
    }
    if (count > len - pos) {
        count = len - pos;
    }
    *start = pos;
    *slen = count;
}

static int compare_bytes(const uint8_t *a, uint32_t alen, const uint8_t *b,
                         uint32_t blen) {
    uint32_t n = alen < blen ? alen : blen;
    int c = n != 0u ? memcmp(a, b, n) : 0;
    if (c < 0) {
        return -1;
    }
    if (c > 0) {
        return 1;
    }
    if (alen < blen) {
        return -1;
    }
    if (alen > blen) {
        return 1;
    }
    return 0;
}

static uint32_t in_sub(const uint8_t *hay, uint32_t hlen, const uint8_t *needle,
                       uint32_t nlen, uint32_t start) {
    uint32_t i;
    if (start > hlen) {
        return CXX_NPOS;
    }
    if (nlen == 0u) {
        return start;
    }
    if (nlen > hlen) {
        return CXX_NPOS;
    }
    for (i = start; i + nlen <= hlen; i++) {
        if (memcmp(hay + i, needle, nlen) == 0) {
            return i;
        }
    }
    return CXX_NPOS;
}

static uint32_t in_rsub(const uint8_t *hay, uint32_t hlen,
                        const uint8_t *needle, uint32_t nlen, uint32_t pos) {
    uint32_t start, i;
    if (nlen == 0u) {
        return pos <= hlen ? pos : hlen;
    }
    if (nlen > hlen) {
        return CXX_NPOS;
    }
    start = pos <= hlen - nlen ? pos : hlen - nlen;
    i = start + 1u;
    while (i > 0u) {
        i--;
        if (memcmp(hay + i, needle, nlen) == 0) {
            return i;
        }
    }
    return CXX_NPOS;
}

static int char_bitmap(QsCxx *cx, uint32_t ptr, uint32_t n,
                       uint8_t bitmap[256]) {
    uint8_t chunk[256];
    uint32_t done = 0u;
    memset(bitmap, 0, 256);
    if (ptr == 0u || n == 0u) {
        return QS_OK;
    }
    while (done < n) {
        uint32_t take = n - done;
        uint32_t i;
        int st;
        if (take > 256u) {
            take = 256u;
        }
        st = qs_mem_read(cx->mem, ptr + done, chunk, take);
        if (st != QS_OK) {
            snprintf(cx->error, sizeof cx->error, "cxx read fault at 0x%08x",
                     (unsigned)(ptr + done));
            return st;
        }
        for (i = 0u; i < take; i++) {
            bitmap[chunk[i]] = 1u;
        }
        done += take;
    }
    return QS_OK;
}

/* AAPCS32 stack arguments occupy full 32-bit slots (size_t/int/char widened
 * to a word). Read the whole slot; lengths above 255 must not be truncated. */
static uint32_t stack_byte(QsCxx *cx, const QsCpu *cpu, uint32_t *out) {
    uint32_t v = 0u;
    int st = qs_mem_read32(cx->mem, cpu->r[13], &v);
    if (st != QS_OK) {
        snprintf(cx->error, sizeof cx->error, "cxx stack read fault at 0x%08x",
                 (unsigned)cpu->r[13]);
        return (uint32_t)st;
    }
    *out = v;
    return QS_OK;
}

/* ---- std::string shims -------------------------------------------------- */

static int shim_str_ctor_cstr(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint8_t *buf = NULL;
    uint32_t len = 0u;
    int st;
    (void)mem;
    st = guest_cstr(cx, cpu->r[1], &buf, &len);
    if (st == QS_OK) {
        st = str_set(cx, cpu->r[0], buf, len, len, 0);
    }
    free(buf);
    return st;
}

static int shim_str_ctor_cstr_n(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t len = cpu->r[1] != 0u ? cpu->r[2] : 0u;
    uint8_t *buf = NULL;
    int st;
    (void)mem;
    st = guest_bytes(cx, cpu->r[1], len, &buf);
    if (st == QS_OK) {
        st = str_set(cx, cpu->r[0], buf, len, len, 0);
    }
    free(buf);
    return st;
}

static int shim_str_ctor_copy(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return str_grab((QsCxx *)user, cpu->r[0], cpu->r[1]);
}

static int shim_str_ctor_range(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *buf = NULL;
    uint32_t len = 0u, start = 0u, slen = 0u;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[1], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &buf, &len);
    }
    if (st == QS_OK) {
        slice_clamp(len, cpu->r[2], cpu->r[3], &start, &slen);
        st = str_set(cx, cpu->r[0], buf != NULL ? buf + start : NULL, slen,
                     slen, 0);
    }
    free(buf);
    return st;
}

static int shim_str_ctor_fill(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t count = cpu->r[1];
    uint32_t ch = cpu->r[2] & 0xFFu;
    uint8_t *buf = NULL;
    int st;
    (void)mem;
    st = buf_new(count, &buf);
    if (st == QS_OK && count != 0u) {
        memset(buf, (int)ch, (size_t)count);
    }
    if (st == QS_OK) {
        st = str_set(cx, cpu->r[0], buf, count, count, 0);
    }
    free(buf);
    return st;
}

static int shim_str_dtor(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t obj = cpu->r[0];
    uint32_t data = 0u;
    (void)mem;
    if (obj != 0u && cxx_rd32(cx, obj, &data) == QS_OK) {
        (void)str_dispose(cx, data);
        (void)cxx_wr32(cx, obj, 0u);
    }
    return QS_OK;
}

static int shim_str_leak_hard(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t obj = cpu->r[0];
    CxxStr s;
    int st;
    (void)mem;
    if (obj == 0u) {
        return QS_OK;
    }
    st = str_info(cx, obj, &s);
    if (st != QS_OK) {
        return st;
    }
    if (s.data == 0u || s.ref == CXX_NPOS) {
        return QS_OK;
    }
    if (s.ref > 0u) {
        uint8_t *buf = NULL;
        uint32_t len = 0u, new_data = 0u;
        st = str_payload(cx, &s, &buf, &len);
        if (st == QS_OK) {
            st = str_alloc(cx, len, len, &new_data);
        }
        if (st == QS_OK) {
            st = str_write_payload(cx, new_data, buf, len);
        }
        free(buf);
        if (st == QS_OK) {
            st = cxx_wr32(cx, new_data - 4u, CXX_NPOS);
        }
        if (st == QS_OK) {
            st = cxx_wr32(cx, obj, new_data);
        }
        if (st == QS_OK) {
            st = str_dispose(cx, s.data);
        }
        return st;
    }
    return cxx_wr32(cx, s.data - 4u, CXX_NPOS);
}

static int shim_str_assign_cstr(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t len = cpu->r[1] != 0u ? cpu->r[2] : 0u;
    uint8_t *buf = NULL;
    int st;
    (void)mem;
    st = guest_bytes(cx, cpu->r[1], len, &buf);
    if (st == QS_OK) {
        st = str_set(cx, cpu->r[0], buf, len, len, 1);
    }
    free(buf);
    return st;
}

static int shim_str_assign_str(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *buf = NULL;
    uint32_t len = 0u;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[1], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &buf, &len);
    }
    if (st == QS_OK) {
        st = str_set(cx, cpu->r[0], buf, len, len, 1);
    }
    free(buf);
    return st;
}

static int shim_str_append_cstr(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t len = cpu->r[1] != 0u ? cpu->r[2] : 0u;
    uint8_t *buf = NULL;
    int st;
    (void)mem;
    if (getenv("QS_TRACE_IMPORTS") != NULL) {
        uint32_t w0 = 0u;
        (void)qs_mem_read32(cx->mem, cpu->r[0], &w0);
        fprintf(stderr,
                "QS_CXX_APPEND obj=0x%08x ptr=0x%08x len=%u word0=0x%08x\n",
                (unsigned)cpu->r[0], (unsigned)cpu->r[1], (unsigned)len,
                (unsigned)w0);
        fflush(stderr);
    }
    st = guest_bytes(cx, cpu->r[1], len, &buf);
    if (st == QS_OK) {
        st = str_append_buf(cx, cpu->r[0], buf, len);
    }
    if (st != QS_OK && getenv("QS_TRACE_IMPORTS") != NULL) {
        uint32_t w = 0u;
        (void)qs_mem_read32(cx->mem, cpu->r[0], &w);
        fprintf(stderr,
                "QS_CXX_APPEND_FAIL obj=0x%08x word=0x%08x len=%u st=%d "
                "err=%s\n",
                (unsigned)cpu->r[0], (unsigned)w, (unsigned)len, st,
                cx->error);
        fflush(stderr);
    }
    free(buf);
    return st;
}

static int shim_str_append_str(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *extra = NULL;
    uint32_t elen = 0u;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[1], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &extra, &elen);
    }
    if (st == QS_OK) {
        st = str_append_buf(cx, cpu->r[0], extra, elen);
    }
    free(extra);
    return st;
}

static int shim_str_append_fill(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t count = cpu->r[1];
    uint32_t ch = cpu->r[2] & 0xFFu;
    uint8_t *buf = NULL;
    int st;
    (void)mem;
    st = buf_new(count, &buf);
    if (st == QS_OK && count != 0u) {
        memset(buf, (int)ch, (size_t)count);
    }
    if (st == QS_OK) {
        st = str_append_buf(cx, cpu->r[0], buf, count);
    }
    free(buf);
    return st;
}

static int shim_str_push_back(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t obj = cpu->r[0];
    uint32_t ch = cpu->r[1] & 0xFFu;
    CxxStr s;
    int st;
    (void)mem;
    if (obj == 0u) {
        return QS_OK;
    }
    st = str_info(cx, obj, &s);
    if (st != QS_OK) {
        return st;
    }
    if (s.data == 0u) {
        uint8_t one = (uint8_t)ch;
        return str_set(cx, obj, &one, 1u, 8u, 0);
    }
    if (s.len >= CXX_MAX) {
        return QS_ERR_RANGE;
    }
    if (!(s.ref != 0u && s.ref != CXX_NPOS) && s.len < s.cap) {
        st = cxx_wr8(cx, s.data + s.len, ch);
        if (st == QS_OK) {
            st = cxx_wr8(cx, s.data + s.len + 1u, 0u);
        }
        if (st == QS_OK) {
            st = cxx_wr32(cx, s.data - 12u, s.len + 1u);
        }
        return st;
    }
    {
        uint8_t *old = NULL;
        uint8_t *nbuf = NULL;
        uint32_t oldlen = 0u, newcap;
        st = str_payload(cx, &s, &old, &oldlen);
        if (st == QS_OK) {
            st = buf_new(oldlen + 1u, &nbuf);
        }
        if (st == QS_OK) {
            if (oldlen != 0u) {
                memcpy(nbuf, old, oldlen);
            }
            nbuf[oldlen] = (uint8_t)ch;
            newcap = oldlen + 1u;
            if (s.cap != 0u && s.cap * 2u > newcap) {
                newcap = s.cap * 2u;
            }
            if (newcap < 8u) {
                newcap = 8u;
            }
            if (newcap > CXX_MAX) {
                newcap = CXX_MAX;
            }
            st = str_set(cx, obj, nbuf, oldlen + 1u, newcap, 1);
        }
        free(nbuf);
        free(old);
        return st;
    }
}

static int shim_str_insert_cstr(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t obj = cpu->r[0];
    uint32_t pos = cpu->r[1];
    uint32_t elen = cpu->r[2] != 0u ? cpu->r[3] : 0u;
    CxxStr s;
    uint8_t *old = NULL;
    uint8_t *extra = NULL;
    uint8_t *nbuf = NULL;
    uint32_t oldlen = 0u, newlen;
    int st;
    (void)mem;
    st = str_info(cx, obj, &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &old, &oldlen);
    }
    if (st == QS_OK) {
        st = guest_bytes(cx, cpu->r[2], elen, &extra);
    }
    if (st != QS_OK) {
        free(old);
        free(extra);
        return st;
    }
    if (pos > oldlen) {
        pos = oldlen;
    }
    if (oldlen > CXX_MAX - elen) {
        free(old);
        free(extra);
        return QS_ERR_RANGE;
    }
    newlen = oldlen + elen;
    st = buf_new(newlen, &nbuf);
    if (st == QS_OK) {
        if (pos != 0u) {
            memcpy(nbuf, old, pos);
        }
        if (elen != 0u) {
            memcpy(nbuf + pos, extra, elen);
        }
        if (oldlen > pos) {
            memcpy(nbuf + pos + elen, old + pos, oldlen - pos);
        }
        st = str_set(cx, obj, nbuf, newlen, newlen, 1);
    }
    free(nbuf);
    free(old);
    free(extra);
    return st;
}

static int shim_str_replace_cstr(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t elen = 0u;
    uint8_t *extra = NULL;
    int st;
    (void)mem;
    st = (int)stack_byte(cx, cpu, &elen);
    if (getenv("QS_TRACE_CXX") != NULL) {
        uint32_t d = 0u, l = 0u, c = 0u, r = 0u;
        (void)qs_mem_read32(cx->mem, cpu->r[0], &d);
        if (d >= 12u) {
            (void)qs_mem_read32(cx->mem, d - 12u, &l);
            (void)qs_mem_read32(cx->mem, d - 8u, &c);
            (void)qs_mem_read32(cx->mem, d - 4u, &r);
        }
        fprintf(stderr,
                "QS_CXX_REPLACE obj=0x%08x pos=%u count=%u s=0x%08x n=%u "
                "data=0x%08x len=%u cap=%u ref=0x%08x sp=0x%08x lr=0x%08x r12=0x%08x before=%d\n",
                (unsigned)cpu->r[0], (unsigned)cpu->r[1], (unsigned)cpu->r[2],
                (unsigned)cpu->r[3], (unsigned)elen, (unsigned)d, (unsigned)l,
                (unsigned)c, (unsigned)r, (unsigned)cpu->r[13],
                (unsigned)cpu->r[14], (unsigned)cpu->r[12], st);
        fflush(stderr);
    }
    if (st == QS_OK) {
        st = guest_bytes(cx, cpu->r[3], cpu->r[3] != 0u ? elen : 0u, &extra);
    }
    if (st == QS_OK) {
        st = str_replace_buf(cx, cpu->r[0], cpu->r[1], cpu->r[2], extra,
                             cpu->r[3] != 0u ? elen : 0u);
    }
    if (st != QS_OK && getenv("QS_TRACE_CXX") != NULL) {
        fprintf(stderr, "QS_CXX_REPLACE_FAIL st=%d err=%s\n", st, cx->error);
        fflush(stderr);
    }
    free(extra);
    return st;
}

static int shim_str_replace_aux(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t byte = 0u;
    uint32_t fill = cpu->r[3];
    uint8_t *buf = NULL;
    int st;
    (void)mem;
    st = (int)stack_byte(cx, cpu, &byte);
    if (st == QS_OK) {
        st = buf_new(fill, &buf);
    }
    if (st == QS_OK && fill != 0u) {
        memset(buf, (int)(byte & 0xFFu), (size_t)fill);
    }
    if (st == QS_OK) {
        st = str_replace_buf(cx, cpu->r[0], cpu->r[1], cpu->r[2], buf, fill);
    }
    free(buf);
    return st;
}

static int shim_str_mutate(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t fill = cpu->r[3];
    uint8_t *buf = NULL;
    int st;
    (void)mem;
    st = buf_new(fill, &buf);
    if (st == QS_OK && fill != 0u) {
        memset(buf, 0, (size_t)fill);
    }
    if (st == QS_OK) {
        st = str_replace_buf(cx, cpu->r[0], cpu->r[1], cpu->r[2], buf, fill);
    }
    free(buf);
    return st;
}

static int shim_str_erase(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    (void)mem;
    return str_replace_buf(cx, cpu->r[0], cpu->r[1], cpu->r[2], NULL, 0u);
}

static int shim_str_resize(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t size = cpu->r[1];
    uint32_t ch = cpu->r[2] & 0xFFu;
    CxxStr s;
    uint8_t *old = NULL;
    uint8_t *nbuf = NULL;
    uint32_t oldlen = 0u, copy;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[0], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &old, &oldlen);
    }
    if (st != QS_OK) {
        free(old);
        return st;
    }
    if (size > CXX_MAX) {
        free(old);
        return QS_ERR_RANGE;
    }
    st = buf_new(size, &nbuf);
    if (st == QS_OK) {
        copy = size < oldlen ? size : oldlen;
        if (copy != 0u) {
            memcpy(nbuf, old, copy);
        }
        if (size > copy) {
            memset(nbuf + copy, (int)ch, (size_t)(size - copy));
        }
        st = str_set(cx, cpu->r[0], nbuf, size, size, 1);
    }
    free(nbuf);
    free(old);
    return st;
}

static int shim_str_reserve(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t obj = cpu->r[0];
    uint32_t want = cpu->r[1];
    CxxStr s;
    int st;
    (void)mem;
    if (obj == 0u) {
        return QS_OK;
    }
    if (want > CXX_MAX) {
        snprintf(cx->error, sizeof cx->error, "string reserve %u too large",
                 (unsigned)want);
        return QS_ERR_RANGE;
    }
    st = str_info(cx, obj, &s);
    if (st != QS_OK) {
        return st;
    }
    if (s.data == 0u) {
        uint32_t new_data = 0u;
        st = str_alloc(cx, 0u, want, &new_data);
        if (st == QS_OK) {
            st = cxx_wr32(cx, obj, new_data);
        }
        return st;
    }
    {
        int shared = s.ref != 0u && s.ref != CXX_NPOS;
        uint8_t *buf = NULL;
        uint32_t len = 0u, newcap, new_data = 0u;
        if (want <= s.cap && !shared) {
            return QS_OK;
        }
        st = str_payload(cx, &s, &buf, &len);
        if (st != QS_OK) {
            free(buf);
            return st;
        }
        newcap = want;
        if (len > newcap) {
            newcap = len;
        }
        if (s.cap > newcap) {
            newcap = s.cap;
        }
        if (s.cap != 0u && s.cap * 2u > newcap) {
            newcap = s.cap * 2u;
        }
        if (newcap > CXX_MAX) {
            newcap = CXX_MAX;
        }
        st = str_alloc(cx, len, newcap, &new_data);
        if (st == QS_OK) {
            st = str_write_payload(cx, new_data, buf, len);
        }
        free(buf);
        if (st == QS_OK) {
            st = cxx_wr32(cx, obj, new_data);
        }
        if (st == QS_OK) {
            st = str_dispose(cx, s.data);
        }
        return st;
    }
}

static int shim_str_swap(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t a = 0u, b = 0u;
    int st;
    (void)mem;
    st = cxx_rd32(cx, cpu->r[0], &a);
    if (st == QS_OK) {
        st = cxx_rd32(cx, cpu->r[1], &b);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, cpu->r[0], b);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, cpu->r[1], a);
    }
    return st;
}

static int shim_str_at(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t data = 0u;
    int st;
    (void)mem;
    st = cxx_rd32(cx, cpu->r[0], &data);
    if (st != QS_OK) {
        return st;
    }
    cpu->r[0] = data != 0u ? data + cpu->r[1] : 0u;
    return QS_OK;
}

static int shim_str_rep_create(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t capacity = cpu->r[0];
    uint32_t base;
    int err = 0;
    int st;
    (void)mem;
    if (capacity > CXX_MAX) {
        return QS_ERR_RANGE;
    }
    if (cx->heap == NULL) {
        return QS_ERR_ARG;
    }
    base = qs_heap_alloc(cx->heap, CXX_REP_HEADER + capacity + 1u, 8u, &err);
    if (base == 0u) {
        return err != 0 ? err : QS_ERR_NOMEM;
    }
    st = cxx_wr32(cx, base, 0u);
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 4u, capacity);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 8u, 0u);
    }
    if (st == QS_OK) {
        st = cxx_wr8(cx, base + CXX_REP_HEADER, 0u);
    }
    if (st != QS_OK) {
        (void)qs_heap_free(cx->heap, base);
        return st;
    }
    cpu->r[0] = base;
    return QS_OK;
}

static int shim_str_rep_destroy(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t base = cpu->r[0];
    (void)mem;
    if (base == 0u || cx->heap == NULL) {
        return QS_OK;
    }
    /* Guest inline _M_dispose() decrements the rep refcount before calling
     * _M_destroy(), so a unique rep (0) arrives here with refcount -1 (NPOS).
     * _M_destroy() is the deallocator and must free in that case; unknown or
     * static reps are ignored by qs_heap_free(). */
    (void)qs_heap_free(cx->heap, base);
    return QS_OK;
}

static int shim_str_compare_str(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr a, b;
    uint8_t *ab = NULL, *bb = NULL;
    uint32_t alen = 0u, blen = 0u;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[0], &a);
    if (st == QS_OK) {
        st = str_info(cx, cpu->r[1], &b);
    }
    if (st == QS_OK) {
        st = str_payload(cx, &a, &ab, &alen);
    }
    if (st == QS_OK) {
        st = str_payload(cx, &b, &bb, &blen);
    }
    if (st != QS_OK) {
        free(ab);
        free(bb);
        return st;
    }
    cpu->r[0] = (uint32_t)compare_bytes(ab, alen, bb, blen);
    free(ab);
    free(bb);
    return QS_OK;
}

static int shim_str_compare_cstr(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr a;
    uint8_t *ab = NULL, *bb = NULL;
    uint32_t alen = 0u, blen = 0u;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[0], &a);
    if (st == QS_OK) {
        st = str_payload(cx, &a, &ab, &alen);
    }
    if (st == QS_OK) {
        st = guest_cstr(cx, cpu->r[1], &bb, &blen);
    }
    if (st != QS_OK) {
        free(ab);
        free(bb);
        return st;
    }
    cpu->r[0] = (uint32_t)compare_bytes(ab, alen, bb, blen);
    free(ab);
    free(bb);
    return QS_OK;
}

static int shim_str_compare_range_cstr(void *user, QsCpu *cpu,
                                       QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr a;
    uint8_t *ab = NULL, *bb = NULL;
    uint32_t alen = 0u, blen = 0u, start = 0u, slen = 0u;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[0], &a);
    if (st == QS_OK) {
        st = str_payload(cx, &a, &ab, &alen);
    }
    if (st == QS_OK) {
        slice_clamp(alen, cpu->r[1], cpu->r[2], &start, &slen);
        st = guest_cstr(cx, cpu->r[3], &bb, &blen);
    }
    if (st != QS_OK) {
        free(ab);
        free(bb);
        return st;
    }
    cpu->r[0] = (uint32_t)compare_bytes(ab != NULL ? ab + start : NULL, slen,
                                        bb, blen);
    free(ab);
    free(bb);
    return QS_OK;
}

static int shim_str_compare_range_cstr_n(void *user, QsCpu *cpu,
                                         QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr a;
    uint8_t *ab = NULL, *bb = NULL;
    uint32_t alen = 0u, start = 0u, slen = 0u, n = 0u;
    int st;
    (void)mem;
    st = (int)stack_byte(cx, cpu, &n);
    if (st == QS_OK) {
        st = str_info(cx, cpu->r[0], &a);
    }
    if (st == QS_OK) {
        st = str_payload(cx, &a, &ab, &alen);
    }
    if (st == QS_OK) {
        slice_clamp(alen, cpu->r[1], cpu->r[2], &start, &slen);
        st = guest_bytes(cx, cpu->r[3], n, &bb);
    }
    if (st != QS_OK) {
        free(ab);
        free(bb);
        return st;
    }
    cpu->r[0] = (uint32_t)compare_bytes(ab != NULL ? ab + start : NULL, slen,
                                        bb, n);
    free(ab);
    free(bb);
    return QS_OK;
}

static int shim_str_compare_range_str(void *user, QsCpu *cpu,
                                      QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr a, b;
    uint8_t *ab = NULL, *bb = NULL;
    uint32_t alen = 0u, blen = 0u, start = 0u, slen = 0u;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[0], &a);
    if (st == QS_OK) {
        st = str_info(cx, cpu->r[3], &b);
    }
    if (st == QS_OK) {
        st = str_payload(cx, &a, &ab, &alen);
    }
    if (st == QS_OK) {
        st = str_payload(cx, &b, &bb, &blen);
    }
    if (st != QS_OK) {
        free(ab);
        free(bb);
        return st;
    }
    slice_clamp(alen, cpu->r[1], cpu->r[2], &start, &slen);
    cpu->r[0] =
        (uint32_t)compare_bytes(ab != NULL ? ab + start : NULL, slen, bb, blen);
    free(ab);
    free(bb);
    return QS_OK;
}

static int shim_str_find_cstr(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *hay = NULL, *needle = NULL;
    uint32_t hlen = 0u, nlen = cpu->r[3];
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[0], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &hay, &hlen);
    }
    if (st == QS_OK) {
        if (cpu->r[1] == 0u) {
            nlen = 0u;
        }
        st = guest_bytes(cx, cpu->r[1], nlen, &needle);
    }
    if (st != QS_OK) {
        free(hay);
        free(needle);
        return st;
    }
    cpu->r[0] = in_sub(hay, hlen, needle, nlen, cpu->r[2]);
    free(hay);
    free(needle);
    return QS_OK;
}

static int shim_str_find_char(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *hay = NULL;
    uint8_t ch = (uint8_t)(cpu->r[1] & 0xFFu);
    uint32_t hlen = 0u;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[0], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &hay, &hlen);
    }
    if (st != QS_OK) {
        free(hay);
        return st;
    }
    cpu->r[0] = in_sub(hay, hlen, &ch, 1u, cpu->r[2]);
    free(hay);
    return QS_OK;
}

static int shim_str_rfind_cstr(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *hay = NULL, *needle = NULL;
    uint32_t hlen = 0u, nlen = cpu->r[3];
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[0], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &hay, &hlen);
    }
    if (st == QS_OK) {
        if (cpu->r[1] == 0u) {
            nlen = 0u;
        }
        st = guest_bytes(cx, cpu->r[1], nlen, &needle);
    }
    if (st != QS_OK) {
        free(hay);
        free(needle);
        return st;
    }
    cpu->r[0] = in_rsub(hay, hlen, needle, nlen, cpu->r[2]);
    free(hay);
    free(needle);
    return QS_OK;
}

static int shim_str_rfind_char(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *hay = NULL;
    uint8_t ch = (uint8_t)(cpu->r[1] & 0xFFu);
    uint32_t hlen = 0u;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[0], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &hay, &hlen);
    }
    if (st != QS_OK) {
        free(hay);
        return st;
    }
    cpu->r[0] = in_rsub(hay, hlen, &ch, 1u, cpu->r[2]);
    free(hay);
    return QS_OK;
}

static int shim_str_find_first_of(void *user, QsCpu *cpu,
                                  QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *hay = NULL;
    uint8_t bitmap[256];
    uint32_t hlen = 0u, pos = cpu->r[2], i;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[0], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &hay, &hlen);
    }
    if (st == QS_OK) {
        st = char_bitmap(cx, cpu->r[1], cpu->r[3], bitmap);
    }
    if (st != QS_OK) {
        free(hay);
        return st;
    }
    if (pos > hlen) {
        cpu->r[0] = CXX_NPOS;
    } else {
        for (i = pos; i < hlen; i++) {
            if (bitmap[hay[i]] != 0u) {
                break;
            }
        }
        cpu->r[0] = i < hlen ? i : CXX_NPOS;
    }
    free(hay);
    return QS_OK;
}

static int shim_str_find_last_of(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *hay = NULL;
    uint8_t bitmap[256];
    uint32_t hlen = 0u, pos = cpu->r[2], count, i, found = CXX_NPOS;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[0], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &hay, &hlen);
    }
    if (st == QS_OK) {
        st = char_bitmap(cx, cpu->r[1], cpu->r[3], bitmap);
    }
    if (st != QS_OK) {
        free(hay);
        return st;
    }
    if (pos > hlen) {
        pos = hlen;
    }
    count = pos + 1u;
    if (count > hlen) {
        count = hlen;
    }
    for (i = count; i > 0u; i--) {
        if (bitmap[hay[i - 1u]] != 0u) {
            found = i - 1u;
            break;
        }
    }
    cpu->r[0] = found;
    free(hay);
    return QS_OK;
}

static int shim_str_find_first_not_of(void *user, QsCpu *cpu,
                                      QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *hay = NULL;
    uint8_t bitmap[256];
    uint32_t hlen = 0u, pos = cpu->r[2], i;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[0], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &hay, &hlen);
    }
    if (st == QS_OK) {
        st = char_bitmap(cx, cpu->r[1], cpu->r[3], bitmap);
    }
    if (st != QS_OK) {
        free(hay);
        return st;
    }
    if (pos > hlen) {
        cpu->r[0] = CXX_NPOS;
    } else {
        for (i = pos; i < hlen; i++) {
            if (bitmap[hay[i]] == 0u) {
                break;
            }
        }
        cpu->r[0] = i < hlen ? i : CXX_NPOS;
    }
    free(hay);
    return QS_OK;
}

static int shim_str_find_first_not_of_char(void *user, QsCpu *cpu,
                                           QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *hay = NULL;
    uint8_t bitmap[256];
    uint32_t hlen = 0u, pos = cpu->r[2], i;
    int st;
    (void)mem;
    memset(bitmap, 0, sizeof bitmap);
    bitmap[cpu->r[1] & 0xFFu] = 1u;
    st = str_info(cx, cpu->r[0], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &hay, &hlen);
    }
    if (st != QS_OK) {
        free(hay);
        return st;
    }
    if (pos > hlen) {
        cpu->r[0] = CXX_NPOS;
    } else {
        for (i = pos; i < hlen; i++) {
            if (bitmap[hay[i]] == 0u) {
                break;
            }
        }
        cpu->r[0] = i < hlen ? i : CXX_NPOS;
    }
    free(hay);
    return QS_OK;
}

static int shim_str_find_last_not_of(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *hay = NULL;
    uint8_t bitmap[256];
    uint32_t hlen = 0u, pos = cpu->r[2], count, i, found = CXX_NPOS;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[0], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &hay, &hlen);
    }
    if (st == QS_OK) {
        st = char_bitmap(cx, cpu->r[1], cpu->r[3], bitmap);
    }
    if (st != QS_OK) {
        free(hay);
        return st;
    }
    if (pos > hlen) {
        pos = hlen;
    }
    count = pos + 1u;
    if (count > hlen) {
        count = hlen;
    }
    for (i = count; i > 0u; i--) {
        if (bitmap[hay[i - 1u]] == 0u) {
            found = i - 1u;
            break;
        }
    }
    cpu->r[0] = found;
    free(hay);
    return QS_OK;
}

static int shim_str_find_last_not_of_char(void *user, QsCpu *cpu,
                                          QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *hay = NULL;
    uint8_t bitmap[256];
    uint32_t hlen = 0u, pos = cpu->r[2], count, i, found = CXX_NPOS;
    int st;
    (void)mem;
    memset(bitmap, 0, sizeof bitmap);
    bitmap[cpu->r[1] & 0xFFu] = 1u;
    st = str_info(cx, cpu->r[0], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &hay, &hlen);
    }
    if (st != QS_OK) {
        free(hay);
        return st;
    }
    if (pos > hlen) {
        pos = hlen;
    }
    count = pos + 1u;
    if (count > hlen) {
        count = hlen;
    }
    for (i = count; i > 0u; i--) {
        if (bitmap[hay[i - 1u]] == 0u) {
            found = i - 1u;
            break;
        }
    }
    cpu->r[0] = found;
    free(hay);
    return QS_OK;
}

static int shim_str_substr(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxStr s;
    uint8_t *buf = NULL;
    uint32_t len = 0u, start = 0u, slen = 0u;
    int st;
    (void)mem;
    st = str_info(cx, cpu->r[1], &s);
    if (st == QS_OK) {
        st = str_payload(cx, &s, &buf, &len);
    }
    if (st == QS_OK) {
        slice_clamp(len, cpu->r[2], cpu->r[3], &start, &slen);
        st = str_set(cx, cpu->r[0], buf != NULL ? buf + start : NULL, slen,
                     slen, 0);
    }
    free(buf);
    return st;
}

/* ---- wide std::wstring (libstdc++ COW, 4-byte elements) --------------- */

#define CXX_WIDE_MAX (1u << 20)
#define CXX_WIDE_REP_HEADER 12u

typedef struct CxxWide {
    uint32_t obj;
    uint32_t data;
    uint32_t len;
    uint32_t cap;
    uint32_t ref;
} CxxWide;

static int wide_info(QsCxx *cx, uint32_t obj, CxxWide *w) {
    int st;
    memset(w, 0, sizeof *w);
    w->obj = obj;
    if (obj == 0u) {
        return QS_OK;
    }
    st = cxx_rd32(cx, obj, &w->data);
    if (st != QS_OK || w->data == 0u) {
        return st;
    }
    if (w->data < CXX_WIDE_REP_HEADER) {
        snprintf(cx->error, sizeof cx->error, "invalid wide string rep data 0x%08x",
                 (unsigned)w->data);
        return QS_ERR_RANGE;
    }
    st = cxx_rd32(cx, w->data - 12u, &w->len);
    if (st == QS_OK) {
        st = cxx_rd32(cx, w->data - 8u, &w->cap);
    }
    if (st == QS_OK) {
        st = cxx_rd32(cx, w->data - 4u, &w->ref);
    }
    if (st != QS_OK) {
        return st;
    }
    if (w->len > CXX_WIDE_MAX) {
        snprintf(cx->error, sizeof cx->error,
                 "implausible guest std::wstring length %u", (unsigned)w->len);
        return QS_ERR_RANGE;
    }
    return QS_OK;
}

/* Read len little-endian 32-bit wchar elements from guest memory. */
static int wide_payload(QsCxx *cx, uint32_t data, uint32_t len,
                        uint32_t **out) {
    uint32_t *p;
    int st;
    *out = NULL;
    if (data == 0u || len == 0u) {
        return QS_OK;
    }
    if (len > CXX_WIDE_MAX) {
        return QS_ERR_RANGE;
    }
    p = (uint32_t *)malloc((size_t)len * sizeof(uint32_t));
    if (p == NULL) {
        return QS_ERR_NOMEM;
    }
    st = qs_mem_read(cx->mem, data, p, len * 4u);
    if (st != QS_OK) {
        snprintf(cx->error, sizeof cx->error, "cxx read fault at 0x%08x",
                 (unsigned)data);
        free(p);
        return st;
    }
    *out = p;
    return QS_OK;
}

static int wide_alloc(QsCxx *cx, const uint32_t *wc, uint32_t len,
                      uint32_t cap, uint32_t *data_out) {
    uint32_t base, size, i;
    int err = 0;
    int st;
    if (len > CXX_WIDE_MAX) {
        return QS_ERR_RANGE;
    }
    if (cap < len) {
        cap = len;
    }
    if (cap > CXX_WIDE_MAX) {
        snprintf(cx->error, sizeof cx->error, "wide string capacity %u too large",
                 (unsigned)cap);
        return QS_ERR_RANGE;
    }
    if (cx->heap == NULL) {
        return QS_ERR_ARG;
    }
    size = CXX_WIDE_REP_HEADER + 4u * (cap + 1u);
    base = qs_heap_alloc(cx->heap, size, 8u, &err);
    if (base == 0u) {
        return err != 0 ? err : QS_ERR_NOMEM;
    }
    st = cxx_wr32(cx, base, len);
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 4u, cap);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 8u, 0u);
    }
    for (i = 0u; st == QS_OK && i < len; i++) {
        st = cxx_wr32(cx, base + CXX_WIDE_REP_HEADER + 4u * i, wc[i]);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + CXX_WIDE_REP_HEADER + 4u * len, 0u);
    }
    if (st != QS_OK) {
        (void)qs_heap_free(cx->heap, base);
        return st;
    }
    *data_out = base + CXX_WIDE_REP_HEADER;
    return QS_OK;
}

static int wide_set(QsCxx *cx, uint32_t obj, const uint32_t *wc,
                    uint32_t len, uint32_t cap, int dispose) {
    uint32_t old_data = 0u, new_data = 0u;
    int st;
    if (obj == 0u) {
        return QS_ERR_ARG;
    }
    if (dispose && cxx_rd32(cx, obj, &old_data) != QS_OK) {
        old_data = 0u;
    }
    st = wide_alloc(cx, wc, len, cap, &new_data);
    if (st != QS_OK) {
        return st;
    }
    st = cxx_wr32(cx, obj, new_data);
    if (st != QS_OK) {
        return st;
    }
    if (dispose && old_data != 0u) {
        return str_dispose(cx, old_data);
    }
    return QS_OK;
}

static int wide_grab(QsCxx *cx, uint32_t this_obj, uint32_t other_obj) {
    CxxWide w;
    int st;
    if (this_obj == 0u || other_obj == 0u) {
        return QS_ERR_ARG;
    }
    st = wide_info(cx, other_obj, &w);
    if (st != QS_OK) {
        return st;
    }
    if (w.data == 0u) {
        return cxx_wr32(cx, this_obj, 0u);
    }
    if ((w.ref & 0x80000000u) != 0u) {
        uint32_t *payload = NULL, new_data = 0u, cap = w.cap;
        st = wide_payload(cx, w.data, w.len, &payload);
        if (st != QS_OK) {
            return st;
        }
        if (cap < w.len || cap > CXX_WIDE_MAX) {
            cap = w.len;
        }
        st = wide_alloc(cx, payload, w.len, cap, &new_data);
        free(payload);
        if (st != QS_OK) {
            return st;
        }
        return cxx_wr32(cx, this_obj, new_data);
    }
    str_inc_ref(cx, w.data);
    return cxx_wr32(cx, this_obj, w.data);
}

static int shim_wctor_copy(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return wide_grab((QsCxx *)user, cpu->r[0], cpu->r[1]);
}

static int shim_wassign(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxWide w;
    uint32_t *payload = NULL;
    int st;
    (void)mem;
    st = wide_info(cx, cpu->r[1], &w);
    if (st == QS_OK) {
        st = wide_payload(cx, w.data, w.len, &payload);
    }
    if (st == QS_OK) {
        st = wide_set(cx, cpu->r[0], payload, w.len, w.len, 1);
    }
    free(payload);
    return st;
}

static int shim_wpush_back(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxWide w;
    uint32_t ch = cpu->r[1];
    uint32_t *payload = NULL;
    int st;
    (void)mem;
    if (cpu->r[0] == 0u) {
        return QS_OK;
    }
    st = wide_info(cx, cpu->r[0], &w);
    if (st != QS_OK) {
        return st;
    }
    if (w.data == 0u) {
        uint32_t one = ch, new_data = 0u;
        st = wide_alloc(cx, &one, 1u, 8u, &new_data);
        if (st != QS_OK) {
            return st;
        }
        return cxx_wr32(cx, cpu->r[0], new_data);
    }
    if ((w.ref == 0u || w.ref == CXX_NPOS) && w.len < w.cap) {
        st = cxx_wr32(cx, w.data + 4u * w.len, ch);
        if (st == QS_OK) {
            st = cxx_wr32(cx, w.data + 4u * (w.len + 1u), 0u);
        }
        if (st == QS_OK) {
            st = cxx_wr32(cx, w.data - 12u, w.len + 1u);
        }
        return st;
    }
    {
        uint32_t newlen = w.len + 1u;
        uint64_t newcap = newlen;
        if ((uint64_t)w.cap * 2u > newcap) {
            newcap = (uint64_t)w.cap * 2u;
        }
        if (newcap < 8u) {
            newcap = 8u;
        }
        if (newlen > CXX_WIDE_MAX || newcap > CXX_WIDE_MAX) {
            return QS_ERR_RANGE;
        }
        payload = (uint32_t *)malloc((size_t)newlen * sizeof(uint32_t));
        if (payload == NULL) {
            return QS_ERR_NOMEM;
        }
        if (w.len != 0u) {
            st = qs_mem_read(cx->mem, w.data, payload, w.len * 4u);
            if (st != QS_OK) {
                free(payload);
                return st;
            }
        }
        payload[w.len] = ch;
        st = wide_set(cx, cpu->r[0], payload, newlen, (uint32_t)newcap, 1);
        free(payload);
        return st;
    }
}

static int shim_wmutate(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    CxxWide w;
    uint32_t *old = NULL, *next = NULL;
    uint32_t pos = cpu->r[1], len1 = cpu->r[2], len2 = cpu->r[3];
    uint32_t newlen, i, k = 0u;
    int st;
    (void)mem;
    st = wide_info(cx, cpu->r[0], &w);
    if (st == QS_OK) {
        st = wide_payload(cx, w.data, w.len, &old);
    }
    if (st != QS_OK) {
        free(old);
        return st;
    }
    if (pos > w.len) {
        pos = w.len;
    }
    if (len1 > w.len - pos) {
        len1 = w.len - pos;
    }
    if (len2 > CXX_WIDE_MAX || w.len - len1 > CXX_WIDE_MAX - len2) {
        free(old);
        return QS_ERR_RANGE;
    }
    newlen = w.len - len1 + len2;
    next = (uint32_t *)calloc(newlen != 0u ? (size_t)newlen : 1u,
                              sizeof(uint32_t));
    if (next == NULL) {
        free(old);
        return QS_ERR_NOMEM;
    }
    for (i = 0u; i < pos; i++) {
        next[k++] = old[i];
    }
    k += len2;
    for (i = pos + len1; i < w.len; i++) {
        next[k++] = old[i];
    }
    st = wide_set(cx, cpu->r[0], next, newlen, newlen, 1);
    free(next);
    free(old);
    return st;
}

static int shim_wrep_destroy(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)cpu;
    (void)mem;
    return QS_OK;
}

/* ---- libstdc++ red-black tree helpers ---------------------------------- */

#define RB_COLOR 0u
#define RB_PARENT 4u
#define RB_LEFT 8u
#define RB_RIGHT 12u
#define RB_RED 0u
#define RB_BLACK 1u

#define RB_TRY(expr)                                                           \
    do {                                                                       \
        int st__ = (expr);                                                     \
        if (st__ != QS_OK) {                                                   \
            return st__;                                                       \
        }                                                                      \
    } while (0)

static int rb_is_header(QsCxx *cx, uint32_t node, int *out) {
    uint32_t color = 0u, parent = 0u, pp = 0u;
    *out = 0;
    if (node == 0u) {
        return QS_OK;
    }
    RB_TRY(cxx_rd32(cx, node + RB_COLOR, &color));
    RB_TRY(cxx_rd32(cx, node + RB_PARENT, &parent));
    if (color != RB_RED || parent == 0u) {
        return QS_OK;
    }
    RB_TRY(cxx_rd32(cx, parent + RB_PARENT, &pp));
    *out = pp == node;
    return QS_OK;
}

static int rb_rotate_left(QsCxx *cx, uint32_t x, uint32_t header) {
    uint32_t y, yl, yp, root, yp_left;
    RB_TRY(cxx_rd32(cx, x + RB_RIGHT, &y));
    RB_TRY(cxx_rd32(cx, y + RB_LEFT, &yl));
    RB_TRY(cxx_wr32(cx, x + RB_RIGHT, yl));
    if (yl != 0u) {
        RB_TRY(cxx_wr32(cx, yl + RB_PARENT, x));
    }
    RB_TRY(cxx_rd32(cx, x + RB_PARENT, &yp));
    RB_TRY(cxx_wr32(cx, y + RB_PARENT, yp));
    RB_TRY(cxx_rd32(cx, header + RB_PARENT, &root));
    if (x == root) {
        RB_TRY(cxx_wr32(cx, header + RB_PARENT, y));
    } else {
        RB_TRY(cxx_rd32(cx, yp + RB_LEFT, &yp_left));
        if (x == yp_left) {
            RB_TRY(cxx_wr32(cx, yp + RB_LEFT, y));
        } else {
            RB_TRY(cxx_wr32(cx, yp + RB_RIGHT, y));
        }
    }
    RB_TRY(cxx_wr32(cx, y + RB_LEFT, x));
    RB_TRY(cxx_wr32(cx, x + RB_PARENT, y));
    return QS_OK;
}

static int rb_rotate_right(QsCxx *cx, uint32_t x, uint32_t header) {
    uint32_t y, yr, yp, root, yp_right;
    RB_TRY(cxx_rd32(cx, x + RB_LEFT, &y));
    RB_TRY(cxx_rd32(cx, y + RB_RIGHT, &yr));
    RB_TRY(cxx_wr32(cx, x + RB_LEFT, yr));
    if (yr != 0u) {
        RB_TRY(cxx_wr32(cx, yr + RB_PARENT, x));
    }
    RB_TRY(cxx_rd32(cx, x + RB_PARENT, &yp));
    RB_TRY(cxx_wr32(cx, y + RB_PARENT, yp));
    RB_TRY(cxx_rd32(cx, header + RB_PARENT, &root));
    if (x == root) {
        RB_TRY(cxx_wr32(cx, header + RB_PARENT, y));
    } else {
        RB_TRY(cxx_rd32(cx, yp + RB_RIGHT, &yp_right));
        if (x == yp_right) {
            RB_TRY(cxx_wr32(cx, yp + RB_RIGHT, y));
        } else {
            RB_TRY(cxx_wr32(cx, yp + RB_LEFT, y));
        }
    }
    RB_TRY(cxx_wr32(cx, y + RB_RIGHT, x));
    RB_TRY(cxx_wr32(cx, x + RB_PARENT, y));
    return QS_OK;
}

static int shim_rb_insert(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    int insert_left = (cpu->r[0] & 0xFFu) != 0u;
    uint32_t x = cpu->r[1], parent = cpu->r[2], header = cpu->r[3];
    uint32_t v, y, y_color, xp, xp_color, xpp, xpp_side, p;
    (void)mem;
    RB_TRY(cxx_wr32(cx, x + RB_PARENT, parent));
    if (insert_left) {
        RB_TRY(cxx_wr32(cx, parent + RB_LEFT, x));
        if (parent == header) {
            RB_TRY(cxx_wr32(cx, header + RB_PARENT, x));
            RB_TRY(cxx_wr32(cx, header + RB_RIGHT, x));
        } else {
            RB_TRY(cxx_rd32(cx, header + RB_LEFT, &v));
            if (parent == v) {
                RB_TRY(cxx_wr32(cx, header + RB_LEFT, x));
            }
        }
    } else {
        RB_TRY(cxx_wr32(cx, parent + RB_RIGHT, x));
        RB_TRY(cxx_rd32(cx, header + RB_RIGHT, &v));
        if (parent == v) {
            RB_TRY(cxx_wr32(cx, header + RB_RIGHT, x));
        }
    }
    RB_TRY(cxx_wr32(cx, x + RB_LEFT, 0u));
    RB_TRY(cxx_wr32(cx, x + RB_RIGHT, 0u));
    RB_TRY(cxx_wr32(cx, x + RB_COLOR, RB_RED));
    for (;;) {
        RB_TRY(cxx_rd32(cx, header + RB_PARENT, &v));
        if (x == v) {
            break;
        }
        RB_TRY(cxx_rd32(cx, x + RB_PARENT, &xp));
        RB_TRY(cxx_rd32(cx, xp + RB_COLOR, &xp_color));
        if (xp_color != RB_RED) {
            break;
        }
        RB_TRY(cxx_rd32(cx, xp + RB_PARENT, &xpp));
        RB_TRY(cxx_rd32(cx, xpp + RB_LEFT, &xpp_side));
        if (xp == xpp_side) {
            y_color = 0u;
            RB_TRY(cxx_rd32(cx, xpp + RB_RIGHT, &y));
            if (y != 0u) {
                RB_TRY(cxx_rd32(cx, y + RB_COLOR, &y_color));
            }
            if (y != 0u && y_color == RB_RED) {
                RB_TRY(cxx_wr32(cx, xp + RB_COLOR, RB_BLACK));
                RB_TRY(cxx_wr32(cx, y + RB_COLOR, RB_BLACK));
                RB_TRY(cxx_wr32(cx, xpp + RB_COLOR, RB_RED));
                x = xpp;
                continue;
            }
            RB_TRY(cxx_rd32(cx, xp + RB_RIGHT, &v));
            if (x == v) {
                x = xp;
                RB_TRY(rb_rotate_left(cx, x, header));
            }
            RB_TRY(cxx_rd32(cx, x + RB_PARENT, &p));
            RB_TRY(cxx_wr32(cx, p + RB_COLOR, RB_BLACK));
            RB_TRY(cxx_wr32(cx, xpp + RB_COLOR, RB_RED));
            RB_TRY(rb_rotate_right(cx, xpp, header));
        } else {
            y_color = 0u;
            RB_TRY(cxx_rd32(cx, xpp + RB_LEFT, &y));
            if (y != 0u) {
                RB_TRY(cxx_rd32(cx, y + RB_COLOR, &y_color));
            }
            if (y != 0u && y_color == RB_RED) {
                RB_TRY(cxx_wr32(cx, xp + RB_COLOR, RB_BLACK));
                RB_TRY(cxx_wr32(cx, y + RB_COLOR, RB_BLACK));
                RB_TRY(cxx_wr32(cx, xpp + RB_COLOR, RB_RED));
                x = xpp;
                continue;
            }
            RB_TRY(cxx_rd32(cx, xp + RB_LEFT, &v));
            if (x == v) {
                x = xp;
                RB_TRY(rb_rotate_right(cx, x, header));
            }
            RB_TRY(cxx_rd32(cx, x + RB_PARENT, &p));
            RB_TRY(cxx_wr32(cx, p + RB_COLOR, RB_BLACK));
            RB_TRY(cxx_wr32(cx, xpp + RB_COLOR, RB_RED));
            RB_TRY(rb_rotate_left(cx, xpp, header));
        }
    }
    RB_TRY(cxx_rd32(cx, header + RB_PARENT, &v));
    if (v != 0u) {
        RB_TRY(cxx_wr32(cx, v + RB_COLOR, RB_BLACK));
    }
    return QS_OK;
}

static int shim_rb_increment(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t x = cpu->r[0], v = 0u, y = 0u;
    int is_hdr = 0;
    (void)mem;
    RB_TRY(cxx_rd32(cx, x + RB_RIGHT, &v));
    if (v != 0u) {
        x = v;
        for (;;) {
            RB_TRY(cxx_rd32(cx, x + RB_LEFT, &v));
            if (v == 0u) {
                break;
            }
            x = v;
        }
        cpu->r[0] = x;
        return QS_OK;
    }
    RB_TRY(cxx_rd32(cx, x + RB_PARENT, &y));
    for (;;) {
        if (y == 0u) {
            cpu->r[0] = x;
            return QS_OK;
        }
        RB_TRY(rb_is_header(cx, y, &is_hdr));
        if (is_hdr) {
            cpu->r[0] = y;
            return QS_OK;
        }
        RB_TRY(cxx_rd32(cx, y + RB_RIGHT, &v));
        if (x != v) {
            cpu->r[0] = y;
            return QS_OK;
        }
        x = y;
        RB_TRY(cxx_rd32(cx, x + RB_PARENT, &y));
    }
}

static int shim_rb_decrement(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t x = cpu->r[0], v = 0u, y = 0u;
    int is_hdr = 0;
    (void)mem;
    RB_TRY(rb_is_header(cx, x, &is_hdr));
    if (is_hdr) {
        RB_TRY(cxx_rd32(cx, x + RB_RIGHT, &v));
        cpu->r[0] = v;
        return QS_OK;
    }
    RB_TRY(cxx_rd32(cx, x + RB_LEFT, &v));
    if (v != 0u) {
        x = v;
        for (;;) {
            RB_TRY(cxx_rd32(cx, x + RB_RIGHT, &v));
            if (v == 0u) {
                break;
            }
            x = v;
        }
        cpu->r[0] = x;
        return QS_OK;
    }
    for (;;) {
        RB_TRY(cxx_rd32(cx, x + RB_PARENT, &y));
        if (y == 0u) {
            cpu->r[0] = x;
            return QS_OK;
        }
        RB_TRY(rb_is_header(cx, y, &is_hdr));
        if (is_hdr) {
            cpu->r[0] = y;
            return QS_OK;
        }
        RB_TRY(cxx_rd32(cx, y + RB_LEFT, &v));
        if (x != v) {
            cpu->r[0] = y;
            return QS_OK;
        }
        x = y;
    }
}

static int shim_rb_erase(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t z = cpu->r[0], header = cpu->r[1];
    uint32_t root_slot = header + RB_PARENT;
    uint32_t left_slot = header + RB_LEFT;
    uint32_t right_slot = header + RB_RIGHT;
    uint32_t y = z, x = 0u, x_parent = 0u, v, w, wl, wr, root, c = 0u;
    (void)mem;
    RB_TRY(cxx_rd32(cx, y + RB_LEFT, &v));
    if (v == 0u) {
        RB_TRY(cxx_rd32(cx, y + RB_RIGHT, &x));
    } else {
        RB_TRY(cxx_rd32(cx, y + RB_RIGHT, &v));
        if (v == 0u) {
            RB_TRY(cxx_rd32(cx, y + RB_LEFT, &x));
        } else {
            RB_TRY(cxx_rd32(cx, y + RB_RIGHT, &y));
            for (;;) {
                RB_TRY(cxx_rd32(cx, y + RB_LEFT, &v));
                if (v == 0u) {
                    break;
                }
                y = v;
            }
            RB_TRY(cxx_rd32(cx, y + RB_RIGHT, &x));
        }
    }
    if (y != z) {
        uint32_t z_left, z_right, z_parent, y_parent;
        RB_TRY(cxx_rd32(cx, z + RB_LEFT, &z_left));
        RB_TRY(cxx_wr32(cx, z_left + RB_PARENT, y));
        RB_TRY(cxx_wr32(cx, y + RB_LEFT, z_left));
        RB_TRY(cxx_rd32(cx, z + RB_RIGHT, &z_right));
        if (y != z_right) {
            RB_TRY(cxx_rd32(cx, y + RB_PARENT, &y_parent));
            x_parent = y_parent;
            if (x != 0u) {
                RB_TRY(cxx_wr32(cx, x + RB_PARENT, y_parent));
            }
            RB_TRY(cxx_wr32(cx, y_parent + RB_LEFT, x));
            RB_TRY(cxx_wr32(cx, y + RB_RIGHT, z_right));
            RB_TRY(cxx_wr32(cx, z_right + RB_PARENT, y));
        } else {
            x_parent = y;
        }
        RB_TRY(cxx_rd32(cx, z + RB_PARENT, &z_parent));
        RB_TRY(cxx_rd32(cx, root_slot, &v));
        if (v == z) {
            RB_TRY(cxx_wr32(cx, root_slot, y));
        } else {
            RB_TRY(cxx_rd32(cx, z_parent + RB_LEFT, &v));
            if (v == z) {
                RB_TRY(cxx_wr32(cx, z_parent + RB_LEFT, y));
            } else {
                RB_TRY(cxx_wr32(cx, z_parent + RB_RIGHT, y));
            }
        }
        RB_TRY(cxx_wr32(cx, y + RB_PARENT, z_parent));
        RB_TRY(cxx_rd32(cx, y + RB_COLOR, &v));
        RB_TRY(cxx_rd32(cx, z + RB_COLOR, &c));
        RB_TRY(cxx_wr32(cx, y + RB_COLOR, c));
        RB_TRY(cxx_wr32(cx, z + RB_COLOR, v));
        y = z;
    } else {
        uint32_t z_parent;
        RB_TRY(cxx_rd32(cx, z + RB_PARENT, &z_parent));
        x_parent = z_parent;
        if (x != 0u) {
            RB_TRY(cxx_wr32(cx, x + RB_PARENT, z_parent));
        }
        RB_TRY(cxx_rd32(cx, root_slot, &v));
        if (v == z) {
            RB_TRY(cxx_wr32(cx, root_slot, x));
        } else {
            RB_TRY(cxx_rd32(cx, z_parent + RB_LEFT, &v));
            if (v == z) {
                RB_TRY(cxx_wr32(cx, z_parent + RB_LEFT, x));
            } else {
                RB_TRY(cxx_wr32(cx, z_parent + RB_RIGHT, x));
            }
        }
        RB_TRY(cxx_rd32(cx, left_slot, &v));
        if (v == z) {
            RB_TRY(cxx_rd32(cx, z + RB_RIGHT, &v));
            if (v == 0u) {
                RB_TRY(cxx_wr32(cx, left_slot, z_parent));
            } else {
                uint32_t m = x;
                RB_TRY(cxx_rd32(cx, m + RB_LEFT, &v));
                while (v != 0u) {
                    m = v;
                    RB_TRY(cxx_rd32(cx, m + RB_LEFT, &v));
                }
                RB_TRY(cxx_wr32(cx, left_slot, m));
            }
        }
        RB_TRY(cxx_rd32(cx, right_slot, &v));
        if (v == z) {
            RB_TRY(cxx_rd32(cx, z + RB_LEFT, &v));
            if (v == 0u) {
                RB_TRY(cxx_wr32(cx, right_slot, z_parent));
            } else {
                uint32_t m = x;
                RB_TRY(cxx_rd32(cx, m + RB_RIGHT, &v));
                while (v != 0u) {
                    m = v;
                    RB_TRY(cxx_rd32(cx, m + RB_RIGHT, &v));
                }
                RB_TRY(cxx_wr32(cx, right_slot, m));
            }
        }
    }
    RB_TRY(cxx_rd32(cx, y + RB_COLOR, &v));
    if (v != RB_RED) {
        RB_TRY(cxx_rd32(cx, root_slot, &root));
        while (x != root) {
            if (x != 0u) {
                RB_TRY(cxx_rd32(cx, x + RB_COLOR, &c));
                if (c != RB_BLACK) {
                    break;
                }
            }
            RB_TRY(cxx_rd32(cx, x_parent + RB_LEFT, &v));
            if (x == v) {
                RB_TRY(cxx_rd32(cx, x_parent + RB_RIGHT, &w));
                RB_TRY(cxx_rd32(cx, w + RB_COLOR, &c));
                if (c == RB_RED) {
                    RB_TRY(cxx_wr32(cx, w + RB_COLOR, RB_BLACK));
                    RB_TRY(cxx_wr32(cx, x_parent + RB_COLOR, RB_RED));
                    RB_TRY(rb_rotate_left(cx, x_parent, header));
                    RB_TRY(cxx_rd32(cx, x_parent + RB_RIGHT, &w));
                }
                RB_TRY(cxx_rd32(cx, w + RB_LEFT, &wl));
                RB_TRY(cxx_rd32(cx, w + RB_RIGHT, &wr));
                if ((wl == 0u || (cxx_rd32(cx, wl + RB_COLOR, &c), c == RB_BLACK)) &&
                    (wr == 0u || (cxx_rd32(cx, wr + RB_COLOR, &c), c == RB_BLACK))) {
                    RB_TRY(cxx_wr32(cx, w + RB_COLOR, RB_RED));
                    x = x_parent;
                    RB_TRY(cxx_rd32(cx, x_parent + RB_PARENT, &x_parent));
                } else {
                    if (wr != 0u) {
                        RB_TRY(cxx_rd32(cx, wr + RB_COLOR, &c));
                    }
                    if (wr == 0u || c == RB_BLACK) {
                        if (wl != 0u) {
                            RB_TRY(cxx_wr32(cx, wl + RB_COLOR, RB_BLACK));
                        }
                        RB_TRY(cxx_wr32(cx, w + RB_COLOR, RB_RED));
                        RB_TRY(rb_rotate_right(cx, w, header));
                        RB_TRY(cxx_rd32(cx, x_parent + RB_RIGHT, &w));
                    }
                    RB_TRY(cxx_rd32(cx, x_parent + RB_COLOR, &c));
                    RB_TRY(cxx_wr32(cx, w + RB_COLOR, c));
                    RB_TRY(cxx_wr32(cx, x_parent + RB_COLOR, RB_BLACK));
                    RB_TRY(cxx_rd32(cx, w + RB_RIGHT, &wr));
                    if (wr != 0u) {
                        RB_TRY(cxx_wr32(cx, wr + RB_COLOR, RB_BLACK));
                    }
                    RB_TRY(rb_rotate_left(cx, x_parent, header));
                    break;
                }
            } else {
                RB_TRY(cxx_rd32(cx, x_parent + RB_LEFT, &w));
                RB_TRY(cxx_rd32(cx, w + RB_COLOR, &c));
                if (c == RB_RED) {
                    RB_TRY(cxx_wr32(cx, w + RB_COLOR, RB_BLACK));
                    RB_TRY(cxx_wr32(cx, x_parent + RB_COLOR, RB_RED));
                    RB_TRY(rb_rotate_right(cx, x_parent, header));
                    RB_TRY(cxx_rd32(cx, x_parent + RB_LEFT, &w));
                }
                RB_TRY(cxx_rd32(cx, w + RB_LEFT, &wl));
                RB_TRY(cxx_rd32(cx, w + RB_RIGHT, &wr));
                if ((wr == 0u || (cxx_rd32(cx, wr + RB_COLOR, &c), c == RB_BLACK)) &&
                    (wl == 0u || (cxx_rd32(cx, wl + RB_COLOR, &c), c == RB_BLACK))) {
                    RB_TRY(cxx_wr32(cx, w + RB_COLOR, RB_RED));
                    x = x_parent;
                    RB_TRY(cxx_rd32(cx, x_parent + RB_PARENT, &x_parent));
                } else {
                    if (wl != 0u) {
                        RB_TRY(cxx_rd32(cx, wl + RB_COLOR, &c));
                    }
                    if (wl == 0u || c == RB_BLACK) {
                        if (wr != 0u) {
                            RB_TRY(cxx_wr32(cx, wr + RB_COLOR, RB_BLACK));
                        }
                        RB_TRY(cxx_wr32(cx, w + RB_COLOR, RB_RED));
                        RB_TRY(rb_rotate_left(cx, w, header));
                        RB_TRY(cxx_rd32(cx, x_parent + RB_LEFT, &w));
                    }
                    RB_TRY(cxx_rd32(cx, x_parent + RB_COLOR, &c));
                    RB_TRY(cxx_wr32(cx, w + RB_COLOR, c));
                    RB_TRY(cxx_wr32(cx, x_parent + RB_COLOR, RB_BLACK));
                    RB_TRY(cxx_rd32(cx, w + RB_LEFT, &wl));
                    if (wl != 0u) {
                        RB_TRY(cxx_wr32(cx, wl + RB_COLOR, RB_BLACK));
                    }
                    RB_TRY(rb_rotate_right(cx, x_parent, header));
                    break;
                }
            }
            RB_TRY(cxx_rd32(cx, root_slot, &root));
        }
        if (x != 0u) {
            RB_TRY(cxx_wr32(cx, x + RB_COLOR, RB_BLACK));
        }
    }
    cpu->r[0] = y;
    return QS_OK;
}

/* ---- libstdc++ intrusive list node helpers ----------------------------- */

static int shim_list_hook(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t node = cpu->r[0], pos = cpu->r[1], prev;
    (void)mem;
    RB_TRY(cxx_rd32(cx, pos + 4u, &prev));
    RB_TRY(cxx_wr32(cx, node, pos));
    RB_TRY(cxx_wr32(cx, node + 4u, prev));
    RB_TRY(cxx_wr32(cx, prev, node));
    RB_TRY(cxx_wr32(cx, pos + 4u, node));
    return QS_OK;
}

static int shim_list_unhook(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t node = cpu->r[0], prev, nxt;
    (void)mem;
    RB_TRY(cxx_rd32(cx, node + 4u, &prev));
    RB_TRY(cxx_rd32(cx, node, &nxt));
    RB_TRY(cxx_wr32(cx, prev, nxt));
    RB_TRY(cxx_wr32(cx, nxt + 4u, prev));
    RB_TRY(cxx_wr32(cx, node, node));
    RB_TRY(cxx_wr32(cx, node + 4u, node));
    return QS_OK;
}

static int shim_list_transfer(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t pos = cpu->r[0], first = cpu->r[1], last = cpu->r[2];
    uint32_t last_prev, first_prev, pos_prev;
    (void)mem;
    if (pos == last) {
        return QS_OK;
    }
    RB_TRY(cxx_rd32(cx, last + 4u, &last_prev));
    RB_TRY(cxx_rd32(cx, first + 4u, &first_prev));
    RB_TRY(cxx_rd32(cx, pos + 4u, &pos_prev));
    RB_TRY(cxx_wr32(cx, last_prev, pos));
    RB_TRY(cxx_wr32(cx, first_prev, last));
    RB_TRY(cxx_wr32(cx, pos_prev, first));
    RB_TRY(cxx_wr32(cx, pos + 4u, last_prev));
    RB_TRY(cxx_wr32(cx, last + 4u, first_prev));
    RB_TRY(cxx_wr32(cx, first + 4u, pos_prev));
    return QS_OK;
}

static int shim_list_swap(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t x = cpu->r[0], y = cpu->r[1];
    uint32_t nx, px, ny, py;
    int x_empty, y_empty;
    (void)mem;
    if (x == y) {
        return QS_OK;
    }
    RB_TRY(cxx_rd32(cx, x, &nx));
    RB_TRY(cxx_rd32(cx, x + 4u, &px));
    RB_TRY(cxx_rd32(cx, y, &ny));
    RB_TRY(cxx_rd32(cx, y + 4u, &py));
    x_empty = nx == x;
    y_empty = ny == y;
    if (x_empty && y_empty) {
        return QS_OK;
    }
    if (x_empty) {
        RB_TRY(cxx_wr32(cx, x, ny));
        RB_TRY(cxx_wr32(cx, x + 4u, py));
        RB_TRY(cxx_wr32(cx, ny + 4u, x));
        RB_TRY(cxx_wr32(cx, py, x));
        RB_TRY(cxx_wr32(cx, y, y));
        RB_TRY(cxx_wr32(cx, y + 4u, y));
        return QS_OK;
    }
    if (y_empty) {
        RB_TRY(cxx_wr32(cx, y, nx));
        RB_TRY(cxx_wr32(cx, y + 4u, px));
        RB_TRY(cxx_wr32(cx, nx + 4u, y));
        RB_TRY(cxx_wr32(cx, px, y));
        RB_TRY(cxx_wr32(cx, x, x));
        RB_TRY(cxx_wr32(cx, x + 4u, x));
        return QS_OK;
    }
    RB_TRY(cxx_wr32(cx, x, ny));
    RB_TRY(cxx_wr32(cx, x + 4u, py));
    RB_TRY(cxx_wr32(cx, y, nx));
    RB_TRY(cxx_wr32(cx, y + 4u, px));
    RB_TRY(cxx_wr32(cx, ny + 4u, x));
    RB_TRY(cxx_wr32(cx, py, x));
    RB_TRY(cxx_wr32(cx, nx + 4u, y));
    RB_TRY(cxx_wr32(cx, px, y));
    return QS_OK;
}

/* ---- iostream / stringstream shims ------------------------------------- */

static int stream_heap_alloc(QsCxx *cx, uint32_t size, uint32_t *out) {
    int err = 0;
    if (cx->heap == NULL) {
        return QS_ERR_ARG;
    }
    *out = qs_heap_alloc(cx->heap, size, 8u, &err);
    return *out != 0u ? QS_OK : (err != 0 ? err : QS_ERR_NOMEM);
}

#define QS_CXX_IOS_OFF 0x80u

static QsCxxStream *stream_find(QsCxx *cx, uint32_t ptr) {
    uint32_t i;
    if (ptr == 0u) {
        return NULL;
    }
    for (i = 0u; i < cx->stream_count; i++) {
        uint32_t base = cx->streams[i].base;
        if (ptr == base || ptr == base + QS_CXX_IOS_OFF) {
            return &cx->streams[i];
        }
        if (ptr > base && ptr <= base + 16u && ((ptr - base) & 3u) == 0u) {
            return &cx->streams[i];
        }
    }
    return NULL;
}

static int stream_reserve(QsCxx *cx, QsCxxStream *s, uint32_t add) {
    uint32_t need, cap;
    uint8_t *p;
    if (add > CXX_MAX - s->len) {
        snprintf(cx->error, sizeof cx->error, "stream buffer too large");
        return QS_ERR_RANGE;
    }
    need = s->len + add;
    if (need <= s->cap) {
        return QS_OK;
    }
    cap = s->cap != 0u ? s->cap : 64u;
    while (cap < need) {
        cap = cap > CXX_MAX / 2u ? need : cap * 2u;
    }
    p = (uint8_t *)realloc(s->buf, (size_t)cap);
    if (p == NULL) {
        return QS_ERR_NOMEM;
    }
    s->buf = p;
    s->cap = cap;
    return QS_OK;
}

static int stream_append(QsCxx *cx, QsCxxStream *s, const uint8_t *buf,
                         uint32_t len) {
    int st;
    if (len == 0u) {
        return QS_OK;
    }
    st = stream_reserve(cx, s, len);
    if (st != QS_OK) {
        return st;
    }
    memcpy(s->buf + s->len, buf, len);
    s->len += len;
    return QS_OK;
}

static int stream_assign(QsCxx *cx, QsCxxStream *s, const uint8_t *buf,
                         uint32_t len) {
    s->len = 0u;
    return stream_append(cx, s, buf, len);
}

static void stream_consume(QsCxxStream *s, uint32_t n) {
    if (n >= s->len) {
        s->len = 0u;
        return;
    }
    memmove(s->buf, s->buf + n, s->len - n);
    s->len -= n;
}

static int stream_register(QsCxx *cx, uint32_t base) {
    QsCxxStream *s = stream_find(cx, base);
    if (s != NULL) {
        s->len = 0u;
        return QS_OK;
    }
    if (cx->stream_count == cx->stream_cap) {
        uint32_t cap = cx->stream_cap == 0u ? 16u : cx->stream_cap * 2u;
        QsCxxStream *p = (QsCxxStream *)realloc(
            cx->streams, (size_t)cap * sizeof *p);
        if (p == NULL) {
            return QS_ERR_NOMEM;
        }
        cx->streams = p;
        cx->stream_cap = cap;
    }
    memset(&cx->streams[cx->stream_count], 0, sizeof cx->streams[0]);
    cx->streams[cx->stream_count].base = base;
    cx->stream_count++;
    return QS_OK;
}

static void stream_remove(QsCxx *cx, uint32_t base) {
    uint32_t i;
    for (i = 0u; i < cx->stream_count; i++) {
        if (cx->streams[i].base == base) {
            free(cx->streams[i].buf);
            cx->stream_count--;
            if (i != cx->stream_count) {
                cx->streams[i] = cx->streams[cx->stream_count];
            }
            return;
        }
    }
}

static int string_bytes(QsCxx *cx, uint32_t obj, uint8_t **buf,
                        uint32_t *len) {
    CxxStr s;
    int st = str_info(cx, obj, &s);
    *buf = NULL;
    *len = 0u;
    if (st == QS_OK) {
        st = str_payload(cx, &s, buf, len);
    }
    return st;
}

static int get_empty_rep(QsCxx *cx, uint32_t *data_out) {
    uint32_t base = 0u;
    int st;
    if (cx->empty_rep_data != 0u) {
        *data_out = cx->empty_rep_data;
        return QS_OK;
    }
    st = stream_heap_alloc(cx, 16u, &base);
    if (st != QS_OK) {
        return st;
    }
    st = cxx_wr32(cx, base, 0u);
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 4u, 0u);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 8u, CXX_NPOS);
    }
    if (st == QS_OK) {
        st = cxx_wr8(cx, base + 12u, 0u);
    }
    if (st != QS_OK) {
        return st;
    }
    cx->empty_rep_data = base + 12u;
    *data_out = cx->empty_rep_data;
    return QS_OK;
}

static int stream_append_guest(QsCxx *cx, uint32_t ptr, uint32_t src,
                               uint32_t count);

/* ---- libstdc++ stream virtual-call thunks ------------------------------ */
/* Guest inline libstdc++ headers call virtual methods on basic_filebuf /
 * basic_streambuf subobjects directly (for example pubsetbuf -> setbuf at
 * vtable slot 3 with this = ofstream+8). The libstdc++.6 vtable normally lives
 * in the system dylib, so the fake guest vtable points each slot at a small
 * registered host thunk (a 4-byte bx lr guest cell plus a dispatch entry).
 * Slot order follows libstdc++ basic_streambuf: 0/1 dtor, 2 imbue, 3 setbuf,
 * 4 seekoff, 5 seekpos, 6 sync, 7 showmanyc, 8 xsgetn, 9 underflow, 10 uflow,
 * 11 pbackfail, 12 xsputn, 13 overflow. */
#define QS_CXX_VCALL_SLOTS 14u

static QsCxx *g_cxx_vcall = NULL;

static void cxx_vcall_ret(QsCpu *cpu) {
    cpu->r[15] = cpu->r[14] & ~1u;
}

static void cxx_vcall_ret_zero(QsCpu *cpu) {
    cpu->r[0] = 0u;
    cpu->r[15] = cpu->r[14] & ~1u;
}

static void cxx_vcall_ret_eof(QsCpu *cpu) {
    cpu->r[0] = 0xFFFFFFFFu;
    cpu->r[15] = cpu->r[14] & ~1u;
}

static void cxx_vcall_seekfail(QsCpu *cpu) {
    if (g_cxx_vcall != NULL) {
        (void)qs_mem_write32(g_cxx_vcall->mem, cpu->r[0], 0xFFFFFFFFu);
        (void)qs_mem_write32(g_cxx_vcall->mem, cpu->r[0] + 4u, 0xFFFFFFFFu);
        (void)qs_mem_write32(g_cxx_vcall->mem, cpu->r[0] + 8u, 0u);
    }
    cpu->r[15] = cpu->r[14] & ~1u;
}

static void cxx_vcall_xsputn(QsCpu *cpu) {
    uint32_t n = cpu->r[2];
    if (g_cxx_vcall != NULL && n > 0u && n <= 0x10000000u) {
        (void)stream_append_guest(g_cxx_vcall, cpu->r[0], cpu->r[1], n);
    }
    cpu->r[0] = n;
    cpu->r[15] = cpu->r[14] & ~1u;
}

static void cxx_vcall_overflow(QsCpu *cpu) {
    uint32_t ch = cpu->r[1];
    if (ch != 0xFFFFFFFFu && g_cxx_vcall != NULL) {
        QsCxxStream *s = stream_find(g_cxx_vcall, cpu->r[0]);
        if (s != NULL) {
            uint8_t b = (uint8_t)(ch & 0xFFu);
            (void)stream_append(g_cxx_vcall, s, &b, 1u);
        }
        cpu->r[0] = ch;
    } else {
        cpu->r[0] = 0u;
    }
    cpu->r[15] = cpu->r[14] & ~1u;
}

static int make_vcall_thunk(QsCxx *cx, QsFn fn, uint32_t *out) {
    static const uint8_t bx_lr[4] = {0x70u, 0x47u, 0x00u, 0x00u};
    uint32_t va = 0u;
    int st;
    if (out == NULL || fn == NULL) {
        return QS_ERR_ARG;
    }
    st = stream_heap_alloc(cx, 4u, &va);
    if (st != QS_OK) {
        return st;
    }
    st = qs_mem_write(cx->mem, va, bx_lr, 4u);
    if (st != QS_OK) {
        return st;
    }
    if (cx->dispatch != NULL) {
        st = qs_dispatch_register(cx->dispatch, va, fn);
        if (st != QS_OK) {
            return st;
        }
    }
    *out = va | 1u;
    return QS_OK;
}

static const QsFn cxx_vcall_slots[QS_CXX_VCALL_SLOTS] = {
    cxx_vcall_ret,      /* 0: ~basic_streambuf (complete) */
    cxx_vcall_ret,      /* 1: ~basic_streambuf (deleting) */
    cxx_vcall_ret,      /* 2: imbue */
    cxx_vcall_ret,      /* 3: setbuf (r0 = this stays the return value) */
    cxx_vcall_seekfail, /* 4: seekoff */
    cxx_vcall_seekfail, /* 5: seekpos */
    cxx_vcall_ret_zero, /* 6: sync */
    cxx_vcall_ret_zero, /* 7: showmanyc */
    cxx_vcall_ret_zero, /* 8: xsgetn */
    cxx_vcall_ret_eof,  /* 9: underflow */
    cxx_vcall_ret_eof,  /* 10: uflow */
    cxx_vcall_ret_eof,  /* 11: pbackfail */
    cxx_vcall_xsputn,   /* 12: xsputn */
    cxx_vcall_overflow  /* 13: overflow */
};

static int build_fake_vtable(QsCxx *cx, int32_t vbase_off, uint32_t *out) {
    uint32_t base = 0u, vt = 0u, thunk = 0u, i;
    uint8_t zeros[128];
    int st;
    st = stream_heap_alloc(cx, (uint32_t)sizeof zeros, &base);
    if (st != QS_OK) {
        return st;
    }
    memset(zeros, 0, sizeof zeros);
    st = qs_mem_write(cx->mem, base, zeros, (uint32_t)sizeof zeros);
    if (st != QS_OK) {
        return st;
    }
    vt = base + 16u;
    /* Itanium ABI: virtual-base offset slot at vptr-12.  Guest inline
       libstdc++ code reads it to reach the virtual basic_ios subobject. */
    st = qs_mem_write32(cx->mem, vt - 12u, (uint32_t)vbase_off);
    if (st != QS_OK) {
        return st;
    }
    for (i = 0u; i < QS_CXX_VCALL_SLOTS; i++) {
        st = make_vcall_thunk(cx, cxx_vcall_slots[i], &thunk);
        if (st != QS_OK) {
            return st;
        }
        st = qs_mem_write32(cx->mem, vt + 4u * i, thunk);
        if (st != QS_OK) {
            return st;
        }
    }
    *out = vt;
    return QS_OK;
}

static int get_fake_vtable(QsCxx *cx, uint32_t *vtable_out) {
    int st;
    if (cx->fake_sstream_vtable != 0u) {
        *vtable_out = cx->fake_sstream_vtable;
        return QS_OK;
    }
    st = build_fake_vtable(cx, 0, &cx->fake_sstream_vtable);
    if (st == QS_OK) {
        *vtable_out = cx->fake_sstream_vtable;
    }
    return st;
}

static int get_sstream_vtables(QsCxx *cx, uint32_t *primary_out,
                               uint32_t *ostream_out) {
    int st;
    if (cx->fake_sstream_vt_ios == 0u) {
        st = build_fake_vtable(cx, (int32_t)QS_CXX_IOS_OFF,
                               &cx->fake_sstream_vt_ios);
        if (st != QS_OK) {
            return st;
        }
    }
    if (cx->fake_sstream_vt_ostream == 0u) {
        st = build_fake_vtable(cx, (int32_t)(QS_CXX_IOS_OFF - 8u),
                               &cx->fake_sstream_vt_ostream);
        if (st != QS_OK) {
            return st;
        }
    }
    *primary_out = cx->fake_sstream_vt_ios;
    *ostream_out = cx->fake_sstream_vt_ostream;
    return QS_OK;
}

/* Mirror the guest stringbuf buffer range into the basic_streambuf get/put
 * area pointers guest inline code reads directly.  The stringbuf subobject
 * starts at base+0x0c; its six pointers are in_beg/in_cur/in_end at
 * base+0x10/0x14/0x18 and out_beg/out_cur/out_end at base+0x1c/0x20/0x24
 * (libstdc++.6 layout, confirmed from the guest's own inline field setup). */
static int sstream_sync_buf(QsCxx *cx, uint32_t base) {
    uint32_t data = 0u, len = 0u;
    int st = qs_mem_read32(cx->mem, base + 0x30u, &data);
    if (st != QS_OK) {
        return st;
    }
    if (data >= 12u) {
        st = qs_mem_read32(cx->mem, data - 12u, &len);
        if (st != QS_OK) {
            return st;
        }
    }
    st = cxx_wr32(cx, base + 0x10u, data);
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 0x14u, data);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 0x18u, data + len);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 0x1cu, data);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 0x20u, data + len);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 0x24u, data + len);
    }
    return st;
}

static const char *const cxx_std_stream_symbols[] = {
    "__ZSt4cout", "__ZSt4cerr", "__ZSt4clog",
    "__ZSt5wcout", "__ZSt5wcerr", "__ZSt5wclog"
};

static int std_stream_lookup(const QsCxx *cx, uint32_t ptr,
                             uint32_t *base_out) {
    uint32_t i;
    if (cx == NULL || ptr == 0u) {
        return 0;
    }
    for (i = 0u; i < cx->std_stream_count; i++) {
        uint32_t base = cx->std_streams[i].addr;
        if (ptr == base || ptr == base + QS_CXX_IOS_OFF) {
            if (base_out != NULL) {
                *base_out = base;
            }
            return 1;
        }
    }
    return 0;
}

static int get_std_ostream_vtable(QsCxx *cx, uint32_t *vtable_out) {
    int st;
    if (cx->fake_std_ostream_vtable == 0u) {
        st = build_fake_vtable(cx, (int32_t)QS_CXX_IOS_OFF,
                               &cx->fake_std_ostream_vtable);
        if (st != QS_OK) {
            return st;
        }
    }
    *vtable_out = cx->fake_std_ostream_vtable;
    return QS_OK;
}

/* Initialize a standalone guest std::ostream object: primary vptr at +0 and a
 * fake basic_ios / ios_base block at +QS_CXX_IOS_OFF (same layout as the
 * stringstream model). The vtable carries the virtual-base offset at
 * [vptr-12] so guest inline code can compute basic_ios from the ostream. */
static int init_std_ostream_guest(QsCxx *cx, uint32_t base) {
    uint32_t vt = 0u, ios = base + QS_CXX_IOS_OFF;
    uint8_t zeros[0x100];
    int st = get_std_ostream_vtable(cx, &vt);
    if (st != QS_OK) {
        return st;
    }
    memset(zeros, 0, sizeof zeros);
    st = qs_mem_write(cx->mem, base, zeros, (uint32_t)sizeof zeros);
    if (st != QS_OK) {
        return st;
    }
    st = cxx_wr32(cx, base, vt);
    if (st == QS_OK) {
        st = cxx_wr32(cx, ios + 0u, vt);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, ios + 4u, 0u);          /* precision */
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, ios + 8u, 0u);          /* width */
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, ios + 0x0cu, 0x1002u);  /* skipws | dec */
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, ios + 0x10u, 0u);       /* exceptions */
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, ios + 0x14u, 0u);       /* iostate */
    }
    return st;
}

int qs_cxx_init_std_stream(QsCxx *cx, const char *symbol,
                           uint32_t *addr_out) {
    size_t i, n = sizeof cxx_std_stream_symbols /
                  sizeof cxx_std_stream_symbols[0];
    uint32_t base = 0u;
    int st;
    if (cx == NULL || symbol == NULL || addr_out == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < cx->std_stream_count; i++) {
        if (strcmp(cx->std_streams[i].symbol, symbol) == 0) {
            *addr_out = cx->std_streams[i].addr;
            return QS_OK;
        }
    }
    for (i = 0u; i < n; i++) {
        if (strcmp(symbol, cxx_std_stream_symbols[i]) == 0) {
            break;
        }
    }
    if (i == n) {
        return QS_ERR_NOT_FOUND;
    }
    if (cx->mem == NULL || cx->heap == NULL) {
        return QS_ERR_ARG;
    }
    if (cx->std_stream_count >= QS_CXX_STD_STREAM_MAX) {
        return QS_ERR_TOO_MANY;
    }
    st = stream_heap_alloc(cx, 0x100u, &base);
    if (st != QS_OK) {
        return st;
    }
    st = init_std_ostream_guest(cx, base);
    if (st != QS_OK) {
        (void)qs_heap_free(cx->heap, base);
        return st;
    }
    cx->std_streams[cx->std_stream_count].symbol = cxx_std_stream_symbols[i];
    cx->std_streams[cx->std_stream_count].addr = base;
    cx->std_stream_count++;
    *addr_out = base;
    return QS_OK;
}

static int init_sstream_guest(QsCxx *cx, uint32_t base) {
    uint32_t vtp = 0u, vto = 0u, empty = 0u, ios = base + QS_CXX_IOS_OFF;
    int st = get_sstream_vtables(cx, &vtp, &vto);
    if (st == QS_OK) {
        st = get_empty_rep(cx, &empty);
    }
    if (st != QS_OK) {
        return st;
    }
    /* Subobject vptrs: primary (istream/ostream at base) maps to basic_ios at
       base+0x80; the ostream subobject of basic_stringstream sits at base+8
       and its vtable carries a -8 vbase offset so both reach the same
       basic_ios.  base+4 and base+0x0c carry the shared thunk vtable for
       stringbuf virtual calls. */
    st = cxx_wr32(cx, base, vtp);
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 4u, vtp);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 8u, vto);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 0x0cu, vtp);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 0x30u, empty);
    }
    if (st == QS_OK) {
        st = sstream_sync_buf(cx, base);
    }
    if (st != QS_OK) {
        return st;
    }
    /* basic_ios / ios_base block at base+0x80 (libstdc++ layout offsets). */
    st = cxx_wr32(cx, ios + 0u, vtp);
    if (st == QS_OK) {
        st = cxx_wr32(cx, ios + 4u, 0u);          /* precision */
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, ios + 8u, 0u);          /* width */
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, ios + 0x0cu, 0x1002u);  /* skipws | dec */
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, ios + 0x10u, 0u);       /* exceptions */
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, ios + 0x14u, 0u);       /* iostate */
    }
    /* The guest stack object is 0xF0 bytes (the next local starts at
       base+0xF0).  Fields beyond base+0xEF belong to adjacent locals, not
       the stream object, so keep the initialised block inside it. */
    return st;
}

static QsCxxStream *stream_find_file(QsCxx *cx, uint32_t ptr) {
    uint32_t i;
    if (ptr == 0u) {
        return NULL;
    }
    for (i = 0u; i < cx->stream_count; i++) {
        uint32_t base = cx->streams[i].base;
        if (ptr == base || ptr == base + 0x54u) {
            return &cx->streams[i];
        }
    }
    return NULL;
}

static int cxx_read_cstr(QsCxx *cx, uint32_t addr, char *out, uint32_t cap) {
    uint32_t i;
    if (out == NULL || cap == 0u) {
        return QS_ERR_ARG;
    }
    out[0] = '\0';
    if (addr == 0u) {
        return QS_OK;
    }
    for (i = 0u; i + 1u < cap; i++) {
        uint32_t ch = 0u;
        int st = qs_mem_read8(cx->mem, addr + i, &ch);
        if (st != QS_OK) {
            return st;
        }
        out[i] = (char)(ch & 0xFFu);
        out[i + 1u] = '\0';
        if (ch == 0u) {
            break;
        }
    }
    return QS_OK;
}

static int init_fstream_guest(QsCxx *cx, uint32_t base) {
    uint32_t vt = 0u;
    int st = get_fake_vtable(cx, &vt);
    if (st != QS_OK) {
        return st;
    }
    st = cxx_wr32(cx, base, vt);
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 4u, vt);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 8u, vt);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 0x14u, 0u);
    }
    if (st == QS_OK) {
        st = cxx_wr32(cx, base + 0x54u, vt);
    }
    if (st == QS_OK) {
        st = stream_register(cx, base);
    }
    if (st == QS_OK) {
        QsCxxStream *s = stream_find(cx, base);
        if (s != NULL) {
            s->is_file = 1u;
        }
    }
    return st;
}

static int stream_or_state(QsCxx *cx, uint32_t ptr, uint32_t bits) {
    uint32_t base = 0u, v = 0u;
    QsCxxStream *s = stream_find(cx, ptr);
    int st;
    if (s != NULL) {
        base = s->base + QS_CXX_IOS_OFF;
    } else if (!std_stream_lookup(cx, ptr, &base)) {
        return QS_OK;
    } else {
        base += QS_CXX_IOS_OFF;
    }
    st = qs_mem_read8(cx->mem, base + 0x14u, &v);
    if (st != QS_OK) {
        return st;
    }
    return cxx_wr8(cx, base + 0x14u, (v | bits) & 0xFFu);
}

static int shim_sstream_ctor_mode(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    int st;
    (void)mem;
    st = init_sstream_guest(cx, cpu->r[0]);
    if (st == QS_OK) {
        st = stream_register(cx, cpu->r[0]);
    }
    return st;
}

static int shim_sstream_ctor_string(void *user, QsCpu *cpu,
                                    QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint8_t *buf = NULL;
    uint32_t len = 0u, base = cpu->r[0];
    QsCxxStream *s;
    int st;
    (void)mem;
    st = string_bytes(cx, cpu->r[1], &buf, &len);
    if (st == QS_OK) {
        st = init_sstream_guest(cx, base);
    }
    if (st == QS_OK) {
        st = stream_register(cx, base);
    }
    if (st == QS_OK) {
        s = stream_find(cx, base);
        if (s != NULL) {
            st = stream_assign(cx, s, buf, len);
        }
    }
    free(buf);
    return st;
}

static int shim_sstream_dtor(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    (void)mem;
    stream_remove(cx, cpu->r[0]);
    return QS_OK;
}

static int shim_fstream_ctor(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    (void)mem;
    return init_fstream_guest(cx, cpu->r[0]);
}

static void fstream_commit(QsCxx *cx, QsCxxStream *s) {
    int st;
    if (cx == NULL || s == NULL || cx->vfs == NULL || s->is_file == 0u ||
        s->file_open == 0u || (s->file_mode & 0x10u) == 0u) {
        return;
    }
    st = qs_vfs_mem_write(cx->vfs, s->file_path,
                          s->buf != NULL ? s->buf : (const uint8_t *)"",
                          s->len);
    if (getenv("QS_TRACE_FSTREAM") != NULL) {
        fprintf(stderr,
                "QS_FSTREAM write path=%s len=%u st=%d\n",
                s->file_path, (unsigned)s->len, st);
        fflush(stderr);
    }
}

static int fstream_open_common(QsCxx *cx, uint32_t base, uint32_t path_addr,
                               uint32_t mode) {
    QsCxxStream *s;
    char path[256];
    int st;
    if (stream_find(cx, base) == NULL) {
        st = init_fstream_guest(cx, base);
        if (st != QS_OK) {
            return st;
        }
    }
    s = stream_find(cx, base);
    if (s == NULL) {
        return QS_ERR_NOT_FOUND;
    }
    st = cxx_read_cstr(cx, path_addr, path, (uint32_t)sizeof path);
    if (st != QS_OK) {
        return st;
    }
    snprintf(s->file_path, sizeof s->file_path, "%s", path);
    s->file_mode = mode;
    s->file_open = 1u;
    s->len = 0u;
    if (cx->vfs != NULL && ((mode & 0x08u) != 0u || (mode & 0x01u) != 0u)) {
        uint8_t *fb = NULL;
        uint32_t fsize = 0u;
        if (qs_vfs_read(cx->vfs, s->file_path, &fb, &fsize) == QS_OK &&
            fsize > 0u && fsize <= CXX_MAX) {
            (void)stream_assign(cx, s, fb, fsize);
        }
        free(fb);
    }
    if (getenv("QS_TRACE_FSTREAM") != NULL) {
        fprintf(stderr, "QS_FSTREAM open base=0x%08x path=%s mode=0x%x\n",
                (unsigned)base, s->file_path, (unsigned)mode);
        fflush(stderr);
    }
    return QS_OK;
}

static int shim_ofstream_ctor_path(void *user, QsCpu *cpu,
                                   QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    int st;
    (void)mem;
    st = init_fstream_guest(cx, cpu->r[0]);
    if (st != QS_OK) {
        return st;
    }
    return fstream_open_common(cx, cpu->r[0], cpu->r[1], cpu->r[2]);
}

static int shim_ifstream_ctor_path(void *user, QsCpu *cpu,
                                   QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    int st;
    (void)mem;
    st = init_fstream_guest(cx, cpu->r[0]);
    if (st != QS_OK) {
        return st;
    }
    return fstream_open_common(cx, cpu->r[0], cpu->r[1], cpu->r[2]);
}

static int shim_ofstream_open(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    int st;
    (void)mem;
    st = fstream_open_common(cx, cpu->r[0], cpu->r[1], cpu->r[2]);
    return st;
}

static int shim_ifstream_open(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    (void)mem;
    return fstream_open_common(cx, cpu->r[0], cpu->r[1], cpu->r[2]);
}

static int shim_fstream_close(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    (void)mem;
    if (s != NULL) {
        fstream_commit(cx, s);
        if (getenv("QS_TRACE_FSTREAM") != NULL) {
            fprintf(stderr, "QS_FSTREAM close base=0x%08x path=%s len=%u\n",
                    (unsigned)s->base, s->file_path, (unsigned)s->len);
            fflush(stderr);
        }
        s->file_open = 0u;
    }
    return QS_OK;
}

static int shim_fstream_dtor(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    (void)mem;
    if (s != NULL) {
        fstream_commit(cx, s);
    }
    stream_remove(cx, cpu->r[0]);
    return QS_OK;
}

static int shim_fstream_is_open(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find_file(cx, cpu->r[0]);
    (void)mem;
    cpu->r[0] = (s != NULL && s->file_open != 0u) ? 1u : 0u;
    return QS_OK;
}

static int shim_ostream_flush(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    (void)mem;
    if (s != NULL) {
        fstream_commit(cx, s);
        if (getenv("QS_TRACE_FSTREAM") != NULL) {
            fprintf(stderr, "QS_FSTREAM flush base=0x%08x path=%s len=%u\n",
                    (unsigned)s->base, s->file_path, (unsigned)s->len);
            fflush(stderr);
        }
    } else if (std_stream_lookup(cx, cpu->r[0], NULL)) {
        cx->std_stream_flushes++;
    }
    return QS_OK;
}

static int shim_basic_ios_clear(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    uint32_t base = 0u;
    (void)mem;
    if (s != NULL) {
        return cxx_wr8(cx, s->base + QS_CXX_IOS_OFF + 0x14u,
                       cpu->r[1] & 0xFFu);
    }
    if (std_stream_lookup(cx, cpu->r[0], &base)) {
        return cxx_wr8(cx, base + QS_CXX_IOS_OFF + 0x14u,
                       cpu->r[1] & 0xFFu);
    }
    return QS_OK;
}

static int std_stream_state_bits(QsCxx *cx, uint32_t ptr, uint32_t *bits) {
    QsCxxStream *s = stream_find(cx, ptr);
    uint32_t base = 0u;
    if (s != NULL) {
        base = s->base + QS_CXX_IOS_OFF;
    } else if (!std_stream_lookup(cx, ptr, &base)) {
        return QS_ERR_NOT_FOUND;
    } else {
        base += QS_CXX_IOS_OFF;
    }
    return qs_mem_read8(cx->mem, base + 0x14u, bits);
}

static int shim_basic_ios_good(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t bits = 0u;
    (void)mem;
    cpu->r[0] = (std_stream_state_bits((QsCxx *)user, cpu->r[0], &bits) == QS_OK &&
                 bits == 0u)
                    ? 1u
                    : 0u;
    return QS_OK;
}

static int shim_basic_ios_fail(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t bits = 0u;
    (void)mem;
    cpu->r[0] = (std_stream_state_bits((QsCxx *)user, cpu->r[0], &bits) == QS_OK &&
                 (bits & 6u) != 0u)
                    ? 1u
                    : 0u;
    return QS_OK;
}

static int shim_basic_ios_eof(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t bits = 0u;
    (void)mem;
    cpu->r[0] = (std_stream_state_bits((QsCxx *)user, cpu->r[0], &bits) == QS_OK &&
                 (bits & 2u) != 0u)
                    ? 1u
                    : 0u;
    return QS_OK;
}

static int shim_basic_ios_bad(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t bits = 0u;
    (void)mem;
    cpu->r[0] = (std_stream_state_bits((QsCxx *)user, cpu->r[0], &bits) == QS_OK &&
                 (bits & 4u) != 0u)
                    ? 1u
                    : 0u;
    return QS_OK;
}

static int stream_guest_string(QsCxx *cx, uint32_t ptr, uint32_t *obj_out) {
    QsCxxStream *s = stream_find(cx, ptr);
    uint32_t base = 0u, data = 0u, len = 0u;
    if (obj_out == NULL) {
        return QS_ERR_ARG;
    }
    if (s != NULL) {
        if (s->is_file != 0u) {
            return QS_ERR_NOT_FOUND;
        }
        *obj_out = s->base + 0x30u;
        return QS_OK;
    }
    if (ptr < 8u) {
        return QS_ERR_NOT_FOUND;
    }
    /* Guest code also constructs basic_stringstream inline (without the
       constructor import), so the stream is absent from cx->streams.  Its
       ostream subobject is at base+8 and the stringbuf _M_string object at
       base+0x30.  Update that guest std::string so inline stringbuf access
       (e.g. guest stringbuf::str) sees what __ostream_insert appended. */
    base = ptr - 8u;
    if (qs_mem_read32(cx->mem, base + 0x30u, &data) != QS_OK || data < 12u) {
        return QS_ERR_NOT_FOUND;
    }
    if (qs_mem_read32(cx->mem, data - 12u, &len) != QS_OK || len > CXX_MAX) {
        return QS_ERR_NOT_FOUND;
    }
    *obj_out = base + 0x30u;
    return QS_OK;
}

static int stream_append_guest(QsCxx *cx, uint32_t ptr, uint32_t src,
                               uint32_t count) {
    QsCxxStream *s = stream_find(cx, ptr);
    uint32_t obj = 0u;
    uint8_t *buf = NULL;
    int st;
    int is_std = std_stream_lookup(cx, ptr, NULL);
    if (src == 0u || count == 0u) {
        return QS_OK;
    }
    st = guest_bytes(cx, src, count, &buf);
    if (st != QS_OK) {
        return st;
    }
    if (is_std) {
        /* Standard output streams are console sinks: discard the bytes but
         * count them so the logging path succeeds without touching guest
         * stringstream state. */
        cx->std_stream_inserts++;
        cx->std_stream_bytes += count;
        free(buf);
        return QS_OK;
    }
    if (s != NULL) {
        st = stream_append(cx, s, buf, count);
        if (st == QS_OK && s->is_file == 0u &&
            stream_guest_string(cx, ptr, &obj) == QS_OK) {
            if (str_append_buf(cx, obj, buf, count) == QS_OK) {
                (void)sstream_sync_buf(cx, s->base);
            }
        }
    } else if (stream_guest_string(cx, ptr, &obj) == QS_OK && obj != 0u) {
        int gst;
        uint32_t base = ptr - 8u;
        gst = str_append_buf(cx, obj, buf, count);
        if (gst == QS_OK) {
            /* Keep the inline basic_streambuf put pointers pointing at the
               updated _M_string payload so guest inline str() sees the
               appended characters. */
            (void)sstream_sync_buf(cx, base);
        }
    }
    free(buf);
    return st;
}

static int stream_append_text(QsCxx *cx, uint32_t ptr, const char *text) {
    QsCxxStream *s = stream_find(cx, ptr);
    uint32_t len = (uint32_t)strlen(text);
    int st;
    if (len == 0u) {
        return QS_OK;
    }
    if (std_stream_lookup(cx, ptr, NULL)) {
        cx->std_stream_inserts++;
        cx->std_stream_bytes += len;
        return QS_OK;
    }
    if (s == NULL) {
        return QS_OK;
    }
    st = stream_append(cx, s, (const uint8_t *)text, len);
    if (st == QS_OK && s->is_file == 0u) {
        if (str_append_buf(cx, s->base + 0x30u, (const uint8_t *)text, len) ==
            QS_OK) {
            (void)sstream_sync_buf(cx, s->base);
        }
    }
    return st;
}

static int stream_append_number(QsCxx *cx, QsCpu *cpu, const char *text) {
    return stream_append_text(cx, cpu->r[0], text);
}

static int shim_ostream_insert(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return stream_append_guest((QsCxx *)user, cpu->r[0], cpu->r[1],
                               cpu->r[2]);
}

static int shim_ostream_int(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    char tmp[24];
    (void)mem;
    snprintf(tmp, sizeof tmp, "%d", (int)(int32_t)cpu->r[1]);
    return stream_append_number((QsCxx *)user, cpu, tmp);
}

static int shim_ostream_short(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    char tmp[24];
    int v = (int)(int16_t)(uint16_t)(cpu->r[1] & 0xFFFFu);
    (void)mem;
    snprintf(tmp, sizeof tmp, "%d", v);
    return stream_append_number((QsCxx *)user, cpu, tmp);
}

static int shim_ostream_uint(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    char tmp[24];
    (void)mem;
    snprintf(tmp, sizeof tmp, "%u", (unsigned)cpu->r[1]);
    return stream_append_number((QsCxx *)user, cpu, tmp);
}

static int shim_ostream_ulong(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    uint32_t value = cpu->r[1], flags = 0u, width = 0u, ios;
    uint32_t fillv = 0x20u;
    char digits[32], prefix[4];
    char out[1024];
    const char *basefmt = "%u";
    size_t plen = 0u, dlen, total, pad, pos = 0u;
    (void)mem;
    if (s == NULL) {
        return QS_OK;
    }
    ios = s->base + QS_CXX_IOS_OFF;
    (void)qs_mem_read32(cx->mem, ios + 0x0cu, &flags);
    (void)qs_mem_read32(cx->mem, ios + 8u, &width);
    if ((flags & 0x4au) == 0x8u) {
        basefmt = (flags & 0x4000u) != 0u ? "%X" : "%x";
        if ((flags & 0x200u) != 0u && value != 0u) {
            plen = 2u;
            prefix[0] = '0';
            prefix[1] = (flags & 0x4000u) != 0u ? 'X' : 'x';
        }
    } else if ((flags & 0x4au) == 0x40u) {
        basefmt = "%o";
        if ((flags & 0x200u) != 0u && value != 0u) {
            plen = 1u;
            prefix[0] = '0';
        }
    }
    snprintf(digits, sizeof digits, basefmt, (unsigned)value);
    dlen = strlen(digits);
    total = plen + dlen;
    if (width > total && width <= 256u) {
        pad = (size_t)width - total;
    } else {
        pad = 0u;
    }
    if (pad != 0u && (flags & 0x20u) == 0u) {
        while (pos < pad && pos + 1u < sizeof out) {
            out[pos++] = (char)(fillv & 0xFFu);
        }
    }
    if (pos + plen < sizeof out) {
        memcpy(out + pos, prefix, plen);
        pos += plen;
    }
    if (pos + dlen < sizeof out) {
        memcpy(out + pos, digits, dlen);
        pos += dlen;
    }
    if (pad != 0u && (flags & 0x20u) != 0u) {
        while (pos < total + pad && pos + 1u < sizeof out) {
            out[pos++] = (char)(fillv & 0xFFu);
        }
    }
    out[pos] = '\0';
    (void)qs_mem_write32(cx->mem, ios + 8u, 0u);
    return stream_append_text(cx, cpu->r[0], out);
}

static int shim_ostream_long(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    char tmp[24];
    (void)mem;
    snprintf(tmp, sizeof tmp, "%d", (int)(int32_t)cpu->r[1]);
    return stream_append_number((QsCxx *)user, cpu, tmp);
}

static int shim_stringbuf_str(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[1]);
    const uint8_t *data = NULL;
    uint32_t len = 0u;
    (void)mem;
    if (s != NULL && s->len != 0u) {
        data = s->buf;
        len = s->len;
    }
    return str_set(cx, cpu->r[0], data, len, len, 0);
}

static int shim_stringbuf_assign(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    uint8_t *buf = NULL;
    uint32_t len = 0u;
    int st;
    (void)mem;
    if (s == NULL) {
        return QS_OK;
    }
    st = string_bytes(cx, cpu->r[1], &buf, &len);
    if (st == QS_OK) {
        st = stream_assign(cx, s, buf, len);
        if (st == QS_OK && s->is_file == 0u) {
            (void)str_set(cx, s->base + 0x30u, buf, len, len, 0);
            (void)sstream_sync_buf(cx, s->base);
        }
    }
    free(buf);
    return st;
}

static int shim_streambuf_xsputn(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t count = cpu->r[2];
    int st = stream_append_guest((QsCxx *)user, cpu->r[0], cpu->r[1], count);
    (void)mem;
    cpu->r[0] = count;
    return st;
}

static int is_ws_byte(uint8_t ch) {
    return ch == 0x20u || ch == 0x09u || ch == 0x0Au || ch == 0x0Du ||
           ch == 0x0Bu || ch == 0x0Cu;
}

static uint32_t skip_ws(const uint8_t *data, uint32_t n, uint32_t i) {
    while (i < n && is_ws_byte(data[i])) {
        i++;
    }
    return i;
}

static int shim_istream_int(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    uint32_t ptr = cpu->r[0], out = cpu->r[1];
    (void)mem;
    if (s == NULL) {
        return QS_OK;
    }
    {
        const uint8_t *data = s->buf;
        uint32_t n = s->len, i = skip_ws(data, n, 0u);
        int neg = 0;
        uint32_t start, value = 0u;
        int st = QS_OK;
        if (i < n && (data[i] == '+' || data[i] == '-')) {
            neg = data[i] == '-';
            i++;
        }
        start = i;
        while (i < n && data[i] >= '0' && data[i] <= '9') {
            value = value * 10u + (uint32_t)(data[i] - '0');
            i++;
        }
        if (i > start) {
            if (out != 0u) {
                st = cxx_wr32(cx, out, neg ? (uint32_t)(0u - value) : value);
            }
            if (st == QS_OK) {
                stream_consume(s, i);
                if (s->len == 0u) {
                    st = stream_or_state(cx, ptr, 2u);
                }
            }
        } else {
            if (out != 0u) {
                st = cxx_wr32(cx, out, 0u);
            }
            if (st == QS_OK) {
                st = stream_or_state(cx, ptr, 4u | (i >= n ? 2u : 0u));
            }
        }
        return st;
    }
}

/* Parse a C++ formatted floating-point token matching the reference regex. */
static int parse_float_token(const uint8_t *data, uint32_t n, uint32_t i,
                             uint32_t *end_out, double *val_out) {
    uint32_t j = i, digits = 0u;
    char tmp[80];
    if (j < n && (data[j] == '+' || data[j] == '-')) {
        j++;
    }
    while (j < n && data[j] >= '0' && data[j] <= '9') {
        j++;
        digits++;
    }
    if (j < n && data[j] == '.') {
        j++;
        while (j < n && data[j] >= '0' && data[j] <= '9') {
            j++;
            digits++;
        }
    }
    if (digits == 0u) {
        return 0;
    }
    if (j < n && (data[j] == 'e' || data[j] == 'E')) {
        uint32_t m = j + 1u, ds;
        if (m < n && (data[m] == '+' || data[m] == '-')) {
            m++;
        }
        ds = m;
        while (m < n && data[m] >= '0' && data[m] <= '9') {
            m++;
        }
        if (m > ds) {
            j = m;
        }
    }
    if (j - i >= (uint32_t)sizeof tmp) {
        return 0;
    }
    memcpy(tmp, data + i, j - i);
    tmp[j - i] = 0;
    *val_out = strtod(tmp, NULL);
    *end_out = j;
    return 1;
}

static int write_le_bytes(QsCxx *cx, uint32_t addr, const uint8_t *bytes,
                          uint32_t n) {
    return qs_mem_write(cx->mem, addr, bytes, n) == QS_OK
               ? QS_OK
               : QS_ERR_UNMAPPED;
}

static int shim_istream_float_common(QsCxx *cx, QsCpu *cpu, int is_double) {
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    uint32_t ptr = cpu->r[0], out = cpu->r[1];
    if (s == NULL) {
        return QS_OK;
    }
    {
        const uint8_t *data = s->buf;
        uint32_t n = s->len, i = skip_ws(data, n, 0u);
        uint32_t end = 0u;
        double val = 0.0;
        uint32_t size = is_double ? 8u : 4u;
        int ok = parse_float_token(data, n, i, &end, &val);
        int st = QS_OK;
        uint8_t packed[8];
        memset(packed, 0, sizeof packed);
        if (ok) {
            if (is_double) {
                memcpy(packed, &val, 8u);
            } else {
                float f = (float)val;
                memcpy(packed, &f, 4u);
            }
        }
        if (out != 0u) {
            st = write_le_bytes(cx, out, packed, size);
        }
        if (st == QS_OK) {
            if (ok) {
                stream_consume(s, end);
                if (s->len == 0u) {
                    st = stream_or_state(cx, ptr, 2u);
                }
            } else {
                st = stream_or_state(cx, ptr, 4u | (i >= n ? 2u : 0u));
            }
        }
        return st;
    }
}

static int shim_istream_float(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return shim_istream_float_common((QsCxx *)user, cpu, 0);
}

static int shim_istream_double(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return shim_istream_float_common((QsCxx *)user, cpu, 1);
}

static int shim_istream_uchar(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    uint32_t ptr = cpu->r[0], out = cpu->r[1];
    (void)mem;
    if (s == NULL) {
        return QS_OK;
    }
    {
        const uint8_t *data = s->buf;
        uint32_t n = s->len, i = skip_ws(data, n, 0u);
        int st = QS_OK;
        if (i < n) {
            if (out != 0u) {
                st = cxx_wr32(cx, out, data[i]);
            }
            if (st == QS_OK) {
                stream_consume(s, i + 1u);
            }
            return st;
        }
        return stream_or_state(cx, ptr, 2u | 4u);
    }
}

static int shim_istream_string(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    uint32_t ptr = cpu->r[0], out = cpu->r[1];
    (void)mem;
    if (s == NULL) {
        return QS_OK;
    }
    {
        const uint8_t *data = s->buf;
        uint32_t n = s->len, i = skip_ws(data, n, 0u), start = i;
        int st;
        while (i < n && !is_ws_byte(data[i])) {
            i++;
        }
        st = str_set(cx, out, data + start, i - start, i - start, 1);
        if (st != QS_OK) {
            return st;
        }
        stream_consume(s, i);
        if (i == start) {
            return stream_or_state(cx, ptr, 2u | 4u);
        }
        if (s->len == 0u) {
            return stream_or_state(cx, ptr, 2u);
        }
        return QS_OK;
    }
}

static int shim_istream_getline_cstr(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    uint32_t ptr = cpu->r[0], dst = cpu->r[1];
    uint32_t count = cpu->r[2], delim = cpu->r[3] & 0xFFu;
    (void)mem;
    if (s == NULL) {
        return QS_OK;
    }
    {
        const uint8_t *data = s->buf;
        uint32_t n = s->len, limit, pos = 0u, k = 0u;
        uint8_t *chars;
        int orig_empty = n == 0u;
        uint32_t bits = 0u;
        int st = QS_OK;
        if (count >= 0x80000000u) {
            count = 0x7FFFFFFFu;
        }
        limit = count > 0u ? count - 1u : 0u;
        chars = (uint8_t *)malloc(n != 0u ? (size_t)n : 1u);
        if (chars == NULL) {
            return QS_ERR_NOMEM;
        }
        while (pos < n && k < limit && data[pos] != delim) {
            chars[k++] = data[pos++];
        }
        if (pos < n && data[pos] == delim) {
            pos++;
        }
        if (dst != 0u) {
            if (k != 0u) {
                st = write_le_bytes(cx, dst, chars, k);
            }
            if (st == QS_OK) {
                st = cxx_wr8(cx, dst + k, 0u);
            }
        }
        free(chars);
        if (st != QS_OK) {
            return st;
        }
        if (orig_empty) {
            bits = 6u;
        } else if (k >= limit && limit > 0u && pos < n && data[pos] != delim) {
            bits = 4u;
        } else if (pos >= n && (n == 0u || data[n - 1u] != delim)) {
            bits = 2u;
        }
        stream_consume(s, pos);
        if (bits != 0u) {
            return stream_or_state(cx, ptr, bits);
        }
        return QS_OK;
    }
}

static int shim_std_getline(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    uint32_t ptr = cpu->r[0], out = cpu->r[1];
    uint8_t delim = (uint8_t)(cpu->r[2] & 0xFFu);
    (void)mem;
    if (s == NULL) {
        return QS_OK;
    }
    {
        const uint8_t *data = s->buf;
        uint32_t n = s->len, consume, line_len;
        int found = 0;
        uint32_t i;
        int st;
        for (i = 0u; i < n; i++) {
            if (data[i] == delim) {
                found = 1;
                break;
            }
        }
        if (found) {
            line_len = i;
            consume = i + 1u;
        } else {
            line_len = n;
            consume = n;
        }
        st = str_set(cx, out, data, line_len, line_len, 1);
        if (st != QS_OK) {
            return st;
        }
        stream_consume(s, consume);
        if (!found) {
            return stream_or_state(cx, ptr, 2u | (n == 0u ? 4u : 0u));
        }
        return QS_OK;
    }
}

static int shim_basic_ios_widen(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    cpu->r[0] = cpu->r[1] & 0xFFu;
    return QS_OK;
}

static int shim_basic_ios_narrow(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    cpu->r[0] = cpu->r[1] & 0xFFu;
    return QS_OK;
}

/* ---- allocation, __cxa_*, ios/locale ----------------------------------- */

static uint32_t cxx_alloc(QsCxx *cx, uint32_t size, int *err) {
    *err = QS_OK;
    if (cx->heap == NULL) {
        *err = QS_ERR_ARG;
        return 0u;
    }
    if (size == 0u) {
        size = 1u;
    }
    return qs_heap_alloc(cx->heap, size, 8u, err);
}

static int shim_operator_new(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    int err = QS_OK;
    uint32_t p;
    (void)mem;
    p = cxx_alloc(cx, cpu->r[0], &err);
    if (p == 0u) {
        if (getenv("QS_TRACE_CXX_MEM") != NULL) {
            QsHeap *hp = cx != NULL ? cx->heap : NULL;
            fprintf(stderr,
                    "QS_CXX_ALLOC_FAIL req=%u st=%d heap=%08x size=%u next=%08x "
                    "grow_next=%08x limit=%08x allocs=%u frees=%u blocks=%u "
                    "freeblocks=%u live=%u large_next=%08x large_free=%u\n",
                    (unsigned)cpu->r[0], err,
                    hp != NULL ? (unsigned)hp->base : 0u,
                    hp != NULL ? (unsigned)hp->size : 0u,
                    hp != NULL ? (unsigned)hp->next : 0u,
                    hp != NULL ? (unsigned)hp->grow_next : 0u,
                    hp != NULL ? (unsigned)hp->grow_limit : 0u,
                    hp != NULL ? (unsigned)hp->alloc_calls : 0u,
                    hp != NULL ? (unsigned)hp->free_calls : 0u,
                    hp != NULL ? (unsigned)hp->block_count : 0u,
                    hp != NULL ? (unsigned)hp->free_count : 0u,
                    hp != NULL ? (unsigned)qs_heap_live_bytes(hp) : 0u,
                    hp != NULL ? (unsigned)hp->large_next : 0u,
                    hp != NULL ? (unsigned)hp->large_free_count : 0u);
            fflush(stderr);
        }
        return err != 0 ? err : QS_ERR_NOMEM;
    }
    if (getenv("QS_TRACE_CXX_MEM") != NULL && cpu->r[0] >= 0x100000u) {
        QsHeap *hp = cx != NULL ? cx->heap : NULL;
        fprintf(stderr, "QS_CXX_ALLOC_BIG req=%u addr=%08x grow_next=%08x live=%u blocks=%u large_next=%08x large_free=%u\n",
                (unsigned)cpu->r[0], (unsigned)p,
                hp != NULL ? (unsigned)hp->grow_next : 0u,
                hp != NULL ? (unsigned)qs_heap_live_bytes(hp) : 0u,
                hp != NULL ? (unsigned)hp->block_count : 0u,
                hp != NULL ? (unsigned)hp->large_next : 0u,
                hp != NULL ? (unsigned)hp->large_free_count : 0u);
        fflush(stderr);
    }
    cx->alloc_calls++;
    cpu->r[0] = p;
    return QS_OK;
}

static int shim_operator_new_nothrow(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    int err = QS_OK;
    uint32_t p;
    (void)mem;
    p = cxx_alloc(cx, cpu->r[0], &err);
    if (p != 0u) {
        cx->alloc_calls++;
    }
    cpu->r[0] = p;
    return QS_OK;
}

static int shim_operator_delete(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    (void)mem;
    if (cx->heap != NULL) {
        (void)qs_heap_free(cx->heap, cpu->r[0]);
        cx->free_calls++;
    }
    return QS_OK;
}

static int shim_guard_acquire(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t guard = cpu->r[0];
    uint32_t v = 0u;
    int st;
    (void)mem;
    if (guard == 0u) {
        cpu->r[0] = 0u;
        return QS_OK;
    }
    st = qs_mem_read8(cx->mem, guard, &v);
    if (st != QS_OK) {
        return st;
    }
    if (v == 0u) {
        st = cxx_wr8(cx, guard + 1u, 1u);
        if (st != QS_OK) {
            return st;
        }
        cpu->r[0] = 1u;
    } else {
        cpu->r[0] = 0u;
    }
    return QS_OK;
}

static int shim_guard_release(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t guard = cpu->r[0];
    int st;
    (void)mem;
    if (guard == 0u) {
        return QS_OK;
    }
    st = cxx_wr8(cx, guard, 1u);
    if (st == QS_OK) {
        st = cxx_wr8(cx, guard + 1u, 0u);
    }
    return st;
}

static int shim_guard_abort(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t guard = cpu->r[0];
    (void)mem;
    if (guard == 0u) {
        return QS_OK;
    }
    return cxx_wr8(cx, guard + 1u, 0u);
}

static int shim_cxa_atexit(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    (void)mem;
    if (cx->atexit_count == cx->atexit_cap) {
        uint32_t cap = cx->atexit_cap == 0u ? 16u : cx->atexit_cap * 2u;
        QsCxxAtexitEntry *p = (QsCxxAtexitEntry *)realloc(
            cx->atexit_entries, (size_t)cap * sizeof *p);
        if (p == NULL) {
            cpu->r[0] = 0xFFFFFFFFu;
            return QS_ERR_NOMEM;
        }
        cx->atexit_entries = p;
        cx->atexit_cap = cap;
    }
    cx->atexit_entries[cx->atexit_count].fn = cpu->r[0];
    cx->atexit_entries[cx->atexit_count].arg = cpu->r[1];
    cx->atexit_entries[cx->atexit_count].dso = cpu->r[2];
    cx->atexit_count++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_cxa_finalize(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_cxa_allocate_exception(void *user, QsCpu *cpu,
                                       QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    int err = QS_OK;
    uint32_t size = cpu->r[0];
    uint32_t p;
    (void)mem;
    if (size < 16u) {
        size = 16u;
    }
    p = cxx_alloc(cx, size, &err);
    if (p == 0u) {
        return err != 0 ? err : QS_ERR_NOMEM;
    }
    cpu->r[0] = p;
    return QS_OK;
}

static int shim_cxa_free_exception(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    (void)mem;
    if (cx->heap != NULL) {
        (void)qs_heap_free(cx->heap, cpu->r[0]);
    }
    return QS_OK;
}

static int shim_cxa_throw(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    int st;
    if (cx == NULL || cx->sjlj == NULL) {
        return QS_ERR_UNSUPPORTED;
    }
    if (getenv("QS_TRACE_SJ") != NULL) {
        fprintf(stderr, "QS_THROW tid=%d exc=0x%08x type=0x%08x lr=0x%08x\n",
                qs_threads_current(), (unsigned)cpu->r[0],
                (unsigned)cpu->r[1], (unsigned)cpu->r[14]);
        fflush(stderr);
    }
    st = qs_sjlj_guest_throw(cx->sjlj, cpu, mem, cpu->r[0], cpu->r[1]);
    if (getenv("QS_TRACE_SJ") != NULL) {
        fprintf(stderr, "QS_THROW_RET tid=%d st=%d\n", qs_threads_current(), st);
        fflush(stderr);
    }
    return st;
}

static int shim_cxa_begin_catch(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    (void)mem;
    if (cx != NULL && cx->sjlj != NULL) {
        return qs_sjlj_guest_begin_catch(cx->sjlj, cpu);
    }
    return QS_OK; /* return the exception pointer already in r0 */
}

static int shim_cxa_end_catch(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    (void)mem;
    if (cx != NULL && cx->sjlj != NULL) {
        qs_sjlj_guest_end_catch(cx->sjlj);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_cxa_rethrow(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    if (cx == NULL || cx->sjlj == NULL) {
        return QS_ERR_UNSUPPORTED;
    }
    if (getenv("QS_TRACE_SJ") != NULL) {
        fprintf(stderr, "QS_RETHROW tid=%d lr=0x%08x\n", qs_threads_current(),
                (unsigned)cpu->r[14]);
        fflush(stderr);
    }
    return qs_sjlj_guest_rethrow(cx->sjlj, cpu, mem);
}

static int shim_sync_with_stdio(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    cpu->r[0] = 1u;
    return QS_OK;
}

static int shim_exception_what(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    static const char text[] = "std::bad_alloc";
    (void)mem;
    if (cx->bad_alloc_text == 0u) {
        int err = QS_OK;
        uint32_t p = cxx_alloc(cx, (uint32_t)sizeof text, &err);
        if (p == 0u) {
            return err != 0 ? err : QS_ERR_NOMEM;
        }
        if (qs_mem_write(cx->mem, p, text, (uint32_t)sizeof text) != QS_OK) {
            (void)qs_heap_free(cx->heap, p);
            return QS_ERR_UNMAPPED;
        }
        cx->bad_alloc_text = p;
    }
    cpu->r[0] = cx->bad_alloc_text;
    return QS_OK;
}

static int shim_throw_bad_alloc(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)cpu;
    (void)mem;
    return QS_ERR_UNSUPPORTED;
}

static int shim_throw_length_error(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)cpu;
    (void)mem;
    /* std::length_error throw entry: explicit trap. Reached only on invalid
     * guest container growth; full type-info throw is pending. */
    return QS_ERR_RANGE;
}


/* ---- extended streams / locale / exception / file-stream shims --------- */

static int cxx_store_le(QsCxx *cx, uint32_t addr, uint64_t value, uint32_t n) {
    uint8_t b[8];
    uint32_t i;
    for (i = 0u; i < n; i++) {
        b[i] = (uint8_t)((value >> (8u * i)) & 0xFFu);
    }
    return qs_mem_write(cx->mem, addr, b, n) == QS_OK ? QS_OK : QS_ERR_UNMAPPED;
}

static int cxx_extract_int_common(QsCxx *cx, const QsCpu *cpu, int is_signed,
                                  uint32_t store_bits) {
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    uint32_t ptr = cpu->r[0], out = cpu->r[1];
    const uint8_t *data;
    uint32_t n, i, start;
    int neg = 0, st = QS_OK;
    uint64_t v = 0u;
    if (s == NULL) {
        return QS_OK;
    }
    data = s->buf;
    n = s->len;
    i = skip_ws(data, n, 0u);
    if (i < n && (data[i] == '+' || data[i] == '-')) {
        neg = is_signed && data[i] == '-';
        i++;
    }
    start = i;
    while (i < n && data[i] >= '0' && data[i] <= '9') {
        v = v * 10u + (uint64_t)(data[i] - '0');
        i++;
    }
    if (i > start) {
        if (neg) {
            v = (uint64_t)(0u - v);
        }
        if (store_bits == 1u) {
            v = v != 0u ? 1u : 0u;
        }
        if (out != 0u) {
            st = cxx_store_le(cx, out, v, store_bits);
        }
        if (st == QS_OK) {
            stream_consume(s, i);
            if (s->len == 0u) {
                st = stream_or_state(cx, ptr, 2u);
            }
        }
    } else {
        if (out != 0u) {
            st = cxx_store_le(cx, out, 0u, store_bits);
        }
        if (st == QS_OK) {
            st = stream_or_state(cx, ptr, 4u | (i >= n ? 2u : 0u));
        }
    }
    return st;
}

static int shim_istream_uint(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return cxx_extract_int_common((QsCxx *)user, cpu, 0, 4u);
}

static int shim_istream_short(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return cxx_extract_int_common((QsCxx *)user, cpu, 1, 2u);
}

static int shim_istream_bool(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return cxx_extract_int_common((QsCxx *)user, cpu, 1, 1u);
}

static int shim_istream_long(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return cxx_extract_int_common((QsCxx *)user, cpu, 1, 4u);
}

static int shim_istream_ll(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return cxx_extract_int_common((QsCxx *)user, cpu, 1, 8u);
}

static int shim_istream_ull(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return cxx_extract_int_common((QsCxx *)user, cpu, 0, 8u);
}

static int shim_ostream_double(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint64_t bits = ((uint64_t)cpu->r[3] << 32) | (uint64_t)cpu->r[2];
    double d;
    char tmp[64];
    (void)mem;
    memcpy(&d, &bits, 8u);
    snprintf(tmp, sizeof tmp, "%.6g", d);
    return stream_append_number(cx, cpu, tmp);
}

static int shim_ostream_bool(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return stream_append_number((QsCxx *)user, cpu,
                                cpu->r[1] != 0u ? "1" : "0");
}

static int shim_ostream_ll(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    int64_t v = (int64_t)(((uint64_t)cpu->r[3] << 32) | (uint64_t)cpu->r[2]);
    char tmp[48];
    (void)mem;
    snprintf(tmp, sizeof tmp, "%lld", (long long)v);
    return stream_append_number((QsCxx *)user, cpu, tmp);
}

static int shim_ostream_ull(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    uint64_t v = ((uint64_t)cpu->r[3] << 32) | (uint64_t)cpu->r[2];
    char tmp[48];
    (void)mem;
    snprintf(tmp, sizeof tmp, "%llu", (unsigned long long)v);
    return stream_append_number((QsCxx *)user, cpu, tmp);
}

static int shim_istream_read(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    uint32_t dst = cpu->r[1], count = cpu->r[2];
    (void)mem;
    if (s == NULL) {
        return QS_OK;
    }
    if (count > s->len) {
        count = s->len;
    }
    if (count != 0u) {
        int st = write_le_bytes(cx, dst, s->buf, count);
        if (st != QS_OK) {
            return st;
        }
        stream_consume(s, count);
    }
    if (s->len == 0u) {
        return stream_or_state(cx, cpu->r[0], 2u);
    }
    return QS_OK;
}

static int shim_ostream_write(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)mem;
    return stream_append_guest((QsCxx *)user, cpu->r[0], cpu->r[1],
                               cpu->r[2]);
}

static int shim_ostream_put(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    uint8_t ch = (uint8_t)(cpu->r[1] & 0xFFu);
    (void)mem;
    if (s == NULL) {
        if (std_stream_lookup(cx, cpu->r[0], NULL)) {
            cx->std_stream_puts++;
            cx->std_stream_bytes++;
        }
        return QS_OK;
    }
    return stream_append(cx, s, &ch, 1u);
}

static int shim_istream_seekg(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    QsCxxStream *s = stream_find(cx, cpu->r[0]);
    uint64_t pos = ((uint64_t)cpu->r[3] << 32) | (uint64_t)cpu->r[2];
    uint32_t dir = 0u;
    (void)mem;
    (void)stack_byte(cx, cpu, &dir);
    if (s != NULL) {
        if (dir == 0u && pos < (uint64_t)s->len) {
            stream_consume(s, (uint32_t)pos);
        } else if (dir == 2u) {
            s->len = 0u;
        }
    }
    return QS_OK;
}

static int shim_istream_tell(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    cpu->r[1] = 0u;
    return QS_OK;
}

/* Exception object layout: vptr at +0, message char* at +4. */
static int shim_exc_ctor_msg(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint32_t obj = cpu->r[0], msg_obj = cpu->r[1];
    CxxStr s;
    int st;
    (void)mem;
    if (obj == 0u) {
        return QS_ERR_ARG;
    }
    st = cxx_wr32(cx, obj + 4u, 0u);
    if (st != QS_OK) {
        return st;
    }
    if (msg_obj == 0u) {
        return QS_OK;
    }
    if (str_info(cx, msg_obj, &s) != QS_OK) {
        return QS_OK;
    }
    if (s.len > 4096u) {
        s.len = 4096u;
    }
    {
        int err = QS_OK;
        uint32_t p = cxx_alloc(cx, s.len + 1u, &err);
        if (p == 0u) {
            return err != 0 ? err : QS_ERR_NOMEM;
        }
        {
            uint8_t *tmp = (uint8_t *)malloc((size_t)s.len + 1u);
            if (tmp == NULL) {
                (void)qs_heap_free(cx->heap, p);
                return QS_ERR_NOMEM;
            }
            if (s.len != 0u) {
                st = qs_mem_read(cx->mem, s.data, tmp, s.len);
                if (st != QS_OK) {
                    free(tmp);
                    (void)qs_heap_free(cx->heap, p);
                    return st;
                }
            }
            tmp[s.len] = 0u;
            st = qs_mem_write(cx->mem, p, tmp, s.len + 1u) == QS_OK
                     ? QS_OK
                     : QS_ERR_UNMAPPED;
            free(tmp);
            if (st != QS_OK) {
                (void)qs_heap_free(cx->heap, p);
                return st;
            }
        }
        return cxx_wr32(cx, obj + 4u, p);
    }
}

static int shim_exc_what_msg(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    static const char fallback[] = "std::exception";
    uint32_t msg = 0u;
    (void)mem;
    if (cpu->r[0] != 0u) {
        (void)cxx_rd32(cx, cpu->r[0] + 4u, &msg);
    }
    if (msg == 0u) {
        int err = QS_OK;
        msg = cxx_alloc(cx, (uint32_t)sizeof fallback, &err);
        if (msg == 0u) {
            return err != 0 ? err : QS_ERR_NOMEM;
        }
        if (qs_mem_write(cx->mem, msg, fallback, (uint32_t)sizeof fallback) !=
            QS_OK) {
            return QS_ERR_UNMAPPED;
        }
    }
    cpu->r[0] = msg;
    return QS_OK;
}

static int shim_locale_classic(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsCxx *cx = (QsCxx *)user;
    uint8_t zeros[64];
    uint32_t p;
    int err = QS_OK;
    (void)mem;
    p = cxx_alloc(cx, (uint32_t)sizeof zeros, &err);
    if (p == 0u) {
        return err != 0 ? err : QS_ERR_NOMEM;
    }
    memset(zeros, 0, sizeof zeros);
    if (qs_mem_write(cx->mem, p, zeros, (uint32_t)sizeof zeros) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    cpu->r[0] = p;
    return QS_OK;
}

static int shim_use_facet(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    cpu->r[0] = cpu->r[1];
    return QS_OK;
}

static int shim_cxx_noop_ret0(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_cxx_trap_terminate(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    if (getenv("QS_TRACE_SJ") != NULL) {
        unsigned i;
        fprintf(stderr, "QS_TERMINATE tid=%d lr=0x%08x sp=0x%08x r0=0x%08x r1=0x%08x\n",
                qs_threads_current(), (unsigned)cpu->r[14],
                (unsigned)cpu->r[13], (unsigned)cpu->r[0],
                (unsigned)cpu->r[1]);
        fprintf(stderr, "QS_TERM_STACK");
        for (i = 0u; i < 24u && mem != NULL; i++) {
            uint32_t v = 0u;
            if (qs_mem_read32(mem, cpu->r[13] + i * 4u, &v) != QS_OK) {
                break;
            }
            fprintf(stderr, " %08x", (unsigned)v);
        }
        fprintf(stderr, "\n");
        fflush(stderr);
    }
    return QS_ERR_UNSUPPORTED;
}

static int shim_cxx_throw_range(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)cpu;
    (void)mem;
    return QS_ERR_RANGE;
}

static int shim_cxx_throw_logic(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)cpu;
    (void)mem;
    return QS_ERR_UNSUPPORTED;
}

static int shim_noop(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)cpu;
    (void)mem;
    return QS_OK;
}

/* ---- public API --------------------------------------------------------- */

void qs_cxx_init(QsCxx *cx, QsGuestMemory *mem, QsHeap *heap) {
    if (cx == NULL) {
        return;
    }
    memset(cx, 0, sizeof *cx);
    cx->mem = mem;
    cx->heap = heap;
}

void qs_cxx_set_sjlj(QsCxx *cx, struct QsSjLjManager *m) {
    if (cx != NULL) {
        cx->sjlj = m;
    }
}

void qs_cxx_set_vfs(QsCxx *cx, struct QsVfs *vfs) {
    if (cx != NULL) {
        cx->vfs = vfs;
    }
}

void qs_cxx_set_dispatch(QsCxx *cx, struct QsDispatch *d) {
    if (cx != NULL) {
        cx->dispatch = d;
        g_cxx_vcall = cx;
    }
}

void qs_cxx_destroy(QsCxx *cx) {
    if (cx == NULL) {
        return;
    }
    {
        uint32_t i;
        for (i = 0u; i < cx->stream_count; i++) {
            free(cx->streams[i].buf);
        }
    }
    free(cx->streams);
    free(cx->atexit_entries);
    memset(cx, 0, sizeof *cx);
}

int qs_cxx_register(QsImportBridge *b, QsCxx *cx) {
    struct Entry {
        const char *name;
        QsImportFn fn;
    };
    static const struct Entry entries[] = {
        {"__ZNSsC1EPKcRKSaIcE", shim_str_ctor_cstr},
        {"__ZNSsC1EPKcmRKSaIcE", shim_str_ctor_cstr_n},
        {"__ZNSsC1ERKSs", shim_str_ctor_copy},
        {"__ZNSsC1ERKSsmm", shim_str_ctor_range},
        {"__ZNSsC1EmcRKSaIcE", shim_str_ctor_fill},
        {"__ZNSsD1Ev", shim_str_dtor},
        {"__ZNSsD2Ev", shim_str_dtor},
        {"__ZNSs12_M_leak_hardEv", shim_str_leak_hard},
        {"__ZNSs6assignEPKcm", shim_str_assign_cstr},
        {"__ZNSs6assignERKSs", shim_str_assign_str},
        {"__ZNSs6appendEPKcm", shim_str_append_cstr},
        {"__ZNSs6appendERKSs", shim_str_append_str},
        {"__ZNSs6appendEmc", shim_str_append_fill},
        {"__ZNSs9push_backEc", shim_str_push_back},
        {"__ZNSs6insertEmPKcm", shim_str_insert_cstr},
        {"__ZNSs7replaceEmmPKcm", shim_str_replace_cstr},
        {"__ZNSs14_M_replace_auxEmmmc", shim_str_replace_aux},
        {"__ZNSs15_M_replace_safeEmmPKcm", shim_str_replace_cstr},
        {"__ZNSs9_M_mutateEmmm", shim_str_mutate},
        {"__ZNSs5eraseEmm", shim_str_erase},
        {"__ZNSs6resizeEmc", shim_str_resize},
        {"__ZNSs7reserveEm", shim_str_reserve},
        {"__ZNSs4swapERSs", shim_str_swap},
        {"__ZNSs2atEm", shim_str_at},
        {"__ZNSs4_Rep9_S_createEmmRKSaIcE", shim_str_rep_create},
        {"__ZNSs4_Rep10_M_destroyERKSaIcE", shim_str_rep_destroy},
        {"__ZNKSs7compareERKSs", shim_str_compare_str},
        {"__ZNKSs7compareEPKc", shim_str_compare_cstr},
        {"__ZNKSs7compareEmmPKc", shim_str_compare_range_cstr},
        {"__ZNKSs7compareEmmPKcm", shim_str_compare_range_cstr_n},
        {"__ZNKSs7compareEmmRKSs", shim_str_compare_range_str},
        {"__ZNKSs4findEPKcmm", shim_str_find_cstr},
        {"__ZNKSs4findEcm", shim_str_find_char},
        {"__ZNKSs5rfindEPKcmm", shim_str_rfind_cstr},
        {"__ZNKSs5rfindEcm", shim_str_rfind_char},
        {"__ZNKSs13find_first_ofEPKcmm", shim_str_find_first_of},
        {"__ZNKSs12find_last_ofEPKcmm", shim_str_find_last_of},
        {"__ZNKSs17find_first_not_ofEPKcmm", shim_str_find_first_not_of},
        {"__ZNKSs17find_first_not_ofEcm", shim_str_find_first_not_of_char},
        {"__ZNKSs16find_last_not_ofEPKcmm", shim_str_find_last_not_of},
        {"__ZNKSs16find_last_not_ofEcm", shim_str_find_last_not_of_char},
        {"__ZNKSs6substrEmm", shim_str_substr},
        {"__Znwm", shim_operator_new},
        {"__Znam", shim_operator_new},
        {"__ZnwmRKSt9nothrow_t", shim_operator_new_nothrow},
        {"__ZnamRKSt9nothrow_t", shim_operator_new_nothrow},
        {"__ZdlPv", shim_operator_delete},
        {"__ZdaPv", shim_operator_delete},
        {"__ZdlPvRKSt9nothrow_t", shim_operator_delete},
        {"___cxa_guard_acquire", shim_guard_acquire},
        {"___cxa_guard_release", shim_guard_release},
        {"___cxa_guard_abort", shim_guard_abort},
        {"___cxa_atexit", shim_cxa_atexit},
        {"___cxa_finalize", shim_cxa_finalize},
        {"___cxa_allocate_exception", shim_cxa_allocate_exception},
        {"___cxa_free_exception", shim_cxa_free_exception},
        {"___cxa_throw", shim_cxa_throw},
        {"___cxa_begin_catch", shim_cxa_begin_catch},
        {"___cxa_end_catch", shim_cxa_end_catch},
        {"___cxa_rethrow", shim_cxa_rethrow},
        {"___cxa_call_unexpected", shim_cxa_rethrow},
        {"___cxa_pure_virtual", shim_cxa_rethrow},
        {"__ZNSt8ios_base4InitC1Ev", shim_noop},
        {"__ZNSt8ios_base4InitD1Ev", shim_noop},
        {"__ZNSt8ios_base4InitC2Ev", shim_noop},
        {"__ZNSt8ios_base4InitD2Ev", shim_noop},
        {"__ZNSt8ios_baseC2Ev", shim_noop},
        {"__ZNSt8ios_baseD2Ev", shim_noop},
        {"__ZNSt6localeC1Ev", shim_noop},
        {"__ZNSt6localeC2Ev", shim_noop},
        {"__ZNSt6localeD1Ev", shim_noop},
        {"__ZNSt6localeD2Ev", shim_noop},
        {"__ZNSt8ios_base15sync_with_stdioEb", shim_sync_with_stdio},
        {"__ZNSt9bad_allocD1Ev", shim_noop},
        {"__ZNSt9bad_allocD2Ev", shim_noop},
        {"__ZNSt13bad_exceptionD2Ev", shim_noop},
        {"__ZNSt9exceptionD2Ev", shim_noop},
        {"__ZNKSt9bad_alloc4whatEv", shim_exception_what},
        {"__ZSt17__throw_bad_allocv", shim_throw_bad_alloc},
        {"__ZSt20__throw_length_errorPKc", shim_throw_length_error},
        {"__ZNSbIwSt11char_traitsIwESaIwEE4_Rep10_M_destroyERKS1_",
         shim_wrep_destroy},
        {"__ZNSbIwSt11char_traitsIwESaIwEE6assignERKS2_", shim_wassign},
        {"__ZNSbIwSt11char_traitsIwESaIwEE9_M_mutateEmmm", shim_wmutate},
        {"__ZNSbIwSt11char_traitsIwESaIwEE9push_backEw", shim_wpush_back},
        {"__ZNSbIwSt11char_traitsIwESaIwEEC1ERKS2_", shim_wctor_copy},
        {"__ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_",
         shim_rb_insert},
        {"__ZSt28_Rb_tree_rebalance_for_erasePSt18_Rb_tree_node_baseRS_",
         shim_rb_erase},
        {"__ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base", shim_rb_increment},
        {"__ZSt18_Rb_tree_incrementPKSt18_Rb_tree_node_base",
         shim_rb_increment},
        {"__ZSt18_Rb_tree_decrementPSt18_Rb_tree_node_base", shim_rb_decrement},
        {"__ZSt18_Rb_tree_decrementPKSt18_Rb_tree_node_base",
         shim_rb_decrement},
        {"__ZNSt15_List_node_base4hookEPS_", shim_list_hook},
        {"__ZNSt15_List_node_base6unhookEv", shim_list_unhook},
        {"__ZNSt15_List_node_base8transferEPS_S0_", shim_list_transfer},
        {"__ZNSt15_List_node_base4swapERS_S0_", shim_list_swap},
        {"__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEEC1ESt13_Ios_Openmode",
         shim_sstream_ctor_mode},
        {"__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEEC1ERKSsSt13_Ios_Openmode",
         shim_sstream_ctor_string},
        {"__ZNSt19basic_istringstreamIcSt11char_traitsIcESaIcEEC1ERKSsSt13_Ios_Openmode",
         shim_sstream_ctor_string},
        {"__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEEC1ESt13_Ios_Openmode",
         shim_sstream_ctor_mode},
        {"__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEED1Ev",
         shim_sstream_dtor},
        {"__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEED2Ev",
         shim_sstream_dtor},
        {"__ZNSt19basic_istringstreamIcSt11char_traitsIcESaIcEED1Ev",
         shim_sstream_dtor},
        {"__ZNSt19basic_istringstreamIcSt11char_traitsIcESaIcEED2Ev",
         shim_sstream_dtor},
        {"__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEED1Ev",
         shim_sstream_dtor},
        {"__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEED2Ev",
         shim_sstream_dtor},
        {"__ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i",
         shim_ostream_insert},
        {"__ZNSolsEi", shim_ostream_int},
        {"__ZNSolsEs", shim_ostream_short},
        {"__ZNSo9_M_insertImEERSoT_", shim_ostream_ulong},
        {"__ZNSo9_M_insertIjEERSoT_", shim_ostream_uint},
        {"__ZNSo9_M_insertIlEERSoT_", shim_ostream_long},
        {"__ZNSo9_M_insertIiEERSoT_", shim_ostream_int},
        {"__ZNKSt15basic_stringbufIcSt11char_traitsIcESaIcEE3strEv",
         shim_stringbuf_str},
        {"__ZNSt15basic_stringbufIcSt11char_traitsIcESaIcEE3strERKSs",
         shim_stringbuf_assign},
        {"__ZNSt15basic_streambufIcSt11char_traitsIcEE6xsputnEPKci",
         shim_streambuf_xsputn},
        {"__ZNSirsERi", shim_istream_int},
        {"__ZNSi10_M_extractIiEERSiRT_", shim_istream_int},
        {"__ZNSi10_M_extractIfEERSiRT_", shim_istream_float},
        {"__ZNSi10_M_extractIdEERSiRT_", shim_istream_double},
        {"__ZStrsIcSt11char_traitsIcEERSt13basic_istreamIT_T0_ES6_RS3_",
         shim_istream_uchar},
        {"__ZStrsIcSt11char_traitsIcESaIcEERSt13basic_istreamIT_T0_ES7_RSbIS4_S5_T1_E",
         shim_istream_string},
        {"__ZNSi7getlineEPcic", shim_istream_getline_cstr},
        {"__ZSt7getlineIcSt11char_traitsIcESaIcEERSt13basic_istreamIT_T0_ES7_RSbIS4_S5_T1_ES4_",
         shim_std_getline},
        {"__ZNKSt9basic_iosIcSt11char_traitsIcEE5widenEc", shim_basic_ios_widen},
        {"__ZNKSt9basic_iosIcSt11char_traitsIcEE6narrowEcc",
         shim_basic_ios_narrow},
        {"__ZNSdC2EPSt15basic_streambufIcSt11char_traitsIcEE", shim_noop},
        {"__ZNSiC1EPSt15basic_streambufIcSt11char_traitsIcEE", shim_noop},
        {"__ZNSoC1EPSt15basic_streambufIcSt11char_traitsIcEE", shim_noop},
        {"__ZNSolsEPSt15basic_streambufIcSt11char_traitsIcEE", shim_noop},
        {"__ZNSt9basic_iosIcSt11char_traitsIcEE4initEPSt15basic_streambufIcS1_E",
         shim_noop},
        {"__ZNSt9basic_iosIcSt11char_traitsIcEE5clearESt12_Ios_Iostate",
         shim_basic_ios_clear},
        {"__ZNSt9basic_iosIcSt11char_traitsIcEE5imbueERKSt6locale", shim_noop},
        {"__ZNSi10_M_extractIjEERSiRT_", shim_istream_uint},
        {"__ZNSi10_M_extractItEERSiRT_", shim_istream_short},
        {"__ZNSi10_M_extractIbEERSiRT_", shim_istream_bool},
        {"__ZNSi10_M_extractIlEERSiRT_", shim_istream_long},
        {"__ZNSi10_M_extractIxEERSiRT_", shim_istream_ll},
        {"__ZNSi10_M_extractIyEERSiRT_", shim_istream_ull},
        {"__ZNSo9_M_insertIdEERSoT_", shim_ostream_double},
        {"__ZNSo9_M_insertIbEERSoT_", shim_ostream_bool},
        {"__ZNSo9_M_insertIxEERSoT_", shim_ostream_ll},
        {"__ZNSo9_M_insertIyEERSoT_", shim_ostream_ull},
        {"__ZNSi4readEPci", shim_istream_read},
        {"__ZNSo5writeEPKci", shim_ostream_write},
        {"__ZNSo3putEc", shim_ostream_put},
        {"__ZNSo5flushEv", shim_ostream_flush},
        {"__ZNSo5seekpExSt12_Ios_Seekdir", shim_istream_seekg},
        {"__ZNSi5seekgExSt12_Ios_Seekdir", shim_istream_seekg},
        {"__ZNSi5tellgEv", shim_istream_tell},
        {"__ZNSo5tellpEv", shim_istream_tell},
        {"__ZNSt15basic_stringbufIcSt11char_traitsIcESaIcEE7_M_syncEPcmm",
         shim_noop},
        {"__ZNSt15basic_streambufIcSt11char_traitsIcEE4syncEv", shim_cxx_noop_ret0},
        {"__ZNSt15basic_streambufIcSt11char_traitsIcEE5imbueERKSt6locale",
         shim_noop},
        {"__ZNSt15basic_streambufIcSt11char_traitsIcEE5uflowEv",
         shim_cxx_noop_ret0},
        {"__ZNSt15basic_streambufIcSt11char_traitsIcEE6setbufEPci", shim_noop},
        {"__ZNSt15basic_streambufIcSt11char_traitsIcEE6xsgetnEPci",
         shim_cxx_noop_ret0},
        {"__ZNSt15basic_streambufIcSt11char_traitsIcEE7seekoffExSt12_Ios_SeekdirSt13_Ios_Openmode",
         shim_cxx_noop_ret0},
        {"__ZNSt15basic_streambufIcSt11char_traitsIcEE7seekposESt4fposI11__mbstate_tESt13_Ios_Openmode",
         shim_cxx_noop_ret0},
        {"__ZNSt15basic_streambufIcSt11char_traitsIcEE9pbackfailEi",
         shim_cxx_noop_ret0},
        {"__ZNSt15basic_streambufIcSt11char_traitsIcEE9showmanycEv",
         shim_cxx_noop_ret0},
        {"__ZNSt15basic_streambufIcSt11char_traitsIcEED0Ev", shim_noop},
        {"__ZNSt15basic_streambufIcSt11char_traitsIcEED1Ev", shim_noop},
        {"__ZNSt15basic_streambufIcSt11char_traitsIcEED2Ev", shim_noop},
        {"__ZNSt6localeC1ERKS_", shim_noop},
        {"__ZNSt6localeC2ERKS_", shim_noop},
        {"__ZNSt6localeaSERKS_", shim_noop},
        {"__ZNSt6locale5facetD0Ev", shim_noop},
        {"__ZNSt6locale5facetD1Ev", shim_noop},
        {"__ZNSt6locale5facetD2Ev", shim_noop},
        {"__ZNSt6locale7classicEv", shim_locale_classic},
        {"__ZNKSt6locale2id5_M_idEv", shim_cxx_noop_ret0},
        {"__ZNSt6locale5_ImplC1EPKcj", shim_noop},
        {"__ZNSt6locale5_ImplD1Ev", shim_noop},
        {"__ZNSt6locale5_Impl16_M_install_facetEPKNS_2idEPKNS_5facetE",
         shim_noop},
        {"__ZSt9use_facetISt5ctypeIcEERKT_RKSt6locale", shim_use_facet},
        {"__ZNKSt8time_putIcSt19ostreambuf_iteratorIcSt11char_traitsIcEEE3putES3_RSt8ios_basecPK2tmPKcS9_",
         shim_cxx_noop_ret0},
        {"__ZNSt11logic_errorC1ERKSs", shim_exc_ctor_msg},
        {"__ZNSt11logic_errorC2ERKSs", shim_exc_ctor_msg},
        {"__ZNSt13runtime_errorC1ERKSs", shim_exc_ctor_msg},
        {"__ZNSt13runtime_errorC2ERKSs", shim_exc_ctor_msg},
        {"__ZNSt12out_of_rangeC1ERKSs", shim_exc_ctor_msg},
        {"__ZNSt12out_of_rangeC2ERKSs", shim_exc_ctor_msg},
        {"__ZNSt12length_errorC1ERKSs", shim_exc_ctor_msg},
        {"__ZNSt16invalid_argumentC1ERKSs", shim_exc_ctor_msg},
        {"__ZNSt9exceptionC2Ev", shim_noop},
        {"__ZNSt8bad_castC1Ev", shim_noop},
        {"__ZNSt9bad_allocC1Ev", shim_noop},
        {"__ZNSt11logic_errorD0Ev", shim_noop},
        {"__ZNSt11logic_errorD1Ev", shim_noop},
        {"__ZNSt11logic_errorD2Ev", shim_noop},
        {"__ZNSt13runtime_errorD0Ev", shim_noop},
        {"__ZNSt13runtime_errorD1Ev", shim_noop},
        {"__ZNSt13runtime_errorD2Ev", shim_noop},
        {"__ZNSt12out_of_rangeD1Ev", shim_noop},
        {"__ZNSt12length_errorD1Ev", shim_noop},
        {"__ZNSt16invalid_argumentD1Ev", shim_noop},
        {"__ZNSt8bad_castD1Ev", shim_noop},
        {"__ZNSt8bad_castD2Ev", shim_noop},
        {"__ZNKSt11logic_error4whatEv", shim_exc_what_msg},
        {"__ZNKSt13runtime_error4whatEv", shim_exc_what_msg},
        {"__ZNKSt9exception4whatEv", shim_exc_what_msg},
        {"__ZNKSt8bad_cast4whatEv", shim_exc_what_msg},
        {"__ZNKSt13bad_exception4whatEv", shim_exc_what_msg},
        {"__ZSt9terminatev", shim_cxx_trap_terminate},
        {"__ZSt20__throw_out_of_rangePKc", shim_cxx_throw_range},
        {"__ZSt19__throw_logic_errorPKc", shim_cxx_throw_logic},
        {"__ZSt16__throw_bad_castv", shim_cxx_throw_logic},
        {"__ZNSt14basic_ofstreamIcSt11char_traitsIcEEC1Ev", shim_fstream_ctor},
        {"__ZNSt14basic_ofstreamIcSt11char_traitsIcEEC1EPKcSt13_Ios_Openmode",
         shim_ofstream_ctor_path},
        {"__ZNSt14basic_ofstreamIcSt11char_traitsIcEED1Ev", shim_fstream_dtor},
        {"__ZNSt14basic_ofstreamIcSt11char_traitsIcEED2Ev", shim_fstream_dtor},
        {"__ZNSt14basic_ofstreamIcSt11char_traitsIcEE4openEPKcSt13_Ios_Openmode",
         shim_ofstream_open},
        {"__ZNSt14basic_ofstreamIcSt11char_traitsIcEE5closeEv", shim_fstream_close},
        {"__ZNSt14basic_ifstreamIcSt11char_traitsIcEEC1Ev", shim_fstream_ctor},
        {"__ZNSt14basic_ifstreamIcSt11char_traitsIcEEC1EPKcSt13_Ios_Openmode",
         shim_ifstream_ctor_path},
        {"__ZNSt14basic_ifstreamIcSt11char_traitsIcEED1Ev", shim_fstream_dtor},
        {"__ZNSt14basic_ifstreamIcSt11char_traitsIcEED2Ev", shim_fstream_dtor},
        {"__ZNSt14basic_ifstreamIcSt11char_traitsIcEE4openEPKcSt13_Ios_Openmode",
         shim_ifstream_open},
        {"__ZNSt14basic_ifstreamIcSt11char_traitsIcEE5closeEv", shim_fstream_close},
        {"__ZNSt13basic_filebufIcSt11char_traitsIcEEC1Ev", shim_noop},
        {"__ZNSt13basic_filebufIcSt11char_traitsIcEED1Ev", shim_noop},
        {"__ZNSt13basic_filebufIcSt11char_traitsIcEED2Ev", shim_noop},
        {"__ZNSt13basic_filebufIcSt11char_traitsIcEE4openEPKcSt13_Ios_Openmode",
         shim_ifstream_open},
        {"__ZNSt13basic_filebufIcSt11char_traitsIcEE5closeEv", shim_fstream_close},
        {"__ZNKSt12__basic_fileIcE7is_openEv", shim_fstream_is_open},
        {"__ZNKSt13basic_filebufIcSt11char_traitsIcEE7is_openEv",
         shim_fstream_is_open},
        {"__ZNKSt9basic_iosIcSt11char_traitsIcEE4failEv",
         shim_basic_ios_fail},
        {"__ZNKSt9basic_iosIcSt11char_traitsIcEE3eofEv",
         shim_basic_ios_eof},
        {"__ZNKSt9basic_iosIcSt11char_traitsIcEE3badEv",
         shim_basic_ios_bad},
        {"__ZNKSt9basic_iosIcSt11char_traitsIcEE4goodEv",
         shim_basic_ios_good},
        {"__ZNSt10_List_node_base4swapERS_S0_", shim_list_swap},
        {"__ZNSi6sentryC1ERSib", shim_noop},
        {"__ZNSo6sentryC1ERSo", shim_noop},
        {"__ZNSo6sentryD2Ev", shim_noop},
        {"__ZNSt6locale5_ImplC1ERKS0_m", shim_noop},
        {"__ZNKSt8time_putIcSt19ostreambuf_iteratorIcSt11char_traitsIcEEE3putES3_RSt8ios_basecPK2tmPKcSB_",
         shim_cxx_noop_ret0},
        {"__ZNSdD0Ev", shim_noop},
        {"__ZNSdD1Ev", shim_noop},
        {"__ZNSdD2Ev", shim_noop},
        {"__ZNSiD0Ev", shim_noop},
        {"__ZNSiD1Ev", shim_noop},
        {"__ZNSoD0Ev", shim_noop},
        {"__ZNSoD1Ev", shim_noop},
    };
    uint32_t i;
    if (b == NULL || cx == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < (uint32_t)(sizeof entries / sizeof entries[0]); i++) {
        int st = qs_import_register(b, entries[i].name, entries[i].fn, cx);
        if (st != QS_OK) {
            return st;
        }
    }
    return QS_OK;
}
