/* Synthetic tests for the C runtime offline-service / Security / device-profile
 * shims. */
#include "qs_services.h"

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

static int call(QsImportBridge *ib, QsGuestMemory *mem, QsCpu *cpu,
                const char *name) {
    return qs_import_call(ib, mem, cpu, name, 0);
}

static void wstr(QsGuestMemory *mem, uint32_t addr, const char *s) {
    CHECK(qs_mem_write(mem, addr, s, (uint32_t)strlen(s) + 1u) == QS_OK);
}

static void rstr(QsGuestMemory *mem, uint32_t addr, char *out, uint32_t cap) {
    uint32_t i;
    memset(out, 0, cap);
    for (i = 0u; i + 1u < cap; i++) {
        uint32_t ch = 0u;
        if (qs_mem_read8(mem, addr + i, &ch) != QS_OK || ch == 0u) {
            break;
        }
        out[i] = (char)ch;
    }
}

int main(void) {
    QsGuestMemory mem;
    QsImportBridge ib;
    QsServices s;
    QsCpu cpu;
    char buf[256];
    uint32_t out, len, v;
    uint64_t v64;

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x10000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "svc") == QS_OK);
    CHECK(qs_import_init(&ib) == QS_OK);
    qs_services_init(&s);
    CHECK(qs_services_register_imports(&ib, &s) == QS_OK);

    /* Network calls fail fast. */
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_socket") == QS_OK &&
          cpu.r[0] == 0xFFFFFFFFu);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_connect") == QS_OK &&
          cpu.r[0] == 0xFFFFFFFFu);
    CHECK(s.network_failures == 2u);

    /* getaddrinfo: EAI_NONAME + NULL result pointer. */
    CHECK(qs_mem_write32(&mem, 0x20000u, 0xDEADBEEFu) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[3] = 0x20000u;
    CHECK(call(&ib, &mem, &cpu, "_getaddrinfo") == QS_OK && cpu.r[0] == 8u);
    CHECK(qs_mem_read32(&mem, 0x20000u, &out) == QS_OK && out == 0u);

    /* Security keychain. */
    CHECK(qs_mem_write32(&mem, 0x20004u, 0x11111111u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[1] = 0x20004u;
    CHECK(call(&ib, &mem, &cpu, "_SecItemCopyMatching") == QS_OK);
    CHECK((int32_t)cpu.r[0] == -25300);
    CHECK(qs_mem_read32(&mem, 0x20004u, &out) == QS_OK && out == 0u);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_SecItemAdd") == QS_OK && cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_SecItemDelete") == QS_OK && cpu.r[0] == 0u);

    /* Device identity. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20100u;
    cpu.r[1] = 32u;
    CHECK(call(&ib, &mem, &cpu, "_gethostname") == QS_OK && cpu.r[0] == 0u);
    rstr(&mem, 0x20100u, buf, sizeof buf);
    CHECK(strcmp(buf, "quarkstar") == 0);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_uname") == QS_OK && cpu.r[0] == 0u);
    CHECK(call(&ib, &mem, &cpu, "_uname") == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20200u;
    CHECK(call(&ib, &mem, &cpu, "_uname") == QS_OK);
    rstr(&mem, 0x20200u, buf, sizeof buf);
    CHECK(strcmp(buf, "iPhone") == 0);
    rstr(&mem, 0x20200u + 4u * 256u, buf, sizeof buf);
    CHECK(strcmp(buf, "iPhone5,1") == 0);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_sysconf") == QS_OK && cpu.r[0] == 4096u);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_getgid") == QS_OK && cpu.r[0] == 20u);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_getegid") == QS_OK && cpu.r[0] == 20u);

    /* sysctl: string, u32, u64, optional, size query. */
    wstr(&mem, 0x20300u, "hw.machine");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20300u;
    CHECK(call(&ib, &mem, &cpu, "_sysctlbyname") == QS_OK && cpu.r[0] == 0u);
    CHECK(qs_mem_read32(&mem, 0x20304u, &len) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20300u;
    cpu.r[1] = 0x20400u;
    cpu.r[2] = 0x20440u;
    CHECK(qs_mem_write32(&mem, 0x20440u, 32u) == QS_OK);
    CHECK(call(&ib, &mem, &cpu, "_sysctlbyname") == QS_OK && cpu.r[0] == 0u);
    rstr(&mem, 0x20400u, buf, sizeof buf);
    CHECK(strcmp(buf, "iPhone5,1") == 0);

    wstr(&mem, 0x20300u, "hw.ncpu");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20300u;
    cpu.r[1] = 0x20400u;
    cpu.r[2] = 0x20440u;
    CHECK(qs_mem_write32(&mem, 0x20440u, 4u) == QS_OK);
    CHECK(call(&ib, &mem, &cpu, "_sysctlbyname") == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20400u, &v) == QS_OK && v == 2u);

    wstr(&mem, 0x20300u, "hw.memsize");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20300u;
    cpu.r[1] = 0x20400u;
    cpu.r[2] = 0x20440u;
    CHECK(qs_mem_write32(&mem, 0x20440u, 8u) == QS_OK);
    CHECK(call(&ib, &mem, &cpu, "_sysctlbyname") == QS_OK);
    CHECK(qs_mem_read(&mem, 0x20400u, &v64, 8u) == QS_OK &&
          v64 == 0x40000000ull);

    wstr(&mem, 0x20300u, "hw.optional.armv7");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20300u;
    cpu.r[1] = 0x20400u;
    cpu.r[2] = 0x20440u;
    CHECK(qs_mem_write32(&mem, 0x20440u, 4u) == QS_OK);
    CHECK(call(&ib, &mem, &cpu, "_sysctlbyname") == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20400u, &v) == QS_OK && v == 0u);

    qs_import_destroy(&ib);
    qs_mem_destroy(&mem);
    printf("qs_services_tests: %d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
