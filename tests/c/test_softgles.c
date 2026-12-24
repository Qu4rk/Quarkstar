/* Synthetic tests for the software GLES 2.0 backend (qs_glsl + qs_softgles):
 * GLSL ES subset link/uniform/attrib tables, CPU rasterization of a textured
 * and a uniform-colored triangle, clear/scissor, depth test, FBO readback and
 * client/VBO/indexed attribute arrays. No game data: synthetic shaders,
 * vertices and colors only. */
#include "qs_gles.h"
#include "qs_softgles.h"

#include <stdio.h>
#include <string.h>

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

static int call6(QsImportBridge *ib, QsGuestMemory *mem, QsCpu *cpu,
                 const char *name, uint32_t a, uint32_t b, uint32_t c,
                 uint32_t d, uint32_t e, uint32_t f) {
    qs_mem_write32(mem, TEST_SP, e);
    qs_mem_write32(mem, TEST_SP + 4u, f);
    return call4(ib, mem, cpu, name, a, b, c, d);
}

static uint32_t make_shader(QsImportBridge *ib, QsGuestMemory *mem, QsCpu *cpu,
                            uint32_t type, const char *src, uint32_t va) {
    uint32_t len = (uint32_t)strlen(src);
    (void)call4(ib, mem, cpu, "_glCreateShader", type, 0, 0, 0);
    {
        uint32_t sh = cpu->r[0];
        qs_mem_write(mem, va, src, len + 1u);
        qs_mem_write32(mem, va + 0x100u, va);
        qs_mem_write32(mem, va + 0x110u, len);
        (void)call4(ib, mem, cpu, "_glShaderSource", sh, 1u, va + 0x100u,
                    va + 0x110u);
        (void)call4(ib, mem, cpu, "_glCompileShader", sh, 0, 0, 0);
        return sh;
    }
}

static int pixel_is(const uint8_t *p, uint32_t w, uint32_t x, uint32_t y,
                    uint8_t r, uint8_t g, uint8_t b, uint8_t a, int tol) {
    const uint8_t *px = p + ((size_t)y * w + x) * 4u;
    int dr = (int)px[0] - (int)r;
    int dg = (int)px[1] - (int)g;
    int db = (int)px[2] - (int)b;
    int da = (int)px[3] - (int)a;
    if (dr < 0) dr = -dr;
    if (dg < 0) dg = -dg;
    if (db < 0) db = -db;
    if (da < 0) da = -da;
    return dr <= tol && dg <= tol && db <= tol && da <= tol;
}

static void put_float(QsGuestMemory *mem, uint32_t va, float f) {
    uint32_t bits = 0u;
    memcpy(&bits, &f, sizeof bits);
    (void)qs_mem_write32(mem, va, bits);
}

static void test_glsl_basics(void) {
    static const char vs[] =
        "attribute vec4 a_position;\n"
        "attribute vec2 a_uv;\n"
        "uniform mat4 u_mvp;\n"
        "uniform vec4 u_offset;\n"
        "varying vec2 v_uv;\n"
        "varying vec4 v_col;\n"
        "void main(){\n"
        "  v_uv = a_uv;\n"
        "  v_col = u_offset;\n"
        "  gl_Position = u_mvp * a_position + u_offset;\n"
        "}\n";
    static const char fs[] =
        "precision mediump float;\n"
        "uniform sampler2D u_tex;\n"
        "uniform vec4 u_tint;\n"
        "varying vec2 v_uv;\n"
        "varying vec4 v_col;\n"
        "void main(){\n"
        "  vec4 t = texture2D(u_tex, v_uv);\n"
        "  gl_FragColor = t * u_tint * v_col;\n"
        "}\n";
    QsGlslProgram *p;
    char log[QS_GLSL_LOG_MAX];
    uint32_t log_len = 0u;
    p = qs_glsl_link(vs, (uint32_t)strlen(vs), fs, (uint32_t)strlen(fs), log,
                     sizeof log, &log_len);
    CHECK(p != NULL);
    if (p == NULL) {
        fprintf(stderr, "glsl log: %s\n", log);
        return;
    }
    CHECK(qs_glsl_uniform_count(p) == 4u);
    CHECK(qs_glsl_attrib_count(p) == 2u);
    CHECK(qs_glsl_uniform_index(p, "u_mvp") >= 0);
    CHECK(qs_glsl_uniform_index(p, "u_tex") >= 0);
    CHECK(qs_glsl_uniform_index(p, "u_tint") >= 0);
    CHECK(qs_glsl_uniform_index(p, "missing") < 0);
    CHECK(qs_glsl_attrib_index(p, "a_position") == 0);
    CHECK(qs_glsl_attrib_index(p, "a_uv") == 1);
    CHECK(qs_glsl_attrib_index(p, "missing") < 0);
    CHECK(qs_glsl_varying_count(p) == 2u);
    qs_glsl_destroy(p);
    /* Garbage source must fail to link with a diagnostic, not crash. */
    p = qs_glsl_link("void main( {", 12u, fs, (uint32_t)strlen(fs), log,
                     sizeof log, &log_len);
    CHECK(p == NULL);
    CHECK(log_len > 0u && log[0] != '\0');
    /* Fragment shader without main fails. */
    p = qs_glsl_link(vs, (uint32_t)strlen(vs), "precision mediump float;\n",
                     27u, log, sizeof log, &log_len);
    CHECK(p == NULL);
}

static int nearf(float a, float b) {
    float d = a > b ? a - b : b - a;
    return d < 0.002f;
}

static int sample_fixed_texture(void *ctx, int unit, float u, float v,
                                float out_rgba[4]) {
    (void)ctx;
    (void)unit;
    (void)u;
    (void)v;
    out_rgba[0] = 0.2f;
    out_rgba[1] = 0.4f;
    out_rgba[2] = 0.6f;
    out_rgba[3] = 0.8f;
    return 0;
}

