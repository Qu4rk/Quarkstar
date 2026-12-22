/* Quarkstar Windows Media Foundation media backend (C runtime, Phase 6).
 * Original code; no game data. Decodes H.264/AAC MP4 (and other containers
 * supported by the OS Source Reader) to RGB32->RGBA8888 video and PCM16
 * stereo audio, and decodes MP3 audio buffers through the same OS decoder.
 * The OS Media Foundation stack is used directly (no bundled codec DLLs).
 * On non-Windows hosts every entry point reports unavailable/unsupported. */
#ifndef QS_MEDIA_WIN_H
#define QS_MEDIA_WIN_H

#include <stdint.h>

#include "qs_media.h"
#include "qs_mixer.h"

typedef struct QsMfMedia {
    int initialized;
    int opened;
    uint32_t width;
    uint32_t height;
    uint32_t duration_ms;
    uint32_t video_frames;
    uint32_t audio_frames;
    uint32_t audio_sample_rate;
    int has_audio;
    QsPcm audio;
    char url[256];
    char error[160];
    void *impl; /* opaque platform reader state */
    QsMediaBackend backend; /* bound vtable with user == this */
} QsMfMedia;

int qs_mf_available(void);
void qs_mf_media_init(QsMfMedia *mf);
int qs_mf_media_open(QsMfMedia *mf, const char *path);
void qs_mf_media_close(QsMfMedia *mf);
/* Decode video frame `frame_index` (sequential; resets/seeks on rewind) into
 * tightly packed RGBA8888. Returns QS_OK, QS_ERR_ARG/RANGE, or a negative
 * media error when the stream ends or decoding fails. */
int qs_mf_media_decode_video(QsMfMedia *mf, uint64_t frame_index,
                             uint8_t *rgba, uint32_t rgba_len);
/* Open `path` through qs_media_open_backend using this object's embedded
 * backend vtable. The QsMfMedia must outlive the QsMediaPlayer binding. */
int qs_mf_media_open_player(QsMfMedia *mf, QsMediaPlayer *player,
                            const char *path);
/* Borrowed decoded cutscene audio (interleaved stereo float, 48 kHz) or NULL
 * when the media has no decodable audio track. */
const QsPcm *qs_mf_media_audio(const QsMfMedia *mf);

/* Implemented in qs_media_win.c; declared in qs_mixer.h. */
int qs_mp3_decode(const uint8_t *data, uint32_t len, QsPcm *out);

#endif
