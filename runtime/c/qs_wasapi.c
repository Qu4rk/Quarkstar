/* Quarkstar Windows WASAPI shared-mode audio device (C runtime, Phase 6).
 * Original code; no game data. */
#include "qs_wasapi.h"

#include "qs_host.h"
#include "qs_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

/* GUID values match the Windows SDK headers (mmdeviceapi.h MIDL_INTERFACE /
 * DECLSPEC_UUID and audioclient.h MIDL_INTERFACE declarations for this SDK). */
static const GUID k_clsid_mmdeviceenumerator = {
    0xBCDE0395u, 0xE52Fu, 0x467Cu,
    {0x8Eu, 0x3Du, 0xC4u, 0x57u, 0x92u, 0x91u, 0x69u, 0x2Eu}};
static const GUID k_iid_mmdeviceenumerator = {
    0xA95664D2u, 0x9614u, 0x4F35u,
    {0xA7u, 0x46u, 0xDEu, 0x8Du, 0xB6u, 0x36u, 0x17u, 0xE6u}};
static const GUID k_iid_iaudioclient = {
    0x1CB9AD4Cu, 0xDBFAu, 0x4c32u,
    {0xB1u, 0x78u, 0xC2u, 0xF5u, 0x68u, 0xA7u, 0x03u, 0xB2u}};
static const GUID k_iid_iaudiorenderclient = {
    0xF294ACFCu, 0x3146u, 0x4483u,
    {0xA7u, 0xBFu, 0xADu, 0xDCu, 0xA7u, 0xC2u, 0x60u, 0xE2u}};
#endif

#if defined(_WIN32)
typedef struct WasapiImpl {
    HANDLE thread;
    HANDLE stop_event;
    HANDLE init_event;
    CRITICAL_SECTION lock;
    int lock_init;
    int init_result;
    int running;
    int paused;
    int ever_queued;
    int in_underrun;
    int com_initialized;
    IAudioClient *client;
    IAudioRenderClient *render;
    IMMDeviceEnumerator *enumerator;
    IMMDevice *device;
    uint8_t *ring;
    uint32_t ring_cap;
    uint32_t ring_head;
    uint32_t ring_tail;
    uint32_t ring_len;
    uint32_t frame_bytes;
    uint32_t buffer_frames;
    uint64_t frames_played;
    uint64_t frames_submitted;
    uint32_t underruns;
    uint32_t queue_failures;
    char error[160];
} WasapiImpl;

static void wasapi_error_lock(WasapiImpl *im, const char *msg, long hr) {
    if (im == NULL) {
        return;
    }
    if (im->lock_init) {
        EnterCriticalSection(&im->lock);
    }
    snprintf(im->error, sizeof im->error, "%s (0x%08lX)", msg,
             (unsigned long)hr);
    if (im->lock_init) {
        LeaveCriticalSection(&im->lock);
    }
}

static void wasapi_release_com(WasapiImpl *im) {
    if (im->render != NULL) {
        IAudioRenderClient_Release(im->render);
        im->render = NULL;
    }
    if (im->client != NULL) {
        IAudioClient_Stop(im->client);
        IAudioClient_Release(im->client);
        im->client = NULL;
    }
    if (im->device != NULL) {
        IMMDevice_Release(im->device);
        im->device = NULL;
    }
    if (im->enumerator != NULL) {
        IMMDeviceEnumerator_Release(im->enumerator);
        im->enumerator = NULL;
    }
}

