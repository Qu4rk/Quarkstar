"""Synthetic tests for libc numeric/scanf shims used by guest bring-up."""

from __future__ import annotations

import struct
import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from lifter import thumb  # noqa: E402
from runtime import executor, libc, loader  # noqa: E402
from tests.loader.test_executor import build_dyld_macho  # noqa: E402


class LibcNumericShimTests(unittest.TestCase):
    def setUp(self) -> None:
        image = loader.load_macho(build_dyld_macho(thumb.encode([("bx", 14)])))
        self.exe = executor.GuestExecutor(image)
        self.mem = image.memory
        self.cpu = self.exe.cpu
        self.shims = libc.libc_shims()

    def _cstr(self, data: bytes) -> int:
        addr = self.exe.alloc(len(data) + 1)
        self.mem.write_bytes(addr, data + b"\x00")
        return addr

    def test_sscanf_gl_version_pair(self) -> None:
        out_a = self.exe.alloc(8)
        out_b = self.exe.alloc(8)
        self.cpu.r[0] = self._cstr(b"2.0")
        self.cpu.r[1] = self._cstr(b"%u.%u")
        self.cpu.r[2] = out_a
        self.cpu.r[3] = out_b
        self.assertEqual(self.shims["_sscanf"](self.exe, self.cpu, self.mem), 2)
        self.assertEqual(self.mem.read32(out_a), 2)
        self.assertEqual(self.mem.read32(out_b), 0)

    def test_sscanf_partial_failure_and_string_int(self) -> None:
        buf = self.exe.alloc(16)
        num = self.exe.alloc(8)
        self.cpu.r[0] = self._cstr(b"hello 42")
        self.cpu.r[1] = self._cstr(b"%s %d")
        self.cpu.r[2] = buf
        self.cpu.r[3] = num
        self.assertEqual(self.shims["_sscanf"](self.exe, self.cpu, self.mem), 2)
        self.assertEqual(self.mem.read_bytes(buf, 6), b"hello\x00")
        self.assertEqual(self.mem.read32(num), 42)
        self.cpu.r[0] = self._cstr(b"2")
        self.cpu.r[1] = self._cstr(b"%u.%u")
        self.cpu.r[2] = num
        self.cpu.r[3] = num + 4
        self.assertEqual(self.shims["_sscanf"](self.exe, self.cpu, self.mem), 1)

    def test_sscanf_hex_and_float(self) -> None:
        num = self.exe.alloc(8)
        flt = self.exe.alloc(8)
        self.cpu.r[0] = self._cstr(b"0x2a 1.5")
        self.cpu.r[1] = self._cstr(b"%x %f")
        self.cpu.r[2] = num
        self.cpu.r[3] = flt
        self.assertEqual(self.shims["_sscanf"](self.exe, self.cpu, self.mem), 2)
        self.assertEqual(self.mem.read32(num), 0x2A)
        self.assertEqual(struct.unpack("<f", struct.pack("<I", self.mem.read32(flt)))[0], 1.5)

    def test_atoi_and_strtod(self) -> None:
        self.cpu.r[0] = self._cstr(b"  -123xyz")
        self.assertEqual(self.shims["_atoi"](self.exe, self.cpu, self.mem), (-123) & 0xFFFFFFFF)
        text = self._cstr(b"1.5tail")
        end = self.exe.alloc(4)
        self.cpu.r[0] = text
        self.cpu.r[1] = end
        self.shims["_strtod"](self.exe, self.cpu, self.mem)
        bits = self.cpu.r[0] | (self.cpu.r[1] << 32)
        self.assertEqual(struct.unpack("<d", struct.pack("<Q", bits))[0], 1.5)
        self.assertEqual(self.mem.read32(end), text + 3)

    def test_wide_string_and_memory_helpers(self) -> None:
        mem = self.mem
        src = self.exe.alloc(16)
        for i, ch in enumerate((0x48, 0x69, 0)):
            mem.write32(src + 4 * i, ch)
        dst = self.exe.alloc(16)
        self.cpu.r[0] = src
        self.assertEqual(self.shims["_wcslen"](self.exe, self.cpu, mem), 2)
        self.cpu.r[0] = dst
        self.cpu.r[1] = src
        self.assertEqual(self.shims["_wcscpy"](self.exe, self.cpu, mem), dst)
        self.assertEqual([mem.read32(dst + 4 * i) for i in range(3)], [0x48, 0x69, 0])
        self.cpu.r[0] = src
        self.cpu.r[1] = dst
        self.assertEqual(self.shims["_wcscmp"](self.exe, self.cpu, mem), 0)
        mem.write32(dst, 0x49)
        self.assertLess(self.shims["_wcscmp"](self.exe, self.cpu, mem), 0)
        mem.write32(dst, 0x48)
        buf = self.exe.alloc(16)
        self.cpu.r[0] = buf
        self.cpu.r[1] = src
        self.cpu.r[2] = 3
        self.assertEqual(self.shims["_wmemcpy"](self.exe, self.cpu, mem), buf)
        self.assertEqual([mem.read32(buf + 4 * i) for i in range(3)], [0x48, 0x69, 0])
        self.cpu.r[0] = buf
        self.cpu.r[1] = 0x69
        self.cpu.r[2] = 3
        self.assertEqual(self.shims["_wmemchr"](self.exe, self.cpu, mem), buf + 4)
        self.cpu.r[0] = src
        self.cpu.r[1] = buf
        self.cpu.r[2] = 3
        self.assertEqual(self.shims["_wmemcmp"](self.exe, self.cpu, mem), 0)


