/* Quarkstar AudioToolbox / AudioSession / AudioUnit host shims (C runtime).
 * Original code; no game data. Lifter/runtime counterpart of the reference
 * runtime's runtime/audio.py: component discovery, unit instances, session
 * initialize/active/property calls, unit properties (including the render
 * callback at property 23), initialize/uninitialize, and output start/stop.
 * Audio starts as a headless recorder; the host mixer/device backend connects
 * through the recorded render callback in a later Phase 6 slice.
 */
#include "qs_audio.h"

#include <string.h>

#define QS_AUDIO_COMPONENT_TOKEN 0x41554449u /* "AUDI" */
#define QS_AUDIO_PROP_SET_RENDER_CALLBACK 23u
#define QS_AUDIO_MAX_ZERO 4096u

static QsAudioUnit *find_unit(QsAudio *a, uint32_t handle) {
    uint32_t i;
    if (handle == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_AUDIO_MAX_UNITS; i++) {
        if (a->units[i].used && a->units[i].handle == handle) {
            return &a->units[i];
        }
    }
    return NULL;
}

static QsAudioUnit *new_unit_record(QsAudio *a) {
    uint32_t i;
    for (i = 0u; i < QS_AUDIO_MAX_UNITS; i++) {
        if (!a->units[i].used) {
            memset(&a->units[i], 0, sizeof a->units[i]);
            a->units[i].used = 1;
            return &a->units[i];
        }
    }
    return NULL;
}

void qs_audio_init(QsAudio *a, QsGuestMemory *mem, QsHeap *heap) {
    if (a == NULL) {
        return;
    }
    memset(a, 0, sizeof *a);
    a->mem = mem;
    a->heap = heap;
    qs_avclock_init(&a->clock, QS_MIXER_SAMPLE_RATE, 30u, 1u);
}

void qs_audio_attach_mixer(QsAudio *a, QsMixer *m) {
    if (a != NULL) {
        a->mixer = m;
    }
}

void qs_audio_set_av_timing(QsAudio *a, uint32_t sample_rate, uint32_t fps_num,
                            uint32_t fps_den) {
    if (a != NULL) {
        qs_avclock_init(&a->clock, sample_rate, fps_num, fps_den);
    }
}

void qs_audio_set_paused(QsAudio *a, int paused) {
    if (a != NULL) {
        a->clock_paused = paused != 0 ? 1 : 0;
        qs_avclock_set_paused(&a->clock, a->clock_paused);
    }
}

uint64_t qs_audio_clock_frames(const QsAudio *a) {
    return a == NULL ? 0u : a->clock.audio_frames;
}

int qs_audio_render(QsAudio *a, float *out, uint32_t frames,
                    uint32_t *video_due_out) {
    uint64_t next_ms = 0u;
    if (video_due_out != NULL) {
        *video_due_out = 0u;
    }
    if (a == NULL || out == NULL) {
        return QS_ERR_ARG;
    }
    if (frames == 0u) {
        return QS_OK;
    }
    memset(out, 0, (size_t)frames * 2u * sizeof(float));
    if (!a->started || a->clock_paused) {
        return QS_OK;
    }
    if (a->mixer != NULL) {
        qs_mixer_render(a->mixer, out, frames);
    }
    {
        uint32_t due = qs_avclock_advance(&a->clock, frames, &next_ms);
        a->video_frames_due += due;
        if (video_due_out != NULL) {
            *video_due_out = due;
        }
    }
    a->rendered_audio_frames += frames;
    a->render_calls++;
    return QS_OK;
}

void qs_audio_destroy(QsAudio *a) {
    if (a == NULL) {
        return;
    }
    memset(a, 0, sizeof *a);
}

const QsAudioUnit *qs_audio_find_unit(const QsAudio *a, uint32_t handle) {
    uint32_t i;
    if (a == NULL || handle == 0u) {
        return NULL;
    }
    for (i = 0u; i < QS_AUDIO_MAX_UNITS; i++) {
        if (a->units[i].used && a->units[i].handle == handle) {
            return &a->units[i];
        }
    }
    return NULL;
}

