/* Quarkstar portable video decoder (C runtime, Phase 6 / U-08).
 * Original code; no game data.
 *
 * Decodes uncompressed YUV4MPEG2 (Y4M) streams -- the simple, fully specified
 * uncompressed video interchange format -- to RGBA8888 frames for the software
 * GLES presentation path and the qs_media state machine. Formats: 4:2:0
 * (420jpeg/420mpeg2/420paldv), 4:2:2 and 4:4:4 planar 8-bit, plus mono.
 * Compressed game/video codecs (H.264/AAC etc.) need the Windows Media
 * Foundation or FFmpeg backend documented in ADR-0004; a stream outside this
 * decoder fails explicitly instead of being guessed. */
#ifndef QS_VIDEO_H
#define QS_VIDEO_H

#include <stdint.h>

#define QS_VIDEO_MAX_FRAMES 200000u
#define QS_VIDEO_ERR_FORMAT (-40)

typedef struct QsVideo {
    uint8_t *owned;      /* file buffer when opened from a path, owned */
    uint32_t owned_len;
    const uint8_t *data; /* Y4M stream (borrowed or owned) */
    uint32_t len;
    uint32_t width;
    uint32_t height;
    uint32_t fps_num;
    uint32_t fps_den;
    uint32_t frame_count;
    uint32_t *frame_offsets; /* payload offset of each FRAME, owned */
    uint32_t *frame_lengths;
    uint32_t colorspace; /* 0=420, 1=422, 2=444, 3=mono */
    uint32_t frame_size;
    char error[96];
} QsVideo;

/* Open a Y4M stream from borrowed memory (caller keeps `data` alive) or from a
 * file (read into an owned buffer, capped at 512 MiB). Returns QS_OK, QS_OK,
 * QS_ERR_ARG, QS_ERR_NOMEM, QS_VIDEO_ERR_FORMAT or QS_ERR_NOT_FOUND. */
int qs_video_open_memory(const uint8_t *data, uint32_t len, QsVideo **out);
int qs_video_open_file(const char *path, QsVideo **out);
void qs_video_destroy(QsVideo *v);

/* Decode frame `index` (modulo frame_count) into RGBA8888 `out` (width * height
 * * 4 bytes). Returns QS_OK, QS_ERR_ARG, QS_ERR_RANGE or QS_VIDEO_ERR_FORMAT. */
int qs_video_read_frame(QsVideo *v, uint32_t index, uint8_t *out,
                        uint32_t out_len);
/* Duration in milliseconds from frame_count and frame rate. */
uint32_t qs_video_duration_ms(const QsVideo *v);

#endif
