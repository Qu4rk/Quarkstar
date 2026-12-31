/* Synthetic tests for the real-GLES forwarding bridge in qs_gles/qs_gles_real.
 * No game data and no ANGLE DLLs: a fake GLES API table records calls and
 * simulates a 2x2 texture shader readback. */
#include "qs_gles.h"
#include "qs_gles_real.h"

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

typedef struct FakeGl {
    int create_shader_calls;
    int create_program_calls;
    int compile_calls;
    int link_calls;
    int attach_calls;
    int use_program_calls;
    int tex_gen_calls;
    int buf_gen_calls;
    int tex_upload_calls;
    int tex_param_calls;
    int buffer_data_calls;
    int buffer_sub_data_calls;
    intptr_t sub_offset;
    intptr_t sub_size;
    unsigned char sub_buf[16];
    int draw_arrays_calls;
    int read_pixels_calls;
    int uniform4fv_calls;
    int uniform1i_calls;
    int uniform_matrix_calls;
    int attrib_pointer_calls;
    int client_pointer_nonnull;
    int delete_shader_calls;
    int delete_program_calls;
    unsigned int last_shader;
    unsigned int last_program;
    unsigned int bound_tex;
    unsigned int bound_buf;
    unsigned int gen_tex_next;
    unsigned int gen_buf_next;
    int tex_w;
    int tex_h;
    unsigned char tex[16];
    float color[4];
    float vb_first;
    float client_first;
    int last_tex_pname;
    int last_tex_param;
    int last_uniform1i_loc;
    int last_uniform1i_val;
    int bind_renderbuffer_calls;
    int renderbuffer_storage_calls;
    unsigned int bound_rb;
    unsigned int last_rb_format;
    int last_rb_w;
    int last_rb_h;
    unsigned int gen_rb_next;
} FakeGl;

static FakeGl *g_fake;

static unsigned int f_create_shader(unsigned int type) {
    FakeGl *f = g_fake;
    (void)type;
    f->create_shader_calls++;
    f->last_shader = 100u + (unsigned int)f->create_shader_calls;
    return f->last_shader;
}

static unsigned int f_create_program(void) {
    FakeGl *f = g_fake;
    f->create_program_calls++;
    f->last_program = 200u + (unsigned int)f->create_program_calls;
    return f->last_program;
}

static void f_attach_shader(unsigned int program, unsigned int shader) {
    FakeGl *f = g_fake;
    (void)program;
    (void)shader;
    f->attach_calls++;
}

static void f_shader_source(unsigned int shader, int count,
                            const char *const *strings, const int *lengths) {
    (void)shader;
    (void)count;
    (void)strings;
    (void)lengths;
}

static void f_compile_shader(unsigned int shader) {
    (void)shader;
    g_fake->compile_calls++;
}

static void f_link_program(unsigned int program) {
    (void)program;
    g_fake->link_calls++;
}

static void f_use_program(unsigned int program) {
    (void)program;
    g_fake->use_program_calls++;
}

static void f_delete_shader(unsigned int shader) {
    (void)shader;
    g_fake->delete_shader_calls++;
}

static void f_delete_program(unsigned int program) {
    (void)program;
    g_fake->delete_program_calls++;
}

static void f_get_shader_iv(unsigned int shader, unsigned int pname,
                            int *params) {
    (void)shader;
    if (pname == 0x8B81u) { /* GL_COMPILE_STATUS */
        *params = 1;
    } else if (pname == 0x8B84u) { /* GL_INFO_LOG_LENGTH */
        *params = 1;
    } else {
        *params = 0;
    }
}

static void f_get_program_iv(unsigned int program, unsigned int pname,
                             int *params) {
    (void)program;
    if (pname == 0x8B82u || pname == 0x8B86u || pname == 0x8B89u) {
        *params = 1;
    } else if (pname == 0x8B84u) {
        *params = 1;
    } else {
        *params = 0;
    }
}

static int f_get_attrib_location(unsigned int program, const char *name) {
    (void)program;
    return strcmp(name, "a_pos") == 0 ? 0 : -1;
}

static int f_get_uniform_location(unsigned int program, const char *name) {
    (void)program;
    if (strcmp(name, "u_color") == 0) {
        return 0;
    }
    if (strcmp(name, "u_tex") == 0) {
        return 1;
    }
    return -1;
}

