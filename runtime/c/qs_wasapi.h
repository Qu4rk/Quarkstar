/* Quarkstar Windows WASAPI shared-mode audio device (C runtime, Phase 6).
 * Original code; no game data. Implements the queued QsAudioDeviceBackend
 * contract on top of Windows WASAPI shared playback (AUDCLNT_SHAREMODE_SHARED
 * with AUTOCONVERTPCM) so the mixer/A-V clock feed a real Windows endpoint
 * without blocking the host thread. A dedicated render thread owns the COM
 * objects and drains a bounded PCM16 ring; the host pump only appends chunks.
 * On non-Windows hosts every entry point reports unavailable/unsupported. */
#ifndef QS_WASAPI_H
#define QS_WASAPI_H

#include <stdint.h>

#include "qs_audio_device.h"

struct QsHost;

typedef struct QsWasapiDevice {
    int initialized;
    int opened;
    int paused;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t frames_per_chunk;
    uint64_t frames_submitted;
    uint64_t frames_played;
    uint32_t underruns;
    uint32_t queue_failures;
    uint32_t pause_calls;
    uint32_t buffer_frames;
    int device_ok;
    void *impl; /* opaque platform state */
    char error[160];
} QsWasapiDevice;

void qs_wasapi_device_init(QsWasapiDevice *dev);
/* 1 when this build includes the Windows WASAPI backend. */
int qs_wasapi_available(void);
/* Backend vtable whose user pointer is a QsWasapiDevice*. */
const QsAudioDeviceBackend *qs_wasapi_device_backend(void);

/* Open the WASAPI queue through a QsHost's audio device slot. The caller owns
 * `dev` and keeps it alive until qs_host_audio_close_wasapi(). */
int qs_host_audio_open_wasapi(struct QsHost *h, QsWasapiDevice *dev);
void qs_host_audio_close_wasapi(struct QsHost *h, QsWasapiDevice *dev);

#endif
