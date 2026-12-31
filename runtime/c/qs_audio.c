/* Quarkstar AudioToolbox / AudioSession / AudioUnit host shims (C runtime).
 * Original code; no game data. Lifter/runtime counterpart of the reference
 * runtime's runtime/audio.py: component discovery, unit instances, session
 * initialize/active/property calls, unit properties (including the render
 * callback at property 23), initialize/uninitialize, and output start/stop.
 * Audio starts as a headless recorder; the host mixer/device backend connects
 * through the recorded render callback in a later Phase 6 slice.
 */
#include "qs_audio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QS_AUDIO_COMPONENT_TOKEN 0x41554449u /* "AUDI" */
#define QS_AUDIO_PROP_SET_RENDER_CALLBACK 23u
#define QS_AUDIO_PROP_STREAM_FORMAT 8u
#define QS_AUDIO_MAX_ZERO 4096u
#define QS_AUDIO_DEFAULT_RATE 44100u
#define QS_AUDIO_DEFAULT_CHANNELS 2u
#define QS_AUDIO_DEFAULT_BITS 16u
#define QS_AUDIO_GUEST_RING_FRAMES 131072u /* stereo float frames (~3 s @44.1k) */

static int audio_trace_on(void) {
    const char *e = getenv("QS_TRACE_AUDIO_IMPORTS");
    return e != NULL && e[0] != '\0';
}

/* Fill an AudioSessionGetProperty out-value for the properties CoreAudio
 * reports on a default iPhone audio route (44.1 kHz, stereo, 1024-frame IO). */
static void session_property_value(const QsAudio *a, uint32_t prop,
                                   QsGuestMemory *mem, uint32_t data,
                                   uint32_t size, uint32_t *actual_out) {
    uint32_t actual = 0u;
    float f = 0.0f;
    double d = 0.0;
    uint32_t u = 0u;
    uint32_t rate = a->preferred_sample_rate != 0u ? a->preferred_sample_rate
                                                    : QS_AUDIO_DEFAULT_RATE;
    switch (prop) {
    case 0x63687372u: /* 'chsr' CurrentHardwareSampleRate (Float64) */
        d = (double)rate;
        actual = 8u;
        if (data != 0u && size >= 8u) {
            uint32_t lo = 0u, hi = 0u;
            memcpy(&lo, &d, 4u);
            memcpy(&hi, ((const uint8_t *)&d) + 4u, 4u);
            (void)qs_mem_write32(mem, data, lo);
            (void)qs_mem_write32(mem, data + 4u, hi);
        }
        break;
    case 0x63686264u: /* 'chbd' CurrentHardwareIOBufferDuration (Float32) */
        f = 1024.0f / (float)rate;
        actual = 4u;
        if (data != 0u && size >= 4u) {
            uint32_t bits = 0u;
            memcpy(&bits, &f, 4u);
            (void)qs_mem_write32(mem, data, bits);
        }
        break;
    case 0x63686f63u: /* 'choc' CurrentHardwareOutputNumberChannels */
        u = a->stream_channels != 0u ? a->stream_channels
                                     : QS_AUDIO_DEFAULT_CHANNELS;
        actual = 4u;
        if (data != 0u && size >= 4u) {
            (void)qs_mem_write32(mem, data, u);
        }
        break;
    case 0x63686963u: /* 'chic' CurrentHardwareInputNumberChannels */
    case 0x61696176u: /* 'aiav' AudioInputAvailable */
        actual = 4u;
        if (data != 0u && size >= 4u) {
            (void)qs_mem_write32(mem, data, 0u);
        }
        break;
    case 0x63686f76u: /* 'chov' CurrentHardwareOutputVolume */
        f = 1.0f;
        actual = 4u;
        if (data != 0u && size >= 4u) {
            uint32_t bits = 0u;
            memcpy(&bits, &f, 4u);
            (void)qs_mem_write32(mem, data, bits);
        }
        break;
    default:
        actual = 0u;
        if (data != 0u) {
            uint32_t n = size < QS_AUDIO_MAX_ZERO ? size : QS_AUDIO_MAX_ZERO;
            uint32_t i;
            for (i = 0u; i < n; i++) {
                (void)qs_mem_write8(mem, data + i, 0u);
            }
        }
        break;
    }
    if (actual_out != NULL) {
        *actual_out = actual;
    }
}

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
    a->stream_sample_rate = QS_AUDIO_DEFAULT_RATE;
    a->stream_channels = QS_AUDIO_DEFAULT_CHANNELS;
    a->stream_bytes_per_frame = QS_AUDIO_DEFAULT_CHANNELS *
                                (QS_AUDIO_DEFAULT_BITS / 8u);
    a->stream_bits_per_channel = QS_AUDIO_DEFAULT_BITS;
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
    if (a->guest_ring_count > 0u) {
        uint32_t take = frames < a->guest_ring_count ? frames : a->guest_ring_count;
        uint32_t i;
        for (i = 0u; i < take; i++) {
            uint32_t idx = (a->guest_ring_head + i) % a->guest_ring_cap;
            out[i * 2u] = a->guest_ring[idx * 2u];
            out[i * 2u + 1u] = a->guest_ring[idx * 2u + 1u];
        }
        a->guest_ring_head = (a->guest_ring_head + take) % a->guest_ring_cap;
        a->guest_ring_count -= take;
        a->guest_frames_rendered += take;
        if (take < frames) {
            memset(out + take * 2u, 0, (size_t)(frames - take) * 2u * sizeof(float));
        }
    } else {
        memset(out, 0, (size_t)frames * 2u * sizeof(float));
        if (a->mixer != NULL) {
            qs_mixer_render(a->mixer, out, frames);
        }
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
    free(a->guest_ring);
    memset(a, 0, sizeof *a);
}