static void f_gen_textures(int n, unsigned int *textures) {
    int i;
    FakeGl *f = g_fake;
    f->tex_gen_calls++;
    for (i = 0; i < n; i++) {
        textures[i] = ++f->gen_tex_next;
    }
}

static void f_delete_textures(int n, const unsigned int *textures) {
    (void)n;
    (void)textures;
}

static void f_gen_buffers(int n, unsigned int *buffers) {
    int i;
    FakeGl *f = g_fake;
    f->buf_gen_calls++;
    for (i = 0; i < n; i++) {
        buffers[i] = ++f->gen_buf_next;
    }
}

static void f_delete_buffers(int n, const unsigned int *buffers) {
    (void)n;
    (void)buffers;
}

static void f_active_texture(unsigned int texture) {
    (void)texture;
}

static void f_bind_texture(unsigned int target, unsigned int texture) {
    (void)target;
    g_fake->bound_tex = texture;
}

static void f_bind_buffer(unsigned int target, unsigned int buffer) {
    (void)target;
    g_fake->bound_buf = buffer;
}

static void f_tex_image_2d(unsigned int target, int level, int internalformat,
                           int width, int height, int border,
                           unsigned int format, unsigned int type,
                           const void *pixels) {
    FakeGl *f = g_fake;
    (void)target;
    (void)level;
    (void)internalformat;
    (void)border;
    (void)format;
    (void)type;
    f->tex_upload_calls++;
    f->tex_w = width;
    f->tex_h = height;
    memset(f->tex, 0, sizeof f->tex);
    if (pixels != NULL && width * height * 4 <= (int)sizeof f->tex) {
        memcpy(f->tex, pixels, (size_t)width * (size_t)height * 4u);
    }
}

static void f_tex_parameter_i(unsigned int target, unsigned int pname,
                              int param) {
    (void)target;
    g_fake->tex_param_calls++;
    g_fake->last_tex_pname = (int)pname;
    g_fake->last_tex_param = param;
}

static void f_buffer_data(unsigned int target, intptr_t size, const void *data,
                          unsigned int usage) {
    FakeGl *f = g_fake;
    (void)target;
    (void)usage;
    f->buffer_data_calls++;
    if (data != NULL && size >= 4) {
        memcpy(&f->vb_first, data, sizeof f->vb_first);
    }
}

static void f_buffer_sub_data(unsigned int target, intptr_t offset,
                              intptr_t size, const void *data) {
    FakeGl *f = g_fake;
    (void)target;
    f->buffer_sub_data_calls++;
    f->sub_offset = offset;
    f->sub_size = size;
    if (data != NULL && size > 0 && size <= (intptr_t)sizeof f->sub_buf) {
        memcpy(f->sub_buf, data, (size_t)size);
    }
}

static void f_enable_vertex_attrib_array(unsigned int index) {
    (void)index;
}

static void f_disable_vertex_attrib_array(unsigned int index) {
    (void)index;
}

static void f_vertex_attrib_pointer(unsigned int index, int size,
                                    unsigned int type,
                                    unsigned char normalized, int stride,
                                    const void *pointer) {
    FakeGl *f = g_fake;
    (void)index;
    (void)size;
    (void)type;
    (void)normalized;
    (void)stride;
    f->attrib_pointer_calls++;
    if (pointer != NULL) {
        f->client_pointer_nonnull++;
        memcpy(&f->client_first, pointer, sizeof f->client_first);
    }
}

static void f_uniform_1i(int location, int v0) {
    g_fake->uniform1i_calls++;
    g_fake->last_uniform1i_loc = location;
    g_fake->last_uniform1i_val = v0;
}

static void f_uniform_4fv(int location, int count, const float *value) {
    (void)location;
    (void)count;
    g_fake->uniform4fv_calls++;
    if (value != NULL) {
        memcpy(g_fake->color, value, sizeof g_fake->color);
    }
}

static void f_uniform_matrix_4fv(int location, int count,
                                 unsigned char transpose,
                                 const float *value) {
    (void)location;
    (void)count;
    (void)transpose;
    (void)value;
    g_fake->uniform_matrix_calls++;
}

static void f_viewport(int x, int y, int width, int height) {
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}

static void f_clear_color(float r, float g, float b, float a) {
    (void)r;
    (void)g;
    (void)b;
    (void)a;
}

static void f_clear(unsigned int mask) {
    (void)mask;
}

