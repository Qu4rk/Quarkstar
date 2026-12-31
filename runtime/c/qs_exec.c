/* Quarkstar guest execution dispatcher, import bridge, and initializer runner
 * implementation. */
#include "qs_exec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <windows.h>
#endif

/* Opt-in (QS_TIME_DISPATCH) per-function dispatch timing diagnostics. */
#define QS_DT_MAX 65536u
static uint64_t qs_dt_ticks[QS_DT_MAX];
static uint32_t qs_dt_calls[QS_DT_MAX];
static uint32_t qs_dt_va[QS_DT_MAX];

static int qs_dt_enabled(void) {
    static int on = -1;
    if (on < 0) {
        on = getenv("QS_TIME_DISPATCH") != NULL ? 1 : 0;
    }
    return on;
}

static uint64_t qs_dt_now(void) {
#if defined(_WIN32)
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (uint64_t)t.QuadPart;
#else
    return (uint64_t)clock();
#endif
}

static uint64_t qs_dt_freq(void) {
#if defined(_WIN32)
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return (uint64_t)f.QuadPart;
#else
    return (uint64_t)CLOCKS_PER_SEC;
#endif
}

static uint64_t qs_dt_total;
static uint64_t qs_dt_null;

static void qs_dt_report(const QsDispatch *d) {
    int rank, i;
    uint64_t freq = qs_dt_freq();
    uint64_t printed = 0u;
    if (!qs_dt_enabled() || freq == 0u) {
        return;
    }
    fprintf(stderr,
            "QS_DTIME report freq=%llu sorted=%d count=%u calls=%u timed=%llu null=%llu\n",
            (unsigned long long)freq, d != NULL ? d->sorted : -1,
            d != NULL ? (unsigned)d->count : 0u,
            d != NULL ? (unsigned)d->calls : 0u,
            (unsigned long long)qs_dt_total, (unsigned long long)qs_dt_null);
    for (rank = 0; rank < 25; rank++) {
        uint32_t best = 0u;
        uint64_t bestt = 0u;
        for (i = 0; i < (int)QS_DT_MAX; i++) {
            if (qs_dt_ticks[i] > bestt) {
                bestt = qs_dt_ticks[i];
                best = (uint32_t)i;
            }
        }
        if (bestt == 0u) {
            break;
        }
        fprintf(stderr,
                "QS_DTIME rank=%d va=0x%08x ms=%.1f calls=%u ticks=%llu\n",
                rank, (unsigned)qs_dt_va[best],
                (double)bestt * 1000.0 / (double)freq,
                (unsigned)qs_dt_calls[best],
                (unsigned long long)bestt);
        qs_dt_ticks[best] = 0u;
        printed++;
    }
    fflush(stderr);
    (void)printed;
}

/* ---- dispatch ---------------------------------------------------------- */

int qs_dispatch_init(QsDispatch *d) {
    if (d == NULL) {
        return QS_ERR_ARG;
    }
    memset(d, 0, sizeof *d);
    d->sorted = 1;
    return QS_OK;
}

static const QsDispatchEntry *dispatch_find_exact_sorted(
    const QsDispatch *d, uint32_t target) {
    uint32_t lo = 0u, hi = d->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        uint32_t va = d->entries[mid].va;
        if (va == target) {
            return &d->entries[mid];
        }
        if (va < target) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return NULL;
}

void qs_dispatch_destroy(QsDispatch *d) {
    if (d == NULL) {
        return;
    }
    qs_dt_report(d);
    free(d->entries);
    memset(d, 0, sizeof *d);
}

