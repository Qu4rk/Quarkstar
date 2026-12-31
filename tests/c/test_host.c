/* Synthetic tests for the C runtime host wiring (qs_host).
 * Builds a tiny hand-made ARMv7 Mach-O in memory with an import stub,
 * __mod_init_func entry, entry function and return target. No game data. */
#include <stdio.h>
#include <string.h>

#include "qs_host.h"
#include "qs_threads.h"

static int checks = 0;
static int failures = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            failures++;                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
        }                                                                    \
    } while (0)

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint8_t *lcmdp(uint8_t *p, uint32_t cmd, uint32_t size, uint32_t off) {
    put32(p + 0, cmd);
    put32(p + 4, size);
    put32(p + 8, off);
    return p + size;
}

static void put_seg(uint8_t *p, const char *name, uint32_t vm, uint32_t vm_size,
                    uint32_t fileoff, uint32_t filesize, uint32_t maxprot,
                    uint32_t initprot) {
    strncpy((char *)p + 8, name, 15);
    put32(p + 24, vm);
    put32(p + 28, vm_size);
    put32(p + 32, fileoff);
    put32(p + 36, filesize);
    put32(p + 40, maxprot);
    put32(p + 44, initprot);
    put32(p + 48, 0);
    put32(p + 52, 0);
}

static void put_sect(uint8_t *p, const char *name, const char *seg,
                     uint32_t addr, uint32_t size, uint32_t off,
                     uint32_t align, uint32_t flags, uint32_t r1,
                     uint32_t r2) {
    strncpy((char *)p + 0, name, 15);
    strncpy((char *)p + 16, seg, 15);
    put32(p + 32, addr);
    put32(p + 36, size);
    put32(p + 40, off);
    put32(p + 44, align);
    put32(p + 48, 0);
    put32(p + 52, 0);
    put32(p + 56, flags);
    put32(p + 60, r1);
    put32(p + 64, r2);
}

static int static_init_calls = 0;
static int finish_calls = 0;
static uint32_t finish_r0 = 0;
static int block_calls = 0;

static void init_fn(QsCpu *cpu) {
    static_init_calls++;
    cpu->r[15] = 0u;
}

static void entry_fn(QsCpu *cpu) {
    cpu->r[14] = 0x1221u; /* return to 0x1220 */
    cpu->r[15] = 0x1200u; /* import stub */
}

static void finish_fn(QsCpu *cpu) {
    finish_calls++;
    finish_r0 = cpu->r[0];
    cpu->r[0] = 0x55u;
    cpu->r[15] = 0u;
}

static void block_fn(QsCpu *cpu) {
    block_calls++;
    cpu->r[0] = 0x77u;
    cpu->r[15] = 0u;
}

static int thread_start_calls = 0;
static uint32_t thread_start_arg = 0u;

static void thread_start_fn(QsCpu *cpu) {
    thread_start_calls++;
    thread_start_arg = cpu->r[0];
    cpu->r[0] = cpu->r[0] + 1u;
    cpu->r[15] = 0u;
}

static int range_entry_calls = 0;
static int range_resume_calls = 0;
static int leaf_calls = 0;

static QsHost *g_cb_host = NULL;
static int render_cb_calls = 0;
static uint32_t render_cb_sum_frames = 0u;
static uint32_t render_cb_last_user = 0u;
static uint32_t render_cb_last_frames = 0u;
static uint32_t render_cb_last_bytes = 0u;
static uint32_t render_cb_last_channels = 0u;
static uint32_t render_cb_last_nbuf = 0u;
static int render_cb_bad = 0;

static void leaf_fn(QsCpu *cpu) {
    leaf_calls++;
    cpu->r[15] = cpu->r[14] & ~1u;
}

