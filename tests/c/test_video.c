/* Synthetic tests for the Y4M video decoder, qs_media video playback and the
 * WAV format / resample extensions. No game data. */
#include "qs_loader.h"
#include "qs_media.h"
#include "qs_mixer.h"
#include "qs_video.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            failures++;                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
        }                                                                    \
    } while (0)

/* Build a small 420 Y4M stream with `nframes` constant-luma frames. */
static uint32_t make_y4m_420(uint8_t *buf, uint32_t cap, uint32_t w,
                             uint32_t h, uint32_t frames) {
    uint32_t pos = 0u, f;
    uint32_t cw = (w + 1u) / 2u, ch = (h + 1u) / 2u;
    pos += (uint32_t)snprintf((char *)buf + pos, cap - pos,
                              "YUV4MPEG2 W%u H%u F30:1 Ip C420jpeg\n", w, h);
    for (f = 0u; f < frames; f++) {
        uint8_t yv = (uint8_t)(16u + (f == 0u ? 219u : 0u));
        uint32_t i;
        pos += (uint32_t)snprintf((char *)buf + pos, cap - pos, "FRAME\n");
        for (i = 0u; i < w * h; i++) {
            buf[pos++] = yv;
        }
        for (i = 0u; i < cw * ch; i++) {
            buf[pos++] = 128u;
        }
        for (i = 0u; i < cw * ch; i++) {
            buf[pos++] = 128u;
        }
    }
    return pos;
}

static void put_le16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t make_wav(uint8_t *out, uint32_t fmt_tag, uint32_t channels,
                         uint32_t rate, uint32_t bits, uint32_t block_align,
                         const uint8_t *payload, uint32_t payload_len) {
    uint32_t pos = 0u;
    memcpy(out + pos, "RIFF", 4u);
    pos += 4u;
    put_le32(out + pos, 36u + payload_len);
    pos += 4u;
    memcpy(out + pos, "WAVE", 4u);
    pos += 4u;
    memcpy(out + pos, "fmt ", 4u);
    pos += 4u;
    put_le32(out + pos, 16u);
    pos += 4u;
    put_le16(out + pos, fmt_tag);
    pos += 2u;
    put_le16(out + pos, channels);
    pos += 2u;
    put_le32(out + pos, rate);
    pos += 4u;
    put_le32(out + pos, rate * channels * bits / 8u);
    pos += 4u;
    put_le16(out + pos, block_align);
    pos += 2u;
    put_le16(out + pos, bits);
    pos += 2u;
    memcpy(out + pos, "data", 4u);
    pos += 4u;
    put_le32(out + pos, payload_len);
    pos += 4u;
    memcpy(out + pos, payload, payload_len);
    return pos + payload_len;
}

static int sink_calls = 0;
static int sink_result = 1;
static int test_sink(void *ctx, uint64_t idx) {
    (void)idx;
    sink_calls++;
    return *(int *)ctx * sink_result;
}