static DWORD WINAPI wasapi_thread(LPVOID arg) {
    QsWasapiDevice *dev = (QsWasapiDevice *)arg;
    WasapiImpl *im = (WasapiImpl *)dev->impl;
    HRESULT hr;
    WAVEFORMATEX fmt;
    UINT32 buffer_frames = 0u;

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) {
        im->com_initialized = 1;
    } else {
        wasapi_error_lock(im, "CoInitializeEx failed", (long)hr);
        goto init_fail;
    }
    hr = CoCreateInstance(&k_clsid_mmdeviceenumerator, NULL, CLSCTX_ALL,
                          &k_iid_mmdeviceenumerator,
                          (void **)&im->enumerator);
    if (FAILED(hr) || im->enumerator == NULL) {
        wasapi_error_lock(im, "MMDeviceEnumerator create failed", (long)hr);
        goto init_fail;
    }
    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(
        im->enumerator, eRender, eConsole, &im->device);
    if (FAILED(hr) || im->device == NULL) {
        wasapi_error_lock(im, "no default render endpoint", (long)hr);
        goto init_fail;
    }
    hr = IMMDevice_Activate(im->device, &k_iid_iaudioclient, CLSCTX_ALL, NULL,
                            (void **)&im->client);
    if (FAILED(hr) || im->client == NULL) {
        wasapi_error_lock(im, "IAudioClient activate failed", (long)hr);
        goto init_fail;
    }
    memset(&fmt, 0, sizeof fmt);
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = (WORD)dev->channels;
    fmt.nSamplesPerSec = dev->sample_rate;
    fmt.wBitsPerSample = 16u;
    fmt.nBlockAlign = (WORD)(dev->channels * 2u);
    fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
    fmt.cbSize = 0u;
    hr = IAudioClient_Initialize(
        im->client, AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
            AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        1000000LL /* 100 ms shared buffer */, 0, &fmt, NULL);
    if (FAILED(hr)) {
        wasapi_error_lock(im, "IAudioClient Initialize failed", (long)hr);
        goto init_fail;
    }
    hr = IAudioClient_GetBufferSize(im->client, &buffer_frames);
    if (FAILED(hr) || buffer_frames == 0u) {
        wasapi_error_lock(im, "IAudioClient GetBufferSize failed", (long)hr);
        goto init_fail;
    }
    hr = IAudioClient_GetService(im->client, &k_iid_iaudiorenderclient,
                                 (void **)&im->render);
    if (FAILED(hr) || im->render == NULL) {
        wasapi_error_lock(im, "IAudioRenderClient service failed", (long)hr);
        goto init_fail;
    }
    hr = IAudioClient_Start(im->client);
    if (FAILED(hr)) {
        wasapi_error_lock(im, "IAudioClient Start failed", (long)hr);
        goto init_fail;
    }

    EnterCriticalSection(&im->lock);
    im->buffer_frames = buffer_frames;
    dev->buffer_frames = buffer_frames;
    im->init_result = 0;
    im->running = 1;
    dev->device_ok = 1;
    LeaveCriticalSection(&im->lock);
    SetEvent(im->init_event);

    for (;;) {
        DWORD wait;
        UINT32 padding = 0u;
        UINT32 avail;
        BYTE *data = NULL;
        uint32_t fill_bytes;
        uint32_t to_copy;
        int paused;
        int was_empty;

        wait = WaitForSingleObject(im->stop_event, 5u);
        if (wait == WAIT_OBJECT_0) {
            break;
        }
        hr = IAudioClient_GetCurrentPadding(im->client, &padding);
        if (FAILED(hr)) {
            wasapi_error_lock(im, "GetCurrentPadding failed", (long)hr);
            break;
        }
        if (padding >= im->buffer_frames) {
            continue;
        }
        avail = im->buffer_frames - padding;
        was_empty = padding == 0u ? 1 : 0;
        hr = IAudioRenderClient_GetBuffer(im->render, avail, &data);
        if (FAILED(hr) || data == NULL) {
            wasapi_error_lock(im, "IAudioRenderClient GetBuffer failed",
                              (long)hr);
            break;
        }
        fill_bytes = avail * im->frame_bytes;
        EnterCriticalSection(&im->lock);
        paused = im->paused;
        if (paused) {
            memset(data, 0, fill_bytes);
            im->in_underrun = 0;
            LeaveCriticalSection(&im->lock);
        } else {
            to_copy = im->ring_len < fill_bytes ? im->ring_len : fill_bytes;
            to_copy -= to_copy % im->frame_bytes;
            if (to_copy > 0u) {
                uint32_t first = im->ring_cap - im->ring_head;
                if (first >= to_copy) {
                    memcpy(data, im->ring + im->ring_head, to_copy);
                    im->ring_head = (im->ring_head + to_copy) % im->ring_cap;
                } else {
                    memcpy(data, im->ring + im->ring_head, first);
                    memcpy(data + first, im->ring, to_copy - first);
                    im->ring_head = to_copy - first;
                }
                im->ring_len -= to_copy;
                im->frames_played += to_copy / im->frame_bytes;
                im->in_underrun = 0;
                if (to_copy < fill_bytes) {
                    memset(data + to_copy, 0, fill_bytes - to_copy);
                }
            } else {
                memset(data, 0, fill_bytes);
                if (was_empty && im->ever_queued &&
                    im->frames_played > 0u) {
                    if (!im->in_underrun) {
                        im->underruns++;
                        im->in_underrun = 1;
                    }
                }
            }
            LeaveCriticalSection(&im->lock);
        }
        hr = IAudioRenderClient_ReleaseBuffer(im->render, avail, 0);
        if (FAILED(hr)) {
            wasapi_error_lock(im, "IAudioRenderClient ReleaseBuffer failed",
                              (long)hr);
            break;
        }
    }

    EnterCriticalSection(&im->lock);
    im->running = 0;
    dev->frames_played = im->frames_played;
    dev->underruns = im->underruns;
    dev->frames_submitted = im->frames_submitted;
    dev->queue_failures = im->queue_failures;
    if (im->error[0] != '\0') {
        snprintf(dev->error, sizeof dev->error, "%s", im->error);
    }
    LeaveCriticalSection(&im->lock);
    wasapi_release_com(im);
    if (im->com_initialized) {
        CoUninitialize();
        im->com_initialized = 0;
    }
    return 0u;