static void render_cb_fn(QsCpu *cpu) {
    uint32_t frames = 0u, list = 0u, nbuf = 0u, ch = 0u, bytes = 0u;
    uint32_t data = 0u;
    render_cb_calls++;
    render_cb_last_user = cpu->r[0];
    if (g_cb_host != NULL) {
        (void)qs_mem_read32(&g_cb_host->mem, cpu->r[13] + 0u, &frames);
        (void)qs_mem_read32(&g_cb_host->mem, cpu->r[13] + 4u, &list);
        (void)qs_mem_read32(&g_cb_host->mem, list + 0u, &nbuf);
        (void)qs_mem_read32(&g_cb_host->mem, list + 4u, &ch);
        (void)qs_mem_read32(&g_cb_host->mem, list + 8u, &bytes);
        (void)qs_mem_read32(&g_cb_host->mem, list + 12u, &data);
        if (nbuf != 1u || ch == 0u || ch > 8u || data == 0u) {
            render_cb_bad = 1;
        }
    }
    render_cb_last_frames = frames;
    render_cb_last_channels = ch;
    render_cb_last_bytes = bytes;
    render_cb_last_nbuf = nbuf;
    render_cb_sum_frames += frames;
    cpu->r[0] = 0x42u;
    cpu->r[15] = 0u;
}

static void range_fn(QsCpu *cpu) {
    if (cpu->r[15] == 0x1400u) {
        range_entry_calls++;
        cpu->r[14] = 0x1421u; /* return into the middle of this range */
        cpu->r[15] = 0x1500u;
        return;
    }
    if (cpu->r[15] == 0x1420u) {
        range_resume_calls++;
        cpu->r[0] = 0x99u;
        cpu->r[15] = 0u;
        return;
    }
    cpu->r[15] = 0u;
}

typedef struct HostMockAngle {
    uint32_t init_calls, shutdown_calls, current_calls, swap_calls;
} HostMockAngle;

static int host_mock_angle_init(void *user, uint32_t w, uint32_t h,
                                const char *title) {
    (void)w;
    (void)h;
    (void)title;
    ((HostMockAngle *)user)->init_calls++;
    return QS_OK;
}

static void host_mock_angle_shutdown(void *user) {
    ((HostMockAngle *)user)->shutdown_calls++;
}

static int host_mock_angle_current(void *user) {
    ((HostMockAngle *)user)->current_calls++;
    return QS_OK;
}

static int host_mock_angle_swap(void *user) {
    ((HostMockAngle *)user)->swap_calls++;
    return QS_OK;
}

typedef struct HostMockAudio {
    uint32_t queued;
    uint32_t open_calls, close_calls, queue_calls;
} HostMockAudio;

static int host_mock_audio_open(void *user, uint32_t sr, uint32_t ch,
                                uint32_t frames) {
    HostMockAudio *m = (HostMockAudio *)user;
    (void)sr;
    (void)ch;
    (void)frames;
    m->open_calls++;
    m->queued = 0u;
    return 0;
}

static void host_mock_audio_close(void *user) {
    ((HostMockAudio *)user)->close_calls++;
}

static uint32_t host_mock_audio_queued(void *user) {
    return ((HostMockAudio *)user)->queued;
}

static int host_mock_audio_queue(void *user, const void *data, uint32_t bytes) {
    HostMockAudio *m = (HostMockAudio *)user;
    (void)data;
    m->queue_calls++;
    m->queued += bytes;
    return 0;
}

