"""Thumb-2 bitfield instructions (UBFX/SBFX/BFI/BFC T1) tests.

Encodings verified with clang --target=armv7-apple-ios -mthumb -march=armv7-a.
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
    (("ubfx", 0, 0, 3, 4), [0xF3C0, 0x00C3]),
    (("sbfx", 0, 0, 3, 4), [0xF340, 0x00C3]),
    (("bfi", 0, 1, 4, 8), [0xF361, 0x100B]),
    (("bfc", 2, 5, 10), [0xF36F, 0x124E]),
    (("ubfx", 3, 4, 0, 1), [0xF3C4, 0x0300]),
    (("ubfx", 3, 4, 31, 1), [0xF3C4, 0x73C0]),
    (("ubfx", 3, 4, 0, 32), [0xF3C4, 0x031F]),
    (("sbfx", 5, 6, 7, 13), [0xF346, 0x15CC]),
    (("bfi", 7, 8, 0, 16), [0xF368, 0x070F]),
    (("bfc", 9, 0, 32), [0xF36F, 0x091F]),
    (("bfc", 9, 31, 1), [0xF36F, 0x79DF]),
]


@unittest.skipUnless(CLANG is not None, "clang not available")
class Thumb2BitfieldTests(unittest.TestCase):
    def interpreter_state(self, prog, regs):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        cpu = interpret.QsCpu()
        for k, v in regs.items():
            cpu.r[k] = v & 0xFFFFFFFF
        interpret.run(cpu, bytearray(ARENA), instrs)
        return tuple(cpu.r)

    def compiled_state(self, prog, regs):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        csrc = emit_c.emit_c_program(instrs, regs, (0, 0, 0, 0), {}, ARENA)
        with tempfile.TemporaryDirectory() as td:
            cpath = Path(td) / "lifted.c"
            epath = Path(td) / "lifted"
            cpath.write_text(csrc)
            subprocess.run(
                [CLANG, "-O2", "-ffp-contract=off", "-w", str(cpath), "-o", str(epath), "-lm"],
                check=True,
            )
            out = subprocess.run([str(epath)], check=True, capture_output=True, text=True).stdout
        return tuple(int(x, 16) for x in out.strip().splitlines()[0].split())

    def check(self, prog, regs):
        expected = self.interpreter_state(prog, regs)
        got = self.compiled_state(prog, regs)
        self.assertEqual(got, expected, "register divergence")

    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_real_bytes_decode(self) -> None:
        # Real bytes at 0xbe1a7e: c0 f3 c5 00 = ubfx r0, r0, #3, #6.
        d = thumb.decode(bytes.fromhex("c0f3c500"), base_addr=0xBE1A7E)[0]
        self.assertEqual((d["op"], d["rd"], d["rn"], d["lsb"], d["width"]),
                         ("ubfx", 0, 0, 3, 6))

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("bfi", 0, 1, 4, 8)]))[0]
        self.assertEqual((d["op"], d["rd"], d["rn"], d["lsb"], d["width"]),
                         ("bfi", 0, 1, 4, 8))
        d = thumb.decode(thumb.encode([("bfc", 9, 31, 1)]))[0]
        self.assertEqual((d["op"], d["rd"], d["rn"], d["lsb"], d["width"]),
                         ("bfc", 9, 15, 31, 1))
        d = thumb.decode(thumb.encode([("sbfx", 5, 6, 7, 13)]))[0]
        self.assertEqual((d["op"], d["rd"], d["rn"], d["lsb"], d["width"]),
                         ("sbfx", 5, 6, 7, 13))

    def test_invalid_ranges(self) -> None:
        with self.assertRaises(AssertionError):
            thumb.encode([("ubfx", 0, 1, 30, 4)])
        with self.assertRaises(AssertionError):
            thumb.encode([("bfi", 0, 1, 0, 33)])
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xF3C0, 0x00DF))  # lsb 0? width 32? ok
            # lsb=7 (imm3=1,imm2=3), widthm1=31 -> lsb+width > 32
            thumb.decode(struct.pack("<2H", 0xF3C0, 0x10DF))

    def test_differential_bitfields(self) -> None:
        regs = {
            0: 0x89ABCDEF, 1: 0xFEDCBA98, 2: 0xFFFFFFFF, 3: 0x00000000,
            4: 0x12345678, 5: 0x80000001, 6: 0x7FFFFFFF, 7: 0xAAAAAAAA,
            8: 0x55555555, 9: 0xDEADBEEF, 14: 0,
        }
        prog = [
            ("ubfx", 3, 0, 3, 4),
            ("ubfx", 5, 0, 0, 32),
            ("sbfx", 6, 1, 3, 4),
            ("sbfx", 7, 1, 31, 1),
            ("sbfx", 8, 0, 0, 32),
            ("bfi", 9, 0, 4, 8),
            ("bfi", 9, 9, 0, 32),
            ("bfc", 2, 5, 10),
            ("bfc", 4, 0, 32),
            ("bfc", 4, 31, 1),
            ("ubfx", 0, 0, 31, 1),
            ("bfi", 1, 1, 30, 2),
            ("bx", 14),
        ]
        self.check(prog, regs)
