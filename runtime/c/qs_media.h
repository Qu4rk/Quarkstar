/* Quarkstar media playback state machine (C runtime, Phase 6).
 * Original code; no game data. Models the MediaPlayer video state machine and
 * drives it from the audio-clock helpers. Media Foundation decode is the
 * Phase 2 Spike 6 validated Windows backend; on this host no decoder is bound,
 * so playback is an explicit, counted, logged skip (frames_skipped) unless a
 * host video sink is attached. U-08 remains a Phase 6/7 codec-reachability
 * question.
 */
#ifndef QS_MEDIA_H
#define QS_MEDIA_H

#include <stdint.h>

struct QsVideo;

typedef enum QsMediaState {
    QS_MEDIA_IDLE = 0,
    QS_MEDIA_LOADING,
    QS_MEDIA_PLAYING,
    QS_MEDIA_PAUSED,
    QS_MEDIA_STOPPED,
    QS_MEDIA_FINISHED
} QsMediaState;

/* Optional host video decoder backend (for example a Media Foundation
 * wrapper). open fills width/height/duration (all in pixels/ms); decode_frame
 * writes tightly packed RGBA8888 (width*height*4 bytes) for frame_index.
 * The built-in Y4M decoder remains the default when no backend is bound. */
typedef struct QsMediaBackend {
    void *user;
    int (*open)(void *user, const char *url, uint32_t *width,
                uint32_t *height, uint32_t *duration_ms);
    void (*close)(void *user);
    int (*decode_frame)(void *user, uint64_t frame_index, uint32_t width,
                        uint32_t height, uint8_t *rgba, uint32_t rgba_len);
} QsMediaBackend;

typedef struct QsMediaPlayer {
    int initialized;
    int state;
    int video_decode_bound;
    const QsMediaBackend *backend;
    int backend_active;
    char url[256];
    uint32_t duration_ms;
    uint32_t position_ms;
    uint32_t width;
    uint32_t height;
    float volume;
    int loop;
    int audio_track;
    uint64_t audio_frames_base;
    uint64_t video_frames_emitted;
    uint32_t load_calls;
    uint32_t play_calls;
    uint32_t pause_calls;
    uint32_t stop_calls;
    uint32_t frames_due;
    uint32_t frames_presented;
    uint32_t frames_skipped;
    uint32_t frames_decoded;
    uint32_t video_frame_index;
    int base_pending; /* next tick re-bases the audio clock */
    int video_loop;
    struct QsVideo *video; /* optional decoded Y4M stream, owned */
    uint8_t *frame_rgba;   /* last decoded RGBA8888 frame, owned */
    uint32_t frame_len;
    int (*video_sink)(void *ctx, uint64_t frame_index);
    void *video_sink_ctx;
    char last_log[160];
} QsMediaPlayer;

void qs_media_init(QsMediaPlayer *m);
void qs_media_destroy(QsMediaPlayer *m);
int qs_media_open(QsMediaPlayer *m, const char *url, uint32_t duration_ms,
                  uint32_t width, uint32_t height);
int qs_media_play(QsMediaPlayer *m);
int qs_media_pause(QsMediaPlayer *m);
int qs_media_stop(QsMediaPlayer *m);
int qs_media_set_loop(QsMediaPlayer *m, int loop);
int qs_media_set_volume(QsMediaPlayer *m, float volume);
int qs_media_set_audio_track(QsMediaPlayer *m, int enabled);
/* Bind a host video sink callback: called once per due video frame with the
 * player and the due video frame index; returning 1 counts the frame as
 * presented, 0 counts it as skipped. NULL keeps the explicit logged skip. */
void qs_media_set_video_sink(QsMediaPlayer *m,
                             int (*sink)(void *ctx, uint64_t frame_index),
                             void *ctx);
/* Open a Y4M video file as the media source: sets width/height/duration_ms
 * from the stream and decodes real RGBA8888 frames on qs_media_tick. Replaces
 * a previous video. Returns QS_OK, QS_ERR_NOT_FOUND or QS_VIDEO_ERR_FORMAT. */
int qs_media_open_video(QsMediaPlayer *m, const char *path);
void qs_media_close_video(QsMediaPlayer *m);
/* Bind a host decoder backend without opening media. Passing NULL detaches the
 * current backend. Returns QS_OK or QS_ERR_ARG. */
int qs_media_set_backend(QsMediaPlayer *m, const QsMediaBackend *backend);
/* Open a URL through a host decoder backend: queries dimensions and duration
 * from open(), allocates the frame buffer and decodes on qs_media_tick. */
int qs_media_open_backend(QsMediaPlayer *m, const QsMediaBackend *backend,
                          const char *url);
void qs_media_close_backend(QsMediaPlayer *m);
/* Last decoded RGBA8888 frame (width x height x 4) after qs_media_tick; NULL
 * while no frame has been decoded. */
const uint8_t *qs_media_frame_rgba(const QsMediaPlayer *m, uint32_t *width,
                                   uint32_t *height);
/* Advance playback using the audio clock: `clock_audio_frames` is the current
 * total audio clock frame count. Returns the number of video frames due this
 * tick (presented or skipped). With a Y4M video attached each due frame is
 * decoded to RGBA8888 (frames_decoded increments) and passed to the sink when
 * set; otherwise decode success counts as presented. */
uint32_t qs_media_tick(QsMediaPlayer *m, uint64_t clock_audio_frames,
                       uint32_t sample_rate, uint32_t fps_num,
                       uint32_t fps_den);

#endif
