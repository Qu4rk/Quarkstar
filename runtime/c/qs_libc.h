/* Quarkstar guest libc / Darwin / POSIX shim layer (C runtime).
 * Original code; no game data. Lifter/runtime counterpart of the reference
 * runtime's darwin/libc shims: guest allocator wrappers, string helpers, a
 * deterministic clock, stdio/descriptor I/O over the guest VFS, environment,
 * single-thread pthread/TLS stubs, and simple signal stubs.
 */
#ifndef QS_LIBC_H
#define QS_LIBC_H

#include <stdint.h>

#include "qs_exec.h"
#include "qs_heap.h"
#include "qs_loader.h"
#include "qs_vfs.h"

#define QS_LIBC_MAX_FILES 64u
#define QS_LIBC_MAX_ENV 32u
#define QS_LIBC_MAX_KEYS 64u
#define QS_LIBC_PATH_MAX 512u
#define QS_LIBC_MAX_DIRS 16u

typedef struct QsLibcDir {
    int used;
    uint32_t handle;
    uint32_t buf;
    char **names;
    uint8_t *types;
    uint32_t count;
    uint32_t cap;
    uint32_t idx;
} QsLibcDir;

typedef struct QsLibcFile {
    int used;
    int writable;
    uint32_t handle; /* guest opaque FILE* / descriptor token */
    char path[QS_LIBC_PATH_MAX];
    uint8_t *data;
    uint32_t size;
    uint32_t cap;
    uint32_t pos;
} QsLibcFile;

typedef struct QsLibc {
    QsGuestMemory *mem;
    QsHeap *heap;
    QsVfs *vfs;
    QsLibcFile files[QS_LIBC_MAX_FILES];
    uint32_t next_key;
    uint32_t tls[QS_LIBC_MAX_KEYS];
    char *env[QS_LIBC_MAX_ENV];
    uint32_t env_count;
    uint32_t errno_addr;
    uint32_t rand_state;
    uint64_t elapsed_us;
    uint64_t wall_base_us;
    uint32_t import_calls;
    /* Optional guest-call hook for libc callbacks (qsort/bsearch). */
    int (*invoke)(void *invoke_user, QsCpu *cpu, uint32_t entry,
                  const uint32_t *args, uint32_t nargs, uint32_t *result);
    void *invoke_user;
    /* Lazy guest cells and diagnostics. */
    uint32_t tm_addr;
    uint32_t locale_addr;
    uint32_t strtok_slot;
    uint32_t next_ino;
    uint32_t assert_count;
    char last_assert[192];
    uint32_t stdout_bytes;
    QsLibcDir *dirs;
} QsLibc;

void qs_libc_set_invoke(QsLibc *lc,
                        int (*fn)(void *user, QsCpu *cpu, uint32_t entry,
                                  const uint32_t *args, uint32_t nargs,
                                  uint32_t *result),
                        void *user);

int qs_libc_init(QsLibc *lc, QsGuestMemory *mem, QsHeap *heap, QsVfs *vfs);
void qs_libc_destroy(QsLibc *lc);
/* Register libc/Darwin/POSIX import shims on b (core _memset/_memcpy/
 * _memmove/_getpid/_syscall/_sysctl are registered by qs_core_imports). */
int qs_libc_register_imports(QsImportBridge *b, QsLibc *lc);
/* Register the extended libc/Darwin/pthread/math/compiler-rt shim set. */
int qs_libc_register_extra_imports(QsImportBridge *b, QsLibc *lc);
/* Deterministic clock controls used by tests/replay. */
void qs_libc_set_wall_us(QsLibc *lc, uint64_t wall_us);
void qs_libc_advance_us(QsLibc *lc, uint64_t us);

#endif
