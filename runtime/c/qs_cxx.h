/* Quarkstar guest libstdc++ (GCC 4.x / libstdc++.6) C++ import shims
 * (C runtime). Original code; no game data. Lifter/runtime counterpart of the
 * reference runtime's runtime/cxx.py narrow-std::string, operator
 * new/delete, __cxa_* guard/atexit and basic ios_base/locale shims.
 *
 * Guest std::string layout (pre-C++11 copy-on-write):
 *   string object = one 32-bit pointer to its data;
 *   data-12 = length, data-8 = capacity, data-4 = refcount.
 * Refcount 0 is unique, positive is shared, 0xFFFFFFFF (NPOS) is a leaked
 * rep that is never freed. The static empty rep cell is supplied by the
 * guest image.
 */
#ifndef QS_CXX_H
#define QS_CXX_H

#include <stdint.h>

#include "qs_exec.h"
#include "qs_heap.h"
#include "qs_loader.h"

#define QS_CXX_NPOS 0xFFFFFFFFu
#define QS_CXX_STRING_MAX (1u << 24)
#define QS_CXX_STRING_REP_HEADER 12u

typedef struct QsCxxAtexitEntry {
    uint32_t fn;
    uint32_t arg;
    uint32_t dso;
} QsCxxAtexitEntry;

/* One guest stream object (stringstream/istringstream/ostringstream). The
 * guest ABI maps its base, base+4, base+8, base+12 and base+16 to the same
 * logical character buffer. */
typedef struct QsCxxStream {
    uint32_t base;
    uint8_t *buf;
    uint32_t len;
    uint32_t cap;
    uint32_t is_file;
    uint32_t file_open;
    uint32_t file_mode;
    char file_path[256];
} QsCxxStream;

/* Standard output stream global (std::cout/cerr/clog, wide wcout/wcerr/wclog):
 * a stable guest std::ostream object with a fake vtable whose [vptr-12]
 * virtual-base offset reaches a fake basic_ios subobject. Writes are discarded
 * and counted. */
#define QS_CXX_STD_STREAM_MAX 8u
typedef struct QsCxxStdStream {
    const char *symbol;
    uint32_t addr;
} QsCxxStdStream;

struct QsSjLjManager;
struct QsVfs;
struct QsDispatch;

typedef struct QsCxx {
    QsGuestMemory *mem; /* borrowed */
    QsHeap *heap;       /* borrowed; supplies operator new/delete and reps */
    struct QsSjLjManager *sjlj; /* optional exception manager */
    struct QsVfs *vfs;  /* optional VFS backing for file streams */
    uint32_t alloc_calls;
    uint32_t free_calls;
    QsCxxAtexitEntry *atexit_entries;
    uint32_t atexit_count;
    uint32_t atexit_cap;
    uint32_t bad_alloc_text;
    QsCxxStream *streams;
    uint32_t stream_count;
    uint32_t stream_cap;
    uint32_t fake_sstream_vtable;
    uint32_t fake_sstream_vt_ios;    /* vbase offset -> base+QS_CXX_IOS_OFF */
    uint32_t fake_sstream_vt_ostream; /* vbase offset -8 from base+8 subobject */
    QsCxxStdStream std_streams[QS_CXX_STD_STREAM_MAX];
    uint32_t std_stream_count;
    uint32_t fake_std_ostream_vtable; /* vbase offset -> base+QS_CXX_IOS_OFF */
    uint32_t std_stream_inserts;
    uint32_t std_stream_bytes;
    uint32_t std_stream_puts;
    uint32_t std_stream_flushes;
    uint32_t empty_rep_data;
    struct QsDispatch *dispatch; /* optional: registers virtual-call thunks */
    char error[128];
} QsCxx;

void qs_cxx_init(QsCxx *cx, QsGuestMemory *mem, QsHeap *heap);
void qs_cxx_destroy(QsCxx *cx);
/* Bind the guest SJLJ manager used by __cxa_throw/begin_catch/end_catch. */
void qs_cxx_set_sjlj(QsCxx *cx, struct QsSjLjManager *m);
void qs_cxx_set_vfs(QsCxx *cx, struct QsVfs *vfs);
/* Bind the guest dispatch so fake stream vtables can point at host vcall
 * thunks registered as guest functions. */
void qs_cxx_set_dispatch(QsCxx *cx, struct QsDispatch *d);

/* Return the stable guest std::ostream object address for one of the standard
 * output stream globals (__ZSt4cout/cerr/clog, __ZSt5wcout/wcerr/wclog).
 * Allocates and initializes the object on first use. Returns QS_ERR_NOT_FOUND
 * for other symbols. */
int qs_cxx_init_std_stream(QsCxx *cx, const char *symbol, uint32_t *addr_out);

/* Register the C++/libstdc++ import shims on import bridge b. */
int qs_cxx_register(QsImportBridge *b, QsCxx *cx);

#endif