int qs_dispatch_register_range(QsDispatch *d, uint32_t va, uint32_t size,
                               QsFn fn) {
    uint32_t target, end;
    QsDispatchEntry *p;
    if (d == NULL || fn == NULL) {
        return QS_ERR_ARG;
    }
    target = va & ~1u;
    if (target == 0u) {
        return QS_ERR_ARG;
    }
    end = 0u;
    if (size != 0u) {
        if (size > 0xFFFFFFFFu - target || target + size == target) {
            return QS_ERR_RANGE;
        }
        end = target + size;
    }
    if (qs_dispatch_find(d, target) != NULL) {
        return QS_ERR_ARG;
    }
    {
        uint32_t pos = d->count;
        /* Keep the table sorted when a late registration (for example a C++
         * vcall thunk) lands below the last entry. An unsorted table makes
         * every dispatch a linear scan over tens of thousands of entries. */
        if (d->count > 0u && d->entries[d->count - 1u].va > target) {
            uint32_t lo = 0u, hi = d->count;
            while (lo < hi) {
                uint32_t mid = lo + (hi - lo) / 2u;
                if (d->entries[mid].va < target) {
                    lo = mid + 1u;
                } else {
                    hi = mid;
                }
            }
            pos = lo;
        }
        if (d->count == d->cap) {
            uint32_t cap = d->cap == 0u ? 64u : d->cap * 2u;
            if (cap < d->cap) {
                return QS_ERR_TOO_MANY;
            }
            p = (QsDispatchEntry *)realloc(d->entries,
                                           (size_t)cap * sizeof *p);
            if (p == NULL) {
                return QS_ERR_NOMEM;
            }
            d->entries = p;
            d->cap = cap;
        }
        if (pos < d->count) {
            memmove(&d->entries[pos + 1u], &d->entries[pos],
                    (size_t)(d->count - pos) * sizeof *p);
        }
        d->entries[pos].va = target;
        d->entries[pos].end_va = end;
        d->entries[pos].fn = fn;
        d->count++;
    }
    return QS_OK;
}

int qs_dispatch_register(QsDispatch *d, uint32_t va, QsFn fn) {
    return qs_dispatch_register_range(d, va, 0u, fn);
}

QsFn qs_dispatch_find(const QsDispatch *d, uint32_t va) {
    uint32_t i, target;
    if (d == NULL) {
        return NULL;
    }
    target = va & ~1u;
    if (d->sorted) {
        const QsDispatchEntry *e = dispatch_find_exact_sorted(d, target);
        return e != NULL ? e->fn : NULL;
    }
    for (i = 0; i < d->count; i++) {
        if (d->entries[i].va == target) {
            return d->entries[i].fn;
        }
    }
    return NULL;
}

int qs_dispatch_find_containing(const QsDispatch *d, uint32_t va,
                                uint32_t *entry_va, uint32_t *end_va,
                                QsFn *fn_out) {
    uint32_t i, target;
    if (d == NULL) {
        return QS_ERR_ARG;
    }
    target = va & ~1u;
    if (d->sorted) {
        uint32_t lo = 0u, hi = d->count;
        const QsDispatchEntry *e = NULL;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2u;
            if (d->entries[mid].va <= target) {
                lo = mid + 1u;
            } else {
                hi = mid;
            }
        }
        if (lo > 0u) {
            e = &d->entries[lo - 1u];
        }
        if (e != NULL &&
            (target == e->va ||
             (e->end_va > e->va && target > e->va && target < e->end_va))) {
            if (entry_va != NULL) {
                *entry_va = e->va;
            }
            if (end_va != NULL) {
                *end_va = e->end_va;
            }
            if (fn_out != NULL) {
                *fn_out = e->fn;
            }
            return QS_OK;
        }
        return QS_ERR_NOT_FOUND;
    }
    for (i = 0; i < d->count; i++) {
        const QsDispatchEntry *e = &d->entries[i];
        if (target == e->va ||
            (e->end_va > e->va && target > e->va && target < e->end_va)) {
            if (entry_va != NULL) {
                *entry_va = e->va;
            }
            if (end_va != NULL) {
                *end_va = e->end_va;
            }
            if (fn_out != NULL) {
                *fn_out = e->fn;
            }
            return QS_OK;
        }
    }
    return QS_ERR_NOT_FOUND;
}

