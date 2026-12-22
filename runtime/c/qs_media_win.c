/* Quarkstar Windows Media Foundation media backend (C runtime, Phase 6).
 * Original code; no game data. */
#include "qs_media_win.h"

#include "qs_loader.h"
#include "qs_media_backend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propidl.h>
#include <mferror.h>

typedef struct MfMediaImpl {
    IMFSourceReader *reader;
    wchar_t *wide_path;
    int stride;
    int bottom_up;
    uint64_t next_frame;
    int com_initialized;
    int mf_started;
} MfMediaImpl;

static volatile LONG g_mf_refs = 0;

static int mf_global_acquire(void) {
    LONG n = InterlockedIncrement(&g_mf_refs);
    if (n == 1) {
        HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
        if (FAILED(hr)) {
            InterlockedDecrement(&g_mf_refs);
            return -1;
        }
    }
    return 0;
}

static void mf_global_release(void) {
    LONG n = InterlockedDecrement(&g_mf_refs);
    if (n == 0) {
        (void)MFShutdown();
    }
}

static void mf_set_error(char *buf, size_t cap, const char *msg, HRESULT hr) {
    if (buf != NULL && cap > 0u) {
        snprintf(buf, cap, "%s (0x%08lX)", msg, (unsigned long)hr);
    }
}

static int mf_utf8_to_wide(const char *s, wchar_t **out) {
    int n;
    wchar_t *w;
    if (s == NULL || out == NULL) {
        return QS_ERR_ARG;
    }
    n = MultiByteToWideChar(CP_UTF8, 0u, s, -1, NULL, 0);
    if (n <= 0) {
        return QS_ERR_FORMAT;
    }
    w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (w == NULL) {
        return QS_ERR_NOMEM;
    }
    if (MultiByteToWideChar(CP_UTF8, 0u, s, -1, w, n) <= 0) {
        free(w);
        return QS_ERR_FORMAT;
    }
    *out = w;
    return QS_OK;
}

static HRESULT mf_get_size(IMFMediaType *type, REFGUID key, UINT32 *w,
                           UINT32 *h) {
    UINT64 v = 0u;
    HRESULT hr;
    if (type == NULL || w == NULL || h == NULL) {
        return E_INVALIDARG;
    }
    hr = type->lpVtbl->GetUINT64(type, key, &v);
    if (FAILED(hr)) {
        return hr;
    }
    *w = (UINT32)(v >> 32);
    *h = (UINT32)(v & 0xFFFFFFFFu);
    return S_OK;
}

static uint32_t mf_reader_duration_ms(IMFSourceReader *reader) {
    PROPVARIANT var;
    uint64_t hns = 0u;
    uint32_t ms = 0u;
    PropVariantInit(&var);
    if (SUCCEEDED(IMFSourceReader_GetPresentationAttribute(
            reader, (DWORD)MF_SOURCE_READER_MEDIASOURCE, &MF_PD_DURATION,
            &var))) {
        if (var.vt == VT_UI8) {
            hns = (uint64_t)var.uhVal.QuadPart;
        } else if (var.vt == VT_I8) {
            hns = (uint64_t)var.hVal.QuadPart;
        } else if (var.vt == VT_UI4) {
            hns = (uint64_t)var.ulVal;
        }
        ms = (uint32_t)(hns / 10000u);
    }
    (void)PropVariantClear(&var);
    return ms;
}

static IMFMediaType *mf_make_pcm_type(uint32_t channels, uint32_t rate) {
    IMFMediaType *mt = NULL;
    HRESULT hr = MFCreateMediaType(&mt);
    if (FAILED(hr) || mt == NULL) {
        return NULL;
    }
    hr = IMFMediaType_SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    if (SUCCEEDED(hr)) {
        hr = IMFMediaType_SetGUID(mt, &MF_MT_SUBTYPE, &MFAudioFormat_PCM);
    }
    if (SUCCEEDED(hr)) {
        hr = IMFMediaType_SetUINT32(mt, &MF_MT_AUDIO_NUM_CHANNELS, channels);
    }
    if (SUCCEEDED(hr)) {
        hr = IMFMediaType_SetUINT32(mt, &MF_MT_AUDIO_SAMPLES_PER_SECOND, rate);
    }
    if (SUCCEEDED(hr)) {
        hr = IMFMediaType_SetUINT32(mt, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16u);
    }
    if (SUCCEEDED(hr)) {
        hr = IMFMediaType_SetUINT32(mt, &MF_MT_AUDIO_BLOCK_ALIGNMENT,
                                    channels * 2u);
    }
    if (SUCCEEDED(hr)) {
        hr = IMFMediaType_SetUINT32(
            mt, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, rate * channels * 2u);
    }
    if (FAILED(hr)) {
        IMFMediaType_Release(mt);
        return NULL;
    }
    return mt;
}