static void test_glsl_preprocessor_and_syntax(void) {
    static const char vs[] =
        "#define GLITCH_OPENGLES_2\n"
        "#define TEXTURE_2D 0\n"
        "#define TEXTURE_3D 1\n"
        "#ifndef TEXTURE_TYPE\n"
        "#  define TEXTURE_TYPE TEXTURE_2D\n"
        "#endif\n"
        "#if TEXTURE_TYPE == TEXTURE_3D\n"
        "attribute vec3 wrong_branch_attribute;\n"
        "#elif GL_ES && TEXTURE_TYPE == TEXTURE_2D\n"
        "attribute highp vec2 TexCoord0;\n"
        "#else\n"
        "#error unreachable branch\n"
        "#endif\n"
        "attribute highp vec4 Vertex;\n"
        "#define EMPTY(x)\n"
        "attribute vec4 Position EMPTY(: POSITION);\n"
        "#define SCALE 2.0\n"
        "#define ADD(a, b) ((a) + (b))\n"
        "#define TEMP 1\n"
        "#undef TEMP\n"
        "#if 0\n"
        "this line is ignored even though it is not valid glsl ; ; ;\n"
        "#endif\n"
        "#if defined(TEMP) || !defined(GL_ES) || __VERSION__ != 100\n"
        "#error preprocessor condition evaluation failed\n"
        "#endif\n"
        "#if GL_ES && __VERSION__ == 100 && defined(TEXTURE_TYPE)\n"
        "uniform float u_mode;\n"
        "#endif\n"
        "varying vec2 v_uv;\n"
        "void main() {\n"
        "  v_uv = TexCoord0 * SCALE;\n"
        "  gl_Position = Vertex * SCALE + Position * 0.0 + vec4(ADD(u_mode, 0.0));\n"
        "}\n";
    static const char fs[] =
        "precision mediump float;\n"
        "#define SQUARE(x) ((x) * (x))\n"
        "uniform sampler2D tex;\n"
        "uniform ivec2 comp;\n"
        "varying vec2 v_uv;\n"
        "varying vec3 unused_only_in_fragment;\n"
        "void main() {\n"
        "  float sum = 0.0;\n"
        "  for (mediump float i = 1.0; i <= 3.0; i++) {\n"
        "    sum = sum + SQUARE(i);\n"
        "  }\n"
        "  vec4 texel = texture2D(tex, v_uv);\n"
        "  vec2 picked = vec2(texel[comp.x], texel[comp.y]);\n"
        "  gl_FragColor = vec4(picked * 0.25, sum, 1.0);\n"
        "}\n";
    QsGlslProgram *p;
    char log[QS_GLSL_LOG_MAX];
    uint32_t log_len = 0u;
    int idx_uv, idx_vertex, idx_pos, idx_mode, idx_tex, idx_comp;
    float attribs[48];
    float uniforms[3 * 16];
    float varyings[8];
    float pos[4];
    float rgba[4];
    float frag_coord[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    QsGlslExec ex;
    p = qs_glsl_link(vs, (uint32_t)strlen(vs), fs, (uint32_t)strlen(fs), log,
                     sizeof log, &log_len);
    CHECK(p != NULL);
    if (p == NULL) {
        fprintf(stderr, "preprocessor glsl log: %s\n", log);
        return;
    }
    CHECK(qs_glsl_attrib_count(p) == 3u);
    idx_uv = qs_glsl_attrib_index(p, "TexCoord0");
    idx_vertex = qs_glsl_attrib_index(p, "Vertex");
    idx_pos = qs_glsl_attrib_index(p, "Position");
    CHECK(idx_uv >= 0 && idx_vertex >= 0 && idx_pos >= 0);
    CHECK(qs_glsl_attrib_index(p, "wrong_branch_attribute") < 0);
    CHECK(qs_glsl_uniform_count(p) == 3u);
    idx_mode = qs_glsl_uniform_index(p, "u_mode");
    idx_tex = qs_glsl_uniform_index(p, "tex");
    idx_comp = qs_glsl_uniform_index(p, "comp");
    CHECK(idx_mode >= 0 && idx_tex >= 0 && idx_comp >= 0);
    CHECK(qs_glsl_varying_count(p) == 2u);
    memset(attribs, 0, sizeof attribs);
    memset(uniforms, 0, sizeof uniforms);
    memset(varyings, 0, sizeof varyings);
    attribs[idx_uv * 4 + 0] = 0.5f;
    attribs[idx_uv * 4 + 1] = 1.0f;
    attribs[idx_vertex * 4 + 0] = 1.0f;
    attribs[idx_vertex * 4 + 1] = 2.0f;
    attribs[idx_vertex * 4 + 2] = 3.0f;
    attribs[idx_vertex * 4 + 3] = 1.0f;
    attribs[idx_pos * 4 + 0] = 4.0f;
    attribs[idx_pos * 4 + 1] = 5.0f;
    attribs[idx_pos * 4 + 2] = 6.0f;
    attribs[idx_pos * 4 + 3] = 1.0f;
    uniforms[idx_mode * 16 + 0] = 3.0f;
    uniforms[idx_comp * 16 + 0] = 2.0f;
    uniforms[idx_comp * 16 + 1] = 3.0f;
    memset(&ex, 0, sizeof ex);
    ex.uniform_values = uniforms;
    ex.attrib_values = attribs;
    ex.varyings = varyings;
    ex.sample_texture = sample_fixed_texture;
    ex.texture_ctx = NULL;
    CHECK(qs_glsl_run_vertex(p, &ex, pos) == 0);
    CHECK(nearf(pos[0], 5.0f));
    CHECK(nearf(pos[1], 7.0f));
    CHECK(nearf(pos[2], 9.0f));
    CHECK(nearf(pos[3], 5.0f));
    CHECK(nearf(varyings[0], 1.0f));
    CHECK(nearf(varyings[1], 2.0f));
    varyings[0] = 0.25f;
    varyings[1] = 0.75f;
    CHECK(qs_glsl_run_fragment(p, &ex, varyings, frag_coord, rgba) == 0);
    CHECK(nearf(rgba[0], 0.15f));
    CHECK(nearf(rgba[1], 0.2f));
    CHECK(nearf(rgba[2], 14.0f));
    CHECK(nearf(rgba[3], 1.0f));
    qs_glsl_destroy(p);
    /* An active #error is a preprocessor failure with a diagnostic. */
    {
        static const char bad_vs[] =
            "#if 1\n#error stop here\n#endif\nvoid main(){}\n";
        p = qs_glsl_link(bad_vs, (uint32_t)strlen(bad_vs), fs,
                         (uint32_t)strlen(fs), log, sizeof log, &log_len);
        CHECK(p == NULL);
        CHECK(strstr(log, "#error") != NULL);
    }
    /* Unterminated conditional block is rejected. */
    {
        static const char bad_vs2[] = "#if 1\nvoid main(){}\n";
        p = qs_glsl_link(bad_vs2, (uint32_t)strlen(bad_vs2), fs,
                         (uint32_t)strlen(fs), log, sizeof log, &log_len);
        CHECK(p == NULL);
    }
    /* samplerCube / textureCube parse, link and sample. */
    {
        static const char cvs[] =
            "attribute vec3 Pos;\n"
            "varying vec3 v_dir;\n"
            "void main(){ v_dir = Pos; gl_Position = vec4(Pos, 1.0); }\n";
        static const char cfs[] =
            "precision mediump float;\n"
            "uniform samplerCube cube;\n"
            "varying vec3 v_dir;\n"
            "void main(){ gl_FragColor = textureCube(cube, v_dir); }\n";
        QsGlslProgram *cp = qs_glsl_link(cvs, (uint32_t)strlen(cvs), cfs,
                                         (uint32_t)strlen(cfs), log,
                                         sizeof log, &log_len);
        CHECK(cp != NULL);
        if (cp != NULL) {
            float atv[12] = {0.0f, 0.0f, 1.0f, 0.0f};
            float unv[16];
            float vv[8];
            float fc[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            float out[4];
            memset(unv, 0, sizeof unv);
            memset(vv, 0, sizeof vv);
            memset(&ex, 0, sizeof ex);
            ex.uniform_values = unv;
            ex.attrib_values = atv;
            ex.varyings = vv;
            ex.sample_texture = sample_fixed_texture;
            CHECK(qs_glsl_run_vertex(cp, &ex, out) == 0);
            vv[0] = 0.0f;
            vv[1] = 0.0f;
            vv[2] = 1.0f;
            CHECK(qs_glsl_run_fragment(cp, &ex, vv, fc, out) == 0);
            CHECK(nearf(out[0], 0.2f));
            CHECK(nearf(out[1], 0.4f));
            CHECK(nearf(out[2], 0.6f));
            CHECK(nearf(out[3], 0.8f));
            qs_glsl_destroy(cp);
        }
    }
}

static void test_clear_and_scissor(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsGles g;
    const uint8_t *px;
    uint32_t w = 0u, h = 0u;
    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    qs_gles_init(&g, &mem, &heap);
    CHECK(qs_gles_soft_init(&g, 8u, 8u) == QS_OK);
    g.clear_color[0] = 1.0f;
    g.clear_color[1] = 0.0f;
    g.clear_color[2] = 0.0f;
    g.clear_color[3] = 1.0f;
    CHECK(qs_gles_soft_clear(&g, 0x4000u) == QS_OK);
    px = qs_gles_default_pixels(&g, &w, &h);
    CHECK(px != NULL && w == 8u && h == 8u);
    if (px != NULL) {
        CHECK(pixel_is(px, 8u, 0u, 0u, 255, 0, 0, 255, 1));
        CHECK(pixel_is(px, 8u, 7u, 7u, 255, 0, 0, 255, 1));
    }
    /* Scissor clear only touches the scissor rectangle. */
    g.clear_color[0] = 0.0f;
    g.clear_color[1] = 1.0f;
    g.scissor[0] = 2;
    g.scissor[1] = 2;
    g.scissor[2] = 2;
    g.scissor[3] = 2;
    g.enabled[0] = 0x0C11u;
    g.enabled_count = 1u;
    CHECK(qs_gles_soft_clear(&g, 0x4000u) == QS_OK);
    px = qs_gles_default_pixels(&g, &w, &h);
    CHECK(pixel_is(px, 8u, 2u, 2u, 0, 255, 0, 255, 1));
    CHECK(pixel_is(px, 8u, 3u, 3u, 0, 255, 0, 255, 1));
    CHECK(pixel_is(px, 8u, 4u, 4u, 255, 0, 0, 255, 1));
    CHECK(pixel_is(px, 8u, 0u, 0u, 255, 0, 0, 255, 1));
    qs_gles_soft_destroy(&g);
    qs_gles_destroy(&g);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
}

static void test_draw_arrays_and_elements(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsGles g;
    QsImportBridge ib;
    QsCpu cpu;
    static const char vs[] =
        "attribute vec4 a_position;\n"
        "uniform vec4 u_offset;\n"
        "void main(){ gl_Position = a_position + u_offset; }\n";
    static const char fs[] =
        "precision mediump float;\n"
        "uniform vec4 u_color;\n"
        "void main(){ gl_FragColor = u_color; }\n";
    uint32_t sh_v, sh_f, prog, loc_color, loc_offset, loc_attr, v = 0u;
    const uint8_t *px;
    uint32_t w = 0u, h = 0u;
    float tri[9]; /* 3 vertices x (x,y,z) packed in 4-float stride below */
    uint32_t i;
    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x10000u, 0x30000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "sg") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    qs_gles_init(&g, &mem, &heap);
    CHECK(qs_gles_soft_init(&g, 16u, 16u) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x10000u, 0x30000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "sg") == QS_OK);
    CHECK(qs_import_init(&ib) == QS_OK);
    CHECK(qs_gles_register_imports(&ib, &g) == QS_OK);
    qs_cpu_reset(&cpu);

    sh_v = make_shader(&ib, &mem, &cpu, 0x8B31u, vs, 0x10000u);
    sh_f = make_shader(&ib, &mem, &cpu, 0x8B30u, fs, 0x11000u);
    CHECK(call4(&ib, &mem, &cpu, "_glCreateProgram", 0, 0, 0, 0) == QS_OK);
    prog = cpu.r[0];
    CHECK(call4(&ib, &mem, &cpu, "_glAttachShader", prog, sh_v, 0, 0) ==
          QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glAttachShader", prog, sh_f, 0, 0) ==
          QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glLinkProgram", prog, 0, 0, 0) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", prog, 0x8B82u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glUseProgram", prog, 0, 0, 0) == QS_OK);
    qs_mem_write(&mem, 0x22000u, "a_position", 11u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetAttribLocation", prog, 0x22000u, 0,
                0) == QS_OK);
    loc_attr = cpu.r[0];
    CHECK(loc_attr == 0u);
    qs_mem_write(&mem, 0x22000u, "u_color", 8u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetUniformLocation", prog, 0x22000u, 0,
                0) == QS_OK);
    loc_color = cpu.r[0];
    qs_mem_write(&mem, 0x22000u, "u_offset", 9u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetUniformLocation", prog, 0x22000u, 0,
                0) == QS_OK);
    loc_offset = cpu.r[0];
    CHECK(loc_color != 0xFFFFFFFFu && loc_offset != 0xFFFFFFFFu);

    /* Set u_color = green and u_offset = 0 through glUniform4fv. */
    put_float(&mem, 0x23000u, 0.0f);
    put_float(&mem, 0x23004u, 1.0f);
    put_float(&mem, 0x23008u, 0.0f);
    put_float(&mem, 0x2300Cu, 1.0f);
    CHECK(call4(&ib, &mem, &cpu, "_glUniform4fv", loc_color, 1u, 0x23000u, 0) ==
          QS_OK);
    put_float(&mem, 0x23010u, 0.0f);
    put_float(&mem, 0x23014u, 0.0f);
    put_float(&mem, 0x23018u, 0.0f);
    put_float(&mem, 0x2301Cu, 0.0f);
    CHECK(call4(&ib, &mem, &cpu, "_glUniform4fv", loc_offset, 1u, 0x23010u,
                0) == QS_OK);

    /* One big triangle covering the viewport: positions in guest memory. */
    {
        float verts[12] = {-1.0f, -1.0f, 0.0f, 1.0f,
                           3.0f,  -1.0f, 0.0f, 1.0f,
                           -1.0f, 3.0f,  0.0f, 1.0f};
        for (i = 0u; i < 12u; i++) {
            put_float(&mem, 0x24000u + i * 4u, verts[i]);
        }
    }
    (void)tri;
    CHECK(call4(&ib, &mem, &cpu, "_glEnableVertexAttribArray", loc_attr, 0, 0,
                0) == QS_OK);
    CHECK(call6(&ib, &mem, &cpu, "_glVertexAttribPointer", loc_attr, 4u,
                0x1406u, 0u, 0u, 0x24000u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glDrawArrays", 0x0004u, 0u, 3u, 0) ==
          QS_OK);
    CHECK(qs_gles_soft_draws(&g) == 1u);
    CHECK(qs_gles_soft_vertices(&g) == 3u);
    px = qs_gles_default_pixels(&g, &w, &h);
    CHECK(px != NULL && w == 16u && h == 16u);
    if (px != NULL) {
        CHECK(pixel_is(px, 16u, 8u, 8u, 0, 255, 0, 255, 2));
        CHECK(pixel_is(px, 16u, 0u, 0u, 0, 255, 0, 255, 2));
        CHECK(pixel_is(px, 16u, 15u, 15u, 0, 255, 0, 255, 2));
    }
    /* Uniform offset shifts the triangle; only the top-right stays covered. */
    put_float(&mem, 0x23010u, 1.0f);
    CHECK(call4(&ib, &mem, &cpu, "_glUniform4fv", loc_offset, 1u, 0x23010u,
                0) == QS_OK);
    g.clear_color[0] = 0.0f;
    g.clear_color[1] = 0.0f;
    g.clear_color[2] = 1.0f;
    g.clear_color[3] = 1.0f;
    CHECK(qs_gles_soft_clear(&g, 0x4000u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glDrawArrays", 0x0004u, 0u, 3u, 0) ==
          QS_OK);
    px = qs_gles_default_pixels(&g, &w, &h);
    if (px != NULL) {
        CHECK(pixel_is(px, 16u, 0u, 0u, 0, 0, 255, 255, 2));
        CHECK(pixel_is(px, 16u, 15u, 15u, 0, 255, 0, 255, 2));
    }

    /* Indexed drawing from a VBO + element buffer. */
    {
        uint16_t idx[3] = {0u, 1u, 2u};
        uint32_t buf = 0u, ebuf = 0u;
        put_float(&mem, 0x23010u, 0.0f);
        CHECK(call4(&ib, &mem, &cpu, "_glUniform4fv", loc_offset, 1u, 0x23010u,
                    0) == QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glGenBuffers", 1u, 0x23100u, 0, 0) ==
              QS_OK);
        CHECK(qs_mem_read32(&mem, 0x23100u, &buf) == QS_OK && buf != 0u);
        CHECK(call4(&ib, &mem, &cpu, "_glBindBuffer", 0x8892u, buf, 0, 0) ==
              QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glBufferData", 0x8892u, 48u, 0x24000u,
                    0x88E4u) == QS_OK);
        CHECK(call6(&ib, &mem, &cpu, "_glVertexAttribPointer", loc_attr, 4u,
                    0x1406u, 0u, 16u, 0u) == QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glGenBuffers", 1u, 0x23104u, 0, 0) ==
              QS_OK);
        CHECK(qs_mem_read32(&mem, 0x23104u, &ebuf) == QS_OK && ebuf != 0u);
        CHECK(call4(&ib, &mem, &cpu, "_glBindBuffer", 0x8893u, ebuf, 0, 0) ==
              QS_OK);
        qs_mem_write(&mem, 0x24100u, idx, sizeof idx);
        CHECK(call4(&ib, &mem, &cpu, "_glBufferData", 0x8893u, 6u, 0x24100u,
                    0x88E5u) == QS_OK);
        g.clear_color[2] = 0.0f;
        g.clear_color[0] = 1.0f;
        CHECK(qs_gles_soft_clear(&g, 0x4000u) == QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glDrawElements", 0x0004u, 3u, 0x1403u,
                    0u) == QS_OK);
        CHECK(qs_gles_soft_draws(&g) == 3u);
        px = qs_gles_default_pixels(&g, &w, &h);
        if (px != NULL) {
            CHECK(pixel_is(px, 16u, 8u, 8u, 0, 255, 0, 255, 2));
        }
    }

    /* Depth test: a farther red triangle does not overwrite a nearer green. */
    {
        float near_v[12] = {-1.0f, -1.0f, -1.0f, 1.0f,
                            3.0f,  -1.0f, -1.0f, 1.0f,
                            -1.0f, 3.0f,  -1.0f, 1.0f};
        float far_v[12] = {-1.0f, -1.0f, 1.0f, 1.0f,
                           3.0f,  -1.0f, 1.0f, 1.0f,
                           -1.0f, 3.0f,  1.0f, 1.0f};
        for (i = 0u; i < 12u; i++) {
            put_float(&mem, 0x24200u + i * 4u, near_v[i]);
        }
        CHECK(call4(&ib, &mem, &cpu, "_glBindBuffer", 0x8892u, 0u, 0, 0) ==
              QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glBindBuffer", 0x8893u, 0u, 0, 0) ==
              QS_OK);
        g.clear_color[2] = 0.0f;
        CHECK(qs_gles_soft_clear(&g, 0x4200u) == QS_OK);
        g.enabled[0] = 0x0B71u;
        g.enabled_count = 1u;
        g.depth_func = 0x0201u;
        g.depth_mask = 1;
        CHECK(call4(&ib, &mem, &cpu, "_glUniform4fv", loc_color, 1u, 0x23000u,
                    0) == QS_OK);
        CHECK(call6(&ib, &mem, &cpu, "_glVertexAttribPointer", loc_attr, 4u,
                    0x1406u, 0u, 0u, 0x24200u) == QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glDrawArrays", 0x0004u, 0u, 3u, 0) ==
              QS_OK);
        for (i = 0u; i < 12u; i++) {
            put_float(&mem, 0x24300u + i * 4u, far_v[i]);
        }
        put_float(&mem, 0x23000u, 1.0f);
        put_float(&mem, 0x23004u, 0.0f);
        put_float(&mem, 0x23008u, 0.0f);
        CHECK(call4(&ib, &mem, &cpu, "_glUniform4fv", loc_color, 1u, 0x23000u,
                    0) == QS_OK);
        CHECK(call6(&ib, &mem, &cpu, "_glVertexAttribPointer", loc_attr, 4u,
                    0x1406u, 0u, 0u, 0x24300u) == QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glDrawArrays", 0x0004u, 0u, 3u, 0) ==
              QS_OK);
        px = qs_gles_default_pixels(&g, &w, &h);
        if (px != NULL) {
            CHECK(pixel_is(px, 16u, 8u, 8u, 0, 255, 0, 255, 2));
        }
    }

    /* Present counter and resize preserve the backend. */
    CHECK(qs_gles_present(&g) == QS_OK);
    CHECK(qs_gles_soft_presents(&g) == 1u);
    CHECK(qs_gles_soft_resize(&g, 8u, 8u) == QS_OK);
    px = qs_gles_default_pixels(&g, &w, &h);
    CHECK(px != NULL && w == 8u && h == 8u);

    qs_gles_soft_destroy(&g);
    qs_gles_destroy(&g);
    qs_import_destroy(&ib);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
}