static void f_draw_arrays(unsigned int mode, int first, int count) {
    (void)mode;
    (void)first;
    (void)count;
    g_fake->draw_arrays_calls++;
}

static void f_draw_elements(unsigned int mode, int count, unsigned int type,
                            const void *indices) {
    (void)mode;
    (void)count;
    (void)type;
    (void)indices;
}

static void f_read_pixels(int x, int y, int width, int height,
                          unsigned int format, unsigned int type,
                          void *pixels) {
    FakeGl *f = g_fake;
    unsigned char *out = (unsigned char *)pixels;
    int px, py, c;
    (void)format;
    (void)type;
    f->read_pixels_calls++;
    for (py = 0; py < height; py++) {
        for (px = 0; px < width; px++) {
            int tx = (x + px) < 32 ? 0 : 1;
            int ty = (y + py) < 32 ? 0 : 1;
            for (c = 0; c < 4; c++) {
                float v = (float)f->tex[(ty * 2 + tx) * 4 + c] * f->color[c];
                if (v < 0.0f) {
                    v = 0.0f;
                }
                if (v > 255.0f) {
                    v = 255.0f;
                }
                out[(py * width + px) * 4 + c] = (unsigned char)v;
            }
        }
    }
}

static const unsigned char *f_get_string(unsigned int name) {
    (void)name;
    return (const unsigned char *)"Fake ANGLE GLES";
}

static unsigned int f_get_error(void) {
    return 0u;
}

static void f_get_integerv(unsigned int pname, int *params) {
    (void)pname;
    if (params != NULL) {
        params[0] = 0;
    }
}

static unsigned int f_check_framebuffer_status(unsigned int target) {
    (void)target;
    return 0x8CD5u; /* GL_FRAMEBUFFER_COMPLETE */
}

static void f_gen_renderbuffers(int n, unsigned int *renderbuffers) {
    int i;
    for (i = 0; i < n; i++) {
        renderbuffers[i] = g_fake->gen_rb_next++;
    }
}

static void f_bind_renderbuffer(unsigned int target, unsigned int rb) {
    (void)target;
    g_fake->bind_renderbuffer_calls++;
    g_fake->bound_rb = rb;
}

static void f_renderbuffer_storage(unsigned int target,
                                   unsigned int internalformat, int width,
                                   int height) {
    (void)target;
    g_fake->renderbuffer_storage_calls++;
    g_fake->last_rb_format = internalformat;
    g_fake->last_rb_w = width;
    g_fake->last_rb_h = height;
}

static void stack_put32(QsGuestMemory *mem, uint32_t off, uint32_t v) {
    (void)qs_mem_write32(mem, TEST_SP + off, v);
}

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

static uint32_t put_cstr(QsGuestMemory *mem, uint32_t addr, const char *s) {
    uint32_t n = (uint32_t)strlen(s) + 1u;
    (void)qs_mem_write(mem, addr, (const uint8_t *)s, n);
    return addr;
}

static int close_enough(int got, int want) {
    int d = got - want;
    return d >= -2 && d <= 2;
}

