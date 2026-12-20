"""Headless OpenGL ES 2.0 state shim for Phase 4 real-startup bring-up.

The guest talks to GLES through imported C entry points. Until the host GLES
backend (ANGLE) is wired in, this module keeps coherent capability strings,
object names, framebuffer status and buffer/texture metadata so the original
startup path can run and reach its first frame-swap call.
"""

from __future__ import annotations

import struct

GL_VENDOR = 0x1F00
GL_RENDERER = 0x1F01
GL_VERSION = 0x1F02
GL_EXTENSIONS = 0x1F03
GL_SHADING_LANGUAGE_VERSION = 0x8B8C

GL_MAX_TEXTURE_SIZE = 0x0D33
GL_MAX_CUBE_MAP_TEXTURE_SIZE = 0x851C
GL_MAX_RENDERBUFFER_SIZE = 0x84E8
GL_MAX_TEXTURE_IMAGE_UNITS = 0x8872
GL_MAX_VERTEX_ATTRIBS = 0x8869
GL_MAX_VERTEX_UNIFORM_VECTORS = 0x8DFB
GL_MAX_VARYING_VECTORS = 0x8DFC
GL_MAX_FRAGMENT_UNIFORM_VECTORS = 0x8DFD
GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS = 0x8B4D
GL_NUM_COMPRESSED_TEXTURE_FORMATS = 0x86A2
GL_COMPRESSED_TEXTURE_FORMATS = 0x86A3
GL_VIEWPORT = 0x0BA2
GL_SCISSOR_BOX = 0x0C10
GL_MAX_SAMPLES_APPLE = 0x8D57
GL_MAX_SAMPLES = 0x8D57
GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT = 0x84FF
GL_ACTIVE_TEXTURE = 0x84E0
GL_CURRENT_PROGRAM = 0x8B8D
GL_FRAMEBUFFER_BINDING = 0x8CA6
GL_RENDERBUFFER_BINDING = 0x8CA7
GL_TEXTURE_BINDING_2D = 0x8069
GL_ARRAY_BUFFER_BINDING = 0x8894
GL_ELEMENT_ARRAY_BUFFER_BINDING = 0x8895
GL_DEPTH_RANGE = 0x0B70
GL_ALIASED_LINE_WIDTH_RANGE = 0x846E
GL_ALIASED_POINT_SIZE_RANGE = 0x846D
GL_MAX_ELEMENTS_VERTICES = 0x80E8
GL_MAX_ELEMENTS_INDICES = 0x80E9
GL_SUBPIXEL_BITS = 0x0D50
GL_RED_BITS = 0x0D52
GL_GREEN_BITS = 0x0D53
GL_BLUE_BITS = 0x0D54
GL_ALPHA_BITS = 0x0D55
GL_DEPTH_BITS = 0x0D56
GL_STENCIL_BITS = 0x0D57
GL_SAMPLE_BUFFERS = 0x80A8
GL_SAMPLES = 0x80A9

GL_FRAMEBUFFER_COMPLETE = 0x8CD5
GL_COMPILE_STATUS = 0x8B81
GL_LINK_STATUS = 0x8B82
GL_INFO_LOG_LENGTH = 0x8B84
GL_VALIDATE_STATUS = 0x8B83
GL_SHADER_TYPE = 0x8B4F
GL_DELETE_STATUS = 0x8B80
GL_ACTIVE_UNIFORMS = 0x8B86
GL_ACTIVE_UNIFORM_MAX_LENGTH = 0x8B87
GL_ACTIVE_ATTRIBUTES = 0x8B89
GL_ACTIVE_ATTRIBUTE_MAX_LENGTH = 0x8B8A
GL_FLOAT_VEC4 = 0x8B52
GL_RENDERBUFFER_WIDTH_OES = 0x8D42
GL_RENDERBUFFER_HEIGHT_OES = 0x8D43
GL_RENDERBUFFER_INTERNAL_FORMAT_OES = 0x8D44
GL_IMPLEMENTATION_COLOR_READ_FORMAT_OES = 0x8B9B
GL_IMPLEMENTATION_COLOR_READ_TYPE_OES = 0x8B9A


def _write32(mem, addr: int, value: int) -> None:
    if addr:
        mem.write32(addr & 0xFFFFFFFF, value & 0xFFFFFFFF)


def _write_float(mem, addr: int, value: float) -> None:
    if addr:
        mem.write32(addr & 0xFFFFFFFF, struct.unpack("<I", struct.pack("<f", value))[0])


