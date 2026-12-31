/* Quarkstar host audio-device queue abstraction (C runtime, Phase 6).
 * Original code; no game data. Connects the audio A/V clock and mixer to a
 * pluggable queued PCM backend (SDL2, Windows WASAPI via qs_wasapi, or a test
 * double).
 * The backend reports queued bytes; the device fills the queue up to a small
 * watermark in fixed chunks so output devices never block guest execution.
 */
#ifndef QS_AUDIO_DEVICE_H
#define QS_AUDIO_DEVICE_H

#include <stdint.h>

#include "qs_audio.h"

#define QS_AUDIO_DEVICE_MAX_FRAMES 4096u

typedef struct QsAudioDeviceBackend {
    const char *name;
    /* Return 0 on success. */
    int (*open)(void *user, uint32_t sample_rate, uint32_t channels,
                uint32_t frames);
    void (*close)(void *user);
    int (*set_paused)(void *user, int paused);
    uint32_t (*queued_bytes)(void *user);
    /* Return 0 on success. */
    int (*queue)(void *user, const void *data, uint32_t bytes);
} QsAudioDeviceBackend;

typedef struct QsAudioDevice {
    int initialized;
    int opened;
    int paused;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t frames_per_chunk;
    const QsAudioDeviceBackend *backend;
    void *user;
    int16_t *pcm;
    float *mix;
    uint32_t pump_calls;
    uint32_t chunks_queued;
    uint64_t frames_queued;
    uint32_t queue_failures;
    char error[128];
} QsAudioDevice;

void qs_audio_device_init(QsAudioDevice *dev, uint32_t sample_rate,
                          uint32_t frames_per_chunk);
int qs_audio_device_open(QsAudioDevice *dev,
                         const QsAudioDeviceBackend *backend, void *user);
void qs_audio_device_close(QsAudioDevice *dev);
void qs_audio_device_destroy(QsAudioDevice *dev);
int qs_audio_device_set_paused(QsAudioDevice *dev, int paused);
/* Render and queue up to max_chunks chunks while the backend queue is below
 * two chunks. Returns QS_OK even when one queue call fails (the failure is
 * counted and recorded); returns QS_ERR_ARG/NOT_FOUND for invalid state. */
int qs_audio_device_pump(QsAudioDevice *dev, QsAudio *audio,
                         uint32_t max_chunks, uint32_t *chunks_out);
/* Same as qs_audio_device_pump, but fills the backend queue up to
 * target_chunks chunks (target_chunks 0 means the default two chunks). Used
 * to drain a guest PCM backlog produced during a large frame step. */
int qs_audio_device_pump_to(QsAudioDevice *dev, QsAudio *audio,
                            uint32_t max_chunks, uint32_t target_chunks,
                            uint32_t *chunks_out);

#endif
