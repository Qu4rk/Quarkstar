/* C tests for the guest loader, sparse address space and M1 process setup.
 * Synthetic fixtures only; no game data.
 */
#include "qs_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define FILE_SIZE 0x500u
#define OFF_SEG_PZ 28u
#define OFF_SEG_TXT 84u
#define OFF_SEC_TXT (OFF_SEG_TXT + 56u)
#define OFF_SEG_DAT 208u
#define OFF_CRYPT 264u
#define OFF_MAIN 284u
#define CODE_OFF 0x134u

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_le64(uint8_t *p, uint64_t v) {
    put_le32(p, (uint32_t)(v & 0xFFFFFFFFu));
    put_le32(p + 4, (uint32_t)(v >> 32));
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xFFu);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

static void put_name(uint8_t *p, size_t cap, const char *s) {
    size_t n = strlen(s);
    memset(p, 0, cap);
    if (n > cap) {
        n = cap;
    }
    memcpy(p, s, n);
}

static void put_section_res(uint8_t *p, const char *sect, const char *seg,
                            uint32_t addr, uint32_t size, uint32_t offset,
                            uint32_t flags, uint32_t res1, uint32_t res2) {
    put_name(p, 16u, sect);
    put_name(p + 16, 16u, seg);
    put_le32(p + 32, addr);
    put_le32(p + 36, size);
    put_le32(p + 40, offset);
    put_le32(p + 44, 2u); /* align */
    put_le32(p + 48, 0u); /* reloff */
    put_le32(p + 52, 0u); /* nreloc */
    put_le32(p + 56, flags);
    put_le32(p + 60, res1);
    put_le32(p + 64, res2);
}

static void put_section(uint8_t *p, const char *sect, const char *seg,
                        uint32_t addr, uint32_t size, uint32_t offset,
                        uint32_t flags) {
    put_section_res(p, sect, seg, addr, size, offset, flags, 0u, 0u);
}

static void put_segment(uint8_t *p, const char *name, uint32_t cmdsize,
                        uint32_t vmaddr, uint32_t vmsize, uint32_t fileoff,
                        uint32_t filesize, uint32_t initprot, uint32_t nsects) {
    put_le32(p, 0x1u);
    put_le32(p + 4, cmdsize);
    put_name(p + 8, 16u, name);
    put_le32(p + 24, vmaddr);
    put_le32(p + 28, vmsize);
    put_le32(p + 32, fileoff);
    put_le32(p + 36, filesize);
    put_le32(p + 40, 7u); /* maxprot */
    put_le32(p + 44, initprot);
    put_le32(p + 48, nsects);
    put_le32(p + 52, 0u);
}

/* Build a synthetic thin ARMv7 Mach-O:
 *   __PAGEZERO [0, 0x1000)        not mapped
 *   __TEXT     [0x1000, 0x3000)   file 0..0x400, RX, __text at 0x1134
 *   __DATA     [0x3000, 0x5000)   file 0x400..0x500, RW, BSS zero-fill
 *   LC_ENCRYPTION_INFO cryptid=0
 *   LC_MAIN entryoff=0x135 (Thumb bit set -> entry_va 0x1135, pc 0x1134)
 */
static uint32_t build_thin(uint8_t *buf) {
    uint32_t i;
    memset(buf, 0, FILE_SIZE);
    put_le32(buf + 0, 0xFEEDFACEu);
    put_le32(buf + 4, 12u); /* CPU_TYPE_ARM */
    put_le32(buf + 8, 9u);  /* CPU_SUBTYPE_ARMV7 */
    put_le32(buf + 12, 2u); /* MH_EXECUTE */
    put_le32(buf + 16, 5u); /* ncmds */
    put_le32(buf + 20, 280u);
    put_le32(buf + 24, 0u);

    put_segment(buf + OFF_SEG_PZ, "__PAGEZERO", 56u, 0u, 0x1000u, 0u, 0u, 0u, 0u);
    put_segment(buf + OFF_SEG_TXT, "__TEXT", 124u, 0x1000u, 0x2000u, 0u, 0x400u,
                5u, 1u);
    put_section(buf + OFF_SEC_TXT, "__text", "__TEXT", 0x1134u, 0x100u,
                CODE_OFF, 0x80000400u);
    put_segment(buf + OFF_SEG_DAT, "__DATA", 56u, 0x3000u, 0x2000u, 0x400u,
                0x100u, 3u, 0u);

    put_le32(buf + OFF_CRYPT, 0x21u);
    put_le32(buf + OFF_CRYPT + 4, 20u);
    put_le32(buf + OFF_CRYPT + 8, 0x1000u); /* cryptoff */
    put_le32(buf + OFF_CRYPT + 12, 0x100u); /* cryptsize */
    put_le32(buf + OFF_CRYPT + 16, 0u);     /* cryptid */

    put_le32(buf + OFF_MAIN, 0x80000028u);
    put_le32(buf + OFF_MAIN + 4, 24u);
    put_le64(buf + OFF_MAIN + 8, 0x135u); /* entryoff */
    put_le64(buf + OFF_MAIN + 16, 0u);    /* stacksize */

    put_le32(buf + CODE_OFF, 0x47704770u);
    for (i = 0; i < 0x100u; i++) {
        buf[0x400u + i] = (uint8_t)(i ^ 0x5Au);
    }
    return FILE_SIZE;
}

