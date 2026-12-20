"""NEON single-element lane load/store (VLD1/VST1 single element) tests.

Encodings verified with clang --target=armv7-apple-ios -mthumb -march=armv7-a
-mfpu=neon; differential tests compare interpreter and compiled lifted C.
"""

from __future__ import annotations

import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from lifter import emit_c, interpret, thumb  # noqa: E402

ARENA = 65536
CLANG = shutil.which("clang")

ENCODINGS = [
    (("vld1_lane", 32, 16, 0, 0), [0xF9E0, 0x080F]),
    (("vld1_lane", 32, 16, 0, 0, 15, 3), [0xF9E0, 0x083F]),
    (("vld1_lane", 32, 16, 1, 0, 15, 3), [0xF9E0, 0x08BF]),
    (("vld1_lane", 32, 17, 1, 0, 15, 3), [0xF9E0, 0x18BF]),
    (("vst1_lane", 32, 16, 0, 0, 15, 3), [0xF9C0, 0x083F]),
    (("vst1_lane", 32, 16, 1, 0, 15, 3), [0xF9C0, 0x08BF]),
    (("vld1_lane", 8, 0, 3, 1), [0xF9A1, 0x006F]),
    (("vld1_lane", 16, 2, 1, 3, 15, 1), [0xF9A3, 0x245F]),
    (("vst1_lane", 16, 4, 1, 5), [0xF985, 0x444F]),
    (("vld1_lane", 32, 16, 0, 0, 13), [0xF9E0, 0x080D]),
    (("vld1_lane", 32, 16, 0, 0, 2), [0xF9E0, 0x0802]),
    (("vld1_lane", 8, 0, 0, 1), [0xF9A1, 0x000F]),
    (("vld1_lane", 8, 0, 1, 1), [0xF9A1, 0x002F]),
    (("vld1_lane", 8, 0, 2, 1), [0xF9A1, 0x004F]),
    (("vld1_lane", 8, 0, 4, 1), [0xF9A1, 0x008F]),
    (("vld1_lane", 8, 0, 5, 1), [0xF9A1, 0x00AF]),
    (("vld1_lane", 8, 0, 6, 1), [0xF9A1, 0x00CF]),
    (("vld1_lane", 8, 0, 7, 1), [0xF9A1, 0x00EF]),
    (("vld1_lane", 16, 0, 0, 1), [0xF9A1, 0x040F]),
    (("vld1_lane", 16, 0, 2, 1), [0xF9A1, 0x048F]),
    (("vld1_lane", 16, 0, 3, 1), [0xF9A1, 0x04CF]),
    (("vld1_lane", 32, 0, 1, 1), [0xF9A1, 0x088F]),
    (("vst1_lane", 8, 0, 7, 1), [0xF981, 0x00EF]),
    (("vst1_lane", 16, 0, 3, 1), [0xF981, 0x04CF]),
    (("vst1_lane", 32, 0, 1, 1), [0xF981, 0x088F]),
    (("vld1_lane", 8, 31, 7, 15), [0xF9EF, 0xF0EF]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


@unittest.skipUnless(CLANG is not None, "clang not available")
class NeonLaneTests(unittest.TestCase):
    def interpreter_state(self, prog, regs, mem_words, vfp_bytes):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        cpu = interpret.QsCpu()
        for k, v in regs.items():
            cpu.r[k] = v & 0xFFFFFFFF
        cpu.vfp[:] = vfp_bytes
        memory = bytearray(ARENA)
        for addr, val in mem_words.items():
            memory[addr : addr + 4] = (val & 0xFFFFFFFF).to_bytes(4, "little")
        interpret.run(cpu, memory, instrs)
        return tuple(cpu.r), fnv32(bytes(memory)), bytes(cpu.vfp)

    def compiled_state(self, prog, regs, mem_words, vfp_bytes):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        csrc = emit_c.emit_c_program(instrs, regs, (0, 0, 0, 0), mem_words, ARENA,
                                     vfp_bytes=vfp_bytes)
        with tempfile.TemporaryDirectory() as td:
            cpath = Path(td) / "lifted.c"
            epath = Path(td) / "lifted"
            cpath.write_text(csrc)
            subprocess.run(
                [CLANG, "-O2", "-ffp-contract=off", "-w", str(cpath), "-o", str(epath), "-lm"],
                check=True,
            )
            out = subprocess.run([str(epath)], check=True, capture_output=True, text=True).stdout
        lines = out.strip().splitlines()
        regs_out = tuple(int(x, 16) for x in lines[0].split())
        cksum = int(lines[2], 16)
        vfp_out = b"".join(int(x, 16).to_bytes(4, "little") for x in lines[3].split())
        return regs_out, cksum, vfp_out

    def check(self, prog, regs, mem_words, vfp_bytes):
        er, ec, ev = self.interpreter_state(prog, regs, mem_words, vfp_bytes)
        gr, gc, gv = self.compiled_state(prog, regs, mem_words, vfp_bytes)
        self.assertEqual(gr, er, "register divergence")
        self.assertEqual(gc, ec, "memory divergence")
        self.assertEqual(gv, ev, "VFP divergence")

    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_real_bytes_decode(self) -> None:
        # Real bytes at 0xbe2800: e0 f9 3f 08 = vld1.32 {d16[0]}, [r0:32].
        d = thumb.decode(bytes.fromhex("e0f93f08"), base_addr=0xBE2800)[0]
        self.assertEqual(
            (d["op"], d["elem_size"], d["vd"], d["index"], d["rn"], d["rm"], d["align"], d["wback"]),
            ("vld1_lane", 32, 16, 0, 0, 15, 3, False),
        )

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("vst1_lane", 16, 2, 1, 3, 15, 1)]))[0]
        self.assertEqual(
            (d["op"], d["elem_size"], d["vd"], d["index"], d["rn"], d["rm"], d["align"]),
            ("vst1_lane", 16, 2, 1, 3, 15, 1),
        )
        d = thumb.decode(thumb.encode([("vld1_lane", 8, 0, 5, 1)]))[0]
        self.assertEqual((d["op"], d["elem_size"], d["vd"], d["index"], d["rn"]),
                         ("vld1_lane", 8, 0, 5, 1))

    def test_invalid_forms(self) -> None:
        with self.assertRaises(AssertionError):
            thumb.encode([("vld1_lane", 32, 0, 2, 1)])
        with self.assertRaises(AssertionError):
            thumb.encode([("vld1_lane", 8, 0, 8, 1)])
        with self.assertRaises(AssertionError):
            thumb.encode([("vld1_lane", 64, 0, 0, 1)])
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xF980, 0x0C0F))  # size code 3

    def test_differential_lanes_and_writeback(self) -> None:
        mem = {
            0x1000: 0x11223344,
            0x1004: 0x55667788,
            0x1010: 0xA1B2C3D4,
        }
        vfp = bytearray(256)
        for i in range(256):
            vfp[i] = (i * 7 + 3) & 0xFF
        regs = {0: 0x1000, 3: 0x1010, 5: 0x1000, 2: 8, 14: 0}
        prog = [
            ("vld1_lane", 32, 16, 0, 0, 15, 3),
            ("vld1_lane", 32, 17, 1, 0, 15, 3),
            ("vld1_lane", 16, 2, 1, 3, 15, 1),
            ("vld1_lane", 8, 0, 3, 5),
            ("vld1_lane", 8, 0, 7, 5),
            ("vst1_lane", 32, 16, 1, 0, 15, 3),
            ("vst1_lane", 16, 2, 3, 3),
            ("vst1_lane", 8, 0, 5, 5),
            ("vld1_lane", 32, 18, 0, 0, 2),
            ("vld1_lane", 32, 19, 0, 0, 13),
            ("bx", 14),
        ]
        self.check(prog, regs, mem, bytes(vfp))