static uint32_t alloc_handle(QsAudio *a, uint32_t token) {
    int alloc_err = 0;
    uint32_t addr = qs_heap_alloc(a->heap, 4u, 4u, &alloc_err);
    if (addr != 0u) {
        (void)qs_mem_write32(a->mem, addr, token);
    }
    return addr;
}

static int audio_component_find_next(void *user, QsCpu *cpu,
                                     QsGuestMemory *mem) {
    QsAudio *a = (QsAudio *)user;
    (void)mem;
    a->import_calls++;
    a->component_finds++;
    if (a->component == 0u) {
        a->component = alloc_handle(a, QS_AUDIO_COMPONENT_TOKEN);
    }
    cpu->r[0] = a->component;
    return QS_OK;
}

static int audio_component_instance_new(void *user, QsCpu *cpu,
                                        QsGuestMemory *mem) {
    QsAudio *a = (QsAudio *)user;
    uint32_t component = cpu->r[0];
    uint32_t out_unit = cpu->r[1];
    QsAudioUnit *u;
    uint32_t handle;

    a->import_calls++;
    u = new_unit_record(a);
    if (u == NULL) {
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_ERR_RANGE;
    }
    handle = alloc_handle(a, 0x554E4954u + a->units_created); /* "UNIT" + seq */
    if (handle == 0u) {
        memset(u, 0, sizeof *u);
        cpu->r[0] = 0xFFFFFFFFu;
        return QS_ERR_RANGE;
    }
    u->handle = handle;
    u->component = component;
    a->units_created++;
    if (out_unit != 0u) {
        (void)qs_mem_write32(mem, out_unit, handle);
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int audio_component_instance_dispose(void *user, QsCpu *cpu,
                                            QsGuestMemory *mem) {
    QsAudio *a = (QsAudio *)user;
    QsAudioUnit *u;
    (void)mem;
    a->import_calls++;
    u = find_unit(a, cpu->r[0]);
    if (u != NULL) {
        memset(u, 0, sizeof *u);
        a->units_disposed++;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int audio_session_initialize(void *user, QsCpu *cpu,
                                    QsGuestMemory *mem) {
    QsAudio *a = (QsAudio *)user;
    (void)mem;
    a->import_calls++;
    a->interruption_callback = cpu->r[2];
    a->interruption_user = cpu->r[3];
    a->session_initialized = 1;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int audio_session_set_active(void *user, QsCpu *cpu,
                                    QsGuestMemory *mem) {
    QsAudio *a = (QsAudio *)user;
    (void)mem;
    a->import_calls++;
    a->session_active = cpu->r[0] != 0u ? 1 : 0;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int audio_session_get_property(void *user, QsCpu *cpu,
                                      QsGuestMemory *mem) {
    QsAudio *a = (QsAudio *)user;
    uint32_t size_ptr = cpu->r[1];
    uint32_t data = cpu->r[2];
    uint32_t size = 0u, n, i;

    a->import_calls++;
    a->session_get_calls++;
    if (size_ptr != 0u) {
        (void)qs_mem_read32(mem, size_ptr, &size);
    }
    if (data != 0u) {
        n = size < QS_AUDIO_MAX_ZERO ? size : QS_AUDIO_MAX_ZERO;
        for (i = 0u; i < n; i++) {
            (void)qs_mem_write8(mem, data + i, 0u);
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int audio_session_set_property(void *user, QsCpu *cpu,
                                      QsGuestMemory *mem) {
    QsAudio *a = (QsAudio *)user;
    (void)cpu;
    (void)mem;
    a->import_calls++;
    a->session_set_calls++;
    cpu->r[0] = 0u;
    return QS_OK;
}

static int audio_unit_set_property(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsAudio *a = (QsAudio *)user;
    uint32_t handle = cpu->r[0];
    uint32_t prop = cpu->r[1];
    uint32_t scope = cpu->r[2];
    uint32_t element = cpu->r[3];
    uint32_t data = 0u, size = 0u;
    QsAudioUnit *u;

    a->import_calls++;
    if (cpu->r[13] != 0u) {
        (void)qs_mem_read32(mem, cpu->r[13], &data);
        (void)qs_mem_read32(mem, cpu->r[13] + 4u, &size);
    }
    u = find_unit(a, handle);
    if (u != NULL) {
        u->set_property_calls++;
        u->last_property = prop;
        u->last_scope = scope;
        u->last_element = element;
        u->last_data = data;
        u->last_size = size;
    }
    if (prop == QS_AUDIO_PROP_SET_RENDER_CALLBACK && data != 0u && size >= 8u) {
        uint32_t cb = 0u, ud = 0u;
        (void)qs_mem_read32(mem, data, &cb);
        (void)qs_mem_read32(mem, data + 4u, &ud);
        a->render_callback = cb;
        a->render_user = ud;
        a->render_property_sets++;
        if (u != NULL) {
            u->render_callback = cb;
            u->render_user = ud;
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int audio_unit_initialize(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsAudio *a = (QsAudio *)user;
    QsAudioUnit *u;
    (void)mem;
    a->import_calls++;
    u = find_unit(a, cpu->r[0]);
    if (u != NULL) {
        u->initialized = 1;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int audio_unit_uninitialize(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsAudio *a = (QsAudio *)user;
    QsAudioUnit *u;
    (void)mem;
    a->import_calls++;
    u = find_unit(a, cpu->r[0]);
    if (u != NULL) {
        u->initialized = 0;
        u->started = 0;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int audio_output_unit_start(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsAudio *a = (QsAudio *)user;
    QsAudioUnit *u;
    (void)mem;
    a->import_calls++;
    a->output_starts++;
    a->started = 1;
    u = find_unit(a, cpu->r[0]);
    if (u != NULL) {
        u->started = 1;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int audio_output_unit_stop(void *user, QsCpu *cpu, QsGuestMemory *mem) {
    QsAudio *a = (QsAudio *)user;
    QsAudioUnit *u;
    (void)mem;
    a->import_calls++;
    a->output_stops++;
    a->started = 0;
    u = find_unit(a, cpu->r[0]);
    if (u != NULL) {
        u->started = 0;
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

typedef struct QsAudioImport {
    const char *name;
    QsImportFn fn;
} QsAudioImport;

static const QsAudioImport k_audio_imports[] = {
    {"_AudioComponentFindNext", audio_component_find_next},
    {"_AudioComponentInstanceDispose", audio_component_instance_dispose},
    {"_AudioComponentInstanceNew", audio_component_instance_new},
    {"_AudioOutputUnitStart", audio_output_unit_start},
    {"_AudioOutputUnitStop", audio_output_unit_stop},
    {"_AudioSessionGetProperty", audio_session_get_property},
    {"_AudioSessionInitialize", audio_session_initialize},
    {"_AudioSessionSetActive", audio_session_set_active},
    {"_AudioSessionSetProperty", audio_session_set_property},
    {"_AudioUnitInitialize", audio_unit_initialize},
    {"_AudioUnitSetProperty", audio_unit_set_property},
    {"_AudioUnitUninitialize", audio_unit_uninitialize},
};

int qs_audio_register_imports(QsImportBridge *b, QsAudio *a) {
    uint32_t i;
    if (b == NULL || a == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < (uint32_t)(sizeof k_audio_imports /
                                sizeof k_audio_imports[0]); i++) {
        int rc = qs_import_register(b, k_audio_imports[i].name,
                                    k_audio_imports[i].fn, a);
        if (rc != QS_OK) {
            return rc;
        }
    }
    return QS_OK;
}
