/* Quarkstar C runtime host wiring. Original code; no game data. */
#include "qs_host.h"
#include "qs_host_sdl.h"
#include "qs_platform_extra.h"
#include "qs_threads.h"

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
    qs_threads_reset(&h->mem);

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
    qs_cxx_set_vfs(&h->cxx, &h->vfs);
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
    qs_gcd_set_imports(&h->gcd, &h->imports, &h->image);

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
    free(h->stub_cache);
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
    uint32_t lo = 0u, hi = h->image.stub_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        uint32_t addr = h->image.stubs[mid].addr & ~1u;
        if (addr == pc) {
            return 1;
        }
        if (addr < pc) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return 0;
}

static void host_build_stub_cache(QsHost *h) {
    uint32_t i, count = h->image.stub_count;
    QsHostStubCache *cache;
    if (h->stub_cache_ready) {
        return;
    }
    if (count == 0u || h->image.stubs == NULL) {
        h->stub_cache_ready = 1;
        return;
    }
    cache = (QsHostStubCache *)calloc((size_t)count, sizeof *cache);
    if (cache == NULL) {
        return;
    }
    for (i = 0u; i < count; i++) {
        const char *sym =
            qs_find_stub_symbol(&h->image, h->image.stubs[i].addr & ~1u);
        int idx;
        uint32_t export_va = 0u;
        cache[i].pc = h->image.stubs[i].addr & ~1u;
        cache[i].symbol = sym != NULL ? sym : "?";
        idx = qs_import_find(&h->imports, cache[i].symbol);
        if (idx < 0 && sym != NULL &&
            qs_find_export_value(&h->image, sym, &export_va) == QS_OK) {
            cache[i].export_va = export_va & ~1u;
        }
        cache[i].import_idx = idx;
    }
    h->stub_cache = cache;
    h->stub_cache_count = count;
    h->stub_cache_ready = 1;
}

static const QsHostStubCache *host_find_stub(const QsHost *h, uint32_t pc) {
    uint32_t lo = 0u, hi = h->stub_cache_count;
    if (h->stub_cache == NULL) {
        return NULL;
    }
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (h->stub_cache[mid].pc == pc) {
            return &h->stub_cache[mid];
        }
        if (h->stub_cache[mid].pc < pc) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return NULL;
}

