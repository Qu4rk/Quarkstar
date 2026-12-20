"""Thumb-2 SMMUL/SMMLA/SMMLS family tests."""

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
    (("smmul", 2, 0, 1), [0xFB50, 0xF201]),
    (("smmul", 0, 1, 2), [0xFB51, 0xF002]),
    (("smmul", 3, 4, 5), [0xFB54, 0xF305]),
    (("smmulr", 2, 0, 1), [0xFB50, 0xF211]),
    (("smmulr", 0, 1, 2), [0xFB51, 0xF012]),
    (("smmla", 2, 0, 1, 3), [0xFB50, 0x3201]),
    (("smmlar", 2, 0, 1, 3), [0xFB50, 0x3211]),
    (("smmls", 2, 0, 1, 3), [0xFB60, 0x3201]),
    (("smmlsr", 2, 0, 1, 3), [0xFB60, 0x3211]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


@unittest.skipUnless(CLANG is not None, "clang not available")
class Thumb2SmmulTests(unittest.TestCase):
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
        # Real bytes at 0xbe66ae: 50 fb 01 f2 = smmul r2, r0, r1.
        d = thumb.decode(bytes.fromhex("50fb01f2"), base_addr=0xBE66AE)[0]
        self.assertEqual(
            (d["op"], d["rd"], d["rn"], d["rm"], d["ra"]),
            ("smmul", 2, 0, 1, 15),
        )

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("smmlsr", 2, 0, 1, 3)]))[0]
        self.assertEqual((d["op"], d["rd"], d["rn"], d["rm"], d["ra"]),
                         ("smmlsr", 2, 0, 1, 3))
        d = thumb.decode(thumb.encode([("smmlar", 2, 0, 1, 3)]))[0]
        self.assertEqual(d["op"], "smmlar")

    def test_differential_edge_values(self) -> None:
        # Includes negative products, rounding ties, low-word borrow for SMMLS.
        regs = {
            0: 0x7FFFFFFF,
            1: 0x7FFFFFFF,
            2: 0x80000000,
            3: 0x12345678,
            4: 0xFFFFFFFF,
            5: 0x00000001,
            6: 0xDEADBEEF,
            7: 0x00000003,
            14: 0,
        }
        prog = [
            ("smmul", 8, 0, 1),
            ("smmulr", 9, 0, 1),
            ("smmla", 10, 0, 1, 3),
            ("smmlar", 10, 2, 1, 3),
            ("smmls", 11, 0, 1, 3),
            ("smmlsr", 11, 4, 5, 3),
            ("smmls", 12, 6, 7, 4),
            ("smmul", 13, 2, 2),
            ("bx", 14),
        ]
        self.check(prog, regs)