static int mf_decode_audio_reader(IMFSourceReader *reader, QsPcm *out,
                                  char *errbuf, size_t errcap) {
    IMFMediaType *mt = NULL;
    IMFMediaType *current = NULL;
    UINT32 channels = 2u;
    UINT32 rate = QS_MIXER_SAMPLE_RATE;
    HRESULT hr;
    int16_t *pcm = NULL;
    size_t cap_frames = 0u;
    size_t frames = 0u;
    float *stereo = NULL;
    int st = QS_OK;

    if (reader == NULL || out == NULL) {
        return QS_ERR_ARG;
    }
    memset(out, 0, sizeof *out);
    hr = IMFSourceReader_SetStreamSelection(
        reader, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED(hr)) {
        mf_set_error(errbuf, errcap, "audio stream select failed", hr);
        return QS_ERR_UNSUPPORTED;
    }
    hr = IMFSourceReader_SetStreamSelection(
        reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    if (FAILED(hr)) {
        mf_set_error(errbuf, errcap, "no audio stream", hr);
        return QS_ERR_UNSUPPORTED;
    }
    mt = mf_make_pcm_type(2u, QS_MIXER_SAMPLE_RATE);
    if (mt != NULL) {
        hr = IMFSourceReader_SetCurrentMediaType(
            reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, NULL, mt);
        IMFMediaType_Release(mt);
        mt = NULL;
    } else {
        hr = E_OUTOFMEMORY;
    }
    if (FAILED(hr)) {
        /* Fall back to the decoder's native PCM layout (MP3 is usually 16-bit
         * at 44.1/48 kHz); convert/resample to stereo 48 kHz below. */
        IMFMediaType *native = NULL;
        UINT32 bits = 0u;
        hr = IMFSourceReader_GetNativeMediaType(
            reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0u, &native);
        if (FAILED(hr) || native == NULL) {
            mf_set_error(errbuf, errcap, "native audio type failed", hr);
            return QS_ERR_UNSUPPORTED;
        }
        channels = 0u;
        rate = 0u;
        bits = 0u;
        (void)IMFMediaType_GetUINT32(native, &MF_MT_AUDIO_NUM_CHANNELS,
                                     &channels);
        (void)IMFMediaType_GetUINT32(native, &MF_MT_AUDIO_SAMPLES_PER_SECOND,
                                     &rate);
        (void)IMFMediaType_GetUINT32(native, &MF_MT_AUDIO_BITS_PER_SAMPLE,
                                     &bits);
        if (channels != 1u && channels != 2u) {
            IMFMediaType_Release(native);
            snprintf(errbuf, errcap,
                     "unsupported audio channel count %u", channels);
            return QS_ERR_UNSUPPORTED;
        }
        if (bits != 0u && bits != 16u) {
            IMFMediaType_Release(native);
            snprintf(errbuf, errcap, "unsupported audio bit depth %u", bits);
            return QS_ERR_UNSUPPORTED;
        }
        if (rate == 0u) {
            IMFMediaType_Release(native);
            return QS_ERR_UNSUPPORTED;
        }
        mt = mf_make_pcm_type(channels, rate);
        if (mt == NULL) {
            IMFMediaType_Release(native);
            return QS_ERR_NOMEM;
        }
        hr = IMFSourceReader_SetCurrentMediaType(
            reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, NULL, mt);
        IMFMediaType_Release(mt);
        IMFMediaType_Release(native);
        if (FAILED(hr)) {
            mf_set_error(errbuf, errcap, "PCM audio type rejected", hr);
            return QS_ERR_UNSUPPORTED;
        }
    }
    hr = IMFSourceReader_GetCurrentMediaType(
        reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &current);
    if (SUCCEEDED(hr) && current != NULL) {
        UINT32 v = 0u;
        if (SUCCEEDED(IMFMediaType_GetUINT32(
                current, &MF_MT_AUDIO_NUM_CHANNELS, &v)) &&
            (v == 1u || v == 2u)) {
            channels = v;
        }
        if (SUCCEEDED(IMFMediaType_GetUINT32(
                current, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)) &&
            v != 0u) {
            rate = v;
        }
        IMFMediaType_Release(current);
        current = NULL;
    }
    for (;;) {
        DWORD flags = 0u;
        LONGLONG timestamp = 0;
        IMFSample *sample = NULL;
        hr = IMFSourceReader_ReadSample(
            reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0u, NULL,
            &flags, &timestamp, &sample);
        if (FAILED(hr)) {
            mf_set_error(errbuf, errcap, "audio ReadSample failed", hr);
            st = QS_MIXER_ERR_FORMAT;
            break;
        }
        if (sample != NULL) {
            IMFMediaBuffer *buf = NULL;
            hr = IMFSample_ConvertToContiguousBuffer(sample, &buf);
            if (SUCCEEDED(hr) && buf != NULL) {
                BYTE *data = NULL;
                DWORD max_len = 0u, cur_len = 0u;
                hr = IMFMediaBuffer_Lock(buf, &data, &max_len, &cur_len);
                if (SUCCEEDED(hr)) {
                    uint32_t chunk_frames =
                        (uint32_t)(cur_len / (channels * 2u));
                    if (chunk_frames > 0u) {
                        size_t need = frames + chunk_frames;
                        if (need > cap_frames) {
                            size_t new_cap = cap_frames == 0u ? 4096u
                                                              : cap_frames;
                            int16_t *grown;
                            while (new_cap < need) {
                                if (new_cap > (1u << 25)) {
                                    break;
                                }
                                new_cap *= 2u;
                            }
                            grown = (int16_t *)realloc(
                                pcm, new_cap * channels * sizeof(int16_t));
                            if (grown == NULL) {
                                IMFMediaBuffer_Unlock(buf);
                                IMFMediaBuffer_Release(buf);
                                IMFSample_Release(sample);
                                st = QS_ERR_NOMEM;
                                break;
                            }
                            pcm = grown;
                            cap_frames = new_cap;
                        }
                        memcpy(pcm + frames * channels, data,
                               (size_t)chunk_frames * channels * 2u);
                        frames += chunk_frames;
                    }
                    IMFMediaBuffer_Unlock(buf);
                }
                IMFMediaBuffer_Release(buf);
            }
            IMFSample_Release(sample);
            if (st != QS_OK) {
                break;
            }
        }
        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0u) {
            break;
        }
    }
    if (st == QS_OK && frames == 0u) {
        st = QS_MIXER_ERR_FORMAT;
        if (errbuf != NULL && errcap > 0u) {
            snprintf(errbuf, errcap, "audio stream produced no samples");
        }
    }
    if (st == QS_OK) {
        stereo = (float *)calloc(frames * 2u, sizeof(float));
        if (stereo == NULL) {
            st = QS_ERR_NOMEM;
        } else if (qs_media_pcm16_to_f32(pcm, channels, (uint32_t)frames,
                                         stereo, (uint32_t)frames, 1.0f) !=
                   QS_OK) {
            free(stereo);
            stereo = NULL;
            st = QS_ERR_FORMAT;
        } else {
            out->samples = stereo;
            out->frames = (uint32_t)frames;
            out->channels = 2u;
            out->sample_rate = rate;
            if (rate != QS_MIXER_SAMPLE_RATE) {
                st = qs_pcm_resample(out, QS_MIXER_SAMPLE_RATE);
                if (st != QS_OK) {
                    qs_pcm_destroy(out);
                }
            }
        }
    }
    free(pcm);
    return st;
}

