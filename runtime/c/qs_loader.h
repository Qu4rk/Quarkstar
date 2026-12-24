/* Quarkstar guest Mach-O loader and sparse 32-bit guest address space (C runtime).
 * Port of the reference loader semantics in runtime/loader.py. Original code;
 * no game data. See AGENTS.md D-005 and section 5.8.
 *
 * Each guest access checks a 4 KiB page table with per-page permissions. Pages
 * are allocated lazily and zero-filled, so a 4 GiB guest address space costs one
 * pointer table plus the pages actually touched. Faults return a QsStatus and a
 * message in `error` instead of aborting, so the host can report them.
 */
#ifndef QS_LOADER_H
#define QS_LOADER_H

#include <stdint.h>
#include <stddef.h>

#define QS_GUEST_PAGE_SHIFT 12u
#define QS_GUEST_PAGE_SIZE (1u << QS_GUEST_PAGE_SHIFT)
#define QS_GUEST_PAGE_COUNT (1u << (32u - QS_GUEST_PAGE_SHIFT))

#define QS_PROT_READ 1u
#define QS_PROT_WRITE 2u
#define QS_PROT_EXEC 4u

#define QS_MAX_REGIONS 128u
#define QS_MAX_SEGMENTS 32u
#define QS_MAX_SECTIONS 64u
#define QS_DYLD_NAME_NONE 0xFFFFFFFFu

#define QS_STACK_TOP 0x70000000u
#define QS_STACK_SIZE 0x100000u

typedef enum QsStatus {
    QS_OK = 0,
    QS_ERR_ARG = -1,
    QS_ERR_RANGE = -2,
    QS_ERR_NOMEM = -3,
    QS_ERR_UNMAPPED = -4,
    QS_ERR_PERM = -5,
    QS_ERR_FORMAT = -6,
    QS_ERR_ENCRYPTED = -7,
    QS_ERR_UNSUPPORTED = -8,
    QS_ERR_NO_SLICE = -9,
    QS_ERR_TOO_MANY = -10,
    QS_ERR_NOT_FOUND = -11,
    QS_ERR_TIMEOUT = -12
} QsStatus;

typedef struct QsGuestRegion {
    char name[24];
    uint32_t vmaddr;
    uint32_t vmsize;
    uint32_t filesize;
    uint32_t prot;
} QsGuestRegion;

typedef struct QsGuestMemory {
    uint8_t **pages;      /* QS_GUEST_PAGE_COUNT lazily allocated pages */
    uint8_t *page_prot;   /* QS_GUEST_PAGE_COUNT permission bytes (0 = unmapped) */
    uint32_t region_count;
    QsGuestRegion regions[QS_MAX_REGIONS];
    char error[160];
} QsGuestMemory;

/* Bind lifted-code memory helpers (qs_ld* and qs_st* in qs_runtime.h) to a
 * loaded guest address space. While unbound they use the small static test
 * arena. A hooked fault handler may longjmp; otherwise faults abort. */
typedef void (*QsGuestFaultHook)(void *user, uint32_t addr, int is_write);
void qs_guest_bind_memory(QsGuestMemory *mem);
void qs_guest_unbind_memory(void);
void qs_guest_set_fault_hook(QsGuestFaultHook hook, void *user);
uint32_t qs_guest_fault_count(void);

int qs_mem_init(QsGuestMemory *mem);
void qs_mem_destroy(QsGuestMemory *mem);

int qs_mem_map(QsGuestMemory *mem, uint32_t vmaddr, uint32_t vmsize,
               const uint8_t *data, uint32_t data_size, uint32_t prot,
               const char *name);

int qs_mem_read(QsGuestMemory *mem, uint32_t addr, void *dst, uint32_t size);
int qs_mem_write(QsGuestMemory *mem, uint32_t addr, const void *src, uint32_t size);
int qs_mem_read8(QsGuestMemory *mem, uint32_t addr, uint32_t *value);
int qs_mem_read16(QsGuestMemory *mem, uint32_t addr, uint32_t *value);
int qs_mem_read32(QsGuestMemory *mem, uint32_t addr, uint32_t *value);
int qs_mem_write8(QsGuestMemory *mem, uint32_t addr, uint32_t value);
int qs_mem_write16(QsGuestMemory *mem, uint32_t addr, uint32_t value);
int qs_mem_write32(QsGuestMemory *mem, uint32_t addr, uint32_t value);

typedef struct QsSegmentInfo {
    char name[24];
    uint32_t vmaddr;
    uint32_t vmsize;
    uint32_t fileoff;
    uint32_t filesize;
    uint32_t initprot;
} QsSegmentInfo;

typedef struct QsSectionInfo {
    char sectname[24];
    char segname[24];
    uint32_t addr;
    uint32_t size;
    uint32_t offset;
    uint32_t flags;
    uint32_t reserved1;
    uint32_t reserved2;
} QsSectionInfo;

typedef struct QsStubSymbol {
    uint32_t addr;
    uint32_t name_off;
} QsStubSymbol;