static void test_y4m_memory(void) {
    uint8_t buf[256];
    uint32_t len = make_y4m_420(buf, sizeof buf, 4u, 4u, 2u);
    QsVideo *v = NULL;
    uint8_t rgba[4u * 4u * 4u];
    int st = qs_video_open_memory(buf, len, &v);
    CHECK(st == QS_OK);
    CHECK(v != NULL);
    if (v == NULL) {
        return;
    }
    CHECK(v->width == 4u && v->height == 4u);
    CHECK(v->frame_count == 2u);
    CHECK(v->fps_num == 30u && v->fps_den == 1u);
    CHECK(v->colorspace == 0u);
    CHECK(qs_video_duration_ms(v) == 67u);
    CHECK(qs_video_read_frame(v, 0u, rgba, sizeof rgba) == QS_OK);
    CHECK(rgba[0] == 255u && rgba[1] == 255u && rgba[2] == 255u &&
          rgba[3] == 255u);
    CHECK(qs_video_read_frame(v, 1u, rgba, sizeof rgba) == QS_OK);
    CHECK(rgba[0] <= 1u && rgba[1] <= 1u && rgba[2] <= 1u && rgba[3] == 255u);
    /* Index wraps modulo frame count. */
    CHECK(qs_video_read_frame(v, 2u, rgba, sizeof rgba) == QS_OK);
    CHECK(rgba[0] == 255u);
    /* Too-small output buffer is rejected. */
    CHECK(qs_video_read_frame(v, 0u, rgba, 8u) == QS_ERR_RANGE);
    qs_video_destroy(v);

    /* Mono stream. */
    {
        static const char hdr[] = "YUV4MPEG2 W2 H2 F1:1 Ip Cmono\nFRAME\n";
        uint8_t m[64];
        uint32_t p = 0u;
        memcpy(m + p, hdr, sizeof hdr - 1u);
        p += (uint32_t)(sizeof hdr - 1u);
        m[p++] = 100u;
        m[p++] = 150u;
        m[p++] = 200u;
        m[p++] = 50u;
        CHECK(qs_video_open_memory(m, p, &v) == QS_OK);
        if (v != NULL) {
            CHECK(v->colorspace == 3u && v->frame_count == 1u);
            CHECK(qs_video_read_frame(v, 0u, rgba, sizeof rgba) == QS_OK);
            CHECK(rgba[0] == 100u && rgba[4] == 150u && rgba[8] == 200u &&
                  rgba[12] == 50u && rgba[3] == 255u);
            qs_video_destroy(v);
        }
    }
    /* Bad streams fail explicitly. */
    {
        static const char bad[] = "NOTY4M";
        CHECK(qs_video_open_memory((const uint8_t *)bad, 7u, &v) ==
              QS_ERR_ARG);
        CHECK(qs_video_open_memory((const uint8_t *)"YUV4MPEG2 W4 H4 CXYZ\n",
                                   22u, &v) == QS_VIDEO_ERR_FORMAT);
        CHECK(qs_video_open_memory((const uint8_t *)"YUV4MPEG2 W4 H4 F30:1\n",
                                   24u, &v) == QS_VIDEO_ERR_FORMAT);
    }
}

static void test_y4m_file(void) {
    uint8_t buf[256];
    uint32_t len = make_y4m_420(buf, sizeof buf, 4u, 4u, 1u);
    const char *path = "qs_video_test_tmp.y4m";
    FILE *f = fopen(path, "wb");
    QsVideo *v = NULL;
    uint8_t rgba[64];
    CHECK(f != NULL);
    if (f == NULL) {
        return;
    }
    fwrite(buf, 1u, len, f);
    fclose(f);
    CHECK(qs_video_open_file(path, &v) == QS_OK);
    if (v != NULL) {
        CHECK(v->frame_count == 1u);
        CHECK(qs_video_read_frame(v, 0u, rgba, sizeof rgba) == QS_OK);
        CHECK(rgba[0] == 255u);
        qs_video_destroy(v);
    }
    remove(path);
    CHECK(qs_video_open_file("qs_missing_video_file.y4m", &v) != QS_OK);
}