static int mf_setup_video(QsMfMedia *mf, IMFSourceReader *reader,
                          uint32_t *width, uint32_t *height, int *stride,
                          int *bottom_up, char *errbuf, size_t errcap) {
    IMFMediaType *out_type = NULL;
    IMFMediaType *cur_type = NULL;
    UINT32 w = 0u, h = 0u, def_stride = 0u;
    HRESULT hr;
    int s;
    int bottom;

    hr = IMFSourceReader_SetStreamSelection(
        reader, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED(hr)) {
        mf_set_error(errbuf, errcap, "video stream select failed", hr);
        return QS_ERR_UNSUPPORTED;
    }
    hr = IMFSourceReader_SetStreamSelection(
        reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
    if (FAILED(hr)) {
        mf_set_error(errbuf, errcap, "no video stream", hr);
        return QS_ERR_UNSUPPORTED;
    }
    hr = MFCreateMediaType(&out_type);
    if (FAILED(hr) || out_type == NULL) {
        mf_set_error(errbuf, errcap, "MFCreateMediaType failed", hr);
        return QS_ERR_UNSUPPORTED;
    }
    (void)IMFMediaType_SetGUID(out_type, &MF_MT_MAJOR_TYPE,
                               &MFMediaType_Video);
    (void)IMFMediaType_SetGUID(out_type, &MF_MT_SUBTYPE,
                               &MFVideoFormat_RGB32);
    hr = IMFSourceReader_SetCurrentMediaType(
        reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, out_type);
    IMFMediaType_Release(out_type);
    if (FAILED(hr)) {
        mf_set_error(errbuf, errcap, "RGB32 output type rejected", hr);
        return QS_ERR_UNSUPPORTED;
    }
    hr = IMFSourceReader_GetCurrentMediaType(
        reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur_type);
    if (FAILED(hr) || cur_type == NULL) {
        mf_set_error(errbuf, errcap, "GetCurrentMediaType failed", hr);
        return QS_ERR_UNSUPPORTED;
    }
    hr = mf_get_size(cur_type, &MF_MT_FRAME_SIZE, &w, &h);
    if (FAILED(hr) || w == 0u || h == 0u) {
        IMFMediaType_Release(cur_type);
        mf_set_error(errbuf, errcap, "frame size missing", hr);
        return QS_ERR_UNSUPPORTED;
    }
    if (SUCCEEDED(IMFMediaType_GetUINT32(cur_type, &MF_MT_DEFAULT_STRIDE,
                                         &def_stride))) {
        s = (int)(int32_t)def_stride;
    } else {
        s = (int)(w * 4u);
    }
    if (s == 0) {
        s = (int)(w * 4u);
    }
    bottom = s < 0 ? 1 : 0;
    if (s < 0) {
        s = -s;
    }
    if ((uint32_t)s < w * 4u) {
        s = (int)(w * 4u);
    }
    IMFMediaType_Release(cur_type);
    *width = w;
    *height = h;
    *stride = s;
    *bottom_up = bottom;
    (void)mf;
    return QS_OK;
}

static int mf_open_video_reader(QsMfMedia *mf, const wchar_t *wide_path,
                                IMFSourceReader **reader_out, uint32_t *w_out,
                                uint32_t *h_out, int *stride_out,
                                int *bottom_out, char *errbuf,
                                size_t errcap) {
    IMFSourceReader *reader = NULL;
    IMFAttributes *attrs = NULL;
    uint32_t w = 0u, h = 0u;
    int stride = 0;
    int bottom = 0;
    HRESULT hr;
    int st;
    hr = MFCreateAttributes(&attrs, 1u);
    if (SUCCEEDED(hr) && attrs != NULL) {
        (void)attrs->lpVtbl->SetUINT32(
            attrs, &MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    }
    hr = MFCreateSourceReaderFromURL(wide_path, attrs, &reader);
    if (attrs != NULL) {
        IMFAttributes_Release(attrs);
    }
    if (FAILED(hr) || reader == NULL) {
        mf_set_error(errbuf, errcap, "SourceReader open failed", hr);
        return QS_ERR_UNSUPPORTED;
    }
    st = mf_setup_video(mf, reader, &w, &h, &stride, &bottom, errbuf,
                        errcap);
    if (st != QS_OK) {
        IMFSourceReader_Release(reader);
        return st;
    }
    *reader_out = reader;
    *w_out = w;
    *h_out = h;
    *stride_out = stride;
    *bottom_out = bottom;
    return QS_OK;
}

static int mf_reset_video_reader(QsMfMedia *mf) {
    MfMediaImpl *im = (MfMediaImpl *)mf->impl;
    IMFSourceReader *reader = NULL;
    uint32_t w = 0u, h = 0u;
    int stride = 0, bottom = 0;
    int st;
    if (im == NULL || im->wide_path == NULL) {
        return QS_ERR_ARG;
    }
    st = mf_open_video_reader(mf, im->wide_path, &reader, &w, &h, &stride,
                              &bottom, mf->error, sizeof mf->error);
    if (st != QS_OK) {
        return st;
    }
    if (w != mf->width || h != mf->height) {
        IMFSourceReader_Release(reader);
        return QS_ERR_FORMAT;
    }
    if (im->reader != NULL) {
        IMFSourceReader_Release(im->reader);
    }
    im->reader = reader;
    im->stride = stride;
    im->bottom_up = bottom;
    im->next_frame = 0u;
    return QS_OK;
}

static int mf_copy_video_sample(QsMfMedia *mf, IMFSample *sample,
                                uint8_t *rgba, uint32_t rgba_len) {
    MfMediaImpl *im = (MfMediaImpl *)mf->impl;
    IMFMediaBuffer *buffer = NULL;
    IMF2DBuffer *buffer2d = NULL;
    HRESULT hr;
    int rc = QS_ERR_FORMAT;

    hr = IMFSample_ConvertToContiguousBuffer(sample, &buffer);
    if (FAILED(hr) || buffer == NULL) {
        return QS_ERR_FORMAT;
    }
    hr = IMFMediaBuffer_QueryInterface(buffer, &IID_IMF2DBuffer,
                                       (void **)&buffer2d);
    if (SUCCEEDED(hr) && buffer2d != NULL) {
        BYTE *scan0 = NULL;
        LONG pitch = 0;
        hr = IMF2DBuffer_Lock2D(buffer2d, &scan0, &pitch);
        if (SUCCEEDED(hr) && scan0 != NULL && pitch != 0) {
            uint32_t stride = pitch < 0 ? (uint32_t)(-pitch)
                                        : (uint32_t)pitch;
            int bottom_up = pitch < 0 ? 1 : 0;
            uint64_t needed = (uint64_t)stride * mf->height;
            if (needed <= 0xFFFFFFFFu) {
                rc = qs_media_rgb32_to_rgba(
                    scan0, (uint32_t)needed, mf->width, mf->height, stride,
                    bottom_up, rgba, rgba_len);
            }
            IMF2DBuffer_Unlock2D(buffer2d);
        }
        IMF2DBuffer_Release(buffer2d);
    } else {
        BYTE *data = NULL;
        DWORD max_len = 0u, cur_len = 0u;
        hr = IMFMediaBuffer_Lock(buffer, &data, &max_len, &cur_len);
        if (SUCCEEDED(hr) && data != NULL && max_len > 0u) {
            rc = qs_media_rgb32_to_rgba(data, (uint32_t)max_len, mf->width,
                                        mf->height, (uint32_t)im->stride,
                                        im->bottom_up, rgba, rgba_len);
            IMFMediaBuffer_Unlock(buffer);
        }
    }
    IMFMediaBuffer_Release(buffer);
    return rc;
}

static int mf_read_video_sample(QsMfMedia *mf, uint8_t *rgba,
                                uint32_t rgba_len) {
    MfMediaImpl *im = (MfMediaImpl *)mf->impl;
    int empty_loops = 0;
    if (im == NULL || im->reader == NULL) {
        return QS_ERR_ARG;
    }
    for (;;) {
        DWORD flags = 0u;
        LONGLONG timestamp = 0;
        IMFSample *sample = NULL;
        HRESULT hr = IMFSourceReader_ReadSample(
            im->reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0u, NULL,
            &flags, &timestamp, &sample);
        if (FAILED(hr)) {
            mf_set_error(mf->error, sizeof mf->error, "video ReadSample failed",
                         hr);
            return QS_ERR_UNSUPPORTED;
        }
        if (sample != NULL) {
            int rc = mf_copy_video_sample(mf, sample, rgba, rgba_len);
            IMFSample_Release(sample);
            return rc;
        }
        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0u) {
            if (mf->error[0] == '\0') {
                snprintf(mf->error, sizeof mf->error,
                         "video stream ended at frame %llu",
                         (unsigned long long)im->next_frame);
            }
            return QS_ERR_RANGE;
        }
        empty_loops++;
        if (empty_loops > 256) {
            return QS_ERR_UNSUPPORTED;
        }
    }
}

int qs_mf_available(void) {
#if defined(_WIN32)
    return 1;
#else
    return 0;
#endif
}

void qs_mf_media_init(QsMfMedia *mf) {
    if (mf == NULL) {
        return;
    }
    memset(mf, 0, sizeof *mf);
    mf->initialized = 1;
    mf->backend.user = mf;
    mf->backend.open = NULL;
    mf->backend.close = NULL;
    mf->backend.decode_frame = NULL;
}

static int mf_backend_open(void *user, const char *url, uint32_t *width,
                           uint32_t *height, uint32_t *duration_ms);
static void mf_backend_close(void *user);
static int mf_backend_decode(void *user, uint64_t frame_index,
                             uint32_t width, uint32_t height, uint8_t *rgba,
                             uint32_t rgba_len);

static void mf_bind_backend(QsMfMedia *mf) {
    mf->backend.user = mf;
    mf->backend.open = mf_backend_open;
    mf->backend.close = mf_backend_close;
    mf->backend.decode_frame = mf_backend_decode;
}

int qs_mf_media_open(QsMfMedia *mf, const char *path) {
    MfMediaImpl *im = NULL;
    wchar_t *wide = NULL;
    IMFSourceReader *reader = NULL;
    uint32_t w = 0u, h = 0u, dur = 0u;
    int stride = 0, bottom = 0;
    HRESULT hr;
    int st;
    if (mf == NULL || !mf->initialized || path == NULL || path[0] == '\0') {
        return QS_ERR_ARG;
    }
    if (!qs_mf_available()) {
        snprintf(mf->error, sizeof mf->error,
                 "Media Foundation backend unavailable on this host");
        return QS_ERR_UNSUPPORTED;
    }
    if (mf->opened) {
        qs_mf_media_close(mf);
    }
    im = (MfMediaImpl *)calloc(1u, sizeof *im);
    if (im == NULL) {
        return QS_ERR_NOMEM;
    }
    st = mf_utf8_to_wide(path, &wide);
    if (st != QS_OK) {
        free(im);
        return st;
    }
    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) {
        im->com_initialized = 1;
    } else if (hr != RPC_E_CHANGED_MODE) {
        mf_set_error(mf->error, sizeof mf->error, "CoInitializeEx failed", hr);
        free(wide);
        free(im);
        return QS_ERR_UNSUPPORTED;
    }
    if (mf_global_acquire() != 0) {
        mf_set_error(mf->error, sizeof mf->error, "MFStartup failed",
                     E_FAIL);
        if (im->com_initialized) {
            CoUninitialize();
        }
        free(wide);
        free(im);
        return QS_ERR_UNSUPPORTED;
    }
    im->mf_started = 1;
    st = mf_open_video_reader(mf, wide, &reader, &w, &h, &stride, &bottom,
                              mf->error, sizeof mf->error);
    if (st != QS_OK) {
        mf_global_release();
        if (im->com_initialized) {
            CoUninitialize();
        }
        free(wide);
        free(im);
        return st;
    }
    im->reader = reader;
    im->wide_path = wide;
    im->stride = stride;
    im->bottom_up = bottom;
    im->next_frame = 0u;
    mf->impl = im;
    mf->width = w;
    mf->height = h;
    dur = mf_reader_duration_ms(reader);
    if (dur == 0u) {
        dur = 1u;
    }
    mf->duration_ms = dur;
    mf->video_frames = 0u;
    mf->audio_frames = 0u;
    mf->audio_sample_rate = 0u;
    mf->has_audio = 0;
    mf->error[0] = '\0';
    snprintf(mf->url, sizeof mf->url, "%s", path);
    mf_bind_backend(mf);
    mf->opened = 1;

    /* Decode any audio track eagerly for synchronized cutscene playback. */
    {
        IMFSourceReader *audio_reader = NULL;
        hr = MFCreateSourceReaderFromURL(wide, NULL, &audio_reader);
        if (SUCCEEDED(hr) && audio_reader != NULL) {
            QsPcm audio;
            char aerr[96];
            aerr[0] = '\0';
            if (mf_decode_audio_reader(audio_reader, &audio, aerr,
                                       sizeof aerr) == QS_OK) {
                mf->audio = audio;
                mf->has_audio = 1;
                mf->audio_frames = audio.frames;
                mf->audio_sample_rate = audio.sample_rate;
            }
            IMFSourceReader_Release(audio_reader);
        }
    }
    return QS_OK;
}

