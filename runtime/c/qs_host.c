/* Quarkstar C runtime host wiring. Original code; no game data. */
#include "qs_host.h"
#include "qs_host_sdl.h"
#include "qs_platform_extra.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void host_error(QsHost *h, const char *msg, uint32_t value) {
    if (h == NULL) {
        return;
    }
    snprintf(h->last_error, sizeof h->last_error, "%s 0x%08x", msg,
             (unsigned)value);
}

static uint32_t host_ring_pc[64];
static uint32_t host_ring_lr[64];
static uint32_t host_ring_n;

static void host_fault(void *user, uint32_t addr, int is_write) {
    QsHost *h = (QsHost *)user;
    uint32_t i;
    if (h == NULL) {
        return;
    }
    fprintf(stderr, "QS_HOST_RING");
    for (i = 0u; i < host_ring_n && i < 64u; i++) {
        uint32_t k = (host_ring_n - 1u - i) & 63u;
        fprintf(stderr, " %08x", (unsigned)host_ring_pc[k]);
    }
    fprintf(stderr, "\n");
    fprintf(stderr,
            "QS_HOST_FAULT stage=%s init=%u addr=0x%08x write=%d "
            "pc=0x%08x lr=0x%08x sp=0x%08x dispatch_steps=%u calls=%u\n",
            h->stage != NULL ? h->stage : "?", (unsigned)h->initializer_index,
            (unsigned)addr, is_write, (unsigned)h->cpu.r[15],
            (unsigned)h->cpu.r[14], (unsigned)h->cpu.r[13],
            (unsigned)h->dispatch_steps, (unsigned)h->dispatch.calls);
    fprintf(stderr,
            "QS_HOST_REGS r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x "
            "r4=0x%08x r5=0x%08x r6=0x%08x r7=0x%08x r8=0x%08x r9=0x%08x "
            "r10=0x%08x r11=0x%08x r12=0x%08x\n",
            (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1],
            (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3],
            (unsigned)h->cpu.r[4], (unsigned)h->cpu.r[5],
            (unsigned)h->cpu.r[6], (unsigned)h->cpu.r[7],
            (unsigned)h->cpu.r[8], (unsigned)h->cpu.r[9],
            (unsigned)h->cpu.r[10], (unsigned)h->cpu.r[11],
            (unsigned)h->cpu.r[12]);
    {
        uint32_t fp = h->cpu.r[7];
        uint32_t depth;
        fprintf(stderr, "QS_HOST_CALLSTACK r7=0x%08x lr=0x%08x sp=0x%08x\n",
                (unsigned)h->cpu.r[7], (unsigned)h->cpu.r[14],
                (unsigned)h->cpu.r[13]);
        for (depth = 0u; depth < 24u && fp >= 0x60000000u && fp < 0x70000000u;
             depth++) {
            uint32_t prev = 0u, ret = 0u;
            if (qs_mem_read32(&h->mem, fp, &prev) != QS_OK ||
                qs_mem_read32(&h->mem, fp + 4u, &ret) != QS_OK) {
                break;
            }
            fprintf(stderr, "QS_HOST_FRAME %u fp=0x%08x ret=0x%08x\n",
                    (unsigned)depth, (unsigned)fp, (unsigned)ret);
            if (prev <= fp || prev >= 0x70000000u) {
                break;
            }
            fp = prev;
        }
    }
    fflush(stderr);
}


/* Bind cells for imported data symbols: constant CFString pointers, the ctype
 * table, geometry constants, static empty string reps and VTT arrays. Mirrors
 * runtime/executor.py GuestExecutor._symbol_cell. */
static const struct {
    const char *symbol;
    const char *text;
} host_constant_symbols[] = {
    {"_kCFBundleVersionKey", "CFBundleVersion"},
    {"_kSecClass", "class"},
    {"_kSecClassGenericPassword", "genp"},
    {"_kSecAttrAccessGroup", "agrp"},
    {"_kSecAttrAccount", "acct"},
    {"_kSecAttrDescription", "desc"},
    {"_kSecAttrGeneric", "gena"},
    {"_kSecAttrLabel", "labl"},
    {"_kSecAttrService", "svce"},
    {"_kSecValueData", "v_Data"},
    {"_kSecReturnAttributes", "r_Attributes"},
    {"_kSecReturnData", "r_Data"},
    {"_kSecMatchLimit", "m_Limit"},
    {"_kSecMatchLimitOne", "m_LimitOne"},
};

static uint32_t host_heap_cell(QsHost *h, uint32_t size, uint32_t align) {
    int err = 0;
    uint32_t addr = qs_heap_alloc(&h->heap, size, align, &err);
    if (addr != 0u) {
        uint32_t n = size < 0x440u ? size : 0x440u;
        uint8_t *buf = (uint8_t *)malloc(n);
        if (buf == NULL) {
            return 0u;
        }
        memset(buf, 0, n);
        (void)qs_mem_write(&h->mem, addr, buf, n);
        free(buf);
    }
    return addr;
}