static void test_map_api(void) {
    QsGuestMemory mem;
    uint32_t v = 0;
    const uint8_t data[5] = {'h', 'e', 'l', 'l', 'o'};
    uint8_t got[5];
    uint8_t big[8];

    CHECK(qs_mem_init(NULL) == QS_ERR_ARG);
    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(mem.pages != NULL && mem.page_prot != NULL);

    CHECK(qs_mem_map(&mem, 0x20000u, 0x3000u, data, 5u,
                     QS_PROT_READ | QS_PROT_WRITE, "test") == QS_OK);
    CHECK(mem.region_count == 1u);
    CHECK(strcmp(mem.regions[0].name, "test") == 0);
    CHECK(qs_mem_read(&mem, 0x20000u, got, 5u) == QS_OK);
    CHECK(memcmp(got, "hello", 5u) == 0);
    CHECK(qs_mem_read32(&mem, 0x22000u, &v) == QS_OK && v == 0u);
    CHECK(qs_mem_write32(&mem, 0x22ffcu, 0x11223344u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x22ffcu, &v) == QS_OK && v == 0x11223344u);
    CHECK(qs_mem_read32(&mem, 0x23000u, &v) == QS_ERR_UNMAPPED);
    CHECK(qs_mem_read32(&mem, 0x0u, &v) == QS_ERR_UNMAPPED);

    /* Map read-only data and confirm write faults. */
    CHECK(qs_mem_map(&mem, 0x40000u, 0x1000u, data, 5u, QS_PROT_READ,
                     "ro") == QS_OK);
    CHECK(qs_mem_write8(&mem, 0x40000u, 1u) == QS_ERR_PERM);
    CHECK(qs_mem_read8(&mem, 0x40000u, &v) == QS_OK && v == (uint32_t)'h');

    /* Re-mapping a page ORs permissions. */
    CHECK(qs_mem_map(&mem, 0x20000u, 0x1000u, NULL, 0u, QS_PROT_READ,
                     "re") == QS_OK);
    CHECK(qs_mem_write8(&mem, 0x20000u, (uint32_t)'H') == QS_OK);

    /* Range and argument errors. */
    CHECK(qs_mem_map(&mem, 0x50000u, 4u, data, 6u,
                     QS_PROT_READ, "bad") == QS_ERR_RANGE);
    CHECK(qs_mem_map(&mem, 0xFFFFF000u, 0x2000u, NULL, 0u,
                     QS_PROT_READ, "wrap") == QS_ERR_RANGE);
    CHECK(qs_mem_map(&mem, 0x50000u, 0x1000u, NULL, 0u, 4u /* exec */,
                     NULL) == QS_OK);
    CHECK(qs_mem_write32(&mem, 0xFFFFFFFEu, 0u) == QS_ERR_RANGE);
    CHECK(qs_mem_map(&mem, 0xFFFFFF00u, 0x100u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "top") == QS_OK);
    CHECK(qs_mem_write32(&mem, 0xFFFFFFFCu, 0xAABBCCDDu) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0xFFFFFFFCu, &v) == QS_OK && v == 0xAABBCCDDu);
    CHECK(qs_mem_read(NULL, 0u, got, 1u) == QS_ERR_ARG);
    CHECK(qs_mem_read(&mem, 0x20000u, NULL, 1u) == QS_ERR_ARG);
    CHECK(qs_mem_read(&mem, 0x20000u, NULL, 0u) == QS_OK);
    CHECK(qs_mem_read16(&mem, 0x20000u, NULL) == QS_ERR_ARG);

    /* Cross-page read that spans the end of the mapped region. */
    memset(big, 0, sizeof big);
    CHECK(qs_mem_read(&mem, 0x20005u, big, 8u) == QS_OK);
    CHECK(big[0] == 0u && big[1] == 0u);

    qs_mem_destroy(&mem);
    CHECK(mem.pages == NULL && mem.page_prot == NULL);
    qs_mem_destroy(NULL);
}