void qs_mf_media_close(QsMfMedia *mf) {
    MfMediaImpl *im;
    if (mf == NULL) {
        return;
    }
    im = (MfMediaImpl *)mf->impl;
    if (im != NULL) {
        if (im->reader != NULL) {
            IMFSourceReader_Release(im->reader);
            im->reader = NULL;
        }
        free(im->wide_path);
        im->wide_path = NULL;
        if (im->mf_started) {
            mf_global_release();
        }
        if (im->com_initialized) {
            CoUninitialize();
        }
        free(im);
        mf->impl = NULL;
    }
    if (mf->audio.samples != NULL) {
        qs_pcm_destroy(&mf->audio);
    }
    mf->opened = 0;
    mf->has_audio = 0;
    mf->audio_frames = 0u;
    mf->audio_sample_rate = 0u;
    mf->video_frames = 0u;
}

int qs_mf_media_decode_video(QsMfMedia *mf, uint64_t frame_index,
                             uint8_t *rgba, uint32_t rgba_len) {
    MfMediaImpl *im;
    uint64_t needed = 0u;
    int rc;
    if (mf == NULL || !mf->opened || mf->impl == NULL || rgba == NULL) {
        return QS_ERR_ARG;
    }
    im = (MfMediaImpl *)mf->impl;
    needed = (uint64_t)mf->width * mf->height * 4u;
    if ((uint64_t)rgba_len < needed) {
        return QS_ERR_RANGE;
    }
    if (frame_index < im->next_frame) {
        rc = mf_reset_video_reader(mf);
        if (rc != QS_OK) {
            return rc;
        }
    }
    while (im->next_frame < frame_index) {
        rc = mf_read_video_sample(mf, rgba, rgba_len);
        if (rc != QS_OK) {
            return rc;
        }
        im->next_frame++;
    }
    rc = mf_read_video_sample(mf, rgba, rgba_len);
    if (rc != QS_OK) {
        return rc;
    }
    im->next_frame++;
    mf->video_frames++;
    return QS_OK;
}

