/* Quarkstar software compressed-texture transcode (C runtime, Phase 6).
 * Original code; no game data. Decodes the mobile texture formats the local
 * game imports/reports (PVRTC1 4bpp, ETC1, ATC RGB/RGBA, S3TC DXT1/3/5) to
 * RGBA8888 so the GLES layer can store a decoded image without advertising an
 * unsupported extension (D-007, U-06). The PVRTC1 4bpp decoder mirrors the
 * Phase 2 reference model in runtime/pvrtc.py.
 */
#ifndef QS_TEXTURE_H
#define QS_TEXTURE_H

#include <stdint.h>

#define QS_TEX_PVRTC1_2_RGB 0x8C01u
#define QS_TEX_PVRTC1_2_RGBA 0x8C03u
#define QS_TEX_PVRTC1_4_RGB 0x8C00u
#define QS_TEX_PVRTC1_4_RGBA 0x8C02u
#define QS_TEX_ETC1_RGB8 0x8D64u
#define QS_TEX_ATC_RGB 0x8C92u
#define QS_TEX_ATC_RGBA 0x8C93u
#define QS_TEX_DXT1 0x83F0u
#define QS_TEX_DXT3 0x83F2u
#define QS_TEX_DXT5 0x83F3u

typedef struct QsTextureFormatInfo {
    uint32_t gl_format;
    const char *name;
    uint32_t block_bytes;
} QsTextureFormatInfo;

int qs_texture_format_supported(uint32_t gl_format);
uint32_t qs_texture_format_count(void);
const QsTextureFormatInfo *qs_texture_format_info(uint32_t index);
/* RGBA8888 output size for `gl_format` at width x height (0 when unsupported or
 * invalid). Validates a sane pixel cap so guest image sizes cannot overflow. */
uint32_t qs_texture_decoded_size(uint32_t gl_format, uint32_t width,
                                 uint32_t height);
/* Transcode compressed source bytes into `out` (RGBA8888, row-major, limited to
 * `out_len`). Returns QS_OK, QS_ERR_ARG, QS_ERR_RANGE (short input/output), or
 * QS_ERR_UNSUPPORTED. */
int qs_texture_transcode(uint32_t gl_format, const uint8_t *src,
                         uint32_t src_len, uint32_t width, uint32_t height,
                         uint8_t *out, uint32_t out_len);

/* Format-specific decoders (same output contract as transcode). */
int qs_texture_decode_pvrtc1_2bpp(const uint8_t *src, uint32_t src_len,
                                  uint32_t width, uint32_t height,
                                  uint8_t *out, uint32_t out_len);
int qs_texture_decode_pvrtc1_4bpp(const uint8_t *src, uint32_t src_len,
                                  uint32_t width, uint32_t height,
                                  uint8_t *out, uint32_t out_len);
int qs_texture_decode_etc1(const uint8_t *src, uint32_t src_len, uint32_t width,
                           uint32_t height, uint8_t *out, uint32_t out_len);
int qs_texture_decode_dxt(const uint8_t *src, uint32_t src_len, uint32_t width,
                          uint32_t height, int dxt_version, uint8_t *out,
                          uint32_t out_len);
/* dxt_version 0 = ATC RGB (4-colour block), 1 = ATC RGBA (alpha block first;
 * provisional alpha-palette model pending a real reachability trace, U-06). */
int qs_texture_decode_atc(const uint8_t *src, uint32_t src_len, uint32_t width,
                          uint32_t height, int has_alpha, uint8_t *out,
                          uint32_t out_len);

#endif
