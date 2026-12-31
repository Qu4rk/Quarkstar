/* Quarkstar C runtime host: binds the guest loader, heap, Objective-C
 * registry/bridge, import bridge, dispatch table, SJLJ manager, VFS, C++/libc/
 * GCD/services shims and Foundation/UIKit host layer behind one object and a
 * small dispatch loop. Original code; no game data.
 *
 * This is the wiring layer for the lifted real-binary executable. A lifted
 * function may return to the host with cpu->r[15] set to a target VA (an import
 * stub, a guest IMP redirect, or an external branch); qs_host_run resolves the
 * next step until the entry returns (r[15] == 0) or the dispatch budget ends.
 */
#ifndef QS_HOST_H
#define QS_HOST_H

#include <stddef.h>
#include <stdint.h>

#include "qs_adapt.h"
#include "qs_angle.h"
#include "qs_audio.h"
#include "qs_audio_device.h"
#include "qs_cxx.h"
#include "qs_exec.h"
#include "qs_foundation.h"
#include "qs_gcd.h"
#include "qs_gles.h"
#include "qs_heap.h"
#include "qs_hooks.h"
#include "qs_input.h"
#include "qs_libc.h"
#include "qs_loader.h"
#include "qs_media.h"
#include "qs_mixer.h"
#include "qs_objc.h"
#include "qs_objc_bridge.h"
#include "qs_save.h"
#include "qs_services.h"
#include "qs_sjlj.h"
#include "qs_vfs.h"

#define QS_HOST_ERROR_MAX 200u

struct QsHostSdl;

typedef struct QsHostBindCell {
    char *symbol;
    uint32_t addr;
} QsHostBindCell;

typedef struct QsHostStubCache {
    uint32_t pc;
    const char *symbol;
    int import_idx;
    uint32_t export_va;
} QsHostStubCache;

typedef struct QsHost {
    QsGuestMemory mem;
    int mem_initialized;
    QsLoadedImage image;
    int image_loaded;
    QsHeap heap;
    int heap_initialized;
    QsDispatch dispatch;
    int dispatch_initialized;
    QsImportBridge imports;
    int imports_initialized;
    QsSjLjManager sjlj;
    QsObjcRegistry objc;
    int objc_initialized;
    QsObjcBridge objc_bridge;
    QsFoundation foundation;
    int foundation_initialized;
    QsVfs vfs;
    int vfs_initialized;
    QsCxx cxx;
    int cxx_initialized;
    QsLibc libc;
    int libc_initialized;
    QsGcd gcd;
    int gcd_initialized;
    QsServices services;
    QsGles gles;
    int gles_initialized;
    QsAngle angle;
    int angle_initialized;
    QsHooks hooks;
    int hooks_initialized;
    QsAudio audio;
    int audio_initialized;
    QsAudioDevice audio_device;
    int audio_device_initialized;
    QsMixer mixer;
    int mixer_initialized;
    QsInput input;
    int input_initialized;
    QsAdapt adapt;
    int adapt_initialized;
    QsSaveManager saves;
    int saves_initialized;
    QsMediaPlayer media;
    int media_initialized;
    QsCpu cpu;
    QsProcessState process;
    int imports_registered;
    uint32_t unresolved_binds;
    QsHostBindCell *bind_cells;
    uint32_t bind_cell_count;
    uint32_t bind_cell_cap;
    uint32_t fake_vtable_addr;
    QsHostStubCache *stub_cache;
    uint32_t stub_cache_count;
    int stub_cache_ready;
    uint32_t dispatch_steps;
    uint32_t stub_calls;
    uint32_t redirects;
    uint32_t initializers_ran;
    uint64_t now_ms;
    int returned;
    int running_initializers;
    const char *stage;
    uint32_t initializer_index;
    uint32_t audio_cb_calls;
    uint64_t audio_cb_frames_total;
    uint32_t audio_cb_list;
    uint32_t audio_cb_data;
    uint32_t audio_cb_data_bytes;
    int audio_cb_failed;
    struct QsHostSdl *sdl; /* optional SDL2 window/input/audio backend */
    char last_error[QS_HOST_ERROR_MAX];
} QsHost;

/* Initialize every runtime layer and load a synthetic or real Mach-O from
 * memory. `bundle_root`/`data_root` may be NULL for synthetic tests. argv0 may
 * be NULL (defaults to "gangstar4"). */
int qs_host_init(QsHost *h, const uint8_t *data, uint32_t size,
                 const char *bundle_root, const char *data_root,
                 const char *argv0);
void qs_host_destroy(QsHost *h);

/* Reset cpu registers to the M1 process entry state (argc/argv/envp stack). */
void qs_host_reset_entry(QsHost *h);

/* Run __mod_init_func initializers through the host dispatch table. The cpu
 * entry state is restored after the run. max_entries == 0 runs all. */
int qs_host_run_initializers(QsHost *h, uint32_t max_entries,
                             uint32_t *ran_out);

/* Dispatch from cpu->r[15] until the entry returns (r[15] == 0), an error is
 * hit, or max_dispatches steps are used. Import stubs are resolved through the
 * import bridge; guest redirects continue at the returned PC. */
int qs_host_run(QsHost *h, uint32_t max_dispatches, uint32_t *steps_out);

/* Call one guest function through the dispatch table and continue any
 * returned PC/redirect until return or budget. */
int qs_host_call(QsHost *h, uint32_t va, uint32_t max_dispatches,
                 uint32_t *steps_out);

/* Pump queued GCD tasks and due Foundation timers at `now_ms`. A timer guest
 * target returns QS_REDIRECT with cpu registers set. */
int qs_host_pump(QsHost *h, uint64_t now_ms, uint32_t *ran_out);

/* Optional ANGLE backend control (custom vtable or dynamic libEGL pbuffer). */
int qs_host_angle_start(QsHost *h, const QsAngleBackend *backend,
                        const char *name);
int qs_host_angle_try_dynamic(QsHost *h, uint32_t width, uint32_t height,
                              const char *title);
int qs_host_angle_try_dynamic_window(QsHost *h, uint32_t width,
                                     uint32_t height, const char *title,
                                     void *native_window);
/* Optional queued audio-device backend bound to the host audio render clock.
 * Native Windows helpers live in qs_wasapi.h (WASAPI shared mode) and
 * qs_media_win.h (Media Foundation H.264/AAC/MP3). */
int qs_host_audio_device_open(QsHost *h, const QsAudioDeviceBackend *backend,
                              void *user);
void qs_host_audio_device_close(QsHost *h);

/* One host frame: pump GCD/timers, refill the optional audio device, advance
 * the media tick from the audio clock, present through ANGLE / SDL / software
 * in that order of preference, and end input frame edges. */
typedef struct QsHostFrameStats {
    uint32_t timers_ran;
    uint32_t audio_chunks;
    uint32_t media_frames;
    uint32_t presents;
    int present_backend; /* -1 none, 0 software, 1 SDL, 2 ANGLE */
} QsHostFrameStats;
int qs_host_frame(QsHost *h, uint64_t now_ms, QsHostFrameStats *stats_out);
/* Deliver one synthetic touch at guest logical coordinates. Returns QS_OK
 * after any resulting responder callback returns, or a host status code. */
int qs_host_deliver_touch(QsHost *h, float x, float y, uint32_t phase);
/* Deliver a touch in slot 0..QS_FOUNDATION_MAX_TOUCHES-1 so several
 * simultaneous touches stay distinct. */
int qs_host_deliver_touch_slot(QsHost *h, uint32_t slot, float x, float y,
                               uint32_t phase);

#endif