const QsPcm *qs_mf_media_audio(const QsMfMedia *mf) {
    if (mf == NULL || !mf->has_audio || mf->audio.samples == NULL) {
        return NULL;
    }
    return &mf->audio;
}

int qs_mf_media_open_player(QsMfMedia *mf, QsMediaPlayer *player,
                            const char *path) {
    int st;
    if (mf == NULL || player == NULL || path == NULL) {
        return QS_ERR_ARG;
    }
    if (!mf->initialized) {
        qs_mf_media_init(mf);
    }
    mf_bind_backend(mf);
    st = qs_media_open_backend(player, &mf->backend, path);
    return st;
}

static int mf_backend_open(void *user, const char *url, uint32_t *width,
                           uint32_t *height, uint32_t *duration_ms) {
    QsMfMedia *mf = (QsMfMedia *)user;
    int st = qs_mf_media_open(mf, url);
    if (st != QS_OK) {
        return st != 0 ? st : QS_ERR_UNSUPPORTED;
    }
    if (width != NULL) {
        *width = mf->width;
    }
    if (height != NULL) {
        *height = mf->height;
    }
    if (duration_ms != NULL) {
        *duration_ms = mf->duration_ms;
    }
    return QS_OK;
}

static void mf_backend_close(void *user) {
    qs_mf_media_close((QsMfMedia *)user);
}

