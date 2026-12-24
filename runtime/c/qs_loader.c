/* Quarkstar guest Mach-O loader and sparse 32-bit address space (C runtime).
 * Original code ported from runtime/loader.py; no game data. See qs_loader.h.
 */
#include "qs_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QS_LIMIT_4G 0x100000000ull

#define QS_MH_MAGIC 0xFEEDFACEu
#define QS_FAT_MAGIC 0xCAFEBABEu
#define QS_CPU_TYPE_ARM 12u
#define QS_CPU_SUBTYPE_ARMV7 9u

#define QS_LC_SEGMENT 0x1u
#define QS_LC_SYMTAB 0x2u
#define QS_LC_DYSYMTAB 0xBu
#define QS_LC_ENCRYPTION_INFO 0x21u
#define QS_LC_MAIN 0x80000028u
#define QS_LC_DYLD_INFO_ONLY 0x80000022u

static int qs_parse_dyld_metadata(QsLoadedImage *img, const uint8_t *thin,
                                  uint32_t thin_size, const uint32_t symtab[4],
                                  int have_symtab, const uint32_t dysymtab[18],
                                  int have_dysymtab, const uint32_t dyld_info[10],
                                  int have_dyld_info);
static void qs_dyld_free(QsLoadedImage *img);

static uint32_t qs_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint32_t qs_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void qs_copy_fixed_name(char dst[24], const uint8_t *src, size_t max_len) {
    size_t i = 0;
    while (i < max_len && i < 23u && src[i] != 0u) {
        dst[i] = (char)src[i];
        i++;
    }
    dst[i] = '\0';
}

static void qs_error(char *err, const char *msg) {
    snprintf(err, 160, "%.159s", msg);
}

/* ------------------------------------------------------------------ */
/* Sparse guest memory                                                 */
/* ------------------------------------------------------------------ */

int qs_mem_init(QsGuestMemory *mem) {
    if (mem == NULL) {
        return QS_ERR_ARG;
    }
    memset(mem, 0, sizeof *mem);
    mem->pages = (uint8_t **)calloc(QS_GUEST_PAGE_COUNT, sizeof(uint8_t *));
    mem->page_prot = (uint8_t *)calloc(QS_GUEST_PAGE_COUNT, 1u);
    if (mem->pages == NULL || mem->page_prot == NULL) {
        free(mem->pages);
        free(mem->page_prot);
        mem->pages = NULL;
        mem->page_prot = NULL;
        return QS_ERR_NOMEM;
    }
    return QS_OK;
}

void qs_mem_destroy(QsGuestMemory *mem) {
    uint32_t i;
    if (mem == NULL) {
        return;
    }
    if (mem->pages != NULL) {
        for (i = 0; i < QS_GUEST_PAGE_COUNT; i++) {
            free(mem->pages[i]);
        }
        free(mem->pages);
    }
    free(mem->page_prot);
    memset(mem, 0, sizeof *mem);
}

static int qs_mem_check(QsGuestMemory *mem, uint32_t addr, uint32_t size,
                        uint32_t need) {
    uint64_t end;
    uint32_t first, last, page;

    if (mem == NULL || mem->pages == NULL || mem->page_prot == NULL) {
        return QS_ERR_ARG;
    }
    if (size == 0u) {
        return QS_OK;
    }
    end = (uint64_t)addr + (uint64_t)size;
    if (end > QS_LIMIT_4G) {
        snprintf(mem->error, sizeof mem->error,
                 "address 0x%08x + 0x%x outside 32-bit range", (unsigned)addr,
                 (unsigned)size);
        return QS_ERR_RANGE;
    }
    first = addr >> QS_GUEST_PAGE_SHIFT;
    last = (uint32_t)((end - 1u) >> QS_GUEST_PAGE_SHIFT);
    for (page = first; page <= last; page++) {
        uint8_t prot = mem->page_prot[page];
        if (prot == 0u) {
            snprintf(mem->error, sizeof mem->error, "unmapped page 0x%08x",
                     (unsigned)(page << QS_GUEST_PAGE_SHIFT));
            return QS_ERR_UNMAPPED;
        }
        if ((prot & need) != need) {
            snprintf(mem->error, sizeof mem->error,
                     "permission fault at 0x%08x (need %u, page has %u)",
                     (unsigned)addr, (unsigned)need, (unsigned)prot);
            return QS_ERR_PERM;
        }
    }
    return QS_OK;
}

static int qs_page_ensure(QsGuestMemory *mem, uint32_t page) {
    if (mem->pages[page] == NULL) {
        mem->pages[page] = (uint8_t *)calloc(QS_GUEST_PAGE_SIZE, 1u);
        if (mem->pages[page] == NULL) {
            qs_error(mem->error, "out of memory allocating guest page");
            return QS_ERR_NOMEM;
        }
    }
    return QS_OK;
}

static int qs_mem_write_raw(QsGuestMemory *mem, uint32_t addr,
                            const uint8_t *src, uint32_t size) {
    while (size > 0u) {
        uint32_t page = addr >> QS_GUEST_PAGE_SHIFT;
        uint32_t off = addr & (QS_GUEST_PAGE_SIZE - 1u);
        uint32_t n = QS_GUEST_PAGE_SIZE - off;
        int st;
        if (n > size) {
            n = size;
        }
        st = qs_page_ensure(mem, page);
        if (st != QS_OK) {
            return st;
        }
        memcpy(mem->pages[page] + off, src, n);
        addr += n;
        src += n;
        size -= n;
    }
    return QS_OK;
}

static int qs_mem_read_raw(const QsGuestMemory *mem, uint32_t addr,
                           uint8_t *dst, uint32_t size) {
    while (size > 0u) {
        uint32_t page = addr >> QS_GUEST_PAGE_SHIFT;
        uint32_t off = addr & (QS_GUEST_PAGE_SIZE - 1u);
        uint32_t n = QS_GUEST_PAGE_SIZE - off;
        if (n > size) {
            n = size;
        }
        if (mem->pages[page] != NULL) {
            memcpy(dst, mem->pages[page] + off, n);
        } else {
            memset(dst, 0, n);
        }
        addr += n;
        dst += n;
        size -= n;
    }
    return QS_OK;
}

int qs_mem_map(QsGuestMemory *mem, uint32_t vmaddr, uint32_t vmsize,
               const uint8_t *data, uint32_t data_size, uint32_t prot,
               const char *name) {
    uint32_t first, last, page;
    int st;
    QsGuestRegion *region;

    if (mem == NULL || mem->pages == NULL || mem->page_prot == NULL) {
        return QS_ERR_ARG;
    }
    if ((uint64_t)vmaddr + (uint64_t)vmsize > QS_LIMIT_4G) {
        qs_error(mem->error, "region out of 32-bit address range");
        return QS_ERR_RANGE;
    }
    if (data_size > vmsize || (data_size > 0u && data == NULL)) {
        qs_error(mem->error, "region data larger than vmsize");
        return QS_ERR_RANGE;
    }
    if (mem->region_count >= QS_MAX_REGIONS) {
        qs_error(mem->error, "too many guest regions");
        return QS_ERR_TOO_MANY;
    }
    if (vmsize > 0u) {
        first = vmaddr >> QS_GUEST_PAGE_SHIFT;
        last = (uint32_t)(((uint64_t)vmaddr + (uint64_t)vmsize - 1u) >>
                          QS_GUEST_PAGE_SHIFT);
        for (page = first; page <= last; page++) {
            mem->page_prot[page] = (uint8_t)(mem->page_prot[page] | prot);
        }
    }
    if (data_size > 0u) {
        st = qs_mem_write_raw(mem, vmaddr, data, data_size);
        if (st != QS_OK) {
            return st;
        }
    }
    region = &mem->regions[mem->region_count++];
    memset(region, 0, sizeof *region);
    if (name != NULL) {
        snprintf(region->name, sizeof region->name, "%.23s", name);
    }
    region->vmaddr = vmaddr;
    region->vmsize = vmsize;
    region->filesize = data_size;
    region->prot = prot;
    return QS_OK;
}

