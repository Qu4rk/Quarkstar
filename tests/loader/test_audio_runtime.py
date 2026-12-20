"""Synthetic tests for the headless AudioToolbox/AudioUnit shims."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from lifter import thumb  # noqa: E402
from runtime import audio, loader  # noqa: E402
from tests.loader.test_executor import build_dyld_macho  # noqa: E402
from runtime import executor  # noqa: E402


class AudioRuntimeTests(unittest.TestCase):
    def setUp(self) -> None:
        image = loader.load_macho(build_dyld_macho(thumb.encode([("bx", 14)])))
        self.exe = executor.GuestExecutor(image)
        self.mem = self.exe.memory
        self.cpu = self.exe.cpu
        self.audio_rt = audio.AudioRuntime(self.exe)
        self.shims = self.audio_rt.shims()
        self.rt = self.shims

    def test_session_and_unit_initialize(self) -> None:
        self.assertEqual(self.rt["_AudioSessionInitialize"](self.exe, self.cpu, self.mem), 0)
        self.assertEqual(self.rt["_AudioSessionSetActive"](self.exe, self.cpu, self.mem), 0)
        size = self.exe.alloc(4)
        data = self.exe.alloc(16)
        self.mem.write32(size, 16)
        self.cpu.r[1] = size
        self.cpu.r[2] = data
        self.assertEqual(self.rt["_AudioSessionGetProperty"](self.exe, self.cpu, self.mem), 0)
        self.assertEqual(self.mem.read_bytes(data, 16), b"\x00" * 16)
        comp = self.rt["_AudioComponentFindNext"](self.exe, self.cpu, self.mem)
        self.assertNotEqual(comp, 0)
        out_unit = self.exe.alloc(4)
        self.cpu.r[0] = comp
        self.cpu.r[1] = out_unit
        self.assertEqual(self.rt["_AudioComponentInstanceNew"](self.exe, self.cpu, self.mem), 0)
        unit = self.mem.read32(out_unit)
        self.assertNotEqual(unit, 0)
        self.assertEqual(self.rt["_AudioUnitInitialize"](self.exe, self.cpu, self.mem), 0)
        self.assertEqual(self.rt["_AudioOutputUnitStart"](self.exe, self.cpu, self.mem), 0)
        self.assertEqual(self.rt["_AudioOutputUnitStop"](self.exe, self.cpu, self.mem), 0)
        self.assertEqual(self.rt["_AudioUnitUninitialize"](self.exe, self.cpu, self.mem), 0)
        self.assertEqual(self.rt["_AudioComponentInstanceDispose"](self.exe, self.cpu, self.mem), 0)

    def test_render_callback_property_recorded(self) -> None:
        self.cpu.r[0] = 0x1111
        out_unit = self.exe.alloc(4)
        self.cpu.r[1] = out_unit
        self.rt["_AudioComponentInstanceNew"](self.exe, self.cpu, self.mem)
        unit = self.mem.read32(out_unit)
        struct_ptr = self.exe.alloc(8)
        self.mem.write32(struct_ptr, 0x2222)
        self.mem.write32(struct_ptr + 4, 0x3333)
        sp = self.exe.alloc(32)
        self.cpu.r[13] = sp
        self.mem.write32(sp, struct_ptr)
        self.mem.write32(sp + 4, 8)
        self.cpu.r[0] = unit
        self.cpu.r[1] = 23
        self.cpu.r[2] = 1
        self.cpu.r[3] = 0
        self.assertEqual(self.rt["_AudioUnitSetProperty"](self.exe, self.cpu, self.mem), 0)
        self.assertEqual(self.audio_rt.render_callback, (0x2222, 0x3333))


if __name__ == "__main__":
    unittest.main()