static void build_macho(uint8_t *buf, size_t size) {
    static const uint8_t bind_stream[] = {
        0x11, 0x51, 0x72, 0x10, 0x40, '_', '_', 'Z', 'S', 't', '4',
        'c', 'o', 'u', 't', 0x00, 0x90, 0x00
    };
    uint8_t *p;
    memset(buf, 0, size);
    put32(buf + 0, 0xFEEDFACEu);
    put32(buf + 4, 12u);
    put32(buf + 8, 9u);
    put32(buf + 12, 2u);
    put32(buf + 16, 8u);
    put32(buf + 20, 584u);
    put32(buf + 24, 0u);

    p = buf + 28;
    p = lcmdp(p, 0x1u, 72u, 0); /* LC_SEGMENT __PAGEZERO */
    put_seg(p - 72 + 0, "__PAGEZERO", 0u, 0x1000u, 0u, 0u, 0u, 0u);

    p = lcmdp(p, 0x1u, 192u, 0); /* LC_SEGMENT __TEXT with 2 sections */
    put_seg(p - 192 + 0, "__TEXT", 0x1000u, 0x2000u, 0u, 0x400u, 5u, 5u);
    put32(p - 192 + 48, 2u);
    put_sect(p - 192 + 56, "__text", "__TEXT", 0x1134u, 0x100u, 0x134u, 2u,
             0x80000400u, 0u, 0u);
    put_sect(p - 192 + 124, "__symbol_stub4", "__TEXT", 0x1200u, 0x8u, 0x200u,
             2u, 0x8u, 0u, 8u);

    p = lcmdp(p, 0x1u, 124u, 0); /* LC_SEGMENT __DATA with mod_init_func */
    put_seg(p - 124 + 0, "__DATA", 0x3000u, 0x1000u, 0x400u, 0x100u, 3u, 3u);
    put32(p - 124 + 48, 1u);
    put_sect(p - 124 + 56, "__mod_init_func", "__DATA", 0x3000u, 4u, 0x400u,
             2u, 0u, 0u, 0u);

    p = lcmdp(p, 0x21u, 20u, 0); /* LC_ENCRYPTION_INFO */
    put32(p - 20 + 8, 0x400u);
    put32(p - 20 + 12, 0x100u);
    put32(p - 20 + 16, 0u); /* cryptid == 0 */

    p = lcmdp(p, 0x80000028u, 24u, 0); /* LC_MAIN */
    put32(p - 24 + 8, 0x135u); /* entryoff, Thumb bit set */
    put32(p - 24 + 12, 0u);

    p = lcmdp(p, 0x2u, 24u, 0); /* LC_SYMTAB */
    put32(p - 24 + 8, 0x500u);
    put32(p - 24 + 12, 1u);
    put32(p - 24 + 16, 0x520u);
    put32(p - 24 + 20, 0x20u);

    p = lcmdp(p, 0xBu, 80u, 0); /* LC_DYSYMTAB */
    put32(p - 80 + 56, 0x540u);
    put32(p - 80 + 60, 1u);

    /* LC_DYLD_INFO_ONLY: bind __ZSt4cout into a __DATA pointer slot. */
    p = lcmdp(p, 0x80000022u, 48u, 0);
    put32(p - 48 + 16, 0x280u); /* bind_off */
    put32(p - 48 + 20, (uint32_t)sizeof bind_stream); /* bind_size */
    memcpy(buf + 0x280, bind_stream, sizeof bind_stream);

    /* Initializer pointer (Thumb bit set). */
    put32(buf + 0x400, 0x1121u);
    /* nlist: strx=1, N_UNDF|N_EXT */
    buf[0x500] = 1u;
    buf[0x504] = 0x01u; /* N_UNDF | N_EXT */
    /* string table. */
    buf[0x520] = 0u;
    strcpy((char *)buf + 0x521, "_CFBundleGetMainBundle");
    /* indirect symbol index. */
    put32(buf + 0x540, 0u);
}