int qs_dispatch_call(QsDispatch *d, QsCpu *cpu, uint32_t va) {
    uint32_t i, target;
    QsFn fn = NULL;
    static int tr_init = 0;
    static uint32_t tr_lo[4], tr_hi[4];
    static int tr_n = 0;
    if (d == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    target = va & ~1u;
    if (!tr_init) {
        const char *env = getenv("QS_TRACE_DCALL_RANGE");
        tr_init = 1;
        if (env != NULL) {
            char buf[256];
            char *tok;
            snprintf(buf, sizeof buf, "%s", env);
            for (tok = strtok(buf, ","); tok != NULL && tr_n < 4;
                 tok = strtok(NULL, ",")) {
                unsigned long lo = 0, hi = 0;
                if (sscanf(tok, "%lx-%lx", &lo, &hi) == 2) {
                    tr_lo[tr_n] = (uint32_t)lo;
                    tr_hi[tr_n] = (uint32_t)hi;
                    tr_n++;
                }
            }
        }
    }
    if (tr_n > 0) {
        int ti;
        for (ti = 0; ti < tr_n; ti++) {
            if (target >= tr_lo[ti] && target < tr_hi[ti]) {
                fprintf(stderr, "QS_DCALL target=0x%08x lr=0x%08x sp=0x%08x r0=0x%08x\n",
                        (unsigned)target, (unsigned)cpu->r[14],
                        (unsigned)cpu->r[13], (unsigned)cpu->r[0]);
                fflush(stderr);
                break;
            }
        }
    }
    const QsDispatchEntry *found = NULL;
    if (d->sorted) {
        const QsDispatchEntry *e = dispatch_find_exact_sorted(d, target);
        if (e != NULL) {
            fn = e->fn;
            found = e;
        }
    } else {
        for (i = 0; i < d->count; i++) {
            if (d->entries[i].va == target) {
                fn = d->entries[i].fn;
                break;
            }
        }
    }
    if (fn == NULL) {
        uint32_t entry_va = 0u;
        if (qs_dispatch_find_containing(d, target, &entry_va, NULL, &fn) ==
            QS_OK) {
            /* Preserve the continuation PC in r[15] for the entry switch. */
            cpu->r[15] = target;
            if (d->sorted) {
                found = dispatch_find_exact_sorted(d, entry_va);
            }
        }
    }
    if (fn != NULL) {
        /* Compatibility guard: the cutscene evaluator calls this virtual
         * method with a null secondary node during cutscene teardown; the
         * guest callee dereferences it immediately. Skip that one call. */
        if (target == 0x00a946fcu) {
            static int guard_on = -1;
            if (guard_on < 0) {
                const char *g = getenv("QS_GUARD_A946FC");
                guard_on = (g == NULL || strcmp(g, "0") != 0) ? 1 : 0;
            }
            if (guard_on) {
                uint32_t pair = cpu->r[1];
                if (pair >= 0x10000u && pair < 0xf0000000u &&
                    (pair & 3u) == 0u) {
                    uint32_t second = qs_ld32(pair + 4u);
                    if (second == 0u) {
                        static unsigned guard_hits;
                        static int guard_log = -1;
                        if (guard_log < 0) {
                            guard_log = getenv("QS_GUARD_A946FC_LOG") != NULL ? 1 : 0;
                        }
                        if (guard_log && guard_hits < 64u) {
                            fprintf(stderr, "QS_GUARD_A946FC skip=%u pair=0x%08x\n",
                                    (unsigned)guard_hits, (unsigned)pair);
                            fflush(stderr);
                        }
                        guard_hits++;
                        /* The callee never ran: simulate its void return. */
                        cpu->r[15] = cpu->r[14] & ~1u;
                        d->calls++;
                        return QS_OK;
                    }
                }
            }
        }
        int dt = qs_dt_enabled();
        uint64_t t0 = dt ? qs_dt_now() : 0u;
        uint32_t slot = QS_DT_MAX;
        if (dt && found != NULL) {
            uintptr_t si = (uintptr_t)(found - d->entries);
            if (si < (uintptr_t)QS_DT_MAX) {
                slot = (uint32_t)si;
            }
        }
        if (dt) {
            qs_dt_total++;
            if (slot >= QS_DT_MAX) {
                qs_dt_null++;
            }
        }
        d->calls++;
        fn(cpu);
        if (dt && slot < QS_DT_MAX) {
            qs_dt_ticks[slot] += qs_dt_now() - t0;
            qs_dt_calls[slot]++;
            qs_dt_va[slot] = found->va;
        }
        return QS_OK;
    }
    d->missing_calls++;
    if (d->fallback != NULL) {
        int st = d->fallback(d->fallback_user, cpu, target);
        if (st == QS_OK) {
            d->fallback_calls++;
        }
        return st;
    }
    d->last_missing_va = target;
    return QS_ERR_NOT_FOUND;
}

/* ---- import bridge ----------------------------------------------------- */

int qs_import_init(QsImportBridge *b) {
    if (b == NULL) {
        return QS_ERR_ARG;
    }
    memset(b, 0, sizeof *b);
    return QS_OK;
}

void qs_import_destroy(QsImportBridge *b) {
    if (b == NULL) {
        return;
    }
    free(b->entries);
    free(b->slots);
    memset(b, 0, sizeof *b);
}

static uint32_t qs_import_name_hash(const char *name) {
    uint32_t h = 2166136261u;
    while (*name != '\0') {
        h ^= (uint32_t)(unsigned char)*name++;
        h *= 16777619u;
    }
    return h;
}

static int qs_import_slots_ensure(QsImportBridge *b, uint32_t needed) {
    uint32_t cap = b->slot_cap;
    uint32_t *slots;
    uint32_t i;
    if (cap != 0u && (uint64_t)needed * 10u < (uint64_t)cap * 7u) {
        return QS_OK;
    }
    cap = b->slot_cap == 0u ? 64u : b->slot_cap;
    while ((uint64_t)needed * 10u >= (uint64_t)cap * 7u) {
        if (cap > 0x7FFFFFFFu) {
            return QS_ERR_TOO_MANY;
        }
        cap *= 2u;
    }
    slots = (uint32_t *)calloc((size_t)cap, sizeof *slots);
    if (slots == NULL) {
        return QS_ERR_NOMEM;
    }
    for (i = 0u; i < b->count; i++) {
        uint32_t mask = cap - 1u;
        uint32_t pos = qs_import_name_hash(b->entries[i].name) & mask;
        while (slots[pos] != 0u) {
            pos = (pos + 1u) & mask;
        }
        slots[pos] = i + 1u;
    }
    free(b->slots);
    b->slots = slots;
    b->slot_cap = cap;
    return QS_OK;
}

int qs_import_find(const QsImportBridge *b, const char *name) {
    uint32_t i;
    if (b == NULL || name == NULL) {
        return -1;
    }
    if (b->slots != NULL && b->slot_cap != 0u) {
        uint32_t mask = b->slot_cap - 1u;
        uint32_t pos = qs_import_name_hash(name) & mask;
        for (;;) {
            uint32_t v = b->slots[pos];
            if (v == 0u) {
                return -1;
            }
            if (strcmp(b->entries[v - 1u].name, name) == 0) {
                return (int)(v - 1u);
            }
            pos = (pos + 1u) & mask;
        }
    }
    for (i = 0; i < b->count; i++) {
        if (strcmp(b->entries[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int qs_import_register(QsImportBridge *b, const char *name, QsImportFn fn,
                       void *user) {
    QsImportEntry *p;
    uint32_t mask, pos;
    int st;
    if (b == NULL || name == NULL || name[0] == '\0' || fn == NULL) {
        return QS_ERR_ARG;
    }
    if (strlen(name) >= QS_IMPORT_NAME_MAX) {
        return QS_ERR_RANGE;
    }
    if (qs_import_find(b, name) >= 0) {
        return QS_ERR_ARG;
    }
    if (b->count == b->cap) {
        uint32_t cap = b->cap == 0u ? 64u : b->cap * 2u;
        if (cap < b->cap) {
            return QS_ERR_TOO_MANY;
        }
        p = (QsImportEntry *)realloc(b->entries, (size_t)cap * sizeof *p);
        if (p == NULL) {
            return QS_ERR_NOMEM;
        }
        b->entries = p;
        b->cap = cap;
    }
    st = qs_import_slots_ensure(b, b->count + 1u);
    if (st != QS_OK) {
        return st;
    }
    memset(&b->entries[b->count], 0, sizeof b->entries[b->count]);
    snprintf(b->entries[b->count].name, QS_IMPORT_NAME_MAX, "%s", name);
    b->entries[b->count].fn = fn;
    b->entries[b->count].user = user;
    mask = b->slot_cap - 1u;
    pos = qs_import_name_hash(b->entries[b->count].name) & mask;
    while (b->slots[pos] != 0u) {
        pos = (pos + 1u) & mask;
    }
    b->slots[pos] = b->count + 1u;
    b->count++;
    return QS_OK;
}

static void import_log(QsImportBridge *b, uint32_t site, uint32_t target,
                       uint32_t sp) {
    uint32_t slot = b->log_count % QS_IMPORT_LOG_MAX;
    b->log[slot].site = site;
    b->log[slot].target = target;
    b->log[slot].sp = sp;
    b->log_count++;
}

static int g_gl_trace_on = 0;

void qs_exec_set_gl_trace(int on) {
    g_gl_trace_on = on ? 1 : 0;
}

static int import_invoke_index(QsImportBridge *b, QsGuestMemory *mem,
                               QsCpu *cpu, const char *symbol, int idx,
                               uint32_t site, uint32_t target) {
    import_log(b, site, target, cpu->r[13]);
    if (idx < 0) {
        b->missing_calls++;
        snprintf(b->missing, sizeof b->missing, "%s", symbol);
        return QS_ERR_NOT_FOUND;
    }
    b->calls++;
    {
        static int trace_gl = -1;
        if (trace_gl < 0) {
            trace_gl = getenv("QS_TRACE_GL") != NULL ? 1 : 0;
        }
        if ((trace_gl || g_gl_trace_on) && strncmp(symbol, "_gl", 3) == 0) {
            int _st;
            fprintf(stderr,
                    "QS_GL_CALL %s r0=0x%08x r1=0x%08x r2=0x%08x "
                    "r3=0x%08x lr=0x%08x\n",
                    symbol, (unsigned)cpu->r[0], (unsigned)cpu->r[1],
                    (unsigned)cpu->r[2], (unsigned)cpu->r[3],
                    (unsigned)cpu->r[14]);
            _st = b->entries[idx].fn(b->entries[idx].user, cpu, mem);
            fprintf(stderr, "QS_GL_RET %s r0=0x%08x st=%d\n", symbol,
                    (unsigned)cpu->r[0], _st);
            return _st;
        }
    }
    return b->entries[idx].fn(b->entries[idx].user, cpu, mem);
}

int qs_import_call(QsImportBridge *b, QsGuestMemory *mem, QsCpu *cpu,
                   const char *symbol, uint32_t site) {
    int idx;
    if (b == NULL || mem == NULL || cpu == NULL || symbol == NULL) {
        return QS_ERR_ARG;
    }
    idx = qs_import_find(b, symbol);
    return import_invoke_index(b, mem, cpu, symbol, idx, site, 0u);
}

int qs_import_call_index(QsImportBridge *b, QsGuestMemory *mem, QsCpu *cpu,
                         int idx, const char *symbol, uint32_t site,
                         uint32_t target) {
    if (b == NULL || mem == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    if (idx >= 0 && (uint32_t)idx >= b->count) {
        return QS_ERR_ARG;
    }
    return import_invoke_index(b, mem, cpu, symbol != NULL ? symbol : "?",
                               idx, site, target);
}

int qs_stub_call(const QsLoadedImage *img, QsImportBridge *b,
                 QsGuestMemory *mem, QsCpu *cpu, uint32_t stub_va,
                 uint32_t site) {
    const char *symbol;
    int idx;
    if (img == NULL || b == NULL || mem == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    symbol = qs_find_stub_symbol(img, stub_va);
    if (symbol == NULL) {
        b->missing_calls++;
        snprintf(b->missing, sizeof b->missing, "<stub@0x%08x>",
                 (unsigned)stub_va);
        return QS_ERR_NOT_FOUND;
    }
    idx = qs_import_find(b, symbol);
    if (idx < 0) {
        uint32_t export_value = 0u;
        if (qs_find_export_value(img, symbol, &export_value) == QS_OK) {
            /* Stub points at a function defined by the binary itself. */
            cpu->r[15] = export_value & ~1u;
            return QS_REDIRECT;
        }
    }
    return import_invoke_index(b, mem, cpu, symbol, idx, site, stub_va);
}

/* ---- core import shims -------------------------------------------------- */

static int copy_out(QsCpu *cpu, QsGuestMemory *mem, uint32_t dst, uint32_t src,
                    uint32_t count, int allow_overlap) {
    uint8_t buf[256];
    uint32_t done = 0;
    {
        const char *we = getenv("QS_WATCH_ADDR");
        if (we != NULL && we[0] != '\0') {
            uint32_t watch_lo = (uint32_t)strtoul(we, NULL, 0);
            if (dst < watch_lo + 64u && dst + count > watch_lo) {
                fprintf(stderr, "QS_WATCHCPY src=0x%08x dst=0x%08x n=%u lr=0x%08x\n",
                        (unsigned)src, (unsigned)dst, (unsigned)count,
                        (unsigned)cpu->r[14]);
                {
                    const char *wr = getenv("QS_WREG");
                    if (wr != NULL && wr[0] != '\0') {
                        fprintf(stderr, "QS_CREG r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x r5=%08x r6=%08x r7=%08x r8=%08x r9=%08x r10=%08x r11=%08x r12=%08x sp=%08x lr=%08x\n",
                                (unsigned)cpu->r[0], (unsigned)cpu->r[1], (unsigned)cpu->r[2], (unsigned)cpu->r[3],
                                (unsigned)cpu->r[4], (unsigned)cpu->r[5], (unsigned)cpu->r[6], (unsigned)cpu->r[7],
                                (unsigned)cpu->r[8], (unsigned)cpu->r[9], (unsigned)cpu->r[10], (unsigned)cpu->r[11],
                                (unsigned)cpu->r[12], (unsigned)cpu->r[13], (unsigned)cpu->r[14]);
                    }
                }
            }
        }
    }
    {
        const char *be = getenv("QS_TRACE_BIGCOPY");
        if (be != NULL && be[0] != '\0' && count >= 1024u) {
            fprintf(stderr, "QS_BIGCOPY src=0x%08x dst=0x%08x n=%u lr=0x%08x\n",
                    (unsigned)src, (unsigned)dst, (unsigned)count,
                    (unsigned)cpu->r[14]);
            fflush(stderr);
        }
    }
    {
        const char *re = getenv("QS_COPY_RANGE");
        if (re != NULL && re[0] != '\0') {
            unsigned long rlo = 0ul, rhi = 0ul;
            if (sscanf(re, "%lx-%lx", &rlo, &rhi) == 2 && rlo < rhi) {
                uint32_t lo = (uint32_t)rlo, hi = (uint32_t)rhi;
                int src_hit = (src < hi && src + count > lo);
                int dst_hit = (dst < hi && dst + count > lo);
                if (src_hit || dst_hit) {
                    fprintf(stderr, "QS_RANGECPY src=0x%08x dst=0x%08x n=%u lr=0x%08x s=%d d=%d\n",
                            (unsigned)src, (unsigned)dst, (unsigned)count,
                            (unsigned)cpu->r[14], src_hit, dst_hit);
                    fflush(stderr);
                }
            }
        }
    }
    {
        const char *sr = getenv("QS_TRACE_SHAPE_REFILL");
        if (sr != NULL && sr[0] != '\0') {
            static int armed = 0, logged = 0;
            uint32_t refill_src = (uint32_t)strtoul(sr, NULL, 0);
            if (src == refill_src && dst == 0x807dfddcu && count == 4096u) {
                armed = 1;
                logged = 0;
                fprintf(stderr, "QS_SREFILL src=0x%08x dst=0x%08x\n", (unsigned)src, (unsigned)dst);
            } else if (armed && dst == 0x807dfddcu && count == 4096u) {
                armed = 0;
            } else if (armed && src >= 0x807dfddcu && src < 0x807dfddcu + 4096u && logged < 160) {
                uint32_t sp = cpu->r[13], i;
                logged++;
                fprintf(stderr, "QS_SREAD off=0x%03x n=%u dst=0x%08x lr=0x%08x sp=0x%08x",
                        (unsigned)(src - 0x807dfddcu), (unsigned)count,
                        (unsigned)dst, (unsigned)cpu->r[14], (unsigned)sp);
                for (i = 0u; i < 64u; i++) {
                    uint32_t w = 0u;
                    if (qs_mem_read32(mem, sp + i * 4u, &w) != QS_OK) break;
                    if (w >= 0x4000u && w < 0xf44000u) {
                        fprintf(stderr, " s%u=0x%08x", (unsigned)(i * 4u), (unsigned)(w & ~1u));
                    }
                }
                fprintf(stderr, "\n");
                fflush(stderr);
            }
            (void)0;
        }
    }
    if ((uint64_t)dst + count > 0x100000000ULL ||
        (uint64_t)src + count > 0x100000000ULL) {
        return QS_ERR_RANGE;
    }
    if (allow_overlap && dst > src && dst < src + count) {
        while (done < count) {
            uint32_t chunk = count - done;
            uint32_t off;
            int st;
            if (chunk > (uint32_t)sizeof buf) {
                chunk = (uint32_t)sizeof buf;
            }
            off = count - done - chunk;
            st = qs_mem_read(mem, src + off, buf, chunk);
            if (st != QS_OK) {
                return st;
            }
            st = qs_mem_write(mem, dst + off, buf, chunk);
            if (st != QS_OK) {
                return st;
            }
            done += chunk;
        }
    } else {
        while (done < count) {
            uint32_t chunk = count - done;
            int st;
            if (chunk > (uint32_t)sizeof buf) {
                chunk = (uint32_t)sizeof buf;
            }
            st = qs_mem_read(mem, src + done, buf, chunk);
            if (st != QS_OK) {
                return st;
            }
            st = qs_mem_write(mem, dst + done, buf, chunk);
            if (st != QS_OK) {
                return st;
            }
            done += chunk;
        }
    }
    cpu->r[0] = dst;
    return QS_OK;
}

static int shim_memset(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    uint32_t dst = cpu->r[0], val = cpu->r[1] & 0xFFu, count = cpu->r[2];
    uint8_t buf[256];
    uint32_t done = 0;
    (void)user;
    if ((uint64_t)dst + count > 0x100000000ULL) {
        return QS_ERR_RANGE;
    }
    memset(buf, (int)val, sizeof buf);
    while (done < count) {
        uint32_t chunk = count - done;
        int st;
        if (chunk > (uint32_t)sizeof buf) {
            chunk = (uint32_t)sizeof buf;
        }
        st = qs_mem_write(mem, dst + done, buf, chunk);
        if (st != QS_OK) {
            return st;
        }
        done += chunk;
    }
    cpu->r[0] = dst;
    return QS_OK;
}

static int shim_memcpy(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    return copy_out(cpu, mem, cpu->r[0], cpu->r[1], cpu->r[2], 0);
}

static int shim_memmove(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    return copy_out(cpu, mem, cpu->r[0], cpu->r[1], cpu->r[2], 1);
}

static int shim_getpid(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    cpu->r[0] = 0x1234u;
    return QS_OK;
}

static int shim_zero(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)mem;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int shim_stack_chk_fail(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    (void)user;
    (void)cpu;
    (void)mem;
    return QS_ERR_UNSUPPORTED;
}

int qs_core_imports_register(QsImportBridge *b) {
    int st;
    st = qs_import_register(b, "_memset", shim_memset, NULL);
    if (st == QS_OK) st = qs_import_register(b, "_memcpy", shim_memcpy, NULL);
    if (st == QS_OK) st = qs_import_register(b, "_memmove", shim_memmove, NULL);
    if (st == QS_OK) st = qs_import_register(b, "_getpid", shim_getpid, NULL);
    if (st == QS_OK) st = qs_import_register(b, "_syscall", shim_zero, NULL);
    if (st == QS_OK) st = qs_import_register(b, "_sysctl", shim_zero, NULL);
    if (st == QS_OK)
        st = qs_import_register(b, "___stack_chk_fail", shim_stack_chk_fail,
                                NULL);
    return st;
}

/* ---- initializer runner ------------------------------------------------- */

int qs_run_initializers(QsCpu *cpu, QsGuestMemory *mem,
                        const QsLoadedImage *img, QsDispatch *dispatch,
                        uint32_t max_entries, uint32_t *ran_out) {
    uint32_t total = 0, count = 0, limit, i;
    uint32_t *entries;
    int st;
    if (ran_out != NULL) {
        *ran_out = 0u;
    }
    if (cpu == NULL || mem == NULL || img == NULL || dispatch == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_initializer_entries(mem, img, NULL, 0u, &total);
    if (st == QS_OK) {
        return QS_OK; /* no initializers */
    }
    if (st != QS_ERR_TOO_MANY) {
        return st;
    }
    if (max_entries != 0u && total > max_entries) {
        return QS_ERR_TOO_MANY;
    }
    entries = (uint32_t *)malloc((size_t)total * sizeof *entries);
    if (entries == NULL) {
        return QS_ERR_NOMEM;
    }
    st = qs_initializer_entries(mem, img, entries, total, &count);
    if (st != QS_OK) {
        free(entries);
        return st;
    }
    limit = count;
    if (max_entries != 0u && limit > max_entries) {
        limit = max_entries;
    }
    for (i = 0; i < limit; i++) {
        st = qs_dispatch_call(dispatch, cpu, entries[i]);
        if (st != QS_OK) {
            free(entries);
            if (ran_out != NULL) {
                *ran_out = i;
            }
            return st;
        }
    }
    free(entries);
    if (ran_out != NULL) {
        *ran_out = limit;
    }
    return QS_OK;
}
