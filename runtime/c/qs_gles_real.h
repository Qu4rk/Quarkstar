/* Quarkstar real GLES execution API behind qs_gles (C runtime).
 * Original code; no game data. Function pointers are resolved from the active
 * ANGLE EGL context (qs_angle_get_proc) or injected by synthetic tests. When
 * inactive, qs_gles keeps its recording/software behavior unchanged.
 */
#ifndef QS_GLES_REAL_H
#define QS_GLES_REAL_H

#include <stdint.h>

struct QsGles;
struct QsAngle;

typedef struct QsGlesRealApi {
    void (*active_texture)(unsigned int texture);
    void (*attach_shader)(unsigned int program, unsigned int shader);
    void (*bind_buffer)(unsigned int target, unsigned int buffer);
    void (*bind_framebuffer)(unsigned int target, unsigned int fb);
    void (*bind_renderbuffer)(unsigned int target, unsigned int rb);
    void (*bind_texture)(unsigned int target, unsigned int texture);
    void (*blend_color)(float r, float g, float b, float a);
    void (*blend_equation)(unsigned int mode);
    void (*blend_func)(unsigned int src, unsigned int dst);
    void (*buffer_data)(unsigned int target, intptr_t size, const void *data,
                        unsigned int usage);
    void (*buffer_sub_data)(unsigned int target, intptr_t offset,
                            intptr_t size, const void *data);
    unsigned int (*check_framebuffer_status)(unsigned int target);
    void (*clear)(unsigned int mask);
    void (*clear_color)(float r, float g, float b, float a);
    void (*clear_depthf)(float d);
    void (*clear_stencil)(int s);
    void (*color_mask)(unsigned char r, unsigned char g, unsigned char b,
                       unsigned char a);
    void (*compile_shader)(unsigned int shader);
    void (*compressed_tex_image_2d)(unsigned int target, int level,
                                    unsigned int internalformat, int width,
                                    int height, int border, int image_size,
                                    const void *data);
    unsigned int (*create_program)(void);
    unsigned int (*create_shader)(unsigned int type);
    void (*cull_face)(unsigned int mode);
    void (*delete_buffers)(int n, const unsigned int *names);
    void (*delete_framebuffers)(int n, const unsigned int *names);
    void (*delete_program)(unsigned int program);
    void (*delete_renderbuffers)(int n, const unsigned int *names);
    void (*delete_shader)(unsigned int shader);
    void (*delete_textures)(int n, const unsigned int *names);
    void (*depth_func)(unsigned int func);
    void (*depth_mask)(unsigned char flag);
    void (*depth_rangef)(float near_v, float far_v);
    void (*disable)(unsigned int cap);
    void (*disable_vertex_attrib_array)(unsigned int index);
    void (*draw_arrays)(unsigned int mode, int first, int count);
    void (*draw_elements)(unsigned int mode, int count, unsigned int type,
                          const void *indices);
    void (*enable)(unsigned int cap);
    void (*enable_vertex_attrib_array)(unsigned int index);
    void (*finish)(void);
    void (*flush)(void);
    void (*framebuffer_renderbuffer)(unsigned int target,
                                     unsigned int attachment,
                                     unsigned int rbtarget,
                                     unsigned int renderbuffer);
    void (*framebuffer_texture_2d)(unsigned int target,
                                   unsigned int attachment,
                                   unsigned int textarget,
                                   unsigned int texture, int level);
    void (*front_face)(unsigned int mode);
    void (*gen_buffers)(int n, unsigned int *buffers);
    void (*gen_framebuffers)(int n, unsigned int *framebuffers);
    void (*gen_renderbuffers)(int n, unsigned int *renderbuffers);
    void (*gen_textures)(int n, unsigned int *textures);
    void (*generate_mipmap)(unsigned int target);
    int (*get_attrib_location)(unsigned int program, const char *name);
    unsigned int (*get_error)(void);
    void (*get_integerv)(unsigned int pname, int *params);
    void (*get_program_info_log)(unsigned int program, int buf_size,
                                 int *length, char *log);
    void (*get_program_iv)(unsigned int program, unsigned int pname,
                           int *params);
    void (*get_renderbuffer_parameter_iv)(unsigned int target,
                                          unsigned int pname, int *params);
    void (*get_shader_info_log)(unsigned int shader, int buf_size,
                                int *length, char *log);
    void (*get_shader_iv)(unsigned int shader, unsigned int pname,
                          int *params);
    const unsigned char *(*get_string)(unsigned int name);
    int (*get_uniform_location)(unsigned int program, const char *name);
    void (*line_width)(float width);
    void (*link_program)(unsigned int program);
    void (*pixel_store_i)(unsigned int pname, int param);
    void (*polygon_offset)(float factor, float units);
    void (*read_pixels)(int x, int y, int width, int height,
                        unsigned int format, unsigned int type, void *pixels);
    void (*renderbuffer_storage)(unsigned int target,
                                 unsigned int internalformat, int width,
                                 int height);
    void (*renderbuffer_storage_multisample)(unsigned int target, int samples,
                                             unsigned int internalformat,
                                             int width, int height);
    void (*sample_coverage)(float value, unsigned char invert);
    void (*scissor)(int x, int y, int width, int height);
    void (*shader_source)(unsigned int shader, int count,
                          const char *const *strings, const int *lengths);
    void (*stencil_func)(unsigned int func, int ref, unsigned int mask);
    void (*stencil_mask)(unsigned int mask);
    void (*stencil_op)(unsigned int sfail, unsigned int dpfail,
                       unsigned int dppass);
    void (*tex_image_2d)(unsigned int target, int level, int internalformat,
                         int width, int height, int border, unsigned int format,
                         unsigned int type, const void *pixels);
    void (*tex_parameter_f)(unsigned int target, unsigned int pname,
                            float param);
    void (*tex_parameter_i)(unsigned int target, unsigned int pname, int param);
    void (*tex_storage_2d_ext)(unsigned int target, int levels,
                               unsigned int internalformat, int width,
                               int height);
    void (*tex_sub_image_2d)(unsigned int target, int level, int xoffset,
                             int yoffset, int width, int height,
                             unsigned int format, unsigned int type,
                             const void *pixels);
    void (*uniform_1f)(int location, float v0);
    void (*uniform_1fv)(int location, int count, const float *value);
    void (*uniform_1i)(int location, int v0);
    void (*uniform_1iv)(int location, int count, const int *value);
    void (*uniform_2fv)(int location, int count, const float *value);
    void (*uniform_2iv)(int location, int count, const int *value);
    void (*uniform_3fv)(int location, int count, const float *value);
    void (*uniform_3iv)(int location, int count, const int *value);
    void (*uniform_4fv)(int location, int count, const float *value);
    void (*uniform_4iv)(int location, int count, const int *value);
    void (*uniform_matrix_2fv)(int location, int count, unsigned char transpose,
                               const float *value);
    void (*uniform_matrix_3fv)(int location, int count, unsigned char transpose,
                               const float *value);
    void (*uniform_matrix_4fv)(int location, int count, unsigned char transpose,
                               const float *value);
    void (*use_program)(unsigned int program);
    void (*vertex_attrib_4f)(unsigned int index, float x, float y, float z,
                             float w);
    void (*vertex_attrib_pointer)(unsigned int index, int size,
                                  unsigned int type, unsigned char normalized,
                                  int stride, const void *pointer);
    void (*viewport)(int x, int y, int width, int height);
} QsGlesRealApi;

/* Resolve the GLES entry points from an active dynamic ANGLE context. Returns
 * QS_OK and attaches the real backend to g; otherwise leaves g unchanged. */
int qs_gles_real_attach(struct QsGles *g, struct QsAngle *angle);
/* Attach an explicit API table (used by synthetic tests and custom backends). */
int qs_gles_real_attach_api(struct QsGles *g, const QsGlesRealApi *api);
void qs_gles_real_detach(struct QsGles *g);
int qs_gles_real_active(const struct QsGles *g);

#endif
