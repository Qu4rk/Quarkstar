/* Synthetic tests for the C runtime guest libc / Darwin / POSIX shim layer.
 * No game data. */
#include "qs_libc.h"
#include "qs_threads.h"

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

static int call(QsImportBridge *ib, QsGuestMemory *mem, QsCpu *cpu,
                const char *name) {
    return qs_import_call(ib, mem, cpu, name, 0);
}

static QsGuestMemory *g_cmp_mem = NULL;
static int g_cmp_calls = 0;

static int test_cmp_invoke(void *user, QsCpu *cpu, uint32_t entry,
                           const uint32_t *args, uint32_t nargs,
                           uint32_t *result) {
    int32_t a = 0, b = 0;
    (void)user;
    (void)cpu;
    if (entry != 0xC0FFEEu || nargs != 2u) {
        return QS_ERR_ARG;
    }
    (void)qs_mem_read32(g_cmp_mem, args[0], (uint32_t *)&a);
    (void)qs_mem_read32(g_cmp_mem, args[1], (uint32_t *)&b);
    g_cmp_calls++;
    *result = (uint32_t)(a < b ? -1 : (a > b ? 1 : 0));
    return QS_OK;
}

int main(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsVfs vfs;
    QsLibc lc;
    QsImportBridge ib;
    QsCpu cpu;
    char buf[256];
    uint32_t a, b, c, p, p2, f, n, k, out;
    uint8_t data[16];

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x10000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "libc") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    CHECK(qs_vfs_init(&vfs, ".", NULL) == QS_OK);
    CHECK(qs_libc_init(&lc, &mem, &heap, &vfs) == QS_OK);
    CHECK(qs_import_init(&ib) == QS_OK);
    CHECK(qs_core_imports_register(&ib) == QS_OK);
    CHECK(qs_libc_register_imports(&ib, &lc) == QS_OK);

    /* malloc/calloc/realloc/free. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 16u;
    CHECK(call(&ib, &mem, &cpu, "_malloc") == QS_OK);
    p = cpu.r[0];
    CHECK(p != 0u);
    CHECK(qs_mem_write32(&mem, p, 0x11223344u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 4u;
    cpu.r[1] = 8u;
    CHECK(call(&ib, &mem, &cpu, "_calloc") == QS_OK);
    c = cpu.r[0];
    CHECK(c != 0u);
    CHECK(qs_mem_read32(&mem, c, &out) == QS_OK && out == 0u);
    CHECK(qs_mem_read32(&mem, c + 28u, &out) == QS_OK && out == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = p;
    cpu.r[1] = 32u;
    CHECK(call(&ib, &mem, &cpu, "_realloc") == QS_OK);
    p2 = cpu.r[0];
    CHECK(p2 != 0u && p2 != p);
    CHECK(qs_mem_read32(&mem, p2, &out) == QS_OK && out == 0x11223344u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = p2;
    CHECK(call(&ib, &mem, &cpu, "_free") == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = c;
    CHECK(call(&ib, &mem, &cpu, "_free") == QS_OK);

    /* Strings. */
    wstr(&mem, 0x20000u, "hello");
    wstr(&mem, 0x20010u, "world");
    wstr(&mem, 0x20020u, "lo");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20000u;
    CHECK(call(&ib, &mem, &cpu, "_strlen") == QS_OK && cpu.r[0] == 5u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20000u;
    cpu.r[1] = 0x20010u;
    CHECK(call(&ib, &mem, &cpu, "_strcmp") == QS_OK);
    CHECK((int32_t)cpu.r[0] < 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20000u;
    cpu.r[1] = 0x20020u;
    cpu.r[2] = 2u;
    CHECK(call(&ib, &mem, &cpu, "_strncmp") == QS_OK);
    CHECK((int32_t)cpu.r[0] != 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20100u;
    cpu.r[1] = 0x20000u;
    CHECK(call(&ib, &mem, &cpu, "_strcpy") == QS_OK && cpu.r[0] == 0x20100u);
    rstr(&mem, 0x20100u, buf, sizeof buf);
    CHECK(strcmp(buf, "hello") == 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20100u;
    cpu.r[1] = 0x20010u;
    CHECK(call(&ib, &mem, &cpu, "_strcat") == QS_OK);
    rstr(&mem, 0x20100u, buf, sizeof buf);
    CHECK(strcmp(buf, "helloworld") == 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20000u;
    cpu.r[1] = 'l';
    CHECK(call(&ib, &mem, &cpu, "_strchr") == QS_OK && cpu.r[0] == 0x20002u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20000u;
    cpu.r[1] = 0x20020u;
    CHECK(call(&ib, &mem, &cpu, "_strstr") == QS_OK && cpu.r[0] == 0x20003u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20000u;
    CHECK(call(&ib, &mem, &cpu, "_strdup") == QS_OK);
    p = cpu.r[0];
    CHECK(p != 0u);
    rstr(&mem, p, buf, sizeof buf);
    CHECK(strcmp(buf, "hello") == 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = p;
    cpu.r[1] = 3u;
    CHECK(call(&ib, &mem, &cpu, "_bzero") == QS_OK);
    rstr(&mem, p, buf, sizeof buf);
    CHECK(buf[0] == '\0');
    /* strncpy padding. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20200u;
    cpu.r[1] = 0x20020u;
    cpu.r[2] = 5u;
    CHECK(call(&ib, &mem, &cpu, "_strncpy") == QS_OK);
    rstr(&mem, 0x20200u, buf, sizeof buf);
    CHECK(strcmp(buf, "lo") == 0 && buf[4] == '\0');
    /* case-insensitive compare. */
    wstr(&mem, 0x20300u, "HeLLo");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20300u;
    cpu.r[1] = 0x20000u;
    CHECK(call(&ib, &mem, &cpu, "_strcasecmp") == QS_OK && cpu.r[0] == 0u);

    /* strtol / atoi / abs. */
    wstr(&mem, 0x20400u, "  -42xyz");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20400u;
    cpu.r[1] = 0x20500u;
    cpu.r[2] = 10u;
    CHECK(call(&ib, &mem, &cpu, "_strtol") == QS_OK);
    CHECK((int32_t)cpu.r[0] == -42);
    CHECK(qs_mem_read32(&mem, 0x20500u, &out) == QS_OK);
    CHECK(out == 0x20405u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0xFFFFFFCEu;
    CHECK(call(&ib, &mem, &cpu, "_abs") == QS_OK && cpu.r[0] == 50u);

    /* Deterministic rand / arc4random. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 1u;
    CHECK(call(&ib, &mem, &cpu, "_srand") == QS_OK);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_rand") == QS_OK);
    a = cpu.r[0];
    qs_cpu_reset(&cpu);
    cpu.r[0] = 1u;
    CHECK(call(&ib, &mem, &cpu, "_srand") == QS_OK);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_rand") == QS_OK);
    CHECK(cpu.r[0] == a);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 10u;
    CHECK(call(&ib, &mem, &cpu, "_arc4random_uniform") == QS_OK);
    CHECK(cpu.r[0] < 10u);

    /* Environment. */
    wstr(&mem, 0x20600u, "QS_TEST");
    wstr(&mem, 0x20620u, "value1");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20600u;
    cpu.r[1] = 0x20620u;
    cpu.r[2] = 1u;
    CHECK(call(&ib, &mem, &cpu, "_setenv") == QS_OK && cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20600u;
    CHECK(call(&ib, &mem, &cpu, "_getenv") == QS_OK && cpu.r[0] != 0u);
    rstr(&mem, cpu.r[0], buf, sizeof buf);
    CHECK(strcmp(buf, "value1") == 0);
    wstr(&mem, 0x20620u, "value2");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20600u;
    cpu.r[1] = 0x20620u;
    cpu.r[2] = 1u;
    CHECK(call(&ib, &mem, &cpu, "_setenv") == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20600u;
    CHECK(call(&ib, &mem, &cpu, "_getenv") == QS_OK);
    rstr(&mem, cpu.r[0], buf, sizeof buf);
    CHECK(strcmp(buf, "value2") == 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20600u;
    CHECK(call(&ib, &mem, &cpu, "_unsetenv") == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20600u;
    CHECK(call(&ib, &mem, &cpu, "_getenv") == QS_OK && cpu.r[0] == 0u);

    /* Clock: deterministic wall + advancing monotonic. */
    qs_libc_set_wall_us(&lc, 1700000000000000ull);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20700u;
    cpu.r[1] = 0u;
    CHECK(call(&ib, &mem, &cpu, "_gettimeofday") == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20700u, &out) == QS_OK);
    CHECK(out == 1700000000u);
    CHECK(qs_mem_read32(&mem, 0x20704u, &out) == QS_OK && out == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 1u; /* CLOCK_MONOTONIC */
    cpu.r[1] = 0x20710u;
    CHECK(call(&ib, &mem, &cpu, "_clock_gettime") == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20710u, &out) == QS_OK && out == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 2000000u;
    CHECK(call(&ib, &mem, &cpu, "_usleep") == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 1u;
    cpu.r[1] = 0x20710u;
    CHECK(call(&ib, &mem, &cpu, "_clock_gettime") == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20710u, &out) == QS_OK && out == 2u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    CHECK(call(&ib, &mem, &cpu, "_time") == QS_OK && cpu.r[0] == 1700000002u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20720u;
    CHECK(call(&ib, &mem, &cpu, "_mach_timebase_info") == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20720u, &out) == QS_OK && out == 1u);

    /* stdio: write, close, reopen, read, seek, fgets. */
    wstr(&mem, 0x20800u, "/var/mobile/test.txt");
    wstr(&mem, 0x20820u, "w+");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20800u;
    cpu.r[1] = 0x20820u;
    CHECK(call(&ib, &mem, &cpu, "_fopen") == QS_OK);
    f = cpu.r[0];
    CHECK(f != 0u);
    wstr(&mem, 0x20900u, "line1\nline2\n");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20900u;
    cpu.r[1] = 1u;
    cpu.r[2] = 12u;
    cpu.r[3] = f;
    CHECK(call(&ib, &mem, &cpu, "_fwrite") == QS_OK && cpu.r[0] == 12u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = f;
    CHECK(call(&ib, &mem, &cpu, "_fflush") == QS_OK && cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = f;
    CHECK(call(&ib, &mem, &cpu, "_fclose") == QS_OK && cpu.r[0] == 0u);
    wstr(&mem, 0x20820u, "r");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20800u;
    cpu.r[1] = 0x20820u;
    CHECK(call(&ib, &mem, &cpu, "_fopen") == QS_OK);
    f = cpu.r[0];
    CHECK(f != 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20A00u;
    cpu.r[1] = 1u;
    cpu.r[2] = 12u;
    cpu.r[3] = f;
    CHECK(call(&ib, &mem, &cpu, "_fread") == QS_OK && cpu.r[0] == 12u);
    memset(buf, 0, sizeof buf);
    CHECK(qs_mem_read(&mem, 0x20A00u, buf, 12u) == QS_OK);
    CHECK(memcmp(buf, "line1\nline2\n", 12u) == 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = f;
    cpu.r[1] = 0u;
    cpu.r[2] = 0u;
    CHECK(call(&ib, &mem, &cpu, "_fseek") == QS_OK && cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20B00u;
    cpu.r[1] = 32u;
    cpu.r[2] = f;
    CHECK(call(&ib, &mem, &cpu, "_fgets") == QS_OK);
    CHECK(cpu.r[0] == 0x20B00u);
    rstr(&mem, 0x20B00u, buf, sizeof buf);
    CHECK(strcmp(buf, "line1\n") == 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = f;
    CHECK(call(&ib, &mem, &cpu, "_ftell") == QS_OK && cpu.r[0] == 6u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = f;
    CHECK(call(&ib, &mem, &cpu, "_feof") == QS_OK && cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = f;
    CHECK(call(&ib, &mem, &cpu, "_fclose") == QS_OK);

    /* Descriptor layer: open/read/write/lseek/close + unlink/rename/mkdir. */
    wstr(&mem, 0x20C00u, "/var/mobile/desc.bin");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20C00u;
    cpu.r[1] = 0x602u; /* O_CREAT|O_TRUNC|O_RDWR */
    cpu.r[2] = 0644u;
    CHECK(call(&ib, &mem, &cpu, "_open") == QS_OK);
    f = cpu.r[0];
    CHECK(f != 0u && f != 0xFFFFFFFFu);
    memset(data, 0, sizeof data);
    memcpy(data, "abcdef", 6u);
    CHECK(qs_mem_write(&mem, 0x20D00u, data, 6u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = f;
    cpu.r[1] = 0x20D00u;
    cpu.r[2] = 6u;
    CHECK(call(&ib, &mem, &cpu, "_write") == QS_OK && cpu.r[0] == 6u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = f;
    cpu.r[1] = -2;
    cpu.r[2] = 2u; /* SEEK_END */
    CHECK(call(&ib, &mem, &cpu, "_lseek") == QS_OK && cpu.r[0] == 4u);
    memset(data, 0, sizeof data);
    qs_cpu_reset(&cpu);
    cpu.r[0] = f;
    cpu.r[1] = 0x20E00u;
    cpu.r[2] = 2u;
    CHECK(call(&ib, &mem, &cpu, "_read") == QS_OK && cpu.r[0] == 2u);
    CHECK(qs_mem_read(&mem, 0x20E00u, data, 2u) == QS_OK);
    CHECK(memcmp(data, "ef", 2u) == 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = f;
    CHECK(call(&ib, &mem, &cpu, "_close") == QS_OK && cpu.r[0] == 0u);

    wstr(&mem, 0x20F00u, "/var/mobile/dir1");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20F00u;
    cpu.r[1] = 0755u;
    CHECK(call(&ib, &mem, &cpu, "_mkdir") == QS_OK && cpu.r[0] == 0u);
    wstr(&mem, 0x20F20u, "/var/mobile/desc2.bin");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20C00u;
    cpu.r[1] = 0x20F20u;
    CHECK(call(&ib, &mem, &cpu, "_rename") == QS_OK && cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20C00u;
    CHECK(call(&ib, &mem, &cpu, "_access") == QS_OK && cpu.r[0] == 0xFFFFFFFFu);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20F20u;
    CHECK(call(&ib, &mem, &cpu, "_access") == QS_OK && cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x20F20u;
    CHECK(call(&ib, &mem, &cpu, "_unlink") == QS_OK && cpu.r[0] == 0u);

    /* cwd / realpath / pthread TLS. */
    wstr(&mem, 0x21000u, "/var/mobile");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21000u;
    CHECK(call(&ib, &mem, &cpu, "_chdir") == QS_OK && cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21100u;
    cpu.r[1] = 64u;
    CHECK(call(&ib, &mem, &cpu, "_getcwd") == QS_OK && cpu.r[0] == 0x21100u);
    rstr(&mem, 0x21100u, buf, sizeof buf);
    CHECK(strcmp(buf, "/var/mobile") == 0);

    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21200u;
    CHECK(call(&ib, &mem, &cpu, "_pthread_key_create") == QS_OK);
    CHECK(cpu.r[0] == 0u);
    CHECK(qs_mem_read32(&mem, 0x21200u, &k) == QS_OK && k == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = k;
    cpu.r[1] = 0xDEADBEEFu;
    CHECK(call(&ib, &mem, &cpu, "_pthread_setspecific") == QS_OK &&
          cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = k;
    CHECK(call(&ib, &mem, &cpu, "_pthread_getspecific") == QS_OK);
    CHECK(cpu.r[0] == 0xDEADBEEFu);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_pthread_self") == QS_OK &&
          cpu.r[0] == 0x5001u);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_pthread_mutex_lock") == QS_OK &&
          cpu.r[0] == 0u);

    /* Cooperative guest mutex / condition / join semantics. */
    qs_threads_reset(&mem);
    {
        const uint32_t maddr = 0x21300u, caddr = 0x21340u;
        uint32_t tid = 0u, val = 0u;
        qs_cpu_reset(&cpu);
        cpu.r[0] = maddr;
        cpu.r[1] = 0u;
        CHECK(call(&ib, &mem, &cpu, "_pthread_mutex_init") == QS_OK &&
              cpu.r[0] == 0u);
        qs_cpu_reset(&cpu);
        cpu.r[0] = maddr;
        CHECK(call(&ib, &mem, &cpu, "_pthread_mutex_lock") == QS_OK &&
              cpu.r[0] == 0u);
        qs_cpu_reset(&cpu);
        cpu.r[0] = caddr;
        cpu.r[1] = maddr;
        CHECK(call(&ib, &mem, &cpu, "_pthread_cond_wait") == QS_BLOCKED &&
              cpu.r[0] == caddr);
        qs_threads_set_current(0x1002);
        qs_cpu_reset(&cpu);
        cpu.r[0] = maddr;
        CHECK(call(&ib, &mem, &cpu, "_pthread_mutex_lock") == QS_OK &&
              cpu.r[0] == 0u);
        qs_cpu_reset(&cpu);
        cpu.r[0] = caddr;
        CHECK(call(&ib, &mem, &cpu, "_pthread_cond_signal") == QS_OK &&
              cpu.r[0] == 0u);
        qs_cpu_reset(&cpu);
        cpu.r[0] = maddr;
        CHECK(call(&ib, &mem, &cpu, "_pthread_mutex_unlock") == QS_OK &&
              cpu.r[0] == 0u);
        qs_threads_set_current(0);
        qs_cpu_reset(&cpu);
        cpu.r[0] = caddr;
        cpu.r[1] = maddr;
        CHECK(call(&ib, &mem, &cpu, "_pthread_cond_wait") == QS_OK &&
              cpu.r[0] == 0u);
        qs_threads_set_current(0x1002);
        qs_cpu_reset(&cpu);
        cpu.r[0] = maddr;
        CHECK(call(&ib, &mem, &cpu, "_pthread_mutex_lock") == QS_BLOCKED &&
              cpu.r[0] == maddr);
        qs_threads_set_current(0);
        qs_cpu_reset(&cpu);
        cpu.r[0] = maddr;
        CHECK(call(&ib, &mem, &cpu, "_pthread_mutex_unlock") == QS_OK &&
              cpu.r[0] == 0u);
        qs_threads_set_current(0x1002);
        qs_cpu_reset(&cpu);
        cpu.r[0] = maddr;
        CHECK(call(&ib, &mem, &cpu, "_pthread_mutex_lock") == QS_OK &&
              cpu.r[0] == 0u);
        qs_cpu_reset(&cpu);
        cpu.r[0] = maddr;
        CHECK(call(&ib, &mem, &cpu, "_pthread_mutex_unlock") == QS_OK &&
              cpu.r[0] == 0u);
        qs_threads_set_current(0);
        qs_threads_reset(&mem);
        CHECK(qs_threads_create(&mem, 0x1001u, 0x42u, &tid) == QS_OK);
        qs_cpu_reset(&cpu);
        cpu.r[0] = tid;
        cpu.r[1] = 0x21400u;
        CHECK(call(&ib, &mem, &cpu, "_pthread_join") == QS_BLOCKED &&
              cpu.r[0] == tid);
        qs_threads_at(0)->finished = 1;
        qs_threads_at(0)->exit_value = 0x55u;
        qs_cpu_reset(&cpu);
        cpu.r[0] = tid;
        cpu.r[1] = 0x21400u;
        CHECK(call(&ib, &mem, &cpu, "_pthread_join") == QS_OK &&
              cpu.r[0] == 0u);
        CHECK(qs_mem_read32(&mem, 0x21400u, &val) == QS_OK &&
              val == 0x55u);
        qs_threads_reset(&mem);
    }

    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "___error") == QS_OK);
    CHECK(cpu.r[0] == lc.errno_addr);

    /* Extended libc set: compiler-rt division / conversion helpers. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = (uint32_t)-100;
    cpu.r[1] = 7u;
    CHECK(call(&ib, &mem, &cpu, "___divsi3") == QS_OK);
    CHECK((int32_t)cpu.r[0] == -14);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 100u;
    cpu.r[1] = 7u;
    CHECK(call(&ib, &mem, &cpu, "___umodsi3") == QS_OK && cpu.r[0] == 2u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    cpu.r[1] = 0x100u; /* 1 << 40 */
    cpu.r[2] = 3u;
    cpu.r[3] = 0u;
    CHECK(call(&ib, &mem, &cpu, "___udivdi3") == QS_OK);
    CHECK(cpu.r[0] == 0x55555555u && cpu.r[1] == 0x55u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    cpu.r[1] = 0x40590000u; /* 100.0 */
    CHECK(call(&ib, &mem, &cpu, "___fixdfdi") == QS_OK);
    CHECK(cpu.r[0] == 100u && cpu.r[1] == 0u);

    /* ctype / assert diagnostics. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 'A';
    CHECK(call(&ib, &mem, &cpu, "___tolower") == QS_OK);
    CHECK(cpu.r[0] == 'a');
    qs_cpu_reset(&cpu);
    cpu.r[0] = 'a';
    cpu.r[1] = 0xFFFFFFFFu;
    CHECK(call(&ib, &mem, &cpu, "___maskrune") == QS_OK);
    CHECK(cpu.r[0] != 0u);
    wstr(&mem, 0x21300u, "test.c");
    wstr(&mem, 0x21310u, "fn");
    wstr(&mem, 0x21320u, "x == 1");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21310u;
    cpu.r[1] = 0x21300u;
    cpu.r[2] = 7u;
    cpu.r[3] = 0x21320u;
    CHECK(call(&ib, &mem, &cpu, "___assert_rtn") != QS_OK);
    CHECK(lc.assert_count == 1u);
    CHECK(strstr(lc.last_assert, "x == 1") != NULL);

    /* sprintf / snprintf / sscanf. */
    wstr(&mem, 0x21400u, "%d %s %x");
    wstr(&mem, 0x21420u, "hi");
    CHECK(qs_mem_write32(&mem, 0x22F00u, 0xbeefu) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21500u;
    cpu.r[1] = 0x21400u;
    cpu.r[2] = (uint32_t)-42;
    cpu.r[3] = 0x21420u;
    cpu.r[13] = 0x22F00u;
    CHECK(call(&ib, &mem, &cpu, "_sprintf") == QS_OK);
    CHECK(cpu.r[0] == 11u);
    rstr(&mem, 0x21500u, buf, sizeof buf);
    CHECK(strcmp(buf, "-42 hi beef") == 0);
    wstr(&mem, 0x21600u, "/var/mobile/fmt.txt");
    wstr(&mem, 0x21620u, "w");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21600u;
    cpu.r[1] = 0x21620u;
    CHECK(call(&ib, &mem, &cpu, "_fopen") == QS_OK);
    f = cpu.r[0];
    CHECK(f != 0u);
    wstr(&mem, 0x21640u, "123 abc");
    wstr(&mem, 0x21660u, "%d %s");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21640u;
    cpu.r[1] = 0x21660u;
    cpu.r[2] = 0x21700u;
    cpu.r[3] = 0x21720u;
    CHECK(call(&ib, &mem, &cpu, "_sscanf") == QS_OK);
    CHECK(cpu.r[0] == 2u);
    CHECK(qs_mem_read32(&mem, 0x21700u, &out) == QS_OK && out == 123u);
    rstr(&mem, 0x21720u, buf, sizeof buf);
    CHECK(strcmp(buf, "abc") == 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = f;
    CHECK(call(&ib, &mem, &cpu, "_fclose") == QS_OK);
    /* snprintf truncation reports the full length. */
    wstr(&mem, 0x21800u, "abcdefgh");
    wstr(&mem, 0x21820u, "%s!");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21900u;
    cpu.r[1] = 5u;
    cpu.r[2] = 0x21820u;
    cpu.r[3] = 0x21800u;
    CHECK(call(&ib, &mem, &cpu, "_snprintf") == QS_OK);
    CHECK(cpu.r[0] == 9u);
    rstr(&mem, 0x21900u, buf, sizeof buf);
    CHECK(strcmp(buf, "abcd") == 0);

    /* strtod / atof / double math. */
    wstr(&mem, 0x21A00u, "3.5xyz");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21A00u;
    cpu.r[1] = 0x21A40u;
    CHECK(call(&ib, &mem, &cpu, "_strtod") == QS_OK);
    CHECK(cpu.r[0] == 0u && cpu.r[1] == 0x400C0000u); /* 3.5 */
    CHECK(qs_mem_read32(&mem, 0x21A40u, &out) == QS_OK);
    CHECK(out == 0x21A03u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    cpu.r[1] = 0u;
    CHECK(call(&ib, &mem, &cpu, "_cos") == QS_OK);
    CHECK(cpu.r[0] == 0u && cpu.r[1] == 0x3FF00000u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0u;
    cpu.r[1] = 0x3FF80000u; /* 1.5 */
    cpu.r[2] = 0u;
    cpu.r[3] = 0x40040000u; /* 2.5 */
    CHECK(call(&ib, &mem, &cpu, "_fmax") == QS_OK);
    CHECK(cpu.r[0] == 0u && cpu.r[1] == 0x40040000u);

    /* stat / opendir / readdir / closedir over the synthetic VFS. */
    CHECK(qs_vfs_mem_mkdir(&vfs, "/var/mobile/dirx") == QS_OK);
    CHECK(qs_vfs_mem_write(&vfs, "/var/mobile/dirx/f1.txt",
                           (const uint8_t *)"hello", 5u) == QS_OK);
    wstr(&mem, 0x21B00u, "/var/mobile/dirx/f1.txt");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21B00u;
    cpu.r[1] = 0x21C00u;
    CHECK(call(&ib, &mem, &cpu, "_stat") == QS_OK && cpu.r[0] == 0u);
    CHECK(qs_mem_read32(&mem, 0x21C04u, &out) == QS_OK && out == 0100644u);
    CHECK(qs_mem_read32(&mem, 0x21C30u, &out) == QS_OK && out == 5u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21B00u;
    cpu.r[1] = 0x21F00u;
    CHECK(call(&ib, &mem, &cpu, "_statfs") == QS_OK && cpu.r[0] == 0u);
    CHECK(qs_mem_read32(&mem, 0x21F00u, &out) == QS_OK && out == 4096u);
    CHECK(qs_mem_read32(&mem, 0x21F18u, &out) == QS_OK && out == 0x80000u);
    CHECK(qs_mem_read32(&mem, 0x21F1Cu, &out) == QS_OK && out == 0u);
    wstr(&mem, 0x21D00u, "/var/mobile/dirx");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21D00u;
    CHECK(call(&ib, &mem, &cpu, "_opendir") == QS_OK);
    p = cpu.r[0];
    CHECK(p != 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = p;
    CHECK(call(&ib, &mem, &cpu, "_readdir") == QS_OK);
    p2 = cpu.r[0];
    CHECK(p2 != 0u);
    {
        uint32_t dt = 0u;
        CHECK(qs_mem_read8(&mem, p2 + 20u, &dt) == QS_OK && dt == 8u);
    }
    rstr(&mem, p2 + 21u, buf, sizeof buf);
    CHECK(strcmp(buf, "f1.txt") == 0);
    qs_cpu_reset(&cpu);
    cpu.r[0] = p;
    CHECK(call(&ib, &mem, &cpu, "_readdir") == QS_OK && cpu.r[0] == 0u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = p;
    CHECK(call(&ib, &mem, &cpu, "_closedir") == QS_OK && cpu.r[0] == 0u);

    /* qsort / bsearch through the guest callback hook. */
    g_cmp_mem = &mem;
    g_cmp_calls = 0;
    qs_libc_set_invoke(&lc, test_cmp_invoke, NULL);
    CHECK(qs_mem_write32(&mem, 0x21E00u, 3u) == QS_OK);
    CHECK(qs_mem_write32(&mem, 0x21E04u, 1u) == QS_OK);
    CHECK(qs_mem_write32(&mem, 0x21E08u, 2u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21E00u;
    cpu.r[1] = 3u;
    cpu.r[2] = 4u;
    cpu.r[3] = 0xC0FFEEu;
    CHECK(call(&ib, &mem, &cpu, "_qsort") == QS_OK);
    CHECK(g_cmp_calls > 0);
    CHECK(qs_mem_read32(&mem, 0x21E00u, &out) == QS_OK && out == 1u);
    CHECK(qs_mem_read32(&mem, 0x21E04u, &out) == QS_OK && out == 2u);
    CHECK(qs_mem_read32(&mem, 0x21E08u, &out) == QS_OK && out == 3u);
    CHECK(qs_mem_write32(&mem, 0x21E40u, 2u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21E40u;
    cpu.r[1] = 0x21E00u;
    cpu.r[2] = 3u;
    cpu.r[3] = 4u;
    cpu.r[13] = 0x22F00u;
    CHECK(qs_mem_write32(&mem, 0x22F00u, 0xC0FFEEu) == QS_OK);
    CHECK(call(&ib, &mem, &cpu, "_bsearch") == QS_OK);
    CHECK(cpu.r[0] == 0x21E04u);
    qs_libc_set_invoke(&lc, NULL, NULL);

    /* Wide strings. */
    CHECK(qs_mem_write32(&mem, 0x21F00u, 'a') == QS_OK);
    CHECK(qs_mem_write32(&mem, 0x21F04u, 'b') == QS_OK);
    CHECK(qs_mem_write32(&mem, 0x21F08u, 0u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21F00u;
    CHECK(call(&ib, &mem, &cpu, "_wcslen") == QS_OK && cpu.r[0] == 2u);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x21F20u;
    cpu.r[1] = 0x21F00u;
    cpu.r[2] = 3u;
    CHECK(call(&ib, &mem, &cpu, "_wmemcpy") == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21F24u, &out) == QS_OK && out == 'b');

    /* Time: gmtime_r + strftime for the epoch. */
    CHECK(qs_mem_write32(&mem, 0x22000u, 0u) == QS_OK);
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x22000u;
    cpu.r[1] = 0x22020u;
    CHECK(call(&ib, &mem, &cpu, "_gmtime_r") == QS_OK);
    CHECK(cpu.r[0] == 0x22020u);
    CHECK(qs_mem_read32(&mem, 0x22020u, &out) == QS_OK && out == 0u);
    CHECK(qs_mem_read32(&mem, 0x2202Cu, &out) == QS_OK && out == 1u);
    CHECK(qs_mem_read32(&mem, 0x22034u, &out) == QS_OK && out == 70u);
    CHECK(qs_mem_read32(&mem, 0x22038u, &out) == QS_OK && out == 4u);
    wstr(&mem, 0x22100u, "%Y-%m-%d");
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x22200u;
    cpu.r[1] = 32u;
    cpu.r[2] = 0x22100u;
    cpu.r[3] = 0x22020u;
    CHECK(call(&ib, &mem, &cpu, "_strftime") == QS_OK);
    rstr(&mem, 0x22200u, buf, sizeof buf);
    CHECK(strcmp(buf, "1970-01-01") == 0);

    /* pthread name / misc zero shims. */
    qs_cpu_reset(&cpu);
    cpu.r[0] = 0x5001u;
    cpu.r[1] = 0x22300u;
    cpu.r[2] = 32u;
    CHECK(call(&ib, &mem, &cpu, "_pthread_getname_np") == QS_OK);
    rstr(&mem, 0x22300u, buf, sizeof buf);
    CHECK(strcmp(buf, "main") == 0);
    qs_cpu_reset(&cpu);
    CHECK(call(&ib, &mem, &cpu, "_mach_thread_self") == QS_OK &&
          cpu.r[0] == 0x1001u);

    qs_libc_destroy(&lc);
    qs_vfs_destroy(&vfs);
    qs_import_destroy(&ib);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
    (void)n;
    (void)b;
    printf("qs_libc_tests: %d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