int qs_mem_read(QsGuestMemory *mem, uint32_t addr, void *dst, uint32_t size) {
    int st;
    if (size > 0u && dst == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_mem_check(mem, addr, size, QS_PROT_READ);
    if (st != QS_OK) {
        return st;
    }
    if (size == 0u) {
        return QS_OK;
    }
    return qs_mem_read_raw(mem, addr, (uint8_t *)dst, size);
}

int qs_mem_write(QsGuestMemory *mem, uint32_t addr, const void *src,
                 uint32_t size) {
    int st;
    if (size > 0u && src == NULL) {
        return QS_ERR_ARG;
    }
    {
        static int watch_init = 0;
        static uint32_t watch_lo = 0u, watch_hi = 0u;
        if (!watch_init) {
            const char *we = getenv("QS_WATCH_ADDR");
            const char *wl = getenv("QS_WATCH_LEN");
            uint32_t len = wl != NULL && wl[0] != '\0'
                               ? (uint32_t)strtoul(wl, NULL, 0)
                               : 64u;
            watch_init = 1;
            if (we != NULL && we[0] != '\0') {
                watch_lo = (uint32_t)strtoul(we, NULL, 0);
                watch_hi = watch_lo + (len != 0u ? len : 1u);
            }
        }
        if (watch_lo != 0u && addr < watch_hi && addr + size > watch_lo) {
            const uint8_t *wb = (const uint8_t *)src;
            uint32_t i, wn = size < 16u ? size : 16u;
            fprintf(stderr, "QS_WBULK W addr=0x%08x size=%u data=",
                    (unsigned)addr, (unsigned)size);
            for (i = 0u; i < wn; i++) {
                fprintf(stderr, "%02x", (unsigned)wb[i]);
            }
            fprintf(stderr, "\n");
        }
    }
    st = qs_mem_check(mem, addr, size, QS_PROT_WRITE);
    if (st != QS_OK) {
        return st;
    }
    if (size == 0u) {
        return QS_OK;
    }
    return qs_mem_write_raw(mem, addr, (const uint8_t *)src, size);
}

static int qs_mem_fast_page(QsGuestMemory *mem, uint32_t addr,
                            uint32_t need, uint32_t *page_out) {
    uint32_t page, off;
    uint8_t prot;
    if (mem == NULL || mem->pages == NULL || mem->page_prot == NULL) {
        return QS_ERR_ARG;
    }
    page = addr >> QS_GUEST_PAGE_SHIFT;
    off = addr & (QS_GUEST_PAGE_SIZE - 1u);
    prot = mem->page_prot[page];
    if (prot == 0u) {
        snprintf(mem->error, sizeof mem->error, "unmapped page 0x%08x",
                 (unsigned)(page << QS_GUEST_PAGE_SHIFT));
        return QS_ERR_UNMAPPED;
    }
    if ((prot & need) != need) {
        snprintf(mem->error, sizeof mem->error,
                 "permission fault at 0x%08x (need %u, page has %u)",
                 (unsigned)addr, (unsigned)need, (unsigned)prot);
        return QS_ERR_PERM;
    }
    (void)off;
    *page_out = page;
    return QS_OK;
}

int qs_mem_read8(QsGuestMemory *mem, uint32_t addr, uint32_t *value) {
    uint32_t page;
    int st;
    if (value == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_mem_fast_page(mem, addr, QS_PROT_READ, &page);
    if (st != QS_OK) {
        return st;
    }
    *value = mem->pages[page] != NULL
                 ? (uint32_t)mem->pages[page][addr & (QS_GUEST_PAGE_SIZE - 1u)]
                 : 0u;
    return QS_OK;
}

int qs_mem_read16(QsGuestMemory *mem, uint32_t addr, uint32_t *value) {
    uint32_t page, off = addr & (QS_GUEST_PAGE_SIZE - 1u);
    uint8_t b[2];
    int st;
    if (value == NULL) {
        return QS_ERR_ARG;
    }
    if (off <= QS_GUEST_PAGE_SIZE - 2u) {
        st = qs_mem_fast_page(mem, addr, QS_PROT_READ, &page);
        if (st != QS_OK) {
            return st;
        }
        if (mem->pages[page] != NULL) {
            const uint8_t *p = mem->pages[page] + off;
            *value = (uint32_t)p[0] | ((uint32_t)p[1] << 8);
        } else {
            *value = 0u;
        }
        return QS_OK;
    }
    st = qs_mem_read(mem, addr, b, 2u);
    if (st == QS_OK) {
        *value = (uint32_t)b[0] | ((uint32_t)b[1] << 8);
    }
    return st;
}

int qs_mem_read32(QsGuestMemory *mem, uint32_t addr, uint32_t *value) {
    uint32_t page, off = addr & (QS_GUEST_PAGE_SIZE - 1u);
    uint8_t b[4];
    int st;
    if (value == NULL) {
        return QS_ERR_ARG;
    }
    if (off <= QS_GUEST_PAGE_SIZE - 4u) {
        st = qs_mem_fast_page(mem, addr, QS_PROT_READ, &page);
        if (st != QS_OK) {
            return st;
        }
        if (mem->pages[page] != NULL) {
            *value = qs_le32(mem->pages[page] + off);
        } else {
            *value = 0u;
        }
        return QS_OK;
    }
    st = qs_mem_read(mem, addr, b, 4u);
    if (st == QS_OK) {
        *value = qs_le32(b);
    }
    return st;
}

int qs_mem_write8(QsGuestMemory *mem, uint32_t addr, uint32_t value) {
    uint32_t page;
    int st;
    {
        static int watch_init = 0;
        static uint32_t watch_lo = 0u, watch_hi = 0u;
        if (!watch_init) {
            const char *we = getenv("QS_WATCH_ADDR");
            const char *wl = getenv("QS_WATCH_LEN");
            uint32_t len = wl != NULL && wl[0] != '\0'
                               ? (uint32_t)strtoul(wl, NULL, 0)
                               : 64u;
            watch_init = 1;
            if (we != NULL && we[0] != '\0') {
                watch_lo = (uint32_t)strtoul(we, NULL, 0);
                watch_hi = watch_lo + (len != 0u ? len : 1u);
            }
        }
        if (watch_lo != 0u && addr >= watch_lo && addr < watch_hi) {
            fprintf(stderr, "QS_WATCH8 W addr=0x%08x val=0x%02x\n",
                    (unsigned)addr, (unsigned)(value & 0xffu));
        }
    }
    st = qs_mem_fast_page(mem, addr, QS_PROT_WRITE, &page);
    if (st != QS_OK) {
        return st;
    }
    st = qs_page_ensure(mem, page);
    if (st != QS_OK) {
        return st;
    }
    mem->pages[page][addr & (QS_GUEST_PAGE_SIZE - 1u)] = (uint8_t)(value & 0xFFu);
    return QS_OK;
}

int qs_mem_write16(QsGuestMemory *mem, uint32_t addr, uint32_t value) {
    uint32_t page, off = addr & (QS_GUEST_PAGE_SIZE - 1u);
    uint8_t b[2];
    int st;
    if (off <= QS_GUEST_PAGE_SIZE - 2u) {
        st = qs_mem_fast_page(mem, addr, QS_PROT_WRITE, &page);
        if (st != QS_OK) {
            return st;
        }
        st = qs_page_ensure(mem, page);
        if (st != QS_OK) {
            return st;
        }
        mem->pages[page][off] = (uint8_t)(value & 0xFFu);
        mem->pages[page][off + 1u] = (uint8_t)((value >> 8) & 0xFFu);
        return QS_OK;
    }
    b[0] = (uint8_t)(value & 0xFFu);
    b[1] = (uint8_t)((value >> 8) & 0xFFu);
    return qs_mem_write(mem, addr, b, 2u);
}

int qs_mem_write32(QsGuestMemory *mem, uint32_t addr, uint32_t value) {
    uint32_t page, off = addr & (QS_GUEST_PAGE_SIZE - 1u);
    uint8_t b[4];
    int st;
    {
        static int watch_init = 0;
        static uint32_t watch_lo = 0u, watch_hi = 0u;
        if (!watch_init) {
            const char *we = getenv("QS_WATCH_ADDR");
            const char *wl = getenv("QS_WATCH_LEN");
            uint32_t len = wl != NULL && wl[0] != '\0'
                               ? (uint32_t)strtoul(wl, NULL, 0)
                               : 64u;
            watch_init = 1;
            if (we != NULL && we[0] != '\0') {
                watch_lo = (uint32_t)strtoul(we, NULL, 0);
                watch_hi = watch_lo + (len != 0u ? len : 1u);
            }
        }
        if (watch_lo != 0u && addr >= watch_lo && addr < watch_hi) {
            fprintf(stderr, "QS_WATCH W addr=0x%08x val=0x%08x\n",
                    (unsigned)addr, (unsigned)value);
        }
    }
    if (off <= QS_GUEST_PAGE_SIZE - 4u) {
        st = qs_mem_fast_page(mem, addr, QS_PROT_WRITE, &page);
        if (st != QS_OK) {
            return st;
        }
        st = qs_page_ensure(mem, page);
        if (st != QS_OK) {
            return st;
        }
        mem->pages[page][off] = (uint8_t)(value & 0xFFu);
        mem->pages[page][off + 1u] = (uint8_t)((value >> 8) & 0xFFu);
        mem->pages[page][off + 2u] = (uint8_t)((value >> 16) & 0xFFu);
        mem->pages[page][off + 3u] = (uint8_t)((value >> 24) & 0xFFu);
        return QS_OK;
    }
    b[0] = (uint8_t)(value & 0xFFu);
    b[1] = (uint8_t)((value >> 8) & 0xFFu);
    b[2] = (uint8_t)((value >> 16) & 0xFFu);
    b[3] = (uint8_t)((value >> 24) & 0xFFu);
    return qs_mem_write(mem, addr, b, 4u);
}

/* ------------------------------------------------------------------ */
/* Mach-O loader                                                       */
/* ------------------------------------------------------------------ */

static int qs_extract_armv7_slice(const uint8_t *data, uint32_t size,
                                  const uint8_t **slice, uint32_t *slice_size,
                                  QsLoadedImage *out) {
    uint32_t nfat, index;

    if (size < 4u) {
        qs_error(out->error, "file too small for Mach-O header");
        return QS_ERR_FORMAT;
    }
    if (qs_be32(data) != QS_FAT_MAGIC) {
        *slice = data;
        *slice_size = size;
        return QS_OK;
    }
    if (size < 8u) {
        qs_error(out->error, "truncated fat Mach-O header");
        return QS_ERR_FORMAT;
    }
    nfat = qs_be32(data + 4);
    if (nfat > 32u) {
        snprintf(out->error, sizeof out->error, "implausible fat slice count %u",
                 (unsigned)nfat);
        return QS_ERR_FORMAT;
    }
    for (index = 0; index < nfat; index++) {
        uint64_t arch_off = 8u + (uint64_t)index * 20u;
        const uint8_t *ent;
        uint32_t cputype, cpusubtype, off, sz;
        if (arch_off + 20u > (uint64_t)size) {
            qs_error(out->error, "truncated fat arch table");
            return QS_ERR_FORMAT;
        }
        ent = data + (uint32_t)arch_off;
        cputype = qs_be32(ent);
        cpusubtype = qs_be32(ent + 4);
        off = qs_be32(ent + 8);
        sz = qs_be32(ent + 12);
        if (cputype == QS_CPU_TYPE_ARM &&
            (cpusubtype & 0x00FFFFFFu) == QS_CPU_SUBTYPE_ARMV7) {
            if ((uint64_t)off + (uint64_t)sz > (uint64_t)size) {
                qs_error(out->error, "fat slice extends past file end");
                return QS_ERR_FORMAT;
            }
            *slice = data + off;
            *slice_size = sz;
            return QS_OK;
        }
    }
    qs_error(out->error, "no thin ARMv7 slice found in fat binary");
    return QS_ERR_NO_SLICE;
}

int qs_load_macho(QsGuestMemory *mem, const uint8_t *data, uint32_t size,
                  QsLoadedImage *out) {
    const uint8_t *thin = NULL;
    uint32_t thin_size = 0;
    uint32_t magic, cputype, cpusubtype, ncmds, i, off;
    int st;
    int crypt_found = 0, entryoff_found = 0;
    uint32_t cryptid = 0, entryoff = 0;
    int text_seg_index = -1;
    uint32_t symtab[4], dysymtab[18], dyld_info[10];
    int have_symtab = 0, have_dysymtab = 0, have_dyld_info = 0;

    if (mem == NULL || mem->pages == NULL || data == NULL || out == NULL) {
        return QS_ERR_ARG;
    }
    memset(out, 0, sizeof *out);
    out->memory = mem;

    st = qs_extract_armv7_slice(data, size, &thin, &thin_size, out);
    if (st != QS_OK) {
        return st;
    }
    if (thin_size < 28u) {
        qs_error(out->error, "file too small for Mach-O header");
        return QS_ERR_FORMAT;
    }
    magic = qs_le32(thin);
    if (magic != QS_MH_MAGIC) {
        snprintf(out->error, sizeof out->error,
                 "unsupported Mach-O magic 0x%08x (expected thin 32-bit)",
                 (unsigned)magic);
        return QS_ERR_UNSUPPORTED;
    }
    cputype = qs_le32(thin + 4);
    cpusubtype = qs_le32(thin + 8);
    if (cputype != QS_CPU_TYPE_ARM || cpusubtype != QS_CPU_SUBTYPE_ARMV7) {
        snprintf(out->error, sizeof out->error,
                 "unsupported slice cputype=%u cpusubtype=%u", (unsigned)cputype,
                 (unsigned)cpusubtype);
        return QS_ERR_UNSUPPORTED;
    }
    ncmds = qs_le32(thin + 16);
    off = 28u;
    for (i = 0; i < ncmds; i++) {
        uint32_t cmd, cmdsize;
        if ((uint64_t)off + 8u > (uint64_t)thin_size) {
            qs_error(out->error, "truncated load command");
            return QS_ERR_FORMAT;
        }
        cmd = qs_le32(thin + off);
        cmdsize = qs_le32(thin + off + 4);
        if (cmdsize < 8u || (uint64_t)off + (uint64_t)cmdsize > (uint64_t)thin_size) {
            qs_error(out->error, "bad load command size");
            return QS_ERR_FORMAT;
        }
        if (cmd == QS_LC_SEGMENT) {
            char segname[24];
            uint32_t vmaddr, vmsize, fileoff, filesize, initprot, nsects, sec;
            if (cmdsize < 56u) {
                qs_error(out->error, "truncated LC_SEGMENT");
                return QS_ERR_FORMAT;
            }
            qs_copy_fixed_name(segname, thin + off + 8, 16u);
            vmaddr = qs_le32(thin + off + 24);
            vmsize = qs_le32(thin + off + 28);
            fileoff = qs_le32(thin + off + 32);
            filesize = qs_le32(thin + off + 36);
            initprot = qs_le32(thin + off + 44);
            nsects = qs_le32(thin + off + 48);
            if ((uint64_t)fileoff + (uint64_t)filesize > (uint64_t)thin_size) {
                snprintf(out->error, sizeof out->error,
                         "segment %.23s file range out of bounds", segname);
                return QS_ERR_FORMAT;
            }
            if (out->segment_count >= QS_MAX_SEGMENTS) {
                qs_error(out->error, "too many segments");
                return QS_ERR_TOO_MANY;
            }
            if (strcmp(segname, "__PAGEZERO") != 0) {
                st = qs_mem_map(mem, vmaddr, vmsize, thin + fileoff, filesize,
                                initprot, segname);
                if (st != QS_OK) {
                    snprintf(out->error, sizeof out->error,
                             "map segment %.23s failed: %.110s", segname,
                             mem->error);
                    return st;
                }
                if (strcmp(segname, "__TEXT") == 0 && text_seg_index < 0) {
                    text_seg_index = (int)out->segment_count;
                }
            }
            memset(&out->segments[out->segment_count], 0,
                   sizeof out->segments[0]);
            snprintf(out->segments[out->segment_count].name,
                     sizeof out->segments[0].name, "%.23s", segname);
            out->segments[out->segment_count].vmaddr = vmaddr;
            out->segments[out->segment_count].vmsize = vmsize;
            out->segments[out->segment_count].fileoff = fileoff;
            out->segments[out->segment_count].filesize = filesize;
            out->segments[out->segment_count].initprot = initprot;
            out->segment_count++;

            sec = off + 56u;
            {
                uint32_t s;
                for (s = 0; s < nsects; s++) {
                    char sectname[24], sectseg[24];
                    if ((uint64_t)sec + 68u > (uint64_t)off + (uint64_t)cmdsize) {
                        qs_error(out->error, "truncated section record");
                        return QS_ERR_FORMAT;
                    }
                    QsSectionInfo *si;
                    qs_copy_fixed_name(sectname, thin + sec, 16u);
                    qs_copy_fixed_name(sectseg, thin + sec + 16, 16u);
                    if (out->section_count >= QS_MAX_SECTIONS) {
                        qs_error(out->error, "too many sections");
                        return QS_ERR_TOO_MANY;
                    }
                    si = &out->sections[out->section_count++];
                    memset(si, 0, sizeof *si);
                    snprintf(si->sectname, sizeof si->sectname, "%.23s", sectname);
                    snprintf(si->segname, sizeof si->segname, "%.23s", sectseg);
                    si->addr = qs_le32(thin + sec + 32);
                    si->size = qs_le32(thin + sec + 36);
                    si->offset = qs_le32(thin + sec + 40);
                    si->flags = qs_le32(thin + sec + 56);
                    si->reserved1 = qs_le32(thin + sec + 60);
                    si->reserved2 = qs_le32(thin + sec + 64);
                    if (strcmp(sectseg, "__TEXT") == 0 &&
                        strcmp(sectname, "__text") == 0) {
                        out->text_va = si->addr;
                        out->text_size = si->size;
                        out->has_text = 1;
                    }
                    sec += 68u;
                }
            }
        } else if (cmd == QS_LC_SYMTAB) {
            uint32_t k;
            if (cmdsize < 24u) {
                qs_error(out->error, "truncated LC_SYMTAB");
                return QS_ERR_FORMAT;
            }
            for (k = 0; k < 4u; k++) {
                symtab[k] = qs_le32(thin + off + 8u + 4u * k);
            }
            have_symtab = 1;
        } else if (cmd == QS_LC_DYSYMTAB) {
            uint32_t k;
            if (cmdsize < 80u) {
                qs_error(out->error, "truncated LC_DYSYMTAB");
                return QS_ERR_FORMAT;
            }
            for (k = 0; k < 18u; k++) {
                dysymtab[k] = qs_le32(thin + off + 8u + 4u * k);
            }
            have_dysymtab = 1;
        } else if (cmd == QS_LC_DYLD_INFO_ONLY) {
            uint32_t k;
            if (cmdsize < 48u) {
                qs_error(out->error, "truncated LC_DYLD_INFO_ONLY");
                return QS_ERR_FORMAT;
            }
            for (k = 0; k < 10u; k++) {
                dyld_info[k] = qs_le32(thin + off + 8u + 4u * k);
            }
            have_dyld_info = 1;
        } else if (cmd == QS_LC_ENCRYPTION_INFO) {
            if (cmdsize < 20u) {
                qs_error(out->error, "truncated LC_ENCRYPTION_INFO");
                return QS_ERR_FORMAT;
            }
            cryptid = qs_le32(thin + off + 16);
            crypt_found = 1;
        } else if (cmd == QS_LC_MAIN) {
            uint32_t hi;
            if (cmdsize < 24u) {
                qs_error(out->error, "truncated LC_MAIN");
                return QS_ERR_FORMAT;
            }
            hi = qs_le32(thin + off + 12);
            if (hi != 0u) {
                qs_error(out->error, "LC_MAIN entry offset exceeds 32-bit range");
                return QS_ERR_RANGE;
            }
            entryoff = qs_le32(thin + off + 8);
            entryoff_found = 1;
        }
        off += cmdsize;
    }

    if (!crypt_found) {
        qs_error(out->error, "missing LC_ENCRYPTION_INFO");
        return QS_ERR_FORMAT;
    }
    if (cryptid != 0u) {
        snprintf(out->error, sizeof out->error,
                 "encrypted executable cryptid=%u (no decryption)",
                 (unsigned)cryptid);
        return QS_ERR_ENCRYPTED;
    }
    if (text_seg_index < 0) {
        qs_error(out->error, "missing __TEXT segment");
        return QS_ERR_FORMAT;
    }
    if (!entryoff_found) {
        qs_error(out->error, "missing LC_MAIN entry point");
        return QS_ERR_FORMAT;
    }
    {
        const QsSegmentInfo *text = &out->segments[text_seg_index];
        int in_exec = 0;
        out->entry_va = (uint32_t)(text->vmaddr + entryoff - text->fileoff);
        out->entry_pc = out->entry_va & ~1u;
        for (i = 0; i < out->segment_count; i++) {
            const QsSegmentInfo *seg = &out->segments[i];
            if (strcmp(seg->name, "__PAGEZERO") != 0 &&
                (seg->initprot & QS_PROT_EXEC) != 0u &&
                seg->vmaddr <= out->entry_pc &&
                (uint64_t)out->entry_pc <
                    (uint64_t)seg->vmaddr + (uint64_t)seg->vmsize) {
                in_exec = 1;
                break;
            }
        }
        if (!in_exec) {
            snprintf(out->error, sizeof out->error,
                     "entry VA 0x%08x outside executable segment",
                     (unsigned)out->entry_va);
            return QS_ERR_FORMAT;
        }
    }
    out->thumb = (int)(out->entry_va & 1u);
    st = qs_parse_dyld_metadata(out, thin, thin_size, symtab, have_symtab,
                                dysymtab, have_dysymtab, dyld_info,
                                have_dyld_info);
    if (st != QS_OK) {
        qs_dyld_free(out);
        return st;
    }
    return QS_OK;
}

/* ------------------------------------------------------------------ */
/* Dyld symbols, stubs, bind and rebase metadata                       */
/* ------------------------------------------------------------------ */

#define QS_N_STAB 0xE0u
#define QS_N_TYPE 0x0Eu
#define QS_N_UNDF 0x0u
#define QS_N_EXT 0x01u
#define QS_SECTION_TYPE_MASK 0xFFu
#define QS_S_NON_LAZY_SYMBOL_POINTERS 0x6u
#define QS_S_LAZY_SYMBOL_POINTERS 0x7u
#define QS_S_SYMBOL_STUBS 0x8u
#define QS_NLIST_SIZE 12u

typedef struct QsNamePool {
    char *data;
    uint32_t size;
    uint32_t cap;
} QsNamePool;

typedef struct QsDyldCtx {
    QsLoadedImage *img;
    const uint8_t *thin;
    uint32_t thin_size;
    QsNamePool pool;
    uint32_t stub_cap;
    uint32_t pointer_cap;
    uint32_t bind_cap;
    uint32_t rebase_cap;
    uint32_t export_cap;
    uint32_t import_cap;
    uint32_t *sym_names;
    uint32_t nsyms;
    const uint8_t *indirect;
    uint32_t n_indirect;
} QsDyldCtx;

static int qs_pool_add(QsNamePool *pool, const char *s, uint32_t len,
                       uint32_t *off_out) {
    uint64_t need = (uint64_t)pool->size + (uint64_t)len + 1u;
    if (need > 0xFFFFFFFFull) {
        return QS_ERR_NOMEM;
    }
    if (need > (uint64_t)pool->cap) {
        uint32_t cap = pool->cap != 0u ? pool->cap : 1024u;
        char *next;
        while ((uint64_t)cap < need) {
            if (cap > 0x40000000u) {
                cap = (uint32_t)need;
                break;
            }
            cap *= 2u;
        }
        next = (char *)realloc(pool->data, cap);
        if (next == NULL) {
            return QS_ERR_NOMEM;
        }
        pool->data = next;
        pool->cap = cap;
    }
    if (len > 0u) {
        memcpy(pool->data + pool->size, s, len);
    }
    pool->data[pool->size + len] = '\0';
    *off_out = pool->size;
    pool->size += len + 1u;
    return QS_OK;
}

static const char *qs_pool_ptr(const QsNamePool *pool, uint32_t off) {
    if (pool->data == NULL || off >= pool->size) {
        return "";
    }
    return pool->data + off;
}

static int qs_grow(void **arr, uint32_t *cap, uint32_t need, size_t elem) {
    uint32_t newcap;
    void *p;
    if (need <= *cap) {
        return QS_OK;
    }
    newcap = *cap != 0u ? *cap : 32u;
    while (newcap < need) {
        if (newcap > 0x3FFFFFFFu) {
            newcap = need;
            break;
        }
        newcap *= 2u;
    }
    p = realloc(*arr, (size_t)newcap * elem);
    if (p == NULL) {
        return QS_ERR_NOMEM;
    }
    *arr = p;
    *cap = newcap;
    return QS_OK;
}

static int qs_uleb(const uint8_t *buf, uint32_t end, uint32_t *pos,
                   uint64_t *out) {
    uint64_t result = 0;
    uint32_t shift = 0;
    for (;;) {
        uint8_t byte;
        if (*pos >= end) {
            return QS_ERR_FORMAT;
        }
        byte = buf[(*pos)++];
        result |= (uint64_t)(byte & 0x7Fu) << shift;
        if ((byte & 0x80u) == 0u) {
            *out = result;
            return QS_OK;
        }
        shift += 7u;
        if (shift > 63u) {
            return QS_ERR_FORMAT;
        }
    }
}

static int qs_sleb(const uint8_t *buf, uint32_t end, uint32_t *pos,
                   int64_t *out) {
    uint64_t result = 0;
    uint32_t shift = 0;
    for (;;) {
        uint8_t byte;
        if (*pos >= end) {
            return QS_ERR_FORMAT;
        }
        byte = buf[(*pos)++];
        result |= (uint64_t)(byte & 0x7Fu) << shift;
        shift += 7u;
        if ((byte & 0x80u) == 0u) {
            if (shift < 64u && (byte & 0x40u) != 0u) {
                result |= (~(uint64_t)0) << shift;
            }
            *out = (int64_t)result;
            return QS_OK;
        }
        if (shift > 63u) {
            return QS_ERR_FORMAT;
        }
    }
}

static uint32_t qs_resolve_indirect(const QsDyldCtx *c, uint32_t entry_index) {
    uint32_t sym_index;
    if (c->indirect == NULL || entry_index >= c->n_indirect) {
        return QS_DYLD_NAME_NONE;
    }
    sym_index = qs_le32(c->indirect + (size_t)entry_index * 4u);
    if ((sym_index & 0xC0000000u) != 0u || sym_index >= c->nsyms ||
        c->sym_names == NULL) {
        return QS_DYLD_NAME_NONE;
    }
    return c->sym_names[sym_index];
}

static int qs_add_export(QsDyldCtx *c, uint32_t name_off, uint32_t value) {
    QsLoadedImage *img = c->img;
    const char *name = qs_pool_ptr(&c->pool, name_off);
    uint32_t k;
    int st;
    for (k = 0; k < img->export_count; k++) {
        if (strcmp(qs_pool_ptr(&c->pool, img->exports[k].name_off), name) == 0) {
            img->exports[k].value = value;
            return QS_OK;
        }
    }
    st = qs_grow((void **)&img->exports, &c->export_cap, img->export_count + 1u,
                 sizeof(QsExportSymbol));
    if (st != QS_OK) {
        qs_error(img->error, "out of memory storing export symbols");
        return st;
    }
    img->exports[img->export_count].name_off = name_off;
    img->exports[img->export_count].value = value;
    img->export_count++;
    return QS_OK;
}

static int qs_add_import(QsDyldCtx *c, uint32_t name_off) {
    QsLoadedImage *img = c->img;
    const char *name = qs_pool_ptr(&c->pool, name_off);
    uint32_t k;
    int st;
    for (k = 0; k < img->import_count; k++) {
        if (strcmp(qs_pool_ptr(&c->pool, img->imports[k].name_off), name) == 0) {
            return QS_OK;
        }
    }
    st = qs_grow((void **)&img->imports, &c->import_cap, img->import_count + 1u,
                 sizeof(QsImportName));
    if (st != QS_OK) {
        qs_error(img->error, "out of memory storing import names");
        return st;
    }
    img->imports[img->import_count++].name_off = name_off;
    return QS_OK;
}

static int qs_bind_record(QsDyldCtx *c, int32_t seg_idx, uint32_t seg_off,
                          uint32_t sym_off, uint32_t flags, int32_t ordinal,
                          uint8_t btype, int64_t addend, uint8_t kind) {
    QsLoadedImage *img = c->img;
    QsBindRecord *rec;
    int st;

    if (seg_idx < 0 || (uint32_t)seg_idx >= img->segment_count) {
        qs_error(img->error, "bind without valid segment");
        return QS_ERR_FORMAT;
    }
    if (sym_off == QS_DYLD_NAME_NONE) {
        qs_error(img->error, "bind without symbol");
        return QS_ERR_FORMAT;
    }
    st = qs_grow((void **)&img->binds, &c->bind_cap, img->bind_count + 1u,
                 sizeof(QsBindRecord));
    if (st != QS_OK) {
        qs_error(img->error, "out of memory storing bind records");
        return st;
    }
    rec = &img->binds[img->bind_count++];
    memset(rec, 0, sizeof *rec);
    rec->address = img->segments[seg_idx].vmaddr + seg_off;
    rec->name_off = sym_off;
    rec->flags = flags;
    rec->dylib_ordinal = ordinal;
    rec->type = btype;
    rec->kind = kind;
    rec->addend = addend;
    return QS_OK;
}

static int qs_decode_binds(QsDyldCtx *c, uint32_t start, uint32_t size,
                           uint8_t kind) {
    QsLoadedImage *img = c->img;
    const uint8_t *buf = c->thin;
    uint32_t end = start + size;
    uint32_t pos = start;
    int32_t ordinal = 0;
    uint32_t flags = 0, sym_off = QS_DYLD_NAME_NONE;
    uint8_t btype = 0;
    int64_t addend = 0;
    int32_t seg_idx = -1;
    uint32_t seg_off = 0;
    int stopped = 0;

    while (pos < end && !stopped) {
        uint8_t byte = buf[pos++];
        uint8_t op = (uint8_t)(byte & 0xF0u);
        uint8_t imm = (uint8_t)(byte & 0x0Fu);
        uint64_t uv = 0;
        int64_t sv = 0;
        int st = QS_OK;

        switch (op) {
        case 0x00: /* DONE */
            if (kind != QS_BIND_KIND_LAZY) {
                stopped = 1;
            }
            break;
        case 0x10: /* SET_DYLIB_ORDINAL_IMM */
            ordinal = (int32_t)imm;
            break;
        case 0x20: /* SET_DYLIB_ORDINAL_ULEB */
            st = qs_uleb(buf, end, &pos, &uv);
            ordinal = (int32_t)(uint32_t)uv;
            break;
        case 0x30: /* SET_DYLIB_SPECIAL_IMM */
            if (imm == 0u) {
                ordinal = 0;
            } else {
                ordinal = (int32_t)((uint32_t)(imm | 0xF0u) - 0x100u);
            }
            break;
        case 0x40: { /* SET_SYMBOL_TRAILING_FLAGS_IMM */
            uint32_t sym_start = pos;
            uint32_t sym_end;
            while (pos < end && buf[pos] != 0u) {
                pos++;
            }
            if (pos >= end) {
                qs_error(img->error, "unterminated bind symbol");
                return QS_ERR_FORMAT;
            }
            sym_end = pos++;
            flags = imm;
            if (sym_end == sym_start) {
                sym_off = QS_DYLD_NAME_NONE;
            } else {
                st = qs_pool_add(&c->pool, (const char *)buf + sym_start,
                                 sym_end - sym_start, &sym_off);
            }
            break;
        }
        case 0x50: /* SET_TYPE_IMM */
            btype = imm;
            break;
        case 0x60: /* SET_ADDEND_SLEB */
            st = qs_sleb(buf, end, &pos, &sv);
            addend = sv;
            break;
        case 0x70: /* SET_SEGMENT_AND_OFFSET_ULEB */
            seg_idx = (int32_t)imm;
            st = qs_uleb(buf, end, &pos, &uv);
            seg_off = (uint32_t)uv;
            break;
        case 0x80: /* ADD_ADDR_ULEB */
            st = qs_uleb(buf, end, &pos, &uv);
            seg_off += (uint32_t)uv;
            break;
        case 0x90: /* DO_BIND */
            st = qs_bind_record(c, seg_idx, seg_off, sym_off, flags, ordinal,
                                btype, addend, kind);
            seg_off += 4u;
            break;
        case 0xA0: /* DO_BIND_ADD_ADDR_ULEB */
            st = qs_uleb(buf, end, &pos, &uv);
            if (st == QS_OK) {
                st = qs_bind_record(c, seg_idx, seg_off, sym_off, flags,
                                    ordinal, btype, addend, kind);
            }
            seg_off += (uint32_t)uv + 4u;
            break;
        case 0xB0: /* DO_BIND_ADD_ADDR_IMM_SCALED */
            st = qs_bind_record(c, seg_idx, seg_off, sym_off, flags, ordinal,
                                btype, addend, kind);
            seg_off += (uint32_t)imm * 4u + 4u;
            break;
        case 0xC0: { /* DO_BIND_ULEB_TIMES_SKIPPING_ULEB */
            uint64_t count = 0, skip = 0, n;
            st = qs_uleb(buf, end, &pos, &count);
            if (st == QS_OK) {
                st = qs_uleb(buf, end, &pos, &skip);
            }
            if (st == QS_OK && count > (uint64_t)c->thin_size) {
                qs_error(img->error, "bind repeat count implausible");
                return QS_ERR_FORMAT;
            }
            for (n = 0; n < count && st == QS_OK; n++) {
                st = qs_bind_record(c, seg_idx, seg_off, sym_off, flags,
                                    ordinal, btype, addend, kind);
                seg_off += (uint32_t)skip + 4u;
            }
            break;
        }
        default:
            snprintf(img->error, sizeof img->error,
                     "unsupported bind opcode 0x%02x", (unsigned)byte);
            return QS_ERR_FORMAT;
        }
        if (st == QS_ERR_FORMAT) {
            if (img->error[0] == '\0') {
                qs_error(img->error, "truncated ULEB128/SLEB128 in dyld info");
            }
            return st;
        }
        if (st != QS_OK) {
            return st;
        }
    }
    return QS_OK;
}

static int qs_rebase_record(QsDyldCtx *c, int32_t seg_idx, uint32_t seg_off) {
    QsLoadedImage *img = c->img;
    int st;

    if (seg_idx < 0 || (uint32_t)seg_idx >= img->segment_count) {
        qs_error(img->error, "rebase without valid segment");
        return QS_ERR_FORMAT;
    }
    st = qs_grow((void **)&img->rebases, &c->rebase_cap, img->rebase_count + 1u,
                 sizeof(uint32_t));
    if (st != QS_OK) {
        qs_error(img->error, "out of memory storing rebase records");
        return st;
    }
    img->rebases[img->rebase_count++] = img->segments[seg_idx].vmaddr + seg_off;
    return QS_OK;
}

static int qs_decode_rebases(QsDyldCtx *c, uint32_t start, uint32_t size) {
    QsLoadedImage *img = c->img;
    const uint8_t *buf = c->thin;
    uint32_t end = start + size;
    uint32_t pos = start;
    int32_t seg_idx = -1;
    uint32_t seg_off = 0;

    while (pos < end) {
        uint8_t byte = buf[pos++];
        uint8_t op = (uint8_t)(byte & 0xF0u);
        uint8_t imm = (uint8_t)(byte & 0x0Fu);
        uint64_t uv = 0;
        int st = QS_OK;

        if (op == 0x00) { /* DONE */
            break;
        }
        switch (op) {
        case 0x10: /* SET_TYPE_IMM */
            break;
        case 0x20: /* SET_SEGMENT_AND_OFFSET_ULEB */
            seg_idx = (int32_t)imm;
            st = qs_uleb(buf, end, &pos, &uv);
            seg_off = (uint32_t)uv;
            break;
        case 0x30: /* ADD_ADDR_ULEB */
            st = qs_uleb(buf, end, &pos, &uv);
            seg_off += (uint32_t)uv;
            break;
        case 0x40: /* ADD_ADDR_IMM_SCALED */
            seg_off += (uint32_t)imm * 4u;
            break;
        case 0x50: { /* DO_REBASE_IMM_TIMES */
            uint32_t n;
            for (n = 0; n < (uint32_t)imm && st == QS_OK; n++) {
                st = qs_rebase_record(c, seg_idx, seg_off);
                seg_off += 4u;
            }
            break;
        }
        case 0x60: { /* DO_REBASE_ULEB_TIMES */
            uint64_t count = 0, n;
            st = qs_uleb(buf, end, &pos, &count);
            if (st == QS_OK && count > (uint64_t)c->thin_size) {
                qs_error(img->error, "rebase repeat count implausible");
                return QS_ERR_FORMAT;
            }
            for (n = 0; n < count && st == QS_OK; n++) {
                st = qs_rebase_record(c, seg_idx, seg_off);
                seg_off += 4u;
            }
            break;
        }
        case 0x70: { /* DO_REBASE_ADD_ADDR_ULEB */
            st = qs_uleb(buf, end, &pos, &uv);
            if (st == QS_OK) {
                st = qs_rebase_record(c, seg_idx, seg_off);
            }
            seg_off += (uint32_t)uv + 4u;
            break;
        }
        case 0x80: { /* DO_REBASE_ULEB_TIMES_SKIPPING_ULEB */
            uint64_t count = 0, skip = 0, n;
            st = qs_uleb(buf, end, &pos, &count);
            if (st == QS_OK) {
                st = qs_uleb(buf, end, &pos, &skip);
            }
            if (st == QS_OK && count > (uint64_t)c->thin_size) {
                qs_error(img->error, "rebase repeat count implausible");
                return QS_ERR_FORMAT;
            }
            for (n = 0; n < count && st == QS_OK; n++) {
                st = qs_rebase_record(c, seg_idx, seg_off);
                seg_off += (uint32_t)skip + 4u;
            }
            break;
        }
        default:
            snprintf(img->error, sizeof img->error,
                     "unsupported rebase opcode 0x%02x", (unsigned)byte);
            return QS_ERR_FORMAT;
        }
        if (st == QS_ERR_FORMAT) {
            if (img->error[0] == '\0') {
                qs_error(img->error, "truncated ULEB128/SLEB128 in dyld info");
            }
            return st;
        }
        if (st != QS_OK) {
            return st;
        }
    }
    return QS_OK;
}

static int qs_cmp_stub(const void *a, const void *b) {
    const QsStubSymbol *x = (const QsStubSymbol *)a;
    const QsStubSymbol *y = (const QsStubSymbol *)b;
    return (x->addr > y->addr) - (x->addr < y->addr);
}

static int qs_cmp_pointer(const void *a, const void *b) {
    const QsSymbolPointer *x = (const QsSymbolPointer *)a;
    const QsSymbolPointer *y = (const QsSymbolPointer *)b;
    return (x->addr > y->addr) - (x->addr < y->addr);
}

static void qs_dyld_free(QsLoadedImage *img) {
    free(img->stubs);
    img->stubs = NULL;
    img->stub_count = 0u;
    free(img->symbol_pointers);
    img->symbol_pointers = NULL;
    img->pointer_count = 0u;
    free(img->binds);
    img->binds = NULL;
    img->bind_count = 0u;
    free(img->rebases);
    img->rebases = NULL;
    img->rebase_count = 0u;
    free(img->exports);
    img->exports = NULL;
    img->export_count = 0u;
    free(img->imports);
    img->imports = NULL;
    img->import_count = 0u;
    free(img->name_pool);
    img->name_pool = NULL;
    img->name_pool_size = 0u;
}

static int qs_parse_dyld_metadata(QsLoadedImage *img, const uint8_t *thin,
                                  uint32_t thin_size, const uint32_t symtab[4],
                                  int have_symtab, const uint32_t dysymtab[18],
                                  int have_dysymtab, const uint32_t dyld_info[10],
                                  int have_dyld_info) {
    QsDyldCtx c;
    int st = QS_OK;
    uint32_t i;

    memset(&c, 0, sizeof c);
    c.img = img;
    c.thin = thin;
    c.thin_size = thin_size;

    if (have_symtab) {
        uint32_t symoff = symtab[0], nsyms = symtab[1];
        uint32_t stroff = symtab[2], strsize = symtab[3];
        if ((uint64_t)symoff + (uint64_t)nsyms * QS_NLIST_SIZE <=
                (uint64_t)thin_size &&
            (uint64_t)stroff + (uint64_t)strsize <= (uint64_t)thin_size) {
            const uint8_t *strtab = thin + stroff;
            if (nsyms > 0u) {
                c.sym_names =
                    (uint32_t *)malloc((size_t)nsyms * sizeof(uint32_t));
                if (c.sym_names == NULL) {
                    qs_error(img->error, "out of memory storing symbol names");
                    return QS_ERR_NOMEM;
                }
                c.nsyms = nsyms;
                for (i = 0; i < nsyms; i++) {
                    c.sym_names[i] = QS_DYLD_NAME_NONE;
                }
            }
            for (i = 0; i < nsyms && st == QS_OK; i++) {
                const uint8_t *nl =
                    thin + symoff + (size_t)i * QS_NLIST_SIZE;
                uint32_t n_strx = qs_le32(nl);
                uint8_t n_type = nl[4];
                uint32_t n_value = qs_le32(nl + 8);
                const char *name = NULL;
                uint32_t name_len = 0u, name_off = QS_DYLD_NAME_NONE;
                if ((n_type & QS_N_STAB) != 0u) {
                    continue;
                }
                if (n_strx < strsize) {
                    uint32_t end = n_strx;
                    while (end < strsize && strtab[end] != 0u) {
                        end++;
                    }
                    name = (const char *)(strtab + n_strx);
                    name_len = end - n_strx;
                }
                if (name == NULL || name_len == 0u) {
                    continue;
                }
                st = qs_pool_add(&c.pool, name, name_len, &name_off);
                if (st != QS_OK) {
                    qs_error(img->error, "out of memory storing symbol names");
                    break;
                }
                c.sym_names[i] = name_off;
                if ((n_type & QS_N_TYPE) == QS_N_UNDF) {
                    if ((n_type & QS_N_EXT) != 0u) {
                        st = qs_add_import(&c, name_off);
                    }
                } else if ((n_type & QS_N_EXT) != 0u) {
                    st = qs_add_export(&c, name_off, n_value);
                }
            }
        }
    }
    if (st != QS_OK) {
        goto fail;
    }

    if (have_dysymtab) {
        uint32_t indirect_off = dysymtab[12];
        uint32_t n_indirect = dysymtab[13];
        if (indirect_off != 0u && n_indirect != 0u &&
            (uint64_t)indirect_off + (uint64_t)n_indirect * 4u <=
                (uint64_t)thin_size) {
            c.indirect = thin + indirect_off;
            c.n_indirect = n_indirect;
        }
    }

    for (i = 0; i < img->section_count && st == QS_OK; i++) {
        const QsSectionInfo *sec = &img->sections[i];
        uint32_t sec_type = sec->flags & QS_SECTION_TYPE_MASK;
        if (sec_type == QS_S_SYMBOL_STUBS) {
            uint32_t stub_size = sec->reserved2 != 0u ? sec->reserved2 : 16u;
            uint32_t count, k;
            if (stub_size == 0u || (sec->size % stub_size) != 0u) {
                continue;
            }
            count = sec->size / stub_size;
            for (k = 0; k < count && st == QS_OK; k++) {
                uint32_t name_off = qs_resolve_indirect(&c, sec->reserved1 + k);
                if (name_off == QS_DYLD_NAME_NONE) {
                    continue;
                }
                st = qs_grow((void **)&img->stubs, &c.stub_cap,
                             img->stub_count + 1u, sizeof(QsStubSymbol));
                if (st != QS_OK) {
                    qs_error(img->error, "out of memory storing stub symbols");
                    break;
                }
                img->stubs[img->stub_count].addr = sec->addr + k * stub_size;
                img->stubs[img->stub_count].name_off = name_off;
                img->stub_count++;
            }
        } else if (sec_type == QS_S_NON_LAZY_SYMBOL_POINTERS ||
                   sec_type == QS_S_LAZY_SYMBOL_POINTERS) {
            uint32_t count = sec->size / 4u, k;
            for (k = 0; k < count && st == QS_OK; k++) {
                uint32_t name_off = qs_resolve_indirect(&c, sec->reserved1 + k);
                if (name_off == QS_DYLD_NAME_NONE) {
                    continue;
                }
                st = qs_grow((void **)&img->symbol_pointers, &c.pointer_cap,
                             img->pointer_count + 1u, sizeof(QsSymbolPointer));
                if (st != QS_OK) {
                    qs_error(img->error,
                             "out of memory storing pointer symbols");
                    break;
                }
                img->symbol_pointers[img->pointer_count].addr =
                    sec->addr + k * 4u;
                img->symbol_pointers[img->pointer_count].name_off = name_off;
                img->pointer_count++;
            }
        }
    }
    if (st != QS_OK) {
        goto fail;
    }

    if (have_dyld_info) {
        uint32_t rebase_off = dyld_info[0], rebase_size = dyld_info[1];
        uint32_t bind_off = dyld_info[2], bind_size = dyld_info[3];
        uint32_t weak_off = dyld_info[4], weak_size = dyld_info[5];
        uint32_t lazy_off = dyld_info[6], lazy_size = dyld_info[7];

        if (bind_size != 0u) {
            if ((uint64_t)bind_off + (uint64_t)bind_size >
                (uint64_t)thin_size) {
                qs_error(img->error, "bind info stream out of bounds");
                st = QS_ERR_FORMAT;
                goto fail;
            }
            st = qs_decode_binds(&c, bind_off, bind_size, QS_BIND_KIND_BIND);
            if (st != QS_OK) {
                goto fail;
            }
        }
        if (lazy_size != 0u) {
            if ((uint64_t)lazy_off + (uint64_t)lazy_size >
                (uint64_t)thin_size) {
                qs_error(img->error, "lazy bind info stream out of bounds");
                st = QS_ERR_FORMAT;
                goto fail;
            }
            st = qs_decode_binds(&c, lazy_off, lazy_size, QS_BIND_KIND_LAZY);
            if (st != QS_OK) {
                goto fail;
            }
        }
        if (weak_size != 0u) {
            if ((uint64_t)weak_off + (uint64_t)weak_size >
                (uint64_t)thin_size) {
                qs_error(img->error, "weak bind info stream out of bounds");
                st = QS_ERR_FORMAT;
                goto fail;
            }
            st = qs_decode_binds(&c, weak_off, weak_size, QS_BIND_KIND_WEAK);
            if (st != QS_OK) {
                goto fail;
            }
        }
        if (rebase_size != 0u) {
            if ((uint64_t)rebase_off + (uint64_t)rebase_size >
                (uint64_t)thin_size) {
                qs_error(img->error, "rebase info stream out of bounds");
                st = QS_ERR_FORMAT;
                goto fail;
            }
            st = qs_decode_rebases(&c, rebase_off, rebase_size);
            if (st != QS_OK) {
                goto fail;
            }
        }
    }

    free(c.sym_names);
    img->name_pool = c.pool.data;
    img->name_pool_size = c.pool.size;
    if (img->stub_count > 1u) {
        qsort(img->stubs, img->stub_count, sizeof(QsStubSymbol), qs_cmp_stub);
    }
    if (img->pointer_count > 1u) {
        qsort(img->symbol_pointers, img->pointer_count,
              sizeof(QsSymbolPointer), qs_cmp_pointer);
    }
    return QS_OK;

fail:
    free(c.pool.data);
    free(c.sym_names);
    qs_dyld_free(img);
    return st;
}

/* ------------------------------------------------------------------ */
/* Process stack / M1 entry state                                      */
/* ------------------------------------------------------------------ */

static int qs_push_bytes(QsGuestMemory *mem, uint32_t *sp, uint32_t base,
                         const char *text) {
    uint32_t len = (uint32_t)strlen(text) + 1u;
    uint32_t next;
    int st;

    if (len > *sp) {
        snprintf(mem->error, sizeof mem->error,
                 "guest stack overflow while placing arguments");
        return QS_ERR_RANGE;
    }
    next = (*sp - len) & ~3u;
    if (next < base) {
        snprintf(mem->error, sizeof mem->error,
                 "guest stack overflow while placing arguments");
        return QS_ERR_RANGE;
    }
    st = qs_mem_write(mem, next, text, len);
    if (st != QS_OK) {
        return st;
    }
    *sp = next;
    return QS_OK;
}

static int qs_write_vector(QsGuestMemory *mem, uint32_t *sp, uint32_t base,
                           const uint32_t *values, uint32_t count,
                           uint32_t *out_va) {
    uint32_t total = 4u * (count + 1u);
    uint32_t va, i;
    int st;

    if (total > *sp) {
        snprintf(mem->error, sizeof mem->error,
                 "guest stack overflow while placing pointer table");
        return QS_ERR_RANGE;
    }
    va = (*sp - total) & ~7u;
    if (va < base) {
        snprintf(mem->error, sizeof mem->error,
                 "guest stack overflow while placing pointer table");
        return QS_ERR_RANGE;
    }
    for (i = 0; i < count; i++) {
        st = qs_mem_write32(mem, va + 4u * i, values[i]);
        if (st != QS_OK) {
            return st;
        }
    }
    st = qs_mem_write32(mem, va + 4u * count, 0u);
    if (st != QS_OK) {
        return st;
    }
    *sp = va;
    *out_va = va;
    return QS_OK;
}

int qs_setup_process(QsGuestMemory *mem, const QsLoadedImage *image,
                     int argc, const char *const *argv,
                     int envc, const char *const *envp,
                     QsProcessState *out) {
    uint32_t base, sp = QS_STACK_TOP;
    uint32_t *argv_vas = NULL;
    uint32_t *envp_vas = NULL;
    uint32_t envp_va = 0, argv_va = 0;
    int i, st;

    if (mem == NULL || mem->pages == NULL || image == NULL || out == NULL) {
        return QS_ERR_ARG;
    }
    if (argc < 0 || envc < 0) {
        return QS_ERR_ARG;
    }
    if ((argc > 0 && argv == NULL) || (envc > 0 && envp == NULL)) {
        return QS_ERR_ARG;
    }
    memset(out, 0, sizeof *out);
    base = QS_STACK_TOP - QS_STACK_SIZE;
    st = qs_mem_map(mem, base, QS_STACK_SIZE, NULL, 0u,
                    QS_PROT_READ | QS_PROT_WRITE, "__STACK");
    if (st != QS_OK) {
        return st;
    }
    if (argc > 0) {
        argv_vas = (uint32_t *)malloc((size_t)argc * sizeof(uint32_t));
        if (argv_vas == NULL) {
            qs_error(mem->error, "out of memory building argv");
            return QS_ERR_NOMEM;
        }
    }
    if (envc > 0) {
        envp_vas = (uint32_t *)malloc((size_t)envc * sizeof(uint32_t));
        if (envp_vas == NULL) {
            free(argv_vas);
            qs_error(mem->error, "out of memory building envp");
            return QS_ERR_NOMEM;
        }
    }
    for (i = 0; i < argc; i++) {
        if (argv[i] == NULL) {
            st = QS_ERR_ARG;
            goto fail;
        }
        st = qs_push_bytes(mem, &sp, base, argv[i]);
        if (st != QS_OK) {
            goto fail;
        }
        argv_vas[i] = sp;
    }
    for (i = 0; i < envc; i++) {
        if (envp[i] == NULL) {
            st = QS_ERR_ARG;
            goto fail;
        }
        st = qs_push_bytes(mem, &sp, base, envp[i]);
        if (st != QS_OK) {
            goto fail;
        }
        envp_vas[i] = sp;
    }
    st = qs_write_vector(mem, &sp, base, envp_vas, (uint32_t)envc, &envp_va);
    if (st != QS_OK) {
        goto fail;
    }
    st = qs_write_vector(mem, &sp, base, argv_vas, (uint32_t)argc, &argv_va);
    if (st != QS_OK) {
        goto fail;
    }
    free(argv_vas);
    free(envp_vas);
    sp &= ~7u;
    out->r0 = (uint32_t)argc;
    out->r1 = argv_va;
    out->r2 = envp_va;
    out->sp = sp;
    out->lr = 0u;
    out->entry_pc = image->entry_pc;
    out->entry_va = image->entry_va;
    out->argv_va = argv_va;
    out->envp_va = envp_va;
    return QS_OK;

fail:
    free(argv_vas);
    free(envp_vas);
    return st;
}

void qs_image_destroy(QsLoadedImage *img) {
    if (img == NULL) {
        return;
    }
    qs_dyld_free(img);
    memset(img, 0, sizeof *img);
}

const char *qs_dyld_string(const QsLoadedImage *img, uint32_t off) {
    if (img == NULL || img->name_pool == NULL || off == QS_DYLD_NAME_NONE ||
        off >= img->name_pool_size) {
        return NULL;
    }
    return img->name_pool + off;
}

const char *qs_find_stub_symbol(const QsLoadedImage *img, uint32_t addr) {
    uint32_t lo = 0, hi;
    if (img == NULL || img->stubs == NULL) {
        return NULL;
    }
    hi = img->stub_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (img->stubs[mid].addr == addr) {
            return qs_dyld_string(img, img->stubs[mid].name_off);
        }
        if (img->stubs[mid].addr < addr) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return NULL;
}

const char *qs_find_pointer_symbol(const QsLoadedImage *img, uint32_t addr) {
    uint32_t lo = 0, hi;
    if (img == NULL || img->symbol_pointers == NULL) {
        return NULL;
    }
    hi = img->pointer_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (img->symbol_pointers[mid].addr == addr) {
            return qs_dyld_string(img, img->symbol_pointers[mid].name_off);
        }
        if (img->symbol_pointers[mid].addr < addr) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return NULL;
}

int qs_find_stub_address(const QsLoadedImage *img, const char *symbol,
                         uint32_t *addr_out) {
    uint32_t i;
    if (img == NULL || symbol == NULL || addr_out == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0; i < img->stub_count; i++) {
        const char *name = qs_dyld_string(img, img->stubs[i].name_off);
        if (name != NULL && strcmp(name, symbol) == 0) {
            *addr_out = img->stubs[i].addr;
            return QS_OK;
        }
    }
    return QS_ERR_NOT_FOUND;
}

int qs_find_export_value(const QsLoadedImage *img, const char *symbol,
                         uint32_t *value_out) {
    uint32_t i;
    if (img == NULL || symbol == NULL || value_out == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0; i < img->export_count; i++) {
        const char *name = qs_dyld_string(img, img->exports[i].name_off);
        if (name != NULL && strcmp(name, symbol) == 0) {
            *value_out = img->exports[i].value & ~1u;
            return QS_OK;
        }
    }
    return QS_ERR_NOT_FOUND;
}

int qs_apply_bindings(QsGuestMemory *mem, const QsLoadedImage *img,
                      QsBindResolver resolve, void *user) {
    uint32_t i;
    if (mem == NULL || img == NULL || resolve == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0; i < img->bind_count; i++) {
        const QsBindRecord *bind = &img->binds[i];
        const char *symbol = qs_dyld_string(img, bind->name_off);
        uint32_t value = 0;
        uint64_t final_value;
        int st;
        if (bind->address == 0u || symbol == NULL || symbol[0] == '\0') {
            continue;
        }
        st = resolve(user, img, bind, symbol, &value);
        if (st != QS_OK) {
            return st;
        }
        final_value = (uint64_t)value + (uint64_t)bind->addend;
        st = qs_mem_write32(mem, bind->address, (uint32_t)final_value);
        if (st != QS_OK) {
            return st;
        }
    }
    return QS_OK;
}

int qs_apply_rebases(QsGuestMemory *mem, const QsLoadedImage *img,
                     int32_t slide) {
    uint32_t i;
    if (mem == NULL || img == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0; i < img->rebase_count; i++) {
        uint32_t addr = img->rebases[i];
        uint32_t value = 0;
        int st = qs_mem_read32(mem, addr, &value);
        if (st != QS_OK) {
            return st;
        }
        st = qs_mem_write32(mem, addr, (uint32_t)(value + (uint32_t)slide));
        if (st != QS_OK) {
            return st;
        }
    }
    return QS_OK;
}

int qs_initializer_entries(QsGuestMemory *mem, const QsLoadedImage *img,
                           uint32_t *out, uint32_t cap, uint32_t *count_out) {
    uint32_t i, count = 0;
    if (mem == NULL || img == NULL || count_out == NULL ||
        (out == NULL && cap != 0u)) {
        return QS_ERR_ARG;
    }
    for (i = 0; i < img->section_count; i++) {
        const QsSectionInfo *sec = &img->sections[i];
        uint32_t off, size;
        if (strcmp(sec->sectname, "__mod_init_func") != 0) {
            continue;
        }
        size = sec->size - (sec->size % 4u);
        for (off = 0; off < size; off += 4u) {
            uint32_t value = 0;
            int st = qs_mem_read32(mem, sec->addr + off, &value);
            if (st != QS_OK) {
                return st;
            }
            if (value == 0u) {
                continue;
            }
            if (count < cap) {
                out[count] = value;
            }
            count++;
        }
        break;
    }
    *count_out = count;
    return count > cap ? QS_ERR_TOO_MANY : QS_OK;
}

int qs_find_section(const QsLoadedImage *img, const char *sectname,
                    QsSectionInfo *out) {
    uint32_t i;
    if (img == NULL || sectname == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0; i < img->section_count; i++) {
        if (strcmp(img->sections[i].sectname, sectname) == 0) {
            if (out != NULL) {
                *out = img->sections[i];
            }
            return QS_OK;
        }
    }
    return QS_ERR_NOT_FOUND;
}
