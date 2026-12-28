/* Synthetic tests for the Windows native audio/video backends (Phase 6):
 * - WASAPI shared-mode queued device through qs_audio_device (short live
 *   playback/pause/resume when a render endpoint exists; clean skip otherwise).
 * - Media Foundation H.264/AAC MP4 decode behind qs_media/qm_media_backend,
 *   with a synthetic MP4 generated at test time by the OS encoder.
 * - Media Foundation MP3 decode behind qs_mixer_load_mp3.
 * No game data: all media is generated locally and deleted after the test. */
#include "qs_audio.h"
#include "qs_audio_device.h"
#include "qs_media.h"
#include "qs_mixer.h"
#include "qs_media_win.h"
#include "qs_wasapi.h"
#include "qs_loader.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propidl.h>
#define QW_MKSTEMP(path, suffix)                                            \
    snprintf((path), 256, "qs_native_test_%lu%s", (unsigned long)GetCurrentProcessId(), (suffix))
#else
#define QW_MKSTEMP(path, suffix)                                            \
    snprintf((path), 256, "qs_native_test%s", (suffix))
#endif

static int checks = 0;
static int failures = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#if defined(_WIN32)
static int hr_ok(HRESULT hr, const char *what) {
    CHECK(SUCCEEDED(hr));
    if (FAILED(hr)) {
        fprintf(stderr, "  %s failed: 0x%08lX\n", what, (unsigned long)hr);
        return 0;
    }
    return 1;
}

static int utf8_to_wide(const char *s, wchar_t *out, int cap) {
    return MultiByteToWideChar(CP_UTF8, 0u, s, -1, out, cap) > 0;
}

static void mf_set_pair(IMFMediaType *mt, REFGUID key, uint32_t hi,
                        uint32_t lo) {
    UINT64 v = ((UINT64)hi << 32) | (UINT64)lo;
    (void)mt->lpVtbl->SetUINT64(mt, key, v);
}

static int mf_write_sample_bytes(IMFMediaBuffer *buf, const void *data,
                                 uint32_t bytes) {
    BYTE *ptr = NULL;
    DWORD max_len = 0u, cur_len = 0u;
    HRESULT hr = buf->lpVtbl->Lock(buf, &ptr, &max_len, &cur_len);
    if (FAILED(hr) || ptr == NULL || max_len < bytes) {
        return 0;
    }
    memcpy(ptr, data, bytes);
    buf->lpVtbl->Unlock(buf);
    hr = buf->lpVtbl->SetCurrentLength(buf, bytes);
    return SUCCEEDED(hr);
}

