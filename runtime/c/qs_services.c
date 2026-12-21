/* Quarkstar offline-service, Security keychain and device-profile shims. */
#include "qs_services.h"

#include <string.h>

static void svc_put_u32(QsGuestMemory *mem, uint32_t addr, uint32_t value) {
    if (addr != 0u) {
        (void)qs_mem_write32(mem, addr, value);
    }
}

static int svc_offline_fail(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsServices *s = (QsServices *)user;
    (void)mem;
    s->import_calls++;
    s->network_failures++;
    cpu->r[0] = 0xFFFFFFFFu;
    return QS_OK;
}

static int svc_getaddrinfo(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsServices *s = (QsServices *)user;
    s->import_calls++;
    s->network_failures++;
    svc_put_u32(mem, cpu->r[3], 0u);
    cpu->r[0] = 8u; /* EAI_NONAME */
    return QS_OK;
}

static int svc_zero(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsServices *s = (QsServices *)user;
    (void)mem;
    s->import_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int svc_sec_item_copy(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsServices *s = (QsServices *)user;
    s->import_calls++;
    s->keychain_lookups++;
    svc_put_u32(mem, cpu->r[1], 0u);
    cpu->r[0] = (uint32_t)(int32_t)-25300; /* errSecItemNotFound */
    return QS_OK;
}

static int svc_gethostname(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsServices *s = (QsServices *)user;
    uint32_t buf = cpu->r[0], size = cpu->r[1];
    static const char name[] = "quarkstar";
    uint32_t n;
    s->import_calls++;
    if (buf != 0u && size > 0u) {
        n = size - 1u;
        if (n > sizeof name - 1u) {
            n = (uint32_t)(sizeof name - 1u);
        }
        (void)qs_mem_write(mem, buf, name, n);
        (void)qs_mem_write8(mem, buf + n, 0u);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static void put_field(QsGuestMemory *mem, uint32_t base, uint32_t index,
                      const char *value) {
    uint8_t field[256];
    size_t n = strlen(value);
    memset(field, 0, sizeof field);
    if (n > 255u) {
        n = 255u;
    }
    memcpy(field, value, n);
    (void)qs_mem_write(mem, base + index * 256u, field, 256u);
}

static int svc_uname(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsServices *s = (QsServices *)user;
    uint32_t buf = cpu->r[0];
    s->import_calls++;
    if (buf != 0u) {
        put_field(mem, buf, 0u, "iPhone");
        put_field(mem, buf, 1u, "iPhone");
        put_field(mem, buf, 2u, "13.0.0");
        put_field(mem, buf, 3u,
                  "Darwin Kernel Version 13.0.0: "
                  "root:xnu-2422.1.72~6/RELEASE_ARM_S5L8950X");
        put_field(mem, buf, 4u, "iPhone5,1");
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int svc_sysconf(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsServices *s = (QsServices *)user;
    (void)mem;
    s->import_calls++;
    (void)cpu->r[0];
    cpu->r[0] = 4096u;
    return QS_OK;
}

static uint32_t read_guest_cstr(QsGuestMemory *mem, uint32_t addr, char *out,
                                uint32_t cap) {
    uint32_t i;
    if (out == NULL || cap == 0u) {
        return 0u;
    }
    out[0] = '\0';
    if (addr == 0u) {
        return 0u;
    }
    for (i = 0u; i + 1u < cap; i++) {
        uint32_t ch = 0u;
        if (qs_mem_read8(mem, addr + i, &ch) != QS_OK) {
            out[i] = '\0';
            return i;
        }
        out[i] = (char)ch;
        if (ch == 0u) {
            return i;
        }
    }
    out[cap - 1u] = '\0';
    return cap - 1u;
}

typedef struct SysctlValue {
    const char *name;
    int kind; /* 0=string, 1=u32, 2=u64 */
    const char *text;
    uint64_t number;
} SysctlValue;

static const SysctlValue k_sysctl[] = {
    {"hw.machine", 0, "iPhone5,1", 0},
    {"hw.model", 0, "iPhone5,1", 0},
    {"kern.osversion", 0, "13.0.0", 0},
    {"kern.ostype", 0, "Darwin", 0},
    {"kern.osrelease", 0, "13.0.0", 0},
    {"kern.hostname", 0, "quarkstar", 0},
    {"hw.cputype", 1, NULL, 12},
    {"hw.cpusubtype", 1, NULL, 9},
    {"hw.byteorder", 1, NULL, 1234},
    {"hw.pagesize", 1, NULL, 4096},
    {"hw.cachelinesize", 1, NULL, 64},
    {"hw.l1dcachesize", 1, NULL, 32768},
    {"hw.l1icachesize", 1, NULL, 32768},
    {"hw.l2cachesize", 1, NULL, 1048576},
    {"hw.physicalcpu", 1, NULL, 2},
    {"hw.logicalcpu", 1, NULL, 2},
    {"hw.ncpu", 1, NULL, 2},
    {"hw.memsize", 2, NULL, 0x40000000ull},
    {"hw.cpufrequency", 2, NULL, 800000000ull},
    {"hw.cpufrequency_max", 2, NULL, 1200000000ull},
    {"hw.busfrequency", 2, NULL, 400000000ull},
    {"sysctl.proc_translated", 1, NULL, 0},
    {"kern.hv_vmm_present", 1, NULL, 0},
};

static int svc_sysctlbyname(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsServices *s = (QsServices *)user;
    char name[128];
    uint32_t oldp = cpu->r[1], oldlenp = cpu->r[2];
    uint8_t data[16];
    uint32_t len = 0u, cap, written, i;
    int found = 0;
    s->import_calls++;
    s->sysctl_queries++;
    (void)read_guest_cstr(mem, cpu->r[0], name, sizeof name);
    for (i = 0u; i < sizeof k_sysctl / sizeof k_sysctl[0]; i++) {
        if (strcmp(name, k_sysctl[i].name) == 0) {
            found = 1;
            if (k_sysctl[i].kind == 0) {
                len = (uint32_t)strlen(k_sysctl[i].text);
                if (len > sizeof data) {
                    len = sizeof data;
                }
                memcpy(data, k_sysctl[i].text, len);
            } else if (k_sysctl[i].kind == 1) {
                uint32_t v = (uint32_t)k_sysctl[i].number;
                memcpy(data, &v, 4u);
                len = 4u;
            } else {
                uint64_t v = k_sysctl[i].number;
                memcpy(data, &v, 8u);
                len = 8u;
            }
            break;
        }
    }
    if (!found && strncmp(name, "hw.optional.", 12u) == 0) {
        uint32_t v = 0u;
        memcpy(data, &v, 4u);
        len = 4u;
    }
    if (oldp == 0u) {
        svc_put_u32(mem, oldlenp, len);
        cpu->r[0] = 0u;
        return QS_OK;
    }
    cap = oldlenp != 0u ? 0xFFFFFFFFu : len;
    if (oldlenp != 0u && qs_mem_read32(mem, oldlenp, &cap) != QS_OK) {
        cap = len;
    }
    written = cap < len ? cap : len;
    if (written > 0u) {
        (void)qs_mem_write(mem, oldp, data, written);
    }
    svc_put_u32(mem, oldlenp, len);
    cpu->r[0] = 0u;
    return QS_OK;
}

/* AddressBook is offline/denied under adaptation policy A3. */
static int svc_ab_denied(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsServices *s = (QsServices *)user;
    (void)mem;
    s->import_calls++;
    cpu->r[0] = 2u; /* kABAuthorizationStatusDenied */
    return QS_OK;
}

static int svc_getgid(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsServices *s = (QsServices *)user;
    (void)mem;
    s->import_calls++;
    cpu->r[0] = 20u;
    return QS_OK;
}

void qs_services_init(QsServices *s) {
    if (s != NULL) {
        memset(s, 0, sizeof *s);
    }
}

int qs_services_register_imports(QsImportBridge *b, QsServices *s) {
    struct {
        const char *name;
        QsImportFn fn;
    } table[] = {
        {"_socket", svc_offline_fail},
        {"_connect", svc_offline_fail},
        {"_bind", svc_offline_fail},
        {"_listen", svc_offline_fail},
        {"_accept", svc_offline_fail},
        {"_send", svc_offline_fail},
        {"_sendmsg", svc_offline_fail},
        {"_recv", svc_offline_fail},
        {"_recvmsg", svc_offline_fail},
        {"_setsockopt", svc_offline_fail},
        {"_getsockopt", svc_offline_fail},
        {"_ioctl", svc_offline_fail},
        {"_getaddrinfo", svc_getaddrinfo},
        {"_SecItemCopyMatching", svc_sec_item_copy},
        {"_SecItemAdd", svc_zero},
        {"_SecItemUpdate", svc_zero},
        {"_SecItemDelete", svc_zero},
        {"_fcntl", svc_zero},
        {"_poll", svc_zero},
        {"_select", svc_zero},
        {"_select$DARWIN_EXTSN", svc_zero},
        {"_gethostname", svc_gethostname},
        {"_uname", svc_uname},
        {"_sysconf", svc_sysconf},
        {"_sysctlbyname", svc_sysctlbyname},
        {"_if_nametoindex", svc_zero},
        {"_getgid", svc_getgid},
        {"_getegid", svc_getgid},
        {"_ABAddressBookCreate", svc_zero},
        {"_ABAddressBookCreateWithOptions", svc_zero},
        {"_ABAddressBookCopyArrayOfAllPeople", svc_zero},
        {"_ABAddressBookGetAuthorizationStatus", svc_ab_denied},
        {"_ABAddressBookRequestAccessWithCompletion", svc_zero},
        {"_ABMultiValueCopyValueAtIndex", svc_zero},
        {"_ABMultiValueGetCount", svc_zero},
        {"_ABRecordCopyValue", svc_zero},
    };
    size_t i;
    if (b == NULL || s == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < sizeof table / sizeof table[0]; i++) {
        int st = qs_import_register(b, table[i].name, table[i].fn, s);
        if (st != QS_OK) {
            return st;
        }
    }
    return QS_OK;
}
