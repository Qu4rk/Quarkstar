"""Thumb-2 wide multiply (UMULL/SMULL/UMLAL/SMLAL T1) tests.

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
    (("umull", 0, 1, 6, 0), [0xFBA6, 0x0100]),
    (("smull", 0, 1, 6, 0), [0xFB86, 0x0100]),
    (("umlal", 0, 1, 6, 0), [0xFBE6, 0x0100]),
    (("smlal", 0, 1, 6, 0), [0xFBC6, 0x0100]),
    (("umull", 2, 3, 4, 5), [0xFBA4, 0x2305]),
    (("smull", 2, 3, 4, 5), [0xFB84, 0x2305]),
    (("umull", 4, 5, 6, 7), [0xFBA6, 0x4507]),
    (("smull", 4, 5, 6, 7), [0xFB86, 0x4507]),
    (("umull", 8, 9, 10, 11), [0xFBAA, 0x890B]),
    (("smull", 8, 9, 10, 11), [0xFB8A, 0x890B]),
    (("umull", 12, 14, 0, 1), [0xFBA0, 0xCE01]),
    (("smull", 12, 14, 0, 1), [0xFB80, 0xCE01]),
    (("mul", 0, 1, 2), [0xFB01, 0xF002]),
    (("mla", 0, 1, 2, 3), [0xFB01, 0x3002]),
    (("mls", 0, 1, 2, 3), [0xFB01, 0x3012]),
    (("mls", 0, 0, 2, 6), [0xFB00, 0x6012]),
]


@unittest.skipUnless(CLANG is not None, "clang not available")
class Thumb2MulTests(unittest.TestCase):
    def interpreter_state(self, prog, regs):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        cpu = interpret.QsCpu()
        for k, v in regs.items():
            cpu.r[k] = v & 0xFFFFFFFF
        memory = bytearray(ARENA)
        interpret.run(cpu, memory, instrs)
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
        # Real bytes at 0xbddc74: a6 fb 00 01 = umull r0, r1, r6, r0.
        d = thumb.decode(bytes.fromhex("a6fb0001"), base_addr=0xBDDC74)[0]
        self.assertEqual((d["op"], d["rdlo"], d["rdhi"], d["rn"], d["rm"]),
                         ("umull", 0, 1, 6, 0))

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("smlal", 12, 14, 0, 1)]))[0]
        self.assertEqual((d["op"], d["rdlo"], d["rdhi"], d["rn"], d["rm"]),
                         ("smlal", 12, 14, 0, 1))
        d = thumb.decode(bytes.fromhex("00fb1260"), base_addr=0xBDDC7E)[0]
        self.assertEqual((d["op"], d["rd"], d["rn"], d["rm"], d["ra"]),
                         ("mls", 0, 0, 2, 6))
        d = thumb.decode(thumb.encode([("mul", 0, 1, 2)]))[0]
        self.assertEqual((d["op"], d["rd"], d["rn"], d["rm"], d["ra"]),
                         ("mul", 0, 1, 2, 15))
        d = thumb.decode(thumb.encode([("mla", 0, 1, 2, 3)]))[0]
        self.assertEqual((d["op"], d["rd"], d["rn"], d["rm"], d["ra"]),
                         ("mla", 0, 1, 2, 3))
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xFB01, 0xF012))

    def test_differential_mul_mla_mls(self) -> None:
        regs = {
            0: 0x12345678, 1: 0xFFFFFFFD, 2: 0x00000007, 3: 0xCAFEBABE,
            4: 0x80000000, 5: 0xFFFFFFFF, 6: 0x9ABCDEF0, 7: 0x01010101,
            8: 0xFFFFFFFF, 9: 7, 14: 0,
        }
        prog = [
            ("mul", 8, 4, 5),
            ("mla", 8, 1, 2, 3),
            ("mls", 6, 4, 5, 7),
            ("mul", 9, 9, 9),
            ("mla", 0, 0, 1, 2),
            ("mls", 3, 4, 5, 3),
            ("bx", 14),
        ]
        self.check(prog, regs)

    def test_differential_unsigned_signed_accumulate(self) -> None:
        regs = {
            0: 0xFFFFFFFF, 1: 0xFFFFFFFF, 2: 0x80000000, 3: 0x7FFFFFFF,
            4: 0x12345678, 5: 0x9ABCDEF0, 6: 0xFFFFFFFE, 7: 0x00000003,
            8: 0xDEADBEEF, 9: 0xCAFEBABE, 10: 0x80000000, 11: 0xFFFFFFFF,
            12: 0x11111111, 13: 0x22222222, 14: 0, 15: 0,
        }
        prog = [
            ("umull", 14, 15, 6, 7),
            ("smull", 12, 13, 6, 7),
            ("umlal", 8, 9, 4, 5),
            ("smlal", 8, 9, 2, 3),
            ("smull", 0, 1, 10, 11),
            ("umull", 2, 3, 12, 13),
            ("bx", 14),
        ]
        self.check(prog, regs)