class GLESRuntime:
    def __init__(self, exe) -> None:
        self.exe = exe
        self.mem = exe.memory
        self._strings: dict[int, int] = {}
        self._next_name = {
            "shader": 1,
            "program": 1,
            "texture": 1,
            "buffer": 1,
            "framebuffer": 1,
            "renderbuffer": 1,
            "query": 1,
        }
        self._shaders: dict[int, dict] = {}
        self._programs: dict[int, dict] = {}
        self._dummy_attrib = (b"a_position", GL_FLOAT_VEC4)
        self._dummy_uniform = (b"u_color", GL_FLOAT_VEC4)
        self._buffer_sizes: dict[int, int] = {}
        self._textures: dict[int, dict] = {}
        self.bound_texture = 0
        self.bound_buffer = 0
        self.bound_framebuffer = 0
        self.bound_renderbuffer = 0
        self.current_program = 0
        self.viewport = (0, 0, 480, 320)
        self.scissor = (0, 0, 480, 320)
        self.enabled: set[int] = set()
        self.clear_color = (0.0, 0.0, 0.0, 1.0)
        self.draw_calls = 0
        self.present_calls = 0

    def _string_ptr(self, value: int, text: bytes) -> int:
        if value not in self._strings:
            addr = self.exe.alloc(len(text) + 1, 8)
            self.mem.write_bytes(addr, text + b"\x00")
            self._strings[value] = addr
        return self._strings[value]

    def _alloc_name(self, kind: str) -> int:
        value = self._next_name[kind]
        self._next_name[kind] = value + 1
        return value

    def gl_get_string(self, _exe, cpu, _mem):
        pname = cpu.r[0]
        table = {
            GL_VENDOR: b"Quarkstar",
            GL_RENDERER: b"Quarkstar Software GLES",
            GL_VERSION: b"OpenGL ES 2.0",
            GL_SHADING_LANGUAGE_VERSION: b"OpenGL ES GLSL ES 1.00",
            GL_EXTENSIONS: (
                b"GL_OES_depth_texture GL_OES_packed_depth_stencil GL_OES_depth24 GL_OES_depth32 "
                b"GL_OES_stencil8 GL_OES_stencil4 GL_OES_stencil1 "
                b"GL_APPLE_framebuffer_multisample GL_EXT_discard_framebuffer "
                b"GL_OES_mapbuffer GL_EXT_map_buffer_range GL_APPLE_sync "
                b"GL_IMG_texture_compression_pvrtc GL_IMG_texture_compression_pvrtc2 "
                b"GL_OES_compressed_ETC1_RGB8_texture GL_EXT_texture_filter_anisotropic "
                b"GL_OES_vertex_half_float GL_OES_element_index_uint GL_EXT_blend_minmax "
                b"GL_OES_texture_npot GL_OES_rgb8_rgba8 GL_EXT_texture_compression_s3tc_dxt"
            ),
        }
        return self._string_ptr(pname, table.get(pname, b""))

    def gl_get_error(self, _exe, _cpu, _mem):
        return 0

    def gl_get_integerv(self, _exe, cpu, mem):
        pname, out = cpu.r[0], cpu.r[1]
        ints = {
            GL_MAX_TEXTURE_SIZE: [4096],
            GL_MAX_CUBE_MAP_TEXTURE_SIZE: [4096],
            GL_MAX_RENDERBUFFER_SIZE: [4096],
            GL_MAX_TEXTURE_IMAGE_UNITS: [8],
            GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS: [8],
            GL_MAX_VERTEX_ATTRIBS: [16],
            GL_MAX_VERTEX_UNIFORM_VECTORS: [128],
            GL_MAX_VARYING_VECTORS: [8],
            GL_MAX_FRAGMENT_UNIFORM_VECTORS: [64],
            GL_MAX_SAMPLES_APPLE: [4],
            GL_MAX_SAMPLES: [4],
            GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT: [16],
            GL_NUM_COMPRESSED_TEXTURE_FORMATS: [2],
            GL_VIEWPORT: list(self.viewport),
            GL_SCISSOR_BOX: list(self.scissor),
            GL_ACTIVE_TEXTURE: [0x84C0],
            GL_CURRENT_PROGRAM: [self.current_program],
            GL_FRAMEBUFFER_BINDING: [self.bound_framebuffer],
            GL_RENDERBUFFER_BINDING: [self.bound_renderbuffer],
            GL_TEXTURE_BINDING_2D: [self.bound_texture],
            GL_ARRAY_BUFFER_BINDING: [self.bound_buffer],
            GL_ELEMENT_ARRAY_BUFFER_BINDING: [0],
            GL_SUBPIXEL_BITS: [4],
            GL_RED_BITS: [8],
            GL_GREEN_BITS: [8],
            GL_BLUE_BITS: [8],
            GL_ALPHA_BITS: [8],
            GL_DEPTH_BITS: [24],
            GL_STENCIL_BITS: [8],
            GL_SAMPLE_BUFFERS: [0],
            GL_SAMPLES: [0],
            GL_MAX_ELEMENTS_VERTICES: [4096],
            GL_MAX_ELEMENTS_INDICES: [4096],
            GL_IMPLEMENTATION_COLOR_READ_FORMAT_OES: [0x1907],
            GL_IMPLEMENTATION_COLOR_READ_TYPE_OES: [0x1401],
        }
        if pname == GL_COMPRESSED_TEXTURE_FORMATS:
            values = [0x8D64, 0x8C00]  # ETC1 and PVRTC RGB
        elif pname == GL_DEPTH_RANGE:
            values = None
        else:
            values = ints.get(pname, [0])
        if values is not None and out:
            for index, value in enumerate(values):
                mem.write32((out + 4 * index) & 0xFFFFFFFF, value & 0xFFFFFFFF)
        return None

    def gl_get_floatv(self, _exe, cpu, mem):
        pname, out = cpu.r[0], cpu.r[1]
        if not out:
            return None
        if pname == GL_VIEWPORT:
            vals = [float(v) for v in self.viewport]
        elif pname == GL_SCISSOR_BOX:
            vals = [float(v) for v in self.scissor]
        elif pname == GL_DEPTH_RANGE:
            vals = [0.0, 1.0]
        elif pname == GL_ALIASED_LINE_WIDTH_RANGE:
            vals = [1.0, 1.0]
        elif pname == GL_ALIASED_POINT_SIZE_RANGE:
            vals = [1.0, 64.0]
        elif pname == GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT:
            vals = [16.0]
        else:
            vals = [0.0]
        for index, value in enumerate(vals):
            _write_float(mem, out + 4 * index, value)
        return None

    def gl_gen(self, kind: str):
        def shim(_exe, cpu, mem):
            count, out = cpu.r[0], cpu.r[1]
            for index in range(min(count, 4096)):
                _write32(mem, out + 4 * index, self._alloc_name(kind))
            return None
        return shim

    def gl_is_shader(self, _exe, cpu, _mem):
        return 1 if cpu.r[0] in self._shaders else 0

    def gl_create_shader(self, _exe, cpu, _mem):
        ident = self._alloc_name("shader")
        self._shaders[ident] = {"type": cpu.r[0], "source": b"", "compiled": True}
        return ident

    def gl_shader_source(self, _exe, cpu, mem):
        shader, count, strings, lengths = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        entry = self._shaders.setdefault(shader, {"type": 0, "source": b"", "compiled": True})
        chunks = []
        for index in range(count):
            ptr = mem.read32((strings + 4 * index) & 0xFFFFFFFF)
            length = mem.read32((lengths + 4 * index) & 0xFFFFFFFF) if lengths else None
            if length is None or length == 0xFFFFFFFF:
                data = read_cstr(mem, ptr)
            else:
                data = mem.read_bytes(ptr, length) if ptr and length else b""
            chunks.append(data)
        entry["source"] = b"".join(chunks)
        return None

    def gl_get_shader_source(self, _exe, cpu, mem):
        shader, size, out, length = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        data = self._shaders.get(shader, {}).get("source", b"")
        if out and size:
            copy = data[: max(0, size - 1)]
            mem.write_bytes(out, copy + b"\x00")
        if length:
            mem.write32(length, len(data))
        return None

    def gl_get_shader_iv(self, _exe, cpu, mem):
        shader, pname, out = cpu.r[0], cpu.r[1], cpu.r[2]
        entry = self._shaders.get(shader, {})
        values = {
            GL_COMPILE_STATUS: 1,
            GL_DELETE_STATUS: 0,
            GL_SHADER_TYPE: entry.get("type", 0x8B31),
            GL_INFO_LOG_LENGTH: 1,
        }
        _write32(mem, out, values.get(pname, 0))
        return None

    def gl_get_program_iv(self, _exe, cpu, mem):
        program, pname, out = cpu.r[0], cpu.r[1], cpu.r[2]
        entry = self._programs.get(program, {})
        uniforms = entry.get("uniforms", [self._dummy_uniform])
        attributes = entry.get("attributes", [self._dummy_attrib])
        values = {
            GL_LINK_STATUS: 1,
            GL_VALIDATE_STATUS: 1,
            GL_DELETE_STATUS: 0,
            GL_INFO_LOG_LENGTH: 1,
            GL_ACTIVE_UNIFORMS: len(uniforms),
            GL_ACTIVE_UNIFORM_MAX_LENGTH: max((len(n) + 1 for n, _ in uniforms), default=0),
            GL_ACTIVE_ATTRIBUTES: len(attributes),
            GL_ACTIVE_ATTRIBUTE_MAX_LENGTH: max((len(n) + 1 for n, _ in attributes), default=0),
        }
        _write32(mem, out, values.get(pname, 0))
        return None

    def gl_create_program(self, _exe, _cpu, _mem):
        ident = self._alloc_name("program")
        self._programs[ident] = {
            "linked": True,
            "attributes": [self._dummy_attrib],
            "uniforms": [self._dummy_uniform],
        }
        return ident

    def _write_active_info(self, mem, cpu, items):
        index, bufsize, length_ptr = cpu.r[1], cpu.r[2], cpu.r[3]
        sp = cpu.r[13]
        size_ptr = mem.read32(sp) if sp else 0
        type_ptr = mem.read32((sp + 4) & 0xFFFFFFFF) if sp else 0
        name_ptr = mem.read32((sp + 8) & 0xFFFFFFFF) if sp else 0
        if 0 <= index < len(items):
            name, gl_type = items[index]
            if name_ptr and bufsize:
                copy = name[: max(0, bufsize - 1)]
                mem.write_bytes(name_ptr, copy + b"\x00")
            _write32(mem, length_ptr, len(name))
            _write32(mem, size_ptr, 1)
            _write32(mem, type_ptr, gl_type)
        else:
            if name_ptr and bufsize:
                mem.write_bytes(name_ptr, b"\x00")
            _write32(mem, length_ptr, 0)
            _write32(mem, size_ptr, 0)
            _write32(mem, type_ptr, 0)
        return None

    def gl_get_active_attrib(self, _exe, cpu, mem):
        entry = self._programs.get(cpu.r[0], {})
        return self._write_active_info(mem, cpu, entry.get("attributes", [self._dummy_attrib]))

    def gl_get_active_uniform(self, _exe, cpu, mem):
        entry = self._programs.get(cpu.r[0], {})
        return self._write_active_info(mem, cpu, entry.get("uniforms", [self._dummy_uniform]))

    def gl_use_program(self, _exe, cpu, _mem):
        self.current_program = cpu.r[0]
        return None

    def gl_get_uniform_location(self, _exe, cpu, _mem):
        return 1

    def gl_get_attrib_location(self, _exe, cpu, _mem):
        return 0

    def gl_gen_names_write(self, out_addr, mem, value=1):
        _write32(mem, out_addr, value)

    def gl_bind_buffer(self, _exe, cpu, _mem):
        self.bound_buffer = cpu.r[1]
        return None

    def gl_bind_framebuffer(self, _exe, cpu, _mem):
        self.bound_framebuffer = cpu.r[1]
        return None

    def gl_bind_renderbuffer(self, _exe, cpu, _mem):
        self.bound_renderbuffer = cpu.r[1]
        return None

    def gl_bind_texture(self, _exe, cpu, _mem):
        self.bound_texture = cpu.r[1]
        return None

    def gl_buffer_data(self, _exe, cpu, _mem):
        target, size, data, usage = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        self._buffer_sizes[self.bound_buffer] = size
        if data and size:
            try:
                raw = self.mem.read_bytes(data, size)
                self._buffers_data = getattr(self, "_buffers_data", {})
                self._buffers_data[self.bound_buffer] = raw
            except Exception:
                pass
        return None

    def gl_buffer_sub_data(self, _exe, cpu, _mem):
        target, offset, size, data = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        if data and size:
            try:
                self._buffers_data = getattr(self, "_buffers_data", {})
                buf = bytearray(self._buffers_data.get(self.bound_buffer, b""))
                raw = self.mem.read_bytes(data, size)
                if offset + size > len(buf):
                    buf.extend(b"\x00" * (offset + size - len(buf)))
                buf[offset:offset + size] = raw
                self._buffers_data[self.bound_buffer] = bytes(buf)
            except Exception:
                pass
        return None

    def gl_map_buffer(self, _exe, cpu, _mem):
        size = self._buffer_sizes.get(self.bound_buffer, 0)
        addr = self.exe.alloc(max(1, size), 8)
        data = getattr(self, "_buffers_data", {}).get(self.bound_buffer, b"")
        if data and size:
            self.mem.write_bytes(addr, data[: min(len(data), size)])
        return addr

    def gl_unmap_buffer(self, _exe, _cpu, _mem):
        return 1

    def gl_check_framebuffer_status(self, _exe, _cpu, _mem):
        return GL_FRAMEBUFFER_COMPLETE

    def gl_get_renderbuffer_parameter_iv(self, _exe, cpu, mem):
        target, pname, out = cpu.r[0], cpu.r[1], cpu.r[2]
        values = {
            GL_RENDERBUFFER_WIDTH_OES: 480,
            GL_RENDERBUFFER_HEIGHT_OES: 320,
            GL_RENDERBUFFER_INTERNAL_FORMAT_OES: 0x8D62,
        }
        _write32(mem, out, values.get(pname, 0))
        return None

    def gl_viewport(self, _exe, cpu, _mem):
        self.viewport = (cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3])
        return None

    def gl_scissor(self, _exe, cpu, _mem):
        self.scissor = (cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3])
        return None

    def gl_enable(self, _exe, cpu, _mem):
        self.enabled.add(cpu.r[0])
        return None

    def gl_disable(self, _exe, cpu, _mem):
        self.enabled.discard(cpu.r[0])
        return None

    def gl_clear_color(self, _exe, cpu, _mem):
        parts = []
        for reg in range(4):
            parts.append(struct.unpack("<f", struct.pack("<I", cpu.r[reg]))[0])
        self.clear_color = tuple(parts)
        return None

    def gl_draw_arrays(self, _exe, _cpu, _mem):
        self.draw_calls += 1
        return None

    def gl_draw_elements(self, _exe, _cpu, _mem):
        self.draw_calls += 1
        return None

    def gl_read_pixels(self, _exe, cpu, mem):
        width, height = cpu.r[2], cpu.r[3]
        sp = cpu.r[13]
        fmt = mem.read32(sp) if sp else 0
        typ = mem.read32((sp + 4) & 0xFFFFFFFF) if sp else 0
        out = mem.read32((sp + 8) & 0xFFFFFFFF) if sp else 0
        if out and width > 0 and height > 0:
            try:
                mem.write_bytes(out, b"\x00" * (width * height * 4))
            except Exception:
                pass
        return None

    def gl_get_info_log(self, _exe, cpu, mem):
        size, length_ptr, buf = cpu.r[1], cpu.r[2], cpu.r[3]
        if buf and size:
            mem.write_bytes(buf, b"\x00")
        _write32(mem, length_ptr, 0)
        return None

    def _noop(self, _exe, _cpu, _mem):
        return None

    def shims(self) -> dict:
        table = {
            "_glGetString": self.gl_get_string,
            "_glGetError": self.gl_get_error,
            "_glGetIntegerv": self.gl_get_integerv,
            "_glGetFloatv": self.gl_get_floatv,
            "_glGenBuffers": self.gl_gen("buffer"),
            "_glGenFramebuffers": self.gl_gen("framebuffer"),
            "_glGenFramebuffersOES": self.gl_gen("framebuffer"),
            "_glGenRenderbuffers": self.gl_gen("renderbuffer"),
            "_glGenRenderbuffersOES": self.gl_gen("renderbuffer"),
            "_glGenTextures": self.gl_gen("texture"),
            "_glGenQueriesEXT": self.gl_gen("query"),
            "_glIsShader": self.gl_is_shader,
            "_glCreateShader": self.gl_create_shader,
            "_glCreateProgram": self.gl_create_program,
            "_glShaderSource": self.gl_shader_source,
            "_glGetShaderSource": self.gl_get_shader_source,
            "_glGetShaderiv": self.gl_get_shader_iv,
            "_glGetProgramiv": self.gl_get_program_iv,
            "_glUseProgram": self.gl_use_program,
            "_glGetUniformLocation": self.gl_get_uniform_location,
            "_glGetAttribLocation": self.gl_get_attrib_location,
            "_glBindBuffer": self.gl_bind_buffer,
            "_glBindFramebuffer": self.gl_bind_framebuffer,
            "_glBindFramebufferOES": self.gl_bind_framebuffer,
            "_glBindRenderbuffer": self.gl_bind_renderbuffer,
            "_glBindRenderbufferOES": self.gl_bind_renderbuffer,
            "_glBindTexture": self.gl_bind_texture,
            "_glBufferData": self.gl_buffer_data,
            "_glBufferSubData": self.gl_buffer_sub_data,
            "_glMapBufferOES": self.gl_map_buffer,
            "_glMapBufferRangeEXT": self.gl_map_buffer,
            "_glUnmapBufferOES": self.gl_unmap_buffer,
            "_glCheckFramebufferStatus": self.gl_check_framebuffer_status,
            "_glCheckFramebufferStatusOES": self.gl_check_framebuffer_status,
            "_glGetRenderbufferParameterivOES": self.gl_get_renderbuffer_parameter_iv,
            "_glViewport": self.gl_viewport,
            "_glScissor": self.gl_scissor,
            "_glEnable": self.gl_enable,
            "_glDisable": self.gl_disable,
            "_glClearColor": self.gl_clear_color,
            "_glDrawArrays": self.gl_draw_arrays,
            "_glDrawElements": self.gl_draw_elements,
            "_glReadPixels": self.gl_read_pixels,
            "_glGetShaderInfoLog": self.gl_get_info_log,
            "_glGetProgramInfoLog": self.gl_get_info_log,
            "_glGetActiveAttrib": self.gl_get_active_attrib,
            "_glGetActiveUniform": self.gl_get_active_uniform,
        }
        names = [
            "glActiveTexture", "glAttachShader", "glBeginQueryEXT", "glBlendColor",
            "glBlendEquation", "glBlendFunc", "glBlitFramebuffer", "glClear",
            "glClearDepthf", "glClearStencil", "glClientWaitSyncAPPLE", "glColorMask",
            "glCompileShader", "glCompressedTexImage2D", "glCompressedTexSubImage2D",
            "glCopyTexSubImage2D", "glCullFace", "glDeleteBuffers",
            "glDeleteFramebuffers", "glDeleteFramebuffersOES", "glDeleteProgram",
            "glDeleteQueriesEXT", "glDeleteRenderbuffers", "glDeleteRenderbuffersOES",
            "glDeleteShader", "glDeleteSyncAPPLE", "glDeleteTextures", "glDepthFunc",
            "glDepthMask", "glDepthRangef", "glDisableVertexAttribArray",
            "glDiscardFramebufferEXT", "glEnableVertexAttribArray", "glEndQueryEXT",
            "glFenceSyncAPPLE", "glFinish", "glFlush", "glFramebufferRenderbuffer",
            "glFramebufferRenderbufferOES", "glFramebufferTexture2D", "glFrontFace",
            "glGenerateMipmap",
            "glGetQueryObjectuivEXT", "glLineWidth", "glLinkProgram",
            "glPixelStorei", "glPolygonOffset", "glRenderbufferStorage",
            "glRenderbufferStorageMultisample", "glRenderbufferStorageMultisampleAPPLE",
            "glRenderbufferStorageOES", "glResolveMultisampleFramebufferAPPLE",
            "glSampleCoverage", "glStencilFunc", "glStencilMask", "glStencilOp",
            "glTexImage2D", "glTexParameterf", "glTexParameteri", "glTexStorage2DEXT",
            "glTexSubImage2D", "glUniform1f", "glUniform1fv", "glUniform1i",
            "glUniform1iv", "glUniform2fv", "glUniform2iv", "glUniform3fv",
            "glUniform3iv", "glUniform4fv", "glUniform4iv", "glUniformMatrix2fv",
            "glUniformMatrix3fv", "glUniformMatrix4fv", "glVertexAttrib4f",
            "glVertexAttribPointer",
        ]
        for name in names:
            table["_" + name] = self._noop
        return table


def read_cstr(mem, addr: int) -> bytes:
    if not addr:
        return b""
    out = bytearray()
    while len(out) < 1 << 20:
        byte = mem.read8((addr + len(out)) & 0xFFFFFFFF)
        if byte == 0:
            break
        out.append(byte)
    return bytes(out)