int qs_host_run(QsHost *h, uint32_t max_dispatches, uint32_t *steps_out) {
    const char *trace = getenv("QS_TRACE_DISPATCH");
    const char *trace_from = getenv("QS_TRACE_FROM");
    const char *trace_to = getenv("QS_TRACE_TO");
    int trace_sample = getenv("QS_SAMPLE") != NULL;
    int trace_imports = getenv("QS_TRACE_IMPORTS") != NULL;
    int trace_a66 = getenv("QS_TRACE_A66AA8") != NULL;
    unsigned long trace_min =
        trace_from != NULL ? strtoul(trace_from, NULL, 0) : 0ul;
    unsigned long trace_max =
        trace_to != NULL ? strtoul(trace_to, NULL, 0) : 0ul;
    uint32_t steps = 0u;
    const char *trace_pc_env = getenv("QS_TRACE_PC");
    unsigned long trace_pcs[8];
    int trace_npcs = 0;
    if (trace_pc_env != NULL) {
        const char *tp = trace_pc_env;
        while (*tp != '\0' && trace_npcs < 8) {
            char *end = NULL;
            unsigned long v = strtoul(tp, &end, 0);
            if (end == tp) break;
            trace_pcs[trace_npcs++] = v;
            tp = end;
            while (*tp == ',' || *tp == ' ') tp++;
        }
    }
    const char *trace_hits_env = getenv("QS_TRACE_HITS");
    unsigned long trace_hits_max = trace_hits_env != NULL ? strtoul(trace_hits_env, NULL, 0) : 12ul;
    const char *trace_r0_env = getenv("QS_TRACE_R0");
    unsigned long trace_r0 = trace_r0_env != NULL ? strtoul(trace_r0_env, NULL, 0) : 0ul;
    const char *trace_lr_env = getenv("QS_TRACE_LR");
    unsigned long trace_lr = trace_lr_env != NULL ? strtoul(trace_lr_env, NULL, 0) : 0ul;
    static uint32_t trace_pc_hits;
    static uint32_t trace_lr_hits;
    if (steps_out != NULL) {
        *steps_out = 0u;
    }
    if (h == NULL) {
        return QS_ERR_ARG;
    }
    host_build_stub_cache(h);
    h->last_error[0] = '\0';
    if (!h->running_initializers) {
        h->stage = "run";
    }
    {
        while (max_dispatches == 0u || steps < max_dispatches) {
        uint32_t pc = h->cpu.r[15] & ~1u;
        int st;
        int trace_match = 0;
        {
            int ti;
            for (ti = 0; ti < trace_npcs; ti++) {
                if ((unsigned long)pc == trace_pcs[ti]) {
                    trace_match = 1;
                    break;
                }
            }
        }
        if (trace_a66 && pc == 0x00a66aa8u) {
            uint32_t o = h->cpu.r[0], vt = 0u, tgt = 0u;
            (void)qs_mem_read32(&h->mem, o, &vt);
            (void)qs_mem_read32(&h->mem, vt + 80u, &tgt);
            fprintf(stderr, "QSA66 obj=0x%08x vt=0x%08x tgt=0x%08x mode=%u out=0x%08x r3=0x%08x lr=0x%08x step=%u\n",
                    (unsigned)o, (unsigned)vt, (unsigned)tgt, (unsigned)h->cpu.r[1],
                    (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3], (unsigned)h->cpu.r[14], (unsigned)steps);
            fflush(stderr);
        }
        if (trace_a66 && pc == 0x00b1480cu) {
            fprintf(stderr, "QSB14 obj=0x%08x mode=%u out=0x%08x r3=0x%08x lr=0x%08x step=%u\n",
                    (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1], (unsigned)h->cpu.r[2],
                    (unsigned)h->cpu.r[3], (unsigned)h->cpu.r[14], (unsigned)steps);
            fflush(stderr);
        }
        if (trace_lr != 0ul && ((unsigned long)(h->cpu.r[14] & ~1u) == trace_lr) && trace_lr_hits < 16u) {
            trace_lr_hits++;
            fprintf(stderr, "QS_TRACE_LR lr=0x%08x pc=0x%08x r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x sp=0x%08x step=%u\n",
                    (unsigned)h->cpu.r[14], (unsigned)pc, (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1],
                    (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3], (unsigned)h->cpu.r[13], (unsigned)steps);
        }
        if (trace_match &&
            (trace_r0 == 0ul || (unsigned long)h->cpu.r[0] == trace_r0) &&
            (unsigned long)trace_pc_hits < trace_hits_max) {
            trace_pc_hits++;
            fprintf(stderr, "QS_TRACE_PC pc=0x%08x lr=0x%08x sp=0x%08x r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x step=%u\n",
                    (unsigned)pc, (unsigned)h->cpu.r[14], (unsigned)h->cpu.r[13],
                    (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1],
                    (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3], (unsigned)steps);
            {
                uint32_t mp = h->cpu.r[2];
                if (mp >= 0x10000u && mp < 0xf0000000u && (mp & 3u) == 0u) {
                    uint32_t mi;
                    fprintf(stderr, "QS_TRACE_M2");
                    for (mi = 0u; mi < 16u; mi++) {
                        uint32_t mv = 0u;
                        if (qs_mem_read32(&h->mem, mp + mi * 4u, &mv) != QS_OK) mv = 0xdeadbeefu;
                        fprintf(stderr, " %08x", (unsigned)mv);
                    }
                    fprintf(stderr, "\n");
                }
            }
            fflush(stderr);
        }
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
        {
            const QsHostStubCache *cached = host_find_stub(h, pc);
        if (cached != NULL || host_is_stub(h, pc)) {
            uint32_t lr;
            const char *_sym = cached != NULL
                                   ? cached->symbol
                                   : qs_find_stub_symbol(&h->image, pc);
            if (trace_sample && _sym != NULL) {
                static const char *_sn[32]; static uint32_t _sc[32]; static int _nn;
                int _k; for (_k = 0; _k < _nn; _k++) if (strcmp(_sn[_k], _sym) == 0) break;
                if (_k == _nn && _nn < 32) { _sn[_nn] = _sym; _sc[_nn] = 0u; _nn++; }
                if (_k < 32) { _sc[_k]++; if ((_sc[_k] % 20000u) == 0u) {
                    fprintf(stderr, "QS_IMPORT_COUNT %s=%u step=%u\n", _sym, (unsigned)_sc[_k], (unsigned)h->dispatch_steps); fflush(stderr); } }
            }
            if (cached != NULL && cached->import_idx >= 0) {
                st = qs_import_call_index(&h->imports, &h->mem, &h->cpu,
                                          cached->import_idx, cached->symbol, pc,
                                          pc);
            } else if (cached != NULL && cached->export_va != 0u) {
                h->cpu.r[15] = cached->export_va & ~1u;
                h->stub_calls++;
                h->redirects++;
                steps++;
                continue;
            } else {
                st = qs_stub_call(&h->image, &h->imports, &h->mem, &h->cpu,
                                  pc, pc);
            }
            h->stub_calls++;
            if (st == QS_REDIRECT) {
                h->redirects++;
                steps++;
                continue;
            }
            if (st == QS_BLOCKED) {
                h->cpu.r[15] = pc;
                if (steps_out != NULL) {
                    *steps_out = steps;
                }
                return QS_BLOCKED;
            }
            if (st == QS_YIELD) {
                lr = h->cpu.r[14] & ~1u;
                h->cpu.r[15] = lr;
                if (steps_out != NULL) {
                    *steps_out = steps;
                }
                return QS_YIELD;
            }
            if (st != QS_OK) {
                const char *sym = _sym != NULL
                                      ? _sym
                                      : qs_find_stub_symbol(&h->image, pc);
                host_error(h, "import call failed at pc", pc);
                if (trace_imports) {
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
        }
        st = qs_dispatch_call(&h->dispatch, &h->cpu, pc);
        if (st == QS_REDIRECT) {
            h->redirects++;
            steps++;
            continue;
        }
        if (st == QS_ERR_NOT_FOUND) {
            host_error(h, "no lifted function for pc", pc);
            if (steps_out != NULL) {
                *steps_out = steps;
            }
            return QS_ERR_NOT_FOUND;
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
        if ((h->dispatch_steps % 250000u) == 0u && trace_sample) {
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

static void host_pump_guest_threads(QsHost *h, uint64_t now_ms);

static int host_run_callback(QsHost *h) {
    QsCpu saved = h->cpu;
    const char *saved_stage = h->stage;
    int saved_returned = h->returned;
    int saved_running = h->running_initializers;
    const char *trace_env = getenv("QS_TRACE_CALLBACK");
    const char *budget_env = getenv("QS_CALLBACK_BUDGET");
    const char *chunk_env = getenv("QS_CALLBACK_CHUNK");
    uint32_t chunk_limit = 100000000u;
    uint32_t target = h->cpu.r[15] & ~1u;
    uint64_t total = 0u;
    uint64_t max_total = 0u;
    int chunks = 0;
    int st = QS_OK;
    if (budget_env != NULL && budget_env[0] != '\0') {
        max_total = strtoull(budget_env, NULL, 0);
    }
    if (chunk_env != NULL && chunk_env[0] != '\0') {
        unsigned long v = strtoul(chunk_env, NULL, 0);
        if (v != 0ul) {
            chunk_limit = (uint32_t)v;
        }
    }
    if (trace_env != NULL) {
        fprintf(stderr, "QS_CB_BEGIN target=0x%08x stage=%s\n",
                (unsigned)target, h->stage != NULL ? h->stage : "?");
        fflush(stderr);
    }
    h->cpu.r[14] = 0u;
    for (;;) {
        uint32_t steps = 0u;
        uint64_t pump_now = h->now_ms;
        int pump_guard = 0;
        st = qs_host_run(h, chunk_limit, &steps);
        total += steps;
        chunks++;
        while (st == QS_BLOCKED && pump_guard < 2000000) {
            uint32_t more = 0u;
            pump_now += 1u;
            qs_threads_set_now_ms(pump_now);
            host_pump_guest_threads(h, pump_now);
            st = qs_host_run(h, chunk_limit, &more);
            total += more;
            pump_guard++;
        }
        if (st == QS_BLOCKED) {
            st = QS_ERR_TIMEOUT;
        }
        if (pump_now > h->now_ms) {
            qs_threads_wake_all();
        }
        if (trace_env != NULL && (chunks <= 8 || (chunks % 100) == 0)) {
            fprintf(stderr, "QS_CB_CHUNK target=0x%08x chunk=%d steps=%llu total=%llu pc=0x%08x st=%d\n",
                    (unsigned)target, chunks,
                    (unsigned long long)steps, (unsigned long long)total,
                    (unsigned)h->cpu.r[15], st);
            fflush(stderr);
        }
        if (st != QS_OK) break;
        if (h->cpu.r[15] == 0u) break;
        if (max_total != 0u && total >= max_total) {
            st = QS_ERR_TIMEOUT;
            break;
        }
        if (trace_env != NULL && chunks == 1) {
            fprintf(stderr, "QS_CB_RESUME target=0x%08x total=%llu\n",
                    (unsigned)target, (unsigned long long)total);
            fflush(stderr);
        }
    }
    if (trace_env != NULL || chunks > 1 || st != QS_OK) {
        fprintf(stderr, "QS_CB_DONE target=0x%08x st=%d chunks=%d steps=%llu pc=0x%08x\n",
                (unsigned)target, st, chunks, (unsigned long long)total,
                (unsigned)h->cpu.r[15]);
        fflush(stderr);
    }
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

static void host_pump_guest_threads(QsHost *h, uint64_t now_ms) {
    int i, n;
    int trace = getenv("QS_TRACE_THREADS") != NULL;
    const char *budget_env = getenv("QS_THREAD_BUDGET");
    uint32_t budget = budget_env != NULL && budget_env[0] != '\0'
                          ? (uint32_t)strtoul(budget_env, NULL, 0)
                          : QS_THREAD_DEFAULT_BUDGET;
    if (budget == 0u) {
        budget = QS_THREAD_DEFAULT_BUDGET;
    }
    {
        const char *preempt_env = getenv("QS_PREEMPT_STEPS");
        uint32_t preempt = preempt_env != NULL && preempt_env[0] != '\0'
                               ? (uint32_t)strtoul(preempt_env, NULL, 0)
                               : 0u;
        qs_preempt_set(preempt);
    }
    if (h == NULL) {
        return;
    }
    n = qs_threads_count();
    for (i = 0; i < n; i++) {
        QsGuestThread *t = qs_threads_at(i);
        QsCpu saved_cpu;
        const char *saved_stage;
        int saved_returned, saved_running;
        uint32_t steps = 0u;
        int st;
        if (t == NULL || !t->active || t->finished) {
            continue;
        }
        if (t->wake_ms > now_ms) {
            continue;
        }
        saved_cpu = h->cpu;
        saved_stage = h->stage;
        saved_returned = h->returned;
        saved_running = h->running_initializers;
        h->cpu = t->cpu;
        h->returned = 0;
        h->stage = "thread";
        h->running_initializers = 1;
        qs_threads_set_current((int)t->tid);
        if (trace) {
            fprintf(stderr, "QS_THREAD_BEGIN tid=0x%08x pc=0x%08x lr=0x%08x\n",
                    (unsigned)t->tid, (unsigned)t->cpu.r[15],
                    (unsigned)t->cpu.r[14]);
            fflush(stderr);
        }
        st = qs_host_run(h, budget, &steps);
        qs_threads_set_current(0);
        t->cpu = h->cpu;
        t->started = 1;
        if (st == QS_YIELD) {
            uint32_t us = qs_threads_last_yield_us();
            uint64_t delta_ms = ((uint64_t)us + 999u) / 1000u;
            if (delta_ms == 0u) {
                delta_ms = 1u;
            }
            t->wake_ms = now_ms + delta_ms;
        } else if (st == QS_BLOCKED) {
            t->wake_ms = now_ms + 1u;
        } else if (st == QS_OK && (h->cpu.r[15] & ~1u) == 0u) {
            t->finished = 1;
            t->exit_value = h->cpu.r[0];
        } else if (st == QS_OK) {
            t->wake_ms = now_ms + 1u;
        } else {
            t->finished = 1;
            if (trace) {
                fprintf(stderr, "QS_THREAD_ERR tid=0x%08x st=%d steps=%u pc=0x%08x lr=0x%08x\n",
                        (unsigned)t->tid, st, (unsigned)steps,
                        (unsigned)h->cpu.r[15], (unsigned)h->cpu.r[14]);
                fflush(stderr);
            }
        }
        if (trace) {
            fprintf(stderr, "QS_THREAD tid=0x%08x st=%d steps=%u pc=0x%08x done=%d wake=%llu\n",
                    (unsigned)t->tid, st, (unsigned)steps,
                    (unsigned)t->cpu.r[15], t->finished,
                    (unsigned long long)t->wake_ms);
            fflush(stderr);
        }
        h->cpu = saved_cpu;
        h->stage = saved_stage;
        h->returned = saved_returned;
        h->running_initializers = saved_running;
    }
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
    {
        uint64_t prev_ms = h->now_ms;
        h->now_ms = now_ms;
        qs_threads_set_now_ms(now_ms);
        if (h->libc_initialized) {
            uint64_t delta_ms = now_ms > prev_ms ? now_ms - prev_ms : 16u;
        const char *frame_us = getenv("QS_FRAME_US");
        uint64_t step_us = frame_us != NULL
                               ? (uint64_t)strtoull(frame_us, NULL, 0)
                               : delta_ms * 1000u;
        qs_libc_advance_us(&h->libc, step_us);
        }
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
    host_pump_guest_threads(h, now_ms);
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
    if (getenv("QS_DUMP_SNS") != NULL) {
        uint32_t cp = 0u;
        if (qs_mem_read32(&h->mem, 0x00ecb614u, &cp) == QS_OK && cp != 0u) {
            uint32_t head = 0u, node = 0u, i;
            if (qs_mem_read32(&h->mem, cp + 0x1cu, &head) == QS_OK && head != 0u) {
                node = head;
                for (i = 0u; i < 16u && node != 0u && node != cp + 0x1cu; i++) {
                    uint32_t req = 0u, next = 0u;
                    (void)qs_mem_read32(&h->mem, node, &next);
                    if (qs_mem_read32(&h->mem, node + 8u, &req) == QS_OK && req != 0u) {
                        uint32_t st4 = 0u, typ = 0u, cli = 0u, c8 = 0u, fl = 0u;
                        (void)qs_mem_read32(&h->mem, req + 4u, &st4);
                        (void)qs_mem_read32(&h->mem, req + 8u, &typ);
                        (void)qs_mem_read32(&h->mem, req + 0x10u, &cli);
                        (void)qs_mem_read32(&h->mem, req + 0xc8u, &c8);
                        (void)qs_mem_read32(&h->mem, req + 0x14u, &fl);
                        fprintf(stderr, "QS_SNS req=0x%08x st=%u type=%u cli=%u flagbyte=0x%x c8=%u\\n",
                                req, st4, typ, cli, fl & 0xffu, c8);
                    }
                    node = next;
                }
            }
        }
        fflush(stderr);
    }
    if (getenv("QS_DUMP_CAM") != NULL) {
        uint32_t base = 0x82738f20u, vt = 0u, t0 = 0u, t1 = 0u, t2 = 0u;
        uint32_t e0 = 0u, e1 = 0u, e2 = 0u, fov = 0u, asp = 0u;
        if (qs_mem_read32(&h->mem, base + 0u, &vt) == QS_OK &&
            qs_mem_read32(&h->mem, base + 64u, &t0) == QS_OK) {
            (void)qs_mem_read32(&h->mem, base + 68u, &t1);
            (void)qs_mem_read32(&h->mem, base + 72u, &t2);
            (void)qs_mem_read32(&h->mem, base + 268u, &e0);
            (void)qs_mem_read32(&h->mem, base + 272u, &e1);
            (void)qs_mem_read32(&h->mem, base + 276u, &e2);
            (void)qs_mem_read32(&h->mem, base + 296u, &fov);
            (void)qs_mem_read32(&h->mem, base + 300u, &asp);
            fprintf(stderr, "QS_CAM vt=0x%08x tgt=%08x,%08x,%08x eye=%08x,%08x,%08x fov=%08x asp=%08x\n",
                    vt, t0, t1, t2, e0, e1, e2, fov, asp);
            if (getenv("QS_CAM_MAT") != NULL) {
                uint32_t mi;
                fprintf(stderr, "QCMAT");
                for (mi = 0u; mi < 16u; mi++) {
                    uint32_t mv = 0u;
                    (void)qs_mem_read32(&h->mem, base + 0x200u + mi * 4u, &mv);
                    fprintf(stderr, " %08x", (unsigned)mv);
                }
                fprintf(stderr, "\n");
            }
            if (getenv("QS_CAM_FULL") != NULL && vt == 0x00e84250u) {
                static int cam_full_done = 0;
                if (!cam_full_done) {
                    uint32_t co;
                    cam_full_done = 1;
                    for (co = 0u; co < 0x350u; co += 4u) {
                        uint32_t cv = 0u;
                        (void)qs_mem_read32(&h->mem, base + co, &cv);
                        fprintf(stderr, "QCAM %03x=%08x\n", (unsigned)co, (unsigned)cv);
                    }
                    (void)qs_mem_read32(&h->mem, vt + 0x40u, &t0);
                    (void)qs_mem_read32(&h->mem, vt + 0x48u, &t1);
                    (void)qs_mem_read32(&h->mem, vt + 0x184u, &t2);
                    fprintf(stderr, "QCVT40=%08x QCVT48=%08x QCVT184=%08x\n", (unsigned)t0, (unsigned)t1, (unsigned)t2);
                    fflush(stderr);
                }
            }
        }
        fflush(stderr);
    }
    if (getenv("QS_DUMP_MGR") != NULL) {
        uint32_t mgr = 0x00ecd190u, cam = 0u;
        (void)qs_mem_read32(&h->mem, mgr + 0xcu, &cam);
        if (cam == 0u) cam = 0x82738f20u;
        uint32_t mvt = 0u, mc = 0u, mo = 0u, m30 = 0u;
        uint32_t cvt = 0u, c40[3] = {0,0,0}, c90[3] = {0,0,0}, ct[3] = {0,0,0}, cu[3] = {0,0,0};
        uint32_t c344 = 0u, cvt344 = 0u, o40[3] = {0,0,0}, o90[3] = {0,0,0}, ovt = 0u, o8[3] = {0,0,0}, o9c[3] = {0,0,0};
        if (getenv("QS_FORCE_ACTIVE") != NULL) {
            uint32_t fvt = 0u, ff = 0u;
            if (qs_mem_read32(&h->mem, 0x85c0d268u, &fvt) == QS_OK && fvt == 0x00e48990u &&
                qs_mem_read32(&h->mem, 0x85c0d268u + 0xf4u, &ff) == QS_OK) {
                (void)qs_mem_write32(&h->mem, 0x85c0d268u + 0xf4u, ff | 8u);
            }
        }
        (void)qs_mem_read32(&h->mem, mgr + 0u, &mvt);
        (void)qs_mem_read32(&h->mem, mgr + 0xcu, &mc);
        (void)qs_mem_read32(&h->mem, mgr + 0x14u, &mo);
        (void)qs_mem_read32(&h->mem, mgr + 0x30u, &m30);
        (void)qs_mem_read32(&h->mem, cam + 0u, &cvt);
        for (unsigned di = 0; di < 3; di++) {
            (void)qs_mem_read32(&h->mem, cam + 64u + di*4u, &c40[di]);
            (void)qs_mem_read32(&h->mem, cam + 144u + di*4u, &c90[di]);
            (void)qs_mem_read32(&h->mem, cam + 268u + di*4u, &ct[di]);
            (void)qs_mem_read32(&h->mem, cam + 280u + di*4u, &cu[di]);
        }
        (void)qs_mem_read32(&h->mem, cam + 0x344u, &c344);
        if (mo != 0u) {
            (void)qs_mem_read32(&h->mem, mo + 0u, &ovt);
            for (unsigned di = 0; di < 3; di++) {
                (void)qs_mem_read32(&h->mem, mo + 64u + di*4u, &o40[di]);
                (void)qs_mem_read32(&h->mem, mo + 144u + di*4u, &o90[di]);
                (void)qs_mem_read32(&h->mem, mo + 8u + di*4u, &o8[di]);
                (void)qs_mem_read32(&h->mem, mo + 0x9cu + di*4u, &o9c[di]);
            }
        }
        if (c344 != 0u) (void)qs_mem_read32(&h->mem, c344 + 0u, &cvt344);
        {
            uint32_t anchor = 0u, avt = 0u, af4 = 0u;
            uint32_t owner = 0u, owvt = 0u, a8fn = 0u, p174 = 0u, p188 = 0u, of4 = 0u;
            uint32_t o48 = 0u, o48vt = 0u, o48f4 = 0u;
            uint32_t ob0 = 0u, ob8 = 0u, oc0 = 0u, oc4 = 0u, oc8 = 0u;
            uint32_t aworld[3] = {0,0,0};
            (void)qs_mem_read32(&h->mem, mgr + 0x38u, &anchor);
            if (anchor != 0u) {
                (void)qs_mem_read32(&h->mem, anchor + 0u, &avt);
                (void)qs_mem_read32(&h->mem, anchor + 0xf4u, &af4);
                (void)qs_mem_read32(&h->mem, anchor + 0x30u, &aworld[0]);
                (void)qs_mem_read32(&h->mem, anchor + 0x34u, &aworld[1]);
                (void)qs_mem_read32(&h->mem, anchor + 0x38u, &aworld[2]);
            }
            if (mo != 0u) {
                (void)qs_mem_read32(&h->mem, mo + 4u, &owner);
                (void)qs_mem_read32(&h->mem, mo + 0x174u, &p174);
                (void)qs_mem_read32(&h->mem, mo + 0x188u, &p188);
                if (owner != 0u) {
                    uint32_t oi;
                    fprintf(stderr, "QS_OWNER_W");
                    for (oi = 0u; oi < 80u; oi += 4u) {
                        uint32_t ov = 0u;
                        (void)qs_mem_read32(&h->mem, owner + oi, &ov);
                        fprintf(stderr, " %08x", (unsigned)ov);
                    }
                    fprintf(stderr, "\n");
                    (void)qs_mem_read32(&h->mem, owner + 0u, &owvt);
                    (void)qs_mem_read32(&h->mem, owner + 0xf4u, &of4);
                    if (owvt != 0u) (void)qs_mem_read32(&h->mem, owvt + 0xa8u, &a8fn);
                    (void)qs_mem_read32(&h->mem, owner + 0xb0u, &ob0);
                    (void)qs_mem_read32(&h->mem, owner + 0xb8u, &ob8);
                    (void)qs_mem_read32(&h->mem, owner + 0xc0u, &oc0);
                    (void)qs_mem_read32(&h->mem, owner + 0xc4u, &oc4);
                    (void)qs_mem_read32(&h->mem, owner + 0xc8u, &oc8);
                    (void)qs_mem_read32(&h->mem, owner + 0x48u, &o48);
                    if (o48 != 0u) {
                        (void)qs_mem_read32(&h->mem, o48 + 0u, &o48vt);
                        (void)qs_mem_read32(&h->mem, o48 + 0xf4u, &o48f4);
                        if (getenv("QS_FORCE_ACTIVE") != NULL) {
                            (void)qs_mem_write32(&h->mem, o48 + 0xf4u, o48f4 | 8u);
                            o48f4 |= 8u;
                        }
                    }
                }
            }
            fprintf(stderr, "QS_MGRX anchor=0x%08x avt=0x%08x af4=0x%08x aworld=%08x,%08x,%08x owner=0x%08x owvt=0x%08x a8fn=0x%08x of4=%08x p174=%u p188=0x%08x ob0=%08x ob8=%08x oc0=%08x oc4=%08x oc8=%08x o48=0x%08x o48vt=0x%08x o48f4=0x%08x\n",
                    anchor, avt, af4, aworld[0], aworld[1], aworld[2], owner, owvt, a8fn, of4, p174, p188, ob0, ob8, oc0, oc4, oc8, o48, o48vt, o48f4);
        }
        fprintf(stderr, "QS_MGR mvt=0x%08x cam=0x%08x obj14=0x%08x o30=0x%08x cvt=0x%08x c40=%08x,%08x,%08x c90=%08x,%08x,%08x tgt=%08x,%08x,%08x up=%08x,%08x,%08x c344=0x%08x cvt344=0x%08x ovt=0x%08x o40=%08x,%08x,%08x o90=%08x,%08x,%08x o8=%08x,%08x,%08x o9c=%08x,%08x,%08x\n",
                mvt, mc, mo, m30, cvt, c40[0], c40[1], c40[2], c90[0], c90[1], c90[2],
                ct[0], ct[1], ct[2], cu[0], cu[1], cu[2], c344, cvt344, ovt,
                o40[0], o40[1], o40[2], o90[0], o90[1], o90[2],
                o8[0], o8[1], o8[2], o9c[0], o9c[1], o9c[2]);
        fflush(stderr);
        if (getenv("QS_MGR2") != NULL) {
            static int mgr2_done = 0;
            if (!mgr2_done && mo != 0u) {
                uint32_t oi;
                mgr2_done = 1;
                fprintf(stderr, "QMGR2 slots");
                for (oi = 0x10u; oi <= 0x40u; oi += 4u) {
                    uint32_t sv = 0u;
                    (void)qs_mem_read32(&h->mem, mgr + oi, &sv);
                    fprintf(stderr, " %02x=%08x", (unsigned)oi, (unsigned)sv);
                }
                fprintf(stderr, "\nQOBJ14");
                for (oi = 0u; oi < 0x120u; oi += 4u) {
                    uint32_t sv = 0u;
                    (void)qs_mem_read32(&h->mem, mo + oi, &sv);
                    fprintf(stderr, " %03x=%08x", (unsigned)oi, (unsigned)sv);
                }
                fprintf(stderr, "\nQOBJ30");
                for (oi = 0u; oi < 0x80u; oi += 4u) {
                    uint32_t sv = 0u;
                    (void)qs_mem_read32(&h->mem, m30 + oi, &sv);
                    fprintf(stderr, " %02x=%08x", (unsigned)oi, (unsigned)sv);
                }
                fprintf(stderr, "\n");
                fflush(stderr);
            }
        }
        {
            const char *sv = getenv("QS_SCAN_VT");
            static unsigned long scan_frame = 0ul;
            if (sv != NULL && sv[0] != '\0') {
                unsigned long target = 80ul;
                const char *sf = getenv("QS_SCAN_FRAME");
                if (sf != NULL && sf[0] != '\0') target = strtoul(sf, NULL, 0);
                scan_frame++;
                if (scan_frame == target) {
                    uint32_t want = (uint32_t)strtoul(sv, NULL, 0);
                    uint32_t pi;
                    uint32_t hist = 0u;
                    fprintf(stderr, "QS_SCAN_START vt=0x%08x frame=%lu\n", want, scan_frame);
                    for (pi = 0u; pi < QS_GUEST_PAGE_COUNT; pi++) {
                        uint8_t *pg = h->mem.pages[pi];
                        uint32_t wi;
                        if (pg == NULL) continue;
                        for (wi = 0u; wi < 1024u; wi++) {
                            uint32_t v = (uint32_t)pg[wi * 4u] |
                                ((uint32_t)pg[wi * 4u + 1u] << 8) |
                                ((uint32_t)pg[wi * 4u + 2u] << 16) |
                                ((uint32_t)pg[wi * 4u + 3u] << 24);
                            if (v == want) {
                                fprintf(stderr, "QS_SCAN_HIT addr=0x%08x\n",
                                        (unsigned)((pi << 12) + wi * 4u));
                                if (++hist >= 16u) break;
                            }
                        }
                        if (hist >= 16u) break;
                    }
                    fprintf(stderr, "QS_SCAN_DONE hits=%u\n", (unsigned)hist);
                    fflush(stderr);
                }
            }
        }
    }
    if (getenv("QS_FRAME_DIAG") != NULL) {
        static unsigned long fdiag_n = 0ul;
        uint32_t stv = 0u, mgr = 0x00ecd190u, gval = 0u;
        uint32_t mvt = 0u, mc = 0u, mo = 0u, m10 = 0u, m14 = 0u, m18 = 0u, m38 = 0u;
        uint32_t m50 = 0u, m54 = 0u, m58 = 0u, m90 = 0u, m94 = 0u, ma0 = 0u, mdc = 0u;
        uint32_t ovt = 0u, otgt = 0u, o174 = 0u, o188 = 0u;
        uint32_t opos0 = 0u, opos1 = 0u, opos2 = 0u, o5c = 0u, o60 = 0u, o40 = 0u;
        uint32_t cvt = 0u, ctx0 = 0u, ctx1 = 0u, ctx2 = 0u, ceye0 = 0u, ceye1 = 0u, ceye2 = 0u;
        uint32_t cfov = 0u, casp = 0u, cfar = 0u, cnear = 0u, viewnz = 0u, i;
        float dummy = 0.0f;
        (void)dummy;
        fdiag_n++;
        (void)qs_mem_read32(&h->mem, 0x00eecf80u, &stv);
        (void)qs_mem_read32(&h->mem, 0x00eeb95cu, &gval);
        (void)qs_mem_read32(&h->mem, mgr + 0u, &mvt);
        (void)qs_mem_read32(&h->mem, mgr + 0xcu, &mc);
        (void)qs_mem_read32(&h->mem, mgr + 0x10u, &m10);
        (void)qs_mem_read32(&h->mem, mgr + 0x14u, &m14);
        (void)qs_mem_read32(&h->mem, mgr + 0x18u, &m18);
        (void)qs_mem_read32(&h->mem, mgr + 0x38u, &m38);
        (void)qs_mem_read32(&h->mem, mgr + 0x50u, &m50);
        (void)qs_mem_read32(&h->mem, mgr + 0x54u, &m54);
        (void)qs_mem_read32(&h->mem, mgr + 0x58u, &m58);
        (void)qs_mem_read32(&h->mem, mgr + 0x90u, &m90);
        (void)qs_mem_read32(&h->mem, mgr + 0x94u, &m94);
        (void)qs_mem_read32(&h->mem, mgr + 0xa0u, &ma0);
        (void)qs_mem_read32(&h->mem, mgr + 0xdcu, &mdc);
        mo = m14;
        if (mo != 0u) {
            (void)qs_mem_read32(&h->mem, mo + 0u, &ovt);
            (void)qs_mem_read32(&h->mem, mo + 4u, &otgt);
            (void)qs_mem_read32(&h->mem, mo + 0x174u, &o174);
            (void)qs_mem_read32(&h->mem, mo + 0x188u, &o188);
            (void)qs_mem_read32(&h->mem, mo + 0x9cu, &opos0);
            (void)qs_mem_read32(&h->mem, mo + 0xa0u, &opos1);
            (void)qs_mem_read32(&h->mem, mo + 0xa4u, &opos2);
            (void)qs_mem_read32(&h->mem, mo + 0x5cu, &o5c);
            (void)qs_mem_read32(&h->mem, mo + 0x60u, &o60);
            (void)qs_mem_read32(&h->mem, mo + 0x40u, &o40);
        }
        if (mc != 0u) {
            (void)qs_mem_read32(&h->mem, mc + 0u, &cvt);
            (void)qs_mem_read32(&h->mem, mc + 0x10u, &ctx0);
            (void)qs_mem_read32(&h->mem, mc + 0x14u, &ctx1);
            (void)qs_mem_read32(&h->mem, mc + 0x18u, &ctx2);
            (void)qs_mem_read32(&h->mem, mc + 0x10cu, &ceye0);
            (void)qs_mem_read32(&h->mem, mc + 0x110u, &ceye1);
            (void)qs_mem_read32(&h->mem, mc + 0x114u, &ceye2);
            (void)qs_mem_read32(&h->mem, mc + 0x128u, &cfov);
            (void)qs_mem_read32(&h->mem, mc + 0x12cu, &casp);
            (void)qs_mem_read32(&h->mem, mc + 0x130u, &cnear);
            (void)qs_mem_read32(&h->mem, mc + 0x134u, &cfar);
            for (i = 0u; i < 16u; i++) {
                uint32_t v = 0u;
                (void)qs_mem_read32(&h->mem, mc + 0x200u + i * 4u, &v);
                if (v != 0u) viewnz++;
            }
        }
        fprintf(stderr, "QS_FDIAG f=%lu ms=%llu state=%u glb=%08x mvt=%08x cam=%08x act=%08x slot0=%08x anchor=%08x m10=%08x m14=%08x m50=%08x,%08x,%08x m90=%08x m94=%08x ma0=%08x mdc=%08x obj=[vt=%08x tgt=%08x f174=%08x f188=%08x pos=%08x,%08x,%08x f5c=%08x f60=%08x f40=%08x] cam=[vt=%08x tgtmat=%08x,%08x,%08x eye=%08x,%08x,%08x fov=%08x asp=%08x near=%08x far=%08x viewnz=%u] draws=%u progs=%u obj=%u layout=%u\n",
                fdiag_n, (unsigned long long)now_ms, (unsigned)stv, (unsigned)gval,
                (unsigned)mvt, (unsigned)mc, (unsigned)m14, (unsigned)m18,
                (unsigned)m38, (unsigned)m10, (unsigned)m14,
                (unsigned)m50, (unsigned)m54, (unsigned)m58,
                (unsigned)m90, (unsigned)m94, (unsigned)ma0, (unsigned)mdc,
                (unsigned)ovt, (unsigned)otgt, (unsigned)o174, (unsigned)o188,
                (unsigned)opos0, (unsigned)opos1, (unsigned)opos2,
                (unsigned)o5c, (unsigned)o60, (unsigned)o40,
                (unsigned)cvt, (unsigned)ctx0, (unsigned)ctx1, (unsigned)ctx2,
                (unsigned)ceye0, (unsigned)ceye1, (unsigned)ceye2,
                (unsigned)cfov, (unsigned)casp, (unsigned)cnear, (unsigned)cfar,
                (unsigned)viewnz, (unsigned)h->gles.draw_calls,
                (unsigned)h->gles.program_creates,
                (unsigned)h->foundation.object_count,
                (unsigned)h->foundation.layout_count);
        fflush(stderr);
    }
    if (stats_out != NULL) {
        *stats_out = s;
    }
    return QS_OK;
}