static int host_is_data_symbol(const char *symbol) {
    static const char *exact[] = {
        "__DefaultRuneLocale", "_CGAffineTransformIdentity", "_CGRectZero",
        "_CGSizeZero", "_mach_task_self_", "___stack_chk_guard",
        "_UIWindowLevelNormal", "_UIBackgroundTaskInvalid",
        "__NSConcreteGlobalBlock", "__NSConcreteStackBlock",
        "__objc_empty_cache", "__objc_empty_vtable", "___stdinp",
        "___stdoutp", "___stderrp", "__dispatch_main_q",
        "___CFConstantStringClassReference",
    };
    size_t i;
    if (symbol == NULL) {
        return 0;
    }
    for (i = 0u; i < sizeof exact / sizeof exact[0]; i++) {
        if (strcmp(symbol, exact[i]) == 0) {
            return 1;
        }
    }
    if (strncmp(symbol, "_k", 2u) == 0 || strncmp(symbol, "_NS", 3u) == 0 ||
        strncmp(symbol, "_UI", 3u) == 0 || strncmp(symbol, "_GC", 3u) == 0 ||
        strncmp(symbol, "_GK", 3u) == 0 || strncmp(symbol, "_MP", 3u) == 0 ||
        strncmp(symbol, "_CTRadio", 8u) == 0 ||
        strstr(symbol, "_S_empty_rep_storage") != NULL ||
        strncmp(symbol, "__ZTT", 5u) == 0) {
        return 1;
    }
    return 0;
}

static int host_bind_cached_cell(QsHost *h, const char *symbol,
                                 uint32_t *value_out) {
    size_t i;
    uint32_t cell = 0u, j;
    for (i = 0u; i < h->bind_cell_count; i++) {
        if (strcmp(h->bind_cells[i].symbol, symbol) == 0) {
            *value_out = h->bind_cells[i].addr;
            return QS_OK;
        }
    }
    if (strcmp(symbol, "__DefaultRuneLocale") == 0) {
        static const uint32_t A = 0x100, C = 0x200, D = 0x400, G = 0x800,
                              L = 0x1000, P = 0x2000, S = 0x4000, U = 0x8000,
                              X = 0x10000, B = 0x20000, R = 0x40000;
        uint32_t c;
        cell = host_heap_cell(h, 0x440u, 16u);
        if (cell == 0u) {
            return QS_ERR_RANGE;
        }
        for (c = 0u; c < 256u; c++) {
            uint32_t mask;
            if (c >= 0x80u) {
                mask = 0u;
            } else if (c < 0x20u || c == 0x7Fu) {
                mask = C;
                if (c >= 9u && c <= 13u) {
                    mask |= S;
                }
                if (c == 9u) {
                    mask |= B;
                }
            } else if (c == 0x20u) {
                mask = S | B | R;
            } else if (c >= 0x30u && c <= 0x39u) {
                mask = D | X | G | R;
            } else if (c >= 0x41u && c <= 0x5Au) {
                mask = A | U | G | R;
                if (c <= 0x46u) {
                    mask |= X;
                }
            } else if (c >= 0x61u && c <= 0x7Au) {
                mask = A | L | G | R;
                if (c <= 0x66u) {
                    mask |= X;
                }
            } else {
                mask = P | G | R;
            }
            (void)qs_mem_write32(&h->mem, cell + 0x34u + 4u * c, mask);
        }
        goto cache_cell;
    }
    if (strcmp(symbol, "_CGAffineTransformIdentity") == 0) {
        static const uint32_t identity[6] = {0x3F800000u, 0u, 0u,
                                             0x3F800000u, 0u, 0u};
        cell = host_heap_cell(h, 24u, 16u);
        if (cell == 0u) {
            return QS_ERR_RANGE;
        }
        for (i = 0u; i < 6u; i++) {
            (void)qs_mem_write32(&h->mem, cell + 4u * (uint32_t)i,
                                 identity[i]);
        }
        goto cache_cell;
    }
    if (strcmp(symbol, "_mach_task_self_") == 0) {
        cell = host_heap_cell(h, 4u, 8u);
        if (cell == 0u) {
            return QS_ERR_RANGE;
        }
        (void)qs_mem_write32(&h->mem, cell, 2u);
        goto cache_cell;
    }
    if (strcmp(symbol, "_UIBackgroundTaskInvalid") == 0) {
        cell = host_heap_cell(h, 4u, 8u);
        if (cell == 0u) {
            return QS_ERR_RANGE;
        }
        (void)qs_mem_write32(&h->mem, cell, 0xFFFFFFFFu);
        goto cache_cell;
    }
    if (strcmp(symbol, "_UIWindowLevelNormal") == 0 ||
        strcmp(symbol, "_CGRectZero") == 0 ||
        strcmp(symbol, "_CGSizeZero") == 0) {
        cell = host_heap_cell(h, strcmp(symbol, "_CGRectZero") == 0 ? 16u : 8u,
                              16u);
        if (cell == 0u) {
            return QS_ERR_RANGE;
        }
        goto cache_cell;
    }
    cell = host_heap_cell(h, 512u, 16u);
    if (cell == 0u) {
        return QS_ERR_RANGE;
    }
    if (strcmp(symbol, "___stack_chk_guard") == 0) {
        (void)qs_mem_write32(&h->mem, cell, 0xA5A5A5A5u);
    } else if (strcmp(symbol, "__objc_empty_cache") == 0 ||
               strcmp(symbol, "__objc_empty_vtable") == 0) {
        (void)qs_mem_write32(&h->mem, cell, 0u);
    } else if (strstr(symbol, "_S_empty_rep_storage") != NULL) {
        (void)qs_mem_write32(&h->mem, cell + 8u, 0xFFFFFFFFu);
    } else if (strncmp(symbol, "__ZTT", 5u) == 0) {
        if (h->fake_vtable_addr == 0u) {
            uint32_t fv = host_heap_cell(h, 32u, 8u);
            if (fv == 0u) {
                return QS_ERR_RANGE;
            }
            h->fake_vtable_addr = fv + 12u;
        }
        for (j = 0u; j < 512u; j += 4u) {
            (void)qs_mem_write32(&h->mem, cell + j, h->fake_vtable_addr);
        }
    } else {
        for (i = 0u; i < sizeof host_constant_symbols /
                            sizeof host_constant_symbols[0]; i++) {
            if (strcmp(symbol, host_constant_symbols[i].symbol) == 0) {
                uint32_t str =
                    qs_foundation_make_nsstring(&h->foundation,
                                                host_constant_symbols[i].text);
                if (str != 0u) {
                    (void)qs_mem_write32(&h->mem, cell, str);
                }
                break;
            }
        }
        if (i == sizeof host_constant_symbols /
                     sizeof host_constant_symbols[0] &&
            (strncmp(symbol, "_kCF", 4u) == 0 ||
             strncmp(symbol, "_NS", 3u) == 0 ||
             strncmp(symbol, "_UI", 3u) == 0 ||
             strncmp(symbol, "_GC", 3u) == 0 ||
             strncmp(symbol, "_GK", 3u) == 0 ||
             strncmp(symbol, "_MP", 3u) == 0)) {
            uint32_t str =
                qs_foundation_make_nsstring(&h->foundation, symbol + 1u);
            if (str != 0u) {
                (void)qs_mem_write32(&h->mem, cell, str);
            }
        }
    }
cache_cell:
    if (h->bind_cell_count == h->bind_cell_cap) {
        uint32_t cap = h->bind_cell_cap == 0u ? 64u : h->bind_cell_cap * 2u;
        QsHostBindCell *p;
        if (cap < h->bind_cell_cap) {
            return QS_ERR_TOO_MANY;
        }
        p = (QsHostBindCell *)realloc(h->bind_cells,
                                      (size_t)cap * sizeof *p);
        if (p == NULL) {
            return QS_ERR_NOMEM;
        }
        h->bind_cells = p;
        h->bind_cell_cap = cap;
    }
    {
        size_t n = strlen(symbol) + 1u;
        char *name = (char *)malloc(n);
        if (name == NULL) {
            return QS_ERR_NOMEM;
        }
        memcpy(name, symbol, n);
        h->bind_cells[h->bind_cell_count].symbol = name;
        h->bind_cells[h->bind_cell_count].addr = cell;
        h->bind_cell_count++;
    }
    *value_out = cell;
    return QS_OK;
}

