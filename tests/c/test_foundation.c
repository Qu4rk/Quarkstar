/* Synthetic tests for the C runtime Foundation / CoreFoundation / UIKit shims.
 * No game data. */
#include "qs_foundation.h"
#include "qs_objc_bridge.h"
#include "qs_vfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void w32(QsGuestMemory *mem, uint32_t addr, uint32_t v) {
    CHECK(qs_mem_write32(mem, addr, v) == QS_OK);
}

static void wstr(QsGuestMemory *mem, uint32_t addr, const char *s) {
    CHECK(qs_mem_write(mem, addr, s, (uint32_t)strlen(s) + 1u) == QS_OK);
}

static uint32_t f32b(float v) {
    uint32_t bits;
    memcpy(&bits, &v, sizeof bits);
    return bits;
}

static float bf32(uint32_t bits) {
    float v;
    memcpy(&v, &bits, sizeof v);
    return v;
}

static uint32_t add_sel(QsGuestMemory *mem, int idx, const char *text) {
    uint32_t addr = 0x21000u + (uint32_t)idx * 0x40u;
    wstr(mem, addr, text);
    return addr;
}

static uint32_t cls_va(QsObjcRegistry *reg, const char *name) {
    int idx = qs_objc_find_class_by_name(reg, name);
    CHECK(idx >= 0);
    if (idx < 0) {
        return 0u;
    }
    return qs_objc_class_at(reg, (uint32_t)idx)->class_va;
}

static int send0(QsObjcBridge *br, QsCpu *cpu, uint32_t recv, uint32_t sel,
                 int kind) {
    qs_cpu_reset(cpu);
    cpu->r[0] = recv;
    cpu->r[1] = sel;
    cpu->r[13] = 0x24000u;
    return qs_objc_bridge_msg_send(br, cpu, kind);
}

static int send1(QsObjcBridge *br, QsCpu *cpu, uint32_t recv, uint32_t sel,
                 uint32_t a0) {
    qs_cpu_reset(cpu);
    cpu->r[0] = recv;
    cpu->r[1] = sel;
    cpu->r[2] = a0;
    cpu->r[13] = 0x24000u;
    return qs_objc_bridge_msg_send(br, cpu, QS_OBJC_MSG_SEND);
}

static int send2(QsObjcBridge *br, QsCpu *cpu, uint32_t recv, uint32_t sel,
                 uint32_t a0, uint32_t a1) {
    qs_cpu_reset(cpu);
    cpu->r[0] = recv;
    cpu->r[1] = sel;
    cpu->r[2] = a0;
    cpu->r[3] = a1;
    cpu->r[13] = 0x24000u;
    return qs_objc_bridge_msg_send(br, cpu, QS_OBJC_MSG_SEND);
}

static int send3(QsObjcBridge *br, QsGuestMemory *mem, QsCpu *cpu,
                 uint32_t recv, uint32_t sel, uint32_t a0, uint32_t a1,
                 uint32_t a2) {
    qs_cpu_reset(cpu);
    cpu->r[0] = recv;
    cpu->r[1] = sel;
    cpu->r[2] = a0;
    cpu->r[3] = a1;
    cpu->r[13] = 0x24000u;
    (void)qs_mem_write32(mem, 0x24000u, a2);
    return qs_objc_bridge_msg_send(br, cpu, QS_OBJC_MSG_SEND);
}

static int send_stret0(QsObjcBridge *br, QsCpu *cpu, uint32_t dest,
                       uint32_t recv, uint32_t sel) {
    qs_cpu_reset(cpu);
    cpu->r[0] = dest;
    cpu->r[1] = recv;
    cpu->r[2] = sel;
    cpu->r[13] = 0x24000u;
    return qs_objc_bridge_msg_send(br, cpu, QS_OBJC_MSG_SEND_STRET);
}

static int read_str(QsFoundation *f, uint32_t obj, char *buf, uint32_t cap) {
    return qs_foundation_read_string(f, obj, buf, cap);
}

static int g_eagl_storage_calls = 0;
static uint32_t g_eagl_storage_target = 0u;

static int eagl_storage_hook(void *user, uint32_t target) {
    (void)user;
    g_eagl_storage_calls++;
    g_eagl_storage_target = target;
    return QS_OK;
}

static void setup(QsGuestMemory *mem, QsHeap *heap, QsObjcRegistry *reg,
                  QsObjcBridge *ob, QsImportBridge *ib, QsVfs *vfs,
                  QsFoundation *f, QsLoadedImage *img) {
    memset(img, 0, sizeof *img);
    CHECK(qs_mem_init(mem) == QS_OK);
    CHECK(qs_mem_map(mem, 0x20000u, 0x10000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "foundation") == QS_OK);
    CHECK(qs_heap_init(heap, mem, 0x60000000u, 0x100000u) == QS_OK);
    memset(reg, 0, sizeof *reg);
    qs_objc_bridge_init(ob, reg, mem, heap);
    CHECK(qs_import_init(ib) == QS_OK);
    CHECK(qs_vfs_init(vfs, ".", NULL) == QS_OK);

    /* Synthetic __cfstring section at 0x25000: flags@+4, cstr@+8, len@+12. */
    w32(mem, 0x25000u, 0u);
    w32(mem, 0x25004u, 0u);
    w32(mem, 0x25008u, 0x25040u);
    w32(mem, 0x2500Cu, 5u);
    wstr(mem, 0x25040u, "Hello");
    /* Second constant for CFStringCompare. */
    w32(mem, 0x25020u, 0u);
    w32(mem, 0x25024u, 0u);
    w32(mem, 0x25028u, 0x25048u);
    w32(mem, 0x2502Cu, 5u);
    wstr(mem, 0x25048u, "World");
    img->section_count = 1u;
    strcpy(img->sections[0].sectname, "__cfstring");
    img->sections[0].addr = 0x25000u;
    img->sections[0].size = 0x100u;
    img->segment_count = 1u;
    strcpy(img->segments[0].name, "__TEXT");
    img->segments[0].vmaddr = 0x4000u;

    /* Synthetic guest class GameDelegate with
     * application:didFinishLaunchingWithOptions: -> 0x30001. */
    wstr(mem, 0x26100u, "GameDelegate");
    wstr(mem, 0x26120u, "application:didFinishLaunchingWithOptions:");
    wstr(mem, 0x26180u, "applicationDidBecomeActive:");
    w32(mem, 0x26000u, 0x26040u); /* isa */
    w32(mem, 0x26004u, 0u);       /* super */
    w32(mem, 0x26010u, 0x26020u); /* ro */
    w32(mem, 0x26040u, 0u);
    w32(mem, 0x26044u, 0u);
    w32(mem, 0x26050u, 0x26060u); /* meta ro */
    w32(mem, 0x26028u, 0x40u);    /* instance size */
    w32(mem, 0x26030u, 0x26100u); /* name */
    w32(mem, 0x26034u, 0x26080u); /* inst methods */
    w32(mem, 0x26068u, 0x40u);
    w32(mem, 0x26070u, 0x26100u);
    w32(mem, 0x26074u, 0u);
    w32(mem, 0x26080u, 12u);
    w32(mem, 0x26084u, 2u);
    w32(mem, 0x26088u, 0x26120u);
    w32(mem, 0x26090u, 0x30001u);
    w32(mem, 0x26094u, 0x26180u);
    w32(mem, 0x2609Cu, 0x30011u);
    w32(mem, 0x26200u, 0x26000u);
    /* Synthetic TouchView class with touchesBegan:withEvent: -> 0x40001 and
     * timerFired: -> 0x40003. */
    wstr(mem, 0x26400u, "TouchView");
    wstr(mem, 0x26420u, "touchesBegan:withEvent:");
    wstr(mem, 0x26460u, "timerFired:");
    wstr(mem, 0x26480u, "layoutSubviews");
    w32(mem, 0x26300u, 0x26340u); /* isa */
    w32(mem, 0x26304u, 0u);       /* super */
    w32(mem, 0x26310u, 0x26320u); /* ro */
    w32(mem, 0x26328u, 0x40u);    /* instance size */
    w32(mem, 0x26330u, 0x26400u); /* name */
    w32(mem, 0x26334u, 0x26380u); /* inst methods */
    w32(mem, 0x26340u, 0u);
    w32(mem, 0x26344u, 0u);
    w32(mem, 0x26350u, 0x26360u); /* meta ro */
    w32(mem, 0x26368u, 0x40u);
    w32(mem, 0x26370u, 0x26400u);
    w32(mem, 0x26374u, 0u);
    w32(mem, 0x26380u, 12u);
    w32(mem, 0x26384u, 3u);
    w32(mem, 0x26388u, 0x26420u);
    w32(mem, 0x26390u, 0x40001u);
    w32(mem, 0x26394u, 0x26460u);
    w32(mem, 0x2639Cu, 0x40003u);
    w32(mem, 0x263A0u, 0x26480u);
    w32(mem, 0x263A8u, 0x40005u);
    w32(mem, 0x26204u, 0x26300u);
    img->section_count = 2u;
    strcpy(img->sections[1].sectname, "__objc_classlist");
    img->sections[1].addr = 0x26200u;
    img->sections[1].size = 8u;
    {
        QsGuestMemory *m = mem;
        /* Minimal inline memory-backed image for qs_objc_parse. */
        QsLoadedImage parse_img;
        memset(&parse_img, 0, sizeof parse_img);
        parse_img.section_count = 1u;
        strcpy(parse_img.sections[0].sectname, "__objc_classlist");
        parse_img.sections[0].addr = 0x26200u;
        parse_img.sections[0].size = 8u;
        /* qs_objc_parse reads memory through img->memory only for sections;
         * the registry and loader functions take mem explicitly. */
        CHECK(qs_objc_parse(reg, m, &parse_img) == QS_OK);
    }
    CHECK(qs_foundation_init(f, ob, reg, mem, heap, vfs, img) == QS_OK);
    CHECK(qs_foundation_register_imports(ib, f) == QS_OK);
}

