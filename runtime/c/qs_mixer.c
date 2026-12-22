/* Quarkstar host audio mixer and A/V clock (C runtime, Phase 6 / D-012).
 * Original code; no game data. */
#include "qs_mixer.h"

#include "qs_loader.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static uint32_t load32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t load16_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static float clampf(float v, float lo, float hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static float read_pcm16(const uint8_t *p) {
    int16_t s = (int16_t)(uint16_t)load16_le(p);
    return (float)s / 32768.0f;
}

static float read_f32(const uint8_t *p) {
    uint32_t bits = load32_le(p);
    float f;
    memcpy(&f, &bits, sizeof f);
    if (!(f == f)) {
        return 0.0f;
    }
    return clampf(f, -1.0f, 1.0f);
}

static float read_pcm8(const uint8_t *p) {
    return ((float)p[0] - 128.0f) / 128.0f;
}

static float read_pcm24(const uint8_t *p) {
    int32_t v = (int32_t)p[0] | ((int32_t)p[1] << 8) |
                ((int32_t)(int8_t)p[2] << 16);
    return (float)v / 8388608.0f;
}

static float read_pcm32(const uint8_t *p) {
    int32_t v = (int32_t)load32_le(p);
    return (float)v / 2147483648.0f;
}

static const int ima_index_table[16] = {-1, -1, -1, -1, 2, 4, 6, 8,
                                        -1, -1, -1, -1, 2, 4, 6, 8};