static void test_media_video(void) {
    uint8_t buf[512];
    uint32_t len = make_y4m_420(buf, sizeof buf, 4u, 4u, 4u);
    const char *path = "qs_media_test_tmp.y4m";
    FILE *f;
    QsMediaPlayer m;
    uint32_t w = 0u, h = 0u, due;
    const uint8_t *frame;

    f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f == NULL) {
        return;
    }
    fwrite(buf, 1u, len, f);
    fclose(f);

    qs_media_init(&m);
    CHECK(qs_media_open_video(&m, path) == QS_OK);
    CHECK(m.width == 4u && m.height == 4u && m.duration_ms > 0u);
    CHECK(qs_media_frame_rgba(&m, &w, &h) == NULL);
    CHECK(qs_media_play(&m) == QS_OK);
    /* 1600 audio frames at 48 kHz = 1/30 s -> 1 video frame due. */
    due = qs_media_tick(&m, 1600u, 48000u, 30u, 1u);
    CHECK(due == 1u);
    CHECK(m.frames_decoded == 1u && m.frames_presented == 1u);
    CHECK(m.video_frame_index == 0u);
    frame = qs_media_frame_rgba(&m, &w, &h);
    CHECK(frame != NULL && w == 4u && h == 4u);
    if (frame != NULL) {
        CHECK(frame[0] == 255u && frame[3] == 255u);
    }
    /* Second frame (black) and sink callback. */
    sink_calls = 0;
    {
        int ctx = 1;
        qs_media_set_video_sink(&m, test_sink, &ctx);
        due = qs_media_tick(&m, 3200u, 48000u, 30u, 1u);
        CHECK(due == 1u && sink_calls == 1);
        frame = qs_media_frame_rgba(&m, &w, &h);
        CHECK(frame != NULL && frame[0] <= 1u);
        CHECK(m.frames_decoded == 2u && m.frames_presented == 2u);
        /* Sink returning 0 counts the frame as skipped. */
        sink_result = 0;
        due = qs_media_tick(&m, 4800u, 48000u, 30u, 1u);
        CHECK(due == 1u);
        CHECK(m.frames_decoded == 3u && m.frames_skipped == 1u);
        CHECK(m.video_frame_index == 2u); /* frame 2 of 4 */
        sink_result = 1;
    }
    /* Beyond duration with loop enabled wraps back to the start. */
    qs_media_set_loop(&m, 1);
    due = qs_media_tick(&m, 48000u, 48000u, 30u, 1u);
    CHECK(due > 0u);
    CHECK(m.state == QS_MEDIA_PLAYING && m.position_ms < m.duration_ms);
    /* Non-looping playback finishes. */
    qs_media_set_loop(&m, 0);
    due = qs_media_tick(&m, 96000u, 48000u, 30u, 1u);
    CHECK(due > 0u);
    CHECK(m.state == QS_MEDIA_FINISHED);
    /* Playing again resets and decodes. */
    qs_media_play(&m);
    CHECK(qs_media_tick(&m, 97600u, 48000u, 30u, 1u) == 0u); /* rebased */
    due = qs_media_tick(&m, 99200u, 48000u, 30u, 1u);
    CHECK(m.state == QS_MEDIA_PLAYING && due == 1u);
    /* Close releases the video; frame accessor becomes NULL. */
    qs_media_close_video(&m);
    CHECK(qs_media_frame_rgba(&m, &w, &h) == NULL);
    qs_media_destroy(&m);
    CHECK(qs_media_open_video(&m, path) != QS_OK);
    remove(path);
}