static int host_bind_data_symbol(QsHost *h, const char *symbol,
                                 uint32_t *value_out) {
    if (!host_is_data_symbol(symbol)) {
        return QS_ERR_NOT_FOUND;
    }
    return host_bind_cached_cell(h, symbol, value_out);
}
static int host_guest_call(void *user, uint32_t entry, const uint32_t *args,
                           uint32_t nargs, uint32_t *result) {
    QsHost *h = (QsHost *)user;
    QsCpu saved;
    int saved_returned, saved_running;
    const char *saved_stage;
    uint32_t steps = 0u, i;
    int st;
    if (h == NULL || result == NULL) {
        return QS_ERR_ARG;
    }
    saved = h->cpu;
    saved_returned = h->returned;
    saved_running = h->running_initializers;
    saved_stage = h->stage;
    for (i = 0u; i < 16u; i++) {
        h->cpu.r[i] = 0u;
    }
    h->cpu.r[13] = saved.r[13];
    h->cpu.r[14] = 0u;
    for (i = 0u; i < nargs && i < 4u; i++) {
        h->cpu.r[i] = args[i];
    }
    h->cpu.r[15] = entry & ~1u;
    h->returned = 0;
    h->running_initializers = 1;
    h->stage = "callback";
    st = qs_host_run(h, 2000000u, &steps);
    if (st == QS_OK && !h->returned) {
        st = QS_ERR_TIMEOUT;
        host_error(h, "guest callback did not return at", entry & ~1u);
    }
    if (st == QS_OK) {
        *result = h->cpu.r[0];
    }
    h->cpu = saved;
    h->returned = saved_returned;
    h->running_initializers = saved_running;
    h->stage = saved_stage;
    return st;
}

static int host_libc_invoke(void *user, QsCpu *cpu, uint32_t entry,
                            const uint32_t *args, uint32_t nargs,
                            uint32_t *result) {
    QsHost *h = (QsHost *)user;
    QsCpu saved;
    uint32_t i, steps = 0u;
    int st;
    if (h == NULL || cpu == NULL || result == NULL) {
        return QS_ERR_ARG;
    }
    saved = h->cpu;
    h->cpu = *cpu;
    for (i = 0u; i < nargs && i < 4u; i++) {
        h->cpu.r[i] = args[i];
    }
    st = qs_host_call(h, entry, 1000000u, &steps);
    if (st == QS_OK) {
        *result = h->cpu.r[0];
        *cpu = h->cpu;
    }
    h->cpu = saved;
    return st;
}

