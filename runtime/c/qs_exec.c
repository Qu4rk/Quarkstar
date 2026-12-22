/* Quarkstar guest execution dispatcher, import bridge, and initializer runner
 * implementation. */
#include "qs_exec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    if (d->count > 0u && d->entries[d->count - 1u].va > target) {
        d->sorted = 0;
    }
    if (d->count == d->cap) {
        uint32_t cap = d->cap == 0u ? 64u : d->cap * 2u;
        if (cap < d->cap) {
            return QS_ERR_TOO_MANY;
        }
        p = (QsDispatchEntry *)realloc(d->entries, (size_t)cap * sizeof *p);
        if (p == NULL) {
            return QS_ERR_NOMEM;
        }
        d->entries = p;
        d->cap = cap;
    }
    d->entries[d->count].va = target;
    d->entries[d->count].end_va = end;
    d->entries[d->count].fn = fn;
    d->count++;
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
    if (d == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    target = va & ~1u;
    if (d->sorted) {
        const QsDispatchEntry *e = dispatch_find_exact_sorted(d, target);
        if (e != NULL) {
            fn = e->fn;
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
        }
    }
    if (fn != NULL) {
        d->calls++;
        fn(cpu);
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
    memset(b, 0, sizeof *b);
}

int qs_import_find(const QsImportBridge *b, const char *name) {
    uint32_t i;
    if (b == NULL || name == NULL) {
        return -1;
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
    memset(&b->entries[b->count], 0, sizeof b->entries[b->count]);
    snprintf(b->entries[b->count].name, QS_IMPORT_NAME_MAX, "%s", name);
    b->entries[b->count].fn = fn;
    b->entries[b->count].user = user;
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

static int import_invoke(QsImportBridge *b, QsGuestMemory *mem, QsCpu *cpu,
                         const char *symbol, uint32_t site, uint32_t target) {
    int idx;
    import_log(b, site, target, cpu->r[13]);
    idx = qs_import_find(b, symbol);
    if (idx < 0) {
        b->missing_calls++;
        snprintf(b->missing, sizeof b->missing, "%s", symbol);
        return QS_ERR_NOT_FOUND;
    }
    b->calls++;
    if (getenv("QS_TRACE_GL") != NULL && strncmp(symbol, "_gl", 3) == 0) {
        int _st;
        fprintf(stderr, "QS_GL_CALL %s r0=0x%08x r1=0x%08x r2=0x%08x "
                "r3=0x%08x lr=0x%08x\n",
                symbol, (unsigned)cpu->r[0], (unsigned)cpu->r[1],
                (unsigned)cpu->r[2], (unsigned)cpu->r[3],
                (unsigned)cpu->r[14]);
        _st = b->entries[idx].fn(b->entries[idx].user, cpu, mem);
        fprintf(stderr, "QS_GL_RET %s r0=0x%08x st=%d\n", symbol,
                (unsigned)cpu->r[0], _st);
        return _st;
    }
    return b->entries[idx].fn(b->entries[idx].user, cpu, mem);
}

int qs_import_call(QsImportBridge *b, QsGuestMemory *mem, QsCpu *cpu,
                   const char *symbol, uint32_t site) {
    if (b == NULL || mem == NULL || cpu == NULL || symbol == NULL) {
        return QS_ERR_ARG;
    }
    return import_invoke(b, mem, cpu, symbol, site, 0u);
}

int qs_stub_call(const QsLoadedImage *img, QsImportBridge *b,
                 QsGuestMemory *mem, QsCpu *cpu, uint32_t stub_va,
                 uint32_t site) {
    const char *symbol;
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
    if (qs_import_find(b, symbol) < 0) {
        uint32_t export_value = 0u;
        if (qs_find_export_value(img, symbol, &export_value) == QS_OK) {
            /* Stub points at a function defined by the binary itself. */
            cpu->r[15] = export_value & ~1u;
            return QS_REDIRECT;
        }
    }
    return import_invoke(b, mem, cpu, symbol, site, stub_va);
}

/* ---- core import shims -------------------------------------------------- */

static int copy_out(QsCpu *cpu, QsGuestMemory *mem, uint32_t dst, uint32_t src,
                    uint32_t count, int allow_overlap) {
    uint8_t buf[256];
    uint32_t done = 0;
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