static int encode_synthetic_mp4(const char *path) {
    wchar_t wpath[260];
    IMFMediaType *vout = NULL;
    IMFMediaType *vin = NULL;
    IMFMediaType *aout = NULL;
    IMFMediaType *ain = NULL;
    IMFSinkWriter *writer = NULL;
    DWORD video_stream = 0u, audio_stream = 0u;
    HRESULT hr;
    int ok = 0;
    int i;
    const uint32_t w = 64u, h = 48u;
    const uint32_t fps = 15u;
    const uint32_t audio_frames_per_video = 3200u;
    const uint32_t video_bytes = w * h * 4u;

    if (!utf8_to_wide(path, wpath, 260)) {
        return 0;
    }
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) {
        return 0;
    }
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        CoUninitialize();
        return 0;
    }
    hr = MFCreateSinkWriterFromURL(wpath, NULL, NULL, &writer);
    if (!hr_ok(hr, "MFCreateSinkWriterFromURL mp4")) {
        goto done;
    }
    if (!hr_ok(MFCreateMediaType(&vout), "MFCreateMediaType vout")) {
        goto done;
    }
    vout->lpVtbl->SetGUID(vout, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    vout->lpVtbl->SetGUID(vout, &MF_MT_SUBTYPE, &MFVideoFormat_H264);
    vout->lpVtbl->SetUINT32(vout, &MF_MT_AVG_BITRATE, 600000u);
    vout->lpVtbl->SetUINT32(vout, &MF_MT_INTERLACE_MODE,
                            MFVideoInterlace_Progressive);
    mf_set_pair(vout, &MF_MT_FRAME_SIZE, w, h);
    mf_set_pair(vout, &MF_MT_FRAME_RATE, fps, 1u);
    mf_set_pair(vout, &MF_MT_PIXEL_ASPECT_RATIO, 1u, 1u);
    hr = writer->lpVtbl->AddStream(writer, vout, &video_stream);
    if (!hr_ok(hr, "AddStream H264")) {
        goto done;
    }
    if (!hr_ok(MFCreateMediaType(&vin), "MFCreateMediaType vin")) {
        goto done;
    }
    vin->lpVtbl->SetGUID(vin, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    vin->lpVtbl->SetGUID(vin, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
    vin->lpVtbl->SetUINT32(vin, &MF_MT_INTERLACE_MODE,
                           MFVideoInterlace_Progressive);
    mf_set_pair(vin, &MF_MT_FRAME_SIZE, w, h);
    mf_set_pair(vin, &MF_MT_FRAME_RATE, fps, 1u);
    vin->lpVtbl->SetUINT32(vin, &MF_MT_DEFAULT_STRIDE, w * 4u);
    hr = writer->lpVtbl->SetInputMediaType(writer, video_stream, vin, NULL);
    if (!hr_ok(hr, "SetInputMediaType RGB32")) {
        goto done;
    }
    if (!hr_ok(MFCreateMediaType(&aout), "MFCreateMediaType aout")) {
        goto done;
    }
    aout->lpVtbl->SetGUID(aout, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    aout->lpVtbl->SetGUID(aout, &MF_MT_SUBTYPE, &MFAudioFormat_AAC);
    aout->lpVtbl->SetUINT32(aout, &MF_MT_AUDIO_NUM_CHANNELS, 2u);
    aout->lpVtbl->SetUINT32(aout, &MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000u);
    aout->lpVtbl->SetUINT32(aout, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16u);
    aout->lpVtbl->SetUINT32(aout, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 12000u);
    aout->lpVtbl->SetUINT32(aout, &MF_MT_AAC_PAYLOAD_TYPE, 0u);
    aout->lpVtbl->SetUINT32(aout, &MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION,
                            0x29u);
    hr = writer->lpVtbl->AddStream(writer, aout, &audio_stream);
    if (!hr_ok(hr, "AddStream AAC")) {
        goto done;
    }
    if (!hr_ok(MFCreateMediaType(&ain), "MFCreateMediaType ain")) {
        goto done;
    }
    ain->lpVtbl->SetGUID(ain, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    ain->lpVtbl->SetGUID(ain, &MF_MT_SUBTYPE, &MFAudioFormat_PCM);
    ain->lpVtbl->SetUINT32(ain, &MF_MT_AUDIO_NUM_CHANNELS, 2u);
    ain->lpVtbl->SetUINT32(ain, &MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000u);
    ain->lpVtbl->SetUINT32(ain, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16u);
    ain->lpVtbl->SetUINT32(ain, &MF_MT_AUDIO_BLOCK_ALIGNMENT, 4u);
    ain->lpVtbl->SetUINT32(ain, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 192000u);
    hr = writer->lpVtbl->SetInputMediaType(writer, audio_stream, ain, NULL);
    if (!hr_ok(hr, "SetInputMediaType PCM")) {
        goto done;
    }
    hr = writer->lpVtbl->BeginWriting(writer);
    if (!hr_ok(hr, "BeginWriting mp4")) {
        goto done;
    }
    for (i = 0; i < (int)fps; i++) {
        uint8_t *video_pixels = (uint8_t *)malloc(video_bytes);
        uint8_t *audio_pcm = (uint8_t *)malloc(audio_frames_per_video * 4u);
        IMFMediaBuffer *v_buf = NULL;
        IMFMediaBuffer *a_buf = NULL;
        IMFSample *v_sample = NULL;
        IMFSample *a_sample = NULL;
        LONGLONG v_time = (LONGLONG)((uint64_t)i * 10000000u / fps);
        LONGLONG v_next = (LONGLONG)((uint64_t)(i + 1) * 10000000u / fps);
        LONGLONG a_time = (LONGLONG)(
            (uint64_t)i * audio_frames_per_video * 10000000u / 48000u);
        LONGLONG a_next = (LONGLONG)(
            (uint64_t)(i + 1) * audio_frames_per_video * 10000000u / 48000u);
        uint32_t k;
        int frame_ok = 1;
        if (video_pixels == NULL || audio_pcm == NULL) {
            free(video_pixels);
            free(audio_pcm);
            break;
        }
        for (k = 0u; k < w * h; k++) {
            uint8_t b = 16u, g = 16u, r = 16u;
            if (i == 0) {
                r = 235u;
            } else if (i == 1) {
                g = 235u;
            } else if (i == 2) {
                b = 235u;
            } else if (i == 3) {
                r = 235u;
                g = 235u;
            } else {
                b = (uint8_t)(32u + (uint32_t)(i * 8));
                g = 96u;
                r = 160u;
            }
            video_pixels[k * 4u + 0u] = b;
            video_pixels[k * 4u + 1u] = g;
            video_pixels[k * 4u + 2u] = r;
            video_pixels[k * 4u + 3u] = 255u;
        }
        for (k = 0u; k < audio_frames_per_video; k++) {
            uint64_t n = (uint64_t)i * audio_frames_per_video + k;
            double phase = (double)n * 440.0 * 2.0 * 3.141592653589793 /
                           48000.0;
            int16_t s = (int16_t)(8000.0 * sin(phase));
            int16_t *dst = (int16_t *)(void *)audio_pcm;
            dst[k * 2u] = s;
            dst[k * 2u + 1u] = s;
        }
        if (FAILED(MFCreateMemoryBuffer(video_bytes, &v_buf)) ||
            !mf_write_sample_bytes(v_buf, video_pixels, video_bytes) ||
            FAILED(MFCreateSample(&v_sample)) ||
            FAILED(v_sample->lpVtbl->AddBuffer(v_sample, v_buf)) ||
            FAILED(v_sample->lpVtbl->SetSampleTime(v_sample, v_time)) ||
            FAILED(v_sample->lpVtbl->SetSampleDuration(v_sample, v_next - v_time)) ||
            FAILED(writer->lpVtbl->WriteSample(writer, video_stream, v_sample))) {
            frame_ok = 0;
        }
        if (v_sample != NULL) {
            v_sample->lpVtbl->Release(v_sample);
        }
        if (v_buf != NULL) {
            v_buf->lpVtbl->Release(v_buf);
        }
        if (FAILED(MFCreateMemoryBuffer(audio_frames_per_video * 4u, &a_buf)) ||
            !mf_write_sample_bytes(a_buf, audio_pcm,
                                   audio_frames_per_video * 4u) ||
            FAILED(MFCreateSample(&a_sample)) ||
            FAILED(a_sample->lpVtbl->AddBuffer(a_sample, a_buf)) ||
            FAILED(a_sample->lpVtbl->SetSampleTime(a_sample, a_time)) ||
            FAILED(a_sample->lpVtbl->SetSampleDuration(a_sample, a_next - a_time)) ||
            FAILED(writer->lpVtbl->WriteSample(writer, audio_stream, a_sample))) {
            frame_ok = 0;
        }
        if (a_sample != NULL) {
            a_sample->lpVtbl->Release(a_sample);
        }
        if (a_buf != NULL) {
            a_buf->lpVtbl->Release(a_buf);
        }
        free(video_pixels);
        free(audio_pcm);
        if (!frame_ok) {
            fprintf(stderr, "encode frame %d failed\n", i);
            break;
        }
    }
    if (i == (int)fps) {
        hr = writer->lpVtbl->Finalize(writer);
        if (hr_ok(hr, "Finalize mp4")) {
            ok = 1;
        }
    }
done:
    if (ain != NULL) {
        ain->lpVtbl->Release(ain);
    }
    if (aout != NULL) {
        aout->lpVtbl->Release(aout);
    }
    if (vin != NULL) {
        vin->lpVtbl->Release(vin);
    }
    if (vout != NULL) {
        vout->lpVtbl->Release(vout);
    }
    if (writer != NULL) {
        writer->lpVtbl->Release(writer);
    }
    MFShutdown();
    CoUninitialize();
    return ok;
}

static int write_silent_mp3(const char *path) {
    FILE *f = fopen(path, "wb");
    uint8_t frame[417];
    int i;
    if (f == NULL) {
        return 0;
    }
    for (i = 0; i < 40; i++) {
        memset(frame, 0, sizeof frame);
        frame[0] = 0xFFu;
        frame[1] = 0xFBu;
        frame[2] = 0x90u;
        frame[3] = 0x64u;
        if (fwrite(frame, 1u, sizeof frame, f) != sizeof frame) {
            fclose(f);
            return 0;
        }
    }
    fclose(f);
    return 1;
}

static int encode_synthetic_mp3(const char *path) {
    wchar_t wpath[260];
    IMFMediaType *aout = NULL;
    IMFMediaType *ain = NULL;
    IMFSinkWriter *writer = NULL;
    DWORD stream = 0u;
    HRESULT hr;
    int ok = 0;
    uint32_t frames = 44100u;
    uint32_t pos = 0u;
    uint32_t chunk = 4096u;

    if (!utf8_to_wide(path, wpath, 260)) {
        return 0;
    }
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) {
        return 0;
    }
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        CoUninitialize();
        return 0;
    }
    hr = MFCreateSinkWriterFromURL(wpath, NULL, NULL, &writer);
    if (FAILED(hr) || writer == NULL) {
        goto done;
    }
    hr = MFCreateMediaType(&aout);
    if (FAILED(hr) || aout == NULL) {
        goto done;
    }
    aout->lpVtbl->SetGUID(aout, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    aout->lpVtbl->SetGUID(aout, &MF_MT_SUBTYPE, &MFAudioFormat_MP3);
    aout->lpVtbl->SetUINT32(aout, &MF_MT_AUDIO_NUM_CHANNELS, 2u);
    aout->lpVtbl->SetUINT32(aout, &MF_MT_AUDIO_SAMPLES_PER_SECOND, 44100u);
    aout->lpVtbl->SetUINT32(aout, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16u);
    aout->lpVtbl->SetUINT32(aout, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 16000u);
    hr = writer->lpVtbl->AddStream(writer, aout, &stream);
    if (FAILED(hr)) {
        goto done;
    }
    hr = MFCreateMediaType(&ain);
    if (FAILED(hr) || ain == NULL) {
        goto done;
    }
    ain->lpVtbl->SetGUID(ain, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    ain->lpVtbl->SetGUID(ain, &MF_MT_SUBTYPE, &MFAudioFormat_PCM);
    ain->lpVtbl->SetUINT32(ain, &MF_MT_AUDIO_NUM_CHANNELS, 2u);
    ain->lpVtbl->SetUINT32(ain, &MF_MT_AUDIO_SAMPLES_PER_SECOND, 44100u);
    ain->lpVtbl->SetUINT32(ain, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16u);
    ain->lpVtbl->SetUINT32(ain, &MF_MT_AUDIO_BLOCK_ALIGNMENT, 4u);
    ain->lpVtbl->SetUINT32(ain, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 176400u);
    hr = writer->lpVtbl->SetInputMediaType(writer, stream, ain, NULL);
    if (FAILED(hr)) {
        goto done;
    }
    hr = writer->lpVtbl->BeginWriting(writer);
    if (FAILED(hr)) {
        goto done;
    }
    while (pos < frames) {
        uint32_t n = frames - pos;
        int16_t *pcm;
        IMFMediaBuffer *buf = NULL;
        IMFSample *sample = NULL;
        LONGLONG t0 = (LONGLONG)((uint64_t)pos * 10000000u / 44100u);
        LONGLONG t1 = (LONGLONG)((uint64_t)(pos + n) * 10000000u / 44100u);
        uint32_t k;
        if (n > chunk) {
            n = chunk;
        }
        pcm = (int16_t *)malloc((size_t)n * 4u);
        if (pcm == NULL) {
            break;
        }
        for (k = 0u; k < n; k++) {
            uint64_t idx = pos + k;
            double phase =
                (double)idx * 440.0 * 2.0 * 3.141592653589793 / 44100.0;
            int16_t s = (int16_t)(8000.0 * sin(phase));
            pcm[k * 2u] = s;
            pcm[k * 2u + 1u] = s;
        }
        if (FAILED(MFCreateMemoryBuffer(n * 4u, &buf)) ||
            !mf_write_sample_bytes(buf, pcm, n * 4u) ||
            FAILED(MFCreateSample(&sample)) ||
            FAILED(sample->lpVtbl->AddBuffer(sample, buf)) ||
            FAILED(sample->lpVtbl->SetSampleTime(sample, t0)) ||
            FAILED(sample->lpVtbl->SetSampleDuration(sample, t1 - t0)) ||
            FAILED(writer->lpVtbl->WriteSample(writer, stream, sample))) {
            if (sample != NULL) {
                sample->lpVtbl->Release(sample);
            }
            if (buf != NULL) {
                buf->lpVtbl->Release(buf);
            }
            free(pcm);
            break;
        }
        sample->lpVtbl->Release(sample);
        buf->lpVtbl->Release(buf);
        free(pcm);
        pos += n;
    }
    if (pos == frames) {
        hr = writer->lpVtbl->Finalize(writer);
        if (SUCCEEDED(hr)) {
            ok = 1;
        }
    }
done:
    if (ain != NULL) {
        ain->lpVtbl->Release(ain);
    }
    if (aout != NULL) {
        aout->lpVtbl->Release(aout);
    }
    if (writer != NULL) {
        writer->lpVtbl->Release(writer);
    }
    MFShutdown();
    CoUninitialize();
    return ok;
}
#endif

#if defined(_WIN32)
static uint8_t *read_file_all(const char *path, uint32_t *len_out) {
    FILE *f = fopen(path, "rb");
    long n;
    uint8_t *buf;
    if (f == NULL) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    n = ftell(f);
    if (n <= 0 || n > (64 * 1024 * 1024)) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    buf = (uint8_t *)malloc((size_t)n);
    if (buf == NULL) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1u, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *len_out = (uint32_t)n;
    return buf;
}
#endif

static void test_mp3(void) {
    char path[256];
    uint32_t len = 0u;
    uint8_t *data;
    QsPcm pcm;
    QsMixer mx;
    uint32_t voice = 0u;
    float out[512];
    uint32_t i;
    int nonzero = 0;

    memset(&pcm, 0, sizeof pcm);
#if defined(_WIN32)
    QW_MKSTEMP(path, ".mp3");
    {
        int tone_encoded = encode_synthetic_mp3(path);
        if (!tone_encoded) {
            CHECK(write_silent_mp3(path) == 1);
            printf("qs_media_win_tests: OS MP3 encoder unavailable; "
                   "using synthetic silent MP3 frames\n");
        }
        data = read_file_all(path, &len);
        CHECK(data != NULL && len > 0u);
        if (data == NULL) {
            remove(path);
            return;
        }
        CHECK(qs_mp3_decode(NULL, len, &pcm) == QS_ERR_ARG);
        CHECK(qs_mp3_decode(data, 0u, &pcm) == QS_ERR_ARG);
        CHECK(qs_mp3_decode(data, len, &pcm) == QS_OK);
        CHECK(pcm.frames > 10000u && pcm.channels == 2u &&
              pcm.sample_rate == QS_MIXER_SAMPLE_RATE);
        if (tone_encoded && pcm.samples != NULL) {
            for (i = 0u; i < pcm.frames * 2u; i++) {
                if (pcm.samples[i] > 0.02f || pcm.samples[i] < -0.02f) {
                    nonzero = 1;
                    break;
                }
            }
            CHECK(nonzero == 1);
        }
        qs_mixer_init(&mx, QS_MIXER_SAMPLE_RATE);
        CHECK(qs_mixer_load_mp3(&mx, data, len, &voice) == QS_OK);
        CHECK(mx.mp3_loads == 1u && mx.active_voices == 1u);
        memset(out, 0, sizeof out);
        qs_mixer_render(&mx, out, 256u);
        if (tone_encoded) {
            nonzero = 0;
            for (i = 0u; i < 512u; i++) {
                if (out[i] > 0.01f || out[i] < -0.01f) {
                    nonzero = 1;
                    break;
                }
            }
            CHECK(nonzero == 1);
        }
        qs_mixer_destroy(&mx);
        qs_pcm_destroy(&pcm);
        free(data);
        remove(path);
    }
#else
    (void)path;
    (void)len;
    (void)data;
    (void)pcm;
    (void)mx;
    (void)voice;
    (void)out;
    (void)i;
    (void)nonzero;
    CHECK(qs_mp3_decode((const uint8_t *)"x", 1u, &pcm) == QS_ERR_UNSUPPORTED);
#endif
}

static void test_mp4(void) {
    char path[256];
    QsMfMedia mf;
    uint8_t rgba[64 * 48 * 4];
    QsMediaPlayer player;
    const uint8_t *px;
    uint32_t w = 0u, h = 0u;
    uint64_t due_total = 0u;
    uint64_t expected_frames;
    const QsPcm *audio;
    int i;

    memset(&mf, 0, sizeof mf);
#if defined(_WIN32)
    QW_MKSTEMP(path, ".mp4");
    if (!encode_synthetic_mp4(path)) {
        fprintf(stderr, "WARNING: synthetic MP4 generation unavailable\n");
        remove(path);
        return;
    }
    qs_mf_media_init(&mf);
    CHECK(qs_mf_available() == 1);
    CHECK(qs_mf_media_open(&mf, "qs_missing_media_file.mp4") != QS_OK);
    CHECK(mf.error[0] != '\0');
    {
        int op = qs_mf_media_open(&mf, path);
        CHECK(op == QS_OK);
        if (op != QS_OK) {
            fprintf(stderr, "  open %s failed: %d error=%s\n", path, op,
                    mf.error);
        }
    }
    CHECK(mf.opened == 1 && mf.width == 64u && mf.height == 48u);
    CHECK(mf.duration_ms >= 900u && mf.duration_ms <= 1100u);
    CHECK(mf.has_audio == 1);
    audio = qs_mf_media_audio(&mf);
    CHECK(audio != NULL && audio->channels == 2u &&
          audio->sample_rate == QS_MIXER_SAMPLE_RATE);
    if (audio != NULL) {
        int nonzero_audio = 0;
        uint32_t k;
        CHECK(audio->frames > 44000u && audio->frames < 52000u);
        for (k = 0u; k < audio->frames * 2u; k++) {
            if (audio->samples[k] > 0.02f || audio->samples[k] < -0.02f) {
                nonzero_audio = 1;
                break;
            }
        }
        CHECK(nonzero_audio == 1);
    }
    CHECK(qs_mf_media_decode_video(&mf, 0u, rgba, sizeof rgba) == QS_OK);
    CHECK(rgba[0] > 150u && rgba[1] < 100u && rgba[2] < 100u &&
          rgba[3] == 255u);
    CHECK(qs_mf_media_decode_video(&mf, 1u, rgba, sizeof rgba) == QS_OK);
    CHECK(rgba[1] > 150u && rgba[0] < 100u && rgba[2] < 100u &&
          rgba[3] == 255u);
    CHECK(qs_mf_media_decode_video(&mf, 2u, rgba, sizeof rgba) == QS_OK);
    CHECK(rgba[2] > 150u && rgba[0] < 100u && rgba[1] < 100u &&
          rgba[3] == 255u);
    for (i = 3; i < 15; i++) {
        int rc = qs_mf_media_decode_video(&mf, (uint64_t)i, rgba,
                                          sizeof rgba);
        CHECK(rc == QS_OK);
        if (rc != QS_OK) {
            break;
        }
    }
    CHECK(mf.video_frames == 15u);
    /* Rewind to frame 0: reader resets to the start and decodes red again. */
    CHECK(qs_mf_media_decode_video(&mf, 0u, rgba, sizeof rgba) == QS_OK);
    CHECK(rgba[0] > 150u && rgba[1] < 100u && rgba[2] < 100u);
    qs_mf_media_close(&mf);
    CHECK(mf.opened == 0 && mf.has_audio == 0);

    /* MediaPlayer integration: audio-clock-driven decode and A/V drift. */
    qs_media_init(&player);
    qs_mf_media_init(&mf);
    CHECK(qs_mf_media_open_player(&mf, &player, path) == QS_OK);
    CHECK(player.width == 64u && player.height == 48u &&
          player.backend_active == 1);
    CHECK(qs_media_play(&player) == QS_OK);
    /* 15 fps: 3200 audio frames per frame at 48 kHz. */
    CHECK(qs_media_tick(&player, 0u, 48000u, 15u, 1u) == 0u);
    CHECK(qs_media_tick(&player, 3200u, 48000u, 15u, 1u) == 1u);
    px = qs_media_frame_rgba(&player, &w, &h);
    CHECK(px != NULL && w == 64u && h == 48u);
    if (px != NULL) {
        CHECK(px[0] > 150u && px[1] < 100u && px[2] < 100u);
    }
    due_total = 1u;
    {
        uint64_t clock;
        for (clock = 6400u; clock <= 48000u; clock += 3200u) {
            due_total += qs_media_tick(&player, clock, 48000u, 15u, 1u);
        }
    }
    CHECK(due_total == 15u);
    CHECK(player.frames_decoded == 15u);
    expected_frames = qs_avclock_frame_for_audio(48000u, 48000u, 15u, 1u);
    CHECK(expected_frames == 15u);
    CHECK(due_total >= expected_frames - 1u &&
          due_total <= expected_frames + 1u);
    qs_media_destroy(&player);
    qs_mf_media_close(&mf);
    remove(path);
#else
    (void)path;
    (void)mf;
    (void)rgba;
    (void)player;
    (void)px;
    (void)w;
    (void)h;
    (void)due_total;
    (void)expected_frames;
    (void)audio;
    (void)i;
    qs_mf_media_init(&mf);
    CHECK(qs_mf_available() == 0);
    CHECK(qs_mf_media_open(&mf, "clip.mp4") == QS_ERR_UNSUPPORTED);
    qs_mf_media_close(&mf);
#endif
}

#if defined(_WIN32)
static void test_wasapi_live(void) {
    QsWasapiDevice wdev;
    QsAudioDevice dev;
    QsAudio au;
    QsMixer mx;
    float loop_pcm[128];
    uint32_t i, voice = 0u, chunks = 0u;
    uint64_t played_before;
    int st;
    int have_device = 0;

    (void)dev;
    qs_wasapi_device_init(&wdev);
    CHECK(wdev.initialized == 1);
    CHECK(qs_wasapi_available() == 1);
    CHECK(qs_wasapi_device_backend() != NULL);
    CHECK(strcmp(qs_wasapi_device_backend()->name, "wasapi-shared") == 0);
    CHECK(qs_wasapi_device_backend()->queue != NULL);

    qs_mixer_init(&mx, QS_MIXER_SAMPLE_RATE);
    qs_audio_init(&au, NULL, NULL);
    qs_audio_attach_mixer(&au, &mx);
    qs_audio_set_av_timing(&au, 48000u, 30u, 1u);
    au.started = 1;
    for (i = 0u; i < 128u; i++) {
        loop_pcm[i] = 0.2f;
    }
    CHECK(qs_mixer_play_pcm(&mx, loop_pcm, 64u, 1, 1.0f, &voice) == QS_OK);
    qs_audio_device_init(&dev, 48000u, 1024u);
    st = qs_audio_device_open(&dev, qs_wasapi_device_backend(), &wdev);
    if (st != QS_OK) {
        printf("qs_media_win_tests: WASAPI endpoint unavailable (%s); "
               "live playback skipped\n",
               wdev.error[0] != '\0' ? wdev.error : "no device");
    } else {
        have_device = 1;
    }
    if (have_device) {
        uint32_t i2;
        CHECK(dev.opened == 1 && wdev.opened == 1);
        /* Pump enough chunks to keep the queue ahead for ~300 ms. */
        for (i2 = 0u; i2 < 40u; i2++) {
            CHECK(qs_audio_device_pump(&dev, &au, 4u, &chunks) == QS_OK);
            Sleep(10u);
        }
        CHECK(dev.chunks_queued > 0u && dev.frames_queued > 0u);
        CHECK(dev.queue_failures == 0u);
        CHECK(wdev.frames_played > 0u);
        CHECK(wdev.frames_submitted >= wdev.frames_played);
        CHECK(wdev.underruns == 0u);
        /* Pause: the host pump stops queuing and the endpoint holds state. */
        CHECK(qs_audio_device_set_paused(&dev, 1) == QS_OK);
        Sleep(60u);
        played_before = wdev.frames_played;
        CHECK(qs_audio_device_pump(&dev, &au, 4u, &chunks) == QS_OK);
        CHECK(chunks == 0u);
        Sleep(120u);
        CHECK(wdev.frames_played == played_before);
        CHECK(wdev.pause_calls >= 2u);
        /* Resume: queued PCM drains again and the A/V clock advances. */
        CHECK(qs_audio_device_set_paused(&dev, 0) == QS_OK);
        for (i2 = 0u; i2 < 20u; i2++) {
            CHECK(qs_audio_device_pump(&dev, &au, 4u, &chunks) == QS_OK);
            Sleep(10u);
        }
        CHECK(wdev.frames_played > played_before);
        CHECK(qs_audio_clock_frames(&au) > 0u);
        /* A single queued chunk drains in the render thread. */
        qs_audio_device_close(&dev);
        CHECK(dev.opened == 0 && wdev.opened == 0);
    }
    qs_audio_device_destroy(&dev);
    qs_mixer_destroy(&mx);
    qs_audio_destroy(&au);
}
#else
static void test_wasapi_live(void) {
    QsWasapiDevice wdev;
    qs_wasapi_device_init(&wdev);
    CHECK(qs_wasapi_available() == 0);
    CHECK(qs_wasapi_device_backend() != NULL);
}
#endif

int main(void) {
    test_mp3();
    test_mp4();
    test_wasapi_live();
    printf("qs_media_win_tests: %d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
