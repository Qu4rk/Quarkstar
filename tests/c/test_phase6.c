/* Synthetic tests for the Phase 6 host-side C runtime modules and the GLES /
 * audio hooks: software texture transcode (PVRTC1/ETC1/ATC/DXT), GLSL ES
 * preflight + shader/program diagnostics, save manager, A1-A12 adaptation
 * policy, input mapping, audio mixer + A/V clock, and media playback state.
 * No game data: synthetic buffers, names and paths only. */
#include "qs_adapt.h"
#include "qs_angle.h"
#include "qs_audio.h"
#include "qs_audio_device.h"
#include "qs_glsl.h"
#include "qs_gles.h"
#include "qs_hooks.h"
#include "qs_input.h"
#include "qs_media.h"
#include "qs_media_backend.h"
#include "qs_mixer.h"
#include "qs_save.h"
#include "qs_shader.h"
#include "qs_texture.h"
#include "qs_texture_cache.h"
#include "qs_vfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#include <process.h>
#define q6_mkdir(p) _mkdir(p)
#define q6_rmdir(p) _rmdir(p)
#define q6_getpid() _getpid()
#define q6_setenv(n, v) _putenv_s((n), (v))
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#define q6_mkdir(p) mkdir((p), 0700)
#define q6_rmdir(p) rmdir(p)
#define q6_getpid() getpid()
#define q6_setenv(n, v) setenv((n), (v), 1)
#endif

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define TEST_SP 0x2F000u

static int from_hex(const char *hex, uint8_t *out, uint32_t cap) {
    size_t n = strlen(hex);
    uint32_t i;
    if ((n % 2u) != 0u || n / 2u > cap) {
        return -1;
    }
    for (i = 0u; i < (uint32_t)(n / 2u); i++) {
        unsigned v = 0u;
        if (sscanf(hex + 2u * i, "%2x", &v) != 1) {
            return -1;
        }
        out[i] = (uint8_t)v;
    }
    return (int)(n / 2u);
}

static int approx(float a, float b, float eps) {
    float d = a - b;
    if (d < 0.0f) {
        d = -d;
    }
    return d <= eps;
}

/* ------------------------------------------------------------------ */
/* Textures                                                            */
/* ------------------------------------------------------------------ */

static void test_textures(void) {
    static const char pvrtc8_in[] =
        "e4e4e4e400fce0831b1b1b1b0e70e0ff00000000a2455f7a"
        "aaaaaaaaffff0080";
    static const char pvrtc8_expect[] =
        "946b88dd826c5ef07f9f2ffb75ca1ffc946b88dd9ea08cd0a9d690c39ea08cd0"
        "9e604cd08b6b3ded6f9f17fd50cf2ffb9e604cd08e9152bb7dc158a58e9152bb"
        "a95610c3946a1cea5f9f00ff2bd43ffaa95610c37d8118a552ad21887d8118a5"
        "9e604cd08b6b3ded6f9f17fd50cf2ffb9e604cd08e9152bb7dc158a58e9152bb"
        "6b943ffa7c9244f47f5f4ff98a3584e97f7f63007f7f75007f7f87007f7f7500"
        "758a1ffc869051f76f5f77f6653ac1ee7f7f71007f7f7a007f7f83007f7f7a00"
        "7f7f00ff8f8f5ffa5f5f9ff43f3ffff27f7f7f007f7f7f007f7f7f007f7f7f00"
        "758a1ffc869051f76f5f77f6653ac1ee7f7f71007f7f7a007f7f83007f7f7a00";
    static const char pvrtc4_in[] = "e4e4e4e400fce083";
    static const char pvrtc4_expect[] =
        "ff0000ff9f5f00ff5f9f00ff00ff00ffff0000ff9f5f00ff5f9f00ff00ff00ffff"
        "0000ff9f5f00ff5f9f00ff00ff00ffff0000ff9f5f00ff5f9f00ff00ff00ff";
    uint8_t src[64], out[1024], expect[1024], zero4[32];
    int n;

    CHECK(qs_texture_format_count() == 10u);
    CHECK(qs_texture_format_supported(QS_TEX_PVRTC1_2_RGB) == 1);
    CHECK(qs_texture_format_supported(QS_TEX_PVRTC1_2_RGBA) == 1);
    CHECK(qs_texture_format_supported(QS_TEX_PVRTC1_4_RGB) == 1);
    CHECK(qs_texture_format_supported(QS_TEX_ETC1_RGB8) == 1);
    CHECK(qs_texture_format_supported(QS_TEX_ATC_RGBA) == 1);
    CHECK(qs_texture_format_supported(QS_TEX_DXT5) == 1);
    CHECK(qs_texture_format_supported(0x1908u) == 0);
    CHECK(qs_texture_decoded_size(QS_TEX_PVRTC1_2_RGBA, 16u, 8u) == 512u);
    CHECK(qs_texture_decoded_size(QS_TEX_PVRTC1_2_RGB, 512u, 512u) == 1048576u);
    CHECK(qs_texture_decoded_size(QS_TEX_PVRTC1_4_RGB, 8u, 8u) == 256u);
    CHECK(qs_texture_decoded_size(QS_TEX_PVRTC1_4_RGB, 4u, 4u) == 64u);
    CHECK(qs_texture_decoded_size(0x1908u, 8u, 8u) == 0u);
    CHECK(qs_texture_decoded_size(QS_TEX_PVRTC1_4_RGB, 0u, 8u) == 0u);

    /* PVRTC1 4bpp: 8x8 and 4x4 reference vectors. */
    n = from_hex(pvrtc8_in, src, sizeof src);
    CHECK(n == 32);
    n = from_hex(pvrtc8_expect, expect, sizeof expect);
    CHECK(n == 256);
    CHECK(qs_texture_transcode(QS_TEX_PVRTC1_4_RGB, src, 32u, 8u, 8u, out,
                               sizeof out) == QS_OK);
    CHECK(memcmp(out, expect, 256u) == 0);
    n = from_hex(pvrtc4_in, src, sizeof src);
    CHECK(n == 8);
    n = from_hex(pvrtc4_expect, expect, sizeof expect);
    CHECK(n == 64);
    CHECK(qs_texture_transcode(QS_TEX_PVRTC1_4_RGBA, src, 8u, 4u, 4u, out,
                               sizeof out) == QS_OK);
    CHECK(memcmp(out, expect, 64u) == 0);
    /* PVRTC1 2bpp: format ids 0x8C01 (RGB) and 0x8C03 (RGBA). */
    {
        static const char f2_in[] =
            "f013adf7950dfb71a9a7a32ac7e60476aaa19eaa73e9ad62c3bc34f71fe88c3c";
        static const char f2_expect[] =
            "d66b86bfa38083bad68a619f9d9065ae397f7fee65877bce498795d8938289be"
            "588eabc37c83adbd9179b7c0af5ec1d29a72d3bf8881c7b69179b7c08b7ca9c0"
            "88929cb733b5b4d783a186a7d99651577fb0719697a3708c83a186a7d87e6e86"
            "88929cb79c819fbc8c83b1c8d64fa7e6a268c2e27c86c1c9798db7c67693adc1"
            "919d95a22ed4bdd014ebc6e577c48a845dd991945ed0989d5fc79fa65fbda5b0"
            "60b3abb961aab2c21cc1d6d47a8db6d79279b4eb6397bfd562a0b8cc61aab2c2"
            "88929cb733b5b4d758ac99c397a3708c68b47cac29bba6e643b2a3d133b5b4d7"
            "4caab4c97693adc1798db7c67c86c1c9a268c2e27c86c1c96797bec47693adc1"
            "d66b86bfa38083ba7d8881c2788a73c3738e66c4788a73c37d8881c2608899ca"
            "588eabc3a96fa2c6d64caadf7b8cc9acd62dceff7b8cc9ac6895c0ae8b7ca9c0"
            "836997bb6d5e8bc47f6175d1a47c59cf90774bd6856861d68d6772d0936683ca"
            "a66694cad44fa5e6c34cb8da9789c38dbc55dcbf9789c38db15db7c5a066a6bf"
            "984688aaae527addd08865ff9f574fee630042ee7b2252e19c4865dfb65a7be5"
            "d25a98ffbc4da5ccc743bfd2c561c699ce8cce66c07abc77d42dccffab549ca5"
            "836997bb936683ca8d6772d0856861d67f6950dc856861d6a9756cd0d37578d6"
            "a66694ca8274a7a8b15db7c5bd4dcbcea884d48f9789c38dba54b8cf8274a7a8";
        n = from_hex(f2_in, src, sizeof src);
        CHECK(n == 32);
        n = from_hex(f2_expect, expect, sizeof expect);
        CHECK(n == 512);
        memset(out, 0xAA, sizeof out);
        CHECK(qs_texture_transcode(QS_TEX_PVRTC1_2_RGBA, src, 32u, 16u, 8u,
                                   out, sizeof out) == QS_OK);
        CHECK(memcmp(out, expect, 512u) == 0);
        memset(out, 0xAA, sizeof out);
        CHECK(qs_texture_transcode(QS_TEX_PVRTC1_2_RGB, src, 32u, 16u, 8u,
                                   out, sizeof out) == QS_OK);
        CHECK(memcmp(out, expect, 512u) == 0);
        /* Short input, short output, non-power-of-two word grid, NULL src. */
        CHECK(qs_texture_transcode(QS_TEX_PVRTC1_2_RGBA, src, 16u, 16u, 8u,
                                   out, sizeof out) == QS_ERR_RANGE);
        CHECK(qs_texture_transcode(QS_TEX_PVRTC1_2_RGBA, src, 32u, 16u, 8u,
                                   out, 511u) == QS_ERR_RANGE);
        CHECK(qs_texture_transcode(QS_TEX_PVRTC1_2_RGBA, src, 32u, 24u, 8u,
                                   out, sizeof out) == QS_ERR_ARG);
        CHECK(qs_texture_transcode(QS_TEX_PVRTC1_2_RGBA, NULL, 32u, 16u, 8u,
                                   out, sizeof out) == QS_ERR_ARG);
    }
    /* PVRTC1 2bpp reflected Morton word order: 16x8 image = 2x2 words.
     * Storage order is (X,Y) = (0,0), (0,1), (1,0), (1,1); words 0..3
     * carry pure red, green, blue, white opaque Color A and M=0 all-A
     * modulation. The sample centers (4,2), (4,6), (12,2), (12,6) must
     * equal the four word colors in Morton order. */
    {
        static const uint64_t words[4] = {
            0xFC00FC0000000000ull, /* (0,0) red */
            0x83E083E000000000ull, /* (0,1) green */
            0x801F801E00000000ull, /* (1,0) blue (A 4-bit, B 5-bit) */
            0xFFFFFFFE00000000ull  /* (1,1) white */
        };
        uint32_t wi;
        for (wi = 0u; wi < 4u; wi++) {
            uint64_t wv = words[wi];
            uint32_t bi;
            for (bi = 0u; bi < 8u; bi++) {
                src[wi * 8u + bi] = (uint8_t)((wv >> (8u * bi)) & 0xFFu);
            }
        }
        memset(out, 0, sizeof out);
        CHECK(qs_texture_transcode(QS_TEX_PVRTC1_2_RGBA, src, 32u, 16u, 8u,
                                   out, sizeof out) == QS_OK);
        /* offsets: (y*16 + x)*4 */
        CHECK(out[(2u * 16u + 4u) * 4u] == 255u &&
              out[(2u * 16u + 4u) * 4u + 1u] == 0u &&
              out[(2u * 16u + 4u) * 4u + 2u] == 0u &&
              out[(2u * 16u + 4u) * 4u + 3u] == 255u);
        CHECK(out[(2u * 16u + 12u) * 4u] == 0u &&
              out[(2u * 16u + 12u) * 4u + 1u] == 0u &&
              out[(2u * 16u + 12u) * 4u + 2u] == 255u &&
              out[(2u * 16u + 12u) * 4u + 3u] == 255u);
        CHECK(out[(6u * 16u + 4u) * 4u] == 0u &&
              out[(6u * 16u + 4u) * 4u + 1u] == 255u &&
              out[(6u * 16u + 4u) * 4u + 2u] == 0u &&
              out[(6u * 16u + 4u) * 4u + 3u] == 255u);
        CHECK(out[(6u * 16u + 12u) * 4u] == 255u &&
              out[(6u * 16u + 12u) * 4u + 1u] == 255u &&
              out[(6u * 16u + 12u) * 4u + 2u] == 255u &&
              out[(6u * 16u + 12u) * 4u + 3u] == 255u);
    }
    /* Argument and range errors. */
    CHECK(qs_texture_transcode(QS_TEX_PVRTC1_4_RGB, NULL, 8u, 4u, 4u, out,
                               sizeof out) == QS_ERR_ARG);
    CHECK(qs_texture_transcode(QS_TEX_PVRTC1_4_RGB, src, 4u, 4u, 4u, out,
                               sizeof out) == QS_ERR_RANGE);
    CHECK(qs_texture_transcode(QS_TEX_PVRTC1_4_RGB, src, 8u, 4u, 4u, out,
                               16u) == QS_ERR_RANGE);
    CHECK(qs_texture_transcode(0x1908u, src, 8u, 4u, 4u, out, sizeof out) ==
          QS_ERR_UNSUPPORTED);

    /* ETC1: all-zero block -> individual table modifier +2 on black. */
    memset(zero4, 0, sizeof zero4);
    memset(out, 0xAA, sizeof out);
    CHECK(qs_texture_transcode(QS_TEX_ETC1_RGB8, zero4, 8u, 4u, 4u, out,
                               sizeof out) == QS_OK);
    {
        uint32_t i;
        int all = 1;
        for (i = 0u; i < 16u; i++) {
            if (out[i * 4u] != 2u || out[i * 4u + 1u] != 2u ||
                out[i * 4u + 2u] != 2u || out[i * 4u + 3u] != 255u) {
                all = 0;
            }
        }
        CHECK(all);
    }

    /* DXT1/3/5: all-zero 4x4 block -> black RGB, alpha 255 / 0 / 0. */
    memset(out, 0xAA, sizeof out);
    CHECK(qs_texture_transcode(QS_TEX_DXT1, zero4, 8u, 4u, 4u, out,
                               sizeof out) == QS_OK);
    CHECK(out[0] == 0u && out[1] == 0u && out[2] == 0u && out[3] == 255u);
    memset(out, 0xAA, sizeof out);
    CHECK(qs_texture_transcode(QS_TEX_DXT3, zero4, 16u, 4u, 4u, out,
                               sizeof out) == QS_OK);
    CHECK(out[0] == 0u && out[3] == 0u);
    memset(out, 0xAA, sizeof out);
    CHECK(qs_texture_transcode(QS_TEX_DXT5, zero4, 16u, 4u, 4u, out,
                               sizeof out) == QS_OK);
    CHECK(out[0] == 0u && out[3] == 0u);
    /* ATC RGB uses the same 4-colour block as DXT1. */
    memset(out, 0xAA, sizeof out);
    CHECK(qs_texture_transcode(QS_TEX_ATC_RGB, zero4, 8u, 4u, 4u, out,
                               sizeof out) == QS_OK);
    CHECK(out[0] == 0u && out[3] == 255u);
    /* ATC RGBA alpha block first (provisional model, zero alpha block). */
    memset(out, 0xAA, sizeof out);
    CHECK(qs_texture_transcode(QS_TEX_ATC_RGBA, zero4, 16u, 4u, 4u, out,
                               sizeof out) == QS_OK);
    CHECK(out[0] == 0u && out[3] == 0u);
    CHECK(qs_texture_format_info(0u) != NULL &&
          qs_texture_format_info(0u)->name != NULL);
    CHECK(qs_texture_format_info(10u) == NULL);
}

