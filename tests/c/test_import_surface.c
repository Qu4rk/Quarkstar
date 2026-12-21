/* Integration test: all C runtime shim modules register on one import bridge
 * without collisions, and representative imports from every Phase 5 layer
 * resolve. Synthetic memory only; no game data. */
#include "qs_audio.h"
#include "qs_cxx.h"
#include "qs_foundation.h"
#include "qs_gcd.h"
#include "qs_gles.h"
#include "qs_libc.h"
#include "qs_services.h"
#include "qs_platform_extra.h"
#include "qs_sjlj.h"
#include "qs_vfs.h"

#include <stdio.h>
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

int main(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsVfs vfs;
    QsDispatch dispatch;
    QsObjcRegistry reg;
    QsObjcBridge bridge;
    QsFoundation foundation;
    QsCxx cxx;
    QsLibc lc;
    QsGcd gcd;
    QsServices services;
    QsGles gles;
    QsAudio audio;
    QsSjLjManager sjlj;
    QsImportBridge ib;
    const char *required[] = {
        /* core */
        "_memset", "_memcpy", "_memmove",
        /* ObjC runtime */
        "_objc_msgSend", "_objc_msgSendSuper2", "_objc_msgSend_stret",
        "_objc_getClass", "_objc_autoreleasePoolPush",
        /* C++ / libstdc++ */
        "__ZNSsC1EPKcRKSaIcE", "__Znwm", "__ZdlPv",
        "__ZNSi10_M_extractIfEERSiRT_", "__ZNSo9_M_insertImEERSoT_",
        "__Unwind_SjLj_Register", "__Unwind_SjLj_Resume", "___cxa_throw",
        "_setjmp", "_longjmp", "__Block_copy", "__Block_release",
        "_ABAddressBookGetAuthorizationStatus", "_SCNetworkReachabilityGetFlags",
        /* libc / POSIX */
        "_malloc", "_free", "_realloc", "_strlen", "_strcmp", "_strtol",
        "_fopen", "_fread", "_fwrite", "_open", "_read", "_write",
        "_gettimeofday", "_clock_gettime", "_pthread_key_create",
        "_setenv", "_getenv",
        /* GCD */
        "_dispatch_async", "_dispatch_sync", "_dispatch_once",
        "_dispatch_after", "_dispatch_group_create", "_OSAtomicAdd32",
        /* Foundation / CF / UIKit */
        "_CFUUIDCreate", "_CFBundleGetMainBundle", "_NSLog",
        "_NSClassFromString", "_UIApplicationMain", "_CGRectGetWidth",
        "_CFStringGetCString", "_CFRelease",
        /* offline services / Security / device */
        "_SecItemCopyMatching", "_SecItemAdd", "_socket", "_connect",
        "_getaddrinfo", "_sysctlbyname", "_uname", "_gethostname",
        /* math */ "_sqrtf", "_sqrt", "_sinf", "_sinf", "_cosf",
        "_tanf", "_powf", "_atan2f", "_fmodf", "_fabsf", "_floorf",
        "_ceilf", "_asinf", "_acosf", "_expf", "_logf",
        /* extended libc / compiler-rt / pthread / math / wide */
        "___divsi3", "___udivsi3", "___modsi3", "___umodsi3",
        "___divdi3", "___floatundidf", "___fixdfdi", "___assert_rtn",
        "___maskrune", "___tolower", "_sprintf", "_snprintf", "_printf",
        "_sscanf", "_strtod", "_atof", "_cos", "_sin", "_fabs", "_pow",
        "_fmax", "_fmin", "_localtime", "_strftime", "_opendir",
        "_readdir", "_closedir", "_stat", "_qsort", "_bsearch",
        "_wcslen", "_wmemcmp", "_pthread_join", "_pthread_getname_np",
        "_mach_thread_self", "_setlocale", "_strncasecmp",
        /* GLES 2.0 / EAGL */
        "_glGetString", "_glCreateShader", "_glShaderSource",
        "_glCompileShader", "_glCreateProgram", "_glLinkProgram",
        "_glUseProgram", "_glGenTextures", "_glBindTexture",
        "_glTexImage2D", "_glCompressedTexImage2D", "_glGenBuffers",
        "_glBufferData", "_glDrawArrays", "_glDrawElements",
        "_glReadPixels", "_glCheckFramebufferStatusOES",
        /* AudioToolbox / AudioSession / AudioUnit */
        "_AudioComponentFindNext", "_AudioComponentInstanceNew",
        "_AudioComponentInstanceDispose", "_AudioUnitSetProperty",
        "_AudioUnitInitialize", "_AudioUnitUninitialize",
        "_AudioOutputUnitStart", "_AudioOutputUnitStop",
        "_AudioSessionInitialize", "_AudioSessionSetActive",
        "_AudioSessionGetProperty", "_AudioSessionSetProperty",
    };
    uint32_t i, before;

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x10000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "surface") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    CHECK(qs_vfs_init(&vfs, ".", NULL) == QS_OK);
    CHECK(qs_dispatch_init(&dispatch) == QS_OK);
    CHECK(qs_import_init(&ib) == QS_OK);
    memset(&reg, 0, sizeof reg);
    qs_objc_bridge_init(&bridge, &reg, &mem, &heap);
    CHECK(qs_foundation_init(&foundation, &bridge, &reg, &mem, &heap, &vfs,
                             NULL) == QS_OK);
    qs_cxx_init(&cxx, &mem, &heap);
    CHECK(qs_libc_init(&lc, &mem, &heap, &vfs) == QS_OK);
    CHECK(qs_gcd_init(&gcd, &mem, &heap, &dispatch) == QS_OK);
    qs_services_init(&services);
    qs_gles_init(&gles, &mem, &heap);
    qs_audio_init(&audio, &mem, &heap);
    qs_sjlj_init(&sjlj);

    before = ib.count;
    CHECK(qs_core_imports_register(&ib) == QS_OK);
    CHECK(qs_objc_bridge_register(&ib, &bridge) == QS_OK);
    CHECK(qs_cxx_register(&ib, &cxx) == QS_OK);
    CHECK(qs_sjlj_register_imports(&ib, &sjlj) == QS_OK);
    CHECK(qs_foundation_register_imports(&ib, &foundation) == QS_OK);
    CHECK(qs_libc_register_imports(&ib, &lc) == QS_OK);
    CHECK(qs_gcd_register_imports(&ib, &gcd) == QS_OK);
    CHECK(qs_services_register_imports(&ib, &services) == QS_OK);
    CHECK(qs_platform_register_extra(&ib, &foundation, &lc) == QS_OK);
    CHECK(qs_gles_register_imports(&ib, &gles) == QS_OK);
    CHECK(qs_audio_register_imports(&ib, &audio) == QS_OK);
    CHECK(ib.count >= 924u);

    for (i = 0u; i < sizeof required / sizeof required[0]; i++) {
        if (qs_import_find(&ib, required[i]) < 0) {
            fprintf(stderr, "missing import: %s\n", required[i]);
            failures++;
        }
        checks++;
    }

    /* Spot-check shims through the combined bridge. */
    {
        QsCpu cpu;
        uint32_t pred = 0x20000u;
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0x40u;
        CHECK(qs_import_call(&ib, &mem, &cpu, "_malloc", 0u) == QS_OK);
        CHECK(cpu.r[0] != 0u);
        CHECK(qs_mem_write32(&mem, pred, 0u) == QS_OK);
        qs_cpu_reset(&cpu);
        cpu.r[0] = pred;
        CHECK(qs_import_call(&ib, &mem, &cpu, "_SecItemCopyMatching", 0u) ==
              QS_OK);
        CHECK((int32_t)cpu.r[0] == -25300);

        /* setjmp / longjmp guest roundtrip. */
        /* math shims: float bits in r0, double in r0:r1. */
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0x40800000u; /* 4.0f */
        CHECK(qs_import_call(&ib, &mem, &cpu, "_sqrtf", 0u) == QS_OK);
        CHECK(cpu.r[0] == 0x40000000u); /* 2.0f */
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0u;
        CHECK(qs_import_call(&ib, &mem, &cpu, "_sinf", 0u) == QS_OK);
        CHECK(cpu.r[0] == 0u);
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0xBF800000u; /* -1.0f */
        CHECK(qs_import_call(&ib, &mem, &cpu, "_floorf", 0u) == QS_OK);
        CHECK(cpu.r[0] == 0xBF800000u);
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0xFF800000u; /* -1.0f bits for asinf -> default quiet NaN */
        CHECK(qs_import_call(&ib, &mem, &cpu, "_asinf", 0u) == QS_OK);
        CHECK((cpu.r[0] & 0x7FC00000u) == 0x7FC00000u);
        CHECK((cpu.r[0] & 0x80000000u) == 0u);
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0u; /* 9.0 double low word */
        cpu.r[1] = 0x40220000u; /* 9.0 double high word */
        CHECK(qs_import_call(&ib, &mem, &cpu, "_sqrt", 0u) == QS_OK);
        CHECK(cpu.r[0] == 0u && cpu.r[1] == 0x40080000u); /* 3.0 */

        qs_cpu_reset(&cpu);
        cpu.r[0] = 0x20020u;
        cpu.r[4] = 0x11111111u;
        cpu.r[5] = 0x22222222u;
        cpu.r[11] = 0xBBBBBBBBu;
        cpu.r[13] = 0x6FFFF800u;
        cpu.r[14] = 0x8001u;
        cpu.n = 1u;
        cpu.z = 0u;
        cpu.c = 1u;
        cpu.v = 0u;
        CHECK(qs_import_call(&ib, &mem, &cpu, "_setjmp", 0u) == QS_OK);
        CHECK(cpu.r[0] == 0u);
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0x20020u;
        cpu.r[1] = 0u; /* longjmp value 0 becomes 1 */
        CHECK(qs_import_call(&ib, &mem, &cpu, "_longjmp", 0u) ==
              QS_REDIRECT);
        CHECK(cpu.r[0] == 1u);
        CHECK(cpu.r[4] == 0x11111111u && cpu.r[5] == 0x22222222u);
        CHECK(cpu.r[11] == 0xBBBBBBBBu);
        CHECK(cpu.r[13] == 0x6FFFF800u);
        CHECK(cpu.r[15] == 0x8000u);
        CHECK(cpu.n == 1u && cpu.c == 1u && cpu.z == 0u && cpu.v == 0u);

        /* Block copy/release: stack block is copied; global passes through. */
        {
            uint32_t block = 0x20080u, desc = 0x20100u, copy = 0u, flags = 0u;
            uint8_t before[32], after[32];
            memset(before, 0x5A, sizeof before);
            memset(before + 4u, 0, 4u);
            memcpy(before + 16u, &desc, 4u);
            CHECK(qs_mem_write(&mem, block, before, sizeof before) == QS_OK);
            CHECK(qs_mem_write32(&mem, block + 4u, 0u) == QS_OK);
            CHECK(qs_mem_write32(&mem, block + 16u, desc) == QS_OK);
            CHECK(qs_mem_write32(&mem, desc + 4u, 32u) == QS_OK);
            qs_cpu_reset(&cpu);
            cpu.r[0] = block;
            CHECK(qs_import_call(&ib, &mem, &cpu, "__Block_copy", 0u) == QS_OK);
            copy = cpu.r[0];
            CHECK(copy != 0u && copy != block);
            CHECK(qs_mem_read32(&mem, copy + 4u, &flags) == QS_OK);
            CHECK((flags & 0x01000000u) != 0u);
            CHECK(qs_mem_read(&mem, copy, after, sizeof after) == QS_OK);
            memcpy(before + 4u, &flags, 4u);
            CHECK(memcmp(before, after, sizeof before) == 0);
            qs_cpu_reset(&cpu);
            cpu.r[0] = copy;
            CHECK(qs_import_call(&ib, &mem, &cpu, "__Block_release", 0u) ==
                  QS_OK);
            CHECK(qs_mem_write32(&mem, block + 4u, 0x10000000u) == QS_OK);
            qs_cpu_reset(&cpu);
            cpu.r[0] = block;
            CHECK(qs_import_call(&ib, &mem, &cpu, "__Block_copy", 0u) == QS_OK);
            CHECK(cpu.r[0] == block);
        }

        /* AddressBook denied offline. */
        qs_cpu_reset(&cpu);
        CHECK(qs_import_call(&ib, &mem, &cpu,
                             "_ABAddressBookGetAuthorizationStatus", 0u) ==
              QS_OK);
        CHECK(cpu.r[0] == 2u);
        qs_cpu_reset(&cpu);
        CHECK(qs_import_call(&ib, &mem, &cpu, "_ABAddressBookCreate", 0u) ==
              QS_OK);
        CHECK(cpu.r[0] == 0u);
    }

        /* Extended platform shims: CG transform ABI, inet_pton, random. */
        {
            static const float tx = 12.5f, ty = -7.25f;
            uint32_t bits[2];
            uint32_t a = 0u, b = 0u, c = 0u, d = 0u, ox = 0u, oy = 0u;
            float fa, fb, fc, fd, fox, foy;
            bits[0] = 0u; bits[1] = 0u;
            memcpy(&bits[0], &tx, 4u);
            memcpy(&bits[1], &ty, 4u);
            QsCpu pcpu;
            qs_cpu_reset(&pcpu);
            CHECK(qs_import_find(&ib, "_CGAffineTransformMakeTranslation") >= 0);
            CHECK(qs_import_find(&ib, "_CGContextAddArc") >= 0);
            CHECK(qs_import_find(&ib, "_CFHTTPMessageCopyVersion") >= 0);
            qs_cpu_reset(&pcpu);
            pcpu.r[0] = 0x20200u;
            pcpu.r[1] = bits[0];
            pcpu.r[2] = bits[1];
            CHECK(qs_import_call(&ib, &mem, &pcpu,
                                 "_CGAffineTransformMakeTranslation", 0u) ==
                  QS_OK);
            CHECK(qs_mem_read32(&mem, 0x20200u, &a) == QS_OK);
            CHECK(qs_mem_read32(&mem, 0x20204u, &b) == QS_OK);
            CHECK(qs_mem_read32(&mem, 0x20208u, &c) == QS_OK);
            CHECK(qs_mem_read32(&mem, 0x2020Cu, &d) == QS_OK);
            CHECK(qs_mem_read32(&mem, 0x20210u, &ox) == QS_OK);
            CHECK(qs_mem_read32(&mem, 0x20214u, &oy) == QS_OK);
            memcpy(&fa, &a, 4u);
            memcpy(&fb, &b, 4u);
            memcpy(&fc, &c, 4u);
            memcpy(&fd, &d, 4u);
            memcpy(&fox, &ox, 4u);
            memcpy(&foy, &oy, 4u);
            CHECK(fa == 1.0f && fb == 0.0f && fc == 0.0f && fd == 1.0f);
            CHECK(fox == tx && foy == ty);
            {
                uint32_t ip = 0u;
                CHECK(qs_mem_write(&mem, 0x20400u, "10.0.0.5", 9u) == QS_OK);
                qs_cpu_reset(&pcpu);
                pcpu.r[0] = 2u;
                pcpu.r[1] = 0x20400u;
                pcpu.r[2] = 0x20410u;
                CHECK(qs_import_call(&ib, &mem, &pcpu, "_inet_pton", 0u) ==
                      QS_OK);
                CHECK(pcpu.r[0] == 1u);
                CHECK(qs_mem_read32(&mem, 0x20410u, &ip) == QS_OK);
                CHECK(ip == 0x0500000Au);
            }
            {
                uint32_t r1v, r2v;
                qs_cpu_reset(&pcpu);
                CHECK(qs_import_call(&ib, &mem, &pcpu, "_random", 0u) ==
                      QS_OK);
                r1v = pcpu.r[0];
                CHECK(qs_import_call(&ib, &mem, &pcpu, "_random", 0u) ==
                      QS_OK);
                r2v = pcpu.r[0];
                CHECK(r1v != r2v && (r1v & 0xFFFF8000u) == 0u);
            }
        }

    (void)before;
    {
        uint32_t total = ib.count;
        qs_audio_destroy(&audio);
        qs_gles_destroy(&gles);
        qs_gcd_destroy(&gcd);
    qs_libc_destroy(&lc);
    qs_cxx_destroy(&cxx);
    qs_foundation_destroy(&foundation);
    qs_import_destroy(&ib);
    qs_dispatch_destroy(&dispatch);
    qs_objc_destroy(&reg);
    qs_vfs_destroy(&vfs);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
        printf("qs_import_surface_tests: %u imports, %d checks, %d failure(s)\n",
               total, checks, failures);
    }
    return failures == 0 ? 0 : 1;
}
