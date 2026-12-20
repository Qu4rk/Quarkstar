"""Synthetic tests for the headless GLES 2.0 state shim."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from lifter import thumb  # noqa: E402
from runtime import executor, loader  # noqa: E402
from runtime.gles import (  # noqa: E402
    GL_ACTIVE_ATTRIBUTES,
    GL_ACTIVE_ATTRIBUTE_MAX_LENGTH,
    GL_ACTIVE_UNIFORMS,
    GL_ACTIVE_UNIFORM_MAX_LENGTH,
    GL_EXTENSIONS,
    GL_FLOAT_VEC4,
    GL_FRAMEBUFFER_COMPLETE,
    GLESRuntime,
)
from tests.loader.test_executor import build_dyld_macho  # noqa: E402


class GLESShimTests(unittest.TestCase):
    def setUp(self) -> None:
        image = loader.load_macho(build_dyld_macho(thumb.encode([("bx", 14)])))
        self.exe = executor.GuestExecutor(image)
        self.mem = self.exe.memory
        self.cpu = self.exe.cpu
        self.gles = GLESRuntime(self.exe)

    def test_extension_string_advertises_depth_texture(self) -> None:
        self.cpu.r[0] = GL_EXTENSIONS
        ptr = self.gles.gl_get_string(self.exe, self.cpu, self.mem)
        text = bytes(self.mem.read8(ptr + i) for i in range(len(b"GL_OES_depth_texture")))
        self.assertEqual(text, b"GL_OES_depth_texture")
        full = bytearray()
        while True:
            byte = self.mem.read8(ptr + len(full))
            if not byte:
                break
            full.append(byte)
        self.assertIn(b"GL_OES_depth_texture", full)
        self.assertIn(b"GL_OES_packed_depth_stencil", full)

    def test_generated_names_and_framebuffer_status(self) -> None:
        out = self.exe.alloc(8)
        self.cpu.r[0] = 2
        self.cpu.r[1] = out
        self.gles.gl_gen("texture")(self.exe, self.cpu, self.mem)
        self.assertEqual(self.mem.read32(out), 1)
        self.assertEqual(self.mem.read32(out + 4), 2)
        self.assertEqual(
            self.gles.gl_check_framebuffer_status(self.exe, self.cpu, self.mem),
            GL_FRAMEBUFFER_COMPLETE,
        )

    def test_program_active_attributes_and_uniforms(self) -> None:
        program = self.gles.gl_create_program(self.exe, self.cpu, self.mem)
        out = self.exe.alloc(4)
        self.cpu.r[0] = program
        self.cpu.r[2] = out
        for pname, minimum in (
            (GL_ACTIVE_ATTRIBUTES, 1),
            (GL_ACTIVE_ATTRIBUTE_MAX_LENGTH, len(b"a_position") + 1),
            (GL_ACTIVE_UNIFORMS, 1),
            (GL_ACTIVE_UNIFORM_MAX_LENGTH, len(b"u_color") + 1),
        ):
            self.cpu.r[1] = pname
            self.gles.gl_get_program_iv(self.exe, self.cpu, self.mem)
            self.assertGreaterEqual(self.mem.read32(out), minimum)

        name = self.exe.alloc(32)
        size = self.exe.alloc(4)
        gl_type = self.exe.alloc(4)
        length = self.exe.alloc(4)
        sp = self.exe.alloc(16)
        self.mem.write32(sp, size)
        self.mem.write32(sp + 4, gl_type)
        self.mem.write32(sp + 8, name)
        self.cpu.r[0] = program
        self.cpu.r[1] = 0
        self.cpu.r[2] = 32
        self.cpu.r[3] = length
        self.cpu.r[13] = sp
        self.gles.gl_get_active_attrib(self.exe, self.cpu, self.mem)
        self.assertEqual(self.mem.read32(size), 1)
        self.assertEqual(self.mem.read32(gl_type), GL_FLOAT_VEC4)
        self.assertEqual(self.mem.read32(length), len(b"a_position"))
        self.assertEqual(bytes(self.mem.read8(name + i) for i in range(11)), b"a_position\x00")

        self.gles.gl_get_active_uniform(self.exe, self.cpu, self.mem)
        self.assertEqual(self.mem.read32(length), len(b"u_color"))
        self.assertEqual(bytes(self.mem.read8(name + i) for i in range(8)), b"u_color\x00")


if __name__ == "__main__":
    unittest.main()