typedef struct QsSymbolPointer {
    uint32_t addr;
    uint32_t name_off;
} QsSymbolPointer;

#define QS_BIND_KIND_BIND 0u
#define QS_BIND_KIND_LAZY 1u
#define QS_BIND_KIND_WEAK 2u

typedef struct QsBindRecord {
    uint32_t address;
    uint32_t name_off;
    uint32_t flags;
    int32_t dylib_ordinal;
    int64_t addend;
    uint8_t type;
    uint8_t kind;
} QsBindRecord;

typedef struct QsExportSymbol {
    uint32_t name_off;
    uint32_t value;
} QsExportSymbol;

typedef struct QsImportName {
    uint32_t name_off;
} QsImportName;

typedef struct QsLoadedImage {
    QsGuestMemory *memory;
    uint32_t entry_va;
    uint32_t entry_pc;
    int thumb;
    int has_text;
    uint32_t text_va;
    uint32_t text_size;
    uint32_t segment_count;
    QsSegmentInfo segments[QS_MAX_SEGMENTS];
    uint32_t section_count;
    QsSectionInfo sections[QS_MAX_SECTIONS];
    /* Dyld symbol/fixup metadata (own allocations; free with qs_image_destroy). */
    char *name_pool;
    uint32_t name_pool_size;
    uint32_t stub_count;
    QsStubSymbol *stubs;
    uint32_t pointer_count;
    QsSymbolPointer *symbol_pointers;
    uint32_t bind_count;
    QsBindRecord *binds;
    uint32_t rebase_count;
    uint32_t *rebases;
    uint32_t export_count;
    QsExportSymbol *exports;
    uint32_t import_count;
    QsImportName *imports;
    char error[160];
} QsLoadedImage;

/* Validate and map a thin (or fat, when an ARMv7 slice exists) cryptid==0
 * Mach-O image into `mem`. Segment data is copied; BSS (vmsize > filesize) is
 * zero-filled. Also parses LC_SYMTAB/LC_DYSYMTAB/LC_DYLD_INFO_ONLY metadata:
 * symbol stubs, symbol pointer slots, bind/rebase fixups, exports and imports. */
int qs_load_macho(QsGuestMemory *mem, const uint8_t *data, uint32_t size,
                  QsLoadedImage *out);

/* Release dyld metadata allocations owned by `out` and zero `out`.
 * Does not touch the guest memory passed to qs_load_macho. */
void qs_image_destroy(QsLoadedImage *out);

/* Resolve a pooled dyld name offset; returns NULL for QS_DYLD_NAME_NONE or an
 * invalid offset. */
const char *qs_dyld_string(const QsLoadedImage *img, uint32_t off);

/* Look up the symbol name for a stub / symbol-pointer slot VA; NULL if absent. */
const char *qs_find_stub_symbol(const QsLoadedImage *img, uint32_t addr);
const char *qs_find_pointer_symbol(const QsLoadedImage *img, uint32_t addr);

/* Find the import stub VA for a symbol name (sorted stub table). */
int qs_find_stub_address(const QsLoadedImage *img, const char *symbol,
                         uint32_t *addr_out);
/* Find an export value, with the ARM Thumb bit cleared (dyld bind form). */
int qs_find_export_value(const QsLoadedImage *img, const char *symbol,
                         uint32_t *value_out);

/* Resolve one dyld bind record to a guest value (before addend). */
typedef int (*QsBindResolver)(void *user, const QsLoadedImage *img,
                              const QsBindRecord *bind, const char *symbol,
                              uint32_t *value_out);

/* Apply all bind fixups through the caller's resolver. */
int qs_apply_bindings(QsGuestMemory *mem, const QsLoadedImage *img,
                      QsBindResolver resolve, void *user);
/* Apply dyld rebase fixups by adding slide to each pointer slot. */
int qs_apply_rebases(QsGuestMemory *mem, const QsLoadedImage *img,
                     int32_t slide);
/* Read non-zero __mod_init_func entries in order. */
int qs_initializer_entries(QsGuestMemory *mem, const QsLoadedImage *img,
                           uint32_t *out, uint32_t cap, uint32_t *count_out);
/* Find a section by name (first match); returns QS_ERR_NOT_FOUND if absent. */
int qs_find_section(const QsLoadedImage *img, const char *sectname,
                    QsSectionInfo *out);

typedef struct QsProcessState {
    uint32_t r0; /* argc */
    uint32_t r1; /* argv */
    uint32_t r2; /* envp */
    uint32_t sp; /* r13, 8-byte aligned */
    uint32_t lr; /* r14 = 0 */
    uint32_t entry_pc;
    uint32_t entry_va;
    uint32_t argv_va;
    uint32_t envp_va;
} QsProcessState;

/* Map the guest stack and build the M1 argc/argv/envp entry state. */
int qs_setup_process(QsGuestMemory *mem, const QsLoadedImage *image,
                     int argc, const char *const *argv,
                     int envc, const char *const *envp,
                     QsProcessState *out);

#endif