int main(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsObjcRegistry reg;
    QsObjcBridge ob;
    QsImportBridge ib;
    QsVfs vfs;
    QsFoundation f;
    QsLoadedImage img;
    QsCpu cpu;
    uint32_t sels[48];
    uint32_t home, home2, arr, dict, data, url, uuid, uuid2, ustr1, ustr2;
    uint32_t nsstring_va, mutable_array_va, ui_view_va, ui_app_va, uid_va;
    uint32_t ui_dev_va;
    char buf[256];
    int st;

    setup(&mem, &heap, &reg, &ob, &ib, &vfs, &f, &img);
    memset(sels, 0, sizeof sels);
    {
        const char *names[] = {
            "length", "UTF8String", "isEqualToString:", "hasPrefix:",
            "uppercaseString", "componentsSeparatedByString:",
            "stringByAppendingPathComponent:", "stringWithFormat:",
            "intValue", "count", "objectAtIndex:", "addObject:",
            "componentsJoinedByString:", "setObject:forKey:",
            "objectForKey:", "removeAllObjects", "dataWithBytes:length:",
            "getBytes:length:", "fileURLWithPath:", "path", "alloc", "init",
            "bounds", "setHidden:", "layer", "sharedApplication",
            "setDelegate:", "currentDevice", "name", "orientation", "initWithArray:",
            "containsKey:",
            "lengthOfBytesUsingEncoding:", "dictionaryWithObjects:forKeys:count:",
            "stringByReplacingOccurrencesOfString:withString:",
            "dataWithBytesNoCopy:length:",
            "writeToFile:atomically:encoding:error:",
            "writeToFile:atomically:"
        };
        size_t i;
        for (i = 0; i < sizeof names / sizeof names[0]; i++) {
            sels[i] = add_sel(&mem, (int)i, names[i]);
        }
    }
    nsstring_va = cls_va(&reg, "NSString");
    mutable_array_va = cls_va(&reg, "NSMutableArray");
    ui_view_va = cls_va(&reg, "UIView");
    ui_app_va = cls_va(&reg, "UIApplication");
    ui_dev_va = cls_va(&reg, "UIDevice");

    /* Import shims: NSHomeDirectory, NSSearchPath, array getters. */
    qs_cpu_reset(&cpu);
    CHECK(qs_import_call(&ib, &mem, &cpu, "_NSHomeDirectory", 0) == QS_OK);
    home = cpu.r[0];
    CHECK(read_str(&f, home, buf, sizeof buf) == QS_OK);
    CHECK(strcmp(buf, "/var/mobile") == 0);
    cpu.r[0] = 0u;
    cpu.r[1] = 11u; /* length */
    CHECK(send0(&ob, &cpu, home, sels[0], QS_OBJC_MSG_SEND) == QS_OK);
    CHECK(cpu.r[0] == 11u);
    CHECK(send0(&ob, &cpu, home, sels[1], QS_OBJC_MSG_SEND) == QS_OK);
    CHECK(cpu.r[0] != 0u);
    {
        char tmp[32];
        CHECK(qs_mem_read(&mem, cpu.r[0], tmp, 12u) == QS_OK);
        CHECK(strcmp(tmp, "/var/mobile") == 0);
    }
    qs_cpu_reset(&cpu);
    CHECK(qs_import_call(&ib, &mem, &cpu, "_NSHomeDirectory", 0) == QS_OK);
    home2 = cpu.r[0];
    CHECK(home2 != home);
    CHECK(send1(&ob, &cpu, home, sels[2], home2) == QS_OK);
    CHECK(cpu.r[0] == 1u);
    /* hasPrefix: takes a string object. */
    {
        uint32_t prefix = qs_foundation_make_nsstring(&f, "/var");
        CHECK(send1(&ob, &cpu, home, sels[3], prefix) == QS_OK);
        CHECK(cpu.r[0] == 1u);
    }
    CHECK(send0(&ob, &cpu, home, sels[4], QS_OBJC_MSG_SEND) == QS_OK);
    CHECK(read_str(&f, cpu.r[0], buf, sizeof buf) == QS_OK);
    CHECK(strcmp(buf, "/VAR/MOBILE") == 0);
    {
        uint32_t sep = qs_foundation_make_nsstring(&f, "/");
        CHECK(send1(&ob, &cpu, home, sels[5], sep) == QS_OK);
    }
    arr = cpu.r[0];
    CHECK(send0(&ob, &cpu, arr, sels[9], QS_OBJC_MSG_SEND) == QS_OK);
    CHECK(cpu.r[0] == 3u);
    CHECK(send1(&ob, &cpu, arr, sels[10], 1u) == QS_OK);
    CHECK(read_str(&f, cpu.r[0], buf, sizeof buf) == QS_OK);
    CHECK(strcmp(buf, "var") == 0);
    {
        uint32_t comp = qs_foundation_make_nsstring(&f, "Documents");
        CHECK(send1(&ob, &cpu, home, sels[6], comp) == QS_OK);
        CHECK(read_str(&f, cpu.r[0], buf, sizeof buf) == QS_OK);
        CHECK(strcmp(buf, "/var/mobile/Documents") == 0);
    }
    /* Class factory NSString stringWithFormat:. */
    {
        uint32_t fmt = qs_foundation_make_nsstring(&f, "abc");
        CHECK(send1(&ob, &cpu, nsstring_va, sels[7], fmt) == QS_OK);
        CHECK(read_str(&f, cpu.r[0], buf, sizeof buf) == QS_OK);
        CHECK(strcmp(buf, "abc") == 0);
    }
    /* NSMutableArray via alloc/init/addObject. */
    CHECK(send0(&ob, &cpu, mutable_array_va, sels[20], QS_OBJC_MSG_SEND) ==
          QS_OK);
    arr = cpu.r[0];
    CHECK(arr != 0u);
    CHECK(send0(&ob, &cpu, arr, sels[21], QS_OBJC_MSG_SEND) == QS_OK);
    {
        uint32_t item = qs_foundation_make_nsstring(&f, "item");
        CHECK(send1(&ob, &cpu, arr, sels[11], item) == QS_OK);
        CHECK(send0(&ob, &cpu, arr, sels[9], QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(cpu.r[0] == 1u);
        CHECK(send1(&ob, &cpu, arr, sels[10], 0u) == QS_OK);
        CHECK(read_str(&f, cpu.r[0], buf, sizeof buf) == QS_OK);
        CHECK(strcmp(buf, "item") == 0);
    }
    /* NSString string contents file shims (class and instance). */
    {
        uint32_t sel_read = add_sel(
            &mem, 70, "stringWithContentsOfFile:encoding:error:");
        uint32_t path = qs_foundation_make_nsstring(
            &f, "/var/mobile/Documents/string_read_test.txt");
        uint32_t errp = 0x24500u;
        uint32_t e = 0u;
        CHECK(qs_vfs_mem_write(&vfs, "/var/mobile/Documents/string_read_test.txt",
                               (const uint8_t *)"hello-text", 10u) == QS_OK);
        w32(&mem, errp, 0xdeadbeefu);
        CHECK(send3(&ob, &mem, &cpu, nsstring_va, sel_read, path, 4u, errp) ==
              QS_OK);
        CHECK(cpu.r[0] != 0u);
        CHECK(read_str(&f, cpu.r[0], buf, sizeof buf) == QS_OK);
        CHECK(strcmp(buf, "hello-text") == 0);
        CHECK(qs_mem_read32(&mem, errp, &e) == QS_OK);
        CHECK(e == 0u);
        /* Missing file returns nil. */
        {
            uint32_t missing = qs_foundation_make_nsstring(
                &f, "/var/mobile/Documents/no_such_file_xyz.txt");
            w32(&mem, errp, 0xdeadbeefu);
            CHECK(send3(&ob, &mem, &cpu, nsstring_va, sel_read, missing, 4u,
                        errp) == QS_OK);
            CHECK(cpu.r[0] == 0u);
            CHECK(qs_mem_read32(&mem, errp, &e) == QS_OK);
            CHECK(e == 0u);
        }
        /* Instance initWithContentsOfFile:encoding:error:. */
        {
            uint32_t sel_init = add_sel(
                &mem, 71, "initWithContentsOfFile:encoding:error:");
            uint32_t inst = qs_foundation_make_nsstring(&f, "");
            CHECK(send3(&ob, &mem, &cpu, inst, sel_init, path, 4u, 0u) ==
                  QS_OK);
            CHECK(cpu.r[0] == inst);
            CHECK(read_str(&f, inst, buf, sizeof buf) == QS_OK);
            CHECK(strcmp(buf, "hello-text") == 0);
        }
    }
    /* Fast enumeration: countByEnumeratingWithState:objects:count:. */
    {
        uint32_t sel_enum = add_sel(&mem, 60,
                                    "countByEnumeratingWithState:objects:count:");
        uint32_t item2 = qs_foundation_make_nsstring(&f, "item2");
        uint32_t state = 0x24200u, items = 0x24300u, v = 0u;
        (void)item2;
        CHECK(send1(&ob, &cpu, arr, sels[11], item2) == QS_OK);
        CHECK(send0(&ob, &cpu, arr, sels[9], QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(cpu.r[0] == 2u);
        w32(&mem, state, 0u);
        w32(&mem, 0x24000u, 1u);
        CHECK(send2(&ob, &cpu, arr, sel_enum, state, items) == QS_OK);
        CHECK(cpu.r[0] == 1u);
        CHECK(qs_mem_read32(&mem, items, &v) == QS_OK);
        CHECK(v != 0u);
        CHECK(qs_mem_read32(&mem, state, &v) == QS_OK);
        CHECK(v == 1u);
        CHECK(qs_mem_read32(&mem, state + 4u, &v) == QS_OK);
        CHECK(v == items);
        CHECK(qs_mem_read32(&mem, state + 8u, &v) == QS_OK);
        CHECK(v == state);
        CHECK(send2(&ob, &cpu, arr, sel_enum, state, items) == QS_OK);
        CHECK(cpu.r[0] == 1u);
        CHECK(qs_mem_read32(&mem, items, &v) == QS_OK);
        CHECK(v != 0u);
        CHECK(send2(&ob, &cpu, arr, sel_enum, state, items) == QS_OK);
        CHECK(cpu.r[0] == 0u);
    }
    /* NSMutableDictionary. */
    {
        uint32_t cls = cls_va(&reg, "NSMutableDictionary");
        uint32_t key = qs_foundation_make_nsstring(&f, "key");
        uint32_t val = qs_foundation_make_nsstring(&f, "value");
        CHECK(send0(&ob, &cpu, cls, sels[20], QS_OBJC_MSG_SEND) == QS_OK);
        dict = cpu.r[0];
        CHECK(send0(&ob, &cpu, dict, sels[21], QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(send2(&ob, &cpu, dict, sels[13], val, key) == QS_OK);
        CHECK(send1(&ob, &cpu, dict, sels[9], 0u) == QS_OK);
        CHECK(cpu.r[0] == 1u);
        CHECK(send1(&ob, &cpu, dict, sels[14], key) == QS_OK);
        CHECK(cpu.r[0] == val);
        CHECK(send1(&ob, &cpu, dict, sels[31], key) == QS_OK);
        CHECK(cpu.r[0] == 1u);
    }
    /* NSData class factory + getBytes. */
    wstr(&mem, 0x23000u, "hello");
    CHECK(send2(&ob, &cpu, cls_va(&reg, "NSData"), sels[16], 0x23000u, 5u) ==
          QS_OK);
    data = cpu.r[0];
    CHECK(data != 0u);
    CHECK(send0(&ob, &cpu, data, sels[0], QS_OBJC_MSG_SEND) == QS_OK);
    CHECK(cpu.r[0] == 5u);
    CHECK(send2(&ob, &cpu, data, sels[17], 0x23100u, 5u) == QS_OK);
    memset(buf, 0, sizeof buf);
    CHECK(qs_mem_read(&mem, 0x23100u, buf, 5u) == QS_OK);
    CHECK(strcmp(buf, "hello") == 0);
    {
        uint32_t subj = qs_foundation_make_nsstring(&f, "a-b-c");
        uint32_t tgt = qs_foundation_make_nsstring(&f, "-");
        uint32_t rep = qs_foundation_make_nsstring(&f, "+");
        CHECK(send1(&ob, &cpu, home, sels[32], 4u) == QS_OK);
        CHECK(cpu.r[0] == 11u);
        CHECK(send2(&ob, &cpu, subj, sels[34], tgt, rep) == QS_OK);
        CHECK(read_str(&f, cpu.r[0], buf, sizeof buf) == QS_OK);
        CHECK(strcmp(buf, "a+b+c") == 0);
    }
    {
        uint32_t cls_nd = cls_va(&reg, "NSDictionary");
        uint32_t k1 = qs_foundation_make_nsstring(&f, "k1");
        uint32_t k2 = qs_foundation_make_nsstring(&f, "k2");
        uint32_t v1 = qs_foundation_make_nsstring(&f, "v1");
        uint32_t v2 = qs_foundation_make_nsstring(&f, "v2");
        w32(&mem, 0x24200u, k1);
        w32(&mem, 0x24204u, k2);
        w32(&mem, 0x24210u, v1);
        w32(&mem, 0x24214u, v2);
        qs_cpu_reset(&cpu);
        cpu.r[0] = cls_nd;
        cpu.r[1] = sels[33];
        cpu.r[2] = 0x24210u;
        cpu.r[3] = 0x24200u;
        cpu.r[13] = 0x24000u;
        w32(&mem, 0x24000u, 2u);
        CHECK(qs_objc_bridge_msg_send(&ob, &cpu, QS_OBJC_MSG_SEND) == QS_OK);
        dict = cpu.r[0];
        CHECK(dict != 0u);
        CHECK(send1(&ob, &cpu, dict, sels[9], 0u) == QS_OK);
        CHECK(cpu.r[0] == 2u);
        CHECK(send1(&ob, &cpu, dict, sels[14], k2) == QS_OK);
        CHECK(cpu.r[0] == v2);
    }
    {
        wstr(&mem, 0x23020u, "world");
        CHECK(send2(&ob, &cpu, cls_va(&reg, "NSData"), sels[35],
                    0x23020u, 5u) == QS_OK);
        data = cpu.r[0];
        CHECK(data != 0u);
        CHECK(send0(&ob, &cpu, data, sels[0], QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(cpu.r[0] == 5u);
        {
            uint32_t path = qs_foundation_make_nsstring(&f, "/tmp/out_data.bin");
            uint32_t size = 0u, got = 0u;
            uint8_t rd[16];
            CHECK(send2(&ob, &cpu, data, sels[37], path, 1u) == QS_OK);
            CHECK(cpu.r[0] == 1u);
            CHECK(qs_vfs_mem_stat(&vfs, "/tmp/out_data.bin", &size, NULL) ==
                  QS_OK);
            CHECK(size == 5u);
            CHECK(qs_vfs_mem_read(&vfs, "/tmp/out_data.bin", rd, sizeof rd,
                                  &got) == QS_OK);
            CHECK(got == 5u && memcmp(rd, "world", 5) == 0);
        }
    }
    {
        uint32_t path = qs_foundation_make_nsstring(&f, "/tmp/out_str.txt");
        uint32_t str = qs_foundation_make_nsstring(&f, "hello-vfs");
        uint32_t size = 0u, got = 0u;
        uint8_t rd[32];
        w32(&mem, 0x24000u, 4u);
        w32(&mem, 0x24004u, 0u);
        qs_cpu_reset(&cpu);
        cpu.r[0] = str;
        cpu.r[1] = sels[36];
        cpu.r[2] = path;
        cpu.r[3] = 1u;
        cpu.r[13] = 0x24000u;
        CHECK(qs_objc_bridge_msg_send(&ob, &cpu, QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(cpu.r[0] == 1u);
        CHECK(qs_vfs_mem_stat(&vfs, "/tmp/out_str.txt", &size, NULL) ==
              QS_OK);
        CHECK(size == 9u);
        CHECK(qs_vfs_mem_read(&vfs, "/tmp/out_str.txt", rd, sizeof rd,
                              &got) == QS_OK);
        CHECK(got == 9u && memcmp(rd, "hello-vfs", 9) == 0);
    }
    /* NSURL class factory. */
    {
        uint32_t path = qs_foundation_make_nsstring(&f, "/tmp/file.txt");
        CHECK(send1(&ob, &cpu, cls_va(&reg, "NSURL"), sels[18], path) == QS_OK);
        url = cpu.r[0];
        CHECK(url != 0u);
        CHECK(send0(&ob, &cpu, url, sels[19], QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(read_str(&f, cpu.r[0], buf, sizeof buf) == QS_OK);
        CHECK(strcmp(buf, "/tmp/file.txt") == 0);
    }

    /* NSSearchPathForDirectoriesInDomains. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 1u;
    CHECK(qs_import_call(&ib, &mem, &cpu,
                         "_NSSearchPathForDirectoriesInDomains", 0) == QS_OK);
    arr = cpu.r[0];
    cpu.r[0] = arr;
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CFArrayGetCount", 0) == QS_OK);
    CHECK(cpu.r[0] == 1u);
    cpu.r[0] = arr;
    cpu.r[1] = 0u;
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CFArrayGetValueAtIndex", 0) ==
          QS_OK);
    CHECK(read_str(&f, cpu.r[0], buf, sizeof buf) == QS_OK);
    CHECK(strcmp(buf, "/var/mobile/Documents") == 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 2u;
    CHECK(qs_import_call(&ib, &mem, &cpu,
                         "_NSSearchPathForDirectoriesInDomains", 0) == QS_OK);
    arr = cpu.r[0];
    cpu.r[0] = arr;
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CFArrayGetCount", 0) == QS_OK);
    CHECK(cpu.r[0] == 2u);

    /* CFUUID deterministic pair. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CFUUIDCreate", 0) == QS_OK);
    uuid = cpu.r[0];
    CHECK(uuid != 0u);
    cpu.r[0] = 0u;
    cpu.r[1] = uuid;
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CFUUIDCreateString", 0) == QS_OK);
    ustr1 = cpu.r[0];
    CHECK(read_str(&f, ustr1, buf, sizeof buf) == QS_OK);
    CHECK(strlen(buf) == 36u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CFUUIDCreate", 0) == QS_OK);
    uuid2 = cpu.r[0];
    cpu.r[0] = 0u;
    cpu.r[1] = uuid2;
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CFUUIDCreateString", 0) == QS_OK);
    ustr2 = cpu.r[0];
    CHECK(send1(&ob, &cpu, ustr1, sels[2], ustr2) == QS_OK);
    CHECK(cpu.r[0] == 0u);

    /* CFString constants via __cfstring section. */
    CHECK(send0(&ob, &cpu, 0x25000u, sels[0], QS_OBJC_MSG_SEND) == QS_OK);
    CHECK(cpu.r[0] == 5u);
    CHECK(send0(&ob, &cpu, 0x25000u, sels[1], QS_OBJC_MSG_SEND) == QS_OK);
    CHECK(qs_mem_read(&mem, cpu.r[0], buf, 6u) == QS_OK);
    CHECK(strcmp(buf, "Hello") == 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x25000u;
    cpu.r[1] = 0x23200u;
    cpu.r[2] = 32u;
    cpu.r[3] = 4u;
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CFStringGetCString", 0) == QS_OK);
    CHECK(cpu.r[0] == 1u);
    memset(buf, 0, sizeof buf);
    CHECK(qs_mem_read(&mem, 0x23200u, buf, 6u) == QS_OK);
    CHECK(strcmp(buf, "Hello") == 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x25000u;
    cpu.r[1] = 0x25020u;
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CFStringCompare", 0) == QS_OK);
    CHECK((int32_t)cpu.r[0] < 0);

    /* NSStringFromClass / NSClassFromString. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = nsstring_va;
    CHECK(qs_import_call(&ib, &mem, &cpu, "_NSStringFromClass", 0) == QS_OK);
    CHECK(read_str(&f, cpu.r[0], buf, sizeof buf) == QS_OK);
    CHECK(strcmp(buf, "NSString") == 0);
    {
        uint32_t n = qs_foundation_make_nsstring(&f, "NSString");
        qs_cpu_reset(&cpu);
        cpu.r[0] = n;
        CHECK(qs_import_call(&ib, &mem, &cpu, "_NSClassFromString", 0) ==
              QS_OK);
        CHECK(cpu.r[0] == nsstring_va);
        n = qs_foundation_make_nsstring(&f, "NoSuchClassXYZ");
        qs_cpu_reset(&cpu);
        cpu.r[0] = n;
        CHECK(qs_import_call(&ib, &mem, &cpu, "_NSClassFromString", 0) ==
              QS_OK);
        CHECK(cpu.r[0] == 0u);
    }

    /* UIApplicationMain redirects to GameDelegate callback. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 2u;
    cpu.r[1] = 0u;
    cpu.r[2] = 0u;
    cpu.r[3] = qs_foundation_make_nsstring(&f, "GameDelegate");
    cpu.r[14] = 0x12345u;
    CHECK(qs_import_call(&ib, &mem, &cpu, "_UIApplicationMain", 0) ==
          QS_REDIRECT);
    CHECK(cpu.r[15] == 0x30000u);
    CHECK(cpu.r[14] == 0x12344u);
    CHECK(cpu.r[0] != 0u);
    CHECK(cpu.r[1] != 0u);
    {
        char selname[64];
        CHECK(qs_mem_read32(&mem, cpu.r[0], &home) == QS_OK);
        CHECK(home == 0x26000u);
        CHECK(qs_mem_read(&mem, cpu.r[1], selname, 44u) == QS_OK);
        selname[43] = '\0';
        CHECK(strcmp(selname, "application:didFinishLaunchingWithOptions:") ==
              0);
    }

    /* Run-loop lifecycle: applicationDidBecomeActive: once, then layout. */
    {
        uint32_t fired = 0u;
        uint32_t view;
        uint32_t sel_layout = add_sel(&mem, 70, "setNeedsLayout");
        qs_cpu_reset(&cpu);
        CHECK(qs_foundation_pump_run_loop(&f, &cpu, 16u, 1u, &fired) ==
              QS_REDIRECT);
        CHECK(fired == 1u && f.became_active);
        CHECK(cpu.r[15] == 0x30010u && cpu.r[0] == f.ui_delegate &&
              cpu.r[2] == f.application);
        qs_cpu_reset(&cpu);
        CHECK(qs_foundation_pump_run_loop(&f, &cpu, 32u, 0u, &fired) ==
              QS_OK && fired == 0u);
        view = qs_foundation_make_view(&f, "TouchView", 0u, 0.0f, 0.0f,
                                       100.0f, 100.0f);
        CHECK(view != 0u);
        CHECK(send0(&ob, &cpu, view, sel_layout, QS_OBJC_MSG_SEND) == QS_OK);
        qs_cpu_reset(&cpu);
        CHECK(qs_foundation_pump_run_loop(&f, &cpu, 48u, 1u, &fired) ==
              QS_REDIRECT);
        CHECK(fired == 1u && cpu.r[15] == 0x40004u && cpu.r[0] == view);
    }

    /* UIKit / geometry imports. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x27000u;
    cpu.r[1] = f32b(10.0f);
    cpu.r[2] = f32b(20.0f);
    cpu.r[3] = f32b(100.0f);
    cpu.r[13] = 0x24000u;
    w32(&mem, 0x24000u, f32b(50.0f));
    w32(&mem, 0x24004u, f32b(5.0f));
    w32(&mem, 0x24008u, f32b(-3.0f));
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CGRectOffset", 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x27000u, &home) == QS_OK);
    CHECK(bf32(home) == 15.0f);
    CHECK(qs_mem_read32(&mem, 0x27004u, &home) == QS_OK);
    CHECK(bf32(home) == 17.0f);
    CHECK(qs_mem_read32(&mem, 0x27008u, &home) == QS_OK);
    CHECK(bf32(home) == 100.0f);
    CHECK(qs_mem_read32(&mem, 0x2700Cu, &home) == QS_OK);
    CHECK(bf32(home) == 50.0f);

    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x27010u;
    cpu.r[1] = f32b(10.0f);
    cpu.r[2] = f32b(20.0f);
    cpu.r[3] = f32b(100.0f);
    cpu.r[13] = 0x24000u;
    w32(&mem, 0x24000u, f32b(50.0f));
    w32(&mem, 0x24004u, f32b(5.0f));
    w32(&mem, 0x24008u, f32b(5.0f));
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CGRectInset", 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x27010u, &home) == QS_OK);
    CHECK(bf32(home) == 15.0f);
    CHECK(qs_mem_read32(&mem, 0x27018u, &home) == QS_OK);
    CHECK(bf32(home) == 90.0f);
    CHECK(qs_mem_read32(&mem, 0x2701Cu, &home) == QS_OK);
    CHECK(bf32(home) == 40.0f);

    qs_cpu_reset(&cpu);
    cpu.r[0] = f32b(10.0f);
    cpu.r[1] = f32b(20.0f);
    cpu.r[2] = f32b(100.0f);
    cpu.r[3] = f32b(50.0f);
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CGRectGetWidth", 0) == QS_OK);
    CHECK(cpu.r[0] == f32b(100.0f));
    qs_cpu_reset(&cpu);
    cpu.r[0] = f32b(10.0f);
    cpu.r[1] = f32b(20.0f);
    cpu.r[2] = f32b(100.0f);
    cpu.r[3] = f32b(50.0f);
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CGRectGetHeight", 0) == QS_OK);
    CHECK(cpu.r[0] == f32b(50.0f));
    qs_cpu_reset(&cpu);
    cpu.r[0] = f32b(10.0f);
    cpu.r[1] = f32b(20.0f);
    cpu.r[2] = f32b(100.0f);
    cpu.r[3] = f32b(50.0f);
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CGRectGetMaxX", 0) == QS_OK);
    CHECK(bf32(cpu.r[0]) == 110.0f);
    qs_cpu_reset(&cpu);
    cpu.r[0] = f32b(10.0f);
    cpu.r[1] = f32b(20.0f);
    cpu.r[2] = f32b(100.0f);
    cpu.r[3] = f32b(50.0f);
    CHECK(qs_import_call(&ib, &mem, &cpu, "_CGRectGetMidY", 0) == QS_OK);
    CHECK(bf32(cpu.r[0]) == 45.0f);

    /* Host fallback: UIApplication, UIDevice, UIView via bridge. */
    CHECK(send0(&ob, &cpu, ui_app_va, sels[25], QS_OBJC_MSG_SEND) == QS_OK);
    ui_app_va = cpu.r[0];
    CHECK(ui_app_va != 0u);
    {
        uint32_t status_sel = add_sel(&mem, 43, "statusBarFrame");
        CHECK(send_stret0(&ob, &cpu, 0x27020u, ui_app_va, status_sel) ==
              QS_OK);
    }
    CHECK(qs_mem_read32(&mem, 0x27020u, &home) == QS_OK);
    CHECK(bf32(home) == 0.0f);
    CHECK(qs_mem_read32(&mem, 0x27028u, &home) == QS_OK);
    CHECK(bf32(home) == 480.0f);
    CHECK(qs_mem_read32(&mem, 0x2702Cu, &home) == QS_OK);
    CHECK(bf32(home) == 20.0f);

    uid_va = cls_va(&reg, "UIDevice");
    CHECK(send0(&ob, &cpu, uid_va, sels[27], QS_OBJC_MSG_SEND) == QS_OK);
    {
        uint32_t dev = cpu.r[0];
        CHECK(dev != 0u);
        CHECK(send0(&ob, &cpu, dev, sels[28], QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(read_str(&f, cpu.r[0], buf, sizeof buf) == QS_OK);
        CHECK(strcmp(buf, "iPhone") == 0);
        CHECK(send0(&ob, &cpu, dev, sels[29], QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(cpu.r[0] == 1u);
    }
    CHECK(send0(&ob, &cpu, ui_view_va, sels[20], QS_OBJC_MSG_SEND) == QS_OK);
    {
        uint32_t view = cpu.r[0];
        CHECK(view != 0u);
        CHECK(send0(&ob, &cpu, view, sels[21], QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(send_stret0(&ob, &cpu, 0x27030u, view, sels[22]) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x27038u, &home) == QS_OK);
        CHECK(bf32(home) == 480.0f);
        CHECK(send1(&ob, &cpu, view, sels[23], 1u) == QS_OK);
        CHECK(send0(&ob, &cpu, view, sels[24], QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(cpu.r[0] != 0u);
    }
    /* UIDevice class name check. */
    CHECK(ui_dev_va == cls_va(&reg, "UIDevice"));

    /* NSUserDefaults key/value via import names present in bridge. */
    {
        uint32_t def = 0u, key, val;
        const char *set_sel = "setObject:forKey:";
        const char *get_sel = "objectForKey:";
        key = qs_foundation_make_nsstring(&f, "slot");
        val = qs_foundation_make_nsstring(&f, "v1");
        /* Send to NSUserDefaults standardUserDefaults. */
        CHECK(send0(&ob, &cpu, cls_va(&reg, "NSUserDefaults"),
                    add_sel(&mem, 40, "standardUserDefaults"),
                    QS_OBJC_MSG_SEND) == QS_OK);
        def = cpu.r[0];
        CHECK(def != 0u);
        CHECK(send2(&ob, &cpu, def, add_sel(&mem, 41, set_sel), val, key) ==
              QS_OK);
        CHECK(send1(&ob, &cpu, def, add_sel(&mem, 42, get_sel), key) == QS_OK);
        CHECK(cpu.r[0] == val);
    }

    /* UIKit responder/view geometry, hit testing, touches and timers. */
    {
        uint32_t root, child, hit = 0u, sel_set_hidden, sel_set_frame,
                 sel_bounds, sel_point_inside, sel_become, sel_is_first,
                 sel_resign, sel_timer_cls;
        const char *timer_sel = "timerWithTimeInterval:target:selector:userInfo:repeats:";
        uint32_t timer;
        uint32_t fired = 0u;
        float fx, fy, fw, fh;

        root = qs_foundation_make_view(&f, "UIWindow", 0u, 0.0f, 0.0f,
                                       480.0f, 320.0f);
        CHECK(root != 0u);
        child = qs_foundation_make_view(&f, "TouchView", root, 50.0f, 40.0f,
                                        100.0f, 80.0f);
        CHECK(child != 0u);
        CHECK(qs_foundation_hit_test(&f, root, 60.0f, 50.0f, &hit) == QS_OK);
        CHECK(hit == child);
        CHECK(qs_foundation_hit_test(&f, root, 10.0f, 10.0f, &hit) == QS_OK);
        CHECK(hit == root);
        sel_set_hidden = add_sel(&mem, 44, "setHidden:");
        CHECK(send1(&ob, &cpu, child, sel_set_hidden, 1u) == QS_OK);
        CHECK(qs_foundation_hit_test(&f, root, 60.0f, 50.0f, &hit) == QS_OK &&
              hit == root);
        CHECK(send1(&ob, &cpu, child, sel_set_hidden, 0u) == QS_OK);
        CHECK(qs_foundation_hit_test(&f, root, 60.0f, 50.0f, &hit) == QS_OK &&
              hit == child);

        /* setFrame:/bounds via msgSend (x:r2, y:r3, w:[sp], h:[sp+4]). */
        sel_set_frame = add_sel(&mem, 45, "setFrame:");
        qs_cpu_reset(&cpu);
        cpu.r[0] = child;
        cpu.r[1] = sel_set_frame;
        cpu.r[2] = f32b(5.0f);
        cpu.r[3] = f32b(6.0f);
        cpu.r[13] = 0x24000u;
        w32(&mem, 0x24000u, f32b(70.0f));
        w32(&mem, 0x24004u, f32b(90.0f));
        CHECK(qs_objc_bridge_msg_send(&ob, &cpu, QS_OBJC_MSG_SEND) == QS_OK);
        sel_bounds = add_sel(&mem, 46, "bounds");
        CHECK(send_stret0(&ob, &cpu, 0x27040u, child, sel_bounds) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x27040u, &home) == QS_OK);
        CHECK(bf32(home) == 0.0f);
        CHECK(qs_mem_read32(&mem, 0x27048u, &home) == QS_OK);
        CHECK(bf32(home) == 70.0f);
        CHECK(qs_mem_read32(&mem, 0x2704Cu, &home) == QS_OK);
        CHECK(bf32(home) == 90.0f);
        sel_point_inside = add_sel(&mem, 47, "pointInside:withEvent:");
        CHECK(send1(&ob, &cpu, child, sel_point_inside, f32b(10.0f)) == QS_OK);
        /* r3 was clobbered by send1; use explicit message for x/y. */
        qs_cpu_reset(&cpu);
        cpu.r[0] = child;
        cpu.r[1] = sel_point_inside;
        cpu.r[2] = f32b(10.0f);
        cpu.r[3] = f32b(10.0f);
        cpu.r[13] = 0x24000u;
        CHECK(qs_objc_bridge_msg_send(&ob, &cpu, QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(cpu.r[0] == 1u);
        cpu.r[2] = f32b(200.0f);
        CHECK(qs_objc_bridge_msg_send(&ob, &cpu, QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(cpu.r[0] == 0u);
        CHECK(qs_foundation_find_host(&f, child) != NULL);
        {
            const QsHostObject *ce = qs_foundation_find_host(&f, child);
            fx = ce->frame_x;
            fy = ce->frame_y;
            fw = ce->frame_w;
            fh = ce->frame_h;
            CHECK(fx == 5.0f && fy == 6.0f && fw == 70.0f && fh == 90.0f);
        }

        /* Touch delivery hits the deepest visible view and redirects to its
         * guest touchesBegan:withEvent: IMP. */
        qs_cpu_reset(&cpu);
        CHECK(qs_foundation_deliver_touch(&f, &cpu, 20.0f, 20.0f, 0u) ==
              QS_REDIRECT);
        CHECK(cpu.r[15] == 0x40000u);
        CHECK(cpu.r[0] == child);
        CHECK(cpu.r[2] != 0u && cpu.r[3] != 0u);
        CHECK(f.touches_delivered == 1u);
        CHECK(f.last_touch_target == child && f.last_touch_phase == 0u);
        {
            uint32_t touch_began = f.last_touch_object;
            CHECK(touch_began != 0u);
            CHECK(f.active_touch == touch_began);
            qs_cpu_reset(&cpu);
            CHECK(qs_foundation_deliver_touch(&f, &cpu, 20.0f, 20.0f, 2u) ==
                  QS_OK);
            CHECK(f.touches_delivered == 2u && f.last_touch_phase == 2u);
            /* The end phase reuses the began UITouch object and retires it. */
            CHECK(f.last_touch_object == touch_began);
            CHECK(f.active_touch == 0u);
            /* UITouch reports UIKit's phase values: ended is 3, not 2. */
            {
                uint32_t sel_phase = add_sel(&mem, 52, "phase");
                uint32_t sel_tap = add_sel(&mem, 53, "tapCount");
                CHECK(send0(&ob, &cpu, touch_began, sel_phase,
                            QS_OBJC_MSG_SEND) == QS_OK);
                CHECK(cpu.r[0] == 3u);
                CHECK(send0(&ob, &cpu, touch_began, sel_tap,
                            QS_OBJC_MSG_SEND) == QS_OK);
                CHECK(cpu.r[0] == 1u);
            }
        }

        /* Multi-touch slots keep distinct UITouch identities and retire each
         * slot independently. */
        {
            uint32_t touch_a, touch_b;
            qs_cpu_reset(&cpu);
            CHECK(qs_foundation_deliver_touch_slot(&f, &cpu, 20.0f, 20.0f, 0u,
                                                   0u) == QS_REDIRECT);
            touch_a = f.last_touch_object;
            CHECK(f.active_touches[0] == touch_a &&
                  f.active_touches[1] == 0u);
            qs_cpu_reset(&cpu);
            CHECK(qs_foundation_deliver_touch_slot(&f, &cpu, 25.0f, 22.0f, 0u,
                                                   1u) == QS_REDIRECT);
            touch_b = f.last_touch_object;
            CHECK(touch_a != 0u && touch_b != 0u && touch_a != touch_b);
            CHECK(f.active_touches[0] == touch_a &&
                  f.active_touches[1] == touch_b);
            CHECK(f.active_touch == touch_a);
            CHECK(qs_foundation_deliver_touch_slot(&f, &cpu, 30.0f, 22.0f, 2u,
                                                   1u) == QS_OK);
            CHECK(f.last_touch_object == touch_b &&
                  f.active_touches[0] == touch_a &&
                  f.active_touches[1] == 0u);
            CHECK(qs_foundation_deliver_touch_slot(&f, &cpu, 20.0f, 20.0f, 2u,
                                                   0u) == QS_OK);
            CHECK(f.last_touch_object == touch_a &&
                  f.active_touches[0] == 0u && f.active_touch == 0u);
            CHECK(qs_foundation_deliver_touch_slot(&f, &cpu, 20.0f, 20.0f, 0u,
                                                   99u) == QS_ERR_ARG);
        }

        /* First responder state. */
        sel_become = add_sel(&mem, 48, "becomeFirstResponder");
        sel_is_first = add_sel(&mem, 49, "isFirstResponder");
        sel_resign = add_sel(&mem, 50, "resignFirstResponder");
        CHECK(send0(&ob, &cpu, child, sel_become, QS_OBJC_MSG_SEND) == QS_OK &&
              cpu.r[0] == 1u);
        CHECK(f.first_responder == child);
        CHECK(send0(&ob, &cpu, child, sel_is_first, QS_OBJC_MSG_SEND) ==
              QS_OK && cpu.r[0] == 1u);
        CHECK(send0(&ob, &cpu, child, sel_resign, QS_OBJC_MSG_SEND) ==
              QS_OK && cpu.r[0] == 1u);
        CHECK(f.first_responder == 0u);

        /* performSelectorOnMainThread redirects to the guest method. */
        {
            uint32_t psel = add_sel(&mem, 71,
                "performSelectorOnMainThread:withObject:waitUntilDone:");
            uint32_t tsel = add_sel(&mem, 72, "timerFired:");
            qs_cpu_reset(&cpu);
            cpu.r[0] = child;
            cpu.r[1] = psel;
            cpu.r[2] = tsel;
            cpu.r[3] = 0x12345678u;
            cpu.r[13] = 0x24000u;
            w32(&mem, 0x24000u, 0u);
            CHECK(qs_objc_bridge_msg_send(&ob, &cpu, QS_OBJC_MSG_SEND) ==
                  QS_REDIRECT);
            CHECK(cpu.r[15] == 0x40002u && cpu.r[0] == child &&
                  cpu.r[1] == tsel && cpu.r[2] == 0x12345678u);
        }
        /* Timer: NSTimer factory stores target/selector/interval and the
         * host pump redirects to the guest target at/after the due time. */
        sel_timer_cls = add_sel(&mem, 51, timer_sel);
        qs_cpu_reset(&cpu);
        {
            double interval = 0.05;
            uint64_t bits;
            memcpy(&bits, &interval, sizeof bits);
            cpu.r[0] = cls_va(&reg, "NSTimer");
            cpu.r[1] = sel_timer_cls;
            cpu.r[2] = (uint32_t)bits;
            cpu.r[3] = (uint32_t)(bits >> 32);
            cpu.r[13] = 0x24000u;
            w32(&mem, 0x24000u, child);
            w32(&mem, 0x24004u, add_sel(&mem, 52, "timerFired:"));
            w32(&mem, 0x24008u, 0u);
            w32(&mem, 0x2400Cu, 0u);
        }
        CHECK(qs_objc_bridge_msg_send(&ob, &cpu, QS_OBJC_MSG_SEND) == QS_OK);
        timer = cpu.r[0];
        CHECK(timer != 0u);
        /* +timerWithTimeInterval:... returns an unscheduled timer: it must
         * not fire until it is added to a run loop. */
        CHECK(qs_foundation_pump_timers(&f, &cpu, 0u, 8u, &fired) == QS_OK);
        CHECK(fired == 0u);
        CHECK(qs_foundation_pump_timers(&f, &cpu, 100u, 8u, &fired) == QS_OK);
        CHECK(fired == 0u);
        CHECK(f.timer_fires == 0u);

        /* NSRunLoop: current runloop, add/remove/contains timers, run counts,
         * and runMode:beforeDate: pumping a due timer into a guest redirect. */
        {
            uint32_t rl, mode;
            rl = 0u;
            CHECK(send0(&ob, &cpu, cls_va(&reg, "NSRunLoop"),
                        add_sel(&mem, 53, "currentRunLoop"),
                        QS_OBJC_MSG_SEND) == QS_OK);
            rl = cpu.r[0];
            CHECK(rl != 0u);
            mode = qs_foundation_make_nsstring(&f, "NSDefaultRunLoopMode");
            CHECK(send2(&ob, &cpu, rl, add_sel(&mem, 54, "addTimer:forMode:"),
                        timer, mode) == QS_OK);
            CHECK(f.runloop_timers_added == 1u);
            CHECK(send1(&ob, &cpu, rl, add_sel(&mem, 55, "containsTimer:"),
                        timer) == QS_OK && cpu.r[0] == 1u);
            CHECK(send1(&ob, &cpu, rl, add_sel(&mem, 56, "removeTimer:"),
                        timer) == QS_OK);
            CHECK(f.runloop_timers_removed == 1u);
            CHECK(send1(&ob, &cpu, rl, add_sel(&mem, 55, "containsTimer:"),
                        timer) == QS_OK && cpu.r[0] == 0u);
            CHECK(send2(&ob, &cpu, rl, add_sel(&mem, 54, "addTimer:forMode:"),
                        timer, mode) == QS_OK);
            CHECK(send0(&ob, &cpu, rl, add_sel(&mem, 57, "run"),
                        QS_OBJC_MSG_SEND) == QS_OK);
            CHECK(f.runloop_runs == 1u && f.runloop_stopped == 0);
            f.now_ms = 200u;
            CHECK(send2(&ob, &cpu, rl,
                        add_sel(&mem, 58, "runMode:beforeDate:"), mode,
                        0u) == QS_REDIRECT);
            CHECK(f.runloop_runs == 2u);
            CHECK(cpu.r[15] == 0x40002u && cpu.r[0] == child);
            CHECK(f.runloop_stopped == 0);
            CHECK(f.timer_fires == 1u);
            /* The timer was created with repeats = NO, so it invalidates
             * itself when it fires and must not fire again. */
            CHECK(qs_foundation_pump_timers(&f, &cpu, 400u, 8u, &fired) ==
                  QS_OK && fired == 0u);
            /* A repeating timer fires again after its interval elapses. */
            sel_timer_cls = add_sel(&mem, 51, timer_sel);
            qs_cpu_reset(&cpu);
            {
                double interval = 0.05;
                uint64_t bits;
                memcpy(&bits, &interval, sizeof bits);
                cpu.r[0] = cls_va(&reg, "NSTimer");
                cpu.r[1] = add_sel(&mem, 59,
                    "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:");
                cpu.r[2] = (uint32_t)bits;
                cpu.r[3] = (uint32_t)(bits >> 32);
                cpu.r[13] = 0x24000u;
                w32(&mem, 0x24000u, child);
                w32(&mem, 0x24004u, add_sel(&mem, 52, "timerFired:"));
                w32(&mem, 0x24008u, 0u);
                w32(&mem, 0x2400Cu, 1u);
            }
            CHECK(qs_objc_bridge_msg_send(&ob, &cpu, QS_OBJC_MSG_SEND) == QS_OK);
            {
                uint32_t repeat_timer = cpu.r[0];
                CHECK(qs_foundation_pump_timers(&f, &cpu, 500u, 8u, &fired) ==
                      QS_REDIRECT && fired == 1u);
                CHECK(qs_foundation_pump_timers(&f, &cpu, 549u, 8u, &fired) ==
                      QS_OK && fired == 0u);
                CHECK(qs_foundation_pump_timers(&f, &cpu, 550u, 8u, &fired) ==
                      QS_REDIRECT && fired == 1u);
                CHECK(send0(&ob, &cpu, repeat_timer,
                            add_sel(&mem, 60, "invalidate"),
                            QS_OBJC_MSG_SEND) == QS_OK);
            }
            /* Interval 0 schedules the timer for the next run loop pass and
             * a non-repeating scheduled timer fires only once. */
            qs_cpu_reset(&cpu);
            cpu.r[0] = cls_va(&reg, "NSTimer");
            cpu.r[1] = add_sel(&mem, 59,
                "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:");
            cpu.r[2] = 0u;
            cpu.r[3] = 0u;
            cpu.r[13] = 0x24000u;
            w32(&mem, 0x24000u, child);
            w32(&mem, 0x24004u, add_sel(&mem, 52, "timerFired:"));
            w32(&mem, 0x24008u, 0u);
            w32(&mem, 0x2400Cu, 0u);
            CHECK(qs_objc_bridge_msg_send(&ob, &cpu, QS_OBJC_MSG_SEND) == QS_OK);
            CHECK(qs_foundation_pump_timers(&f, &cpu, 600u, 8u, &fired) ==
                  QS_REDIRECT && fired == 1u);
            CHECK(qs_foundation_pump_timers(&f, &cpu, 601u, 8u, &fired) ==
                  QS_OK && fired == 0u);
            qs_cpu_reset(&cpu);
            cpu.r[0] = rl;
            CHECK(qs_import_call(&ib, &mem, &cpu, "_CFRunLoopAddSource",
                                 0u) == QS_OK);
            CHECK(f.runloop_sources_changed == 1u);
            CHECK(qs_foundation_pending_runloop_sources(&f) == 1u);
            CHECK(qs_foundation_remove_runloop_source(&f, 0u) == QS_OK);
            CHECK(qs_foundation_add_runloop_source(
                      &f, 1, 0x5000u, "NSDefaultRunLoopMode") == QS_OK);
            CHECK(qs_foundation_pending_runloop_sources(&f) == 1u);
            qs_cpu_reset(&cpu);
            cpu.r[0] = rl;
            CHECK(send2(&ob, &cpu, rl, add_sel(&mem, 58, "runMode:beforeDate:"),
                        mode, 0u) == QS_OK);
            CHECK(cpu.r[0] == 1u && f.runloop_source_fires == 1u &&
                  f.sources[0].fires == 1u);
            CHECK(qs_foundation_remove_runloop_source(&f, 0x5000u) == QS_OK);
            CHECK(qs_foundation_pending_runloop_sources(&f) == 0u);
            qs_cpu_reset(&cpu);
            CHECK(qs_import_call(&ib, &mem, &cpu, "_CFRunLoopStop", 0) ==
                  QS_OK);
            CHECK(f.runloop_stopped == 1);
        }
    }

    /* Game Center offline completion blocks: class methods deliver an empty
     * array and nil error to the copied handler block on the next pump. */
    {
        uint32_t gk_cls, block = 0x24200u, desc = 0x24300u;
        uint32_t handler_invoke = 0x40004u;
        uint32_t before_copies = f.block_copy_count;
        uint32_t before_pending = f.pending_count;
        CHECK(qs_objc_ensure_host_class(&reg, &mem, &heap,
                                        "GKAchievement") == QS_OK);
        gk_cls = cls_va(&reg, "GKAchievement");
        w32(&mem, block, 0u);
        w32(&mem, block + 4u, 0u);
        w32(&mem, block + 8u, 0u);
        w32(&mem, block + 12u, handler_invoke);
        w32(&mem, block + 16u, desc);
        w32(&mem, desc + 4u, 24u);
        CHECK(send1(&ob, &cpu, gk_cls,
                    add_sel(&mem, 60, "loadAchievementsWithCompletionHandler:"),
                    block) == QS_OK);
        CHECK(f.block_copy_count == before_copies + 1u);
        CHECK(f.pending_count == before_pending + 1u);
        if (f.pending_count > 0u) {
            const QsPendingCallback *pcb =
                &f.pending[f.pending_count - 1u];
            CHECK(pcb->is_block == 1);
            CHECK(pcb->selector == handler_invoke);
            CHECK(pcb->arg0 != 0u && pcb->arg1 == 0u);
            {
                uint32_t fired = 0u;
                qs_cpu_reset(&cpu);
                CHECK(qs_foundation_pump_run_loop(&f, &cpu, 0u, 1u,
                                                  &fired) == QS_REDIRECT);
                CHECK(fired == 1u);
                CHECK(cpu.r[15] == (handler_invoke & ~1u));
                CHECK(cpu.r[0] == pcb->target);
                CHECK(cpu.r[1] == pcb->arg0);
                CHECK(cpu.r[2] == 0u);
            }
        }
    }

    /* GKPlayer loadPlayersForIdentifiers:withCompletionHandler: has the block
     * as its second argument and copies a stack block. */
    {
        uint32_t gkp_cls, block = 0x24400u, desc = 0x24500u;
        uint32_t handler_invoke = 0x40008u;
        uint32_t before_copies = f.block_copy_count;
        uint32_t before_pending = f.pending_count;
        CHECK(qs_objc_ensure_host_class(&reg, &mem, &heap,
                                        "GKPlayer") == QS_OK);
        gkp_cls = cls_va(&reg, "GKPlayer");
        w32(&mem, block, 0u);
        w32(&mem, block + 4u, 0u);
        w32(&mem, block + 8u, 0u);
        w32(&mem, block + 12u, handler_invoke);
        w32(&mem, block + 16u, desc);
        w32(&mem, desc + 4u, 24u);
        CHECK(send2(&ob, &cpu, gkp_cls,
                    add_sel(&mem, 61, "loadPlayersForIdentifiers:withCompletionHandler:"),
                    0x24600u, block) == QS_OK);
        CHECK(f.block_copy_count == before_copies + 1u);
        CHECK(f.pending_count == before_pending + 1u);
        if (f.pending_count > 0u) {
            const QsPendingCallback *pcb =
                &f.pending[f.pending_count - 1u];
            CHECK(pcb->is_block == 1);
            CHECK(pcb->selector == handler_invoke);
            CHECK(pcb->arg0 != 0u && pcb->arg1 == 0u);
        }
    }

    /* AdSupport / iAd / CoreTelephony minimal shims. */
    {
        uint32_t cls, mgr, uuid, adc, ct;
        CHECK(qs_objc_ensure_host_class(&reg, &mem, &heap,
                                        "ASIdentifierManager") == QS_OK);
        cls = cls_va(&reg, "ASIdentifierManager");
        CHECK(send0(&ob, &cpu, cls, add_sel(&mem, 70, "sharedManager"),
                    QS_OBJC_MSG_SEND) == QS_OK);
        mgr = cpu.r[0];
        CHECK(mgr != 0u);
        CHECK(mgr == f.as_identifier_manager);
        CHECK(send0(&ob, &cpu, mgr,
                    add_sel(&mem, 71, "isAdvertisingTrackingEnabled"),
                    QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(cpu.r[0] == 0u);
        CHECK(send0(&ob, &cpu, mgr, add_sel(&mem, 72, "advertisingIdentifier"),
                    QS_OBJC_MSG_SEND) == QS_OK);
        uuid = cpu.r[0];
        CHECK(uuid != 0u);
        CHECK(send0(&ob, &cpu, uuid, add_sel(&mem, 73, "UUIDString"),
                    QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(read_str(&f, cpu.r[0], buf, sizeof buf) == QS_OK);
        CHECK(strlen(buf) == 36u);
        CHECK(send0(&ob, &cpu, cls, add_sel(&mem, 70, "sharedManager"),
                    QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(cpu.r[0] == mgr);
        CHECK(qs_objc_ensure_host_class(&reg, &mem, &heap,
                                        "ADClient") == QS_OK);
        cls = cls_va(&reg, "ADClient");
        CHECK(send0(&ob, &cpu, cls, add_sel(&mem, 74, "sharedClient"),
                    QS_OBJC_MSG_SEND) == QS_OK);
        adc = cpu.r[0];
        CHECK(adc != 0u);
        CHECK(adc == f.ad_client);
        CHECK(send0(&ob, &cpu, adc,
                    add_sel(&mem, 77,
                            "determineAppInstallationAttributionWithCompletionHandler:"),
                    QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(cpu.r[0] == 0u);
        CHECK(qs_objc_ensure_host_class(&reg, &mem, &heap,
                                        "CTTelephonyNetworkInfo") == QS_OK);
        cls = cls_va(&reg, "CTTelephonyNetworkInfo");
        CHECK(send0(&ob, &cpu, cls, add_sel(&mem, 75, "new"),
                    QS_OBJC_MSG_SEND) == QS_OK);
        ct = cpu.r[0];
        CHECK(ct != 0u);
        CHECK(send0(&ob, &cpu, ct,
                    add_sel(&mem, 76, "subscriberCellularProvider"),
                    QS_OBJC_MSG_SEND) == QS_OK);
        CHECK(cpu.r[0] == 0u);
    }

    /* EAGLContext: drawable storage hook and presentRenderbuffer counting. */
    {
        uint32_t ctx_cls, ctx, before_presents;
        CHECK(qs_objc_ensure_host_class(&reg, &mem, &heap,
                                        "EAGLContext") == QS_OK);
        ctx_cls = cls_va(&reg, "EAGLContext");
        CHECK(send0(&ob, &cpu, ctx_cls, add_sel(&mem, 78, "new"),
                    QS_OBJC_MSG_SEND) == QS_OK);
        ctx = cpu.r[0];
        CHECK(ctx != 0u);
        qs_foundation_set_drawable_storage(&f, eagl_storage_hook, NULL);
        CHECK(send2(&ob, &cpu, ctx,
                    add_sel(&mem, 79, "renderbufferStorage:fromDrawable:"),
                    0x8D41u, 0x24700u) == QS_OK);
        CHECK(cpu.r[0] == 1u);
        CHECK(g_eagl_storage_calls == 1);
        CHECK(g_eagl_storage_target == 0x8D41u);
        before_presents = f.present_calls;
        CHECK(send1(&ob, &cpu, ctx,
                    add_sel(&mem, 80, "presentRenderbuffer:"),
                    0x8D41u) == QS_OK);
        CHECK(cpu.r[0] == 1u);
        CHECK(f.present_calls == before_presents + 1u);
        qs_foundation_set_drawable_storage(&f, NULL, NULL);
        CHECK(send2(&ob, &cpu, ctx,
                    add_sel(&mem, 79, "renderbufferStorage:fromDrawable:"),
                    0x8D41u, 0x24700u) == QS_OK);
        CHECK(g_eagl_storage_calls == 1);
    }

    /* No game data touched; destroy cleanly. */
    qs_foundation_destroy(&f);
    qs_vfs_destroy(&vfs);
    qs_import_destroy(&ib);
    qs_objc_destroy(&reg);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
    (void)st;
    (void)ustr1;
    (void)ustr2;
    (void)ui_dev_va;
    printf("qs_foundation_tests: %d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
