"""Thumb-2 halfword multiply tests (SMUL/SMLA B/T, SMULW/SMLAW)."""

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
    (("smulbb", 0, 1, 2), [0xFB11, 0xF002]),
    (("smulbt", 0, 1, 2), [0xFB11, 0xF012]),
    (("smultb", 0, 1, 2), [0xFB11, 0xF022]),
    (("smultt", 0, 1, 2), [0xFB11, 0xF032]),
    (("smulwb", 0, 1, 2), [0xFB31, 0xF002]),
    (("smulwt", 0, 1, 2), [0xFB31, 0xF012]),
    (("smlabb", 0, 1, 2, 3), [0xFB11, 0x3002]),
    (("smlabt", 0, 1, 2, 3), [0xFB11, 0x3012]),
    (("smlatb", 0, 1, 2, 3), [0xFB11, 0x3022]),
    (("smlatt", 0, 1, 2, 3), [0xFB11, 0x3032]),
    (("smlawb", 0, 1, 2, 3), [0xFB31, 0x3002]),
    (("smlawt", 0, 1, 2, 3), [0xFB31, 0x3012]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


@unittest.skipUnless(CLANG is not None, "clang not available")
class Thumb2HalfMulTests(unittest.TestCase):
    def interpreter_state(self, prog, regs, mem_words):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        cpu = interpret.QsCpu()
        for k, v in regs.items():
            cpu.r[k] = v & 0xFFFFFFFF
        memory = bytearray(ARENA)
        for addr, val in mem_words.items():
            memory[addr : addr + 4] = (val & 0xFFFFFFFF).to_bytes(4, "little")
        interpret.run(cpu, memory, instrs)
        return tuple(cpu.r), fnv32(bytes(memory))

    def compiled_state(self, prog, regs, mem_words):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        csrc = emit_c.emit_c_program(instrs, regs, (0, 0, 0, 0), mem_words, ARENA)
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
        return regs_out, cksum

    def check(self, prog, regs=None, mem_words=None):
        regs = regs or {}
        mem_words = mem_words or {}
        er, ec = self.interpreter_state(prog, regs, mem_words)
        gr, gc = self.compiled_state(prog, regs, mem_words)
        self.assertEqual(gr, er)
        self.assertEqual(gc, ec)

    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_real_bytes_decode(self) -> None:
        # Real bytes at 0xc24d18: 10 fb 35 f0 = smultt r0, r0, r5.
        d = thumb.decode(bytes.fromhex("10fb35f0"), base_addr=0xC24D18)[0]
        self.assertEqual(
            (d["op"], d["rd"], d["rn"], d["rm"], d["ra"]),
            ("smultt", 0, 0, 5, 15),
        )

    def test_invalid_forms(self) -> None:
        with self.assertRaises(ValueError):
            thumb.encode([("smulxx", 0, 1, 2)])
        with self.assertRaises(AssertionError):
            thumb.encode([("smulbb", 0, 16, 2)])

    def test_differential(self) -> None:
        regs = {
            0: 0x8001F234,
            1: 0x7FFF8000,
            2: 0xC000BFFF,
            3: 0x12345678,
        }
        prog = [
            ("smulbb", 0, 1, 2),
            ("smulbt", 0, 1, 2),
            ("smultb", 0, 1, 2),
            ("smultt", 0, 1, 2),
            ("smulwb", 0, 1, 2),
            ("smulwt", 0, 1, 2),
            ("smlabb", 3, 1, 2, 3),
            ("smlabt", 3, 1, 2, 3),
            ("smlatb", 3, 1, 2, 3),
            ("smlatt", 3, 1, 2, 3),
            ("smlawb", 3, 1, 2, 3),
            ("smlawt", 3, 1, 2, 3),
            ("bx", 14),
        ]
        self.check(prog, regs)