init_fail:
    EnterCriticalSection(&im->lock);
    im->init_result = -1;
    if (im->error[0] != '\0') {
        snprintf(dev->error, sizeof dev->error, "%s", im->error);
    }
    LeaveCriticalSection(&im->lock);
    SetEvent(im->init_event);
    wasapi_release_com(im);
    if (im->com_initialized) {
        CoUninitialize();
        im->com_initialized = 0;
    }
    return 0u;
}

static void wasapi_sync_status(QsWasapiDevice *dev) {
    WasapiImpl *im = (WasapiImpl *)dev->impl;
    if (im == NULL || !im->lock_init) {
        return;
    }
    EnterCriticalSection(&im->lock);
    dev->frames_submitted = im->frames_submitted;
    dev->frames_played = im->frames_played;
    dev->underruns = im->underruns;
    dev->queue_failures = im->queue_failures;
    LeaveCriticalSection(&im->lock);
}

static int wasapi_backend_open(void *user, uint32_t sample_rate,
                               uint32_t channels, uint32_t frames) {
    QsWasapiDevice *dev = (QsWasapiDevice *)user;
    WasapiImpl *im;
    DWORD wait;
    if (dev == NULL) {
        return -1;
    }
    if (dev->opened) {
        return 0;
    }
    if (sample_rate == 0u || channels != 2u) {
        snprintf(dev->error, sizeof dev->error,
                 "WASAPI requires stereo PCM (got %u ch at %u Hz)", channels,
                 sample_rate);
        return -1;
    }
    im = (WasapiImpl *)calloc(1u, sizeof *im);
    if (im == NULL) {
        snprintf(dev->error, sizeof dev->error, "WASAPI out of memory");
        return -1;
    }
    InitializeCriticalSection(&im->lock);
    im->lock_init = 1;
    im->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    im->init_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    im->frame_bytes = channels * 2u;
    im->ring_cap = sample_rate * im->frame_bytes * 2u;
    im->ring = (uint8_t *)malloc(im->ring_cap);
    if (im->stop_event == NULL || im->init_event == NULL ||
        im->ring == NULL) {
        snprintf(dev->error, sizeof dev->error,
                 "WASAPI allocation failed");
        if (im->stop_event != NULL) {
            CloseHandle(im->stop_event);
        }
        if (im->init_event != NULL) {
            CloseHandle(im->init_event);
        }
        free(im->ring);
        DeleteCriticalSection(&im->lock);
        free(im);
        return -1;
    }
    dev->impl = im;
    dev->sample_rate = sample_rate;
    dev->channels = channels;
    dev->frames_per_chunk = frames;
    im->init_result = -1;
    im->thread = CreateThread(NULL, 0u, wasapi_thread, dev, 0u, NULL);
    if (im->thread == NULL) {
        snprintf(dev->error, sizeof dev->error, "WASAPI thread create failed");
        CloseHandle(im->stop_event);
        CloseHandle(im->init_event);
        free(im->ring);
        DeleteCriticalSection(&im->lock);
        free(im);
        dev->impl = NULL;
        return -1;
    }
    wait = WaitForSingleObject(im->init_event, 5000u);
    if (wait != WAIT_OBJECT_0 || im->init_result != 0) {
        SetEvent(im->stop_event);
        WaitForSingleObject(im->thread, INFINITE);
        CloseHandle(im->thread);
        CloseHandle(im->stop_event);
        CloseHandle(im->init_event);
        free(im->ring);
        DeleteCriticalSection(&im->lock);
        dev->impl = NULL;
        if (dev->error[0] == '\0') {
            snprintf(dev->error, sizeof dev->error,
                     "WASAPI initialization failed or timed out");
        }
        return -1;
    }
    dev->opened = 1;
    dev->paused = 0;
    dev->device_ok = 1;
    dev->error[0] = '\0';
    return 0;
}

