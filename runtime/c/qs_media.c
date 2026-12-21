/* Quarkstar media playback state machine (C runtime, Phase 6).
 * Original code; no game data. */
#include "qs_media.h"

#include "qs_loader.h"
#include "qs_mixer.h"
#include "qs_video.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void qs_media_init(QsMediaPlayer *m) {
    if (m == NULL) {
        return;
    }
    memset(m, 0, sizeof *m);
    m->initialized = 1;
    m->state = QS_MEDIA_IDLE;
    m->volume = 1.0f;
    m->audio_track = 1;
    snprintf(m->last_log, sizeof m->last_log, "media: idle");
}

static void media_backend_close_active(QsMediaPlayer *m) {
    if (m->backend_active && m->backend != NULL &&
        m->backend->close != NULL) {
        m->backend->close(m->backend->user);
    }
    m->backend_active = 0;
}

void qs_media_destroy(QsMediaPlayer *m) {
    if (m == NULL) {
        return;
    }
    media_backend_close_active(m);
    m->backend = NULL;
    qs_media_close_video(m);
    memset(m, 0, sizeof *m);
}

int qs_media_open(QsMediaPlayer *m, const char *url, uint32_t duration_ms,
                  uint32_t width, uint32_t height) {
    if (m == NULL || !m->initialized || url == NULL || url[0] == '\0') {
        return QS_ERR_ARG;
    }
    snprintf(m->url, sizeof m->url, "%s", url);
    m->duration_ms = duration_ms;
    m->position_ms = 0u;
    m->width = width;
    m->height = height;
    m->audio_frames_base = 0u;
    m->video_frames_emitted = 0u;
    m->state = QS_MEDIA_LOADING;
    m->load_calls++;
    snprintf(m->last_log, sizeof m->last_log, "media: opened %.145s", m->url);
    return QS_OK;
}

int qs_media_play(QsMediaPlayer *m) {
    if (m == NULL || !m->initialized) {
        return QS_ERR_ARG;
    }
    if (m->state == QS_MEDIA_IDLE || m->state == QS_MEDIA_LOADING ||
        m->state == QS_MEDIA_PAUSED || m->state == QS_MEDIA_STOPPED ||
        m->state == QS_MEDIA_FINISHED) {
        if (m->state == QS_MEDIA_FINISHED) {
            m->position_ms = 0u;
            m->video_frames_emitted = 0u;
            m->video_frame_index = 0u;
            m->audio_frames_base = 0u;
            m->base_pending = 1;
        }
        m->state = QS_MEDIA_PLAYING;
        m->play_calls++;
        snprintf(m->last_log, sizeof m->last_log, "media: playing");
    }
    return QS_OK;
}

int qs_media_pause(QsMediaPlayer *m) {
    if (m == NULL || !m->initialized) {
        return QS_ERR_ARG;
    }
    if (m->state == QS_MEDIA_PLAYING) {
        m->state = QS_MEDIA_PAUSED;
        m->pause_calls++;
        snprintf(m->last_log, sizeof m->last_log, "media: paused");
    }
    return QS_OK;
}

int qs_media_stop(QsMediaPlayer *m) {
    if (m == NULL || !m->initialized) {
        return QS_ERR_ARG;
    }
    m->state = QS_MEDIA_STOPPED;
    m->position_ms = 0u;
    m->audio_frames_base = 0u;
    m->video_frames_emitted = 0u;
    m->video_frame_index = 0u;
    m->stop_calls++;
    snprintf(m->last_log, sizeof m->last_log, "media: stopped");
    return QS_OK;
}

int qs_media_set_loop(QsMediaPlayer *m, int loop) {
    if (m == NULL || !m->initialized) {
        return QS_ERR_ARG;
    }
    m->loop = loop != 0 ? 1 : 0;
    return QS_OK;
}

int qs_media_set_volume(QsMediaPlayer *m, float volume) {
    if (m == NULL || !m->initialized || volume < 0.0f || volume > 1.0f) {
        return QS_ERR_RANGE;
    }
    m->volume = volume;
    return QS_OK;
}

int qs_media_set_audio_track(QsMediaPlayer *m, int enabled) {
    if (m == NULL || !m->initialized) {
        return QS_ERR_ARG;
    }
    m->audio_track = enabled != 0 ? 1 : 0;
    return QS_OK;
}

void qs_media_set_video_sink(QsMediaPlayer *m,
                             int (*sink)(void *ctx, uint64_t frame_index),
                             void *ctx) {
    if (m == NULL) {
        return;
    }
    m->video_sink = sink;
    m->video_sink_ctx = ctx;
    m->video_decode_bound = sink != NULL ? 1 : 0;
}