static void test_load_thin(void) {
    static uint8_t buf[FILE_SIZE];
    QsGuestMemory mem;
    QsLoadedImage img;
    QsProcessState ps;
    uint32_t v = 0;
    const uint8_t data_bytes[5] = {'t', 'e', 's', 't', '!'};
    uint8_t str[32];
    const char *argv[2] = {"gangstar4", "arg1"};
    const char *envp[1] = {"X=1"};

    build_thin(buf);
    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_load_macho(&mem, buf, FILE_SIZE, &img) == QS_OK);
    CHECK(img.memory == &mem);
    CHECK(img.entry_va == 0x1135u);
    CHECK(img.entry_pc == 0x1134u);
    CHECK(img.thumb == 1);
    CHECK(img.has_text == 1);
    CHECK(img.text_va == 0x1134u);
    CHECK(img.text_size == 0x100u);
    CHECK(img.segment_count == 3u);
    CHECK(strcmp(img.segments[0].name, "__PAGEZERO") == 0);
    CHECK(strcmp(img.segments[1].name, "__TEXT") == 0);
    CHECK(strcmp(img.segments[2].name, "__DATA") == 0);
    CHECK(mem.region_count == 2u);
    CHECK(strcmp(mem.regions[0].name, "__TEXT") == 0);
    CHECK(mem.regions[0].vmaddr == 0x1000u && mem.regions[0].prot == 5u);
    CHECK(strcmp(mem.regions[1].name, "__DATA") == 0);

    /* Segment data landed at the right guest VAs; BSS reads as zero. */
    CHECK(qs_mem_read32(&mem, 0x1000u, &v) == QS_OK && v == 0xFEEDFACEu);
    CHECK(qs_mem_read32(&mem, 0x1134u, &v) == QS_OK && v == 0x47704770u);
    CHECK(qs_mem_read32(&mem, 0x3000u, &v) == QS_OK && v == 0x59585B5Au);
    {
        uint32_t i;
        int ok = 1;
        for (i = 0; i < 0x100u; i++) {
            uint32_t b = 0;
            if (qs_mem_read8(&mem, 0x3000u + i, &b) != QS_OK ||
                b != (uint32_t)(i ^ 0x5Au)) {
                ok = 0;
                break;
            }
        }
        CHECK(ok == 1);
    }
    CHECK(qs_mem_read32(&mem, 0x3400u, &v) == QS_OK && v == 0u);
    CHECK(qs_mem_read32(&mem, 0x4FFCu, &v) == QS_OK && v == 0u);

    /* Permissions: __TEXT is RX, __DATA is RW, __PAGEZERO is unmapped. */
    CHECK(qs_mem_write8(&mem, 0x1000u, 0u) == QS_ERR_PERM);
    CHECK(qs_mem_write32(&mem, 0x3400u, 0x12345678u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x3400u, &v) == QS_OK && v == 0x12345678u);
    CHECK(qs_mem_read32(&mem, 0x10u, &v) == QS_ERR_UNMAPPED);
    CHECK(img.error[0] == '\0');

    /* M1 process stack: argc/argv/envp. */
    CHECK(qs_setup_process(&mem, &img, 2, argv, 1, envp, &ps) == QS_OK);
    CHECK(ps.r0 == 2u);
    CHECK(ps.lr == 0u);
    CHECK(ps.entry_pc == 0x1134u);
    CHECK(ps.entry_va == 0x1135u);
    CHECK((ps.sp & 7u) == 0u);
    CHECK((ps.r1 & 7u) == 0u);
    CHECK((ps.r2 & 7u) == 0u);
    CHECK(ps.sp >= 0x6ff00000u && ps.sp < 0x70000000u);
    CHECK(ps.sp <= ps.r1 && ps.r1 < ps.r2);
    CHECK(mem.region_count == 3u);
    CHECK(strcmp(mem.regions[2].name, "__STACK") == 0);
    CHECK(qs_mem_read32(&mem, 0x6feffffCu, &v) == QS_ERR_UNMAPPED);

    CHECK(qs_mem_read32(&mem, ps.r1 + 0u, &v) == QS_OK);
    CHECK(v > ps.r2);
    CHECK(qs_mem_read(&mem, v, str, 10u) == QS_OK);
    CHECK(memcmp(str, "gangstar4", 10u) == 0);
    CHECK(qs_mem_read32(&mem, ps.r1 + 4u, &v) == QS_OK && v > ps.r2);
    CHECK(qs_mem_read(&mem, v, str, 5u) == QS_OK);
    CHECK(memcmp(str, "arg1", 5u) == 0);
    CHECK(qs_mem_read32(&mem, ps.r1 + 8u, &v) == QS_OK && v == 0u);
    CHECK(qs_mem_read32(&mem, ps.r2 + 0u, &v) == QS_OK && v > ps.r2);
    CHECK(qs_mem_read(&mem, v, str, 4u) == QS_OK);
    CHECK(memcmp(str, "X=1", 4u) == 0);
    CHECK(qs_mem_read32(&mem, ps.r2 + 4u, &v) == QS_OK && v == 0u);

    /* Zero-argument form still writes empty NULL-terminated tables. */
    {
        QsProcessState ps0;
        CHECK(qs_setup_process(&mem, &img, 0, NULL, 0, NULL, &ps0) == QS_OK);
        CHECK(ps0.r0 == 0u);
        CHECK((ps0.sp & 7u) == 0u);
        CHECK(qs_mem_read32(&mem, ps0.r1, &v) == QS_OK && v == 0u);
        CHECK(qs_mem_read32(&mem, ps0.r2, &v) == QS_OK && v == 0u);
        /* Image fields for an unloaded/null image are rejected. */
        CHECK(qs_setup_process(&mem, NULL, 0, NULL, 0, NULL, &ps0) == QS_ERR_ARG);
        CHECK(qs_setup_process(&mem, &img, -1, NULL, 0, NULL, &ps0) == QS_ERR_ARG);
        CHECK(qs_setup_process(&mem, &img, 1, NULL, 0, NULL, &ps0) == QS_ERR_ARG);
    }

    /* Oversized argument overflows the 1 MiB stack. */
    {
        char *huge = (char *)malloc(1100000u);
        const char *big_argv[1];
        QsProcessState psx;
        if (huge != NULL) {
            memset(huge, 'a', 1100000u);
            huge[1099999] = '\0';
            big_argv[0] = huge;
            CHECK(qs_setup_process(&mem, &img, 1, big_argv, 0, NULL, &psx) ==
                  QS_ERR_RANGE);
            CHECK(strstr(mem.error, "stack overflow") != NULL);
            free(huge);
        }
    }

    (void)data_bytes;
    qs_image_destroy(&img);
    qs_mem_destroy(&mem);
}

static void expect_reject(uint8_t *buf, int want, const char *needle) {
    QsGuestMemory mem;
    QsLoadedImage img;
    int st;
    if (qs_mem_init(&mem) != QS_OK) {
        CHECK(0);
        return;
    }
    st = qs_load_macho(&mem, buf, FILE_SIZE, &img);
    CHECK(st == want);
    if (st == want && needle != NULL) {
        CHECK(strstr(img.error, needle) != NULL);
    }
    qs_mem_destroy(&mem);
}