int main(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsGles gles;
    QsImportBridge ib;
    QsCpu cpu;
    FakeGl fake;
    QsGlesRealApi api;
    uint32_t shader_v, shader_f, prog, tex, buf;
    uint32_t loc_pos, loc_color, loc_tex;
    uint32_t out = 0x21000u;
    uint32_t pixels_addr = 0x22000u;
    uint32_t verts_addr = 0x23000u;
    uint32_t color_addr = 0x23100u;
    uint32_t read_addr = 0x23200u;
    uint32_t strs_addr = 0x23300u;
    uint32_t matrix_addr = 0x23400u;
    uint32_t src_v = 0x20000u, src_f = 0x20400u;
    uint32_t i;
    unsigned char pixels[16] = {
        255, 0, 0, 255, 0, 255, 0, 255,
        0, 0, 255, 255, 255, 255, 255, 255,
    };
    float verts[8] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
    float color[4] = {1.0f, 0.5f, 0.25f, 1.0f};
    float matrix[16];
    const char *vsrc =
        "attribute vec2 a_pos;\n"
        "varying vec2 v_uv;\n"
        "void main() {\n"
        "  v_uv = a_pos * 0.5 + 0.5;\n"
        "  gl_Position = vec4(a_pos, 0.0, 1.0);\n"
        "}\n";
    const char *fsrc =
        "precision mediump float;\n"
        "varying vec2 v_uv;\n"
        "uniform vec4 u_color;\n"
        "uniform sampler2D u_tex;\n"
        "void main() {\n"
        "  gl_FragColor = texture2D(u_tex, v_uv) * u_color;\n"
        "}\n";
    int coords[4][2] = {{16, 16}, {48, 16}, {16, 48}, {48, 48}};
    unsigned char expected[4][4] = {
        {255, 0, 0, 255},
        {0, 127, 0, 255},
        {0, 0, 63, 255},
        {255, 127, 63, 255},
    };

    memset(&fake, 0, sizeof fake);
    fake.gen_tex_next = 300u;
    fake.gen_buf_next = 400u;
    fake.gen_rb_next = 500u;
    g_fake = &fake;

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x100000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "gles-angle") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    qs_gles_init(&gles, &mem, &heap);
    CHECK(qs_import_init(&ib) == QS_OK);
    CHECK(qs_gles_register_imports(&ib, &gles) == QS_OK);

    memset(&api, 0, sizeof api);
    api.create_shader = f_create_shader;
    api.create_program = f_create_program;
    api.attach_shader = f_attach_shader;
    api.shader_source = f_shader_source;
    api.compile_shader = f_compile_shader;
    api.link_program = f_link_program;
    api.use_program = f_use_program;
    api.delete_shader = f_delete_shader;
    api.delete_program = f_delete_program;
    api.get_shader_iv = f_get_shader_iv;
    api.get_program_iv = f_get_program_iv;
    api.get_attrib_location = f_get_attrib_location;
    api.get_uniform_location = f_get_uniform_location;
    api.gen_textures = f_gen_textures;
    api.delete_textures = f_delete_textures;
    api.gen_buffers = f_gen_buffers;
    api.delete_buffers = f_delete_buffers;
    api.active_texture = f_active_texture;
    api.bind_texture = f_bind_texture;
    api.bind_buffer = f_bind_buffer;
    api.tex_image_2d = f_tex_image_2d;
    api.tex_parameter_i = f_tex_parameter_i;
    api.buffer_data = f_buffer_data;
    api.buffer_sub_data = f_buffer_sub_data;
    api.enable_vertex_attrib_array = f_enable_vertex_attrib_array;
    api.disable_vertex_attrib_array = f_disable_vertex_attrib_array;
    api.vertex_attrib_pointer = f_vertex_attrib_pointer;
    api.uniform_1i = f_uniform_1i;
    api.uniform_4fv = f_uniform_4fv;
    api.uniform_matrix_4fv = f_uniform_matrix_4fv;
    api.viewport = f_viewport;
    api.clear_color = f_clear_color;
    api.clear = f_clear;
    api.draw_arrays = f_draw_arrays;
    api.draw_elements = f_draw_elements;
    api.read_pixels = f_read_pixels;
    api.get_string = f_get_string;
    api.get_error = f_get_error;
    api.get_integerv = f_get_integerv;
    api.check_framebuffer_status = f_check_framebuffer_status;
    api.gen_renderbuffers = f_gen_renderbuffers;
    api.bind_renderbuffer = f_bind_renderbuffer;
    api.renderbuffer_storage = f_renderbuffer_storage;

    CHECK(qs_gles_real_attach_api(&gles, &api) == QS_OK);
    CHECK(qs_gles_real_active(&gles) == 1);

    /* Real GL strings are forwarded through the guest import. */
    CHECK(call4(&ib, &mem, &cpu, "_glGetString", 0x1F01u, 0, 0, 0) == QS_OK);
    {
        char s[64];
        uint32_t k;
        for (k = 0u; k + 1u < sizeof s; k++) {
            uint32_t ch = 0u;
            (void)qs_mem_read8(&mem, cpu.r[0] + k, &ch);
            s[k] = (char)ch;
            if (ch == 0u) {
                break;
            }
        }
        s[sizeof s - 1u] = '\0';
        CHECK(strcmp(s, "Fake ANGLE GLES") == 0);
    }

    put_cstr(&mem, src_v, vsrc);
    put_cstr(&mem, src_f, fsrc);
    put_cstr(&mem, 0x20800u, "a_pos");
    put_cstr(&mem, 0x20840u, "u_color");
    put_cstr(&mem, 0x20880u, "u_tex");
    CHECK(call4(&ib, &mem, &cpu, "_glCreateShader", 0x8B31u, 0, 0, 0) ==
          QS_OK);
    shader_v = cpu.r[0];
    CHECK(call4(&ib, &mem, &cpu, "_glCreateShader", 0x8B30u, 0, 0, 0) ==
          QS_OK);
    shader_f = cpu.r[0];
    CHECK(qs_gles_find_shader(&gles, shader_v)->real_name == 101u);
    CHECK(qs_gles_find_shader(&gles, shader_f)->real_name == 102u);
    CHECK(fake.create_shader_calls == 2);
    (void)qs_mem_write32(&mem, strs_addr, src_v);
    CHECK(call4(&ib, &mem, &cpu, "_glShaderSource", shader_v, 1u, strs_addr,
                0u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glCompileShader", shader_v, 0, 0, 0) ==
          QS_OK);
    (void)qs_mem_write32(&mem, strs_addr, src_f);
    CHECK(call4(&ib, &mem, &cpu, "_glShaderSource", shader_f, 1u, strs_addr,
                0u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glCompileShader", shader_f, 0, 0, 0) ==
          QS_OK);
    CHECK(fake.compile_calls == 2);
    CHECK(call4(&ib, &mem, &cpu, "_glGetShaderiv", shader_v, 0x8B81u, out,
                0) == QS_OK);
    {
        uint32_t v = 0u;
        (void)qs_mem_read32(&mem, out, &v);
        CHECK(v == 1u);
    }
    CHECK(call4(&ib, &mem, &cpu, "_glCreateProgram", 0, 0, 0, 0) == QS_OK);
    prog = cpu.r[0];
    CHECK(qs_gles_find_program(&gles, prog)->real_name == 201u);
    CHECK(call4(&ib, &mem, &cpu, "_glAttachShader", prog, shader_v, 0, 0) ==
          QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glAttachShader", prog, shader_f, 0, 0) ==
          QS_OK);
    CHECK(fake.attach_calls == 2);
    CHECK(call4(&ib, &mem, &cpu, "_glLinkProgram", prog, 0, 0, 0) == QS_OK);
    CHECK(fake.link_calls == 1);
    CHECK(call4(&ib, &mem, &cpu, "_glGetProgramiv", prog, 0x8B82u, out, 0) ==
          QS_OK);
    {
        uint32_t v = 0u;
        (void)qs_mem_read32(&mem, out, &v);
        CHECK(v == 1u);
    }
    CHECK(call4(&ib, &mem, &cpu, "_glUseProgram", prog, 0, 0, 0) == QS_OK);
    CHECK(fake.use_program_calls == 1);
    CHECK(call4(&ib, &mem, &cpu, "_glGetAttribLocation", prog, 0x20800u, 0,
                0) == QS_OK);
    loc_pos = cpu.r[0];
    CHECK(call4(&ib, &mem, &cpu, "_glGetUniformLocation", prog, 0x20840u, 0,
                0) == QS_OK);
    loc_color = cpu.r[0];
    CHECK(call4(&ib, &mem, &cpu, "_glGetUniformLocation", prog, 0x20880u, 0,
                0) == QS_OK);
    loc_tex = cpu.r[0];
    CHECK(loc_pos == 0u && loc_color == 0u && loc_tex == 1u);

    /* Texture upload, parameters and handle mapping. */
    CHECK(call4(&ib, &mem, &cpu, "_glGenTextures", 1u, out, 0, 0) == QS_OK);
    (void)qs_mem_read32(&mem, out, &tex);
    CHECK(tex == 1u && fake.tex_gen_calls == 1);
    CHECK(qs_gles_find_texture(&gles, tex)->real_name == 301u);
    CHECK(call4(&ib, &mem, &cpu, "_glActiveTexture", 0x84C0u, 0, 0, 0) ==
          QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glBindTexture", 0x0DE1u, tex, 0, 0) ==
          QS_OK);
    CHECK(fake.bound_tex == 301u);
    CHECK(call4(&ib, &mem, &cpu, "_glTexParameteri", 0x0DE1u, 0x2801u,
                0x2600u, 0) == QS_OK);
    CHECK(fake.tex_param_calls == 1 && fake.last_tex_pname == 0x2801 &&
          fake.last_tex_param == 0x2600);
    (void)qs_mem_write(&mem, pixels_addr, pixels, 16u);
    stack_put32(&mem, 0u, 2u);
    stack_put32(&mem, 4u, 0u);
    stack_put32(&mem, 8u, 0x1908u);
    stack_put32(&mem, 12u, 0x1401u);
    stack_put32(&mem, 16u, pixels_addr);
    CHECK(call4(&ib, &mem, &cpu, "_glTexImage2D", 0x0DE1u, 0u, 0x1908u, 2u) ==
          QS_OK);
    CHECK(fake.tex_upload_calls == 1 && fake.tex_w == 2 && fake.tex_h == 2);
    CHECK(memcmp(fake.tex, pixels, 16u) == 0);

    /* VBO upload + attribute pointer. */
    CHECK(call4(&ib, &mem, &cpu, "_glGenBuffers", 1u, out, 0, 0) == QS_OK);
    (void)qs_mem_read32(&mem, out, &buf);
    CHECK(buf == 1u && qs_gles_find_buffer(&gles, buf)->real_name == 401u);
    CHECK(call4(&ib, &mem, &cpu, "_glBindBuffer", 0x8892u, buf, 0, 0) ==
          QS_OK);
    CHECK(fake.bound_buf == 401u);
    (void)qs_mem_write(&mem, verts_addr, (const uint8_t *)verts,
                       sizeof verts);
    CHECK(call4(&ib, &mem, &cpu, "_glBufferData", 0x8892u, sizeof verts,
                verts_addr, 0x88E4u) == QS_OK);
    CHECK(fake.buffer_data_calls == 1 && fake.vb_first == -1.0f);
    /* Map/unmap writeback: guest writes into the mapped copy, unmap copies
     * back to the shadow buffer and uploads through the real backend. */
    CHECK(call4(&ib, &mem, &cpu, "_glMapBufferRangeEXT", 0x8892u, 4u, 8u, 6u) ==
          QS_OK);
    {
        uint32_t map_addr = cpu.r[0];
        static const unsigned char pat[8] = {9, 8, 7, 6, 5, 4, 3, 2};
        const QsGlBuffer *sfb;
        CHECK(map_addr != 0u);
        (void)qs_mem_write(&mem, map_addr, pat, 8u);
        CHECK(call4(&ib, &mem, &cpu, "_glUnmapBufferOES", 0x8892u, 0, 0, 0) ==
              QS_OK);
        CHECK(cpu.r[0] == 1u);
        CHECK(fake.buffer_sub_data_calls == 1);
        CHECK(fake.sub_offset == 4 && fake.sub_size == 8);
        CHECK(memcmp(fake.sub_buf, pat, 8u) == 0);
        sfb = qs_gles_find_buffer(&gles, buf);
        CHECK(sfb != NULL && memcmp(sfb->data + 4, pat, 8u) == 0);
        CHECK(sfb != NULL && sfb->map_addr == 0u);
    }
    CHECK(call4(&ib, &mem, &cpu, "_glEnableVertexAttribArray", loc_pos, 0, 0,
                0) == QS_OK);
    stack_put32(&mem, 0u, 0u);
    stack_put32(&mem, 4u, 0u);
    CHECK(call4(&ib, &mem, &cpu, "_glVertexAttribPointer", loc_pos, 2u,
                0x1406u, 0u) == QS_OK);
    CHECK(fake.attrib_pointer_calls == 1 && fake.client_pointer_nonnull == 0);

    /* Uniforms, draw and readback. */
    CHECK(call4(&ib, &mem, &cpu, "_glUniform1i", loc_tex, 0, 0, 0) == QS_OK);
    CHECK(fake.uniform1i_calls == 1 && fake.last_uniform1i_loc == 1 &&
          fake.last_uniform1i_val == 0);
    (void)qs_mem_write(&mem, color_addr, (const uint8_t *)color,
                       sizeof color);
    CHECK(call4(&ib, &mem, &cpu, "_glUniform4fv", loc_color, 1u, color_addr,
                0) == QS_OK);
    CHECK(fake.uniform4fv_calls == 1 && fake.color[1] == 0.5f &&
          fake.color[2] == 0.25f);
    CHECK(call4(&ib, &mem, &cpu, "_glViewport", 0u, 0u, 64u, 64u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glClearColor", 0u, 0u, 0u, 0u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glClear", 0x00004000u, 0, 0, 0) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glDrawArrays", 0x0005u, 0u, 4u, 0) ==
          QS_OK);
    CHECK(fake.draw_arrays_calls == 1);
    for (i = 0u; i < 4u; i++) {
        unsigned char got[4] = {0, 0, 0, 0};
        (void)qs_mem_write(&mem, read_addr, got, 4u);
        stack_put32(&mem, 0u, 0x1908u);
        stack_put32(&mem, 4u, 0x1401u);
        stack_put32(&mem, 8u, read_addr);
        CHECK(call4(&ib, &mem, &cpu, "_glReadPixels",
                    (uint32_t)coords[i][0], (uint32_t)coords[i][1], 1u,
                    1u) == QS_OK);
        (void)qs_mem_read(&mem, read_addr, got, 4u);
        CHECK(close_enough(got[0], expected[i][0]));
        CHECK(close_enough(got[1], expected[i][1]));
        CHECK(close_enough(got[2], expected[i][2]));
        CHECK(close_enough(got[3], expected[i][3]));
    }
    CHECK(fake.read_pixels_calls == 4);

    /* Client-side vertex array path: host copy is armed at draw time. */
    CHECK(call4(&ib, &mem, &cpu, "_glBindBuffer", 0x8892u, 0u, 0, 0) ==
          QS_OK);
    stack_put32(&mem, 0u, 0u);
    stack_put32(&mem, 4u, verts_addr);
    CHECK(call4(&ib, &mem, &cpu, "_glVertexAttribPointer", loc_pos, 2u,
                0x1406u, 0u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_glDrawArrays", 0x0005u, 0u, 4u, 0) ==
          QS_OK);
    CHECK(fake.draw_arrays_calls == 2);
    CHECK(fake.client_pointer_nonnull == 1 && fake.client_first == -1.0f);

    /* Matrix uniform forwarding. */
    for (i = 0u; i < 16u; i++) {
        matrix[i] = (float)i;
    }
    (void)qs_mem_write(&mem, matrix_addr, (const uint8_t *)matrix,
                       sizeof matrix);
    CHECK(call4(&ib, &mem, &cpu, "_glUniformMatrix4fv", 0u, 1u, 0u,
                matrix_addr) == QS_OK);
    CHECK(fake.uniform_matrix_calls == 1);

    /* Delete forwards mapped real handles. */
    CHECK(call4(&ib, &mem, &cpu, "_glDeleteShader", shader_v, 0, 0, 0) ==
          QS_OK);
    CHECK(fake.delete_shader_calls == 1);
    CHECK(call4(&ib, &mem, &cpu, "_glDeleteProgram", prog, 0, 0, 0) ==
          QS_OK);
    CHECK(fake.delete_program_calls == 1);

    /* EAGL drawable storage: the bound renderbuffer gets real RGBA8 storage. */
    {
        uint32_t rbname = 0u;
        CHECK(call4(&ib, &mem, &cpu, "_glGenRenderbuffersOES", 1u, out, 0,
                    0) == QS_OK);
        CHECK(qs_mem_read32(&mem, out, &rbname) == QS_OK);
        CHECK(rbname != 0u);
        CHECK(call4(&ib, &mem, &cpu, "_glBindRenderbufferOES", 0x8D41u,
                    rbname, 0, 0) == QS_OK);
        CHECK(qs_gles_drawable_storage(&gles, 0x8D41u, 480u, 320u) == QS_OK);
        CHECK(fake.renderbuffer_storage_calls == 1);
        CHECK(fake.bound_rb == 500u);
        CHECK(fake.last_rb_format == 0x8058u && fake.last_rb_w == 480 &&
              fake.last_rb_h == 320);
        CHECK(qs_gles_find_renderbuffer(&gles, rbname) != NULL);
        CHECK(qs_gles_find_renderbuffer(&gles, rbname)->real_name == 500u);
        CHECK(qs_gles_find_renderbuffer(&gles, rbname)->width == 480u);
        CHECK(qs_gles_find_renderbuffer(&gles, rbname)->height == 320u);
    }

    /* Detach restores shim-only behavior. */
    qs_gles_real_detach(&gles);
    CHECK(qs_gles_real_active(&gles) == 0);
    {
        int before = fake.create_shader_calls;
        CHECK(call4(&ib, &mem, &cpu, "_glCreateShader", 0x8B31u, 0, 0, 0) ==
              QS_OK);
        CHECK(fake.create_shader_calls == before);
    }

    qs_gles_destroy(&gles);
    qs_import_destroy(&ib);
    printf("qs_gles_angle_tests: %d checks, %d failure(s)\n", checks,
           failures);
    return failures == 0 ? 0 : 1;
}
