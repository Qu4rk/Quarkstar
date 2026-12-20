"""Differential test: reference interpreter vs. lifted C (lifter micro-spike).

For each synthetic program, run the Python reference interpreter and the compiled
lifted C on identical initial state, then compare registers, flags, and a memory
checksum. Self-skips when clang is unavailable.
"""

from __future__ import annotations

import shutil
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


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def interpreter_state(prog, regs, flags, mem_words):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    cpu = interpret.QsCpu()
    for k, v in regs.items():
        cpu.r[k] = v & 0xFFFFFFFF
    cpu.n, cpu.z, cpu.c, cpu.v = flags
    memory = bytearray(ARENA)
    for addr, val in mem_words.items():
        memory[addr : addr + 4] = (val & 0xFFFFFFFF).to_bytes(4, "little")
    interpret.run(cpu, memory, instrs)
    return (tuple(cpu.r), (cpu.n, cpu.z, cpu.c, cpu.v), fnv32(bytes(memory)))


def compiled_state(prog, regs, flags, mem_words):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    csrc = emit_c.emit_c_program(instrs, regs, flags, mem_words, arena_size=ARENA)
    with tempfile.TemporaryDirectory() as td:
        cpath = Path(td) / "lifted.c"
        epath = Path(td) / "lifted"
        cpath.write_text(csrc)
        subprocess.run([CLANG, "-O2", "-w", str(cpath), "-o", str(epath), "-lm"], check=True)
        out = subprocess.run([str(epath)], check=True, capture_output=True, text=True).stdout
    lines = out.strip().splitlines()
    regs = tuple(int(x, 16) for x in lines[0].split())
    n, z, c, v = (int(x) for x in lines[1].split())
    cksum = int(lines[2], 16)
    return (regs, (n, z, c, v), cksum)


@unittest.skipUnless(CLANG is not None, "clang not available")
class DifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, flags=(0, 0, 0, 0), mem_words=None):
        regs = regs or {}
        mem_words = mem_words or {}
        expected = interpreter_state(prog, regs, flags, mem_words)
        got = compiled_state(prog, regs, flags, mem_words)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")

    def test_arithmetic_flags_overflow(self) -> None:
        self.check(
            [
                ("movs", 0, 0x7F),
                ("adds_imm", 1, 0, 1),   # r1 = 0x80 (N set)
                ("bx", 14),
            ]
        )

    def test_64bit_add_carry_chain(self) -> None:
        self.check(
            [
                ("adds_reg", 0, 0, 2),   # low word
                ("adcs", 1, 3),          # high word + carry
                ("bx", 14),
            ],
            regs={0: 0xFFFFFFFF, 1: 0, 2: 1, 3: 0},
        )

    def test_subtract_with_borrow(self) -> None:
        self.check(
            [
                ("movs", 0, 0),
                ("subs_imm", 0, 0, 1),   # r0 = 0xFFFFFFFF, C=0 (borrow)
                ("bx", 14),
            ]
        )

    def test_load_store_roundtrip(self) -> None:
        self.check(
            [
                ("ldr", 0, 1, 1),        # r0 = [r1+4]
                ("str", 0, 1, 2),        # [r1+8] = r0
                ("bx", 14),
            ],
            regs={1: 0x100},
            mem_words={0x104: 0xDEADBEEF},
        )

    def test_shifts_and_carry(self) -> None:
        self.check(
            [
                ("movs", 0, 0x80),
                ("lsls", 1, 0, 1),       # r1 = 0x100, C=0
                ("movs", 2, 0x80),
                ("lsrs", 3, 2, 1),       # r3 = 0x40, C=0
                ("movs", 4, 0x80),
                ("asrs", 5, 4, 1),       # r5 = 0x40 (sign), C=0
                ("bx", 14),
            ]
        )

    def test_conditional_branch_loop(self) -> None:
        # sum 1..4 into r1 using a counter and a conditional branch.
        self.check(
            [
                ("movs", 0, 4),          # r0 = counter
                ("movs", 1, 0),          # r1 = sum
                ("label", "loop"),
                ("cmp_imm", 0, 0),
                ("b", "eq", "done"),
                ("adds_reg", 1, 1, 0),   # sum += counter
                ("subs_imm", 0, 0, 1),   # counter--
                ("b", "al", "loop"),
                ("label", "done"),
                ("bx", 14),
            ]
        )


if __name__ == "__main__":
    unittest.main()
