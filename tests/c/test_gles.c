/* Synthetic tests for the C runtime GLES 2.0 / EAGL state shims (qs_gles).
 * No game data: hand-built guest memory, synthetic names, buffers and formats. */
#include "qs_gles.h"

#include <stdio.h>
#include <stdlib.h>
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

static const char *gl_names[] = {
    "_glActiveTexture", "_glAttachShader", "_glBeginQueryEXT",
    "_glBindBuffer", "_glBindFramebuffer", "_glBindFramebufferOES",
    "_glBindRenderbuffer", "_glBindRenderbufferOES", "_glBindTexture",
    "_glBlendColor", "_glBlendEquation", "_glBlendFunc", "_glBlitFramebuffer",
    "_glBufferData", "_glBufferSubData", "_glCheckFramebufferStatus",
    "_glCheckFramebufferStatusOES", "_glClear", "_glClearColor",
    "_glClearDepthf", "_glClearStencil", "_glClientWaitSyncAPPLE",
    "_glColorMask", "_glCompileShader", "_glCompressedTexImage2D",
    "_glCompressedTexSubImage2D", "_glCopyTexSubImage2D", "_glCreateProgram",
    "_glCreateShader", "_glCullFace", "_glDeleteBuffers",
    "_glDeleteFramebuffers", "_glDeleteFramebuffersOES", "_glDeleteProgram",
    "_glDeleteQueriesEXT", "_glDeleteRenderbuffers",
    "_glDeleteRenderbuffersOES", "_glDeleteShader", "_glDeleteSyncAPPLE",
    "_glDeleteTextures", "_glDepthFunc", "_glDepthMask", "_glDepthRangef",
    "_glDisable", "_glDisableVertexAttribArray", "_glDiscardFramebufferEXT",
    "_glDrawArrays", "_glDrawElements", "_glEnable",
    "_glEnableVertexAttribArray", "_glEndQueryEXT", "_glFenceSyncAPPLE",
    "_glFinish", "_glFlush", "_glFramebufferRenderbuffer",
    "_glFramebufferRenderbufferOES", "_glFramebufferTexture2D", "_glFrontFace",
    "_glGenBuffers", "_glGenFramebuffers", "_glGenFramebuffersOES",
    "_glGenQueriesEXT", "_glGenRenderbuffers", "_glGenRenderbuffersOES",
    "_glGenTextures", "_glGenerateMipmap", "_glGetActiveAttrib",
    "_glGetActiveUniform", "_glGetAttribLocation", "_glGetError",
    "_glGetFloatv", "_glGetIntegerv", "_glGetProgramInfoLog",
    "_glGetProgramiv", "_glGetQueryObjectuivEXT",
    "_glGetRenderbufferParameterivOES", "_glGetShaderInfoLog",
    "_glGetShaderSource", "_glGetShaderiv", "_glGetString",
    "_glGetUniformLocation", "_glInvalidateFramebuffer", "_glLineWidth",
    "_glLinkProgram", "_glMapBufferOES", "_glMapBufferRangeEXT",
    "_glPixelStorei", "_glPolygonOffset", "_glReadPixels",
    "_glRenderbufferStorage", "_glRenderbufferStorageMultisample",
    "_glRenderbufferStorageMultisampleAPPLE", "_glRenderbufferStorageOES",
    "_glResolveMultisampleFramebufferAPPLE", "_glSampleCoverage", "_glScissor",
    "_glShaderSource", "_glStencilFunc", "_glStencilMask", "_glStencilOp",
    "_glTexImage2D", "_glTexParameterf", "_glTexParameteri",
    "_glTexStorage2DEXT", "_glTexSubImage2D", "_glUniform1f", "_glUniform1fv",
    "_glUniform1i", "_glUniform1iv", "_glUniform2fv", "_glUniform2iv",
    "_glUniform3fv", "_glUniform3iv", "_glUniform4fv", "_glUniform4iv",
    "_glUniformMatrix2fv", "_glUniformMatrix3fv", "_glUniformMatrix4fv",
    "_glUnmapBufferOES", "_glUseProgram", "_glVertexAttrib4f",
    "_glVertexAttribPointer", "_glViewport",
};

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

static int read_cstr(QsGuestMemory *mem, uint32_t addr, char *out,
                     uint32_t cap) {
    uint32_t i;
    if (cap == 0u) {
        return -1;
    }
    for (i = 0u; i + 1u < cap; i++) {
        uint32_t ch = 0u;
        if (qs_mem_read8(mem, addr + i, &ch) != QS_OK) {
            out[i] = '\0';
            return -1;
        }
        out[i] = (char)ch;
        if (ch == 0u) {
            return (int)i;
        }
    }
    out[cap - 1u] = '\0';
    return (int)(cap - 1u);
}

static void stack_put32(QsGuestMemory *mem, uint32_t off, uint32_t v) {
    (void)qs_mem_write32(mem, TEST_SP + off, v);
}

static uint32_t get_int(QsImportBridge *ib, QsGuestMemory *mem, QsCpu *cpu,
                        uint32_t pname) {
    uint32_t v = 0u;
    CHECK(call4(ib, mem, cpu, "_glGetIntegerv", pname, 0x21000u, 0u, 0u) ==
          QS_OK);
    CHECK(qs_mem_read32(mem, 0x21000u, &v) == QS_OK);
    return v;
}

static float get_float(QsImportBridge *ib, QsGuestMemory *mem, QsCpu *cpu,
                       uint32_t pname, uint32_t index) {
    uint32_t bits = 0u;
    float f = 0.0f;
    CHECK(call4(ib, mem, cpu, "_glGetFloatv", pname, 0x21100u, 0u, 0u) ==
          QS_OK);
    CHECK(qs_mem_read32(mem, 0x21100u + 4u * index, &bits) == QS_OK);
    memcpy(&f, &bits, sizeof f);
    return f;
}