int qs_media_open_video(QsMediaPlayer *m, const char *path) {
    QsVideo *v = NULL;
    int st;
    if (m == NULL || !m->initialized || path == NULL || path[0] == '\0') {
        return QS_ERR_ARG;
    }
    st = qs_video_open_file(path, &v);
    if (st != QS_OK || v == NULL) {
        return st != QS_OK ? st : QS_VIDEO_ERR_FORMAT;
    }
    qs_media_close_video(m);
    m->video = v;
    m->width = v->width;
    m->height = v->height;
    m->duration_ms = qs_video_duration_ms(v);
    m->frame_len = m->width * m->height * 4u;
    m->frame_rgba = (uint8_t *)malloc(m->frame_len);
    if (m->frame_rgba == NULL) {
        qs_video_destroy(v);
        m->video = NULL;
        m->frame_len = 0u;
        return QS_ERR_NOMEM;
    }
    snprintf(m->url, sizeof m->url, "%s", path);
    m->position_ms = 0u;
    m->audio_frames_base = 0u;
    m->video_frames_emitted = 0u;
    m->frames_decoded = 0u;
    m->video_frame_index = 0u;
    m->video_decode_bound = 1;
    m->state = QS_MEDIA_LOADING;
    m->load_calls++;
    snprintf(m->last_log, sizeof m->last_log, "media: opened video %ux%u %u ms",
             m->width, m->height, m->duration_ms);
    return QS_OK;
}

void qs_media_close_video(QsMediaPlayer *m) {
    if (m == NULL) {
        return;
    }
    if (m->video != NULL) {
        qs_video_destroy(m->video);
        m->video = NULL;
    }
    if (m->frame_rgba != NULL) {
        free(m->frame_rgba);
        m->frame_rgba = NULL;
    }
    m->frame_len = 0u;
    m->frames_decoded = 0u;
    m->video_frame_index = 0u;
}

int qs_media_set_backend(QsMediaPlayer *m, const QsMediaBackend *backend) {
    if (m == NULL || !m->initialized) {
        return QS_ERR_ARG;
    }
    if (m->backend != NULL) {
        media_backend_close_active(m);
    }
    m->backend = backend;
    if (backend != NULL) {
        m->video_decode_bound = 1;
    } else if (m->video == NULL && m->video_sink == NULL) {
        m->video_decode_bound = 0;
    }
    return QS_OK;
}

int qs_media_open_backend(QsMediaPlayer *m, const QsMediaBackend *backend,
                          const char *url) {
    uint32_t w = 0u, h = 0u, dur = 0u;
    int rc;
    if (m == NULL || !m->initialized || backend == NULL ||
        backend->open == NULL || backend->decode_frame == NULL || url == NULL ||
        url[0] == '\0') {
        return QS_ERR_ARG;
    }
    qs_media_close_video(m);
    if (m->backend != NULL) {
        media_backend_close_active(m);
    }
    m->backend = NULL;
    rc = backend->open(backend->user, url, &w, &h, &dur);
    if (rc != 0 || w == 0u || h == 0u) {
        snprintf(m->last_log, sizeof m->last_log,
                 "media: backend open failed (%d)", rc);
        return QS_ERR_UNSUPPORTED;
    }
    m->frame_len = w * h * 4u;
    m->frame_rgba = (uint8_t *)malloc(m->frame_len);
    if (m->frame_rgba == NULL) {
        if (backend->close != NULL) {
            backend->close(backend->user);
        }
        m->frame_len = 0u;
        return QS_ERR_NOMEM;
    }
    memset(m->frame_rgba, 0, m->frame_len);
    m->backend = backend;
    m->backend_active = 1;
    m->video_decode_bound = 1;
    m->width = w;
    m->height = h;
    m->duration_ms = dur;
    m->position_ms = 0u;
    m->audio_frames_base = 0u;
    m->video_frames_emitted = 0u;
    m->frames_decoded = 0u;
    m->video_frame_index = 0u;
    m->base_pending = 0;
    m->state = QS_MEDIA_LOADING;
    m->load_calls++;
    snprintf(m->url, sizeof m->url, "%s", url);
    snprintf(m->last_log, sizeof m->last_log,
             "media: opened backend %s %ux%u %u ms", url, w, h, dur);
    return QS_OK;
}