class LibcVfsShimTests(unittest.TestCase):
    def setUp(self) -> None:
        image = loader.load_macho(build_dyld_macho(thumb.encode([("bx", 14)])))
        self.exe = executor.GuestExecutor(image)
        self.mem = image.memory
        self.cpu = self.exe.cpu
        self.shims = libc.libc_shims()

    def _cstr(self, data: bytes) -> int:
        addr = self.exe.alloc(len(data) + 1)
        self.mem.write_bytes(addr, data + b"\x00")
        return addr

    def test_relative_bundle_file_and_fopen_failure_null(self) -> None:
        import tempfile

        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / "asset.bin").write_bytes(b"hello")
            self.exe.vfs_root = tmp
            self.cpu.r[0] = self._cstr(b"./asset.bin")
            self.cpu.r[1] = self._cstr(b"rb")
            stream = self.shims["_fopen"](self.exe, self.cpu, self.mem)
            self.assertNotEqual(stream, 0)
            buf = self.exe.alloc(8)
            self.cpu.r[0] = buf
            self.cpu.r[1] = 1
            self.cpu.r[2] = 5
            self.cpu.r[3] = stream
            self.assertEqual(self.shims["_fread"](self.exe, self.cpu, self.mem), 5)
            self.assertEqual(self.mem.read_bytes(buf, 5), b"hello")
            self.cpu.r[0] = stream
            self.assertEqual(self.shims["_fclose"](self.exe, self.cpu, self.mem), 0)
            self.cpu.r[0] = self._cstr(b"./missing.bin")
            self.cpu.r[1] = self._cstr(b"rb")
            self.assertEqual(self.shims["_fopen"](self.exe, self.cpu, self.mem), 0)

    def test_relative_path_with_cwd_bundle_maps_to_root(self) -> None:
        import tempfile

        with tempfile.TemporaryDirectory() as tmp:
            sub = Path(tmp) / "sub"
            sub.mkdir()
            (sub / "nested.dat").write_bytes(b"nested")
            self.exe.vfs_root = tmp
            self.exe.cwd = b"/var/mobile/Applications/Quarkstar/gangstar4.app/sub"
            self.cpu.r[0] = self._cstr(b"./nested.dat")
            self.cpu.r[1] = self._cstr(b"rb")
            stream = self.shims["_fopen"](self.exe, self.cpu, self.mem)
            self.assertNotEqual(stream, 0)
            buf = self.exe.alloc(8)
            self.cpu.r[0] = buf
            self.cpu.r[1] = 1
            self.cpu.r[2] = 6
            self.cpu.r[3] = stream
            self.assertEqual(self.shims["_fread"](self.exe, self.cpu, self.mem), 6)
            self.assertEqual(self.mem.read_bytes(buf, 6), b"nested")
            self.cpu.r[0] = stream
            self.assertEqual(self.shims["_fclose"](self.exe, self.cpu, self.mem), 0)


if __name__ == "__main__":
    unittest.main()
