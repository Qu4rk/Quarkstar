/* Quarkstar host audio-device queue abstraction (C runtime, Phase 6). */
#include "qs_audio_device.h"

#include "qs_loader.h"
#include "qs_mixer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void device_error(QsAudioDevice *dev, const char *msg, int code) {
    if (dev != NULL) {
        snprintf(dev->error, sizeof dev->error, "%s (%d)", msg, code);
    }
}

void qs_audio_device_init(QsAudioDevice *dev, uint32_t sample_rate,
                          uint32_t frames_per_chunk) {
    if (dev == NULL) {
        return;
    }
    memset(dev, 0, sizeof *dev);
    dev->sample_rate = sample_rate != 0u ? sample_rate : QS_MIXER_SAMPLE_RATE;
    if (frames_per_chunk == 0u) {
        frames_per_chunk = 1024u;
    }
    if (frames_per_chunk > QS_AUDIO_DEVICE_MAX_FRAMES) {
        frames_per_chunk = QS_AUDIO_DEVICE_MAX_FRAMES;
    }
    dev->frames_per_chunk = frames_per_chunk;
    dev->channels = 2u;
    dev->initialized = 1;
}

int qs_audio_device_open(QsAudioDevice *dev,
                         const QsAudioDeviceBackend *backend, void *user) {
    size_t pcm_bytes, mix_bytes;
    if (dev == NULL || !dev->initialized || backend == NULL ||
        backend->queue == NULL) {
        return QS_ERR_ARG;
    }
    if (dev->opened) {
        qs_audio_device_close(dev);
    }
    if (backend->open != NULL) {
        int rc = backend->open(user, dev->sample_rate, dev->channels,
                               dev->frames_per_chunk);
        if (rc != 0) {
            device_error(dev, "audio device backend open failed", rc);
            return QS_ERR_UNSUPPORTED;
        }
    }
    pcm_bytes = (size_t)dev->frames_per_chunk * dev->channels *
                sizeof(int16_t);
    mix_bytes = (size_t)dev->frames_per_chunk * 2u * sizeof(float);
    dev->pcm = (int16_t *)malloc(pcm_bytes);
    dev->mix = (float *)malloc(mix_bytes);
    if (dev->pcm == NULL || dev->mix == NULL) {
        free(dev->pcm);
        free(dev->mix);
        dev->pcm = NULL;
        dev->mix = NULL;
        if (backend->close != NULL) {
            backend->close(user);
        }
        return QS_ERR_NOMEM;
    }
    dev->backend = backend;
    dev->user = user;
    dev->opened = 1;
    dev->paused = 0;
    dev->error[0] = '\0';
    if (backend->set_paused != NULL) {
        (void)backend->set_paused(user, 0);
    }
    return QS_OK;
}

void qs_audio_device_close(QsAudioDevice *dev) {
    if (dev == NULL) {
        return;
    }
    if (dev->opened && dev->backend != NULL && dev->backend->close != NULL) {
        dev->backend->close(dev->user);
    }
    free(dev->pcm);
    free(dev->mix);
    dev->pcm = NULL;
    dev->mix = NULL;
    dev->opened = 0;
    dev->paused = 0;
    dev->backend = NULL;
    dev->user = NULL;
}

void qs_audio_device_destroy(QsAudioDevice *dev) {
    if (dev == NULL) {
        return;
    }
    qs_audio_device_close(dev);
    memset(dev, 0, sizeof *dev);
}

int qs_audio_device_set_paused(QsAudioDevice *dev, int paused) {
    if (dev == NULL || !dev->initialized) {
        return QS_ERR_ARG;
    }
    dev->paused = paused != 0 ? 1 : 0;
    if (dev->opened && dev->backend != NULL &&
        dev->backend->set_paused != NULL) {
        (void)dev->backend->set_paused(dev->user, dev->paused);
    }
    return QS_OK;
}

int qs_audio_device_pump(QsAudioDevice *dev, QsAudio *audio,
                         uint32_t max_chunks, uint32_t *chunks_out) {
    return qs_audio_device_pump_to(dev, audio, max_chunks, 2u, chunks_out);
}

int qs_audio_device_pump_to(QsAudioDevice *dev, QsAudio *audio,
                            uint32_t max_chunks, uint32_t target_chunks,
                            uint32_t *chunks_out) {
    uint32_t chunks = 0u;
    uint32_t chunk_bytes;
    uint32_t target;
    if (chunks_out != NULL) {
        *chunks_out = 0u;
    }
    if (dev == NULL || audio == NULL || chunks_out == NULL) {
        return QS_ERR_ARG;
    }
    if (!dev->opened || dev->backend == NULL || dev->backend->queue == NULL) {
        return QS_ERR_NOT_FOUND;
    }
    if (dev->paused) {
        return QS_OK;
    }
    if (max_chunks == 0u) {
        max_chunks = 1u;
    }
    dev->pump_calls++;
    chunk_bytes = dev->frames_per_chunk * dev->channels * 2u;
    if (target_chunks == 0u) {
        target_chunks = 2u;
    }
    target = chunk_bytes * target_chunks;
    while (chunks < max_chunks) {
        uint32_t queued = 0u;
        uint32_t due = 0u;
        if (dev->backend->queued_bytes != NULL) {
            queued = dev->backend->queued_bytes(dev->user);
        }
        if (queued >= target) {
            break;
        }
        if (qs_audio_render(audio, dev->mix, dev->frames_per_chunk, &due) !=
            QS_OK) {
            break;
        }
        if (dev->channels == 2u) {
            qs_mixer_quantize_s16(dev->mix, dev->pcm, dev->frames_per_chunk * 2u);
        } else {
            uint32_t f;
            for (f = 0u; f < dev->frames_per_chunk; f++) {
                float s = (dev->mix[f * 2u] + dev->mix[f * 2u + 1u]) * 0.5f;
                int v;
                if (s > 1.0f) {
                    s = 1.0f;
                }
                if (s < -1.0f) {
                    s = -1.0f;
                }
                v = (int)(s * 32767.0f);
                if (v < -32768) {
                    v = -32768;
                }
                if (v > 32767) {
                    v = 32767;
                }
                dev->pcm[f] = (int16_t)v;
            }
        }
        if (dev->backend->queue(dev->user, dev->pcm, chunk_bytes) != 0) {
            dev->queue_failures++;
            device_error(dev, "audio device queue failed", 1);
            break;
        }
        chunks++;
        dev->chunks_queued++;
        dev->frames_queued += dev->frames_per_chunk;
    }
    *chunks_out = chunks;
    return QS_OK;
}
