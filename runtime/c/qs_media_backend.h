/* Quarkstar media backend helpers (C runtime, Phase 6 / U-08).
 * Original code; no game data. Portable conversion helpers for a host decode
 * backend (for example Media Foundation on Windows) and an injectable decoder
 * vtable declared in qs_media.h. The built-in Y4M path stays the default when
 * no backend is bound.
 */
#ifndef QS_MEDIA_BACKEND_H
#define QS_MEDIA_BACKEND_H

#include <stdint.h>

/* Convert a Media Foundation-style RGB32 (B,G,R,X bytes) buffer into tightly
 * packed RGBA8888. stride_bytes == 0 means width * 4. bottom_up flips rows.
 * Alpha is set to 255 because RGB32 carries no alpha channel. */
int qs_media_rgb32_to_rgba(const uint8_t *src, uint32_t src_len,
                           uint32_t width, uint32_t height,
                           uint32_t stride_bytes, int bottom_up,
                           uint8_t *dst, uint32_t dst_len);

/* Convert signed 16-bit PCM (mono or stereo) into interleaved stereo f32,
 * scaling by gain and clamping to [-1, 1]. dst_frames is the capacity in
 * stereo frames. */
int qs_media_pcm16_to_f32(const int16_t *src, uint32_t channels,
                          uint32_t frames, float *dst, uint32_t dst_frames,
                          float gain);

#endif