static int host_resolve_bind(void *user, const QsLoadedImage *img,
                             const QsBindRecord *bind, const char *symbol,
                             uint32_t *value_out) {
    QsHost *h = (QsHost *)user;
    uint32_t value = 0u;
    if (h == NULL || img == NULL || symbol == NULL || value_out == NULL) {
        return QS_ERR_ARG;
    }
    if (bind != NULL && bind->kind == QS_BIND_KIND_LAZY) {
        if (qs_find_stub_address(img, symbol, &value) == QS_OK) {
            *value_out = value;
        } else {
            *value_out = 0u;
        }
        return QS_OK;
    }
    if (strncmp(symbol, "_OBJC_CLASS_$_", 14u) == 0 ||
        strncmp(symbol, "_OBJC_METACLASS_$_", 18u) == 0) {
        if (qs_objc_resolve_symbol(&h->objc, &h->mem, &h->heap, symbol,
                                   &value) == QS_OK) {
            *value_out = value;
            return QS_OK;
        }
    }
    if (qs_find_export_value(img, symbol, &value) == QS_OK) {
        *value_out = value;
        return QS_OK;
    }
    if (qs_find_stub_address(img, symbol, &value) == QS_OK) {
        *value_out = value;
        return QS_OK;
    }
    if (host_bind_data_symbol(h, symbol, &value) == QS_OK) {
        if (getenv("QS_TRACE_IMPORTS") != NULL &&
            strstr(symbol, "empty_rep_storage") != NULL) {
            fprintf(stderr, "QS_BIND_EMPTY addr=0x%08x sym=%s value=0x%08x\n",
                    bind != NULL ? (unsigned)bind->address : 0u, symbol,
                    (unsigned)value);
        }
        *value_out = value;
        return QS_OK;
    }
    /* Every remaining data or unknown symbol gets a cached writable guest
     * cell, matching the Python reference _symbol_cell behavior. */
    if (host_bind_cached_cell(h, symbol, &value) == QS_OK) {
        *value_out = value;
        return QS_OK;
    }
    h->unresolved_binds++;
    *value_out = 0u;
    (void)bind;
    return QS_OK;
}

static int host_register_all(QsHost *h) {
    int st;
    st = qs_core_imports_register(&h->imports);
    if (st != QS_OK) {
        return st;
    }
    st = qs_foundation_register_imports(&h->imports, &h->foundation);
    if (st != QS_OK) {
        return st;
    }
    st = qs_libc_register_imports(&h->imports, &h->libc);
    if (st != QS_OK) {
        return st;
    }
    st = qs_gcd_register_imports(&h->imports, &h->gcd);
    if (st != QS_OK) {
        return st;
    }
    st = qs_services_register_imports(&h->imports, &h->services);
    if (st != QS_OK) {
        return st;
    }
    st = qs_cxx_register(&h->imports, &h->cxx);
    if (st != QS_OK) {
        return st;
    }
    st = qs_sjlj_register_imports(&h->imports, &h->sjlj);
    if (st != QS_OK) {
        return st;
    }
    st = qs_objc_bridge_register(&h->imports, &h->objc_bridge);
    if (st != QS_OK) {
        return st;
    }
    st = qs_platform_register_extra(&h->imports, &h->foundation, &h->libc);
    if (st != QS_OK) {
        return st;
    }
    st = qs_gles_register_imports(&h->imports, &h->gles);
    if (st != QS_OK) {
        return st;
    }
    st = qs_audio_register_imports(&h->imports, &h->audio);
    if (st != QS_OK) {
        return st;
    }
    h->imports_registered = 1u;
    return QS_OK;
}