static void test_textured_quad(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsGles g;
    QsImportBridge ib;
    QsCpu cpu;
    static const char vs[] =
        "attribute vec4 a_position;\n"
        "attribute vec2 a_uv;\n"
        "varying vec2 v_uv;\n"
        "void main(){ v_uv = a_uv; gl_Position = a_position; }\n";
    static const char fs[] =
        "precision mediump float;\n"
        "uniform sampler2D u_tex;\n"
        "varying vec2 v_uv;\n"
        "void main(){ gl_FragColor = texture2D(u_tex, v_uv); }\n";
    uint32_t sh_v, sh_f, prog, loc_uv = 0u, loc_tex = 0u, v = 0u, tex = 0u;
    const uint8_t *px;
    uint32_t w = 0u, h = 0u, i;
    float quad[24];
    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x10000u, 0x30000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "sg") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    qs_gles_init(&g, &mem, &heap);
    CHECK(qs_gles_soft_init(&g, 8u, 8u) == QS_OK);
    CHECK(qs_import_init(&ib) == QS_OK);
    CHECK(qs_gles_register_imports(&ib, &g) == QS_OK);
    qs_cpu_reset(&cpu);
    sh_v = make_shader(&ib, &mem, &cpu, 0x8B31u, vs, 0x10000u);
    sh_f = make_shader(&ib, &mem, &cpu, 0x8B30u, fs, 0x11000u);
    CHECK(call4(&ib, &mem, &cpu, "_glCreateProgram", 0, 0, 0, 0) == QS_OK);
    prog = cpu.r[0];
    CHECK(call4(&ib, &mem, &cpu, "_glAttachShader", prog, sh_v, 0, 0) ==
          QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glAttachShader", prog, sh_f, 0, 0) ==
          QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glLinkProgram", prog, 0, 0, 0) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", prog, 0x8B82u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glUseProgram", prog, 0, 0, 0) == QS_OK);
    qs_mem_write(&mem, 0x22000u, "a_uv", 5u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetAttribLocation", prog, 0x22000u, 0,
                0) == QS_OK);
    loc_uv = cpu.r[0];
    CHECK(loc_uv == 1u);
    qs_mem_write(&mem, 0x22000u, "u_tex", 6u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetUniformLocation", prog, 0x22000u, 0,
                0) == QS_OK);
    loc_tex = cpu.r[0];
    CHECK(call4(&ib, &mem, &cpu, "_glUniform1i", loc_tex, 0u, 0, 0) == QS_OK);
    /* 2x2 texture: red, green / blue, white RGBA8888. */
    {
        uint8_t pixels[16] = {255, 0, 0, 255, 0, 255, 0, 255,
                              0, 0, 255, 255, 255, 255, 255, 255};
        qs_mem_write(&mem, 0x25000u, pixels, sizeof pixels);
    }
    CHECK(call4(&ib, &mem, &cpu, "_glGenTextures", 1u, 0x25100u, 0, 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, 0x25100u, &tex) == QS_OK && tex != 0u);
    CHECK(call4(&ib, &mem, &cpu, "_glActiveTexture", 0x84C0u, 0, 0, 0) ==
          QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glBindTexture", 0x0DE1u, tex, 0, 0) ==
          QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glTexImage2D", 0x0DE1u, 0u, 0x1908u,
                2u) == QS_OK);
    {
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0x0DE1u;
        cpu.r[1] = 0u;
        cpu.r[2] = 0x1908u;
        cpu.r[3] = 2u;
        qs_mem_write32(&mem, TEST_SP, 2u);
        qs_mem_write32(&mem, TEST_SP + 4u, 0u);
        qs_mem_write32(&mem, TEST_SP + 8u, 0x1908u);
        qs_mem_write32(&mem, TEST_SP + 12u, 0x1401u);
        qs_mem_write32(&mem, TEST_SP + 16u, 0x25000u);
        cpu.r[13] = TEST_SP;
        CHECK(qs_import_call(&ib, &mem, &cpu, "_glTexImage2D", 0u) == QS_OK);
    }
    /* Quad split into two triangles with interleaved position + uv (stride 24). */
    {
        float q[24] = {-1.0f, -1.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                       1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0.0f,
                       1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f,
                       -1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f};
        for (i = 0u; i < 24u; i++) {
            put_float(&mem, 0x25200u + i * 4u, q[i]);
        }
    }
    (void)quad;
    CHECK(call4(&ib, &mem, &cpu, "_glEnableVertexAttribArray", 0u, 0, 0, 0) ==
          QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glEnableVertexAttribArray", 1u, 0, 0, 0) ==
          QS_OK);
    CHECK(call6(&ib, &mem, &cpu, "_glVertexAttribPointer", 0u, 4u, 0x1406u, 0u,
                24u, 0x25200u) == QS_OK);
    CHECK(call6(&ib, &mem, &cpu, "_glVertexAttribPointer", 1u, 2u, 0x1406u, 0u,
                24u, 0x25200u + 16u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glDrawArrays", 0x0004u, 0u, 3u, 0) ==
          QS_OK);
    px = qs_gles_default_pixels(&g, &w, &h);
    CHECK(px != NULL);
    if (px != NULL) {
        /* Bottom-left is near the red texel, diagonal the blend, top-right
         * near the opposite texel. */
        CHECK(pixel_is(px, 8u, 1u, 1u, 255, 0, 0, 255, 40));
        CHECK(pixel_is(px, 8u, 6u, 6u, 255, 255, 255, 255, 70));
    }
    qs_gles_soft_destroy(&g);
    qs_gles_destroy(&g);
    qs_import_destroy(&ib);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
}

