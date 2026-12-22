/* Quarkstar real GLES execution API loader behind qs_gles (C runtime).
 * Original code; no game data. Resolves GLES entry points from the active
 * dynamic ANGLE EGL context or accepts an injected API table for tests.
 */
#include "qs_gles_real.h"

#include "qs_angle.h"
#include "qs_gles.h"

#include <string.h>

static int copy_proc(void *dst, size_t dst_size, void *sym) {
    if (dst == NULL || sym == NULL || dst_size == 0u ||
        dst_size > sizeof sym) {
        return -1;
    }
    memcpy(dst, &sym, dst_size);
    return 0;
}

int qs_gles_real_attach(QsGles *g, QsAngle *angle) {
    QsGlesRealApi api;
    if (g == NULL || angle == NULL) {
        return QS_ERR_ARG;
    }
    memset(&api, 0, sizeof api);
#define LOAD_GL(field, name)                                                \
    do {                                                                    \
        (void)copy_proc(&api.field, sizeof api.field,                      \
                        qs_angle_get_proc(angle, name));                    \
    } while (0)
    LOAD_GL(active_texture, "glActiveTexture");
    LOAD_GL(attach_shader, "glAttachShader");
    LOAD_GL(bind_buffer, "glBindBuffer");
    LOAD_GL(bind_framebuffer, "glBindFramebuffer");
    LOAD_GL(bind_renderbuffer, "glBindRenderbuffer");
    LOAD_GL(bind_texture, "glBindTexture");
    LOAD_GL(blend_color, "glBlendColor");
    LOAD_GL(blend_equation, "glBlendEquation");
    LOAD_GL(blend_func, "glBlendFunc");
    LOAD_GL(buffer_data, "glBufferData");
    LOAD_GL(buffer_sub_data, "glBufferSubData");
    LOAD_GL(check_framebuffer_status, "glCheckFramebufferStatus");
    LOAD_GL(clear, "glClear");
    LOAD_GL(clear_color, "glClearColor");
    LOAD_GL(clear_depthf, "glClearDepthf");
    LOAD_GL(clear_stencil, "glClearStencil");
    LOAD_GL(color_mask, "glColorMask");
    LOAD_GL(compile_shader, "glCompileShader");
    LOAD_GL(compressed_tex_image_2d, "glCompressedTexImage2D");
    LOAD_GL(create_program, "glCreateProgram");
    LOAD_GL(create_shader, "glCreateShader");
    LOAD_GL(cull_face, "glCullFace");
    LOAD_GL(delete_buffers, "glDeleteBuffers");
    LOAD_GL(delete_framebuffers, "glDeleteFramebuffers");
    LOAD_GL(delete_program, "glDeleteProgram");
    LOAD_GL(delete_renderbuffers, "glDeleteRenderbuffers");
    LOAD_GL(delete_shader, "glDeleteShader");
    LOAD_GL(delete_textures, "glDeleteTextures");
    LOAD_GL(depth_func, "glDepthFunc");
    LOAD_GL(depth_mask, "glDepthMask");
    LOAD_GL(depth_rangef, "glDepthRangef");
    LOAD_GL(disable, "glDisable");
    LOAD_GL(disable_vertex_attrib_array, "glDisableVertexAttribArray");
    LOAD_GL(draw_arrays, "glDrawArrays");
    LOAD_GL(draw_elements, "glDrawElements");
    LOAD_GL(enable, "glEnable");
    LOAD_GL(enable_vertex_attrib_array, "glEnableVertexAttribArray");
    LOAD_GL(finish, "glFinish");
    LOAD_GL(flush, "glFlush");
    LOAD_GL(framebuffer_renderbuffer, "glFramebufferRenderbuffer");
    LOAD_GL(framebuffer_texture_2d, "glFramebufferTexture2D");
    LOAD_GL(front_face, "glFrontFace");
    LOAD_GL(gen_buffers, "glGenBuffers");
    LOAD_GL(gen_framebuffers, "glGenFramebuffers");
    LOAD_GL(gen_renderbuffers, "glGenRenderbuffers");
    LOAD_GL(gen_textures, "glGenTextures");
    LOAD_GL(generate_mipmap, "glGenerateMipmap");
    LOAD_GL(get_attrib_location, "glGetAttribLocation");
    LOAD_GL(get_error, "glGetError");
    LOAD_GL(get_integerv, "glGetIntegerv");
    LOAD_GL(get_program_info_log, "glGetProgramInfoLog");
    LOAD_GL(get_program_iv, "glGetProgramiv");
    LOAD_GL(get_renderbuffer_parameter_iv, "glGetRenderbufferParameteriv");
    LOAD_GL(get_shader_info_log, "glGetShaderInfoLog");
    LOAD_GL(get_shader_iv, "glGetShaderiv");
    LOAD_GL(get_string, "glGetString");
    LOAD_GL(get_uniform_location, "glGetUniformLocation");
    LOAD_GL(line_width, "glLineWidth");
    LOAD_GL(link_program, "glLinkProgram");
    LOAD_GL(pixel_store_i, "glPixelStorei");
    LOAD_GL(polygon_offset, "glPolygonOffset");
    LOAD_GL(read_pixels, "glReadPixels");
    LOAD_GL(renderbuffer_storage, "glRenderbufferStorage");
    LOAD_GL(renderbuffer_storage_multisample,
            "glRenderbufferStorageMultisample");
    LOAD_GL(sample_coverage, "glSampleCoverage");
    LOAD_GL(scissor, "glScissor");
    LOAD_GL(shader_source, "glShaderSource");
    LOAD_GL(stencil_func, "glStencilFunc");
    LOAD_GL(stencil_mask, "glStencilMask");
    LOAD_GL(stencil_op, "glStencilOp");
    LOAD_GL(tex_image_2d, "glTexImage2D");
    LOAD_GL(tex_parameter_f, "glTexParameterf");
    LOAD_GL(tex_parameter_i, "glTexParameteri");
    LOAD_GL(tex_storage_2d_ext, "glTexStorage2DEXT");
    LOAD_GL(tex_sub_image_2d, "glTexSubImage2D");
    LOAD_GL(uniform_1f, "glUniform1f");
    LOAD_GL(uniform_1fv, "glUniform1fv");
    LOAD_GL(uniform_1i, "glUniform1i");
    LOAD_GL(uniform_1iv, "glUniform1iv");
    LOAD_GL(uniform_2fv, "glUniform2fv");
    LOAD_GL(uniform_2iv, "glUniform2iv");
    LOAD_GL(uniform_3fv, "glUniform3fv");
    LOAD_GL(uniform_3iv, "glUniform3iv");
    LOAD_GL(uniform_4fv, "glUniform4fv");
    LOAD_GL(uniform_4iv, "glUniform4iv");
    LOAD_GL(uniform_matrix_2fv, "glUniformMatrix2fv");
    LOAD_GL(uniform_matrix_3fv, "glUniformMatrix3fv");
    LOAD_GL(uniform_matrix_4fv, "glUniformMatrix4fv");
    LOAD_GL(use_program, "glUseProgram");
    LOAD_GL(vertex_attrib_4f, "glVertexAttrib4f");
    LOAD_GL(vertex_attrib_pointer, "glVertexAttribPointer");
    LOAD_GL(viewport, "glViewport");
#undef LOAD_GL

#define REQ_GL(field)                                                       \
    do {                                                                    \
        if (api.field == NULL) {                                            \
            return QS_ERR_NOT_FOUND;                                        \
        }                                                                   \
    } while (0)
    REQ_GL(active_texture);
    REQ_GL(attach_shader);
    REQ_GL(bind_buffer);
    REQ_GL(bind_framebuffer);
    REQ_GL(bind_renderbuffer);
    REQ_GL(bind_texture);
    REQ_GL(buffer_data);
    REQ_GL(buffer_sub_data);
    REQ_GL(clear);
    REQ_GL(clear_color);
    REQ_GL(clear_depthf);
    REQ_GL(clear_stencil);
    REQ_GL(compile_shader);
    REQ_GL(create_program);
    REQ_GL(create_shader);
    REQ_GL(delete_buffers);
    REQ_GL(delete_framebuffers);
    REQ_GL(delete_program);
    REQ_GL(delete_renderbuffers);
    REQ_GL(delete_shader);
    REQ_GL(delete_textures);
    REQ_GL(draw_arrays);
    REQ_GL(draw_elements);
    REQ_GL(enable);
    REQ_GL(disable);
    REQ_GL(disable_vertex_attrib_array);
    REQ_GL(enable_vertex_attrib_array);
    REQ_GL(framebuffer_renderbuffer);
    REQ_GL(framebuffer_texture_2d);
    REQ_GL(gen_buffers);
    REQ_GL(gen_framebuffers);
    REQ_GL(gen_renderbuffers);
    REQ_GL(gen_textures);
    REQ_GL(get_attrib_location);
    REQ_GL(get_error);
    REQ_GL(get_integerv);
    REQ_GL(get_program_iv);
    REQ_GL(get_shader_iv);
    REQ_GL(get_string);
    REQ_GL(get_uniform_location);
    REQ_GL(link_program);
    REQ_GL(read_pixels);
    REQ_GL(renderbuffer_storage);
    REQ_GL(shader_source);
    REQ_GL(tex_image_2d);
    REQ_GL(tex_parameter_i);
    REQ_GL(tex_sub_image_2d);
    REQ_GL(uniform_1f);
    REQ_GL(uniform_1i);
    REQ_GL(uniform_1fv);
    REQ_GL(uniform_1iv);
    REQ_GL(uniform_2fv);
    REQ_GL(uniform_2iv);
    REQ_GL(uniform_3fv);
    REQ_GL(uniform_3iv);
    REQ_GL(uniform_4fv);
    REQ_GL(uniform_4iv);
    REQ_GL(uniform_matrix_2fv);
    REQ_GL(uniform_matrix_3fv);
    REQ_GL(uniform_matrix_4fv);
    REQ_GL(use_program);
    REQ_GL(vertex_attrib_4f);
    REQ_GL(vertex_attrib_pointer);
    REQ_GL(viewport);
#undef REQ_GL

    g->real = api;
    g->angle = angle;
    g->string_count = 0u;
    g->real_active = 1;
    return QS_OK;
}

int qs_gles_real_attach_api(QsGles *g, const QsGlesRealApi *api) {
    if (g == NULL || api == NULL) {
        return QS_ERR_ARG;
    }
    g->real = *api;
    g->angle = NULL;
    g->string_count = 0u;
    g->real_active = 1;
    return QS_OK;
}

void qs_gles_real_detach(QsGles *g) {
    if (g == NULL) {
        return;
    }
    memset(&g->real, 0, sizeof g->real);
    g->angle = NULL;
    g->real_active = 0;
}

int qs_gles_real_active(const QsGles *g) {
    return (g != NULL && g->real_active) ? 1 : 0;
}