int qs_host_init(QsHost *h, const uint8_t *data, uint32_t size,
                 const char *bundle_root, const char *data_root,
                 const char *argv0) {
    const char *argv[1];
    int st;
    if (h == NULL || data == NULL || size == 0u) {
        return QS_ERR_ARG;
    }
    memset(h, 0, sizeof *h);
    h->stage = "init";
    qs_guest_set_fault_hook(host_fault, h);

    st = qs_mem_init(&h->mem);
    if (st != QS_OK) {
        return st;
    }
    h->mem_initialized = 1;

    st = qs_load_macho(&h->mem, data, size, &h->image);
    if (st != QS_OK) {
        if (h->image.error[0] != '\0') {
            snprintf(h->last_error, sizeof h->last_error, "%s",
                     h->image.error);
        } else {
            host_error(h, "load failed", (uint32_t)st);
        }
        goto fail;
    }
    h->image_loaded = 1;

    st = qs_heap_init(&h->heap, &h->mem, 0x60000000u, 0x01000000u);
    if (st != QS_OK) {
        goto fail;
    }
    h->heap_initialized = 1;

    st = qs_dispatch_init(&h->dispatch);
    if (st != QS_OK) {
        goto fail;
    }
    h->dispatch_initialized = 1;

    st = qs_import_init(&h->imports);
    if (st != QS_OK) {
        goto fail;
    }
    h->imports_initialized = 1;

    qs_sjlj_init(&h->sjlj);

    st = qs_objc_parse(&h->objc, &h->mem, &h->image);
    if (st != QS_OK) {
        goto fail;
    }
    h->objc_initialized = 1;

    qs_objc_bridge_init(&h->objc_bridge, &h->objc, &h->mem, &h->heap);

    st = qs_vfs_init(&h->vfs, bundle_root, data_root);
    if (st != QS_OK) {
        goto fail;
    }
    h->vfs_initialized = 1;
    if (bundle_root != NULL && bundle_root[0] != '\0') {
        st = qs_vfs_set_cwd(&h->vfs, QS_VFS_BUNDLE_PREFIX);
        if (st != QS_OK) {
            goto fail;
        }
    }

    st = qs_foundation_init(&h->foundation, &h->objc_bridge, &h->objc,
                            &h->mem, &h->heap, &h->vfs, &h->image);
    if (st != QS_OK) {
        goto fail;
    }
    h->foundation_initialized = 1;
    qs_foundation_set_guest_call(&h->foundation, host_guest_call, h);

    qs_cxx_init(&h->cxx, &h->mem, &h->heap);
    qs_cxx_set_sjlj(&h->cxx, &h->sjlj);
    h->cxx_initialized = 1;

    st = qs_libc_init(&h->libc, &h->mem, &h->heap, &h->vfs);
    if (st != QS_OK) {
        goto fail;
    }
    h->libc_initialized = 1;
    qs_libc_set_invoke(&h->libc, host_libc_invoke, h);

    st = qs_gcd_init(&h->gcd, &h->mem, &h->heap, &h->dispatch);
    if (st != QS_OK) {
        goto fail;
    }
    h->gcd_initialized = 1;

    qs_services_init(&h->services);

    qs_gles_init(&h->gles, &h->mem, &h->heap);
    h->gles_initialized = 1;
    qs_angle_init(&h->angle, 1280u, 720u);
    h->angle_initialized = 1;
    qs_hooks_init(&h->hooks,
                  "071dc23adfa06b55371dd689da74a6f5b80279e0dbc4b32cf985e732c4ef9d50");
    h->hooks_initialized = 1;
    qs_mixer_init(&h->mixer, QS_MIXER_SAMPLE_RATE);
    h->mixer_initialized = 1;
    qs_audio_init(&h->audio, &h->mem, &h->heap);
    h->audio_initialized = 1;
    qs_audio_attach_mixer(&h->audio, &h->mixer);
    qs_audio_device_init(&h->audio_device, QS_MIXER_SAMPLE_RATE, 1024u);
    h->audio_device_initialized = 1;
    qs_input_init(&h->input);
    h->input_initialized = 1;
    qs_input_set_logical_size(&h->input, 1280u, 720u);
    qs_adapt_init(&h->adapt,
                  "071dc23adfa06b55371dd689da74a6f5b80279e0dbc4b32cf985e732c4ef9d50");
    h->adapt_initialized = 1;
    qs_media_init(&h->media);
    h->media_initialized = 1;
    if (data_root != NULL && data_root[0] != '\0') {
        char save_root[QS_SAVE_PATH_MAX];
        if (snprintf(save_root, sizeof save_root, "%s/saves/default",
                     data_root) > 0 &&
            qs_save_init(&h->saves, save_root, 3u) == QS_OK) {
            h->saves_initialized = 1;
        }
    }

    st = host_register_all(h);
    if (st != QS_OK) {
        host_error(h, "import registration failed", (uint32_t)st);
        goto fail;
    }

    st = qs_apply_rebases(&h->mem, &h->image, 0);
    if (st != QS_OK) {
        host_error(h, "rebase failed", (uint32_t)st);
        goto fail;
    }
    st = qs_apply_bindings(&h->mem, &h->image, host_resolve_bind, h);
    if (st != QS_OK) {
        host_error(h, "bind failed", (uint32_t)st);
        goto fail;
    }

    argv[0] = argv0 != NULL ? argv0 : "gangstar4";
    st = qs_setup_process(&h->mem, &h->image, 1, argv, 0, NULL, &h->process);
    if (st != QS_OK) {
        host_error(h, "process setup failed", (uint32_t)st);
        goto fail;
    }
    qs_guest_bind_memory(&h->mem);
    qs_host_reset_entry(h);
    h->stage = "ready";
    return QS_OK;

fail:
    {
        char saved[QS_HOST_ERROR_MAX];
        memcpy(saved, h->last_error, sizeof saved);
        qs_host_destroy(h);
        memcpy(h->last_error, saved, sizeof saved);
    }
    return st != QS_OK ? st : QS_ERR_FORMAT;
}

void qs_host_reset_entry(QsHost *h) {
    if (h == NULL) {
        return;
    }
    memset(&h->cpu, 0, sizeof h->cpu);
    h->cpu.r[0] = h->process.r0;
    h->cpu.r[1] = h->process.r1;
    h->cpu.r[2] = h->process.r2;
    h->cpu.r[13] = h->process.sp;
    h->cpu.r[14] = h->process.lr;
    h->cpu.r[15] = h->process.entry_pc;
    h->returned = 0;
}

void qs_host_destroy(QsHost *h) {
    if (h == NULL) {
        return;
    }
    qs_guest_unbind_memory();
    qs_guest_set_fault_hook(NULL, NULL);
    if (h->sdl != NULL) {
        qs_host_sdl_destroy(h);
    }
    if (h->audio_device_initialized) {
        qs_audio_device_destroy(&h->audio_device);
    }
    if (h->saves_initialized) {
        qs_save_destroy(&h->saves);
    }
    if (h->media_initialized) {
        qs_media_destroy(&h->media);
    }
    if (h->input_initialized) {
        qs_input_destroy(&h->input);
    }
    if (h->mixer_initialized) {
        qs_mixer_destroy(&h->mixer);
    }
    if (h->audio_initialized) {
        qs_audio_destroy(&h->audio);
    }
    if (h->gles_initialized) {
        qs_gles_real_detach(&h->gles);
    }
    if (h->angle_initialized) {
        qs_angle_destroy(&h->angle);
    }
    if (h->gles_initialized) {
        qs_gles_destroy(&h->gles);
    }
    if (h->bind_cells != NULL) {
        uint32_t bi;
        for (bi = 0u; bi < h->bind_cell_count; bi++) {
            free(h->bind_cells[bi].symbol);
        }
        free(h->bind_cells);
    }
    if (h->foundation_initialized) {
        qs_foundation_destroy(&h->foundation);
    }
    if (h->gcd_initialized) {
        qs_gcd_destroy(&h->gcd);
    }
    if (h->libc_initialized) {
        qs_libc_destroy(&h->libc);
    }
    if (h->cxx_initialized) {
        qs_cxx_destroy(&h->cxx);
    }
    if (h->vfs_initialized) {
        qs_vfs_destroy(&h->vfs);
    }
    if (h->objc_initialized) {
        qs_objc_destroy(&h->objc);
    }
    if (h->imports_initialized) {
        qs_import_destroy(&h->imports);
    }
    if (h->dispatch_initialized) {
        qs_dispatch_destroy(&h->dispatch);
    }
    if (h->heap_initialized) {
        qs_heap_destroy(&h->heap);
    }
    if (h->image_loaded) {
        qs_image_destroy(&h->image);
    }
    if (h->mem_initialized) {
        qs_mem_destroy(&h->mem);
    }
    memset(h, 0, sizeof *h);
}