static const int ima_step_table[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,
    19,    21,    23,    25,    28,    31,    34,    37,    41,    45,
    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,
    337,   371,   408,   449,   494,   544,   598,   658,   724,   796,
    876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,
    5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

static int ima_nibble(int nibble, int *pred, int *index) {
    int step = ima_step_table[*index];
    int diff = step >> 3;
    int sign = nibble & 8;
    int v;
    if (nibble & 4) {
        diff += step;
    }
    if (nibble & 2) {
        diff += step >> 1;
    }
    if (nibble & 1) {
        diff += step >> 2;
    }
    v = sign ? *pred - diff : *pred + diff;
    if (v > 32767) {
        v = 32767;
    } else if (v < -32768) {
        v = -32768;
    }
    *pred = v;
    *index += ima_index_table[nibble & 15];
    if (*index < 0) {
        *index = 0;
    } else if (*index > 88) {
        *index = 88;
    }
    return v;
}

/* Decode Microsoft IMA ADPCM (format 0x11) blocks into stereo float. */
static int decode_ima(const uint8_t *data, uint32_t data_pos,
                      uint32_t data_len, uint32_t channels,
                      uint32_t block_align, QsPcm *out) {
    uint32_t blocks, max_per_block, max_frames, frames = 0u;
    uint32_t pos = 0u;
    float *samples;
    if (block_align < 4u * channels + channels) {
        return QS_MIXER_ERR_FORMAT;
    }
    max_per_block = ((block_align - 4u * channels) * 2u) / channels + 1u;
    blocks = (data_len + block_align - 1u) / block_align;
    if (blocks == 0u || max_per_block == 0u) {
        return QS_MIXER_ERR_FORMAT;
    }
    max_frames = blocks * max_per_block;
    if (max_frames > (1u << 24)) {
        return QS_MIXER_ERR_FORMAT;
    }
    samples = (float *)calloc((size_t)max_frames * 2u, sizeof(float));
    if (samples == NULL) {
        return QS_ERR_NOMEM;
    }
    while (pos < data_len) {
        const uint8_t *blk = data + data_pos + pos;
        uint32_t avail = data_len - pos;
        uint32_t this_samples, c, s;
        int pred[2], index[2];
        if (avail > block_align) {
            avail = block_align;
        }
        if (avail < 4u * channels) {
            break;
        }
        this_samples = ((avail - 4u * channels) * 2u) / channels + 1u;
        for (c = 0u; c < channels; c++) {
            pred[c] = (int16_t)(uint16_t)load16_le(blk + 4u * c);
            index[c] = blk[4u * c + 2u];
            if (index[c] > 88) {
                index[c] = 88;
            }
        }
        for (s = 0u; s < this_samples; s++) {
            for (c = 0u; c < channels; c++) {
                int v;
                if (s == 0u) {
                    v = pred[c];
                } else {
                    uint32_t n = s - 1u;
                    uint32_t byte_off, nibble;
                    if (channels == 1u) {
                        byte_off = 4u + n / 2u;
                    } else {
                        uint32_t group = n / 8u;
                        uint32_t within = n % 8u;
                        byte_off = 8u + group * 8u + c * 4u + within / 2u;
                    }
                    if (byte_off >= avail) {
                        break;
                    }
                    nibble = (n & 1u) ? (blk[byte_off] >> 4) & 15u
                                      : blk[byte_off] & 15u;
                    v = ima_nibble((int)nibble, &pred[c], &index[c]);
                }
                if (frames < max_frames) {
                    if (channels == 1u) {
                        samples[frames * 2u] = (float)v / 32768.0f;
                        samples[frames * 2u + 1u] = (float)v / 32768.0f;
                    } else {
                        samples[frames * 2u + c] = (float)v / 32768.0f;
                    }
                }
            }
            frames++;
        }
        pos += avail;
    }
    if (frames > max_frames) {
        frames = max_frames;
    }
    if (frames == 0u) {
        free(samples);
        return QS_MIXER_ERR_FORMAT;
    }
    out->samples = samples;
    out->frames = frames;
    out->channels = 2u;
    return QS_OK;
}

int qs_wav_decode(const uint8_t *data, uint32_t len, QsPcm *out) {
    uint32_t pos, fmt_tag = 0u, channels = 0u, sample_rate = 0u;
    uint32_t bits = 0u, block_align = 0u, data_pos = 0u, data_len = 0u;
    int have_fmt = 0, have_data = 0;
    uint32_t bytes_per_sample, frames, i;
    float *samples;

    if (out == NULL) {
        return QS_ERR_ARG;
    }
    memset(out, 0, sizeof *out);
    if (data == NULL || len > QS_MIXER_MAX_WAV_BYTES) {
        return QS_ERR_ARG;
    }
    if (len < 12u) {
        return QS_MIXER_ERR_FORMAT;
    }
    if (memcmp(data, "RIFF", 4u) != 0 || memcmp(data + 8u, "WAVE", 4u) != 0) {
        return QS_MIXER_ERR_FORMAT;
    }
    pos = 12u;
    while (pos + 8u <= len) {
        uint32_t id = load32_le(data + pos);
        uint32_t csize = load32_le(data + pos + 4u);
        uint32_t body = pos + 8u;
        if (csize > len - body) {
            return QS_MIXER_ERR_FORMAT;
        }
        if (memcmp(&id, "fmt ", 4u) == 0) {
            if (csize < 16u) {
                return QS_MIXER_ERR_FORMAT;
            }
            fmt_tag = load16_le(data + body);
            channels = load16_le(data + body + 2u);
            sample_rate = load32_le(data + body + 4u);
            block_align = load16_le(data + body + 12u);
            bits = load16_le(data + body + 14u);
            have_fmt = 1;
        } else if (memcmp(&id, "data", 4u) == 0 && !have_data) {
            data_pos = body;
            data_len = csize;
            have_data = 1;
        }
        pos = body + csize + (csize & 1u);
    }
    if (!have_fmt || !have_data) {
        return QS_MIXER_ERR_FORMAT;
    }
    if (channels != 1u && channels != 2u) {
        return QS_MIXER_ERR_FORMAT;
    }
    if (sample_rate == 0u || sample_rate > 192000u) {
        return QS_MIXER_ERR_FORMAT;
    }
    if (fmt_tag == 0x11u) {
        int st;
        if (bits != 4u || data_len == 0u) {
            return QS_MIXER_ERR_FORMAT;
        }
        st = decode_ima(data, data_pos, data_len, channels, block_align, out);
        if (st == QS_OK) {
            out->sample_rate = sample_rate;
        }
        return st;
    }
    if (fmt_tag != 1u && fmt_tag != 3u) {
        return QS_MIXER_ERR_FORMAT;
    }
    if ((fmt_tag == 1u && bits != 8u && bits != 16u && bits != 24u &&
         bits != 32u) ||
        (fmt_tag == 3u && bits != 32u)) {
        return QS_MIXER_ERR_FORMAT;
    }
    bytes_per_sample = bits / 8u;
    frames = data_len / (bytes_per_sample * channels);
    if (frames == 0u) {
        return QS_MIXER_ERR_FORMAT;
    }
    samples = (float *)calloc((size_t)frames * 2u, sizeof(float));
    if (samples == NULL) {
        return QS_ERR_NOMEM;
    }
    for (i = 0u; i < frames; i++) {
        float l, r;
        const uint8_t *p = data + data_pos + i * bytes_per_sample * channels;
        if (fmt_tag == 1u && bits == 8u) {
            l = read_pcm8(p);
            r = channels == 2u ? read_pcm8(p + 1u) : l;
        } else if (fmt_tag == 1u && bits == 16u) {
            l = read_pcm16(p);
            r = channels == 2u ? read_pcm16(p + 2u) : l;
        } else if (fmt_tag == 1u && bits == 24u) {
            l = read_pcm24(p);
            r = channels == 2u ? read_pcm24(p + 3u) : l;
        } else if (fmt_tag == 1u) {
            l = read_pcm32(p);
            r = channels == 2u ? read_pcm32(p + 4u) : l;
        } else {
            l = read_f32(p);
            r = channels == 2u ? read_f32(p + 4u) : l;
        }
        samples[i * 2u] = l;
        samples[i * 2u + 1u] = r;
    }
    out->samples = samples;
    out->frames = frames;
    out->channels = 2u;
    out->sample_rate = sample_rate;
    return QS_OK;
}

int qs_pcm_resample(QsPcm *pcm, uint32_t target_rate) {
    uint32_t i, new_frames;
    double ratio;
    float *out;
    if (pcm == NULL || target_rate == 0u || pcm->channels != 2u) {
        return QS_ERR_ARG;
    }
    if (pcm->frames == 0u || pcm->samples == NULL) {
        return QS_ERR_ARG;
    }
    if (target_rate == pcm->sample_rate) {
        return QS_OK;
    }
    ratio = (double)pcm->sample_rate / (double)target_rate;
    new_frames = (uint32_t)(((uint64_t)pcm->frames * target_rate +
                             pcm->sample_rate - 1u) /
                            pcm->sample_rate);
    if (new_frames == 0u) {
        new_frames = 1u;
    }
    out = (float *)calloc((size_t)new_frames * 2u, sizeof(float));
    if (out == NULL) {
        return QS_ERR_NOMEM;
    }
    for (i = 0u; i < new_frames; i++) {
        double src = (double)i * ratio;
        uint32_t j = (uint32_t)src;
        double frac = src - (double)j;
        uint32_t j2 = j + 1u < pcm->frames ? j + 1u : pcm->frames - 1u;
        float l0, l1, r0, r1;
        if (j >= pcm->frames) {
            j = pcm->frames - 1u;
            j2 = j;
            frac = 0.0;
        }
        l0 = pcm->samples[j * 2u];
        r0 = pcm->samples[j * 2u + 1u];
        l1 = pcm->samples[j2 * 2u];
        r1 = pcm->samples[j2 * 2u + 1u];
        out[i * 2u] = (float)((double)l0 + ((double)l1 - (double)l0) * frac);
        out[i * 2u + 1u] = (float)((double)r0 + ((double)r1 - (double)r0) * frac);
    }
    free(pcm->samples);
    pcm->samples = out;
    pcm->frames = new_frames;
    pcm->sample_rate = target_rate;
    return QS_OK;
}

void qs_pcm_destroy(QsPcm *pcm) {
    if (pcm != NULL) {
        free(pcm->samples);
        memset(pcm, 0, sizeof *pcm);
    }
}

void qs_mixer_init(QsMixer *m, uint32_t sample_rate) {
    if (m == NULL) {
        return;
    }
    memset(m, 0, sizeof *m);
    m->initialized = 1;
    m->sample_rate = sample_rate == 0u ? QS_MIXER_SAMPLE_RATE : sample_rate;
    m->max_voices = QS_MIXER_MAX_VOICES;
    m->master_gain = 1.0f;
    m->duck_target = 1.0f;
    m->duck_current = 1.0f;
}

void qs_mixer_destroy(QsMixer *m) {
    uint32_t i;
    if (m == NULL) {
        return;
    }
    for (i = 0u; i < QS_MIXER_MAX_VOICES; i++) {
        free(m->voices[i].samples);
    }
    memset(m, 0, sizeof *m);
}

static void recount_active(QsMixer *m) {
    uint32_t i, n = 0u;
    for (i = 0u; i < QS_MIXER_MAX_VOICES; i++) {
        if (m->voices[i].used) {
            n++;
        }
    }
    m->active_voices = n;
}

int qs_mixer_play_pcm(QsMixer *m, const float *stereo, uint32_t frames,
                      int loop, float gain, uint32_t *voice_out) {
    uint32_t i;
    float *copy;
    if (m == NULL || !m->initialized) {
        return QS_ERR_ARG;
    }
    if (stereo == NULL || frames == 0u || frames > (1u << 24)) {
        return QS_ERR_ARG;
    }
    if (m->active_voices >= m->max_voices) {
        return QS_ERR_TOO_MANY;
    }
    copy = (float *)malloc((size_t)frames * 2u * sizeof(float));
    if (copy == NULL) {
        return QS_ERR_NOMEM;
    }
    memcpy(copy, stereo, (size_t)frames * 2u * sizeof(float));
    for (i = 0u; i < QS_MIXER_MAX_VOICES; i++) {
        QsMixerVoice *v = &m->voices[i];
        if (!v->used) {
            memset(v, 0, sizeof *v);
            v->used = 1;
            v->playing = 1;
            v->loop = loop != 0 ? 1 : 0;
            v->samples = copy;
            v->frames = frames;
            v->position = 0.0;
            v->gain = clampf(gain, 0.0f, 16.0f);
            v->pan = 0.0f;
            v->ref_dist = 1.0f;
            v->max_dist = 100.0f;
            v->rolloff = 1.0f;
            m->active_voices++;
            m->voice_starts++;
            if (voice_out != NULL) {
                *voice_out = i;
            }
            return QS_OK;
        }
    }
    free(copy);
    return QS_ERR_TOO_MANY;
}

int qs_mixer_load_wav(QsMixer *m, const uint8_t *data, uint32_t len,
                      uint32_t *voice_out) {
    QsPcm pcm;
    int st;
    if (m == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_wav_decode(data, len, &pcm);
    if (st != QS_OK) {
        return st;
    }
    if (m->sample_rate != 0u && pcm.sample_rate != m->sample_rate) {
        st = qs_pcm_resample(&pcm, m->sample_rate);
        if (st != QS_OK) {
            qs_pcm_destroy(&pcm);
            return st;
        }
    }
    st = qs_mixer_play_pcm(m, pcm.samples, pcm.frames, 0, 1.0f, voice_out);
    qs_pcm_destroy(&pcm);
    if (st == QS_OK) {
        m->wav_loads++;
    }
    return st;
}

int qs_mixer_load_mp3(QsMixer *m, const uint8_t *data, uint32_t len,
                      uint32_t *voice_out) {
    QsPcm pcm;
    int st;
    if (m == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_mp3_decode(data, len, &pcm);
    if (st != QS_OK) {
        return st;
    }
    if (m->sample_rate != 0u && pcm.sample_rate != m->sample_rate) {
        st = qs_pcm_resample(&pcm, m->sample_rate);
        if (st != QS_OK) {
            qs_pcm_destroy(&pcm);
            return st;
        }
    }
    st = qs_mixer_play_pcm(m, pcm.samples, pcm.frames, 0, 1.0f, voice_out);
    qs_pcm_destroy(&pcm);
    if (st == QS_OK) {
        m->mp3_loads++;
    }
    return st;
}

int qs_mixer_stop_voice(QsMixer *m, uint32_t voice) {
    QsMixerVoice *v;
    if (m == NULL || voice >= QS_MIXER_MAX_VOICES) {
        return QS_ERR_RANGE;
    }
    v = &m->voices[voice];
    if (!v->used) {
        return QS_OK;
    }
    free(v->samples);
    memset(v, 0, sizeof *v);
    recount_active(m);
    m->voice_stops++;
    return QS_OK;
}

static QsMixerVoice *get_voice(QsMixer *m, uint32_t voice) {
    if (m == NULL || voice >= QS_MIXER_MAX_VOICES) {
        return NULL;
    }
    if (!m->voices[voice].used) {
        return NULL;
    }
    return &m->voices[voice];
}

int qs_mixer_set_voice_gain(QsMixer *m, uint32_t voice, float gain) {
    QsMixerVoice *v = get_voice(m, voice);
    if (v == NULL) {
        return QS_ERR_RANGE;
    }
    v->gain = clampf(gain, 0.0f, 16.0f);
    return QS_OK;
}

int qs_mixer_set_voice_pan(QsMixer *m, uint32_t voice, float pan) {
    QsMixerVoice *v = get_voice(m, voice);
    if (v == NULL) {
        return QS_ERR_RANGE;
    }
    v->pan = clampf(pan, -1.0f, 1.0f);
    return QS_OK;
}

int qs_mixer_set_voice_paused(QsMixer *m, uint32_t voice, int paused) {
    QsMixerVoice *v = get_voice(m, voice);
    if (v == NULL) {
        return QS_ERR_RANGE;
    }
    v->paused = paused != 0 ? 1 : 0;
    return QS_OK;
}

int qs_mixer_set_voice_loop(QsMixer *m, uint32_t voice, int loop) {
    QsMixerVoice *v = get_voice(m, voice);
    if (v == NULL) {
        return QS_ERR_RANGE;
    }
    v->loop = loop != 0 ? 1 : 0;
    return QS_OK;
}

int qs_mixer_set_voice_3d(QsMixer *m, uint32_t voice, float x, float y,
                          float z, float ref_dist, float max_dist,
                          float rolloff) {
    QsMixerVoice *v = get_voice(m, voice);
    if (v == NULL) {
        return QS_ERR_RANGE;
    }
    if (ref_dist <= 0.0f || max_dist < ref_dist || rolloff < 0.0f) {
        return QS_ERR_RANGE;
    }
    v->spatial = 1;
    v->pos[0] = x;
    v->pos[1] = y;
    v->pos[2] = z;
    v->ref_dist = ref_dist;
    v->max_dist = max_dist;
    v->rolloff = rolloff;
    return QS_OK;
}

void qs_mixer_set_listener(QsMixer *m, float x, float y, float z) {
    if (m != NULL) {
        m->listener[0] = x;
        m->listener[1] = y;
        m->listener[2] = z;
    }
}

int qs_mixer_set_master_gain(QsMixer *m, float gain) {
    if (m == NULL) {
        return QS_ERR_ARG;
    }
    m->master_gain = clampf(gain, 0.0f, 4.0f);
    return QS_OK;
}

int qs_mixer_set_duck(QsMixer *m, float target) {
    if (m == NULL || target < 0.0f || target > 1.0f) {
        return QS_ERR_RANGE;
    }
    m->duck_target = target;
    return QS_OK;
}

int qs_mixer_set_paused(QsMixer *m, int paused) {
    if (m == NULL) {
        return QS_ERR_ARG;
    }
    m->paused = paused != 0 ? 1 : 0;
    return QS_OK;
}

int qs_mixer_set_max_voices(QsMixer *m, uint32_t max_voices) {
    if (m == NULL || max_voices == 0u || max_voices > QS_MIXER_MAX_VOICES) {
        return QS_ERR_RANGE;
    }
    m->max_voices = max_voices;
    return QS_OK;
}

uint32_t qs_mixer_active_voices(const QsMixer *m) {
    return m == NULL ? 0u : m->active_voices;
}

void qs_mixer_render(QsMixer *m, float *out, uint32_t frames) {
    uint32_t f, i;
    float master;
    int any_finished = 0;
    if (out == NULL) {
        return;
    }
    if (m == NULL || frames == 0u) {
        if (frames > 0u) {
            memset(out, 0, (size_t)frames * 2u * sizeof(float));
        }
        return;
    }
    if (m->paused) {
        memset(out, 0, (size_t)frames * 2u * sizeof(float));
        return;
    }
    m->duck_current = m->duck_target;
    memset(out, 0, (size_t)frames * 2u * sizeof(float));
    master = m->master_gain * m->duck_current;
    for (f = 0u; f < frames; f++) {
        float l = 0.0f, r = 0.0f;
        for (i = 0u; i < QS_MIXER_MAX_VOICES; i++) {
            QsMixerVoice *v = &m->voices[i];
            float gl, gr, s0, s1, att = 1.0f;
            uint32_t idx;
            if (!v->used || !v->playing || v->paused) {
                continue;
            }
            if (v->position >= (double)v->frames) {
                if (!v->loop) {
                    free(v->samples);
                    memset(v, 0, sizeof *v);
                    m->voice_finishes++;
                    any_finished = 1;
                    continue;
                }
                v->position = fmod(v->position, (double)v->frames);
            }
            idx = (uint32_t)v->position;
            s0 = v->samples[idx * 2u];
            s1 = v->samples[idx * 2u + 1u];
            gl = v->pan <= 0.0f ? 1.0f : 1.0f - v->pan;
            gr = v->pan >= 0.0f ? 1.0f : 1.0f + v->pan;
            if (v->spatial) {
                float dx = v->pos[0] - m->listener[0];
                float dy = v->pos[1] - m->listener[1];
                float dz = v->pos[2] - m->listener[2];
                float dist = sqrtf(dx * dx + dy * dy + dz * dz);
                if (dist >= v->max_dist) {
                    att = 0.0f;
                } else if (dist > v->ref_dist) {
                    att = v->ref_dist /
                          (v->ref_dist + v->rolloff * (dist - v->ref_dist));
                }
                if (att < 0.0f) {
                    att = 0.0f;
                }
                if (v->max_dist > 0.0f) {
                    float p = clampf(dx / v->max_dist, -1.0f, 1.0f);
                    gl *= p <= 0.0f ? 1.0f : 1.0f - p;
                    gr *= p >= 0.0f ? 1.0f : 1.0f + p;
                }
            }
            l += (s0 * gl) * v->gain * att;
            r += (s1 * gr) * v->gain * att;
            v->position += 1.0;
            if (v->position >= (double)v->frames) {
                if (v->loop) {
                    v->position = fmod(v->position, (double)v->frames);
                } else {
                    free(v->samples);
                    memset(v, 0, sizeof *v);
                    m->voice_finishes++;
                    any_finished = 1;
                }
            }
        }
        l *= master;
        r *= master;
        out[f * 2u] = l;
        out[f * 2u + 1u] = r;
        {
            float al = fabsf(l), ar = fabsf(r);
            if (al > m->peak) {
                m->peak = al;
            }
            if (ar > m->peak) {
                m->peak = ar;
            }
        }
    }
    if (any_finished) {
        recount_active(m);
    }
    m->mixed_frames += frames;
}

void qs_mixer_quantize_s16(const float *in, int16_t *out, uint32_t samples) {
    uint32_t i;
    for (i = 0u; i < samples; i++) {
        float v = in[i];
        float scaled;
        long q;
        if (!(v == v)) {
            v = 0.0f;
        }
        v = clampf(v, -1.0f, 1.0f);
        if (v <= -1.0f) {
            q = -32768L;
        } else if (v >= 1.0f) {
            q = 32767L;
        } else {
            scaled = v * 32767.0f;
            q = (long)(scaled >= 0.0f ? scaled + 0.5f : scaled - 0.5f);
        }
        out[i] = (int16_t)q;
    }
}

/* ---------------- Audio-driven A/V clock -------------------------- */

uint64_t qs_avclock_frame_for_audio(uint64_t audio_frames,
                                    uint32_t sample_rate, uint32_t fps_num,
                                    uint32_t fps_den) {
    uint64_t den;
    if (sample_rate == 0u || fps_den == 0u) {
        return 0u;
    }
    den = (uint64_t)sample_rate * (uint64_t)fps_den;
    if (den == 0u) {
        return 0u;
    }
    /* Use 128-bit-free split to avoid audio_frames * fps_num overflow: with
     * realistic frame counts (< 2^40) and fps_num < 2^20 the product fits in
     * 64 bits; guard with a conservative check. */
    if (fps_num != 0u && audio_frames > UINT64_MAX / (uint64_t)fps_num) {
        uint64_t q = audio_frames / den;
        uint64_t r = audio_frames % den;
        return q * (uint64_t)fps_num + (r * (uint64_t)fps_num) / den;
    }
    return (audio_frames * (uint64_t)fps_num) / den;
}

void qs_avclock_init(QsAvClock *c, uint32_t sample_rate, uint32_t fps_num,
                     uint32_t fps_den) {
    if (c == NULL) {
        return;
    }
    memset(c, 0, sizeof *c);
    c->sample_rate = sample_rate == 0u ? QS_MIXER_SAMPLE_RATE : sample_rate;
    c->fps_num = fps_num == 0u ? 30u : fps_num;
    c->fps_den = fps_den == 0u ? 1u : fps_den;
}

void qs_avclock_set_paused(QsAvClock *c, int paused) {
    if (c != NULL) {
        c->paused = paused != 0 ? 1 : 0;
    }
}

uint64_t qs_avclock_video_frame(const QsAvClock *c) {
    if (c == NULL) {
        return 0u;
    }
    return qs_avclock_frame_for_audio(c->audio_frames, c->sample_rate,
                                      c->fps_num, c->fps_den);
}

uint32_t qs_avclock_advance(QsAvClock *c, uint32_t audio_frames,
                            uint64_t *next_due_ms) {
    uint64_t due_frame, due_count;
    if (c == NULL || c->paused) {
        return 0u;
    }
    c->audio_frames += audio_frames;
    due_frame = qs_avclock_video_frame(c);
    if (due_frame <= c->video_frames_emitted) {
        if (next_due_ms != NULL) {
            *next_due_ms =
                ((c->video_frames_emitted + 1u) * 1000u * c->fps_den +
                 c->fps_num - 1u) /
                c->fps_num;
        }
        return 0u;
    }
    due_count = due_frame - c->video_frames_emitted;
    c->video_frames_emitted = due_frame;
    if (next_due_ms != NULL) {
        *next_due_ms = (due_frame * 1000u * c->fps_den + c->fps_num - 1u) /
                       c->fps_num;
    }
    if (due_count > 0xFFFFFFFFu) {
        due_count = 0xFFFFFFFFu;
    }
    return (uint32_t)due_count;
}