static void test_alpha_texture_upload(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsGles g;
    QsImportBridge ib;
    QsCpu cpu;
    uint32_t tex = 0u;
    const QsGlTexture *t;
    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x10000u, 0x30000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "sg") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    qs_gles_init(&g, &mem, &heap);
    CHECK(qs_gles_soft_init(&g, 4u, 4u) == QS_OK);
    CHECK(qs_import_init(&ib) == QS_OK);
    CHECK(qs_gles_register_imports(&ib, &g) == QS_OK);
    qs_cpu_reset(&cpu);
    {
        uint8_t alpha[4] = {0u, 64u, 128u, 255u};
        qs_mem_write(&mem, 0x25000u, alpha, sizeof alpha);
        qs_mem_write(&mem, 0x25010u, "\xab", 1u);
    }
    CHECK(call4(&ib, &mem, &cpu, "_glGenTextures", 1u, 0x25100u, 0, 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, 0x25100u, &tex) == QS_OK && tex != 0u);
    CHECK(call4(&ib, &mem, &cpu, "_glBindTexture", 0x0DE1u, tex, 0, 0) ==
          QS_OK);
    {
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0x0DE1u;
        cpu.r[1] = 0u;
        cpu.r[2] = 0x1906u;
        cpu.r[3] = 2u;
        qs_mem_write32(&mem, TEST_SP, 2u);
        qs_mem_write32(&mem, TEST_SP + 4u, 0u);
        qs_mem_write32(&mem, TEST_SP + 8u, 0x1906u);
        qs_mem_write32(&mem, TEST_SP + 12u, 0x1401u);
        qs_mem_write32(&mem, TEST_SP + 16u, 0x25000u);
        cpu.r[13] = TEST_SP;
        CHECK(qs_import_call(&ib, &mem, &cpu, "_glTexImage2D", 0u) == QS_OK);
    }
    t = qs_gles_find_texture(&g, tex);
    CHECK(t != NULL && t->rgba != NULL && t->rgba_len == 16u);
    if (t != NULL && t->rgba != NULL) {
        CHECK(t->format == 0x1906u && t->width == 2u && t->height == 2u);
        CHECK(t->rgba[0] == 0u && t->rgba[1] == 0u && t->rgba[2] == 0u &&
              t->rgba[3] == 0u);
        CHECK(t->rgba[7] == 64u);
        CHECK(t->rgba[11] == 128u);
        CHECK(t->rgba[15] == 255u);
    }
    {
        qs_cpu_reset(&cpu);
        cpu.r[0] = 0x0DE1u;
        cpu.r[1] = 0u;
        cpu.r[2] = 1u;
        cpu.r[3] = 0u;
        qs_mem_write32(&mem, TEST_SP, 1u);
        qs_mem_write32(&mem, TEST_SP + 4u, 1u);
        qs_mem_write32(&mem, TEST_SP + 8u, 0x1906u);
        qs_mem_write32(&mem, TEST_SP + 12u, 0x1401u);
        qs_mem_write32(&mem, TEST_SP + 16u, 0x25010u);
        cpu.r[13] = TEST_SP;
        CHECK(qs_import_call(&ib, &mem, &cpu, "_glTexSubImage2D", 0u) ==
              QS_OK);
    }
    t = qs_gles_find_texture(&g, tex);
    if (t != NULL && t->rgba != NULL) {
        CHECK(t->rgba[7] == 0xABu);
        CHECK(t->rgba[11] == 128u && t->rgba[15] == 255u);
    }
    qs_gles_soft_destroy(&g);
    qs_gles_destroy(&g);
    qs_import_destroy(&ib);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
}