int main(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsGles gles;
    QsImportBridge ib;
    QsCpu cpu;
    uint32_t i, v, v2;
    char buf[512];

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x10000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "gles") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    qs_gles_init(&gles, &mem, &heap);
    CHECK(qs_import_init(&ib) == QS_OK);
    CHECK(qs_gles_register_imports(&ib, &gles) == QS_OK);
    CHECK(ib.count == 123u);
    for (i = 0u; i < (uint32_t)(sizeof gl_names / sizeof gl_names[0]); i++) {
        if (qs_import_find(&ib, gl_names[i]) < 0) {
            fprintf(stderr, "missing import: %s\n", gl_names[i]);
            failures++;
        }
        checks++;
    }

    /* ---- glGetString / glGetError ----------------------------------- */
    CHECK(call4(&ib, &mem, &cpu, "_glGetString", 0x1F00u, 0, 0, 0) == QS_OK);
    CHECK(cpu.r[0] != 0u);
    CHECK(read_cstr(&mem, cpu.r[0], buf, sizeof buf) > 0);
    CHECK(strcmp(buf, "Quarkstar") == 0);
    {
        uint32_t vendor = cpu.r[0];
        CHECK(call4(&ib, &mem, &cpu, "_glGetString", 0x1F00u, 0, 0, 0) ==
              QS_OK);
        CHECK(cpu.r[0] == vendor);
    }
    CHECK(call4(&ib, &mem, &cpu, "_glGetString", 0x1F01u, 0, 0, 0) == QS_OK);
    CHECK(read_cstr(&mem, cpu.r[0], buf, sizeof buf) > 0);
    CHECK(strcmp(buf, "Quarkstar Software GLES") == 0);
    CHECK(call4(&ib, &mem, &cpu, "_glGetString", 0x1F02u, 0, 0, 0) == QS_OK);
    CHECK(read_cstr(&mem, cpu.r[0], buf, sizeof buf) > 0);
    CHECK(strcmp(buf, "OpenGL ES 2.0") == 0);
    CHECK(call4(&ib, &mem, &cpu, "_glGetString", 0x8B8Cu, 0, 0, 0) == QS_OK);
    CHECK(read_cstr(&mem, cpu.r[0], buf, sizeof buf) > 0);
    CHECK(strcmp(buf, "OpenGL ES GLSL ES 1.00") == 0);
    CHECK(call4(&ib, &mem, &cpu, "_glGetString", 0x1F03u, 0, 0, 0) == QS_OK);
    CHECK(read_cstr(&mem, cpu.r[0], buf, sizeof buf) > 0);
    CHECK(strstr(buf, "GL_OES_stencil1") != NULL);
    CHECK(strstr(buf, "GL_OES_stencil4") != NULL);
    CHECK(strstr(buf, "GL_OES_stencil8") != NULL);
    CHECK(strstr(buf, "GL_OES_packed_depth_stencil") != NULL);
    CHECK(strstr(buf, "GL_OES_depth24") != NULL);
    CHECK(strstr(buf, "GL_OES_depth32") != NULL);
    CHECK(strstr(buf, "GL_APPLE_framebuffer_multisample") != NULL);
    CHECK(strstr(buf, "GL_EXT_discard_framebuffer") != NULL);
    CHECK(strstr(buf, "GL_IMG_texture_compression_pvrtc") != NULL);
    CHECK(strstr(buf, "GL_OES_compressed_ETC1_RGB8_texture") != NULL);
    CHECK(call4(&ib, &mem, &cpu, "_glGetString", 0x9999u, 0, 0, 0) == QS_OK);
    CHECK(read_cstr(&mem, cpu.r[0], buf, sizeof buf) == 0);
    CHECK(call4(&ib, &mem, &cpu, "_glGetError", 0, 0, 0, 0) == QS_OK);
    CHECK(cpu.r[0] == 0u);

    /* ---- glGetIntegerv / glGetFloatv -------------------------------- */
    CHECK(get_int(&ib, &mem, &cpu, 0x0D33u) == 4096u);
    CHECK(get_int(&ib, &mem, &cpu, 0x851Cu) == 4096u);
    CHECK(get_int(&ib, &mem, &cpu, 0x84E8u) == 4096u);
    CHECK(get_int(&ib, &mem, &cpu, 0x8872u) == 8u);
    CHECK(get_int(&ib, &mem, &cpu, 0x8B4Du) == 8u);
    CHECK(get_int(&ib, &mem, &cpu, 0x8869u) == 16u);
    CHECK(get_int(&ib, &mem, &cpu, 0x8DFBu) == 128u);
    CHECK(get_int(&ib, &mem, &cpu, 0x8DFCu) == 8u);
    CHECK(get_int(&ib, &mem, &cpu, 0x8DFDu) == 64u);
    CHECK(get_int(&ib, &mem, &cpu, 0x8D57u) == 4u);
    CHECK(get_int(&ib, &mem, &cpu, 0x84FFu) == 16u);
    CHECK(get_int(&ib, &mem, &cpu, 0x86A2u) == 2u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetIntegerv", 0x86A3u, 0x21040u, 0, 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21040u, &v) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21044u, &v2) == QS_OK);
    CHECK(v == 0x8D64u && v2 == 0x8C00u);
    CHECK(get_int(&ib, &mem, &cpu, 0x0D50u) == 4u);
    CHECK(get_int(&ib, &mem, &cpu, 0x0D52u) == 8u);
    CHECK(get_int(&ib, &mem, &cpu, 0x0D56u) == 24u);
    CHECK(get_int(&ib, &mem, &cpu, 0x0D57u) == 8u);
    CHECK(get_int(&ib, &mem, &cpu, 0x80A8u) == 0u);
    CHECK(get_int(&ib, &mem, &cpu, 0x80A9u) == 0u);
    CHECK(get_int(&ib, &mem, &cpu, 0x80E8u) == 4096u);
    CHECK(get_int(&ib, &mem, &cpu, 0x8B9Bu) == 0x1907u);
    CHECK(get_int(&ib, &mem, &cpu, 0x8B9Au) == 0x1401u);
    CHECK(get_int(&ib, &mem, &cpu, 0x84E0u) == 0x84C0u);
    CHECK(get_int(&ib, &mem, &cpu, 0x9999u) == 0u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetIntegerv", 0x0BA2u, 0x21060u, 0, 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21060u, &v) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21064u, &v) == QS_OK);
    CHECK(v == 0u);
    CHECK(qs_mem_read32(&mem, 0x21068u, &v) == QS_OK);
    CHECK(v == 480u);
    CHECK(qs_mem_read32(&mem, 0x2106Cu, &v) == QS_OK);
    CHECK(v == 320u);
    CHECK(get_float(&ib, &mem, &cpu, 0x0BA2u, 2u) == 480.0f);
    CHECK(get_float(&ib, &mem, &cpu, 0x0BA2u, 3u) == 320.0f);
    CHECK(get_float(&ib, &mem, &cpu, 0x0B70u, 0u) == 0.0f);
    CHECK(get_float(&ib, &mem, &cpu, 0x0B70u, 1u) == 1.0f);
    CHECK(get_float(&ib, &mem, &cpu, 0x846Eu, 0u) == 1.0f);
    CHECK(get_float(&ib, &mem, &cpu, 0x846Du, 1u) == 64.0f);
    CHECK(get_float(&ib, &mem, &cpu, 0x84FFu, 0u) == 16.0f);
    CHECK(get_float(&ib, &mem, &cpu, 0x9999u, 0u) == 0.0f);

    /* ---- object name generation ------------------------------------- */
    CHECK(call4(&ib, &mem, &cpu, "_glGenTextures", 3u, 0x21200u, 0, 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21200u, &v) == QS_OK && v == 1u);
    CHECK(qs_mem_read32(&mem, 0x21204u, &v) == QS_OK && v == 2u);
    CHECK(qs_mem_read32(&mem, 0x21208u, &v) == QS_OK && v == 3u);
    CHECK(call4(&ib, &mem, &cpu, "_glGenTextures", 1u, 0x2120Cu, 0, 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, 0x2120Cu, &v) == QS_OK && v == 4u);
    CHECK(call4(&ib, &mem, &cpu, "_glGenBuffers", 2u, 0x21210u, 0, 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21210u, &v) == QS_OK && v == 1u);
    CHECK(qs_mem_read32(&mem, 0x21214u, &v) == QS_OK && v == 2u);
    CHECK(call4(&ib, &mem, &cpu, "_glGenFramebuffers", 2u, 0x21218u, 0, 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21218u, &v) == QS_OK && v == 1u);
    CHECK(qs_mem_read32(&mem, 0x2121Cu, &v) == QS_OK && v == 2u);
    CHECK(call4(&ib, &mem, &cpu, "_glGenFramebuffersOES", 1u, 0x21220u, 0, 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21220u, &v) == QS_OK && v == 3u);
    CHECK(call4(&ib, &mem, &cpu, "_glGenRenderbuffers", 1u, 0x21224u, 0, 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21224u, &v) == QS_OK && v == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGenQueriesEXT", 2u, 0x21228u, 0, 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21228u, &v) == QS_OK && v == 1u);
    CHECK(qs_mem_read32(&mem, 0x2122Cu, &v) == QS_OK && v == 2u);

    /* ---- shaders ----------------------------------------------------- */
    CHECK(call4(&ib, &mem, &cpu, "_glCreateShader", 0x8B31u, 0, 0, 0) == QS_OK);
    CHECK(cpu.r[0] == 1u);
    CHECK(qs_gles_find_shader(&gles, 1u) != NULL);
    {
        static const char part1[] = "attribute vec4 a_position;";
        static const char part2[] = "\nvoid main(){}\n";
        uint32_t l1 = (uint32_t)(sizeof part1 - 1u);
        uint32_t l2 = (uint32_t)(sizeof part2 - 1u);
        uint32_t len = 0u;
        CHECK(qs_mem_write(&mem, 0x22000u, part1, sizeof part1) == QS_OK);
        CHECK(qs_mem_write(&mem, 0x22040u, part2, sizeof part2) == QS_OK);
        CHECK(qs_mem_write32(&mem, 0x22100u, 0x22000u) == QS_OK);
        CHECK(qs_mem_write32(&mem, 0x22104u, 0x22040u) == QS_OK);
        CHECK(qs_mem_write32(&mem, 0x22110u, l1) == QS_OK);
        CHECK(qs_mem_write32(&mem, 0x22114u, l2) == QS_OK);
        /* Explicit lengths. */
        CHECK(call4(&ib, &mem, &cpu, "_glShaderSource", 1u, 2u, 0x22100u,
                    0x22110u) == QS_OK);
        /* Null-terminated lengths (lengths pointer == NULL). */
        CHECK(call4(&ib, &mem, &cpu, "_glShaderSource", 1u, 2u, 0x22100u,
                    0u) == QS_OK);
        CHECK(qs_gles_find_shader(&gles, 1u) != NULL);
        CHECK(qs_gles_find_shader(&gles, 1u)->source_len == 2u * (l1 + l2));
        CHECK(qs_gles_find_shader(&gles, 1u)->source != NULL);
        CHECK(memcmp(qs_gles_find_shader(&gles, 1u)->source, part1, l1) == 0);
        CHECK(memcmp(qs_gles_find_shader(&gles, 1u)->source + l1, part2,
                     l2) == 0);
        CHECK(qs_gles_find_shader(&gles, 1u)->source[2u * (l1 + l2)] == 0u);
        CHECK(gles.shader_sources == 2u);
        CHECK(call4(&ib, &mem, &cpu, "_glCompileShader", 1u, 0, 0, 0) == QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glGetShaderiv", 1u, 0x8B81u, 0x21300u,
                    0) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
        CHECK(call4(&ib, &mem, &cpu, "_glGetShaderiv", 1u, 0x8B4Fu, 0x21300u,
                    0) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 0x8B31u);
        CHECK(call4(&ib, &mem, &cpu, "_glGetShaderiv", 1u, 0x8B84u, 0x21300u,
                    0) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
        CHECK(call4(&ib, &mem, &cpu, "_glGetShaderiv", 1u, 0x8B80u, 0x21300u,
                    0) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 0u);
        CHECK(call4(&ib, &mem, &cpu, "_glGetShaderiv", 99u, 0x8B81u, 0x21300u,
                    0) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
        CHECK(call4(&ib, &mem, &cpu, "_glGetShaderiv", 99u, 0x8B4Fu, 0x21300u,
                    0) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 0u);
        CHECK(call4(&ib, &mem, &cpu, "_glGetShaderInfoLog", 1u, 64u, 0x21304u,
                    0x21400u) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x21304u, &v) == QS_OK && v == 0u);
        CHECK(read_cstr(&mem, 0x21400u, buf, sizeof buf) == 0);
        CHECK(call4(&ib, &mem, &cpu, "_glGetShaderSource", 1u, 256u, 0x21500u,
                    0x21308u) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x21308u, &len) == QS_OK);
        CHECK(len == 2u * (l1 + l2));
        CHECK(read_cstr(&mem, 0x21500u, buf, sizeof buf) == (int)len);
        CHECK(memcmp(buf, part1, l1) == 0);
        CHECK(memcmp(buf + l1, part2, l2) == 0);
        /* Truncated buffer still reports the full source length. */
        CHECK(call4(&ib, &mem, &cpu, "_glGetShaderSource", 1u, 8u, 0x21500u,
                    0x21308u) == QS_OK);
        CHECK(qs_mem_read32(&mem, 0x21308u, &len) == QS_OK);
        CHECK(len == 2u * (l1 + l2));
        CHECK(read_cstr(&mem, 0x21500u, buf, sizeof buf) == 7);
        CHECK(memcmp(buf, part1, 7) == 0);
    }

    /* ---- programs ---------------------------------------------------- */
    CHECK(call4(&ib, &mem, &cpu, "_glCreateProgram", 0, 0, 0, 0) == QS_OK);
    CHECK(cpu.r[0] == 1u);
    CHECK(qs_gles_find_program(&gles, 1u) != NULL);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", 1u, 0x8B82u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", 1u, 0x8B83u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", 1u, 0x8B80u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 0u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", 1u, 0x8B84u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", 1u, 0x8B86u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", 1u, 0x8B87u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 8u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", 1u, 0x8B89u, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", 1u, 0x8B8Au, 0x21300u,
                0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21300u, &v) == QS_OK && v == 11u);
    /* Active attribute (5th+ args on stack). */
    stack_put32(&mem, 0u, 0x23010u);
    stack_put32(&mem, 4u, 0x23014u);
    stack_put32(&mem, 8u, 0x23040u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetActiveAttrib", 1u, 0u, 32u,
                0x23000u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x23000u, &v) == QS_OK && v == 10u);
    CHECK(qs_mem_read32(&mem, 0x23010u, &v) == QS_OK && v == 1u);
    CHECK(qs_mem_read32(&mem, 0x23014u, &v) == QS_OK && v == 0x8B52u);
    CHECK(read_cstr(&mem, 0x23040u, buf, sizeof buf) == 10);
    CHECK(strcmp(buf, "a_position") == 0);
    CHECK(call4(&ib, &mem, &cpu, "_glGetActiveAttrib", 1u, 1u, 32u,
                0x23000u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x23000u, &v) == QS_OK && v == 0u);
    CHECK(qs_mem_read32(&mem, 0x23010u, &v) == QS_OK && v == 0u);
    CHECK(qs_mem_read32(&mem, 0x23014u, &v) == QS_OK && v == 0u);
    CHECK(read_cstr(&mem, 0x23040u, buf, sizeof buf) == 0);
    /* Active uniform. */
    stack_put32(&mem, 0u, 0x23020u);
    stack_put32(&mem, 4u, 0x23024u);
    stack_put32(&mem, 8u, 0x23080u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetActiveUniform", 1u, 0u, 32u,
                0x23004u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x23004u, &v) == QS_OK && v == 7u);
    CHECK(qs_mem_read32(&mem, 0x23020u, &v) == QS_OK && v == 1u);
    CHECK(qs_mem_read32(&mem, 0x23024u, &v) == QS_OK && v == 0x8B52u);
    CHECK(read_cstr(&mem, 0x23080u, buf, sizeof buf) == 7);
    CHECK(strcmp(buf, "u_color") == 0);
    /* Short name buffer truncates but still terminates. */
    stack_put32(&mem, 0u, 0x23020u);
    stack_put32(&mem, 4u, 0x23024u);
    stack_put32(&mem, 8u, 0x230C0u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetActiveUniform", 1u, 0u, 4u,
                0x23004u) == QS_OK);
    CHECK(read_cstr(&mem, 0x230C0u, buf, sizeof buf) == 3);
    CHECK(strcmp(buf, "u_c") == 0);
    CHECK(qs_mem_read32(&mem, 0x23004u, &v) == QS_OK && v == 7u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetUniformLocation", 1u, 0x23080u, 0,
                0) == QS_OK);
    CHECK(cpu.r[0] == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetAttribLocation", 1u, 0x23040u, 0,
                0) == QS_OK);
    CHECK(cpu.r[0] == 0u);
    CHECK(call4(&ib, &mem, &cpu, "_glLinkProgram", 1u, 0, 0, 0) == QS_OK);
    CHECK(qs_gles_find_program(&gles, 1u)->linked == 1);
    CHECK(gles.program_links == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glUseProgram", 1u, 0, 0, 0) == QS_OK);
    CHECK(get_int(&ib, &mem, &cpu, 0x8B8Du) == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramInfoLog", 1u, 64u, 0x2130Cu,
                0x21480u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x2130Cu, &v) == QS_OK && v == 0u);
    CHECK(read_cstr(&mem, 0x21480u, buf, sizeof buf) == 0);

    /* ---- buffers ----------------------------------------------------- */
    {
        static const uint8_t bufdata[16] = {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u,
                                            8u, 9u, 10u, 11u, 12u, 13u, 14u,
                                            15u};
        static const uint8_t subdata[4] = {0xAAu, 0xBBu, 0xCCu, 0xDDu};
        const QsGlBuffer *b;
        uint8_t got[16];
        uint32_t map_addr;
        CHECK(qs_mem_write(&mem, 0x24000u, bufdata, sizeof bufdata) == QS_OK);
        CHECK(qs_mem_write(&mem, 0x24020u, subdata, sizeof subdata) == QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glBindBuffer", 0x8892u, 1u, 0, 0) ==
              QS_OK);
        CHECK(get_int(&ib, &mem, &cpu, 0x8894u) == 1u);
        CHECK(call4(&ib, &mem, &cpu, "_glBufferData", 0x8892u, 16u, 0x24000u,
                    0x88E4u) == QS_OK);
        b = qs_gles_find_buffer(&gles, 1u);
        CHECK(b != NULL);
        CHECK(b != NULL && b->size == 16u && b->data != NULL);
        CHECK(b != NULL && memcmp(b->data, bufdata, sizeof bufdata) == 0);
        CHECK(call4(&ib, &mem, &cpu, "_glBufferSubData", 0x8892u, 4u, 4u,
                    0x24020u) == QS_OK);
        CHECK(b != NULL && memcmp(b->data + 4u, subdata, 4u) == 0);
        CHECK(b != NULL && b->data[3] == 3u && b->data[8] == 8u);
        CHECK(call4(&ib, &mem, &cpu, "_glMapBufferOES", 0x8892u, 0x88B8u, 0,
                    0) == QS_OK);
        map_addr = cpu.r[0];
        CHECK(map_addr != 0u);
        CHECK(qs_mem_read(&mem, map_addr, got, sizeof got) == QS_OK);
        CHECK(b != NULL && memcmp(got, b->data, sizeof got) == 0);
        CHECK(call4(&ib, &mem, &cpu, "_glUnmapBufferOES", 0x8892u, 0, 0, 0) ==
              QS_OK);
        CHECK(cpu.r[0] == 1u);
        CHECK(call4(&ib, &mem, &cpu, "_glMapBufferRangeEXT", 0x8892u, 4u, 4u,
                    0x88B9u) == QS_OK);
        map_addr = cpu.r[0];
        CHECK(map_addr != 0u);
        CHECK(qs_mem_read(&mem, map_addr, got, 4u) == QS_OK);
        CHECK(memcmp(got, subdata, 4u) == 0);
        CHECK(gles.buffer_data_calls == 1u);
        CHECK(gles.buffer_sub_data_calls == 1u);
        CHECK(gles.map_calls == 2u);
        CHECK(call4(&ib, &mem, &cpu, "_glBindBuffer", 0x8893u, 2u, 0, 0) ==
              QS_OK);
        CHECK(get_int(&ib, &mem, &cpu, 0x8895u) == 2u);
        CHECK(call4(&ib, &mem, &cpu, "_glBindBuffer", 0x8892u, 1u, 0, 0) ==
              QS_OK);
        CHECK(qs_mem_write32(&mem, 0x24040u, 2u) == QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glDeleteBuffers", 1u, 0x24040u, 0,
                    0) == QS_OK);
        CHECK(qs_gles_find_buffer(&gles, 2u) == NULL);
        CHECK(get_int(&ib, &mem, &cpu, 0x8895u) == 0u);
        CHECK(qs_gles_find_buffer(&gles, 1u) != NULL);
    }

    /* ---- textures ---------------------------------------------------- */
    CHECK(call4(&ib, &mem, &cpu, "_glBindTexture", 0x0DE1u, 1u, 0, 0) ==
          QS_OK);
    CHECK(get_int(&ib, &mem, &cpu, 0x8069u) == 1u);
    stack_put32(&mem, 0u, 32u);       /* height */
    stack_put32(&mem, 4u, 0u);        /* border */
    stack_put32(&mem, 8u, 0x1908u);   /* format RGBA */
    stack_put32(&mem, 12u, 0x1401u);  /* type UNSIGNED_BYTE */
    stack_put32(&mem, 16u, 0u);       /* data */
    CHECK(call4(&ib, &mem, &cpu, "_glTexImage2D", 0x0DE1u, 0u, 0x1908u,
                64u) == QS_OK);
    {
        const QsGlTexture *t = qs_gles_find_texture(&gles, 1u);
        CHECK(t != NULL);
        CHECK(t != NULL && t->width == 64u && t->height == 32u);
        CHECK(t != NULL && t->internal_format == 0x1908u);
        CHECK(t != NULL && t->format == 0x1908u && t->type == 0x1401u);
        CHECK(t != NULL && t->compressed == 0 && t->bytes == 64u * 32u * 4u);
    }
    CHECK(gles.observed_format_count == 1u);
    CHECK(gles.observed_formats[0] == 0x1908u);
    CHECK(gles.tex_image_calls == 1u);
    stack_put32(&mem, 0u, 16u);     /* height */
    stack_put32(&mem, 4u, 0u);      /* border */
    stack_put32(&mem, 8u, 128u);    /* imageSize */
    stack_put32(&mem, 12u, 0u);     /* data */
    CHECK(call4(&ib, &mem, &cpu, "_glCompressedTexImage2D", 0x0DE1u, 0u,
                0x8C00u, 16u) == QS_OK);
    {
        const QsGlTexture *t = qs_gles_find_texture(&gles, 1u);
        CHECK(t != NULL && t->compressed == 1 && t->bytes == 128u);
        CHECK(t != NULL && t->width == 16u && t->height == 16u);
        CHECK(t != NULL && t->internal_format == 0x8C00u);
    }
    CHECK(gles.compressed_format_count == 1u);
    CHECK(gles.compressed_formats[0] == 0x8C00u);
    CHECK(gles.observed_format_count == 2u);
    CHECK(gles.compressed_tex_calls == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glTexSubImage2D", 0x0DE1u, 0u, 0u, 0u) ==
          QS_OK);
    CHECK(gles.tex_sub_image_calls == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glCompressedTexSubImage2D", 0x0DE1u, 0u,
                0u, 0u) == QS_OK);
    CHECK(gles.tex_sub_image_calls == 2u);
    CHECK(gles.compressed_tex_sub_calls == 1u);
    stack_put32(&mem, 0u, 32u); /* height */
    CHECK(call4(&ib, &mem, &cpu, "_glTexStorage2DEXT", 0x0DE1u, 1u, 0x8D64u,
                40u) == QS_OK);
    {
        const QsGlTexture *t = qs_gles_find_texture(&gles, 1u);
        CHECK(t != NULL && t->internal_format == 0x8D64u);
        CHECK(t != NULL && t->width == 40u && t->height == 32u);
        CHECK(t != NULL && t->compressed == 0);
    }
    CHECK(gles.observed_format_count == 3u);
    CHECK(gles.observed_formats[2] == 0x8D64u);
    CHECK(qs_mem_write32(&mem, 0x24060u, 1u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glDeleteTextures", 1u, 0x24060u, 0, 0) ==
          QS_OK);
    CHECK(qs_gles_find_texture(&gles, 1u) == NULL);
    CHECK(get_int(&ib, &mem, &cpu, 0x8069u) == 0u);

    /* ---- GL_LUMINANCE / GL_LUMINANCE_ALPHA uploads ------------------- */
    {
        static const uint8_t lum[4] = {0x10u, 0x20u, 0x30u, 0x40u};
        static const uint8_t la[8] = {10u, 20u, 30u, 40u,
                                      50u, 60u, 70u, 80u};
        const QsGlTexture *t;
        CHECK(qs_mem_write(&mem, 0x22000u, lum, sizeof lum) == QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glBindTexture", 0x0DE1u, 2u, 0, 0) ==
              QS_OK);
        stack_put32(&mem, 0u, 2u);
        stack_put32(&mem, 4u, 0u);
        stack_put32(&mem, 8u, 0x1909u);
        stack_put32(&mem, 12u, 0x1401u);
        stack_put32(&mem, 16u, 0x22000u);
        CHECK(call4(&ib, &mem, &cpu, "_glTexImage2D", 0x0DE1u, 0u, 0x1909u,
                    2u) == QS_OK);
        t = qs_gles_find_texture(&gles, 2u);
        CHECK(t != NULL && t->format == 0x1909u);
        CHECK(t != NULL && t->rgba != NULL && t->rgba_len == 16u);
        CHECK(t != NULL && t->rgba != NULL && t->rgba[0] == 0x10u &&
              t->rgba[1] == 0x10u && t->rgba[2] == 0x10u && t->rgba[3] == 255u);
        CHECK(t != NULL && t->rgba != NULL && t->rgba[12] == 0x40u &&
              t->rgba[15] == 255u);
        CHECK(qs_mem_write32(&mem, 0x22010u, 0x000000ABu) == QS_OK);
        stack_put32(&mem, 0u, 1u);
        stack_put32(&mem, 4u, 1u);
        stack_put32(&mem, 8u, 0x1909u);
        stack_put32(&mem, 12u, 0x1401u);
        stack_put32(&mem, 16u, 0x22010u);
        CHECK(call4(&ib, &mem, &cpu, "_glTexSubImage2D", 0x0DE1u, 0u, 1u, 1u) ==
              QS_OK);
        t = qs_gles_find_texture(&gles, 2u);
        CHECK(t != NULL && t->rgba != NULL && t->rgba[12] == 0xABu &&
              t->rgba[14] == 0xABu && t->rgba[15] == 255u);

        CHECK(qs_mem_write(&mem, 0x22020u, la, sizeof la) == QS_OK);
        CHECK(call4(&ib, &mem, &cpu, "_glBindTexture", 0x0DE1u, 3u, 0, 0) ==
              QS_OK);
        stack_put32(&mem, 0u, 2u);
        stack_put32(&mem, 4u, 0u);
        stack_put32(&mem, 8u, 0x190Au);
        stack_put32(&mem, 12u, 0x1401u);
        stack_put32(&mem, 16u, 0x22020u);
        CHECK(call4(&ib, &mem, &cpu, "_glTexImage2D", 0x0DE1u, 0u, 0x190Au,
                    2u) == QS_OK);
        t = qs_gles_find_texture(&gles, 3u);
        CHECK(t != NULL && t->rgba != NULL && t->rgba_len == 16u);
        CHECK(t != NULL && t->rgba != NULL && t->rgba[0] == 10u &&
              t->rgba[1] == 10u && t->rgba[2] == 10u && t->rgba[3] == 20u);
        CHECK(t != NULL && t->rgba != NULL && t->rgba[12] == 70u &&
              t->rgba[13] == 70u && t->rgba[14] == 70u && t->rgba[15] == 80u);

        CHECK(call4(&ib, &mem, &cpu, "_glBindTexture", 0x0DE1u, 4u, 0, 0) ==
              QS_OK);
        stack_put32(&mem, 0u, 2u);
        stack_put32(&mem, 4u, 0u);
        stack_put32(&mem, 8u, 0x1909u);
        stack_put32(&mem, 12u, 0x1401u);
        stack_put32(&mem, 16u, 0u);
        CHECK(call4(&ib, &mem, &cpu, "_glTexImage2D", 0x0DE1u, 0u, 0x1909u,
                    2u) == QS_OK);
        t = qs_gles_find_texture(&gles, 4u);
        CHECK(t != NULL && t->rgba != NULL && t->rgba_len == 16u &&
              t->rgba[0] == 0u && t->rgba[3] == 0u);
        CHECK(qs_mem_write32(&mem, 0x22010u, 0x000000CDu) == QS_OK);
        stack_put32(&mem, 0u, 1u);
        stack_put32(&mem, 4u, 1u);
        stack_put32(&mem, 8u, 0x1909u);
        stack_put32(&mem, 12u, 0x1401u);
        stack_put32(&mem, 16u, 0x22010u);
        CHECK(call4(&ib, &mem, &cpu, "_glTexSubImage2D", 0x0DE1u, 0u, 0u, 0u) ==
              QS_OK);
        t = qs_gles_find_texture(&gles, 4u);
        CHECK(t != NULL && t->rgba != NULL && t->rgba[0] == 0xCDu &&
              t->rgba[3] == 255u);
        CHECK(call4(&ib, &mem, &cpu, "_glBindTexture", 0x0DE1u, 0u, 0, 0) ==
              QS_OK);
    }

    /* ---- renderbuffers / framebuffers -------------------------------- */
    CHECK(call4(&ib, &mem, &cpu, "_glBindRenderbufferOES", 0x8D41u, 1u, 0,
                0) == QS_OK);
    CHECK(get_int(&ib, &mem, &cpu, 0x8CA7u) == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetRenderbufferParameterivOES", 0x8D41u,
                0x8D42u, 0x21000u, 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21000u, &v) == QS_OK && v == 480u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetRenderbufferParameterivOES", 0x8D41u,
                0x8D43u, 0x21000u, 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21000u, &v) == QS_OK && v == 320u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetRenderbufferParameterivOES", 0x8D41u,
                0x8D44u, 0x21000u, 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21000u, &v) == QS_OK && v == 0x8D62u);
    CHECK(call4(&ib, &mem, &cpu, "_glRenderbufferStorageOES", 0x8D41u,
                0x88F0u, 320u, 240u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glGetRenderbufferParameterivOES", 0x8D41u,
                0x8D42u, 0x21000u, 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21000u, &v) == QS_OK && v == 320u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetRenderbufferParameterivOES", 0x8D41u,
                0x8D43u, 0x21000u, 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21000u, &v) == QS_OK && v == 240u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetRenderbufferParameterivOES", 0x8D41u,
                0x8D44u, 0x21000u, 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21000u, &v) == QS_OK && v == 0x88F0u);
    stack_put32(&mem, 0u, 480u); /* height */
    CHECK(call4(&ib, &mem, &cpu, "_glRenderbufferStorageMultisample",
                0x8D41u, 4u, 0x8D62u, 640u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glGetRenderbufferParameterivOES", 0x8D41u,
                0x8D42u, 0x21000u, 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21000u, &v) == QS_OK && v == 640u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetRenderbufferParameterivOES", 0x8D41u,
                0x8D43u, 0x21000u, 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21000u, &v) == QS_OK && v == 480u);
    CHECK(call4(&ib, &mem, &cpu, "_glRenderbufferStorage", 0x8D41u, 0x8056u,
                100u, 50u) == QS_OK);
    CHECK(qs_gles_find_renderbuffer(&gles, 1u) != NULL);
    CHECK(qs_gles_find_renderbuffer(&gles, 1u)->width == 100u);
    CHECK(qs_gles_find_renderbuffer(&gles, 1u)->height == 50u);
    CHECK(qs_gles_find_renderbuffer(&gles, 1u)->format == 0x8056u);
    /* EAGL drawable storage: the bound renderbuffer gets RGBA8 drawable size. */
    CHECK(qs_gles_drawable_storage(&gles, 0x8D41u, 480u, 320u) == QS_OK);
    CHECK(qs_gles_find_renderbuffer(&gles, 1u)->width == 480u);
    CHECK(qs_gles_find_renderbuffer(&gles, 1u)->height == 320u);
    CHECK(qs_gles_find_renderbuffer(&gles, 1u)->format == 0x8058u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetRenderbufferParameterivOES", 0x8D41u,
                0x8D42u, 0x21000u, 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21000u, &v) == QS_OK && v == 480u);
    CHECK(call4(&ib, &mem, &cpu, "_glGetRenderbufferParameterivOES", 0x8D41u,
                0x8D43u, 0x21000u, 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21000u, &v) == QS_OK && v == 320u);
    CHECK(qs_gles_drawable_storage(NULL, 0x8D41u, 480u, 320u) == QS_ERR_ARG);
    CHECK(qs_gles_drawable_storage(&gles, 0x8D41u, 0u, 320u) == QS_ERR_ARG);
    CHECK(call4(&ib, &mem, &cpu, "_glBindRenderbufferOES", 0x8D41u, 0u, 0,
                0) == QS_OK);
    CHECK(qs_gles_drawable_storage(&gles, 0x8D41u, 480u, 320u) ==
          QS_ERR_NOT_FOUND);
    CHECK(call4(&ib, &mem, &cpu, "_glBindFramebuffer", 0x8D40u, 3u, 0, 0) ==
          QS_OK);
    CHECK(get_int(&ib, &mem, &cpu, 0x8CA6u) == 3u);
    CHECK(call4(&ib, &mem, &cpu, "_glBindFramebufferOES", 0x8D40u, 2u, 0,
                0) == QS_OK);
    CHECK(get_int(&ib, &mem, &cpu, 0x8CA6u) == 2u);
    CHECK(call4(&ib, &mem, &cpu, "_glCheckFramebufferStatus", 0x8D40u, 0, 0,
                0) == QS_OK);
    CHECK(cpu.r[0] == 0x8CD5u);
    CHECK(call4(&ib, &mem, &cpu, "_glCheckFramebufferStatusOES", 0x8D40u, 0,
                0, 0) == QS_OK);
    CHECK(cpu.r[0] == 0x8CD5u);
    CHECK(gles.framebuffer_checks == 2u);
    CHECK(qs_mem_write32(&mem, 0x24080u, 2u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glDeleteFramebuffersOES", 1u, 0x24080u, 0,
                0) == QS_OK);
    CHECK(qs_gles_find_framebuffer(&gles, 2u) == NULL);
    CHECK(get_int(&ib, &mem, &cpu, 0x8CA6u) == 0u);
    CHECK(qs_mem_write32(&mem, 0x24084u, 1u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glDeleteRenderbuffers", 1u, 0x24084u, 0,
                0) == QS_OK);
    CHECK(qs_gles_find_renderbuffer(&gles, 1u) == NULL);
    CHECK(get_int(&ib, &mem, &cpu, 0x8CA7u) == 0u);

    /* ---- host framebuffer readback (software backing path) ----------- */
    {
        QsGlFramebuffer *hfb = qs_gles_framebuffer_mut(&gles, 3u);
        uint8_t *rb = (uint8_t *)calloc(32u, 1u);
        uint8_t outpx[32];
        CHECK(hfb != NULL);
        if (hfb != NULL && rb != NULL) {
            uint32_t ri;
            hfb->width = 4u;
            hfb->height = 2u;
            hfb->color = rb;
            for (ri = 0u; ri < 8u; ri++) {
                rb[ri * 4u + 0u] = (uint8_t)(ri + 1u);
                rb[ri * 4u + 1u] = (uint8_t)(ri + 11u);
                rb[ri * 4u + 2u] = (uint8_t)(ri + 21u);
                rb[ri * 4u + 3u] = 255u;
            }
            memset(outpx, 0, sizeof outpx);
            CHECK(qs_gles_readback_rgba(&gles, 3u, 0u, 0u, 4u, 2u, outpx,
                                        32u) == QS_OK);
            CHECK(outpx[0] == 1u && outpx[1] == 11u && outpx[2] == 21u);
            CHECK(outpx[28] == 8u && outpx[29] == 18u && outpx[30] == 28u);
            memset(outpx, 0, sizeof outpx);
            CHECK(qs_gles_readback_rgba(&gles, 3u, 1u, 1u, 2u, 1u, outpx,
                                        32u) == QS_OK);
            CHECK(outpx[0] == 6u && outpx[1] == 16u && outpx[2] == 26u);
            CHECK(outpx[4] == 7u && outpx[5] == 17u && outpx[6] == 27u);
            CHECK(qs_gles_readback_rgba(&gles, 3u, 0u, 0u, 4u, 2u, NULL,
                                        32u) == QS_ERR_ARG);
            CHECK(qs_gles_readback_rgba(&gles, 3u, 0u, 0u, 8u, 8u, outpx,
                                        32u) == QS_ERR_ARG);
            CHECK(qs_gles_readback_rgba(&gles, 99u, 0u, 0u, 2u, 2u, outpx,
                                        32u) == QS_ERR_NOT_FOUND);
            CHECK(qs_gles_readback_rgba(&gles, 0u, 0u, 0u, 2u, 2u, outpx,
                                        32u) == QS_ERR_UNSUPPORTED);
            hfb->color = NULL;
            free(rb);
        }
    }

    /* ---- state, draws, readback, sync -------------------------------- */
    CHECK(call4(&ib, &mem, &cpu, "_glViewport", 1u, 2u, 640u, 480u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glGetIntegerv", 0x0BA2u, 0x21060u, 0, 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21060u, &v) == QS_OK && v == 1u);
    CHECK(qs_mem_read32(&mem, 0x21064u, &v) == QS_OK && v == 2u);
    CHECK(qs_mem_read32(&mem, 0x21068u, &v) == QS_OK && v == 640u);
    CHECK(qs_mem_read32(&mem, 0x2106Cu, &v) == QS_OK && v == 480u);
    CHECK(get_float(&ib, &mem, &cpu, 0x0BA2u, 0u) == 1.0f);
    CHECK(get_float(&ib, &mem, &cpu, 0x0BA2u, 1u) == 2.0f);
    CHECK(get_float(&ib, &mem, &cpu, 0x0BA2u, 2u) == 640.0f);
    CHECK(get_float(&ib, &mem, &cpu, 0x0BA2u, 3u) == 480.0f);
    CHECK(call4(&ib, &mem, &cpu, "_glScissor", 3u, 4u, 5u, 6u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glGetIntegerv", 0x0C10u, 0x21070u, 0, 0) ==
          QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21070u, &v) == QS_OK && v == 3u);
    CHECK(qs_mem_read32(&mem, 0x21078u, &v) == QS_OK && v == 5u);
    CHECK(get_float(&ib, &mem, &cpu, 0x0C10u, 3u) == 6.0f);
    CHECK(call4(&ib, &mem, &cpu, "_glEnable", 0x0B71u, 0, 0, 0) == QS_OK);
    CHECK(gles.enabled_count == 1u && gles.enabled[0] == 0x0B71u);
    CHECK(call4(&ib, &mem, &cpu, "_glEnable", 0x0B71u, 0, 0, 0) == QS_OK);
    CHECK(gles.enabled_count == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glEnable", 0x0BE2u, 0, 0, 0) == QS_OK);
    CHECK(gles.enabled_count == 2u);
    CHECK(call4(&ib, &mem, &cpu, "_glDisable", 0x0B71u, 0, 0, 0) == QS_OK);
    CHECK(gles.enabled_count == 1u && gles.enabled[0] == 0x0BE2u);
    CHECK(call4(&ib, &mem, &cpu, "_glClearColor", 0x3E800000u, 0x3F000000u,
                0x3F400000u, 0x3F800000u) == QS_OK);
    CHECK(gles.clear_color[0] == 0.25f);
    CHECK(gles.clear_color[1] == 0.5f);
    CHECK(gles.clear_color[2] == 0.75f);
    CHECK(gles.clear_color[3] == 1.0f);
    CHECK(call4(&ib, &mem, &cpu, "_glClearDepthf", 0x3F000000u, 0, 0, 0) ==
          QS_OK);
    CHECK(gles.clear_depth == 0.5f);
    CHECK(call4(&ib, &mem, &cpu, "_glClearStencil", 7u, 0, 0, 0) == QS_OK);
    CHECK(gles.clear_stencil == 7u);
    CHECK(call4(&ib, &mem, &cpu, "_glClear", 0x4000u, 0, 0, 0) == QS_OK);
    CHECK(gles.clear_calls == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glDrawArrays", 4u, 0u, 3u, 0) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glDrawElements", 4u, 6u, 0x1403u, 0) ==
          QS_OK);
    CHECK(gles.draw_calls == 2u);
    CHECK(gles.draw_arrays_calls == 1u);
    CHECK(gles.draw_elements_calls == 1u);
    for (i = 0u; i < 32u; i++) {
        CHECK(qs_mem_write8(&mem, 0x20500u + i, 0xFFu) == QS_OK);
    }
    stack_put32(&mem, 0u, 0x1908u);
    stack_put32(&mem, 4u, 0x1401u);
    stack_put32(&mem, 8u, 0x20500u);
    CHECK(call4(&ib, &mem, &cpu, "_glReadPixels", 0u, 0u, 4u, 2u) == QS_OK);
    for (i = 0u; i < 32u; i++) {
        v = 0xFFu;
        CHECK(qs_mem_read8(&mem, 0x20500u + i, &v) == QS_OK);
        CHECK(v == 0u);
    }
    CHECK(gles.read_pixels_calls == 1u);
    CHECK(gles.read_pixels_bytes == 32u);
    /* Null pixels is tolerated and does not count bytes. */
    stack_put32(&mem, 8u, 0u);
    CHECK(call4(&ib, &mem, &cpu, "_glReadPixels", 0u, 0u, 4u, 2u) == QS_OK);
    CHECK(gles.read_pixels_calls == 2u);
    CHECK(gles.read_pixels_bytes == 32u);
    CHECK(qs_mem_write32(&mem, 0x21080u, 0x12345678u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glGetQueryObjectuivEXT", 1u, 0x8866u,
                0x21080u, 0) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x21080u, &v) == QS_OK && v == 0u);
    CHECK(call4(&ib, &mem, &cpu, "_glFenceSyncAPPLE", 0x9117u, 0u, 0, 0) ==
          QS_OK);
    v = cpu.r[0];
    CHECK(v != 0u);
    CHECK(call4(&ib, &mem, &cpu, "_glFenceSyncAPPLE", 0x9117u, 0u, 0, 0) ==
          QS_OK);
    CHECK(cpu.r[0] != 0u && cpu.r[0] != v);
    CHECK(call4(&ib, &mem, &cpu, "_glClientWaitSyncAPPLE", v, 0u, 1u, 0) ==
          QS_OK);
    CHECK(cpu.r[0] == 0x911Cu);
    CHECK(call4(&ib, &mem, &cpu, "_glUniform1i", 1u, 3u, 0, 0) == QS_OK);
    CHECK(gles.uniform_calls == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glVertexAttribPointer", 0u, 4u, 0x1406u,
                0u) == QS_OK);
    CHECK(gles.attrib_calls == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glFinish", 0, 0, 0, 0) == QS_OK);
    CHECK(gles.state_calls >= 1u);
    CHECK(call4(&ib, &mem, &cpu, "_glActiveTexture", 0x84C1u, 0, 0, 0) ==
          QS_OK);
    CHECK(get_int(&ib, &mem, &cpu, 0x84E0u) == 0x84C1u);
    /* Null output pointers are tolerated. */
    CHECK(call4(&ib, &mem, &cpu, "_glGetIntegerv", 0x0D33u, 0u, 0, 0) ==
          QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glShaderSource", 1u, 0u, 0u, 0u) == QS_OK);
    CHECK(gles.import_calls > 100u);
    CHECK(call4(&ib, &mem, &cpu, "_glDeleteShader", 1u, 0, 0, 0) == QS_OK);
    CHECK(qs_gles_find_shader(&gles, 1u) == NULL);
    CHECK(call4(&ib, &mem, &cpu, "_glDeleteProgram", 1u, 0, 0, 0) == QS_OK);
    CHECK(qs_gles_find_program(&gles, 1u) == NULL);
    CHECK(get_int(&ib, &mem, &cpu, 0x8B8Du) == 0u);

    qs_gles_destroy(&gles);
    qs_import_destroy(&ib);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
    printf("qs_gles_tests: %d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