/* ------------------------------------------------------------------ */
/* Shaders                                                             */
/* ------------------------------------------------------------------ */

static void test_shaders(void) {
    static const char vs[] =
        "attribute vec4 a_position;\nvoid main(){ gl_Position = a_position; }\n";
    static const char fs[] =
        "precision mediump float;\nvoid main(){ gl_FragColor = vec4(1.0); }\n";
    QsShaderResult vres, fres, bad;
    char log[16];
    uint32_t log_len = 99u;

    CHECK(qs_shader_preflight(QS_SHADER_VERTEX, (const uint8_t *)vs,
                              (uint32_t)strlen(vs), &vres) == 1);
    CHECK(vres.ok == 1 && vres.log_len == 0u && vres.log[0] == '\0');
    CHECK(qs_shader_preflight(QS_SHADER_FRAGMENT, (const uint8_t *)fs,
                              (uint32_t)strlen(fs), &fres) == 1);
    CHECK(fres.ok == 1);
    CHECK(qs_shader_preflight(QS_SHADER_VERTEX, (const uint8_t *)"", 0u,
                              &bad) == 0);
    CHECK(bad.ok == 0 && bad.log_len > 0u);
    CHECK(qs_shader_preflight(QS_SHADER_VERTEX,
                              (const uint8_t *)"attribute vec4 a;", 17u,
                              &bad) == 0);
    CHECK(bad.ok == 0);
    CHECK(qs_shader_preflight(QS_SHADER_VERTEX,
                              (const uint8_t *)"void main(){ if(1){ }", 20u,
                              &bad) == 0);
    CHECK(bad.ok == 0);
    CHECK(qs_shader_preflight(QS_SHADER_FRAGMENT,
                              (const uint8_t *)"void main(){ /* never", 20u,
                              &bad) == 0);
    CHECK(bad.ok == 0);
    CHECK(qs_shader_preflight(QS_SHADER_FRAGMENT,
                              (const uint8_t *)"#if 1\nvoid main(){}\n", 20u,
                              &bad) == 0);
    CHECK(bad.ok == 0);
    CHECK(qs_shader_preflight(0x1234u, (const uint8_t *)vs,
                              (uint32_t)strlen(vs), &bad) == 0);
    CHECK(bad.ok == 0);

    /* Link preflight. */
    CHECK(qs_shader_link_check(NULL, NULL, 0u, log, sizeof log, &log_len) == 0);
    CHECK(log_len > 0u && strlen(log) == log_len);
    {
        QsShaderResult ok[2];
        uint32_t types[2];
        ok[0] = vres;
        ok[1] = fres;
        types[0] = QS_SHADER_VERTEX;
        types[1] = QS_SHADER_FRAGMENT;
        log_len = 99u;
        CHECK(qs_shader_link_check(ok, types, 2u, log, sizeof log,
                                   &log_len) == 1);
        CHECK(log_len == 0u && log[0] == '\0');
        log_len = 99u;
        CHECK(qs_shader_link_check(ok, types, 1u, log, sizeof log,
                                   &log_len) == 0);
        CHECK(log_len > 0u);
        ok[1].ok = 0;
        memcpy(ok[1].log, "preflight: synthetic failure", 28u);
        ok[1].log_len = 28u;
        CHECK(qs_shader_link_check(ok, types, 2u, log, sizeof log,
                                   &log_len) == 0);
        CHECK(log_len > 0u);
        /* Small buffer truncates the message but reports the full length. */
        CHECK(qs_shader_link_check(ok, types, 2u, log, sizeof log,
                                   &log_len) == 0);
        CHECK(strlen(log) <= sizeof log - 1u);
    }

    /* Synthetic shader corpus: valid pairs pass preflight and link; each
     * malformed source is rejected by preflight and/or the GLSL linker. */
    {
        static const char *valid_vs[4] = {
            "attribute vec4 a_position;\nvoid main(){ gl_Position = a_position; }\n",
            "attribute vec4 a_position;\nuniform vec4 u_color;\nvarying vec4 v_color;\nvoid main(){ v_color = u_color; gl_Position = a_position; }\n",
            "void main(){ gl_Position = vec4(0.0, 0.0, 0.0, 1.0); }\n",
            "vec4 scale4(vec4 c, float s){ return c * s; }\nvoid main(){ gl_Position = scale4(vec4(0.0, 0.0, 0.0, 1.0), 1.0); }\n"
        };
        static const char *valid_fs[4] = {
            "precision mediump float;\nvoid main(){ gl_FragColor = vec4(1.0); }\n",
            "precision mediump float;\nvarying vec4 v_color;\nvoid main(){ gl_FragColor = v_color; }\n",
            "precision mediump float;\nvoid main(){ gl_FragColor = vec4(1.0, 0.5, 0.25, 1.0); }\n",
            "precision mediump float;\nvoid main(){ float x = 0.5; if (x > 0.0) { gl_FragColor = vec4(x); } else { gl_FragColor = vec4(0.0); } }\n"
        };
        static const char *bad_src[4] = {
            "",
            "attribute vec4 a_position;",
            "void main(){",
            "void main(){ gl_Position = vec4(1.0; }"
        };
        uint32_t i;
        for (i = 0u; i < 4u; i++) {
            QsShaderResult vr, fr;
            QsGlslProgram *gp;
            char glog[QS_GLSL_LOG_MAX];
            uint32_t glog_len = 0u;
            memset(glog, 0, sizeof glog);
            CHECK(qs_shader_preflight(QS_SHADER_VERTEX,
                                      (const uint8_t *)valid_vs[i],
                                      (uint32_t)strlen(valid_vs[i]),
                                      &vr) == 1);
            CHECK(qs_shader_preflight(QS_SHADER_FRAGMENT,
                                      (const uint8_t *)valid_fs[i],
                                      (uint32_t)strlen(valid_fs[i]),
                                      &fr) == 1);
            gp = qs_glsl_link(valid_vs[i], (uint32_t)strlen(valid_vs[i]),
                              valid_fs[i], (uint32_t)strlen(valid_fs[i]),
                              glog, sizeof glog, &glog_len);
            CHECK(gp != NULL);
            if (gp != NULL) {
                qs_glsl_destroy(gp);
            }
        }
        for (i = 0u; i < 4u; i++) {
            QsShaderResult r;
            QsGlslProgram *gp;
            char glog[QS_GLSL_LOG_MAX];
            uint32_t glog_len = 0u;
            int pre = qs_shader_preflight(
                QS_SHADER_VERTEX, (const uint8_t *)bad_src[i],
                (uint32_t)strlen(bad_src[i]), &r);
            gp = qs_glsl_link(bad_src[i], (uint32_t)strlen(bad_src[i]),
                              valid_fs[0], (uint32_t)strlen(valid_fs[0]),
                              glog, sizeof glog, &glog_len);
            CHECK(pre == 0 || gp == NULL);
            if (gp != NULL) {
                qs_glsl_destroy(gp);
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Save manager                                                        */
/* ------------------------------------------------------------------ */

static void test_saves(void) {
    QsSaveManager sm;
    char parent[256], root[300];
    uint8_t *out = NULL;
    uint32_t len = 0u, count = 0u, slots[8];
    int exists = 0;
    static const uint8_t p1[] = {1, 2, 3, 4, 5};
    static const uint8_t p1b[] = {9, 9, 9};
    static const uint8_t p2[] = {7, 7};
    FILE *fp;
    char path[QS_SAVE_PATH_MAX];
    uint32_t i, j;

    snprintf(parent, sizeof parent, "/tmp/qs_phase6_save_%d", (int)q6_getpid());
    (void)q6_mkdir(parent);
    snprintf(root, sizeof root, "%s/saves", parent);
    CHECK(qs_save_init(&sm, root, 3u) == QS_OK);
    CHECK(sm.initialized == 1);
    CHECK(qs_save_slot_path(&sm, 0u, 0u, path, sizeof path) == QS_OK);
    CHECK(strstr(path, "slot_0.sav") != NULL);
    CHECK(qs_save_slot_path(&sm, QS_SAVE_MAX_SLOTS, 0u, path,
                            sizeof path) == QS_ERR_ARG);
    CHECK(qs_save_slot_path(&sm, 0u, 0u, path, 4u) == QS_ERR_RANGE);

    CHECK(qs_save_write(&sm, 1u, p1, sizeof p1) == QS_OK);
    CHECK(qs_save_write(&sm, 2u, p2, sizeof p2) == QS_OK);
    CHECK(sm.writes == 2u);
    CHECK(qs_save_slot_exists(&sm, 1u, &exists) == QS_OK && exists == 1);
    CHECK(qs_save_slot_exists(&sm, 3u, &exists) == QS_OK && exists == 0);
    CHECK(qs_save_read(&sm, 1u, &out, &len) == QS_OK);
    CHECK(out != NULL && len == sizeof p1 && memcmp(out, p1, len) == 0);
    free(out);
    out = NULL;
    CHECK(qs_save_list(&sm, slots, 8u, &count) == QS_OK && count == 2u);
    CHECK(slots[0] == 1u && slots[1] == 2u);

    /* Overwrite rotates the previous primary into backup 1. */
    CHECK(qs_save_write(&sm, 1u, p1b, sizeof p1b) == QS_OK);
    CHECK(qs_save_slot_path(&sm, 1u, 1u, path, sizeof path) == QS_OK);
    fp = fopen(path, "rb");
    CHECK(fp != NULL);
    if (fp != NULL) {
        fclose(fp);
    }
    CHECK(qs_save_restore_backup(&sm, 1u, 1u) == QS_OK);
    CHECK(sm.restores >= 1u);
    CHECK(qs_save_read(&sm, 1u, &out, &len) == QS_OK);
    CHECK(out != NULL && len == sizeof p1 && memcmp(out, p1, len) == 0);
    free(out);
    out = NULL;
    CHECK(qs_save_restore_backup(&sm, 1u, 9u) != QS_OK);

    /* Corrupt the primary; read recovers the newest valid backup. */
    CHECK(qs_save_write(&sm, 2u, p1, sizeof p1) == QS_OK);
    CHECK(qs_save_slot_path(&sm, 2u, 0u, path, sizeof path) == QS_OK);
    fp = fopen(path, "wb");
    CHECK(fp != NULL);
    if (fp != NULL) {
        fputs("BAD!", fp);
        fclose(fp);
    }
    CHECK(qs_save_read(&sm, 2u, &out, &len) == QS_OK);
    CHECK(out != NULL && len == sizeof p2 && memcmp(out, p2, len) == 0);
    free(out);
    out = NULL;
    CHECK(sm.corrupt_primary >= 1u);

    /* Export / import. */
    CHECK(qs_save_export(&sm, 1u, &out, &len) == QS_OK);
    CHECK(out != NULL && len == sizeof p1 && memcmp(out, p1, len) == 0);
    CHECK(qs_save_import(&sm, 5u, out, len) == QS_OK);
    free(out);
    out = NULL;
    CHECK(qs_save_read(&sm, 5u, &out, &len) == QS_OK);
    CHECK(out != NULL && len == sizeof p1 && memcmp(out, p1, len) == 0);
    free(out);
    out = NULL;

    /* Delete removes primary and backups. */
    CHECK(qs_save_delete(&sm, 1u) == QS_OK);
    CHECK(qs_save_slot_exists(&sm, 1u, &exists) == QS_OK && exists == 0);
    CHECK(qs_save_slot_path(&sm, 1u, 1u, path, sizeof path) == QS_OK);
    fp = fopen(path, "rb");
    CHECK(fp == NULL);
    if (fp != NULL) {
        fclose(fp);
    }
    CHECK(qs_save_read(&sm, 9u, &out, &len) != QS_OK);

    /* Reset clears every slot. */
    CHECK(qs_save_reset(&sm) == QS_OK);
    CHECK(qs_save_list(&sm, slots, 8u, &count) == QS_OK && count == 0u);

    /* Clean up files and directories. */
    for (i = 0u; i < QS_SAVE_MAX_SLOTS; i++) {
        for (j = 0u; j <= 3u; j++) {
            if (qs_save_slot_path(&sm, i, j, path, sizeof path) == QS_OK) {
                (void)remove(path);
            }
        }
    }
    qs_save_destroy(&sm);
    (void)q6_rmdir(root);
    (void)q6_rmdir(parent);
}

/* ------------------------------------------------------------------ */
/* Adaptation policy                                                   */
/* ------------------------------------------------------------------ */

static void test_adapt(void) {
    QsAdapt a;
    static const char cfg[] =
        "adapt.a3=off\n"
        "sensitivity=2.5\n"
        "invert_y=1\n"
        "deadzone=0.1\n"
        "fullscreen=1\n"
        "resizable=0\n"
        "screen=1920x1080\n"
        "device_model=TestPC\n"
        "unknown_key=1\n";

    qs_adapt_init(&a,
                  "071dc23adfa06b55371dd689da74a6f5b80279e0dbc4b32cf985e732c4ef9d50");
    CHECK(a.fingerprint_supported == 1);
    CHECK(a.enabled_mask == QS_ADAPT_ALL_MASK);
    CHECK(qs_adapt_allow_store(&a) == 0);
    CHECK(qs_adapt_allow_gamecenter(&a) == 0);
    CHECK(qs_adapt_allow_ads(&a) == 0);
    CHECK(qs_adapt_allow_network(&a) == 0);
    CHECK(qs_adapt_allow_external_links(&a) == 0);
    CHECK(qs_adapt_allow_push(&a) == 0);
    CHECK(qs_adapt_adaptive_hud(&a) == 1);
    CHECK(qs_adapt_auto_pause(&a) == 1);
    CHECK(qs_adapt_preserve_cadence(&a) == 1);
    CHECK(qs_adapt_local_saves(&a) == 1);
    CHECK(qs_adapt_grant_nonconsumable(&a) == 1);
    CHECK(qs_adapt_mint_consumable() == 0);
    CHECK(qs_adapt_safe_area_inset(&a) == 0.0f);
    CHECK(strcmp(qs_adapt_device_model(&a), "Quarkstar-PC") == 0);
    CHECK(qs_adapt_run_checks(&a) == 12);
    CHECK(a.checks_run == 1u);
    {
        uint32_t i;
        int all = 1;
        for (i = 0u; i < QS_ADAPT_COUNT; i++) {
            if (!a.check_passed[i]) {
                all = 0;
            }
        }
        CHECK(all);
    }

    /* A5/A12 HUD state: touch HUD hidden in gameplay, kept in menus. */
    CHECK(qs_adapt_in_gameplay(&a) == 1);
    CHECK(qs_adapt_touch_hud_hidden(&a) == 1);
    qs_adapt_set_gameplay(&a, 0);
    CHECK(qs_adapt_in_gameplay(&a) == 0);
    CHECK(qs_adapt_touch_hud_hidden(&a) == 0);
    CHECK(a.hud_updates == 1u);
    CHECK(qs_adapt_run_checks(&a) == 12);
    qs_adapt_set_gameplay(&a, 1);
    CHECK(qs_adapt_touch_hud_hidden(&a) == 1);
    qs_adapt_set_key_hints(&a, 1);
    CHECK(qs_adapt_key_hints_enabled(&a) == 1);
    qs_adapt_set_gameplay(&a, 0);
    CHECK(qs_adapt_key_hints_enabled(&a) == 0);
    qs_adapt_set_gameplay(&a, 1);
    CHECK(qs_adapt_key_hints_enabled(&a) == 0);
    CHECK(qs_adapt_set_enabled(&a, QS_ADAPT_A5, 0) == QS_OK);
    CHECK(qs_adapt_touch_hud_hidden(&a) == 0);
    CHECK(qs_adapt_set_enabled(&a, QS_ADAPT_A5, 1) == QS_OK);
    CHECK(qs_adapt_touch_hud_hidden(&a) == 1);

    CHECK(qs_adapt_load_config(&a, cfg) == QS_OK);
    CHECK(a.config_lines == 9u);
    CHECK(a.config_unknown_keys == 1u);
    CHECK(qs_adapt_enabled(&a, QS_ADAPT_A3) == 0);
    CHECK(qs_adapt_allow_ads(&a) == 1);
    CHECK(approx(a.sensitivity, 2.5f, 0.0001f));
    CHECK(a.invert_y == 1);
    CHECK(approx(a.deadzone, 0.1f, 0.0001f));
    CHECK(a.fullscreen == 1 && a.resizable == 0);
    CHECK(a.screen_width == 1920u && a.screen_height == 1080u);
    CHECK(strcmp(qs_adapt_device_model(&a), "TestPC") == 0);
    CHECK(qs_adapt_set_enabled(&a, QS_ADAPT_A3, 1) == QS_OK);
    CHECK(qs_adapt_allow_ads(&a) == 0);
    CHECK(qs_adapt_enabled(&a, 0u) == 0);
    CHECK(qs_adapt_enabled(&a, 13u) == 0);
    CHECK(qs_adapt_load_config(&a, NULL) == QS_ERR_ARG);
    /* resizable=0 in the loaded config makes the A6 check fail: 11/12. */
    CHECK(qs_adapt_run_checks(&a) == 11);
    CHECK(a.check_passed[QS_ADAPT_A6 - 1u] == 0);

    qs_adapt_init(&a, "0000000000000000000000000000000000000000000000000000000000000000");
    CHECK(a.fingerprint_supported == 0);

    /* Reload defaults after disabling A1/A8: checks must fail accordingly. */
    qs_adapt_init(&a,
                  "071dc23adfa06b55371dd689da74a6f5b80279e0dbc4b32cf985e732c4ef9d50");
    CHECK(qs_adapt_load_config(&a, "adapt.a1=off\nadapt.a8=off\n") == QS_OK);
    CHECK(qs_adapt_run_checks(&a) == 10);
    CHECK(a.check_passed[0] == 0 && a.check_passed[7] == 0);
}

static void test_adapt_each_check(void) {
    QsAdapt a;
    uint32_t id;
    int passed;

    for (id = 1u; id <= QS_ADAPT_COUNT; id++) {
        qs_adapt_init(
            &a,
            "071dc23adfa06b55371dd689da74a6f5b80279e0dbc4b32cf985e732c4ef9d50");
        passed = qs_adapt_run_checks(&a);
        CHECK(passed == 12);
        if (id == QS_ADAPT_A7) {
            /* A7 checks native text entry rather than the enable mask. */
            a.native_text_entry = 0;
        } else if (id == QS_ADAPT_A9) {
            /* A9 checks the synthetic device profile field. */
            a.device_model[0] = '\0';
        } else {
            CHECK(qs_adapt_set_enabled(&a, id, 0) == QS_OK);
        }
        passed = qs_adapt_run_checks(&a);
        if (id == QS_ADAPT_A5) {
            /* A12 also needs the adaptive HUD, so A5 off fails two checks. */
            CHECK(passed == 10);
            CHECK(a.check_passed[QS_ADAPT_A5 - 1u] == 0);
            CHECK(a.check_passed[QS_ADAPT_A12 - 1u] == 0);
            qs_adapt_set_gameplay(&a, 1);
            CHECK(qs_adapt_touch_hud_hidden(&a) == 0);
        } else {
            CHECK(passed == 11);
            CHECK(a.check_passed[id - 1u] == 0);
        }
        if (id == QS_ADAPT_A12) {
            qs_adapt_set_key_hints(&a, 1);
            CHECK(qs_adapt_key_hints_enabled(&a) == 0);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Input                                                               */
/* ------------------------------------------------------------------ */

static void test_input(void) {
    QsInput in;
    float lx = 0.0f, ly = 0.0f;
    float v;

    qs_input_init(&in);
    CHECK(in.initialized == 1);
    qs_input_set_logical_size(&in, 1280u, 720u);
    CHECK(qs_input_action_down(&in, QS_ACT_MOVE_FWD) == 0);
    qs_input_set_key(&in, 'W', 1);
    qs_input_update(&in);
    CHECK(qs_input_action_down(&in, QS_ACT_MOVE_FWD) == 1);
    CHECK(qs_input_action_just_pressed(&in, QS_ACT_MOVE_FWD) == 1);
    CHECK(approx(qs_input_action_axis(&in, QS_ACT_MOVE_FWD), 1.0f, 0.0001f));
    qs_input_end_frame(&in);
    qs_input_update(&in);
    CHECK(qs_input_action_down(&in, QS_ACT_MOVE_FWD) == 1);
    CHECK(qs_input_action_just_pressed(&in, QS_ACT_MOVE_FWD) == 0);
    qs_input_set_key(&in, 'W', 0);
    qs_input_update(&in);
    CHECK(qs_input_action_down(&in, QS_ACT_MOVE_FWD) == 0);
    CHECK(qs_input_action_just_released(&in, QS_ACT_MOVE_FWD) == 1);
    qs_input_end_frame(&in);

    /* Escape / pause edge. */
    qs_input_set_key(&in, QS_KEY_ESCAPE, 1);
    qs_input_update(&in);
    CHECK(qs_input_action_down(&in, QS_ACT_PAUSE) == 1);
    qs_input_set_key(&in, QS_KEY_ESCAPE, 0);
    qs_input_update(&in);
    qs_input_end_frame(&in);

    /* Rebind fire to F and verify the old mouse binding no longer fires. */
    CHECK(qs_input_set_binding(&in, QS_ACT_FIRE, 'F', QS_INPUT_NO_KEY) ==
          QS_OK);
    qs_input_set_mouse_button(&in, 0u, 1);
    qs_input_update(&in);
    CHECK(qs_input_action_down(&in, QS_ACT_FIRE) == 0);
    qs_input_set_mouse_button(&in, 0u, 0);
    qs_input_set_key(&in, 'F', 1);
    qs_input_update(&in);
    CHECK(qs_input_action_down(&in, QS_ACT_FIRE) == 1);
    qs_input_set_key(&in, 'F', 0);
    qs_input_update(&in);
    qs_input_end_frame(&in);

    /* Mouse look: sensitivity and Y-invert (active while cursor captured). */
    CHECK(qs_input_set_sensitivity(&in, 1.0f) == QS_OK);
    CHECK(qs_input_set_cursor_captured(&in, 1) == QS_OK);
    qs_input_mouse_move(&in, 10.0f, 5.0f);
    qs_input_update(&in);
    v = qs_input_action_axis(&in, QS_ACT_LOOK_X);
    CHECK(v > 0.0f);
    CHECK(qs_input_action_axis(&in, QS_ACT_LOOK_Y) > 0.0f);
    qs_input_set_invert_y(&in, 1);
    qs_input_mouse_move(&in, 0.0f, 5.0f);
    qs_input_update(&in);
    /* Y-invert applies to look Y; sign flips or stays consistent. */
    CHECK(qs_input_action_axis(&in, QS_ACT_LOOK_Y) < 0.0f);
    qs_input_set_cursor_captured(&in, 0);
    qs_input_end_frame(&in);
    qs_input_end_frame(&in);

    /* Gamepad deadzone and move. */
    CHECK(qs_input_set_deadzone(&in, 0.25f) == QS_OK);
    qs_input_set_gamepad_connected(&in, 1);
    CHECK(in.gamepad_connected == 1);
    CHECK(in.gamepad_hotplug_events >= 1u);
    qs_input_set_gamepad_axis(&in, QS_PAD_AXIS_LX, 0.1f);
    qs_input_update(&in);
    CHECK(approx(qs_input_action_axis(&in, QS_ACT_MOVE_RIGHT), 0.0f, 0.0001f));
    qs_input_set_gamepad_axis(&in, QS_PAD_AXIS_LX, 0.9f);
    qs_input_update(&in);
    CHECK(qs_input_action_down(&in, QS_ACT_MOVE_RIGHT) == 1);
    qs_input_set_gamepad_axis(&in, QS_PAD_AXIS_LX, 0.0f);
    qs_input_set_gamepad_button(&in, QS_PAD_A, 1);
    qs_input_update(&in);
    CHECK(qs_input_action_down(&in, QS_ACT_JUMP) == 1);
    qs_input_end_frame(&in);
    qs_input_end_frame(&in);

    /* Focus loss releases everything and cursor capture. */
    CHECK(qs_input_set_cursor_captured(&in, 1) == QS_OK);
    CHECK(in.cursor_captured == 1);
    qs_input_set_key(&in, 'W', 1);
    qs_input_update(&in);
    CHECK(qs_input_action_down(&in, QS_ACT_MOVE_FWD) == 1);
    qs_input_focus_lost(&in);
    CHECK(in.cursor_captured == 0);
    CHECK(in.focus_losses == 1u);
    qs_input_update(&in);
    CHECK(qs_input_action_down(&in, QS_ACT_MOVE_FWD) == 0);
    CHECK(qs_input_action_down(&in, QS_ACT_JUMP) == 0);
    qs_input_focus_gained(&in);
    CHECK(in.focus_regains == 1u);
    qs_input_end_frame(&in);

    /* Pointer mapping to logical size. */
    CHECK(qs_input_map_pointer(&in, 1280.0f, 720.0f, 640.0f, 360.0f, &lx,
                               &ly) == QS_OK);
    CHECK(approx(lx, 640.0f, 0.5f) && approx(ly, 360.0f, 0.5f));
    CHECK(qs_input_map_pointer(&in, 640.0f, 360.0f, 320.0f, 180.0f, &lx,
                               &ly) == QS_OK);
    CHECK(approx(lx, 640.0f, 0.5f) && approx(ly, 360.0f, 0.5f));
    CHECK(qs_input_map_pointer(&in, 0.0f, 720.0f, 1.0f, 1.0f, &lx, &ly) !=
          QS_OK);
    qs_input_set_logical_size(&in, 0u, 0u);
    qs_input_destroy(&in);
}

/* ------------------------------------------------------------------ */
/* Mixer + A/V clock                                                   */
/* ------------------------------------------------------------------ */

static uint32_t put32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
    return 4u;
}

static uint32_t make_wav(uint8_t *buf, uint32_t data_bytes) {
    uint32_t o = 0u;
    memcpy(buf + o, "RIFF", 4u);
    o += 4u;
    o += put32le(buf + o, 36u + data_bytes);
    memcpy(buf + o, "WAVE", 4u);
    o += 4u;
    memcpy(buf + o, "fmt ", 4u);
    o += 4u;
    o += put32le(buf + o, 16u);
    buf[o++] = 1u;
    buf[o++] = 0u;
    buf[o++] = 2u;
    buf[o++] = 0u;
    o += put32le(buf + o, 48000u);
    o += put32le(buf + o, 48000u * 4u);
    buf[o++] = 4u;
    buf[o++] = 0u;
    buf[o++] = 16u;
    buf[o++] = 0u;
    memcpy(buf + o, "data", 4u);
    o += 4u;
    o += put32le(buf + o, data_bytes);
    return o;
}

static void test_mixer(void) {
    QsMixer m;
    QsPcm pcm;
    QsAvClock clock;
    uint8_t wav[128];
    uint32_t o, i, voice = 0u;
    float buf[64];
    int16_t s16[4];
    float fs[480];

    qs_mixer_init(&m, QS_MIXER_SAMPLE_RATE);
    CHECK(m.initialized == 1);
    CHECK(m.sample_rate == 48000u);
    CHECK(m.max_voices > 0u);

    /* 4 stereo frames of PCM16 WAV: L=0.5, R=0.25. */
    o = make_wav(wav, 16u);
    for (i = 0u; i < 4u; i++) {
        o += put32le(wav + o, (uint32_t)(0x4000u | ((0x2000u << 16))));
    }
    CHECK(o == 44u + 16u);
    CHECK(qs_wav_decode(wav, o, &pcm) == QS_OK);
    CHECK(pcm.frames == 4u && pcm.channels == 2u &&
          pcm.sample_rate == 48000u);
    CHECK(approx(pcm.samples[0], 0.5f, 0.001f));
    CHECK(approx(pcm.samples[1], 0.25f, 0.001f));

    /* Mixer play from decoded PCM. */
    CHECK(qs_mixer_play_pcm(&m, pcm.samples, pcm.frames, 0, 1.0f, &voice) ==
          QS_OK);
    CHECK(qs_mixer_active_voices(&m) == 1u);
    memset(buf, 0, sizeof buf);
    qs_mixer_render(&m, buf, 2u);
    CHECK(approx(buf[0], 0.5f, 0.001f));
    CHECK(approx(buf[1], 0.25f, 0.001f));
    qs_mixer_render(&m, buf, 2u);
    CHECK(qs_mixer_active_voices(&m) == 0u);
    CHECK(m.voice_finishes == 1u);

    /* WAV load, loop, gain/pan/master. */
    CHECK(qs_mixer_load_wav(&m, wav, o, &voice) == QS_OK);
    CHECK(m.wav_loads == 1u);
    CHECK(qs_mixer_set_voice_loop(&m, voice, 1) == QS_OK);
    CHECK(qs_mixer_set_voice_gain(&m, voice, 0.5f) == QS_OK);
    CHECK(qs_mixer_set_voice_pan(&m, voice, 1.0f) == QS_OK);
    memset(buf, 0, sizeof buf);
    qs_mixer_render(&m, buf, 2u);
    CHECK(approx(buf[0], 0.0f, 0.001f));
    CHECK(approx(buf[1], 0.125f, 0.001f));
    CHECK(qs_mixer_active_voices(&m) == 1u);
    CHECK(qs_mixer_set_voice_pan(&m, voice, 0.0f) == QS_OK);
    CHECK(qs_mixer_set_master_gain(&m, 0.5f) == QS_OK);
    qs_mixer_render(&m, buf, 2u);
    CHECK(approx(buf[0], 0.125f, 0.001f));
    CHECK(approx(buf[1], 0.0625f, 0.001f));
    CHECK(qs_mixer_set_master_gain(&m, 1.0f) == QS_OK);

    /* Paused voice renders silence and keeps its position. */
    CHECK(qs_mixer_set_voice_paused(&m, voice, 1) == QS_OK);
    memset(buf, 0, sizeof buf);
    qs_mixer_render(&m, buf, 4u);
    CHECK(buf[0] == 0.0f && buf[1] == 0.0f);
    CHECK(qs_mixer_active_voices(&m) == 1u);
    CHECK(qs_mixer_set_voice_paused(&m, voice, 0) == QS_OK);

    /* Spatial attenuation: ref 10, rolloff 1, max 100. At distance 20 the
     * gain is 10 / (10 + 1 * (20 - 10)) = 0.5. */
    CHECK(qs_mixer_stop_voice(&m, voice) == QS_OK);
    for (i = 0u; i < 480u; i++) {
        fs[i] = 0.5f;
    }
    CHECK(qs_mixer_play_pcm(&m, fs, 240u, 0, 1.0f, &voice) == QS_OK);
    CHECK(qs_mixer_set_voice_3d(&m, voice, 20.0f, 0.0f, 0.0f, 10.0f, 100.0f,
                                1.0f) == QS_OK);
    qs_mixer_set_listener(&m, 0.0f, 0.0f, 0.0f);
    memset(buf, 0, sizeof buf);
    qs_mixer_render(&m, buf, 2u);
    CHECK(approx(buf[0], 0.20f, 0.01f));
    CHECK(approx(buf[1], 0.25f, 0.01f));
    CHECK(qs_mixer_set_voice_3d(&m, voice, 200.0f, 0.0f, 0.0f, 10.0f, 100.0f,
                                1.0f) == QS_OK);
    memset(buf, 0, sizeof buf);
    qs_mixer_render(&m, buf, 2u);
    CHECK(approx(buf[0], 0.0f, 0.0001f));
    CHECK(approx(buf[1], 0.0f, 0.0001f));

    /* Global pause renders silence. */
    CHECK(qs_mixer_set_paused(&m, 1) == QS_OK);
    memset(buf, 0, sizeof buf);
    qs_mixer_render(&m, buf, 4u);
    CHECK(buf[0] == 0.0f && buf[1] == 0.0f);
    CHECK(qs_mixer_set_paused(&m, 0) == QS_OK);

    /* PCM16 quantization clamp/sign. */
    {
        float in[4];
        in[0] = 2.0f;
        in[1] = -2.0f;
        in[2] = 0.0f;
        in[3] = 0.5f;
        qs_mixer_quantize_s16(in, s16, 4u);
        CHECK(s16[0] == 32767);
        CHECK(s16[1] == -32768);
        CHECK(s16[2] == 0);
        CHECK(s16[3] > 16000 && s16[3] < 16800);
    }

    /* Format rejection and cleanup. */
    CHECK(qs_wav_decode((const uint8_t *)"not a wav", 9u, &pcm) ==
          QS_MIXER_ERR_FORMAT);
    qs_pcm_destroy(&pcm);
    qs_mixer_destroy(&m);
    CHECK(m.initialized == 0);

    /* A/V clock. */
    CHECK(qs_avclock_frame_for_audio(48000u, 48000u, 30u, 1u) == 30u);
    CHECK(qs_avclock_frame_for_audio(1600u, 48000u, 30u, 1u) == 1u);
    CHECK(qs_avclock_frame_for_audio(48000u, 48000u, 30000u, 1001u) == 29u);
    qs_avclock_init(&clock, 48000u, 30u, 1u);
    {
        uint64_t next_ms = 0u;
        CHECK(qs_avclock_advance(&clock, 800u, &next_ms) == 0u);
        CHECK(clock.audio_frames == 800u);
        CHECK(qs_avclock_advance(&clock, 800u, &next_ms) == 1u);
        CHECK(clock.video_frames_emitted == 1u);
        CHECK(next_ms == 34u);
        CHECK(qs_avclock_advance(&clock, 1600u, &next_ms) == 1u);
        CHECK(qs_avclock_video_frame(&clock) == 2u);
        CHECK(next_ms == 67u);
    }
    qs_avclock_set_paused(&clock, 1);
    {
        uint64_t next_ms = 0u;
        uint64_t before = clock.audio_frames;
        CHECK(qs_avclock_advance(&clock, 48000u, &next_ms) == 0u);
        CHECK(clock.audio_frames == before);
    }
}

/* ------------------------------------------------------------------ */
/* Media playback state                                                */
/* ------------------------------------------------------------------ */

static int sink_present(void *ctx, uint64_t frame_index) {
    uint32_t *count = (uint32_t *)ctx;
    (void)frame_index;
    (*count)++;
    return 1;
}

static void test_media(void) {
    QsMediaPlayer m;
    uint32_t presented = 0u, due;

    qs_media_init(&m);
    CHECK(m.initialized == 1 && m.state == QS_MEDIA_IDLE);
    CHECK(qs_media_open(&m, NULL, 1000u, 320u, 180u) == QS_ERR_ARG);
    CHECK(qs_media_open(&m, "clip.mp4", 1000u, 320u, 180u) == QS_OK);
    CHECK(m.state == QS_MEDIA_LOADING && m.load_calls == 1u);
    CHECK(strcmp(m.url, "clip.mp4") == 0);
    CHECK(qs_media_play(&m) == QS_OK && m.state == QS_MEDIA_PLAYING);
    CHECK(m.play_calls == 1u);
    CHECK(qs_media_tick(&m, 0u, 48000u, 30u, 1u) == 0u);
    /* One second of audio at 30 fps: 30 frames due, none bound -> skipped. */
    due = qs_media_tick(&m, 48000u, 48000u, 30u, 1u);
    CHECK(due == 30u);
    CHECK(m.frames_due == 30u);
    CHECK(m.frames_skipped == 30u && m.frames_presented == 0u);
    CHECK(m.state == QS_MEDIA_FINISHED);
    CHECK(m.position_ms == 1000u);
    CHECK(qs_media_tick(&m, 96000u, 48000u, 30u, 1u) == 0u);

    /* Loop + bound sink: frames presented. */
    CHECK(qs_media_set_loop(&m, 1) == QS_OK);
    CHECK(qs_media_play(&m) == QS_OK);
    qs_media_set_video_sink(&m, sink_present, &presented);
    CHECK(m.video_decode_bound == 1);
    CHECK(qs_media_set_audio_track(&m, 0) == QS_OK && m.audio_track == 0);
    CHECK(qs_media_set_volume(&m, 0.5f) == QS_OK);
    CHECK(qs_media_set_volume(&m, 1.5f) == QS_ERR_RANGE);
    m.audio_frames_base = 48000u; /* continue clock after loop restart */
    due = qs_media_tick(&m, 96000u, 48000u, 30u, 1u);
    CHECK(due == 30u);
    CHECK(m.frames_presented == 30u);
    CHECK(presented == 30u);
    CHECK(m.state == QS_MEDIA_PLAYING); /* looped */
    CHECK(qs_media_pause(&m) == QS_OK && m.state == QS_MEDIA_PAUSED);
    CHECK(m.pause_calls == 1u);
    CHECK(qs_media_tick(&m, 144000u, 48000u, 30u, 1u) == 0u);
    CHECK(qs_media_stop(&m) == QS_OK && m.state == QS_MEDIA_STOPPED);
    CHECK(m.stop_calls == 1u && m.position_ms == 0u);
    qs_media_set_video_sink(&m, NULL, NULL);
    CHECK(m.video_decode_bound == 0);
    qs_media_destroy(&m);
    CHECK(m.initialized == 0);
}

/* ------------------------------------------------------------------ */
/* Decoded texture cache                                               */
/* ------------------------------------------------------------------ */

static void test_texture_cache(void) {
    QsTextureCache c;
    uint8_t src1[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t src2[8] = {1, 2, 3, 4, 5, 6, 7, 9};
    uint8_t src3[8] = {9, 9, 3, 4, 5, 6, 7, 8};
    uint8_t rgba[64], out[64];
    int hit = 0;

    qs_texture_cache_init(&c, 2u, 128u);
    CHECK(c.initialized == 1 && c.max_entries == 2u && c.max_bytes == 128u);
    CHECK(qs_texture_cache_key(QS_TEX_PVRTC1_4_RGB, src1, 8u, 4u, 4u) !=
          qs_texture_cache_key(QS_TEX_PVRTC1_4_RGB, src2, 8u, 4u, 4u));
    memset(rgba, 0x11, sizeof rgba);
    CHECK(qs_texture_cache_store(&c, QS_TEX_PVRTC1_4_RGB, src1, 8u, 4u, 4u,
                                 rgba, 64u) == QS_OK);
    memset(out, 0, sizeof out);
    CHECK(qs_texture_cache_lookup(&c, QS_TEX_PVRTC1_4_RGB, src1, 8u, 4u,
                                  4u, out, 64u, &hit) == QS_OK);
    CHECK(hit == 1 && out[0] == 0x11u && c.hits == 1u && c.misses == 0u);
    CHECK(qs_texture_cache_lookup(&c, QS_TEX_PVRTC1_4_RGB, src2, 8u, 4u,
                                  4u, out, 64u, &hit) == QS_OK);
    CHECK(hit == 0 && c.misses == 1u);
    memset(rgba, 0x22, sizeof rgba);
    CHECK(qs_texture_cache_store(&c, QS_TEX_PVRTC1_4_RGB, src2, 8u, 4u, 4u,
                                 rgba, 64u) == QS_OK);
    CHECK(c.entry_count == 2u && c.total_bytes == 128u);
    /* Touch src1 so src2 becomes the least recently used entry. */
    CHECK(qs_texture_cache_lookup(&c, QS_TEX_PVRTC1_4_RGB, src1, 8u, 4u,
                                  4u, out, 64u, &hit) == QS_OK && hit == 1);
    memset(rgba, 0x33, sizeof rgba);
    CHECK(qs_texture_cache_store(&c, QS_TEX_PVRTC1_4_RGB, src3, 8u, 4u, 4u,
                                 rgba, 64u) == QS_OK);
    CHECK(c.entry_count == 2u && c.evictions == 1u);
    CHECK(qs_texture_cache_lookup(&c, QS_TEX_PVRTC1_4_RGB, src2, 8u, 4u,
                                  4u, out, 64u, &hit) == QS_OK && hit == 0);
    CHECK(qs_texture_cache_lookup(&c, QS_TEX_PVRTC1_4_RGB, src3, 8u, 4u,
                                  4u, out, 64u, &hit) == QS_OK && hit == 1 &&
          out[0] == 0x33u);
    CHECK(qs_texture_cache_lookup(&c, QS_TEX_PVRTC1_4_RGB, src1, 8u, 4u,
                                  4u, out, 32u, &hit) == QS_ERR_RANGE);
    CHECK(qs_texture_cache_lookup(NULL, QS_TEX_PVRTC1_4_RGB, src1, 8u, 4u,
                                  4u, out, 64u, &hit) == QS_ERR_ARG);
    qs_texture_cache_destroy(&c);
    CHECK(c.initialized == 0 && c.entry_count == 0u);

    qs_texture_cache_init(&c, 0u, 128u);
    CHECK(qs_texture_cache_store(&c, QS_TEX_PVRTC1_4_RGB, src1, 8u, 4u, 4u,
                                 rgba, 64u) == QS_ERR_RANGE);
    CHECK(c.stores_rejected == 1u);
    qs_texture_cache_destroy(&c);
    qs_texture_cache_init(&c, 4u, 32u);
    CHECK(qs_texture_cache_store(&c, QS_TEX_PVRTC1_4_RGB, src1, 8u, 4u, 4u,
                                 rgba, 64u) == QS_ERR_RANGE);
    qs_texture_cache_destroy(&c);
}

/* ------------------------------------------------------------------ */
/* Verified hook registry                                              */
/* ------------------------------------------------------------------ */

static void test_hooks(void) {
    QsHooks h;
    uint32_t va = 0xFFFFu;

    qs_hooks_init(&h,
                  "071dc23adfa06b55371dd689da74a6f5b80279e0dbc4b32cf985e732c4ef9d50");
    CHECK(h.initialized == 1 && h.fingerprint_supported == 1);
    CHECK(qs_hooks_count(&h) == 0u);
    CHECK(qs_hooks_lookup(&h, "a5.touch_hud", &va) == QS_ERR_NOT_FOUND);
    CHECK(va == 0u && h.lookups == 1u && h.hits == 0u);
    CHECK(qs_hooks_register(&h, 0x1234u, "a5.touch_hud", h.fingerprint,
                            "synthetic-trace", 0) == QS_ERR_ARG);
    CHECK(qs_hooks_register(&h, 0u, "a5.touch_hud", h.fingerprint,
                            "synthetic-trace", 1) == QS_ERR_ARG);
    CHECK(qs_hooks_register(
              &h, 0x1234u, "a5.touch_hud",
              "0000000000000000000000000000000000000000000000000000000000000000",
              "synthetic-trace", 1) == QS_ERR_ARG);
    CHECK(qs_hooks_register(&h, 0x1234u, "a5.touch_hud", h.fingerprint, "",
                            1) == QS_ERR_RANGE);
    CHECK(qs_hooks_register(&h, 0x1234u, "a5.touch_hud", h.fingerprint,
                            "synthetic-trace", 1) == QS_OK);
    CHECK(qs_hooks_count(&h) == 1u);
    CHECK(qs_hooks_active(&h, "a5.touch_hud") == 1);
    CHECK(qs_hooks_active(&h, "a12.key_hints") == 0);
    CHECK(qs_hooks_lookup(&h, "a5.touch_hud", &va) == QS_OK);
    CHECK(va == 0x1234u && h.hits == 1u && h.hooks[0].uses == 1u);
    CHECK(qs_hooks_register(&h, 0x5678u, "a5.touch_hud", h.fingerprint,
                            "synthetic-trace", 1) == QS_ERR_ARG);
    CHECK(qs_hooks_register(&h, 0x1234u, "other", h.fingerprint,
                            "synthetic-trace", 1) == QS_ERR_ARG);
    CHECK(h.rejected >= 6u);

    qs_hooks_init(
        &h, "0000000000000000000000000000000000000000000000000000000000000000");
    CHECK(h.fingerprint_supported == 0);
    CHECK(qs_hooks_register(&h, 0x1234u, "a5.touch_hud", h.fingerprint,
                            "synthetic-trace", 1) == QS_ERR_ARG);
    CHECK(qs_hooks_lookup(&h, "a5.touch_hud", &va) == QS_ERR_NOT_FOUND);
}

/* ------------------------------------------------------------------ */
/* Optional ANGLE backend abstraction                                  */
/* ------------------------------------------------------------------ */

typedef struct MockAngle {
    uint32_t init_calls, shutdown_calls, current_calls, swap_calls;
    uint32_t resize_calls;
    uint32_t last_w, last_h;
    int fail_init;
} MockAngle;

static int mock_angle_init(void *user, uint32_t w, uint32_t h,
                           const char *title) {
    MockAngle *m = (MockAngle *)user;
    (void)title;
    m->init_calls++;
    m->last_w = w;
    m->last_h = h;
    return m->fail_init ? QS_ERR_UNSUPPORTED : QS_OK;
}

static void mock_angle_shutdown(void *user) {
    ((MockAngle *)user)->shutdown_calls++;
}

static int mock_angle_current(void *user) {
    ((MockAngle *)user)->current_calls++;
    return QS_OK;
}

static int mock_angle_swap(void *user) {
    ((MockAngle *)user)->swap_calls++;
    return QS_OK;
}

static int mock_angle_resize(void *user, uint32_t w, uint32_t h) {
    MockAngle *m = (MockAngle *)user;
    m->resize_calls++;
    m->last_w = w;
    m->last_h = h;
    return QS_OK;
}

static void test_angle(void) {
    QsAngle a;
    MockAngle m;
    QsAngleBackend be;
    int st;

    memset(&m, 0, sizeof m);
    be.user = &m;
    be.init = mock_angle_init;
    be.shutdown = mock_angle_shutdown;
    be.make_current = mock_angle_current;
    be.swap = mock_angle_swap;
    be.resize = mock_angle_resize;

    qs_angle_init(&a, 64u, 32u);
    CHECK(a.initialized == 1 && a.active == 0 && a.width == 64u &&
          a.height == 32u);
    CHECK(qs_angle_start(&a, &be, "mock") == QS_OK);
    CHECK(a.active == 1 && a.using_backend == 1 && m.init_calls == 1u);
    CHECK(m.last_w == 64u && m.last_h == 32u);
    CHECK(strcmp(a.backend_name, "mock") == 0);
    CHECK(qs_angle_make_current(&a) == QS_OK && m.current_calls == 1u);
    CHECK(qs_angle_swap(&a) == QS_OK && m.swap_calls == 1u);
    CHECK(qs_angle_resize(&a, 128u, 64u) == QS_OK && m.resize_calls == 1u);
    CHECK(a.width == 128u && a.height == 64u);
    CHECK(qs_angle_get_proc(&a, "eglGetProcAddress") == NULL);
    qs_angle_shutdown(&a);
    CHECK(a.active == 0 && m.shutdown_calls == 1u &&
          a.backend_shutdown_calls == 1u);

    qs_angle_init(&a, 32u, 32u);
    m.fail_init = 1;
    CHECK(qs_angle_start(&a, &be, "bad") == QS_ERR_UNSUPPORTED);
    CHECK(a.active == 0 && a.fallback_count == 1u);
    CHECK(strstr(a.error, "fallback") != NULL);
    m.fail_init = 0;
    qs_angle_destroy(&a);
    CHECK(a.initialized == 0);

    /* Missing dynamic library reports NOT_FOUND and keeps software fallback. */
    q6_setenv("QS_ANGLE_LIBRARY", "/nonexistent/quarkstar-angle-libEGL");
    qs_angle_init(&a, 64u, 64u);
    st = qs_angle_try_dynamic(&a, 80u, 60u, "test");
    CHECK(st == QS_ERR_NOT_FOUND);
    CHECK(a.active == 0 && a.fallback_count == 1u);
    CHECK(a.width == 80u && a.height == 60u);
    CHECK(strstr(a.error, "ANGLE") != NULL);
    CHECK(qs_angle_make_current(&a) == QS_ERR_NOT_FOUND);
    CHECK(qs_angle_swap(&a) == QS_ERR_NOT_FOUND);
    qs_angle_destroy(&a);
    q6_setenv("QS_ANGLE_LIBRARY", "");
}

static void test_angle_window(void) {
    QsAngle a;
    QsAngle zeroed;
    MockAngle m;
    QsAngleBackend be;

    memset(&m, 0, sizeof m);
    memset(&zeroed, 0, sizeof zeroed);
    be.user = &m;
    be.init = mock_angle_init;
    be.shutdown = mock_angle_shutdown;
    be.make_current = mock_angle_current;
    be.swap = mock_angle_swap;
    be.resize = mock_angle_resize;

    q6_setenv("QS_ANGLE_LIBRARY", "/nonexistent/quarkstar-angle-libEGL");
    CHECK(qs_angle_try_dynamic_window(NULL, 64u, 64u, "t", NULL) ==
          QS_ERR_ARG);
    CHECK(qs_angle_try_dynamic_window(&zeroed, 64u, 64u, "t", NULL) ==
          QS_ERR_ARG);
    qs_angle_init(&a, 64u, 64u);
    /* A native window handle is passed only when EGL is available. */
    CHECK(qs_angle_try_dynamic_window(&a, 0u, 0u, "t", (void *)0x1234) ==
          QS_ERR_NOT_FOUND);
    CHECK(a.active == 0 && a.window_surface == 0 &&
          a.fallback_count == 1u);
    CHECK(a.width == 64u && a.height == 64u);
    CHECK(strstr(a.error, "ANGLE") != NULL);
    CHECK(qs_angle_try_dynamic_window(&a, 120u, 80u, "t", (void *)0x1234) ==
          QS_ERR_NOT_FOUND);
    CHECK(a.active == 0 && a.window_surface == 0 &&
          a.fallback_count == 2u && a.width == 120u && a.height == 80u);
    CHECK(qs_angle_try_dynamic(&a, 96u, 48u, "t") == QS_ERR_NOT_FOUND);
    CHECK(a.fallback_count == 3u && a.width == 96u && a.height == 48u);
    /* An injected backend remains the windowless custom path. */
    CHECK(qs_angle_start(&a, &be, "mock-window") == QS_OK);
    CHECK(a.active == 1 && a.using_backend == 1 && a.window_surface == 0);
    CHECK(strcmp(a.backend_name, "mock-window") == 0);
    qs_angle_destroy(&a);
    CHECK(a.initialized == 0);
    q6_setenv("QS_ANGLE_LIBRARY", "");
}

/* ------------------------------------------------------------------ */
/* Media backend + pixel/PCM conversion helpers                        */
/* ------------------------------------------------------------------ */

typedef struct MockMedia {
    uint32_t open_calls, close_calls, decode_calls;
    int fail_open;
} MockMedia;

static int mock_media_open(void *user, const char *url, uint32_t *w,
                           uint32_t *h, uint32_t *dur) {
    MockMedia *m = (MockMedia *)user;
    (void)url;
    m->open_calls++;
    if (m->fail_open) {
        return -1;
    }
    *w = 2u;
    *h = 2u;
    *dur = 1000u;
    return 0;
}

static void mock_media_close(void *user) {
    ((MockMedia *)user)->close_calls++;
}

static int mock_media_decode(void *user, uint64_t idx, uint32_t w, uint32_t h,
                             uint8_t *rgba, uint32_t len) {
    MockMedia *m = (MockMedia *)user;
    m->decode_calls++;
    if (rgba == NULL || len != w * h * 4u) {
        return -1;
    }
    memset(rgba, 0, len);
    rgba[0] = (uint8_t)(idx & 0xFFu);
    rgba[1] = 10u;
    rgba[2] = 20u;
    rgba[3] = 255u;
    return 0;
}

static void test_media_backend(void) {
    uint8_t src[16], dst[16];
    int16_t pcm[4];
    float f[8];
    QsMediaPlayer m;
    MockMedia mock;
    QsMediaBackend be;
    uint32_t w = 0u, h = 0u;
    const uint8_t *px;

    /* RGB32 (B,G,R,X) bottom-up 2x2 -> RGBA8888 top-down, alpha 255. */
    memset(src, 0, sizeof src);
    /* Memory row 0 is the bottom row: pixel 0 red, pixel 1 green. */
    src[0] = 0u;
    src[1] = 0u;
    src[2] = 255u;
    src[4] = 0u;
    src[5] = 255u;
    src[6] = 0u;
    /* Memory row 1 is the top row: pixel 0 blue, pixel 1 white. */
    src[8] = 255u;
    src[10] = 0u;
    src[12] = 255u;
    src[13] = 255u;
    src[14] = 255u;
    CHECK(qs_media_rgb32_to_rgba(src, 16u, 2u, 2u, 8u, 1, dst, 16u) ==
          QS_OK);
    CHECK(dst[0] == 0u && dst[1] == 0u && dst[2] == 255u && dst[3] == 255u);
    CHECK(dst[4] == 255u && dst[5] == 255u && dst[6] == 255u && dst[7] == 255u);
    CHECK(dst[8] == 255u && dst[9] == 0u && dst[10] == 0u && dst[11] == 255u);
    CHECK(dst[12] == 0u && dst[13] == 255u && dst[14] == 0u &&
          dst[15] == 255u);
    CHECK(qs_media_rgb32_to_rgba(src, 8u, 2u, 2u, 8u, 1, dst, 16u) ==
          QS_ERR_RANGE);
    CHECK(qs_media_rgb32_to_rgba(src, 16u, 2u, 2u, 4u, 0, dst, 16u) ==
          QS_ERR_RANGE);
    CHECK(qs_media_rgb32_to_rgba(NULL, 16u, 2u, 2u, 8u, 0, dst, 16u) ==
          QS_ERR_ARG);

    /* PCM16 stereo/mono -> stereo f32 with gain and clamping. */
    pcm[0] = 32767;
    pcm[1] = -32768;
    pcm[2] = 16384;
    pcm[3] = 0;
    CHECK(qs_media_pcm16_to_f32(pcm, 2u, 2u, f, 2u, 1.0f) == QS_OK);
    CHECK(approx(f[0], 32767.0f / 32768.0f, 0.0001f));
    CHECK(approx(f[1], -1.0f, 0.0001f));
    CHECK(approx(f[2], 0.5f, 0.0001f));
    CHECK(approx(f[3], 0.0f, 0.0001f));
    CHECK(qs_media_pcm16_to_f32(pcm, 2u, 2u, f, 2u, 2.0f) == QS_OK);
    CHECK(f[0] == 1.0f && f[1] == -1.0f && f[2] == 1.0f);
    CHECK(qs_media_pcm16_to_f32(pcm, 1u, 2u, f, 2u, 1.0f) == QS_OK);
    CHECK(approx(f[0], 32767.0f / 32768.0f, 0.0001f) &&
          approx(f[1], 32767.0f / 32768.0f, 0.0001f));
    CHECK(approx(f[2], -1.0f, 0.0001f) && approx(f[3], -1.0f, 0.0001f));
    CHECK(qs_media_pcm16_to_f32(pcm, 3u, 2u, f, 2u, 1.0f) == QS_ERR_ARG);
    CHECK(qs_media_pcm16_to_f32(pcm, 2u, 2u, f, 1u, 1.0f) == QS_ERR_RANGE);

    /* Injectable decoder backend drives MediaPlayer tick decoding. */
    memset(&mock, 0, sizeof mock);
    be.user = &mock;
    be.open = mock_media_open;
    be.close = mock_media_close;
    be.decode_frame = mock_media_decode;
    qs_media_init(&m);
    mock.fail_open = 1;
    CHECK(qs_media_open_backend(&m, &be, "clip.mp4") == QS_ERR_UNSUPPORTED);
    CHECK(m.state == QS_MEDIA_IDLE && m.load_calls == 0u);
    mock.fail_open = 0;
    CHECK(qs_media_open_backend(&m, &be, "clip.mp4") == QS_OK);
    CHECK(m.state == QS_MEDIA_LOADING && m.width == 2u && m.height == 2u &&
          m.duration_ms == 1000u && m.backend_active == 1);
    CHECK(mock.open_calls == 2u);
    CHECK(qs_media_play(&m) == QS_OK);
    CHECK(qs_media_tick(&m, 0u, 48000u, 30u, 1u) == 0u);
    CHECK(qs_media_tick(&m, 1600u, 48000u, 30u, 1u) == 1u);
    CHECK(m.frames_decoded == 1u && m.frames_presented == 1u &&
          mock.decode_calls == 1u);
    px = qs_media_frame_rgba(&m, &w, &h);
    CHECK(px != NULL && w == 2u && h == 2u && px[0] == 0u && px[1] == 10u &&
          px[2] == 20u && px[3] == 255u);
    CHECK(qs_media_tick(&m, 48000u, 48000u, 30u, 1u) == 29u);
    CHECK(m.frames_decoded == 30u && m.state == QS_MEDIA_FINISHED);
    CHECK(m.position_ms == 1000u);
    qs_media_close_backend(&m);
    CHECK(m.backend == NULL && m.backend_active == 0 &&
          m.video_decode_bound == 0 && mock.close_calls == 1u);
    CHECK(qs_media_frame_rgba(&m, NULL, NULL) == NULL);
    qs_media_destroy(&m);
    CHECK(mock.close_calls == 1u);
    CHECK(qs_media_set_backend(&m, NULL) == QS_ERR_ARG);
}

/* ------------------------------------------------------------------ */
/* Queued audio-device abstraction                                     */
/* ------------------------------------------------------------------ */

typedef struct MockAudioOut {
    uint32_t queued;
    uint32_t open_calls, close_calls, paused_calls, queue_calls;
    int fail_queue;
    int opened;
} MockAudioOut;

static int mock_audio_open(void *user, uint32_t sr, uint32_t ch,
                           uint32_t frames) {
    MockAudioOut *m = (MockAudioOut *)user;
    (void)sr;
    (void)ch;
    (void)frames;
    m->open_calls++;
    m->opened = 1;
    m->queued = 0u;
    return 0;
}

static void mock_audio_close(void *user) {
    MockAudioOut *m = (MockAudioOut *)user;
    m->close_calls++;
    m->opened = 0;
}

static int mock_audio_pause(void *user, int paused) {
    MockAudioOut *m = (MockAudioOut *)user;
    (void)paused;
    m->paused_calls++;
    return 0;
}

static uint32_t mock_audio_queued(void *user) {
    return ((MockAudioOut *)user)->queued;
}

static int mock_audio_queue(void *user, const void *data, uint32_t bytes) {
    MockAudioOut *m = (MockAudioOut *)user;
    (void)data;
    if (m->fail_queue) {
        return -1;
    }
    m->queue_calls++;
    m->queued += bytes;
    return 0;
}

static void test_audio_device(void) {
    QsAudioDevice dev;
    QsAudio au;
    QsMixer mx;
    MockAudioOut mo;
    QsAudioDeviceBackend be;
    uint32_t chunks = 99u;

    memset(&mo, 0, sizeof mo);
    be.name = "mock";
    be.open = mock_audio_open;
    be.close = mock_audio_close;
    be.set_paused = mock_audio_pause;
    be.queued_bytes = mock_audio_queued;
    be.queue = mock_audio_queue;
    qs_audio_init(&au, NULL, NULL);
    qs_mixer_init(&mx, QS_MIXER_SAMPLE_RATE);
    qs_audio_attach_mixer(&au, &mx);
    qs_audio_set_av_timing(&au, 48000u, 30u, 1u);
    au.started = 1;
    qs_audio_device_init(&dev, 48000u, 256u);
    CHECK(dev.initialized == 1 && dev.sample_rate == 48000u &&
          dev.channels == 2u && dev.frames_per_chunk == 256u);
    CHECK(qs_audio_device_pump(&dev, &au, 4u, &chunks) == QS_ERR_NOT_FOUND);
    CHECK(qs_audio_device_open(&dev, &be, &mo) == QS_OK);
    CHECK(dev.opened == 1 && mo.open_calls == 1u && mo.opened == 1);
    CHECK(qs_audio_device_pump(&dev, &au, 4u, &chunks) == QS_OK);
    CHECK(chunks == 2u && dev.chunks_queued == 2u &&
          dev.frames_queued == 512u);
    CHECK(mo.queue_calls == 2u && mo.queued == 2048u);
    CHECK(qs_audio_clock_frames(&au) == 512u);
    CHECK(qs_audio_device_pump(&dev, &au, 4u, &chunks) == QS_OK);
    CHECK(chunks == 0u);
    mo.queued = 0u;
    CHECK(qs_audio_device_set_paused(&dev, 1) == QS_OK);
    CHECK(mo.paused_calls >= 2u);
    CHECK(qs_audio_device_pump(&dev, &au, 4u, &chunks) == QS_OK);
    CHECK(chunks == 0u);
    CHECK(qs_audio_device_set_paused(&dev, 0) == QS_OK);
    mo.fail_queue = 1;
    CHECK(qs_audio_device_pump(&dev, &au, 4u, &chunks) == QS_OK);
    CHECK(chunks == 0u && dev.queue_failures == 1u && dev.error[0] != '\0');
    mo.fail_queue = 0;
    CHECK(qs_audio_device_pump(&dev, &au, 4u, &chunks) == QS_OK);
    CHECK(chunks == 2u && dev.frames_queued == 1024u);
    mo.queued = 0u;
    chunks = 0u;
    CHECK(qs_audio_device_pump_to(&dev, &au, 6u, 5u, &chunks) == QS_OK);
    CHECK(chunks == 5u && dev.frames_queued == 1024u + 5u * 256u);
    CHECK(mo.queued == 5u * 1024u);
    CHECK(qs_audio_device_pump_to(&dev, &au, 4u, 2u, NULL) == QS_ERR_ARG);
    qs_audio_device_close(&dev);
    CHECK(dev.opened == 0 && mo.close_calls == 1u && mo.opened == 0);
    CHECK(qs_audio_device_pump(&dev, &au, 4u, &chunks) == QS_ERR_NOT_FOUND);
    qs_audio_device_destroy(&dev);
    qs_mixer_destroy(&mx);
    qs_audio_destroy(&au);
}

static void test_audio_soak(void) {
    QsAudio au;
    QsMixer mx;
    float loop_pcm[128];
    float out[2048];
    uint32_t i, voice = 0u, due = 0u;
    uint64_t due_total = 0u;
    int all_ok = 1;
    const uint32_t chunk_frames = 1024u;
    const uint32_t chunks = 28125u; /* 600 s of 48 kHz audio in 1024 chunks */

    for (i = 0u; i < 128u; i++) {
        loop_pcm[i] = 0.25f;
    }
    qs_audio_init(&au, NULL, NULL);
    qs_mixer_init(&mx, QS_MIXER_SAMPLE_RATE);
    qs_audio_attach_mixer(&au, &mx);
    qs_audio_set_av_timing(&au, 48000u, 30u, 1u);
    au.started = 1;
    CHECK(qs_mixer_play_pcm(&mx, loop_pcm, 64u, 1, 1.0f, &voice) == QS_OK);
    for (i = 0u; i < chunks; i++) {
        due = 0u;
        if (qs_audio_render(&au, out, chunk_frames, &due) != QS_OK) {
            all_ok = 0;
            break;
        }
        due_total += due;
    }
    CHECK(all_ok == 1);
    CHECK(au.render_calls == chunks);
    CHECK(qs_audio_clock_frames(&au) == 28800000u);
    CHECK(au.rendered_audio_frames == 28800000u);
    CHECK(due_total == 18000u && au.video_frames_due == 18000u);
    CHECK(qs_mixer_active_voices(&mx) == 1u);
    CHECK(approx(out[0], 0.25f, 0.001f));
    CHECK(approx(out[2047], 0.25f, 0.001f));
    qs_mixer_destroy(&mx);
    qs_audio_destroy(&au);
}

typedef struct SoakAudioOut {
    uint32_t queued;
    uint32_t underruns;
    uint32_t queue_calls;
} SoakAudioOut;

static int soak_audio_open(void *user, uint32_t sr, uint32_t ch,
                           uint32_t frames) {
    SoakAudioOut *s = (SoakAudioOut *)user;
    (void)sr;
    (void)ch;
    (void)frames;
    s->queued = 0u;
    s->underruns = 0u;
    return 0;
}

static void soak_audio_close(void *user) {
    (void)user;
}

static int soak_audio_pause(void *user, int paused) {
    (void)user;
    (void)paused;
    return 0;
}

static uint32_t soak_audio_queued(void *user) {
    return ((SoakAudioOut *)user)->queued;
}

static int soak_audio_queue(void *user, const void *data, uint32_t bytes) {
    SoakAudioOut *s = (SoakAudioOut *)user;
    (void)data;
    s->queued += bytes;
    s->queue_calls++;
    return 0;
}

/* 10-minute (28,800,000-frame) device-queue soak: a synthetic sink drains one
 * 1024-frame chunk per simulated period while qs_audio_device_pump refills to
 * the watermark; no queue failure or underrun is allowed. */
static void test_audio_device_soak(void) {
    QsAudio au;
    QsMixer mx;
    QsAudioDevice dev;
    SoakAudioOut so;
    QsAudioDeviceBackend be;
    float loop_pcm[128];
    uint32_t i, voice = 0u, chunks = 0u;
    uint64_t drained = 0u;
    const uint32_t chunk_frames = 1024u;
    const uint32_t chunk_bytes = chunk_frames * 4u;

    for (i = 0u; i < 128u; i++) {
        loop_pcm[i] = 0.25f;
    }
    memset(&so, 0, sizeof so);
    be.name = "soak-sink";
    be.open = soak_audio_open;
    be.close = soak_audio_close;
    be.set_paused = soak_audio_pause;
    be.queued_bytes = soak_audio_queued;
    be.queue = soak_audio_queue;
    qs_audio_init(&au, NULL, NULL);
    qs_mixer_init(&mx, QS_MIXER_SAMPLE_RATE);
    qs_audio_attach_mixer(&au, &mx);
    qs_audio_set_av_timing(&au, 48000u, 30u, 1u);
    au.started = 1;
    CHECK(qs_mixer_play_pcm(&mx, loop_pcm, 64u, 1, 1.0f, &voice) == QS_OK);
    qs_audio_device_init(&dev, 48000u, chunk_frames);
    CHECK(qs_audio_device_open(&dev, &be, &so) == QS_OK);
    CHECK(qs_audio_device_pump(&dev, &au, 4u, &chunks) == QS_OK);
    CHECK(chunks == 2u && so.queued == chunk_bytes * 2u);
    while (drained < 28800000u) {
        if (so.queued == 0u) {
            so.underruns++;
        }
        if (so.queued >= chunk_bytes) {
            so.queued -= chunk_bytes;
            drained += chunk_frames;
        }
        chunks = 0u;
        if (qs_audio_device_pump(&dev, &au, 4u, &chunks) != QS_OK) {
            break;
        }
    }
    CHECK(drained == 28800000u);
    CHECK(so.underruns == 0u);
    CHECK(dev.queue_failures == 0u);
    CHECK(dev.chunks_queued >= 28125u);
    CHECK(dev.frames_queued == 28802048u);
    CHECK(qs_audio_clock_frames(&au) == dev.frames_queued);
    CHECK(au.video_frames_due >= 18000u);
    CHECK(so.queued == chunk_bytes * 2u);
    qs_audio_device_close(&dev);
    qs_audio_device_destroy(&dev);
    qs_mixer_destroy(&mx);
    qs_audio_destroy(&au);
}

/* ------------------------------------------------------------------ */
/* Save manager <-> guest VFS bridge                                   */
/* ------------------------------------------------------------------ */

static void test_save_vfs(void) {
    QsSaveManager sm;
    QsVfs vfs;
    char parent[256], root[300];
    uint8_t *data = NULL;
    uint32_t len = 0u;
    static const uint8_t payload[] = {0x10, 0x20, 0x30, 0x40, 0x50};
    const char *path = "/var/mobile/Documents/quarkstar_export.sav";

    snprintf(parent, sizeof parent, "/tmp/qs_phase6_vfs_%d", (int)q6_getpid());
    (void)q6_mkdir(parent);
    snprintf(root, sizeof root, "%s/saves", parent);
    CHECK(qs_save_init(&sm, root, 1u) == QS_OK);
    CHECK(qs_vfs_init(&vfs, NULL, NULL) == QS_OK);
    CHECK(qs_save_write(&sm, 1u, payload, sizeof payload) == QS_OK);
    CHECK(qs_save_export_to_vfs(&sm, 1u, &vfs, path) == QS_OK);
    CHECK(sm.exports == 1u);
    CHECK(qs_vfs_read(&vfs, path, &data, &len) == QS_OK);
    CHECK(data != NULL && len == sizeof payload &&
          memcmp(data, payload, sizeof payload) == 0);
    free(data);
    data = NULL;
    CHECK(qs_save_import_from_vfs(&sm, 2u, &vfs, path) == QS_OK);
    CHECK(sm.imports == 1u);
    CHECK(qs_save_read(&sm, 2u, &data, &len) == QS_OK);
    CHECK(data != NULL && len == sizeof payload &&
          memcmp(data, payload, sizeof payload) == 0);
    free(data);
    CHECK(qs_save_import_from_vfs(&sm, 3u, &vfs,
                                  "/var/mobile/Documents/missing.sav") ==
          QS_ERR_NOT_FOUND);
    CHECK(qs_save_export_to_vfs(&sm, 1u, &vfs, "/../../evil.sav") != QS_OK);
    CHECK(qs_save_export_to_vfs(NULL, 1u, &vfs, path) == QS_ERR_ARG);
    CHECK(qs_save_reset(&sm) == QS_OK);
    qs_vfs_destroy(&vfs);
    qs_save_destroy(&sm);
    (void)q6_rmdir(root);
    (void)q6_rmdir(parent);
}

static void test_save_restart(void) {
    QsSaveManager sm;
    char parent[256], root[300];
    uint8_t *out = NULL;
    uint32_t len = 0u;
    static const uint8_t first[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    static const uint8_t second[] = {0xAA, 0xBB, 0xCC};
    FILE *fp;
    char path[QS_SAVE_PATH_MAX];
    uint32_t i, j;

    snprintf(parent, sizeof parent, "/tmp/qs_phase6_restart_%d",
             (int)q6_getpid());
    (void)q6_mkdir(parent);
    snprintf(root, sizeof root, "%s/saves", parent);
    CHECK(qs_save_init(&sm, root, 3u) == QS_OK);
    CHECK(qs_save_write(&sm, 4u, first, sizeof first) == QS_OK);
    CHECK(qs_save_write(&sm, 4u, second, sizeof second) == QS_OK);
    qs_save_destroy(&sm);

    /* Simulate an app restart: new manager over the same save root. */
    CHECK(qs_save_init(&sm, root, 3u) == QS_OK);
    CHECK(qs_save_read(&sm, 4u, &out, &len) == QS_OK);
    CHECK(out != NULL && len == sizeof second &&
          memcmp(out, second, sizeof second) == 0);
    free(out);
    out = NULL;
    CHECK(qs_save_restore_backup(&sm, 4u, 1u) == QS_OK);
    CHECK(qs_save_read(&sm, 4u, &out, &len) == QS_OK);
    CHECK(out != NULL && len == sizeof first &&
          memcmp(out, first, sizeof first) == 0);
    free(out);
    out = NULL;
    CHECK(qs_save_slot_path(&sm, 4u, 0u, path, sizeof path) == QS_OK);
    fp = fopen(path, "rb");
    CHECK(fp != NULL);
    if (fp != NULL) {
        fclose(fp);
    }
    for (i = 0u; i < QS_SAVE_MAX_SLOTS; i++) {
        for (j = 0u; j <= 3u; j++) {
            if (qs_save_slot_path(&sm, i, j, path, sizeof path) == QS_OK) {
                (void)remove(path);
            }
        }
    }
    qs_save_destroy(&sm);
    (void)q6_rmdir(root);
    (void)q6_rmdir(parent);
}

/* ------------------------------------------------------------------ */
/* GLES shader/tex hooks + audio mixer hook                            */
/* ------------------------------------------------------------------ */

static int call4(QsImportBridge *ib, QsGuestMemory *mem, QsCpu *cpu,
                 const char *name, uint32_t a, uint32_t b, uint32_t c,
                 uint32_t d) {
    qs_cpu_reset(cpu);
    cpu->r[0] = a;
    cpu->r[1] = b;
    cpu->r[2] = c;
    cpu->r[3] = d;
    cpu->r[13] = TEST_SP;
    return qs_import_call(ib, mem, cpu, name, 0u);
}

static void stack_put32(QsGuestMemory *mem, uint32_t off, uint32_t v) {
    (void)qs_mem_write32(mem, TEST_SP + off, v);
}

static void test_gles_audio_hooks(void) {
    static const char gl_names[] =
        "_glCreateShader\0_glShaderSource\0_glCompileShader\0_glGetShaderiv\0"
        "_glGetShaderInfoLog\0_glCreateProgram\0_glAttachShader\0"
        "_glLinkProgram\0_glGetProgramiv\0_glGetProgramInfoLog\0"
        "_glGenTextures\0_glBindTexture\0_glCompressedTexImage2D\0"
        "_glGetError\0_glDeleteTextures";
    static const char vs[] =
        "attribute vec4 p;\nvoid main(){ gl_Position = p; }\n";
    static const char fs[] =
        "precision mediump float;\nvoid main(){ gl_FragColor = vec4(1.0); }\n";
    static const char bad_vs[] = "void main( {";
    static const char audio_names[] =
        "_AudioComponentFindNext\0_AudioComponentInstanceNew\0"
        "_AudioUnitSetProperty\0_AudioUnitInitialize\0_AudioOutputUnitStart\0"
        "_AudioOutputUnitStop";
    QsGuestMemory mem;
    QsHeap heap;
    QsGles g;
    QsImportBridge ib;
    QsCpu cpu;
    QsAudio audio;
    QsMixer mixer;
    uint32_t v = 0u, sh_v = 0u, sh_f = 0u, sh_bad = 0u, prog = 0u, len = 0u;
    uint32_t o = 0u;
    char log[64];
    const char *name;

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x10000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "p6") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);

    /* GLES shader/program diagnostics and compressed decode hook. */
    qs_gles_init(&g, &mem, &heap);
    CHECK(qs_import_init(&ib) == QS_OK);
    CHECK(qs_gles_register_imports(&ib, &g) == QS_OK);
    for (o = 0u; o < sizeof gl_names;) {
        name = gl_names + o;
        CHECK(qs_import_find(&ib, name) >= 0);
        o += (uint32_t)strlen(name) + 1u;
    }
    /* Valid vertex + fragment shaders, attach, link. */
    CHECK(call4(&ib, &mem, &cpu, "_glCreateShader", 0x8B31u, 0, 0, 0) ==
          QS_OK);
    sh_v = cpu.r[0];
    CHECK(call4(&ib, &mem, &cpu, "_glCreateShader", 0x8B30u, 0, 0, 0) ==
          QS_OK);
    sh_f = cpu.r[0];
    CHECK(sh_v != 0u && sh_f != 0u && sh_v != sh_f);
    CHECK(qs_mem_write(&mem, 0x22000u, vs, sizeof vs) == QS_OK);
    CHECK(qs_mem_write32(&mem, 0x22100u, 0x22000u) == QS_OK);
    v = (uint32_t)(sizeof vs - 1u);
    CHECK(qs_mem_write32(&mem, 0x22110u, v) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glShaderSource", sh_v, 1u, 0x22100u,
                0x22110u) == QS_OK);
    CHECK(qs_mem_write(&mem, 0x22200u, fs, sizeof fs) == QS_OK);
    CHECK(qs_mem_write32(&mem, 0x22100u, 0x22200u) == QS_OK);
    v = (uint32_t)(sizeof fs - 1u);
    CHECK(qs_mem_write32(&mem, 0x22110u, v) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glShaderSource", sh_f, 1u, 0x22100u,
                0x22110u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glCompileShader", sh_v, 0, 0, 0) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glCompileShader", sh_f, 0, 0, 0) == QS_OK);
    CHECK(g.shader_compiles == 2u && g.shader_compile_failures == 0u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetShaderiv", sh_v, 0x8B81u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetShaderiv", sh_v, 0x8B84u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);

    /* Invalid shader: compile status 0 and a non-empty info log. */
    CHECK(call4(&ib, &mem, &cpu, "_glCreateShader", 0x8B31u, 0, 0, 0) ==
          QS_OK);
    sh_bad = cpu.r[0];
    CHECK(qs_mem_write(&mem, 0x22300u, bad_vs, sizeof bad_vs) == QS_OK);
    CHECK(qs_mem_write32(&mem, 0x22100u, 0x22300u) == QS_OK);
    v = (uint32_t)(sizeof bad_vs - 1u);
    CHECK(qs_mem_write32(&mem, 0x22110u, v) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glShaderSource", sh_bad, 1u, 0x22100u,
                0x22110u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glCompileShader", sh_bad, 0, 0, 0) ==
          QS_OK);
    CHECK(g.shader_compile_failures == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetShaderiv", sh_bad, 0x8B81u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 0u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetShaderiv", sh_bad, 0x8B84u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v > 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetShaderInfoLog", sh_bad, 64u,
                0x21304u, 0x21400u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21304u, &len) == QS_OK && len > 0u);
    memcpy(log, "", 1u);
    for (o = 0u; o < 63u && o < len; o++) {
        uint32_t ch = 0u;
        CHECK(qs_mem_read8(&mem, 0x21400u + o, &ch) == QS_OK);
        log[o] = (char)ch;
    }
    log[o < 63u ? o : 63u] = '\0';
    CHECK(strstr(log, "preflight") != NULL);

    /* Program with vertex+fragment links; program with only bad shader fails. */
    CHECK(call4(&ib, &mem, &cpu, "_glCreateProgram", 0, 0, 0, 0) == QS_OK);
    prog = cpu.r[0];
    CHECK(call4(&ib, &mem, &cpu, "_glAttachShader", prog, sh_v, 0, 0) ==
          QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glAttachShader", prog, sh_f, 0, 0) ==
          QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glLinkProgram", prog, 0, 0, 0) == QS_OK);
    CHECK(g.program_link_checks == 1u && g.program_link_failures == 0u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", prog, 0x8B82u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", prog, 0x8B84u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramInfoLog", prog, 64u, 0x21304u,
                0x21400u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21304u, &len) == QS_OK && len == 0u);

    CHECK(call4(&ib, &mem, &cpu, "_glCreateProgram", 0, 0, 0, 0) == QS_OK);
    {
        uint32_t prog2 = cpu.r[0];
        CHECK(prog2 != prog);
        CHECK(call4(&ib, &mem, &cpu, "_glAttachShader", prog2, sh_bad, 0, 0) ==
              QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glLinkProgram", prog2, 0, 0, 0) ==
              QS_OK);
        CHECK(g.program_link_failures == 1u);
        CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", prog2, 0x8B82u,
                    0x21300u, 0) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 0u);
        CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", prog2, 0x8B84u,
                    0x21300u, 0) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v > 1u);
        CHECK(call4(&ib, &mem, &cpu, "_glGetProgramInfoLog", prog2, 64u,
                    0x21304u, 0x21400u) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x21304u, &len) == QS_OK && len > 0u);
    }

    /* Compressed texture upload decodes PVRTC1 bytes from guest memory. */
    {
        static const char pvrtc4_in[] = "e4e4e4e400fce083";
        static const char pvrtc4_expect[] =
            "ff0000ff9f5f00ff5f9f00ff00ff00ffff0000ff9f5f00ff5f9f00ff00ff00"
            "ffff0000ff9f5f00ff5f9f00ff00ff00ffff0000ff9f5f00ff5f9f00ff00ff"
            "00ff";
        uint8_t in[8], expect[64];
        int n = from_hex(pvrtc4_in, in, sizeof in);
        CHECK(n == 8);
        n = from_hex(pvrtc4_expect, expect, sizeof expect);
        CHECK(n == 64);
        CHECK(qs_mem_write(&mem, 0x22400u, in, sizeof in) == QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glGenTextures", 1u, 0x21200u, 0, 0) ==
              QS_OK);
        CHECK(qs_mem_read32(&mem, 0x21200u, &v) == QS_OK && v != 0u);
        CHECK(call4(&ib, &mem, &cpu, "_glBindTexture", 0x0DE1u, v, 0, 0) ==
              QS_OK);
        stack_put32(&mem, 0u, 4u);     /* height */
        stack_put32(&mem, 4u, 0u);     /* border */
        stack_put32(&mem, 8u, 8u);     /* imageSize */
        stack_put32(&mem, 12u, 0x22400u); /* data */
        CHECK(call4(&ib, &mem, &cpu, "_glCompressedTexImage2D", 0x0DE1u, 0u,
                    QS_TEX_PVRTC1_4_RGB, 4u) == QS_OK);
        {
            const QsGlTexture *t = qs_gles_find_texture(&g, v);
            CHECK(t != NULL && t->compressed == 1);
            CHECK(t != NULL && t->rgba != NULL && t->rgba_len == 64u);
            CHECK(t != NULL && t->decoded_format == QS_TEX_PVRTC1_4_RGB);
            if (t != NULL && t->rgba != NULL) {
                CHECK(memcmp(t->rgba, expect, 64u) == 0);
            }
        }
        CHECK(g.tex_decode_attempts == 1u && g.tex_decode_ok == 1u);
        CHECK(g.tex_decode_failures == 0u);
        CHECK(g.texture_cache.misses == 1u && g.texture_cache.entry_count == 1u);
        CHECK(g.texture_cache_stores == 1u);
        /* Re-upload the same compressed bytes: decoded cache hit. */
        CHECK(call4(&ib, &mem, &cpu, "_glBindTexture", 0x0DE1u, v, 0, 0) ==
              QS_OK);
        stack_put32(&mem, 0u, 4u);
        stack_put32(&mem, 4u, 0u);
        stack_put32(&mem, 8u, 8u);
        stack_put32(&mem, 12u, 0x22400u);
        CHECK(call4(&ib, &mem, &cpu, "_glCompressedTexImage2D", 0x0DE1u, 0u,
                    QS_TEX_PVRTC1_4_RGB, 4u) == QS_OK);
        CHECK(g.tex_decode_attempts == 2u && g.tex_decode_ok == 2u);
        CHECK(g.tex_decode_failures == 0u && g.texture_cache_hits == 1u);
        CHECK(g.texture_cache.entry_count == 1u);
        {
            const QsGlTexture *t2 = qs_gles_find_texture(&g, v);
            CHECK(t2 != NULL && t2->rgba != NULL &&
                  memcmp(t2->rgba, expect, 64u) == 0);
        }
        CHECK(call4(&ib, &mem, &cpu, "_glGetError", 0, 0, 0, 0) == QS_OK);
        CHECK(cpu.r[0] == 0u);
        CHECK(call4(&ib, &mem, &cpu, "_glDeleteTextures", 1u, 0x21200u, 0, 0) ==
              QS_OK);
    }
    qs_gles_destroy(&g);
    qs_import_destroy(&ib);

    /* Audio hook: attach mixer, start output unit, render + A/V clock. */
    qs_mixer_init(&mixer, QS_MIXER_SAMPLE_RATE);
    qs_audio_init(&audio, &mem, &heap);
    qs_audio_attach_mixer(&audio, &mixer);
    CHECK(qs_import_init(&ib) == QS_OK);
    CHECK(qs_audio_register_imports(&ib, &audio) == QS_OK);
    for (o = 0u; o < sizeof audio_names;) {
        name = audio_names + o;
        CHECK(qs_import_find(&ib, name) >= 0);
        o += (uint32_t)strlen(name) + 1u;
    }
    {
        uint32_t comp = 0u, unit = 0u, out_unit = 0u, due = 0u;
        float pcm_frames[960];
        float out[3204];
        uint32_t vi = 0u, k;

        for (k = 0u; k < 960u; k++) {
            pcm_frames[k] = 0.25f;
        }
        CHECK(call4(&ib, &mem, &cpu, "_AudioComponentFindNext", 0u, 0u, 0, 0) ==
              QS_OK);
        comp = cpu.r[0];
        CHECK(comp != 0u);
        CHECK(qs_mem_write32(&mem, 0x20500u, comp) == QS_OK);
        CHECK(qs_mem_write32(&mem, 0x20504u, 0u) == QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_AudioComponentInstanceNew", comp,
                    0x20504u, 0u, 0u) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x20504u, &out_unit) == QS_OK);
        unit = out_unit;
        CHECK(unit != 0u);
        CHECK(qs_mem_write32(&mem, 0x20400u, 0x9001u) == QS_OK);
        CHECK(qs_mem_write32(&mem, 0x20404u, 0u) == QS_OK);
        stack_put32(&mem, 0u, 0x20400u);
        stack_put32(&mem, 4u, 8u);
        CHECK(call4(&ib, &mem, &cpu, "_AudioUnitSetProperty", unit, 23u, 0u,
                    0u) == QS_OK);
        CHECK(audio.render_callback == 0x9001u);
        CHECK(call4(&ib, &mem, &cpu, "_AudioUnitInitialize", unit, 0, 0, 0) ==
              QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_AudioOutputUnitStart", unit, 0, 0, 0) ==
              QS_OK);
        CHECK(audio.started == 1);
        /* Stack args for _AudioUnitSetProperty are consumed; later render
         * calls do not rely on the guest stack. */
        CHECK(qs_mixer_play_pcm(&mixer, pcm_frames, 240u, 1, 1.0f, &vi) ==
              QS_OK);
        memset(out, 0, sizeof out);
        CHECK(qs_audio_render(&audio, out, 16u, &due) == QS_OK);
        CHECK(due == 0u);
        CHECK(approx(out[0], 0.25f, 0.001f));
        CHECK(audio.rendered_audio_frames == 16u);
        CHECK(qs_audio_clock_frames(&audio) == 16u);
        /* Advance to 1600 frames: one 30 fps video frame due. */
        CHECK(qs_audio_render(&audio, out, 1584u, &due) == QS_OK);
        CHECK(due == 1u);
        CHECK(audio.video_frames_due == 1u);
        CHECK(qs_audio_clock_frames(&audio) == 1600u);
        /* Paused audio unit renders silence and does not advance the clock. */
        qs_audio_set_paused(&audio, 1);
        memset(out, 0, sizeof out);
        CHECK(qs_audio_render(&audio, out, 16u, &due) == QS_OK);
        CHECK(due == 0u && out[0] == 0.0f && out[1] == 0.0f);
        CHECK(qs_audio_clock_frames(&audio) == 1600u);
        qs_audio_set_paused(&audio, 0);
        qs_audio_set_av_timing(&audio, 48000u, 30000u, 1001u);
        /* At 30000/1001 fps 1602 audio frames reach the first video frame. */
        CHECK(qs_audio_render(&audio, out, 1602u, &due) == QS_OK);
        CHECK(due == 1u);
        CHECK(call4(&ib, &mem, &cpu, "_AudioOutputUnitStop", unit, 0, 0, 0) ==
              QS_OK);
        CHECK(audio.started == 0);
        CHECK(qs_audio_render(&audio, out, 16u, &due) == QS_OK);
        CHECK(due == 0u && audio.clock_paused == 0);
        CHECK(qs_audio_render(&audio, NULL, 16u, &due) == QS_ERR_ARG);
    }
    qs_audio_destroy(&audio);
    qs_mixer_destroy(&mixer);
    qs_import_destroy(&ib);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
}

int main(void) {
    test_textures();
    test_shaders();
    test_saves();
    test_adapt();
    test_adapt_each_check();
    test_input();
    test_mixer();
    test_media();
    test_texture_cache();
    test_hooks();
    test_angle();
    test_angle_window();
    test_media_backend();
    test_audio_device();
    test_audio_soak();
    test_audio_device_soak();
    test_save_vfs();
    test_save_restart();
    test_gles_audio_hooks();
    printf("qs_phase6_tests: %d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