static void wasapi_backend_close(void *user) {
    QsWasapiDevice *dev = (QsWasapiDevice *)user;
    WasapiImpl *im;
    if (dev == NULL || dev->impl == NULL) {
        return;
    }
    im = (WasapiImpl *)dev->impl;
    wasapi_sync_status(dev);
    if (im->thread != NULL) {
        SetEvent(im->stop_event);
        WaitForSingleObject(im->thread, INFINITE);
        CloseHandle(im->thread);
        im->thread = NULL;
    }
    wasapi_sync_status(dev);
    if (im->stop_event != NULL) {
        CloseHandle(im->stop_event);
    }
    if (im->init_event != NULL) {
        CloseHandle(im->init_event);
    }
    free(im->ring);
    if (im->lock_init) {
        DeleteCriticalSection(&im->lock);
    }
    if (im->error[0] != '\0' && dev->error[0] == '\0') {
        snprintf(dev->error, sizeof dev->error, "%s", im->error);
    }
    free(im);
    dev->impl = NULL;
    dev->opened = 0;
    dev->paused = 0;
    dev->device_ok = 0;
}

static int wasapi_backend_set_paused(void *user, int paused) {
    QsWasapiDevice *dev = (QsWasapiDevice *)user;
    WasapiImpl *im;
    if (dev == NULL || dev->impl == NULL) {
        return -1;
    }
    im = (WasapiImpl *)dev->impl;
    EnterCriticalSection(&im->lock);
    im->paused = paused != 0 ? 1 : 0;
    if (im->paused) {
        im->in_underrun = 0;
    }
    dev->paused = im->paused;
    dev->pause_calls++;
    LeaveCriticalSection(&im->lock);
    return 0;
}