void qs_media_close_backend(QsMediaPlayer *m) {
    const QsMediaBackend *backend;
    if (m == NULL) {
        return;
    }
    backend = m->backend;
    media_backend_close_active(m);
    m->backend = NULL;
    if (backend != NULL && m->video == NULL) {
        free(m->frame_rgba);
        m->frame_rgba = NULL;
        m->frame_len = 0u;
    }
    m->frames_decoded = 0u;
    m->video_frame_index = 0u;
    m->video_decode_bound = (m->video != NULL || m->video_sink != NULL) ? 1 : 0;
}

const uint8_t *qs_media_frame_rgba(const QsMediaPlayer *m, uint32_t *width,
                                   uint32_t *height) {
    if (m == NULL || m->frame_rgba == NULL || m->frames_decoded == 0u) {
        return NULL;
    }
    if (width != NULL) {
        *width = m->width;
    }
    if (height != NULL) {
        *height = m->height;
    }
    return m->frame_rgba;
}

uint32_t qs_media_tick(QsMediaPlayer *m, uint64_t clock_audio_frames,
                       uint32_t sample_rate, uint32_t fps_num,
                       uint32_t fps_den) {
    uint64_t elapsed_frames, frame_now, due_count, i;
    uint32_t presented = 0u;

    if (m == NULL || !m->initialized || m->state != QS_MEDIA_PLAYING ||
        m->duration_ms == 0u) {
        return 0u;
    }
    if (m->base_pending) {
        if (m->audio_frames_base == 0u) {
            m->audio_frames_base = clock_audio_frames;
        }
        m->base_pending = 0;
    } else if (clock_audio_frames < m->audio_frames_base) {
        m->audio_frames_base = clock_audio_frames;
    }
    elapsed_frames = clock_audio_frames - m->audio_frames_base;
    frame_now = qs_avclock_frame_for_audio(elapsed_frames, sample_rate,
                                           fps_num, fps_den);
    if (frame_now <= m->video_frames_emitted) {
        return 0u;
    }
    due_count = frame_now - m->video_frames_emitted;
    if (due_count > 4096u) {
        due_count = 4096u;
    }
    for (i = 0u; i < due_count; i++) {
        uint64_t idx = m->video_frames_emitted;
        int ok = 0;
        if (m->backend != NULL && m->backend_active &&
            m->backend->decode_frame != NULL && m->frame_rgba != NULL) {
            int dst = m->backend->decode_frame(m->backend->user, idx,
                                               m->width, m->height,
                                               m->frame_rgba, m->frame_len);
            if (dst == 0) {
                m->frames_decoded++;
                m->video_frame_index = (uint32_t)idx;
                ok = 1;
                if (m->video_sink != NULL) {
                    ok = m->video_sink(m->video_sink_ctx, idx) != 0;
                }
            } else {
                m->frames_skipped++;
                m->frames_due++;
                m->video_frames_emitted++;
                snprintf(m->last_log, sizeof m->last_log,
                         "media: backend frame %llu decode failed (%d)",
                         (unsigned long long)idx, dst);
                continue;
            }
        } else if (m->video != NULL && m->frame_rgba != NULL) {
            uint32_t fidx = (uint32_t)(idx % m->video->frame_count);
            int dst = qs_video_read_frame(m->video, fidx, m->frame_rgba,
                                          m->frame_len);
            if (dst == QS_OK) {
                m->frames_decoded++;
                m->video_frame_index = fidx;
                ok = 1;
                if (m->video_sink != NULL) {
                    ok = m->video_sink(m->video_sink_ctx, idx) != 0;
                }
            } else {
                m->frames_skipped++;
                m->frames_due++;
                m->video_frames_emitted++;
                snprintf(m->last_log, sizeof m->last_log,
                         "media: frame %u decode failed (%d)", fidx, dst);
                continue;
            }
        } else if (m->video_decode_bound && m->video_sink != NULL) {
            ok = m->video_sink(m->video_sink_ctx, idx) != 0;
        }
        if (ok) {
            presented++;
        } else {
            m->frames_skipped++;
        }
        m->frames_due++;
        m->video_frames_emitted++;
    }
    m->frames_presented += presented;
    if (sample_rate > 0u) {
        m->position_ms =
            (uint32_t)((elapsed_frames * 1000u) / (uint64_t)sample_rate);
    }
    if (m->position_ms >= m->duration_ms) {
        if (m->loop) {
            m->position_ms = 0u;
            m->audio_frames_base = clock_audio_frames;
            m->video_frames_emitted = 0u;
        } else {
            m->state = QS_MEDIA_FINISHED;
            m->position_ms = m->duration_ms;
            snprintf(m->last_log, sizeof m->last_log, "media: finished");
        }
    }
    return (uint32_t)due_count;
}