static void test_client_indices_and_line_loop(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsGles g;
    QsImportBridge ib;
    QsCpu cpu;
    static const char vs[] =
        "attribute vec4 a_position;\n"
        "void main(){ gl_Position = a_position; }\n";
    static const char fs[] =
        "precision mediump float;\n"
        "uniform vec4 u_color;\n"
        "void main(){ gl_FragColor = u_color; }\n";
    uint32_t sh_v, sh_f, prog, loc_color, loc_attr, v = 0u;
    const uint8_t *px;
    uint32_t w = 0u, h = 0u;
    float verts[8] = {-1.0f, -0.5f, 0.0f, 1.0f,
                      1.0f,  -0.5f, 0.0f, 1.0f};
    uint16_t idx[2] = {0u, 1u};
    uint32_t i;
    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x10000u, 0x30000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "sg") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    qs_gles_init(&g, &mem, &heap);
    CHECK(qs_gles_soft_init(&g, 16u, 16u) == QS_OK);
    CHECK(qs_import_init(&ib) == QS_OK);
    CHECK(qs_gles_register_imports(&ib, &g) == QS_OK);
    qs_cpu_reset(&cpu);
    sh_v = make_shader(&ib, &mem, &cpu, 0x8B31u, vs, 0x10000u);
    sh_f = make_shader(&ib, &mem, &cpu, 0x8B30u, fs, 0x11000u);
    CHECK(call4(&ib, &mem, &cpu, "_glCreateProgram", 0, 0, 0, 0) == QS_OK);
    prog = cpu.r[0];
    CHECK(call4(&ib, &mem, &cpu, "_glAttachShader", prog, sh_v, 0, 0) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glAttachShader", prog, sh_f, 0, 0) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glLinkProgram", prog, 0, 0, 0) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", prog, 0x8B82u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glUseProgram", prog, 0, 0, 0) == QS_OK);
    qs_mem_write(&mem, 0x22000u, "a_position", 11u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetAttribLocation", prog, 0x22000u, 0,
                0) == QS_OK);
    loc_attr = cpu.r[0];
    qs_mem_write(&mem, 0x22000u, "u_color", 8u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetUniformLocation", prog, 0x22000u, 0,
                0) == QS_OK);
    loc_color = cpu.r[0];
    for (i = 0u; i < 8u; i++) {
        put_float(&mem, 0x24000u + i * 4u, verts[i]);
    }
    qs_mem_write(&mem, 0x24500u, idx, sizeof idx);
    put_float(&mem, 0x23000u, 0.0f);
    put_float(&mem, 0x23004u, 1.0f);
    put_float(&mem, 0x23008u, 0.0f);
    put_float(&mem, 0x2300Cu, 1.0f);
    CHECK(call4(&ib, &mem, &cpu, "_glUniform4fv", loc_color, 1u, 0x23000u, 0) ==
          QS_OK);
    g.clear_color[0] = 0.0f;
    g.clear_color[1] = 0.0f;
    g.clear_color[2] = 1.0f;
    g.clear_color[3] = 1.0f;
    CHECK(qs_gles_soft_clear(&g, 0x4000u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glEnableVertexAttribArray", loc_attr, 0, 0,
                0) == QS_OK);
    CHECK(call6(&ib, &mem, &cpu, "_glVertexAttribPointer", loc_attr, 4u,
                0x1406u, 0u, 16u, 0x24000u) == QS_OK);
    /* Client-side guest indices with no element buffer bound, GL_LINE_LOOP. */
    CHECK(call4(&ib, &mem, &cpu, "_glDrawElements", 0x0002u, 2u, 0x1403u,
                0x24500u) == QS_OK);
    CHECK(qs_gles_soft_draws(&g) == 1u);
    CHECK(qs_gles_soft_vertices(&g) == 2u);
    px = qs_gles_default_pixels(&g, &w, &h);
    CHECK(px != NULL && w == 16u && h == 16u);
    if (px != NULL) {
        CHECK(pixel_is(px, 16u, 8u, 4u, 0, 255, 0, 255, 2));
        CHECK(pixel_is(px, 16u, 8u, 12u, 0, 0, 255, 255, 2));
    }
    qs_gles_soft_destroy(&g);
    qs_gles_destroy(&g);
    qs_import_destroy(&ib);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
}