int qs_host_run_initializers(QsHost *h, uint32_t max_entries,
                             uint32_t *ran_out) {
    QsCpu saved;
    uint32_t total = 0u, count = 0u, limit, i, ran = 0u;
    uint32_t *entries = NULL;
    int saved_returned;
    int st;
    if (ran_out != NULL) {
        *ran_out = 0u;
    }
    if (h == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_initializer_entries(&h->mem, &h->image, NULL, 0u, &total);
    if (st == QS_OK) {
        return QS_OK;
    }
    if (st != QS_ERR_TOO_MANY) {
        host_error(h, "initializer scan failed", (uint32_t)st);
        return st;
    }
    if (max_entries != 0u && total > max_entries) {
        return QS_ERR_TOO_MANY;
    }
    entries = (uint32_t *)malloc((size_t)total * sizeof *entries);
    if (entries == NULL) {
        return QS_ERR_NOMEM;
    }
    st = qs_initializer_entries(&h->mem, &h->image, entries, total, &count);
    if (st != QS_OK) {
        free(entries);
        host_error(h, "initializer load failed", (uint32_t)st);
        return st;
    }
    limit = count;
    if (max_entries != 0u && limit > max_entries) {
        limit = max_entries;
    }
    saved = h->cpu;
    saved_returned = h->returned;
    h->running_initializers = 1;
    h->stage = "initializers";
    for (i = 0u; i < limit; i++) {
        uint32_t steps = 0u;
        h->initializer_index = i + 1u;
        h->cpu.r[13] = saved.r[13];
        h->cpu.r[14] = 0u;
        h->cpu.r[0] = 0u;
        h->cpu.r[1] = 0u;
        h->cpu.r[2] = 0u;
        h->cpu.r[3] = 0u;
        h->cpu.r[15] = entries[i] & ~1u;
        h->returned = 0;
        st = qs_host_run(h, 2000000u, &steps);
        if (st == QS_OK && !h->returned) {
            st = QS_ERR_TIMEOUT;
            host_error(h, "initializer did not return at", entries[i] & ~1u);
        } else if (st != QS_OK && h->last_error[0] == '\0') {
            host_error(h, "initializer failed at", entries[i] & ~1u);
        }
        if (st != QS_OK) {
            break;
        }
        ran = i + 1u;
    }
    h->running_initializers = 0;
    h->initializer_index = 0u;
    h->cpu = saved;
    h->returned = saved_returned;
    h->initializers_ran += ran;
    h->stage = "ready";
    free(entries);
    if (ran_out != NULL) {
        *ran_out = ran;
    }
    return st;
}

static int host_is_stub(const QsHost *h, uint32_t pc) {
    uint32_t i;
    for (i = 0u; i < h->image.stub_count; i++) {
        if ((h->image.stubs[i].addr & ~1u) == pc) {
            return 1;
        }
    }
    return 0;
}

int qs_host_run(QsHost *h, uint32_t max_dispatches, uint32_t *steps_out) {
    const char *trace = getenv("QS_TRACE_DISPATCH");
    const char *trace_from = getenv("QS_TRACE_FROM");
    const char *trace_to = getenv("QS_TRACE_TO");
    unsigned long trace_min =
        trace_from != NULL ? strtoul(trace_from, NULL, 0) : 0ul;
    unsigned long trace_max =
        trace_to != NULL ? strtoul(trace_to, NULL, 0) : 0ul;
    uint32_t steps = 0u;
    if (steps_out != NULL) {
        *steps_out = 0u;
    }
    if (h == NULL) {
        return QS_ERR_ARG;
    }
    h->last_error[0] = '\0';
    if (!h->running_initializers) {
        h->stage = "run";
    }
    {
        while (max_dispatches == 0u || steps < max_dispatches) {
        uint32_t pc = h->cpu.r[15] & ~1u;
        int st;
        host_ring_pc[host_ring_n & 63u] = pc;
        host_ring_lr[host_ring_n & 63u] = h->cpu.r[14];
        host_ring_n++;
        if (trace != NULL && trace[0] != '\0' &&
            (unsigned long)steps >= trace_min &&
            (trace_max == 0ul || (unsigned long)steps <= trace_max)) {
            fprintf(stderr, "QS_DISPATCH stage=%s step=%u init=%u pc=0x%08x lr=0x%08x\n",
                    h->stage != NULL ? h->stage : "?", (unsigned)steps,
                    (unsigned)h->initializer_index, (unsigned)pc,
                    (unsigned)h->cpu.r[14]);
            fflush(stderr);
        }
        if (pc == 0u) {
            h->returned = 1;
            break;
        }
        if (host_is_stub(h, pc)) {
            uint32_t lr;
            {
                const char *_sym = qs_find_stub_symbol(&h->image, pc);
                if (getenv("QS_SAMPLE") != NULL && _sym != NULL) {
                    static const char *_sn[32]; static uint32_t _sc[32]; static int _nn;
                    int _k; for (_k = 0; _k < _nn; _k++) if (strcmp(_sn[_k], _sym) == 0) break;
                    if (_k == _nn && _nn < 32) { _sn[_nn] = _sym; _sc[_nn] = 0u; _nn++; }
                    if (_k < 32) { _sc[_k]++; if ((_sc[_k] % 20000u) == 0u) {
                        fprintf(stderr, "QS_IMPORT_COUNT %s=%u step=%u\n", _sym, (unsigned)_sc[_k], (unsigned)h->dispatch_steps); fflush(stderr); } }
                }
            }
            st = qs_stub_call(&h->image, &h->imports, &h->mem, &h->cpu, pc,
                              pc);
            h->stub_calls++;
            if (st == QS_REDIRECT) {
                h->redirects++;
                steps++;
                continue;
            }
            if (st != QS_OK) {
                const char *sym = qs_find_stub_symbol(&h->image, pc);
                host_error(h, "import call failed at pc", pc);
                if (getenv("QS_TRACE_IMPORTS") != NULL) {
                    fprintf(stderr,
                            "QS_HOST_IMPORT_FAIL pc=0x%08x sym=%s st=%d "
                            "r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x "
                            "sp=0x%08x lr=0x%08x cxx_error=%s\n",
                            (unsigned)pc, sym != NULL ? sym : "?", st,
                            (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1],
                            (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3],
                            (unsigned)h->cpu.r[13], (unsigned)h->cpu.r[14],
                            h->cxx.error);
                    fflush(stderr);
                }
                if (steps_out != NULL) {
                    *steps_out = steps;
                }
                return st;
            }
            lr = h->cpu.r[14] & ~1u;
            h->cpu.r[15] = lr;
            steps++;
            continue;
        }
        if (qs_dispatch_find_containing(&h->dispatch, pc, NULL, NULL, NULL) !=
            QS_OK) {
            host_error(h, "no lifted function for pc", pc);
            if (steps_out != NULL) {
                *steps_out = steps;
            }
            return QS_ERR_NOT_FOUND;
        }
        st = qs_dispatch_call(&h->dispatch, &h->cpu, pc);
        if (st == QS_REDIRECT) {
            h->redirects++;
            steps++;
            continue;
        }
        if (st != QS_OK) {
            host_error(h, "dispatch failed at pc", pc);
            if (steps_out != NULL) {
                *steps_out = steps;
            }
            return st;
        }
        steps++;
        h->dispatch_steps++;
        if ((h->dispatch_steps % 250000u) == 0u && getenv("QS_SAMPLE") != NULL) {
            fprintf(stderr, "QS_SAMPLE n=%u pc=0x%08x next=0x%08x lr=0x%08x sp=0x%08x\n",
                    (unsigned)h->dispatch_steps, (unsigned)pc,
                    (unsigned)h->cpu.r[15], (unsigned)h->cpu.r[14],
                    (unsigned)h->cpu.r[13]);
            fflush(stderr);
        }
        /* Returning to the same PC is valid when an in-function recursive
         * call unwinds through several stack frames (for example std::sort). */
        }
    }
    if (steps_out != NULL) {
        *steps_out = steps;
    }
    return QS_OK;
}

int qs_host_call(QsHost *h, uint32_t va, uint32_t max_dispatches,
                 uint32_t *steps_out) {
    int st;
    if (h == NULL) {
        return QS_ERR_ARG;
    }
    h->cpu.r[15] = va & ~1u;
    st = qs_dispatch_call(&h->dispatch, &h->cpu, va);
    if (st != QS_OK) {
        host_error(h, "call failed at va", va & ~1u);
        return st;
    }
    h->dispatch_steps++;
    if ((h->cpu.r[15] & ~1u) == (va & ~1u)) {
        if (steps_out != NULL) {
            *steps_out = 1u;
        }
        return QS_OK;
    }
    return qs_host_run(h, max_dispatches, steps_out);
}

int qs_host_pump(QsHost *h, uint64_t now_ms, uint32_t *ran_out) {
    uint32_t gcd_ran = 0u, timer_ran = 0u;
    int st;
    if (ran_out != NULL) {
        *ran_out = 0u;
    }
    if (h == NULL) {
        return QS_ERR_ARG;
    }
    h->now_ms = now_ms;
    qs_gcd_set_time_ms(&h->gcd, now_ms);
    st = qs_gcd_pump(&h->gcd, &h->cpu, 8u, &gcd_ran);
    if (st != QS_OK) {
        host_error(h, "gcd pump failed", (uint32_t)st);
        if (ran_out != NULL) {
            *ran_out = gcd_ran;
        }
        return st;
    }
    st = qs_foundation_pump_timers(&h->foundation, &h->cpu, now_ms, 8u,
                                   &timer_ran);
    if (ran_out != NULL) {
        *ran_out = gcd_ran + timer_ran;
    }
    if (st != QS_OK && st != QS_REDIRECT) {
        host_error(h, "timer pump failed", (uint32_t)st);
    }
    return st;
}

int qs_host_angle_start(QsHost *h, const QsAngleBackend *backend,
                        const char *name) {
    if (h == NULL || !h->angle_initialized) {
        return QS_ERR_ARG;
    }
    if (h->gles_initialized) {
        qs_gles_real_detach(&h->gles);
    }
    return qs_angle_start(&h->angle, backend, name);
}

int qs_host_angle_try_dynamic(QsHost *h, uint32_t width, uint32_t height,
                              const char *title) {
    int st;
    if (h == NULL || !h->angle_initialized) {
        return QS_ERR_ARG;
    }
    if (h->gles_initialized) {
        qs_gles_real_detach(&h->gles);
    }
    st = qs_angle_try_dynamic(&h->angle, width, height, title);
    if (st == QS_OK && h->gles_initialized &&
        qs_gles_real_attach(&h->gles, &h->angle) != QS_OK) {
        qs_angle_shutdown(&h->angle);
        return QS_ERR_NOT_FOUND;
    }
    return st;
}

int qs_host_angle_try_dynamic_window(QsHost *h, uint32_t width,
                                     uint32_t height, const char *title,
                                     void *native_window) {
    int st;
    if (h == NULL || !h->angle_initialized) {
        return QS_ERR_ARG;
    }
    if (h->gles_initialized) {
        qs_gles_real_detach(&h->gles);
    }
    st = qs_angle_try_dynamic_window(&h->angle, width, height, title,
                                     native_window);
    if (st == QS_OK && h->gles_initialized &&
        qs_gles_real_attach(&h->gles, &h->angle) != QS_OK) {
        qs_angle_shutdown(&h->angle);
        return QS_ERR_NOT_FOUND;
    }
    return st;
}

int qs_host_audio_device_open(QsHost *h, const QsAudioDeviceBackend *backend,
                              void *user) {
    if (h == NULL || !h->audio_device_initialized ||
        !h->audio_initialized) {
        return QS_ERR_ARG;
    }
    return qs_audio_device_open(&h->audio_device, backend, user);
}

void qs_host_audio_device_close(QsHost *h) {
    if (h == NULL || !h->audio_device_initialized) {
        return;
    }
    qs_audio_device_close(&h->audio_device);
}

static int host_run_callback(QsHost *h) {
    QsCpu saved = h->cpu;
    const char *saved_stage = h->stage;
    int saved_returned = h->returned;
    int saved_running = h->running_initializers;
    uint32_t steps = 0u;
    int st;
    h->cpu.r[14] = 0u;
    st = qs_host_run(h, 100000000u, &steps);
    h->cpu = saved;
    h->stage = saved_stage;
    h->returned = saved_returned;
    h->running_initializers = saved_running;
    return st;
}

int qs_host_deliver_touch(QsHost *h, float x, float y, uint32_t phase) {
    int st;
    if (h == NULL || !h->foundation_initialized) {
        return QS_ERR_ARG;
    }
    h->stage = "touch";
    st = qs_foundation_deliver_touch(&h->foundation, &h->cpu, x, y, phase);
    if (st == QS_REDIRECT) {
        st = host_run_callback(h);
    }
    h->stage = "frame";
    return st;
}

int qs_host_frame(QsHost *h, uint64_t now_ms, QsHostFrameStats *stats_out) {
    QsHostFrameStats s;
    uint32_t ran = 0u;
    uint32_t life_ran = 0u;
    int st;
    memset(&s, 0, sizeof s);
    s.present_backend = -1;
    if (h == NULL) {
        return QS_ERR_ARG;
    }
    h->stage = "frame";
    if (h->libc_initialized) {
        uint64_t prev_ms = h->now_ms;
        uint64_t delta_ms = now_ms > prev_ms ? now_ms - prev_ms : 16u;
        const char *frame_us = getenv("QS_FRAME_US");
        uint64_t step_us = frame_us != NULL
                               ? (uint64_t)strtoull(frame_us, NULL, 0)
                               : delta_ms * 1000u;
        qs_libc_advance_us(&h->libc, step_us);
    }
    st = qs_host_pump(h, now_ms, &ran);
    if (st == QS_REDIRECT) {
        st = host_run_callback(h);
        ran++;
    }
    if (st != QS_OK) {
        if (stats_out != NULL) {
            *stats_out = s;
        }
        return st;
    }
    if (h->foundation_initialized) {
        st = qs_foundation_pump_run_loop(&h->foundation, &h->cpu, now_ms,
                                         1u, &life_ran);
        if (st == QS_REDIRECT) {
            st = host_run_callback(h);
        }
        if (st != QS_OK) {
            if (stats_out != NULL) {
                *stats_out = s;
            }
            return st;
        }
    }
    s.timers_ran = ran + life_ran;
    if (h->audio_device_initialized && h->audio_device.opened &&
        h->audio_initialized) {
        uint32_t chunks = 0u;
        st = qs_audio_device_pump(&h->audio_device, &h->audio, 4u, &chunks);
        if (st != QS_OK && st != QS_ERR_NOT_FOUND) {
            if (stats_out != NULL) {
                *stats_out = s;
            }
            return st;
        }
        s.audio_chunks = chunks;
    }
    if (h->media_initialized && h->media.state == QS_MEDIA_PLAYING &&
        h->audio_initialized) {
        s.media_frames =
            qs_media_tick(&h->media, qs_audio_clock_frames(&h->audio),
                          QS_MIXER_SAMPLE_RATE, 30u, 1u);
    }
    if (h->angle_initialized && h->angle.active) {
        st = qs_angle_make_current(&h->angle);
        if (st == QS_OK) {
            st = qs_angle_swap(&h->angle);
        }
        if (st != QS_OK) {
            if (stats_out != NULL) {
                *stats_out = s;
            }
            return st;
        }
        s.present_backend = 2;
        s.presents = 1u;
    } else if (h->sdl != NULL) {
        st = qs_host_sdl_present(h);
        if (st != QS_OK) {
            if (stats_out != NULL) {
                *stats_out = s;
            }
            return st;
        }
        s.present_backend = 1;
        s.presents = 1u;
    } else if (h->gles_initialized) {
        st = qs_gles_present(&h->gles);
        if (st != QS_OK) {
            if (stats_out != NULL) {
                *stats_out = s;
            }
            return st;
        }
        s.present_backend = 0;
        s.presents = 1u;
    }
    if (h->input_initialized) {
        qs_input_end_frame(&h->input);
    }
    if (stats_out != NULL) {
        *stats_out = s;
    }
    return QS_OK;
}
