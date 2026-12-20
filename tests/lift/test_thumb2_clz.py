"""Thumb-2 CLZ tests."""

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
    (("clz", 0, 0), [0xFAB0, 0xF080]),
    (("clz", 1, 2), [0xFAB2, 0xF182]),
    (("clz", 8, 9), [0xFAB9, 0xF889]),
    (("clz", 3, 12), [0xFABC, 0xF38C]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


@unittest.skipUnless(CLANG is not None, "clang not available")
class Thumb2ClzTests(unittest.TestCase):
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
        # Real bytes at 0xc445d2: b0 fa 80 f0 = clz r0, r0.
        d = thumb.decode(bytes.fromhex("b0fa80f0"), base_addr=0xC445D2)[0]
        self.assertEqual((d["op"], d["rd"], d["rm"]), ("clz", 0, 0))

    def test_invalid_forms(self) -> None:
        with self.assertRaises(ValueError):
            thumb.decode(bytes.fromhex("b0fa81f0"))
        with self.assertRaises(AssertionError):
            thumb.encode([("clz", 0, 15)])

    def test_differential(self) -> None:
        regs = {
            0: 0x00000000,
            1: 0x00000001,
            2: 0x80000000,
            3: 0xFFFFFFFF,
            4: 0x00010000,
            5: 0x00000080,
            6: 0x7FFFFFFF,
            7: 0x0000FFFF,
            14: 0,
        }
        prog = [
            ("clz", 8, 0),
            ("clz", 9, 1),
            ("clz", 10, 2),
            ("clz", 11, 3),
            ("clz", 12, 4),
            ("clz", 13, 5),
            ("clz", 7, 6),
            ("clz", 0, 7),
            ("bx", 14),
        ]
        self.check(prog, regs)