static void test_rejects(void) {
    static uint8_t buf[FILE_SIZE];
    QsGuestMemory mem;
    QsLoadedImage img;

    build_thin(buf);
    put_le32(buf + OFF_CRYPT + 16, 1u);
    expect_reject(buf, QS_ERR_ENCRYPTED, "encrypted executable cryptid=1");

    build_thin(buf);
    put_le32(buf + OFF_CRYPT, 0x7Fu); /* unknown command replaces crypt info */
    expect_reject(buf, QS_ERR_FORMAT, "missing LC_ENCRYPTION_INFO");

    build_thin(buf);
    put_le32(buf + 4, 7u); /* CPU_TYPE_X86 */
    expect_reject(buf, QS_ERR_UNSUPPORTED, "unsupported slice");

    build_thin(buf);
    put_le32(buf + 0, 0x01020304u);
    expect_reject(buf, QS_ERR_UNSUPPORTED, "unsupported Mach-O magic");

    build_thin(buf);
    put_le64(buf + OFF_MAIN + 8, 0x2000u); /* entry VA 0x3000 outside __TEXT */
    expect_reject(buf, QS_ERR_FORMAT, "outside executable segment");

    build_thin(buf);
    put_le32(buf + OFF_MAIN + 4, 4u); /* cmdsize < 8 */
    expect_reject(buf, QS_ERR_FORMAT, "bad load command size");

    build_thin(buf);
    put_le32(buf + OFF_SEG_DAT + 36, 0x200u); /* file range out of bounds */
    expect_reject(buf, QS_ERR_FORMAT, "out of bounds");

    build_thin(buf);
    put_name(buf + OFF_SEG_TXT + 8, 16u, "__TEXTX");
    expect_reject(buf, QS_ERR_FORMAT, "missing __TEXT segment");

    build_thin(buf);
    {
        uint32_t v = 0;
        /* LC_MAIN replaced -> missing entry point. */
        put_le32(buf + OFF_MAIN, 0x7Fu);
        CHECK(qs_mem_init(&mem) == QS_OK);
        CHECK(qs_load_macho(&mem, buf, FILE_SIZE, &img) == QS_ERR_FORMAT);
        CHECK(strstr(img.error, "missing LC_MAIN entry point") != NULL);
        CHECK(qs_mem_read32(&mem, 0x1134u, &v) == QS_OK);
        qs_mem_destroy(&mem);
    }

    build_thin(buf);
    {
        uint32_t v = 0;
        CHECK(qs_mem_init(&mem) == QS_OK);
        CHECK(qs_load_macho(&mem, buf, 20u, &img) == QS_ERR_FORMAT);
        CHECK(strstr(img.error, "too small") != NULL);
        CHECK(qs_mem_read32(&mem, 0x1134u, &v) == QS_ERR_UNMAPPED);
        qs_mem_destroy(&mem);
    }

    /* Argument checks. */
    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_load_macho(&mem, NULL, FILE_SIZE, &img) == QS_ERR_ARG);
    CHECK(qs_load_macho(&mem, buf, FILE_SIZE, NULL) == QS_ERR_ARG);
    CHECK(qs_load_macho(NULL, buf, FILE_SIZE, &img) == QS_ERR_ARG);
    qs_mem_destroy(&mem);
}

static void test_fat(void) {
    static uint8_t fat[0x1000u + FILE_SIZE];
    QsGuestMemory mem;
    QsLoadedImage img;

    memset(fat, 0, sizeof fat);
    build_thin(fat + 0x1000u);
    put_be32(fat + 0, 0xCAFEBABEu);
    put_be32(fat + 4, 2u);
    /* Slice 0: x86_64 (ignored). */
    put_be32(fat + 8, 0x01000007u);
    put_be32(fat + 12, 3u);
    put_be32(fat + 16, 0x1000u);
    put_be32(fat + 20, FILE_SIZE);
    put_be32(fat + 24, 12u);
    /* Slice 1: ARMv7. */
    put_be32(fat + 28, 12u);
    put_be32(fat + 32, 9u);
    put_be32(fat + 36, 0x1000u);
    put_be32(fat + 40, FILE_SIZE);
    put_be32(fat + 44, 12u);

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_load_macho(&mem, fat, (uint32_t)sizeof fat, &img) == QS_OK);
    CHECK(img.entry_va == 0x1135u && img.entry_pc == 0x1134u);
    CHECK(img.thumb == 1 && img.has_text == 1);
    CHECK(img.stub_count == 0u && img.bind_count == 0u &&
          img.rebase_count == 0u && img.export_count == 0u &&
          img.import_count == 0u && img.pointer_count == 0u);
    CHECK(img.section_count == 1u);
    CHECK(strcmp(img.sections[0].sectname, "__text") == 0);
    CHECK(img.sections[0].addr == 0x1134u && img.sections[0].size == 0x100u);
    CHECK(strcmp(img.sections[0].segname, "__TEXT") == 0);
    CHECK(qs_find_stub_symbol(&img, 0x1134u) == NULL);
    qs_image_destroy(&img);
    qs_mem_destroy(&mem);

    /* No ARMv7 slice. */
    put_be32(fat + 4, 1u);
    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_load_macho(&mem, fat, (uint32_t)sizeof fat, &img) ==
          QS_ERR_NO_SLICE);
    CHECK(strstr(img.error, "no thin ARMv7 slice") != NULL);
    qs_mem_destroy(&mem);

    /* Slice extends past the file. */
    put_be32(fat + 4, 2u);
    put_be32(fat + 40, 0x5000u);
    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_load_macho(&mem, fat, (uint32_t)sizeof fat, &img) == QS_ERR_FORMAT);
    CHECK(strstr(img.error, "past file end") != NULL);
    qs_mem_destroy(&mem);

    /* Implausible slice count. */
    put_be32(fat + 4, 33u);
    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_load_macho(&mem, fat, (uint32_t)sizeof fat, &img) == QS_ERR_FORMAT);
    qs_mem_destroy(&mem);
}

/* Synthetic thin ARMv7 Mach-O with dyld symbol/stub/bind/rebase metadata.
 *   __PAGEZERO             [0, 0x1000)
 *   __TEXT                 [0x1000, 0x3000) file 0..0x400 RX
 *     __text               0x1134 size 0x100
 *     __symbol_stub4       0x1200 size 0x20 (4 stubs of 8 bytes, reserved1=0)
 *   __DATA                 [0x3000, 0x4000) file 0x400..0x500 RW
 *     __la_symbol_ptr      0x3000 size 0x10 (4 pointers, reserved1=2)
 *   LC_SYMTAB              symoff 0x500 nsyms 6 stroff 0x548 strsize 0x60
 *   LC_DYSYMTAB            indirectsymoff 0x5A8 nindirectsyms 8
 *   LC_DYLD_INFO_ONLY      bind/lazy/weak/rebase streams at 0x600/0x640/0x690/0x6C0
 */
#define DYLD_FILE_SIZE 0x900u
#define D_OFF_SEG_PZ 28u
#define D_OFF_SEG_TXT 84u
#define D_OFF_SEC_TXT 140u
#define D_OFF_SEC_STUB 208u
#define D_OFF_SEG_DAT 276u
#define D_OFF_SEC_LPTR 332u
#define D_OFF_CRYPT 400u
#define D_OFF_MAIN 420u
#define D_OFF_SYMTAB 444u
#define D_OFF_DYSYMTAB 468u
#define D_OFF_DYLD_INFO 548u