static int mf_backend_decode(void *user, uint64_t frame_index,
                             uint32_t width, uint32_t height, uint8_t *rgba,
                             uint32_t rgba_len) {
    QsMfMedia *mf = (QsMfMedia *)user;
    if (mf == NULL || width != mf->width || height != mf->height) {
        return QS_ERR_ARG;
    }
    return qs_mf_media_decode_video(mf, frame_index, rgba, rgba_len);
}

int qs_mp3_decode(const uint8_t *data, uint32_t len, QsPcm *out) {
    if (data == NULL || len == 0u || out == NULL) {
        return QS_ERR_ARG;
    }
    memset(out, 0, sizeof *out);
#if !defined(_WIN32)
    return QS_ERR_UNSUPPORTED;
#else
    {
        wchar_t temp_dir[MAX_PATH];
        wchar_t temp_file[MAX_PATH];
        HANDLE fh;
        DWORD written = 0u;
        IMFSourceReader *reader = NULL;
        HRESULT hr;
        int st = QS_ERR_UNSUPPORTED;
        int com_init = 0;
        char errbuf[128];

        if (!qs_mf_available()) {
            return QS_ERR_UNSUPPORTED;
        }
        if (GetTempPathW(MAX_PATH, temp_dir) == 0u ||
            GetTempFileNameW(temp_dir, L"qsm", 0u, temp_file) == 0u) {
            return QS_ERR_NOMEM;
        }
        fh = CreateFileW(temp_file, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_TEMPORARY, NULL);
        if (fh == INVALID_HANDLE_VALUE) {
            DeleteFileW(temp_file);
            return QS_ERR_NOT_FOUND;
        }
        if (!WriteFile(fh, data, (DWORD)len, &written, NULL) ||
            written != (DWORD)len) {
            CloseHandle(fh);
            DeleteFileW(temp_file);
            return QS_MIXER_ERR_FORMAT;
        }
        CloseHandle(fh);
        hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
        if (SUCCEEDED(hr)) {
            com_init = 1;
        } else if (hr != RPC_E_CHANGED_MODE) {
            DeleteFileW(temp_file);
            return QS_ERR_UNSUPPORTED;
        }
        if (mf_global_acquire() != 0) {
            if (com_init) {
                CoUninitialize();
            }
            DeleteFileW(temp_file);
            return QS_ERR_UNSUPPORTED;
        }
        hr = MFCreateSourceReaderFromURL(temp_file, NULL, &reader);
        if (SUCCEEDED(hr) && reader != NULL) {
            errbuf[0] = '\0';
            st = mf_decode_audio_reader(reader, out, errbuf, sizeof errbuf);
        } else {
            st = QS_MIXER_ERR_FORMAT;
        }
        if (reader != NULL) {
            IMFSourceReader_Release(reader);
        }
        mf_global_release();
        if (com_init) {
            CoUninitialize();
        }
        DeleteFileW(temp_file);
        return st;
    }
#endif
}
#else
void qs_mf_media_init(QsMfMedia *mf) {
    if (mf == NULL) {
        return;
    }
    memset(mf, 0, sizeof *mf);
    mf->initialized = 1;
}