static void test_wav_formats(void) {
    uint8_t wav[512];
    uint32_t wlen;
    QsPcm pcm;

    /* PCM8 mono: 0x80 -> 0, 0xFF -> ~+1, 0x00 -> -1. */
    {
        uint8_t payload[3] = {0x80u, 0xFFu, 0x00u};
        wlen = make_wav(wav, 1u, 1u, 22050u, 8u, 1u, payload, 3u);
        CHECK(qs_wav_decode(wav, wlen, &pcm) == QS_OK);
        CHECK(pcm.frames == 3u && pcm.sample_rate == 22050u);
        CHECK(pcm.samples[0] == 0.0f);
        CHECK(fabsf(pcm.samples[2] - 1.0f) < 0.01f);
        CHECK(fabsf(pcm.samples[4] + 1.0f) < 0.01f);
        CHECK(pcm.samples[1] == pcm.samples[0]);
        qs_pcm_destroy(&pcm);
    }
    /* PCM24 stereo. */
    {
        uint8_t payload[12] = {0x00, 0x00, 0x40, 0x00, 0x00, 0xC0,
                               0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
        wlen = make_wav(wav, 1u, 2u, 44100u, 24u, 6u, payload, 12u);
        CHECK(qs_wav_decode(wav, wlen, &pcm) == QS_OK);
        CHECK(pcm.frames == 2u);
        CHECK(fabsf(pcm.samples[0] - 0.5f) < 0.001f);
        CHECK(fabsf(pcm.samples[1] + 0.5f) < 0.001f);
        CHECK(pcm.samples[2] == 0.0f && pcm.samples[3] == 0.0f);
        qs_pcm_destroy(&pcm);
    }
    /* PCM32 mono. */
    {
        uint8_t payload[8];
        put_le32(payload, 0x40000000u);     /* +0.5 */
        put_le32(payload + 4u, 0xC0000000u); /* -0.5 */
        wlen = make_wav(wav, 1u, 1u, 48000u, 32u, 4u, payload, 8u);
        CHECK(qs_wav_decode(wav, wlen, &pcm) == QS_OK);
        CHECK(pcm.frames == 2u);
        CHECK(fabsf(pcm.samples[0] - 0.5f) < 0.001f);
        CHECK(fabsf(pcm.samples[2] + 0.5f) < 0.001f);
        qs_pcm_destroy(&pcm);
    }
    /* IMA ADPCM mono: block = 4-byte header (pred=0, index=0) + 4 data
     * bytes -> 9 samples. First sample is the header predictor (0). */
    {
        uint8_t payload[8];
        payload[0] = 0u;
        payload[1] = 0u;
        payload[2] = 0u;
        payload[3] = 0u;
        payload[4] = 0x80u;
        payload[5] = 0x00u;
        payload[6] = 0x80u;
        payload[7] = 0x00u;
        wlen = make_wav(wav, 0x11u, 1u, 22050u, 4u, 8u, payload, 8u);
        CHECK(qs_wav_decode(wav, wlen, &pcm) == QS_OK);
        CHECK(pcm.frames == 9u && pcm.sample_rate == 22050u);
        CHECK(pcm.samples[0] == 0.0f);
        /* Nibble 8 = negative sign; index 0 step 7 -> diff 0+0+0+0 + step>>3?
         * nibble 8 has no magnitude bits: diff = 7>>3 = 0, so still 0. */
        CHECK(pcm.samples[2] == 0.0f);
        qs_pcm_destroy(&pcm);
        /* Malformed IMA block_align is rejected. */
        payload[2] = 0u;
        wlen = make_wav(wav, 0x11u, 1u, 22050u, 4u, 2u, payload, 8u);
        CHECK(qs_wav_decode(wav, wlen, &pcm) == QS_MIXER_ERR_FORMAT);
    }
}

static void test_resample_and_mixer(void) {
    QsPcm pcm;
    float in[8];
    uint32_t i;
    for (i = 0u; i < 8u; i++) {
        in[i] = (float)i / 8.0f;
    }
    memset(&pcm, 0, sizeof pcm);
    pcm.samples = (float *)malloc(sizeof in);
    CHECK(pcm.samples != NULL);
    if (pcm.samples == NULL) {
        return;
    }
    memcpy(pcm.samples, in, sizeof in);
    pcm.frames = 4u;
    pcm.channels = 2u;
    pcm.sample_rate = 24000u;
    CHECK(qs_pcm_resample(&pcm, 24000u) == QS_OK && pcm.frames == 4u);
    CHECK(qs_pcm_resample(&pcm, 48000u) == QS_OK);
    CHECK(pcm.frames == 8u && pcm.sample_rate == 48000u);
    CHECK(fabsf(pcm.samples[0] - in[0]) < 0.001f);
    CHECK(fabsf(pcm.samples[7] - 0.5f) < 0.001f);
    CHECK(fabsf(pcm.samples[15] - in[7]) < 0.001f);
    qs_pcm_destroy(&pcm);
    CHECK(qs_pcm_resample(&pcm, 48000u) == QS_ERR_ARG);

    /* Mixer load WAV resamples to mixer rate and renders. */
    {
        uint8_t wav[256];
        uint8_t payload[4];
        int16_t s16[16];
        float out[16];
        QsMixer m;
        uint32_t voice = 0u;
        put_le16(payload, 0x4000u);
        put_le16(payload + 2u, 0x4000u);
        {
            uint32_t wlen = make_wav(wav, 1u, 1u, 24000u, 16u, 2u, payload, 4u);
            qs_mixer_init(&m, 48000u);
            CHECK(qs_mixer_load_wav(&m, wav, wlen, &voice) == QS_OK);
            CHECK(m.active_voices == 1u);
            CHECK(m.voices[voice].frames == 4u); /* 2 frames @24k -> 4 @48k */
            qs_mixer_render(&m, out, 4u);
            CHECK(fabsf(out[0] - 0.5f) < 0.02f);
            qs_mixer_quantize_s16(out, s16, 4u);
            CHECK(s16[0] > 16000 && s16[0] < 17000);
            qs_mixer_destroy(&m);
        }
    }
}

int main(void) {
    test_y4m_memory();
    test_y4m_file();
    test_media_video();
    test_wav_formats();
    test_resample_and_mixer();
    printf("qs_video_tests: %d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
