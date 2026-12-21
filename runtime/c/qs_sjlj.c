/* Quarkstar guest SJLJ exception manager implementation. */
#include "qs_sjlj.h"

#include <stdlib.h>
#include <string.h>

void qs_sjlj_init(QsSjLjManager *m) {
    if (m != NULL) {
        memset(m, 0, sizeof *m);
    }
}

void qs_sjlj_context_init(QsSjLjContext *ctx) {
    if (ctx != NULL) {
        memset(ctx, 0, sizeof *ctx);
    }
}

void qs_sjlj_context_destroy(QsSjLjContext *ctx) {
    QsSjLjPad *pad;
    if (ctx == NULL) {
        return;
    }
    pad = ctx->pads;
    while (pad != NULL) {
        QsSjLjPad *next = pad->next;
        free(pad);
        pad = next;
    }
    memset(ctx, 0, sizeof *ctx);
}

int qs_sjlj_register(QsSjLjManager *m, QsSjLjContext *ctx) {
    QsSjLjContext *it;
    if (m == NULL || ctx == NULL || ctx->registered) {
        return QS_ERR_ARG;
    }
    for (it = m->head; it != NULL; it = it->prev) {
        if (it == ctx) {
            return QS_ERR_ARG;
        }
    }
    ctx->prev = m->head;
    m->head = ctx;
    ctx->registered = 1;
    return QS_OK;
}

int qs_sjlj_unregister(QsSjLjManager *m, QsSjLjContext *ctx) {
    if (m == NULL || ctx == NULL || m->head != ctx || !ctx->registered) {
        return QS_ERR_ARG;
    }
    m->head = ctx->prev;
    ctx->prev = NULL;
    ctx->registered = 0;
    return QS_OK;
}

int qs_sjlj_setjmp(QsSjLjManager *m, QsSjLjContext *ctx, QsCpu *cpu) {
    uint32_t i;
    if (m == NULL || ctx == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0; i < 8u; i++) {
        ctx->saved_r[i] = cpu->r[4u + i];
    }
    ctx->saved_sp = cpu->r[13];
    ctx->saved_lr = cpu->r[14];
    ctx->saved_valid = 1;
    return 0;
}