int qs_mf_available(void) {
    return 0;
}

int qs_mf_media_open(QsMfMedia *mf, const char *path) {
    (void)path;
    if (mf == NULL) {
        return QS_ERR_ARG;
    }
    if (!mf->initialized) {
        qs_mf_media_init(mf);
    }
    snprintf(mf->error, sizeof mf->error,
             "Media Foundation backend unavailable on this host");
    return QS_ERR_UNSUPPORTED;
}

void qs_mf_media_close(QsMfMedia *mf) {
    if (mf == NULL) {
        return;
    }
    if (mf->audio.samples != NULL) {
        qs_pcm_destroy(&mf->audio);
    }
    mf->opened = 0;
    mf->has_audio = 0;
}

int qs_mf_media_decode_video(QsMfMedia *mf, uint64_t frame_index,
                             uint8_t *rgba, uint32_t rgba_len) {
    (void)mf;
    (void)frame_index;
    (void)rgba;
    (void)rgba_len;
    return QS_ERR_UNSUPPORTED;
}

const QsPcm *qs_mf_media_audio(const QsMfMedia *mf) {
    (void)mf;
    return NULL;
}

int qs_mf_media_open_player(QsMfMedia *mf, QsMediaPlayer *player,
                            const char *path) {
    (void)mf;
    (void)player;
    (void)path;
    return QS_ERR_UNSUPPORTED;
}

int qs_mp3_decode(const uint8_t *data, uint32_t len, QsPcm *out) {
    if (data == NULL || len == 0u || out == NULL) {
        return QS_ERR_ARG;
    }
    memset(out, 0, sizeof *out);
    return QS_ERR_UNSUPPORTED;
}
#endif