static void put_nlist(uint8_t *p, uint32_t strx, uint8_t type, uint8_t sect,
                      uint32_t value) {
    put_le32(p + 0, strx);
    p[4] = type;
    p[5] = sect;
    p[6] = 0u;
    p[7] = 0u;
    put_le32(p + 8, value);
}

static uint32_t build_dyld(uint8_t *buf) {
    static const uint8_t bind_stream[] = {
        0x11, 0x51, 0x71, 0x80, 0x02, 0x40, '_', 'e', 'x', 't', '_', 'a', 0x00,
        0x90, 0xB1, 0x41, '_', 'e', 'x', 't', '_', 'b', 0x00, 0x60, 0x7E, 0x3F,
        0xA0, 0x08, 0xC0, 0x02, 0x04, 0x00
    };
    static const uint8_t lazy_stream[] = {
        0x11, 0x71, 0x20, 0x40, '_', 'l', 'a', 'z', 'y', '_', 's', 'y', 'm', 0x00,
        0x90, 0x00, 0x12, 0x40, '_', 'l', 'a', 'z', 'y', '_', 'b', 0x00, 0x90,
        0x00
    };
    static const uint8_t weak_stream[] = {
        0x3E, 0x40, '_', 'w', 'e', 'a', 'k', '_', 's', 'y', 'm', 0x00, 0x71, 0x10,
        0x90, 0x00
    };
    static const uint8_t rebase_stream[] = {
        0x22, 0x80, 0x04, 0x11, 0x51, 0x41, 0x52, 0x60, 0x02, 0x70, 0x08, 0x30,
        0x04, 0x80, 0x02, 0x04, 0x00
    };
    static const uint32_t indirect[8] = {3u, 4u, 0u, 1u, 4u, 0u, 0x80000000u, 1u};
    uint32_t di[10] = {0x6C0u, 17u, 0x600u, 32u, 0x690u, 16u, 0x640u, 28u, 0u, 0u};
    uint32_t i;

    memset(buf, 0, DYLD_FILE_SIZE);
    put_le32(buf + 0, 0xFEEDFACEu);
    put_le32(buf + 4, 12u);
    put_le32(buf + 8, 9u);
    put_le32(buf + 12, 2u);
    put_le32(buf + 16, 8u); /* ncmds */
    put_le32(buf + 20, D_OFF_DYLD_INFO + 48u - 28u);
    put_le32(buf + 24, 0u);

    put_segment(buf + D_OFF_SEG_PZ, "__PAGEZERO", 56u, 0u, 0x1000u, 0u, 0u,
                0u, 0u);
    put_segment(buf + D_OFF_SEG_TXT, "__TEXT", 192u, 0x1000u, 0x2000u, 0u,
                0x400u, 5u, 2u);
    put_section(buf + D_OFF_SEC_TXT, "__text", "__TEXT", 0x1134u, 0x100u,
                CODE_OFF, 0x80000400u);
    put_section_res(buf + D_OFF_SEC_STUB, "__symbol_stub4", "__TEXT",
                    0x1200u, 0x20u, 0x200u, 0x8u, 0u, 8u);
    put_segment(buf + D_OFF_SEG_DAT, "__DATA", 124u, 0x3000u, 0x1000u, 0x400u,
                0x100u, 3u, 1u);
    put_section_res(buf + D_OFF_SEC_LPTR, "__la_symbol_ptr", "__DATA",
                    0x3000u, 0x10u, 0x400u, 0x7u, 2u, 0u);

    put_le32(buf + D_OFF_CRYPT, 0x21u);
    put_le32(buf + D_OFF_CRYPT + 4, 20u);
    put_le32(buf + D_OFF_CRYPT + 8, 0x1000u);
    put_le32(buf + D_OFF_CRYPT + 12, 0x100u);
    put_le32(buf + D_OFF_CRYPT + 16, 0u);

    put_le32(buf + D_OFF_MAIN, 0x80000028u);
    put_le32(buf + D_OFF_MAIN + 4, 24u);
    put_le64(buf + D_OFF_MAIN + 8, 0x135u);
    put_le64(buf + D_OFF_MAIN + 16, 0u);

    put_le32(buf + D_OFF_SYMTAB, 0x2u);
    put_le32(buf + D_OFF_SYMTAB + 4, 24u);
    put_le32(buf + D_OFF_SYMTAB + 8, 0x500u);  /* symoff */
    put_le32(buf + D_OFF_SYMTAB + 12, 6u);     /* nsyms */
    put_le32(buf + D_OFF_SYMTAB + 16, 0x548u); /* stroff */
    put_le32(buf + D_OFF_SYMTAB + 20, 0x60u);  /* strsize */

    put_le32(buf + D_OFF_DYSYMTAB, 0xBu);
    put_le32(buf + D_OFF_DYSYMTAB + 4, 80u);
    put_le32(buf + D_OFF_DYSYMTAB + 8 + 12u * 4u, 0x5A8u);
    put_le32(buf + D_OFF_DYSYMTAB + 8 + 13u * 4u, 8u);

    put_le32(buf + D_OFF_DYLD_INFO, 0x80000022u);
    put_le32(buf + D_OFF_DYLD_INFO + 4, 48u);
    for (i = 0; i < 10u; i++) {
        put_le32(buf + D_OFF_DYLD_INFO + 8u + 4u * i, di[i]);
    }

    /* nlist symbols. */
    put_nlist(buf + 0x500u + 0u, 1u, 0x01u, 0u, 0u);   /* _ext_a undef */
    put_nlist(buf + 0x500u + 12u, 8u, 0x01u, 0u, 0u);  /* _ext_b undef */
    put_nlist(buf + 0x500u + 24u, 15u, 0x0Fu, 1u, 0x1134u); /* _my_export */
    put_nlist(buf + 0x500u + 36u, 26u, 0x01u, 0u, 0u); /* _stub_sym undef */
    put_nlist(buf + 0x500u + 48u, 36u, 0x01u, 0u, 0u); /* _ptr_sym undef */
    put_nlist(buf + 0x500u + 60u, 45u, 0x0Eu, 1u, 0x1200u); /* _local */

    /* String table. */
    memcpy(buf + 0x548u + 1u, "_ext_a", 6u);
    memcpy(buf + 0x548u + 8u, "_ext_b", 6u);
    memcpy(buf + 0x548u + 15u, "_my_export", 10u);
    memcpy(buf + 0x548u + 26u, "_stub_sym", 9u);
    memcpy(buf + 0x548u + 36u, "_ptr_sym", 8u);
    memcpy(buf + 0x548u + 45u, "_local_sym", 10u);

    for (i = 0; i < 8u; i++) {
        put_le32(buf + 0x5A8u + 4u * i, indirect[i]);
    }
    memcpy(buf + 0x600u, bind_stream, sizeof bind_stream);
    memcpy(buf + 0x640u, lazy_stream, sizeof lazy_stream);
    memcpy(buf + 0x690u, weak_stream, sizeof weak_stream);
    memcpy(buf + 0x6C0u, rebase_stream, sizeof rebase_stream);
    return DYLD_FILE_SIZE;
}