static void test_long_identifier_macro_uniform(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsGles g;
    QsImportBridge ib;
    QsCpu cpu;
    static const char long_name[] =
        "texture_glitchprops_semtexture_tcTexCoord0";
    static const char vs[] =
        "attribute vec4 a_position;\n"
        "void main(){ gl_Position = a_position; }\n";
    static const char fs[] =
        "precision mediump float;\n"
        "#define texture texture_glitchprops_semtexture_tcTexCoord0\n"
        "uniform vec4 texture;\n"
        "void main(){ gl_FragColor = texture; }\n";
    uint32_t sh_v, sh_f, prog, loc = 0xFFFFFFFFu, v = 0u, i;
    const uint8_t *px;
    uint32_t w = 0u, h = 0u;
    float verts[12] = {-1.0f, -1.0f, 0.0f, 1.0f, 3.0f, -1.0f, 0.0f, 1.0f,
                       -1.0f, 3.0f, 0.0f, 1.0f};
    QsGlslProgram *p;
    char log[QS_GLSL_LOG_MAX];
    uint32_t log_len = 0u;
    p = qs_glsl_link(vs, (uint32_t)strlen(vs), fs, (uint32_t)strlen(fs), log,
                     sizeof log, &log_len);
    CHECK(p != NULL);
    if (p != NULL) {
        CHECK(qs_glsl_uniform_count(p) == 1u);
        CHECK(qs_glsl_uniform_index(p, long_name) == 0);
        CHECK(strcmp(qs_glsl_uniform_name(p, 0u), long_name) == 0);
        qs_glsl_destroy(p);
    }
    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x10000u, 0x30000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "sg") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    qs_gles_init(&g, &mem, &heap);
    CHECK(qs_gles_soft_init(&g, 8u, 8u) == QS_OK);
    CHECK(qs_import_init(&ib) == QS_OK);
    CHECK(qs_gles_register_imports(&ib, &g) == QS_OK);
    qs_cpu_reset(&cpu);
    sh_v = make_shader(&ib, &mem, &cpu, 0x8B31u, vs, 0x10000u);
    sh_f = make_shader(&ib, &mem, &cpu, 0x8B30u, fs, 0x11000u);
    CHECK(call4(&ib, &mem, &cpu, "_glCreateProgram", 0, 0, 0, 0) == QS_OK);
    prog = cpu.r[0];
    CHECK(call4(&ib, &mem, &cpu, "_glAttachShader", prog, sh_v, 0, 0) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glAttachShader", prog, sh_f, 0, 0) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glLinkProgram", prog, 0, 0, 0) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", prog, 0x8B82u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glUseProgram", prog, 0, 0, 0) == QS_OK);
    qs_mem_write(&mem, 0x22000u, long_name, (uint32_t)sizeof long_name);
    CHECK(call4(&ib, &mem, &cpu, "_glGetUniformLocation", prog, 0x22000u, 0,
                0) == QS_OK);
    loc = cpu.r[0];
    CHECK(loc != 0xFFFFFFFFu);
    put_float(&mem, 0x23000u, 0.2f);
    put_float(&mem, 0x23004u, 0.4f);
    put_float(&mem, 0x23008u, 0.8f);
    put_float(&mem, 0x2300Cu, 1.0f);
    CHECK(call4(&ib, &mem, &cpu, "_glUniform4fv", loc, 1u, 0x23000u, 0) ==
          QS_OK);
    for (i = 0u; i < 12u; i++) {
        put_float(&mem, 0x24000u + i * 4u, verts[i]);
    }
    g.clear_color[0] = 0.0f;
    g.clear_color[1] = 0.0f;
    g.clear_color[2] = 0.0f;
    g.clear_color[3] = 1.0f;
    CHECK(qs_gles_soft_clear(&g, 0x4000u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glEnableVertexAttribArray", 0u, 0, 0,
                0) == QS_OK);
    CHECK(call6(&ib, &mem, &cpu, "_glVertexAttribPointer", 0u, 4u, 0x1406u, 0u,
                16u, 0x24000u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glDrawArrays", 0x0004u, 0u, 3u, 0) ==
          QS_OK);
    px = qs_gles_default_pixels(&g, &w, &h);
    CHECK(px != NULL && w == 8u && h == 8u);
    if (px != NULL) {
        CHECK(pixel_is(px, 8u, 2u, 2u, 51, 102, 204, 255, 2));
        CHECK(pixel_is(px, 8u, 6u, 6u, 51, 102, 204, 255, 2));
    }
    qs_gles_soft_destroy(&g);
    qs_gles_destroy(&g);
    qs_import_destroy(&ib);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
}

int main(void) {
    test_glsl_basics();
    test_glsl_preprocessor_and_syntax();
    test_clear_and_scissor();
    test_draw_arrays_and_elements();
    test_textured_quad();
    test_alpha_texture_upload();
    test_client_indices_and_line_loop();
    test_long_identifier_macro_uniform();
    printf("qs_softgles_tests: %d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