static uint32_t wasapi_backend_queued_bytes(void *user) {
    QsWasapiDevice *dev = (QsWasapiDevice *)user;
    WasapiImpl *im;
    uint32_t queued;
    if (dev == NULL || dev->impl == NULL) {
        return 0u;
    }
    im = (WasapiImpl *)dev->impl;
    EnterCriticalSection(&im->lock);
    queued = im->ring_len;
    dev->frames_played = im->frames_played;
    dev->frames_submitted = im->frames_submitted;
    dev->underruns = im->underruns;
    dev->queue_failures = im->queue_failures;
    if (im->error[0] != '\0' && dev->error[0] == '\0') {
        snprintf(dev->error, sizeof dev->error, "%s", im->error);
    }
    LeaveCriticalSection(&im->lock);
    return queued;
}

static int wasapi_backend_queue(void *user, const void *data,
                                uint32_t bytes) {
    QsWasapiDevice *dev = (QsWasapiDevice *)user;
    WasapiImpl *im;
    uint32_t first;
    const uint8_t *src = (const uint8_t *)data;
    if (dev == NULL || dev->impl == NULL || data == NULL || bytes == 0u) {
        return -1;
    }
    im = (WasapiImpl *)dev->impl;
    if ((bytes % im->frame_bytes) != 0u) {
        return -1;
    }
    EnterCriticalSection(&im->lock);
    if (im->ring_len + bytes > im->ring_cap) {
        im->queue_failures++;
        dev->queue_failures = im->queue_failures;
        LeaveCriticalSection(&im->lock);
        return -1;
    }
    first = im->ring_cap - im->ring_tail;
    if (first >= bytes) {
        memcpy(im->ring + im->ring_tail, src, bytes);
        im->ring_tail = (im->ring_tail + bytes) % im->ring_cap;
    } else {
        memcpy(im->ring + im->ring_tail, src, first);
        memcpy(im->ring, src + first, bytes - first);
        im->ring_tail = bytes - first;
    }
    im->ring_len += bytes;
    im->ever_queued = 1;
    im->in_underrun = 0;
    im->frames_submitted += bytes / im->frame_bytes;
    dev->frames_submitted = im->frames_submitted;
    LeaveCriticalSection(&im->lock);
    return 0;
}

static const QsAudioDeviceBackend k_wasapi_backend = {
    "wasapi-shared",
    wasapi_backend_open,
    wasapi_backend_close,
    wasapi_backend_set_paused,
    wasapi_backend_queued_bytes,
    wasapi_backend_queue,
};
#else
static const QsAudioDeviceBackend k_wasapi_backend = {
    "wasapi-unavailable",
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
};
#endif

void qs_wasapi_device_init(QsWasapiDevice *dev) {
    if (dev == NULL) {
        return;
    }
    memset(dev, 0, sizeof *dev);
    dev->initialized = 1;
    dev->channels = 2u;
    dev->sample_rate = QS_MIXER_SAMPLE_RATE;
}

int qs_wasapi_available(void) {
#if defined(_WIN32)
    return 1;
#else
    return 0;
#endif
}

const QsAudioDeviceBackend *qs_wasapi_device_backend(void) {
    return &k_wasapi_backend;
}

int qs_host_audio_open_wasapi(struct QsHost *h, QsWasapiDevice *dev) {
    int st;
    if (h == NULL || dev == NULL || !dev->initialized) {
        return QS_ERR_ARG;
    }
    if (dev->opened) {
        return QS_OK;
    }
    st = qs_host_audio_device_open(h, qs_wasapi_device_backend(), dev);
    if (st != QS_OK && dev->impl != NULL) {
        const QsAudioDeviceBackend *be = qs_wasapi_device_backend();
        if (be->close != NULL) {
            be->close(dev);
        }
    }
    return st;
}

void qs_host_audio_close_wasapi(struct QsHost *h, QsWasapiDevice *dev) {
    if (h != NULL) {
        qs_host_audio_device_close(h);
    }
    if (dev != NULL && dev->impl != NULL) {
        const QsAudioDeviceBackend *be = qs_wasapi_device_backend();
        if (be->close != NULL) {
            be->close(dev);
        }
    }
}