static void test_dyld_metadata(void) {
    static uint8_t buf[DYLD_FILE_SIZE];
    QsGuestMemory mem;
    QsLoadedImage img;
    uint32_t i;
    static const uint32_t want_rebases[8] = {0x3200u, 0x3208u, 0x320Cu, 0x3210u,
                                             0x3214u, 0x3218u, 0x3228u, 0x3230u};
    static const uint32_t want_bind_addr[8] = {0x1100u, 0x1104u, 0x110Cu,
                                               0x1118u, 0x1120u, 0x1020u,
                                               0x1024u, 0x1010u};
    static const char *const want_bind_name[8] = {
        "_ext_a", "_ext_a", "_ext_b", "_ext_b", "_ext_b",
        "_lazy_sym", "_lazy_b", "_weak_sym"};
    static const uint8_t want_bind_kind[8] = {
        QS_BIND_KIND_BIND, QS_BIND_KIND_BIND, QS_BIND_KIND_BIND,
        QS_BIND_KIND_BIND, QS_BIND_KIND_BIND, QS_BIND_KIND_LAZY,
        QS_BIND_KIND_LAZY, QS_BIND_KIND_WEAK};
    static const char *const want_imports[4] = {"_ext_a", "_ext_b",
                                                 "_stub_sym", "_ptr_sym"};

    build_dyld(buf);
    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_load_macho(&mem, buf, DYLD_FILE_SIZE, &img) == QS_OK);
    CHECK(img.entry_va == 0x1135u && img.entry_pc == 0x1134u);
    CHECK(img.segment_count == 3u);
    CHECK(img.section_count == 3u);
    CHECK(strcmp(img.sections[0].sectname, "__text") == 0);
    CHECK(strcmp(img.sections[1].sectname, "__symbol_stub4") == 0);
    CHECK(img.sections[1].reserved2 == 8u && img.sections[1].addr == 0x1200u);
    CHECK(strcmp(img.sections[2].sectname, "__la_symbol_ptr") == 0);
    CHECK(img.sections[2].reserved1 == 2u && img.sections[2].addr == 0x3000u);

    /* Stubs and pointer slots. */
    CHECK(img.stub_count == 4u);
    CHECK(img.pointer_count == 4u);
    CHECK(img.stubs[0].addr == 0x1200u &&
          strcmp(qs_find_stub_symbol(&img, 0x1200u), "_stub_sym") == 0);
    CHECK(strcmp(qs_find_stub_symbol(&img, 0x1208u), "_ptr_sym") == 0);
    CHECK(strcmp(qs_find_stub_symbol(&img, 0x1210u), "_ext_a") == 0);
    CHECK(strcmp(qs_find_stub_symbol(&img, 0x1218u), "_ext_b") == 0);
    CHECK(qs_find_stub_symbol(&img, 0x1204u) == NULL);
    CHECK(strcmp(qs_find_pointer_symbol(&img, 0x3000u), "_ext_a") == 0);
    CHECK(strcmp(qs_find_pointer_symbol(&img, 0x3004u), "_ext_b") == 0);
    CHECK(strcmp(qs_find_pointer_symbol(&img, 0x3008u), "_ptr_sym") == 0);
    CHECK(strcmp(qs_find_pointer_symbol(&img, 0x300Cu), "_ext_a") == 0);
    CHECK(qs_find_pointer_symbol(&img, 0x3010u) == NULL);

    /* Bind records in stream order: bind, lazy, weak. */
    CHECK(img.bind_count == 8u);
    for (i = 0; i < 8u; i++) {
        CHECK(img.binds[i].address == want_bind_addr[i]);
        CHECK(strcmp(qs_dyld_string(&img, img.binds[i].name_off),
                     want_bind_name[i]) == 0);
        CHECK(img.binds[i].kind == want_bind_kind[i]);
    }
    CHECK(img.binds[0].flags == 0u && img.binds[0].dylib_ordinal == 1 &&
          img.binds[0].type == 1u && img.binds[0].addend == 0);
    CHECK(img.binds[2].flags == 1u && img.binds[2].dylib_ordinal == -1 &&
          img.binds[2].type == 1u && img.binds[2].addend == -2);
    CHECK(img.binds[3].addend == -2 && img.binds[4].addend == -2);
    CHECK(img.binds[5].dylib_ordinal == 1);
    CHECK(img.binds[6].dylib_ordinal == 2);
    CHECK(img.binds[7].dylib_ordinal == -2);

    /* Rebase addresses. */
    CHECK(img.rebase_count == 8u);
    for (i = 0; i < 8u; i++) {
        CHECK(img.rebases[i] == want_rebases[i]);
    }

    /* Exports (defined external only) and imports. */
    CHECK(img.export_count == 1u);
    CHECK(strcmp(qs_dyld_string(&img, img.exports[0].name_off),
                 "_my_export") == 0);
    CHECK(img.exports[0].value == 0x1134u);
    CHECK(img.import_count == 4u);
    for (i = 0; i < 4u; i++) {
        CHECK(strcmp(qs_dyld_string(&img, img.imports[i].name_off),
                     want_imports[i]) == 0);
    }
    CHECK(qs_dyld_string(&img, QS_DYLD_NAME_NONE) == NULL);
    CHECK(qs_dyld_string(&img, img.name_pool_size) == NULL);
    CHECK(qs_dyld_string(NULL, 0u) == NULL);
    CHECK(qs_find_stub_symbol(NULL, 0x1200u) == NULL);
    CHECK(qs_find_pointer_symbol(NULL, 0x3000u) == NULL);

    qs_image_destroy(&img);
    CHECK(img.stub_count == 0u && img.bind_count == 0u &&
          img.rebase_count == 0u && img.export_count == 0u &&
          img.import_count == 0u && img.pointer_count == 0u &&
          img.stubs == NULL && img.binds == NULL && img.rebases == NULL &&
          img.exports == NULL && img.imports == NULL &&
          img.symbol_pointers == NULL && img.name_pool == NULL);
    qs_image_destroy(&img);
    qs_image_destroy(NULL);
    qs_mem_destroy(&mem);
}