void qs_audio_guest_clear(QsAudio *a) {
    if (a == NULL) {
        return;
    }
    a->guest_ring_head = 0u;
    a->guest_ring_count = 0u;
}

static float guest_decode_sample(const uint8_t *p, uint32_t bits, int is_float,
                                 int be) {
    if (is_float) {
        if (bits == 32u) {
            uint32_t u = be ? ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                                  ((uint32_t)p[2] << 8) | (uint32_t)p[3]
                            : (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                                  ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
            float f = 0.0f;
            memcpy(&f, &u, 4u);
            return f;
        }
        if (bits == 64u) {
            uint64_t u = 0u;
            double d = 0.0;
            int k;
            for (k = 0; k < 8; k++) {
                uint32_t byte = be ? p[k] : p[7 - k];
                u = (u << 8) | (uint64_t)byte;
            }
            memcpy(&d, &u, 8u);
            return (float)d;
        }
        return 0.0f;
    }
    switch (bits) {
    case 8u:
        return (float)(int8_t)p[0] / 128.0f;
    case 16u: {
        int16_t s = (int16_t)(be ? ((uint16_t)p[0] << 8) | p[1]
                                 : (uint16_t)p[0] | ((uint16_t)p[1] << 8));
        return (float)s / 32768.0f;
    }
    case 24u: {
        uint32_t u = be ? ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]
                        : (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                              ((uint32_t)p[2] << 16);
        int32_t s = (u & 0x800000u) != 0u ? (int32_t)(u | 0xFF000000u)
                                          : (int32_t)u;
        return (float)s / 8388608.0f;
    }
    case 32u: {
        uint32_t u = be ? ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                              ((uint32_t)p[2] << 8) | (uint32_t)p[3]
                        : (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                              ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        int32_t s = 0;
        memcpy(&s, &u, 4u);
        return (float)((double)s / 2147483648.0);
    }
    default:
        return 0.0f;
    }
}

int qs_audio_guest_push(QsAudio *a, const void *pcm, uint32_t frames,
                        uint32_t bytes_per_frame, uint32_t channels,
                        uint32_t bits_per_channel, uint32_t format_flags) {
    const uint8_t *in = (const uint8_t *)pcm;
    uint32_t sample_bytes, i, drop;
    int is_float, be;
    if (a == NULL || pcm == NULL || frames == 0u || channels == 0u ||
        bytes_per_frame < channels || bits_per_channel == 0u) {
        return QS_ERR_ARG;
    }
    sample_bytes = bits_per_channel / 8u;
    if (sample_bytes == 0u || channels * sample_bytes > bytes_per_frame) {
        return QS_ERR_ARG;
    }
    if (a->guest_ring == NULL) {
        a->guest_ring = (float *)malloc((size_t)QS_AUDIO_GUEST_RING_FRAMES * 2u *
                                       sizeof(float));
        if (a->guest_ring == NULL) {
            return QS_ERR_NOMEM;
        }
        a->guest_ring_cap = QS_AUDIO_GUEST_RING_FRAMES;
        a->guest_ring_head = 0u;
        a->guest_ring_count = 0u;
    }
    is_float = (format_flags & 1u) != 0u;
    be = (format_flags & 2u) != 0u;
    if (frames >= a->guest_ring_cap) {
        uint32_t skip = frames - a->guest_ring_cap;
        in += (size_t)skip * bytes_per_frame;
        frames = a->guest_ring_cap;
        a->guest_frames_dropped += a->guest_ring_count + skip;
        a->guest_ring_head = 0u;
        a->guest_ring_count = 0u;
    } else if (a->guest_ring_count + frames > a->guest_ring_cap) {
        drop = a->guest_ring_count + frames - a->guest_ring_cap;
        a->guest_ring_head = (a->guest_ring_head + drop) % a->guest_ring_cap;
        a->guest_ring_count -= drop;
        a->guest_frames_dropped += drop;
    }
    for (i = 0u; i < frames; i++) {
        const uint8_t *fr = in + (size_t)i * bytes_per_frame;
        float l = guest_decode_sample(fr, bits_per_channel, is_float, be);
        float r = channels > 1u
                      ? guest_decode_sample(fr + sample_bytes, bits_per_channel,
                                            is_float, be)
                      : l;
        uint32_t idx = (a->guest_ring_head + a->guest_ring_count + i) %
                       a->guest_ring_cap;
        a->guest_ring[idx * 2u] = l;
        a->guest_ring[idx * 2u + 1u] = r;
    }
    a->guest_ring_count += frames;
    a->guest_frames_pushed += frames;
    return QS_OK;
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
    uint32_t size = 0u;

    a->import_calls++;
    a->session_get_calls++;
    if (size_ptr != 0u) {
        (void)qs_mem_read32(mem, size_ptr, &size);
    }
    {
        uint32_t actual = 0u;
        session_property_value(a, cpu->r[0], mem, data, size, &actual);
        if (audio_trace_on()) {
            uint32_t prop = cpu->r[0];
            fprintf(stderr, "QS_AUDIO_IMP fn=_AudioSessionGetProperty prop=%08x(%c%c%c%c) size=%u data=%08x actual=%u\n",
                    (unsigned)prop, (char)(prop >> 24), (char)(prop >> 16),
                    (char)(prop >> 8), (char)prop, (unsigned)size,
                    (unsigned)data, (unsigned)actual);
            fflush(stderr);
        }
    }
    cpu->r[0] = 0u;
    return QS_OK;
}

static int audio_session_set_property(void *user, QsCpu *cpu,
                                      QsGuestMemory *mem) {
    QsAudio *a = (QsAudio *)user;
    a->import_calls++;
    a->session_set_calls++;
    {
        uint32_t prop = cpu->r[0];
        uint32_t sz = cpu->r[1];
        uint32_t dp = cpu->r[2];
        uint32_t w0 = 0u, w1 = 0u;
        if (dp != 0u) {
            (void)qs_mem_read32(mem, dp, &w0);
            (void)qs_mem_read32(mem, dp + 4u, &w1);
        }
        if (prop == 0x68777372u && sz >= 8u && dp != 0u) { /* 'hwsr' */
            uint64_t bits = (uint64_t)w0 | ((uint64_t)w1 << 32);
            double rate = 0.0;
            memcpy(&rate, &bits, 8u);
            if (rate > 8000.0 && rate < 192000.0) {
                a->preferred_sample_rate = (uint32_t)(rate + 0.5);
            }
        }
        if (audio_trace_on()) {
            fprintf(stderr, "QS_AUDIO_IMP fn=_AudioSessionSetProperty prop=%08x(%c%c%c%c) size=%u data=%08x w0=%08x w1=%08x\n",
                    (unsigned)prop, (char)(prop >> 24), (char)(prop >> 16),
                    (char)(prop >> 8), (char)prop, (unsigned)sz,
                    (unsigned)dp, (unsigned)w0, (unsigned)w1);
            fflush(stderr);
        }
    }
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
    if (getenv("QS_TRACE_AUDIO_IMPORTS") != NULL) {
        uint32_t w[10];
        uint32_t lo = 0u, hi = 0u;
        double d0 = 0.0;
        unsigned wi;
        for (wi = 0u; wi < 10u; wi++) w[wi] = 0u;
        if (data != 0u) {
            for (wi = 0u; wi < 10u; wi++) {
                (void)qs_mem_read32(mem, data + wi * 4u, &w[wi]);
            }
        }
        lo = w[0]; hi = w[1];
        {
            uint64_t bits = (uint64_t)lo | ((uint64_t)hi << 32);
            memcpy(&d0, &bits, 8u);
        }
        fprintf(stderr, "QS_AUDIO_IMP fn=_AudioUnitSetProperty handle=%08x prop=%u scope=%08x elem=%u data=%08x size=%u d0=%.6g w2..9=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
                (unsigned)handle, (unsigned)prop, (unsigned)scope,
                (unsigned)element, (unsigned)data, (unsigned)size, d0,
                (unsigned)w[2], (unsigned)w[3], (unsigned)w[4], (unsigned)w[5],
                (unsigned)w[6], (unsigned)w[7], (unsigned)w[8], (unsigned)w[9]);
        fflush(stderr);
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
    if (prop == QS_AUDIO_PROP_STREAM_FORMAT && data != 0u && size >= 40u) {
        uint32_t w[10];
        unsigned wi;
        uint64_t bits = 0u;
        double rate = 0.0;
        for (wi = 0u; wi < 10u; wi++) {
            w[wi] = 0u;
            (void)qs_mem_read32(mem, data + wi * 4u, &w[wi]);
        }
        bits = (uint64_t)w[0] | ((uint64_t)w[1] << 32);
        memcpy(&rate, &bits, 8u);
        a->stream_format_valid = 0u;
        if (rate > 8000.0 && rate < 192000.0 && w[6] >= 1u && w[6] <= 8u &&
            w[7] >= 1u && w[7] <= 8u && w[5] > 0u && w[5] <= 4096u) {
            a->stream_sample_rate = (uint32_t)(rate + 0.5);
            a->stream_channels = w[7];
            a->stream_bytes_per_frame = w[6];
            a->stream_bits_per_channel = w[8] & 0xFFu;
            a->stream_format_valid = 1u;
            a->stream_format_flags = w[3];
        }
        if (u != NULL) {
            u->format_id = w[2];
            u->format_flags = w[3];
            u->bytes_per_packet = w[4];
            u->bytes_per_frame = w[6];
            u->channels = w[7];
            u->bits_per_channel = w[8];
            u->sample_rate = a->stream_sample_rate;
            u->format_valid = 1;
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
        a->active_unit = u->handle;
        if (u->format_valid) {
            a->stream_sample_rate = u->sample_rate;
            a->stream_channels = u->channels;
            a->stream_bytes_per_frame = u->bytes_per_frame;
            a->stream_bits_per_channel = u->bits_per_channel;
            a->stream_format_valid = 1u;
            a->stream_format_flags = u->format_flags;
        }
        if (u->render_callback != 0u) {
            a->render_callback = u->render_callback;
            a->render_user = u->render_user;
        }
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
