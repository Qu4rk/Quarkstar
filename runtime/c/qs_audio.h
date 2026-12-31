/* Quarkstar AudioToolbox / AudioSession / AudioUnit host shims (C runtime).
 * Original code; no game data. Lifter/runtime counterpart of the reference
 * runtime's runtime/audio.py: component discovery, unit instances, session
 * initialize/active/property calls, unit properties (including the render
 * callback at property 23), initialize/uninitialize and output start/stop.
 * Audio starts as a headless recorder; qs_audio_attach_mixer/qs_audio_render
 * connect the host mixer and audio-driven clock, and qs_audio_device pumps
 * queued PCM to a backend (QsHost SDL queue or Windows WASAPI shared mode).
 */
#ifndef QS_AUDIO_H
#define QS_AUDIO_H

#include <stdint.h>

#include "qs_exec.h"
#include "qs_heap.h"
#include "qs_loader.h"
#include "qs_mixer.h"

#define QS_AUDIO_MAX_UNITS 32u

typedef struct QsAudioUnit {
    int used;
    uint32_t handle;
    uint32_t component;
    int initialized;
    int started;
    uint32_t render_callback;
    uint32_t render_user;
    uint32_t set_property_calls;
    uint32_t last_property;
    uint32_t last_scope;
    uint32_t last_element;
    uint32_t last_data;
    uint32_t last_size;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t bits_per_channel;
    uint32_t bytes_per_frame;
    uint32_t bytes_per_packet;
    uint32_t format_flags;
    uint32_t format_id;
    int format_valid;
} QsAudioUnit;

typedef struct QsAudio {
    QsGuestMemory *mem;
    QsHeap *heap;
    uint32_t component;
    QsAudioUnit units[QS_AUDIO_MAX_UNITS];
    uint32_t render_callback;
    uint32_t render_user;
    uint32_t active_unit;
    uint32_t interruption_callback;
    uint32_t interruption_user;
    int session_initialized;
    int session_active;
    int started;
    uint32_t import_calls;
    uint32_t component_finds;
    uint32_t units_created;
    uint32_t units_disposed;
    uint32_t render_property_sets;
    uint32_t session_get_calls;
    uint32_t session_set_calls;
    uint32_t output_starts;
    uint32_t output_stops;
    QsMixer *mixer; /* borrowed host mixer (optional) */
    QsAvClock clock;
    int clock_paused;
    uint64_t rendered_audio_frames;
    uint32_t video_frames_due;
    uint32_t render_calls;
    uint32_t preferred_sample_rate;
    uint32_t stream_sample_rate;
    uint32_t stream_channels;
    uint32_t stream_bytes_per_frame;
    uint32_t stream_bits_per_channel;
    uint32_t stream_format_valid;
    uint32_t stream_format_flags;
    /* Guest AudioUnit render callback PCM ring (interleaved stereo float).
     * host_pump_audio_callback pushes the PCM the guest callback wrote and
     * qs_audio_render drains it to the host audio device. */
    float *guest_ring;
    uint32_t guest_ring_cap;
    uint32_t guest_ring_head;
    uint32_t guest_ring_count;
    uint64_t guest_frames_pushed;
    uint64_t guest_frames_dropped;
    uint64_t guest_frames_rendered;
} QsAudio;

void qs_audio_init(QsAudio *a, QsGuestMemory *mem, QsHeap *heap);
void qs_audio_destroy(QsAudio *a);
/* Register the 12 callable AudioToolbox/AudioSession/AudioUnit import names. */
int qs_audio_register_imports(QsImportBridge *b, QsAudio *a);

/* Find a unit record by its guest handle VA (NULL when absent). */
const QsAudioUnit *qs_audio_find_unit(const QsAudio *a, uint32_t handle);

/* Host mixer / audio-driven A-V clock wiring (Phase 6). The mixer is borrowed
 * and must outlive the QsAudio. */
void qs_audio_attach_mixer(QsAudio *a, QsMixer *m);
void qs_audio_set_av_timing(QsAudio *a, uint32_t sample_rate, uint32_t fps_num,
                            uint32_t fps_den);
void qs_audio_set_paused(QsAudio *a, int paused);
/* Render `frames` interleaved stereo float frames through the attached mixer
 * (silence when none/paused/not started) and advance the audio clock. On
 * success `*video_due_out` (when non-NULL) receives the number of video frames
 * now due. Returns QS_OK or QS_ERR_ARG. */
int qs_audio_render(QsAudio *a, float *out, uint32_t frames,
                    uint32_t *video_due_out);
uint64_t qs_audio_clock_frames(const QsAudio *a);

/* Queue PCM written by the guest AudioUnit render callback (Phase 6). Accepts
 * interleaved linear PCM: 8/16/24/32-bit integer (two's complement, little or
 * big endian per CoreAudio flags bit 1) or 32/64-bit float (flags bit 0);
 * mono is duplicated to stereo and channels above two are dropped. The ring
 * is bounded; when full, the oldest frames drop (counted). */
int qs_audio_guest_push(QsAudio *a, const void *pcm, uint32_t frames,
                        uint32_t bytes_per_frame, uint32_t channels,
                        uint32_t bits_per_channel, uint32_t format_flags);
void qs_audio_guest_clear(QsAudio *a);

#endif