int qs_sjlj_longjmp(QsSjLjManager *m, QsSjLjContext *ctx, QsCpu *cpu,
                    uint32_t value, uint32_t *resume_pc) {
    uint32_t i;
    if (m == NULL || ctx == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    if (!ctx->saved_valid) {
        return QS_ERR_ARG;
    }
    for (i = 0; i < 8u; i++) {
        cpu->r[4u + i] = ctx->saved_r[i];
    }
    cpu->r[13] = ctx->saved_sp;
    cpu->r[14] = ctx->saved_lr;
    cpu->r[0] = value;
    cpu->r[15] = ctx->saved_lr;
    if (resume_pc != NULL) {
        *resume_pc = ctx->saved_lr & ~1u;
    }
    return (int)value;
}

int qs_sjlj_add_landing_pad(QsSjLjContext *ctx, uint32_t exc_id,
                            uint32_t landing_pad) {
    QsSjLjPad *pad;
    if (ctx == NULL) {
        return QS_ERR_ARG;
    }
    for (pad = ctx->pads; pad != NULL; pad = pad->next) {
        if (pad->exc_id == exc_id) {
            pad->landing_pad = landing_pad;
            return QS_OK;
        }
    }
    pad = (QsSjLjPad *)malloc(sizeof *pad);
    if (pad == NULL) {
        return QS_ERR_NOMEM;
    }
    pad->exc_id = exc_id;
    pad->landing_pad = landing_pad;
    pad->next = ctx->pads;
    ctx->pads = pad;
    return QS_OK;
}

int qs_sjlj_throw(QsSjLjManager *m, QsCpu *cpu, uint32_t exc_id,
                  uint32_t *landing_pad_out) {
    QsSjLjContext *ctx;
    if (m == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    for (ctx = m->head; ctx != NULL; ctx = ctx->prev) {
        QsSjLjPad *pad;
        for (pad = ctx->pads; pad != NULL; pad = pad->next) {
            if (pad->exc_id == exc_id && ctx->saved_valid) {
                uint32_t i;
                for (i = 0; i < 8u; i++) {
                    cpu->r[4u + i] = ctx->saved_r[i];
                }
                cpu->r[13] = ctx->saved_sp;
                cpu->r[14] = ctx->saved_lr;
                cpu->r[0] = exc_id;
                cpu->r[15] = pad->landing_pad;
                if (landing_pad_out != NULL) {
                    *landing_pad_out = pad->landing_pad & ~1u;
                }
                m->unwind_count++;
                return QS_OK;
            }
        }
    }
    return QS_ERR_NOT_FOUND;
}

/* ---- import shims ------------------------------------------------------ */

static QsSjLjEnv *sjlj_env_find(QsSjLjManager *m, uint32_t addr) {
    uint32_t i;
    for (i = 0u; i < QS_SJLJ_MAX_ENVS; i++) {
        if (m->envs[i].used && m->envs[i].addr == addr) {
            return &m->envs[i];
        }
    }
    return NULL;
}

static int shim_setjmp(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsSjLjManager *m = (QsSjLjManager *)user;
    uint32_t addr = cpu->r[0];
    QsSjLjEnv *env;
    (void)mem;
    if (addr == 0u) {
        cpu->r[0] = 1u;
        return QS_OK;
    }
    env = sjlj_env_find(m, addr);
    if (env == NULL) {
        uint32_t i;
        for (i = 0u; i < QS_SJLJ_MAX_ENVS; i++) {
            if (!m->envs[i].used) {
                env = &m->envs[i];
                break;
            }
        }
        if (env == NULL) {
            cpu->r[0] = 1u;
            return QS_OK;
        }
        env->used = 1;
        env->addr = addr;
    }
    memcpy(env->r, cpu->r, sizeof env->r);
    env->n = cpu->n;
    env->z = cpu->z;
    env->c = cpu->c;
    env->v = cpu->v;
    env->ge = cpu->ge;
    env->q = cpu->q;
    env->fpscr = cpu->fpscr;
    memcpy(env->vfp, cpu->vfp, sizeof env->vfp);
    env->pc = cpu->r[14] & ~1u;
    m->setjmp_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_longjmp(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsSjLjManager *m = (QsSjLjManager *)user;
    uint32_t addr = cpu->r[0], value = cpu->r[1];
    QsSjLjEnv *env = sjlj_env_find(m, addr);
    uint32_t i;
    (void)mem;
    if (env == NULL) {
        return QS_ERR_NOT_FOUND;
    }
    if (value == 0u) {
        value = 1u;
    }
    for (i = 0u; i < 16u; i++) {
        if (i >= 4u && i <= 11u) {
            cpu->r[i] = env->r[i];
        } else if (i == 13u || i == 14u) {
            cpu->r[i] = env->r[i];
        }
    }
    cpu->r[0] = value;
    cpu->n = env->n;
    cpu->z = env->z;
    cpu->c = env->c;
    cpu->v = env->v;
    cpu->ge = env->ge;
    cpu->q = env->q;
    cpu->fpscr = env->fpscr;
    memcpy(cpu->vfp, env->vfp, sizeof cpu->vfp);
    cpu->r[15] = env->pc;
    m->longjmp_calls++;
    return QS_REDIRECT;
}

/* ---- guest ARM SjLj contexts and LSDA tables --------------------------- */

static int read_uleb(QsGuestMemory *mem, uint32_t *pos, uint32_t limit,
                     uint32_t *out) {
    uint32_t result = 0u, shift = 0u, p = *pos;
    while (p < limit && shift <= 28u) {
        uint32_t byte = 0u;
        if (qs_mem_read8(mem, p++, &byte) != QS_OK) {
            return QS_ERR_UNMAPPED;
        }
        result |= (byte & 0x7Fu) << shift;
        if ((byte & 0x80u) == 0u) {
            *pos = p;
            *out = result;
            return QS_OK;
        }
        shift += 7u;
    }
    return QS_ERR_FORMAT;
}

static int read_sleb(QsGuestMemory *mem, uint32_t *pos, uint32_t limit,
                     int32_t *out) {
    uint32_t result = 0u, shift = 0u, p = *pos, byte = 0u;
    while (p < limit && shift <= 28u) {
        if (qs_mem_read8(mem, p++, &byte) != QS_OK) {
            return QS_ERR_UNMAPPED;
        }
        result |= (byte & 0x7Fu) << shift;
        shift += 7u;
        if ((byte & 0x80u) == 0u) {
            if (shift < 32u && (byte & 0x40u) != 0u) {
                result |= ~0u << shift;
            }
            *pos = p;
            *out = (int32_t)result;
            return QS_OK;
        }
    }
    return QS_ERR_FORMAT;
}

int qs_lsda_parse(QsGuestMemory *mem, uint32_t lsda, QsGccLsda *out) {
    uint32_t p = lsda, limit = 0xFFFFFFFFu, v = 0u;
    uint32_t enc = 0u;
    QsGccLsda h;
    int st;
    if (mem == NULL || out == NULL || lsda == 0u) {
        return QS_ERR_ARG;
    }
    memset(&h, 0, sizeof h);
    h.lsda = lsda;
    if (qs_mem_read8(mem, p++, &enc) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    if (enc != 0xFFu) {
        /* LPStart present: not used by this binary's SjLj tables. */
        if ((enc & 0x0Fu) == 0x03u || (enc & 0x0Fu) == 0x00u) {
            p += 4u;
        } else if ((enc & 0x0Fu) == 0x02u) {
            p += 2u;
        } else {
            return QS_ERR_UNSUPPORTED;
        }
    }
    if (qs_mem_read8(mem, p++, &v) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    h.ttype_encoding = (uint8_t)v;
    if (h.ttype_encoding != 0xFFu) {
        if (h.ttype_encoding != 0x9Bu) {
            return QS_ERR_UNSUPPORTED;
        }
        st = read_uleb(mem, &p, limit, &v);
        if (st != QS_OK) {
            return st;
        }
        h.ttype_base = p + v;
    }
    if (qs_mem_read8(mem, p++, &v) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    h.call_site_encoding = (uint8_t)v;
    if ((h.call_site_encoding & 0x0Fu) != 0x03u) {
        return QS_ERR_UNSUPPORTED;
    }
    st = read_uleb(mem, &p, limit, &h.call_site_len);
    if (st != QS_OK) {
        return st;
    }
    h.call_site_table = p;
    if (h.call_site_len > 0xFFFFFFFFu - p) {
        return QS_ERR_FORMAT;
    }
    h.action_table = p + h.call_site_len;
    *out = h;
    return QS_OK;
}

int qs_lsda_call_site(QsGuestMemory *mem, const QsGccLsda *hdr,
                      uint32_t index, uint32_t *landing_pad,
                      uint32_t *action) {
    uint32_t p, end, n = 1u, lp = 0u, act = 0u;
    int st;
    if (mem == NULL || hdr == NULL || index == 0u) {
        return QS_ERR_ARG;
    }
    p = hdr->call_site_table;
    end = hdr->action_table;
    while (p < end && n <= index) {
        st = read_uleb(mem, &p, end, &lp);
        if (st != QS_OK) {
            return st;
        }
        st = read_uleb(mem, &p, end, &act);
        if (st != QS_OK) {
            return st;
        }
        if (n == index) {
            if (landing_pad != NULL) {
                *landing_pad = lp;
            }
            if (action != NULL) {
                *action = act;
            }
            return QS_OK;
        }
        n++;
    }
    return QS_ERR_NOT_FOUND;
}

static int rtti_typeinfo_has_kind(QsGuestMemory *mem, uint32_t ti,
                                  const char *kind) {
    uint32_t vptr = 0u, namep = 0u, i;
    char buf[96];
    if (ti == 0u || qs_mem_read32(mem, ti, &vptr) != QS_OK || vptr < 4u ||
        qs_mem_read32(mem, vptr - 4u, &namep) != QS_OK || namep == 0u) {
        return 0;
    }
    for (i = 0u; i + 1u < (uint32_t)sizeof buf; i++) {
        uint32_t ch = 0u;
        if (qs_mem_read8(mem, namep + i, &ch) != QS_OK) {
            return 0;
        }
        buf[i] = (char)ch;
        if (ch == 0u) {
            break;
        }
    }
    buf[sizeof buf - 1u] = '\0';
    return strstr(buf, kind) != NULL;
}

static int rtti_type_is_derived(QsGuestMemory *mem, uint32_t ti,
                                uint32_t target, uint32_t depth) {
    if (ti == 0u || target == 0u || depth > 8u) {
        return 0;
    }
    if (ti == target) {
        return 1;
    }
    if (rtti_typeinfo_has_kind(mem, ti, "__si_class_type_info")) {
        uint32_t base = 0u;
        if (qs_mem_read32(mem, ti + 8u, &base) != QS_OK) {
            return 0;
        }
        return rtti_type_is_derived(mem, base, target, depth + 1u);
    }
    if (rtti_typeinfo_has_kind(mem, ti, "__vmi_class_type_info")) {
        uint32_t count = 0u, i;
        if (qs_mem_read32(mem, ti + 12u, &count) != QS_OK || count > 64u) {
            return 0;
        }
        for (i = 0u; i < count; i++) {
            uint32_t base = 0u;
            if (qs_mem_read32(mem, ti + 16u + 8u * i, &base) == QS_OK &&
                rtti_type_is_derived(mem, base, target, depth + 1u)) {
                return 1;
            }
        }
    }
    return 0;
}

static int lsda_type_matches(QsGuestMemory *mem, const QsGccLsda *hdr,
                             uint32_t filter, uint32_t exception_type) {
    uint32_t entry_va, v = 0u, ptr = 0u;
    int32_t rel = 0;
    if (hdr->ttype_encoding != 0x9Bu || filter == 0u) {
        return 0;
    }
    if (filter > 0x100000u) {
        return 0;
    }
    entry_va = hdr->ttype_base - filter * 4u;
    if (qs_mem_read32(mem, entry_va, &v) != QS_OK) {
        return 0;
    }
    if (v == 0u) {
        return 1; /* catch (...) encoded as a null type entry */
    }
    rel = (int32_t)v;
    ptr = (uint32_t)(entry_va + rel);
    if (qs_mem_read32(mem, ptr, &ptr) != QS_OK) {
        return 0;
    }
    return exception_type != 0u &&
           rtti_type_is_derived(mem, exception_type, ptr, 0u);
}

int qs_lsda_classify(QsGuestMemory *mem, const QsGccLsda *hdr,
                     uint32_t action, uint32_t exception_type,
                     uint32_t *selector_out) {
    uint32_t p, limit = 0xFFFFFFFFu, depth = 0u;
    int has_cleanup = 0, has_terminate = 0;
    if (selector_out != NULL) {
        *selector_out = 0u;
    }
    if (mem == NULL || hdr == NULL) {
        return QS_ERR_ARG;
    }
    if (action == 0u) {
        return QS_LSDA_CLEANUP;
    }
    if (action - 1u > 0xFFFFFFu) {
        return QS_ERR_FORMAT;
    }
    p = hdr->action_table + (action - 1u);
    while (depth++ < 128u) {
        int32_t filter = 0, next = 0;
        uint32_t next_field;
        int st = read_sleb(mem, &p, limit, &filter);
        if (st != QS_OK) {
            return st;
        }
        next_field = p;
        st = read_sleb(mem, &p, limit, &next);
        if (st != QS_OK) {
            return st;
        }
        if (filter == 0) {
            has_cleanup = 1;
        } else if (filter < 0) {
            has_terminate = 1;
        } else if (lsda_type_matches(mem, hdr, (uint32_t)filter,
                                    exception_type)) {
            if (selector_out != NULL) {
                *selector_out = (uint32_t)filter;
            }
            return QS_LSDA_CATCH;
        }
        if (next == 0) {
            break;
        }
        if (next < 0 || (uint32_t)next > 0xFFFFFFFFu - next_field) {
            return QS_ERR_FORMAT;
        }
        p = next_field + (uint32_t)next;
    }
    if (has_terminate) {
        return QS_LSDA_TERMINATE;
    }
    return has_cleanup ? QS_LSDA_CLEANUP : 0;
}

static int fc_read_prev(QsGuestMemory *mem, uint32_t fc, uint32_t *prev) {
    return qs_mem_read32(mem, fc, prev);
}

int qs_sjlj_guest_register(QsSjLjManager *m, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t fc;
    int st;
    if (m == NULL || cpu == NULL || mem == NULL) {
        return QS_ERR_ARG;
    }
    fc = cpu->r[0];
    if (fc == 0u) {
        return QS_ERR_ARG;
    }
    st = qs_mem_write32(mem, fc, m->guest_head);
    if (st != QS_OK) {
        return st;
    }
    m->guest_head = fc;
    m->guest_registers++;
    cpu->r[0] = 0u;
    return QS_OK;
}

int qs_sjlj_guest_unregister(QsSjLjManager *m, QsCpu *cpu,
                             QsGuestMemory *mem) {
    uint32_t fc, prev = 0u, it, it_prev = 0u;
    uint32_t guard = 0u;
    int st;
    if (m == NULL || cpu == NULL || mem == NULL) {
        return QS_ERR_ARG;
    }
    fc = cpu->r[0];
    if (fc == 0u) {
        return QS_ERR_ARG;
    }
    if (m->guest_head == fc) {
        if (qs_mem_read32(mem, fc, &prev) != QS_OK) {
            return QS_ERR_UNMAPPED;
        }
        m->guest_head = prev;
    } else {
        it = m->guest_head;
        while (it != 0u && guard++ < 4096u) {
            uint32_t next = 0u;
            if (qs_mem_read32(mem, it, &next) != QS_OK) {
                break;
            }
            if (next == fc) {
                it_prev = it;
                break;
            }
            it = next;
        }
        if (it_prev != 0u && qs_mem_read32(mem, fc, &prev) == QS_OK) {
            st = qs_mem_write32(mem, it_prev, prev);
            if (st != QS_OK) {
                return st;
            }
        }
    }
    m->guest_unregisters++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int sjlj_install_context(QsSjLjManager *m, QsGuestMemory *mem,
                                QsCpu *cpu, uint32_t fc, uint32_t landing,
                                uint32_t selector, int is_catch) {
    uint32_t j7 = 0u, resume = 0u, sp = 0u, prev = 0u;
    int st;
    if (qs_mem_read32(mem, fc, &prev) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    if (qs_mem_read32(mem, fc + 0x20u, &j7) != QS_OK ||
        qs_mem_read32(mem, fc + 0x24u, &resume) != QS_OK ||
        qs_mem_read32(mem, fc + 0x28u, &sp) != QS_OK) {
        return QS_ERR_UNMAPPED;
    }
    if (resume == 0u || sp == 0u) {
        return QS_ERR_FORMAT;
    }
    st = qs_mem_write32(mem, fc + 0x04u, landing);
    if (st == QS_OK) {
        st = qs_mem_write32(mem, fc + 0x08u, m->exception);
    }
    if (st == QS_OK) {
        st = qs_mem_write32(mem, fc + 0x0Cu, selector);
    }
    if (st != QS_OK) {
        return st;
    }
    cpu->r[7] = j7;
    cpu->r[13] = sp;
    cpu->r[0] = m->exception;
    cpu->r[1] = selector;
    cpu->r[15] = resume & ~1u;
    m->resume_skip = fc;
    m->search_start = prev;
    m->exception_selector = selector;
    m->guest_unwinds++;
    if (is_catch) {
        m->guest_catches++;
    } else {
        m->guest_cleanups++;
    }
    return QS_REDIRECT;
}

static int sjlj_walk(QsSjLjManager *m, QsGuestMemory *mem, QsCpu *cpu,
                     uint32_t start_fc, int skip_resume) {
    uint32_t fc = start_fc;
    uint32_t guard = 0u;
    while (fc != 0u && guard++ < 4096u) {
        uint32_t prev = 0u, call_site = 0u, lsda = 0u, landing = 0u, action = 0u;
        int32_t call_i;
        QsGccLsda hdr;
        int kind, st;
        if (fc_read_prev(mem, fc, &prev) != QS_OK) {
            return QS_ERR_UNMAPPED;
        }
        if (skip_resume && fc == m->resume_skip) {
            fc = prev;
            continue;
        }
        if (qs_mem_read32(mem, fc + 0x04u, &call_site) != QS_OK) {
            return QS_ERR_UNMAPPED;
        }
        call_i = (int32_t)call_site;
        if (call_i <= 0) {
            if (call_i == 0) {
                return QS_LSDA_TERMINATE; /* call_site 0 means terminate */
            }
            fc = prev;
            continue;
        }
        if (qs_mem_read32(mem, fc + 0x1Cu, &lsda) != QS_OK || lsda == 0u) {
            fc = prev;
            continue;
        }
        st = qs_lsda_parse(mem, lsda, &hdr);
        if (st != QS_OK) {
            return st;
        }
        st = qs_lsda_call_site(mem, &hdr, (uint32_t)call_i, &landing, &action);
        if (st != QS_OK) {
            return st;
        }
        if (action == 0u) {
            kind = QS_LSDA_CLEANUP;
        } else {
            uint32_t selector = 0u;
            kind = qs_lsda_classify(mem, &hdr, action, m->exception_type,
                                    &selector);
            if (kind < 0) {
                return kind;
            }
            if (kind == QS_LSDA_CATCH) {
                uint32_t selector_save = selector;
                st = sjlj_install_context(m, mem, cpu, fc, landing,
                                          selector_save, 1);
                return st;
            }
        }
        if (kind == QS_LSDA_CLEANUP) {
            return sjlj_install_context(m, mem, cpu, fc, landing, 0u, 0);
        }
        if (kind == QS_LSDA_TERMINATE) {
            return QS_LSDA_TERMINATE;
        }
        fc = prev;
    }
    return QS_ERR_NOT_FOUND;
}

int qs_sjlj_guest_throw(QsSjLjManager *m, QsCpu *cpu, QsGuestMemory *mem,
                        uint32_t exception, uint32_t typeinfo) {
    int st;
    if (m == NULL || cpu == NULL || mem == NULL || exception == 0u) {
        return QS_ERR_ARG;
    }
    m->exception = exception;
    m->exception_type = typeinfo;
    m->exception_selector = 0u;
    m->resume_skip = 0u;
    m->search_start = m->guest_head;
    m->exception_active = 1;
    m->guest_throws++;
    st = sjlj_walk(m, mem, cpu, m->guest_head, 0);
    if (st != QS_REDIRECT) {
        m->exception_active = 0;
    }
    return st;
}

int qs_sjlj_guest_resume(QsSjLjManager *m, QsCpu *cpu, QsGuestMemory *mem) {
    int st;
    if (m == NULL || cpu == NULL || mem == NULL) {
        return QS_ERR_ARG;
    }
    if (!m->exception_active && m->exception == 0u) {
        return QS_ERR_ARG;
    }
    m->guest_resumes++;
    st = sjlj_walk(m, mem, cpu, m->search_start, 1);
    if (st != QS_REDIRECT) {
        m->exception_active = 0;
        m->exception = 0u;
    }
    return st;
}

int qs_sjlj_guest_begin_catch(QsSjLjManager *m, QsCpu *cpu) {
    if (m == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    if (m->exception != 0u) {
        cpu->r[0] = m->exception;
    }
    return QS_OK;
}

void qs_sjlj_guest_end_catch(QsSjLjManager *m) {
    if (m != NULL) {
        m->exception_active = 0;
        m->resume_skip = 0u;
    }
}

int qs_sjlj_guest_rethrow(QsSjLjManager *m, QsCpu *cpu, QsGuestMemory *mem) {
    int st;
    if (m == NULL || cpu == NULL || mem == NULL) {
        return QS_ERR_ARG;
    }
    m->exception_active = 1;
    st = sjlj_walk(m, mem, cpu, m->search_start, 1);
    if (st != QS_REDIRECT) {
        m->exception_active = 0;
        m->exception = 0u;
    }
    return st;
}

static int shim_sjlj_register(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return qs_sjlj_guest_register((QsSjLjManager *)user, cpu, mem);
}

static int shim_sjlj_unregister(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return qs_sjlj_guest_unregister((QsSjLjManager *)user, cpu, mem);
}

static int shim_sjlj_resume(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    return qs_sjlj_guest_resume((QsSjLjManager *)user, cpu, mem);
}

int qs_sjlj_register_imports(QsImportBridge *b, QsSjLjManager *m) {
    struct {
        const char *name;
        QsImportFn fn;
    } table[] = {
        {"_setjmp", shim_setjmp},
        {"__setjmp", shim_setjmp},
        {"_sigsetjmp", shim_setjmp},
        {"_longjmp", shim_longjmp},
        {"__longjmp", shim_longjmp},
        {"_siglongjmp", shim_longjmp},
        {"__Unwind_SjLj_Register", shim_sjlj_register},
        {"__Unwind_SjLj_Unregister", shim_sjlj_unregister},
        {"__Unwind_SjLj_Resume", shim_sjlj_resume},
    };
    size_t i;
    if (b == NULL || m == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < sizeof table / sizeof table[0]; i++) {
        int st = qs_import_register(b, table[i].name, table[i].fn, m);
        if (st != QS_OK) {
            return st;
        }
    }
    return QS_OK;
}