static void expect_dyld_reject(uint8_t *buf, const char *needle) {
    QsGuestMemory mem;
    QsLoadedImage img;
    int st;
    if (qs_mem_init(&mem) != QS_OK) {
        CHECK(0);
        return;
    }
    st = qs_load_macho(&mem, buf, DYLD_FILE_SIZE, &img);
    CHECK(st == QS_ERR_FORMAT);
    if (st == QS_ERR_FORMAT && needle != NULL) {
        CHECK(strstr(img.error, needle) != NULL);
    }
    qs_image_destroy(&img);
    qs_mem_destroy(&mem);
}

static void test_dyld_rejects(void) {
    static uint8_t buf[DYLD_FILE_SIZE];
#define DI_FIELD(n) (D_OFF_DYLD_INFO + 8u + 4u * (n))

    /* Bind stream extends past the file. */
    build_dyld(buf);
    put_le32(buf + DI_FIELD(2u), 0x8F0u);
    put_le32(buf + DI_FIELD(3u), 0x40u);
    expect_dyld_reject(buf, "bind info stream out of bounds");

    /* Lazy stream extends past the file. */
    build_dyld(buf);
    put_le32(buf + DI_FIELD(6u), 0x8F0u);
    put_le32(buf + DI_FIELD(7u), 0x40u);
    expect_dyld_reject(buf, "lazy bind info stream out of bounds");

    /* Weak stream extends past the file. */
    build_dyld(buf);
    put_le32(buf + DI_FIELD(4u), 0x8F0u);
    put_le32(buf + DI_FIELD(5u), 0x40u);
    expect_dyld_reject(buf, "weak bind info stream out of bounds");

    /* Rebase stream extends past the file. */
    build_dyld(buf);
    put_le32(buf + DI_FIELD(0u), 0x8F0u);
    put_le32(buf + DI_FIELD(1u), 0x40u);
    expect_dyld_reject(buf, "rebase info stream out of bounds");

    /* Unsupported bind opcode. */
    build_dyld(buf);
    buf[0x600u] = 0xE0u;
    put_le32(buf + DI_FIELD(3u), 1u);
    expect_dyld_reject(buf, "unsupported bind opcode 0xe0");

    /* Unterminated bind symbol. */
    build_dyld(buf);
    buf[0x600u] = 0x40u;
    buf[0x601u] = 'A';
    put_le32(buf + DI_FIELD(3u), 2u);
    expect_dyld_reject(buf, "unterminated bind symbol");

    /* Truncated ULEB128 in bind stream. */
    build_dyld(buf);
    buf[0x600u] = 0x11u;
    buf[0x601u] = 0x71u;
    buf[0x602u] = 0x80u;
    put_le32(buf + DI_FIELD(3u), 3u);
    expect_dyld_reject(buf, "truncated ULEB128/SLEB128 in dyld info");

    /* Bind without a valid segment. */
    build_dyld(buf);
    {
        static const uint8_t s[] = {0x11, 0x40, 'A', 0x00, 0x7F, 0x00, 0x90};
        memcpy(buf + 0x600u, s, sizeof s);
        put_le32(buf + DI_FIELD(3u), (uint32_t)sizeof s);
    }
    expect_dyld_reject(buf, "bind without valid segment");

    /* Bind without a symbol. */
    build_dyld(buf);
    {
        static const uint8_t s[] = {0x11, 0x71, 0x00, 0x90};
        memcpy(buf + 0x600u, s, sizeof s);
        put_le32(buf + DI_FIELD(3u), (uint32_t)sizeof s);
    }
    expect_dyld_reject(buf, "bind without symbol");

    /* Unsupported rebase opcode. */
    build_dyld(buf);
    buf[0x6C0u] = 0xE0u;
    put_le32(buf + DI_FIELD(1u), 1u);
    expect_dyld_reject(buf, "unsupported rebase opcode 0xe0");

    /* Rebase without a valid segment. */
    build_dyld(buf);
    buf[0x6C0u] = 0x51u;
    put_le32(buf + DI_FIELD(1u), 1u);
    expect_dyld_reject(buf, "rebase without valid segment");

#undef DI_FIELD
}

static int test_bind_resolver(void *user, const QsLoadedImage *img,
                              const QsBindRecord *bind, const char *symbol,
                              uint32_t *value_out) {
    uint32_t *calls = (uint32_t *)user;
    (*calls)++;
    if (strcmp(symbol, "stub") == 0) {
        return qs_find_stub_address(img, symbol, value_out);
    }
    if (strcmp(symbol, "exported") == 0) {
        return qs_find_export_value(img, symbol, value_out);
    }
    if (strcmp(symbol, "fail") == 0) {
        return QS_ERR_NOT_FOUND;
    }
    *value_out = 0x60000000u + (uint32_t)bind->kind;
    return QS_OK;
}

