/* Quarkstar host audio mixer and A/V clock (C runtime, Phase 6 / D-012).
 * Original code; no game data. Decodes PCM WAV (PCM16 and IEEE-float32,
 * mono/stereo) to interleaved float stereo, mixes voices with gain, pan,
 * looping, pause, simple 3D distance attenuation, master gain and ducking,
 * quantizes to PCM16, and drives an audio-clock A/V frame counter (reference:
 * runtime/avclock.py). MP3 decoding uses qs_mp3_decode (Windows Media
 * Foundation on Windows); qs_wasapi provides the real Windows shared-mode
 * queue. qs_audio_attach_mixer/qs_audio_render connect this mixer to the
 * recorded AudioUnit render callback and qs_audio_device pumps it.
 */
#ifndef QS_MIXER_H
#define QS_MIXER_H

#include <stdint.h>

#define QS_MIXER_MAX_VOICES 32u
#define QS_MIXER_SAMPLE_RATE 48000u
#define QS_MIXER_MAX_WAV_BYTES (64u << 20)
#define QS_MIXER_ERR_FORMAT (-30)

typedef struct QsPcm {
    float *samples; /* interleaved stereo */
    uint32_t frames;
    uint32_t channels;
    uint32_t sample_rate;
} QsPcm;

/* Decode a RIFF/WAVE buffer. Supports format 1 (PCM 8/16/24/32-bit), format
 * 3 (float32) and format 0x11 (IMA ADPCM, 4-bit, block aligned), 1 or 2
 * channels. Output is interleaved stereo float (-1..1).
 * Returns QS_OK, QS_ERR_ARG, QS_MIXER_ERR_FORMAT or QS_ERR_NOMEM. */
int qs_wav_decode(const uint8_t *data, uint32_t len, QsPcm *out);
/* Decode an MP3 buffer to interleaved stereo float (-1..1) at 48 kHz using
 * the host platform decoder (Windows Media Foundation on Windows). Returns
 * QS_OK, QS_ERR_ARG, QS_MIXER_ERR_FORMAT, QS_ERR_NOMEM or QS_ERR_UNSUPPORTED
 * when the platform decoder is unavailable. */
int qs_mp3_decode(const uint8_t *data, uint32_t len, QsPcm *out);
void qs_pcm_destroy(QsPcm *pcm);
/* Linearly resample an interleaved stereo QsPcm to `target_rate` in place
 * (no-op when rates match). Returns QS_OK, QS_ERR_ARG or QS_ERR_NOMEM. */
int qs_pcm_resample(QsPcm *pcm, uint32_t target_rate);

typedef struct QsMixerVoice {
    int used;
    int playing;
    int paused;
    int loop;
    int spatial;
    float *samples; /* interleaved stereo, owned */
    uint32_t frames;
    double position;
    float gain;
    float pan; /* -1 left .. +1 right */
    float pos[3];
    float ref_dist;
    float max_dist;
    float rolloff;
} QsMixerVoice;

typedef struct QsMixer {
    int initialized;
    uint32_t sample_rate;
    uint32_t max_voices;
    float master_gain;
    float duck_target;
    float duck_current;
    int paused;
    float listener[3];
    QsMixerVoice voices[QS_MIXER_MAX_VOICES];
    uint32_t active_voices;
    uint64_t mixed_frames;
    uint32_t wav_loads;
    uint32_t mp3_loads;
    uint32_t voice_starts;
    uint32_t voice_stops;
    uint32_t voice_finishes;
    float peak;
} QsMixer;

void qs_mixer_init(QsMixer *m, uint32_t sample_rate);
void qs_mixer_destroy(QsMixer *m);
/* Start a voice from interleaved stereo float samples (copied). Returns a
 * voice index via voice_out. Fails with QS_ERR_TOO_MANY when all voice slots
 * are in use or max_voices is reached. */
int qs_mixer_play_pcm(QsMixer *m, const float *stereo, uint32_t frames,
                      int loop, float gain, uint32_t *voice_out);
/* Decode a WAV and start a voice; PCM is resampled to mixer sample_rate. */
int qs_mixer_load_wav(QsMixer *m, const uint8_t *data, uint32_t len,
                      uint32_t *voice_out);
/* Decode an MP3 through the host platform decoder and start a voice; PCM is
 * resampled to mixer sample_rate. */
int qs_mixer_load_mp3(QsMixer *m, const uint8_t *data, uint32_t len,
                      uint32_t *voice_out);
int qs_mixer_stop_voice(QsMixer *m, uint32_t voice);
int qs_mixer_set_voice_gain(QsMixer *m, uint32_t voice, float gain);
int qs_mixer_set_voice_pan(QsMixer *m, uint32_t voice, float pan);
int qs_mixer_set_voice_paused(QsMixer *m, uint32_t voice, int paused);
int qs_mixer_set_voice_loop(QsMixer *m, uint32_t voice, int loop);
/* Spatial voice: position, reference distance, maximum distance and rolloff
 * factor; attenuation = ref / (ref + rolloff * (dist - ref)), 0 past max. */
int qs_mixer_set_voice_3d(QsMixer *m, uint32_t voice, float x, float y,
                          float z, float ref_dist, float max_dist,
                          float rolloff);
void qs_mixer_set_listener(QsMixer *m, float x, float y, float z);
int qs_mixer_set_master_gain(QsMixer *m, float gain);
/* Ducking target in 0..1 (1 = no ducking). Applied at render time. */
int qs_mixer_set_duck(QsMixer *m, float target);
int qs_mixer_set_paused(QsMixer *m, int paused);
int qs_mixer_set_max_voices(QsMixer *m, uint32_t max_voices);
uint32_t qs_mixer_active_voices(const QsMixer *m);
/* Render `frames` interleaved stereo float frames (adds nothing else; output
 * is overwritten). Paused mixer renders silence and advances no voice. */
void qs_mixer_render(QsMixer *m, float *out, uint32_t frames);
/* Clamp and quantize float samples to signed 16-bit (round to nearest). */
void qs_mixer_quantize_s16(const float *in, int16_t *out, uint32_t samples);

/* ---------------- Audio-driven A/V clock -------------------------- */

typedef struct QsAvClock {
    uint32_t sample_rate;
    uint32_t fps_num;
    uint32_t fps_den;
    uint64_t audio_frames;
    uint64_t video_frames_emitted;
    int paused;
} QsAvClock;

/* Video frame index due at a given audio frame count:
 * floor(audio_frames * fps_num / (sample_rate * fps_den)). */
uint64_t qs_avclock_frame_for_audio(uint64_t audio_frames,
                                    uint32_t sample_rate, uint32_t fps_num,
                                    uint32_t fps_den);
void qs_avclock_init(QsAvClock *c, uint32_t sample_rate, uint32_t fps_num,
                     uint32_t fps_den);
void qs_avclock_set_paused(QsAvClock *c, int paused);
/* Advance the clock by rendered audio frames and return the number of video
 * frames now due since the last call; advances video_frames_emitted. */
uint32_t qs_avclock_advance(QsAvClock *c, uint32_t audio_frames,
                            uint64_t *next_due_ms);
uint64_t qs_avclock_video_frame(const QsAvClock *c);

#endif