int main(void) {
    uint8_t buf[0x600];
    QsHost h;
    int st;
    uint32_t ran = 0u, steps = 0u;
    uint32_t block;
    int err = 0;
    uint32_t q;
    HostMockAngle ma;
    HostMockAudio mo;
    QsAngleBackend abe;
    QsAudioDeviceBackend dbe;
    QsHostFrameStats fs;
    uint32_t hook_va = 0u;

    build_macho(buf, sizeof buf);
    st = qs_host_init(&h, buf, (uint32_t)sizeof buf, NULL, NULL, "gangstar4");
    CHECK(st == QS_OK);
    if (st != QS_OK) {
        printf("host init failed: st=%d %s\n", st, h.last_error);
        return 1;
    }
    CHECK(h.image_loaded && h.imports_registered && h.foundation_initialized);
    CHECK(h.image.stub_count == 1u);
    CHECK(h.cpu.r[15] == 0x1134u);
    /* __ZSt4cout bind -> valid guest std::ostream object with [vptr-12]
     * virtual-base offset to the fake basic_ios subobject (U-29). */
    {
        uint32_t obj = 0u, vptr = 0u, off = 0u, ios_vptr = 0u;
        CHECK(qs_mem_read32(&h.mem, 0x3010u, &obj) == QS_OK && obj != 0u);
        CHECK(qs_mem_read32(&h.mem, obj, &vptr) == QS_OK && vptr != 0u);
        CHECK(qs_mem_read32(&h.mem, vptr - 12u, &off) == QS_OK &&
              off == 0x80u);
        CHECK(qs_mem_read32(&h.mem, obj + off, &ios_vptr) == QS_OK &&
              ios_vptr == vptr);
        CHECK(qs_mem_read32(&h.mem, obj + off + 0x0cu, &vptr) == QS_OK &&
              vptr == 0x1002u);
        CHECK(h.cxx.std_stream_count == 1u);
    }
    CHECK(h.gles_initialized && h.gles.texture_cache.initialized);
    CHECK(h.angle_initialized && !h.angle.active);
    CHECK(h.hooks_initialized && h.hooks.fingerprint_supported);
    CHECK(qs_hooks_count(&h.hooks) == 0u);
    CHECK(qs_hooks_register(&h.hooks, 0x2000u, "test.hook", h.hooks.fingerprint,
                            "synthetic-evidence", 1) == QS_OK);
    CHECK(qs_hooks_lookup(&h.hooks, "test.hook", &hook_va) == QS_OK &&
          hook_va == 0x2000u);
    CHECK(h.audio_device_initialized && !h.audio_device.opened);

    /* Mock ANGLE backend presents through qs_host_frame. */
    memset(&ma, 0, sizeof ma);
    abe.user = &ma;
    abe.init = host_mock_angle_init;
    abe.shutdown = host_mock_angle_shutdown;
    abe.make_current = host_mock_angle_current;
    abe.swap = host_mock_angle_swap;
    abe.resize = NULL;
    CHECK(qs_host_angle_try_dynamic_window(NULL, 64u, 64u, "t", NULL) ==
          QS_ERR_ARG);
    CHECK(qs_host_angle_start(&h, &abe, "mock-angle") == QS_OK);
    CHECK(h.angle.active && ma.init_calls == 1u);
    /* Mock queued audio device pumps two chunks through the host frame. */
    memset(&mo, 0, sizeof mo);
    dbe.name = "mock-audio";
    dbe.open = host_mock_audio_open;
    dbe.close = host_mock_audio_close;
    dbe.set_paused = NULL;
    dbe.queued_bytes = host_mock_audio_queued;
    dbe.queue = host_mock_audio_queue;
    h.audio.started = 1;
    CHECK(qs_host_audio_device_open(&h, &dbe, &mo) == QS_OK);
    memset(&fs, 0, sizeof fs);
    CHECK(qs_host_frame(&h, 5u, &fs) == QS_OK);
    CHECK(fs.present_backend == 2 && fs.presents == 1u);
    CHECK(fs.audio_chunks == 2u && fs.timers_ran == 0u);
    CHECK(ma.current_calls == 1u && ma.swap_calls == 1u);
    CHECK(mo.open_calls == 1u && mo.queue_calls == 2u &&
          h.audio_device.frames_queued == 2048u);
    CHECK(qs_audio_clock_frames(&h.audio) == 2048u);
    qs_host_audio_device_close(&h);
    CHECK(!h.audio_device.opened && mo.close_calls == 1u);

    CHECK(qs_dispatch_register(&h.dispatch, 0x1120u, init_fn) == QS_OK);
    CHECK(qs_dispatch_register(&h.dispatch, 0x1134u, entry_fn) == QS_OK);
    CHECK(qs_dispatch_register(&h.dispatch, 0x1220u, finish_fn) == QS_OK);
    CHECK(qs_dispatch_register(&h.dispatch, 0x1300u, block_fn) == QS_OK);
    CHECK(qs_dispatch_register_range(&h.dispatch, 0x1400u, 0x40u, range_fn) ==
          QS_OK);
    CHECK(qs_dispatch_register(&h.dispatch, 0x1500u, leaf_fn) == QS_OK);
    CHECK(qs_dispatch_find(&h.dispatch, 0x1420u) == NULL);
    CHECK(qs_dispatch_find_containing(&h.dispatch, 0x1420u, NULL, NULL,
                                      NULL) == QS_OK);
    CHECK(qs_dispatch_find_containing(&h.dispatch, 0x1440u, NULL, NULL,
                                      NULL) == QS_ERR_NOT_FOUND);

    /* Initializer run restores the entry state. */
    CHECK(qs_host_run_initializers(&h, 0u, &ran) == QS_OK);
    CHECK(ran == 1u && static_init_calls == 1);
    CHECK(h.cpu.r[15] == 0x1134u);

    /* Entry sets up a call to the import stub; host resolves the stub through
     * the registered Foundation import and resumes at LR (0x1220). */
    CHECK(qs_host_run(&h, 16u, &steps) == QS_OK);
    CHECK(steps == 3u);
    CHECK(h.stub_calls == 1u);
    CHECK(h.returned == 1);
    CHECK(finish_calls == 1);
    CHECK(finish_r0 != 0u);
    CHECK(h.cpu.r[0] == 0x55u);

    /* Direct call to finish returns immediately. */
    steps = 0u;
    CHECK(qs_host_call(&h, 0x1220u, 4u, &steps) == QS_OK);
    CHECK(steps <= 1u && finish_calls == 2);

    /* Queued GCD pump through the host. */
    block = qs_heap_alloc(&h.heap, 64u, 8u, &err);
    CHECK(block != 0u && err == 0);
    qs_mem_write32(&h.mem, block + 12u, 0x1301u); /* invoke with Thumb bit */
    qs_cpu_reset(&h.cpu);
    CHECK(qs_import_call(&h.imports, &h.mem, &h.cpu,
                         "_dispatch_get_global_queue", 0) == QS_OK);
    q = h.cpu.r[0];
    CHECK(q != 0u);
    qs_gcd_set_queued_mode(&h.gcd, 1);
    h.cpu.r[0] = q;
    h.cpu.r[1] = block;
    CHECK(qs_import_call(&h.imports, &h.mem, &h.cpu, "_dispatch_async", 0) ==
          QS_OK);
    CHECK(qs_gcd_pending(&h.gcd) == 1u);
    CHECK(block_calls == 0);
    ran = 0u;
    CHECK(qs_host_pump(&h, 10u, &ran) == QS_OK);
    CHECK(ran == 1u && block_calls == 1);
    CHECK(qs_gcd_pending(&h.gcd) == 0u);

    /* Mid-function continuation: range entry calls a leaf whose LR points
     * into the middle of the range; the host re-enters the range at 0x1420. */
    qs_cpu_reset(&h.cpu);
    h.cpu.r[15] = 0x1400u;
    h.cpu.r[14] = 0u;
    steps = 0u;
    CHECK(qs_host_run(&h, 16u, &steps) == QS_OK);
    CHECK(range_entry_calls == 1 && leaf_calls == 1 && range_resume_calls == 1);
    CHECK(steps == 3u && h.cpu.r[0] == 0x99u && h.returned == 1);

    /* Same-serial-queue dispatch_sync is reported as a deadlock diagnostic. */
    h.gcd.current_queue = q;
    h.cpu.r[0] = q;
    h.cpu.r[1] = block;
    CHECK(qs_import_call(&h.imports, &h.mem, &h.cpu, "_dispatch_sync", 0) ==
          QS_ERR_UNSUPPORTED);
    CHECK(h.gcd.deadlock_detections == 1u);
    CHECK(strstr(qs_gcd_deadlock_info(&h.gcd), "current serial queue") !=
          NULL);
    h.gcd.current_queue = 0u;

    /* Cooperative guest thread scheduler: create a thread, pump it through
     * qs_host_frame and verify yield accounting. */
    qs_threads_reset(&h.mem);
    {
        uint32_t tid = 0u;
        QsGuestThread *t;
        CHECK(qs_threads_create(&h.mem, 0x1600u, 0x41u, &tid) == QS_OK);
        CHECK(tid >= 0x1002u && qs_threads_count() == 1);
        t = qs_threads_at(0);
        CHECK(t != NULL && t->cpu.r[15] == 0x1600u &&
              t->cpu.r[0] == 0x41u && t->stack_base == QS_THREAD_STACK_BASE);
        {
            uint32_t dtid = 0u;
            QsGuestThread *dt;
            qs_threads_reset(&h.mem);
            CHECK(qs_threads_create_dispatch(&h.mem, 0x1700u, 0x11u, 0x22u,
                                             0x33u, &dtid) == QS_OK);
            dt = qs_threads_at(0);
            CHECK(dt != NULL && dt->cpu.r[15] == 0x1700u &&
                  dt->cpu.r[0] == 0x11u && dt->cpu.r[1] == 0x22u &&
                  dt->cpu.r[2] == 0x33u && dt->cpu.r[14] == 0u);
            qs_threads_reset(&h.mem);
            CHECK(qs_threads_create(&h.mem, 0x1600u, 0x41u, &tid) == QS_OK);
            t = qs_threads_at(0);
        }
        CHECK(qs_dispatch_register(&h.dispatch, 0x1600u, thread_start_fn) ==
              QS_OK);
        qs_threads_set_current((int)tid);
        CHECK(qs_threads_usleep(&t->cpu, 2500u) == 1);
        CHECK(qs_threads_last_yield_us() == 2500u);
        qs_threads_set_current(0);
        CHECK(qs_threads_usleep(&t->cpu, 1000u) == 0);
        CHECK(qs_threads_active() == 1);
        memset(&fs, 0, sizeof fs);
        CHECK(qs_host_frame(&h, 7u, &fs) == QS_OK);
        CHECK(thread_start_calls == 1 && thread_start_arg == 0x41u);
        CHECK(qs_threads_active() == 0);
    }

    /* Default guest AudioUnit render callback pumping: 1000 ms at 44.1 kHz
     * delivers 44100 frames in <=4096-frame 16-bit stereo buffers. */
    {
        uint32_t calls_before = h.audio_cb_calls;
        uint64_t frames_before = h.audio_cb_frames_total;
        CHECK(qs_dispatch_register(&h.dispatch, 0x1800u, render_cb_fn) ==
              QS_OK);
        g_cb_host = &h;
        h.audio.started = 1;
        h.audio.render_callback = 0x1800u;
        h.audio.render_user = 0x1234u;
        h.audio.stream_sample_rate = 44100u;
        h.audio.stream_channels = 2u;
        h.audio.stream_bytes_per_frame = 4u;
        h.audio.stream_bits_per_channel = 16u;
        h.audio.stream_format_valid = 1u;
        render_cb_calls = 0;
        render_cb_sum_frames = 0u;
        render_cb_bad = 0;
        memset(&fs, 0, sizeof fs);
        CHECK(qs_host_frame(&h, 1007u, &fs) == QS_OK);
        CHECK(render_cb_calls == 11);
        CHECK(render_cb_sum_frames == 44100u);
        CHECK(h.audio_cb_calls - calls_before == 11u);
        CHECK(h.audio_cb_frames_total - frames_before == 44100u);
        CHECK(render_cb_bad == 0);
        CHECK(render_cb_last_user == 0x1234u);
        CHECK(render_cb_last_nbuf == 1u);
        CHECK(render_cb_last_channels == 2u);
        CHECK(render_cb_last_frames == 3140u);
        CHECK(render_cb_last_bytes == 12560u);
        /* Stream format drives callback frame count and buffer stride. */
        render_cb_calls = 0;
        render_cb_sum_frames = 0u;
        h.audio.stream_sample_rate = 22050u;
        h.audio.stream_channels = 1u;
        h.audio.stream_bytes_per_frame = 2u;
        memset(&fs, 0, sizeof fs);
        CHECK(qs_host_frame(&h, 2007u, &fs) == QS_OK);
        CHECK(render_cb_calls == 6);
        CHECK(render_cb_sum_frames == 22050u);
        CHECK(render_cb_last_channels == 1u);
        CHECK(render_cb_last_frames == 1570u);
        CHECK(render_cb_last_bytes == 3140u);
        h.audio.started = 0;
        g_cb_host = NULL;
    }

    qs_host_destroy(&h);
    CHECK(ma.shutdown_calls == 1u);
    printf("qs_host_tests: %d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