static void test_fixups_and_initializers(void) {
    QsGuestMemory mem;
    QsLoadedImage img;
    static char pool[] = "stub\0exported\0lazy\0fail\0";
    QsStubSymbol stubs[1];
    QsExportSymbol exports[1];
    QsBindRecord binds[5];
    uint32_t rebases[2];
    QsSectionInfo sec;
    uint32_t out[4];
    uint32_t count = 99u;
    uint32_t v = 0;
    uint32_t resolver_calls = 0u;

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x1000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "fix") == QS_OK);
    CHECK(qs_mem_map(&mem, 0x30000u, 0x1000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "init") == QS_OK);
    CHECK(qs_mem_write32(&mem, 0x20000u, 0x1000u) == QS_OK);
    CHECK(qs_mem_write32(&mem, 0x20004u, 0x2000u) == QS_OK);
    CHECK(qs_mem_write32(&mem, 0x30000u, 0x1135u) == QS_OK);
    CHECK(qs_mem_write32(&mem, 0x30008u, 0x2247u) == QS_OK);

    memset(&img, 0, sizeof img);
    img.memory = &mem;
    img.name_pool = pool;
    img.name_pool_size = (uint32_t)sizeof pool;
    stubs[0].addr = 0x5000u;
    stubs[0].name_off = 0u;
    img.stubs = stubs;
    img.stub_count = 1u;
    exports[0].name_off = 5u;
    exports[0].value = 0x4001u;
    img.exports = exports;
    img.export_count = 1u;

    memset(binds, 0, sizeof binds);
    binds[0].address = 0x20010u;
    binds[0].name_off = 0u;
    binds[0].addend = 2;
    binds[0].kind = QS_BIND_KIND_BIND;
    binds[1].address = 0x20014u;
    binds[1].name_off = 5u;
    binds[1].addend = -1;
    binds[1].kind = QS_BIND_KIND_BIND;
    binds[2].address = 0x20018u;
    binds[2].name_off = 14u;
    binds[2].kind = QS_BIND_KIND_LAZY;
    binds[3].address = 0u; /* skipped */
    binds[3].name_off = 14u;
    binds[4].address = 0x2001Cu;
    binds[4].name_off = 19u; /* "fail" */
    binds[4].kind = QS_BIND_KIND_BIND;
    img.binds = binds;
    img.bind_count = 4u;
    rebases[0] = 0x20000u;
    rebases[1] = 0x20004u;
    img.rebases = rebases;
    img.rebase_count = 2u;

    CHECK(qs_find_stub_address(&img, "stub", &v) == QS_OK && v == 0x5000u);
    CHECK(qs_find_stub_address(&img, "missing", &v) == QS_ERR_NOT_FOUND);
    CHECK(qs_find_export_value(&img, "exported", &v) == QS_OK && v == 0x4000u);
    CHECK(qs_find_export_value(&img, "missing", &v) == QS_ERR_NOT_FOUND);

    CHECK(qs_apply_bindings(&mem, &img, test_bind_resolver, &resolver_calls) == QS_OK);
    CHECK(resolver_calls == 3u);
    CHECK(qs_mem_read32(&mem, 0x20010u, &v) == QS_OK && v == 0x5002u);
    CHECK(qs_mem_read32(&mem, 0x20014u, &v) == QS_OK && v == 0x3FFFu);
    CHECK(qs_mem_read32(&mem, 0x20018u, &v) == QS_OK && v == 0x60000001u);
    CHECK(qs_apply_bindings(NULL, &img, test_bind_resolver, &resolver_calls) == QS_ERR_ARG);

    CHECK(qs_apply_rebases(&mem, &img, 0x1000) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20000u, &v) == QS_OK && v == 0x2000u);
    CHECK(qs_mem_read32(&mem, 0x20004u, &v) == QS_OK && v == 0x3000u);
    CHECK(qs_apply_rebases(&mem, &img, 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20000u, &v) == QS_OK && v == 0x2000u);
    rebases[0] = 0x90000u;
    CHECK(qs_apply_rebases(&mem, &img, 0) == QS_ERR_UNMAPPED);
    rebases[0] = 0x20000u;

    binds[4].address = 0x2001Cu;
    img.bind_count = 5u;
    resolver_calls = 0u;
    CHECK(qs_apply_bindings(&mem, &img, test_bind_resolver, &resolver_calls) ==
          QS_ERR_NOT_FOUND);
    img.bind_count = 4u;

    memset(&sec, 0, sizeof sec);
    strcpy(sec.sectname, "__mod_init_func");
    strcpy(sec.segname, "__DATA");
    sec.addr = 0x30000u;
    sec.size = 0x10u;
    img.sections[0] = sec;
    img.section_count = 1u;
    out[0] = out[1] = 0u;
    CHECK(qs_initializer_entries(&mem, &img, out, 1u, &count) == QS_ERR_TOO_MANY);
    CHECK(count == 2u && out[0] == 0x1135u);
    CHECK(qs_initializer_entries(&mem, &img, out, 4u, &count) == QS_OK);
    CHECK(count == 2u && out[0] == 0x1135u && out[1] == 0x2247u);
    img.section_count = 0u;
    CHECK(qs_initializer_entries(&mem, &img, out, 4u, &count) == QS_OK);
    CHECK(count == 0u);
    CHECK(qs_initializer_entries(NULL, &img, out, 4u, &count) == QS_ERR_ARG);

    qs_mem_destroy(&mem);
}

int main(void) {
    test_map_api();
    test_load_thin();
    test_rejects();
    test_fat();
    test_dyld_metadata();
    test_dyld_rejects();
    test_fixups_and_initializers();

    if (failures != 0) {
        fprintf(stderr, "qs_loader_tests: %d failure(s)\n", failures);
        return 1;
    }
    printf("qs_loader_tests: OK\n");
    return 0;
}
