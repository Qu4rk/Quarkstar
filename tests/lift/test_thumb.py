"""Unit tests for the Thumb-1 assembler/decoder, flag semantics, and interpreter.

Synthetic instructions only — no game data. These run without clang (the
differential C-emitter test lives in ``test_lift_micro.py``).
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from lifter import flags, interpret, thumb  # noqa: E402


class EncodeDecodeRoundTripTests(unittest.TestCase):
    def roundtrip(self, item):
        hw = thumb.encode([item])
        (decoded,) = thumb.decode(hw)
        return hw, decoded

    def test_movs(self) -> None:
        hw, d = self.roundtrip(("movs", 0, 0x55))
        self.assertEqual(hw, b"\x55\x20")
        self.assertEqual((d["op"], d["rd"], d["imm8"]), ("movs", 0, 0x55))

    def test_cmp_imm(self) -> None:
        hw, d = self.roundtrip(("cmp_imm", 2, 0x11))
        self.assertEqual(hw, b"\x11\x2a")
        self.assertEqual((d["op"], d["rn"], d["imm8"]), ("cmp_imm", 2, 0x11))

    def test_adds_subs_imm(self) -> None:
        _, d = self.roundtrip(("adds_imm", 1, 0, 3))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["imm3"]), ("adds_imm", 1, 0, 3))
        _, d = self.roundtrip(("subs_imm", 3, 2, 7))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["imm3"]), ("subs_imm", 3, 2, 7))

    def test_adds_subs_reg(self) -> None:
        _, d = self.roundtrip(("adds_reg", 2, 1, 0))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["rm"]), ("adds_reg", 2, 1, 0))
        _, d = self.roundtrip(("subs_reg", 3, 2, 1))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["rm"]), ("subs_reg", 3, 2, 1))

    def test_adc_sbc_cmp_reg(self) -> None:
        _, d = self.roundtrip(("adcs", 0, 1))
        self.assertEqual((d["op"], d["rd"], d["rm"]), ("adcs", 0, 1))
        _, d = self.roundtrip(("sbcs", 0, 1))
        self.assertEqual((d["op"], d["rd"], d["rm"]), ("sbcs", 0, 1))
        _, d = self.roundtrip(("cmp_reg", 0, 1))
        self.assertEqual((d["op"], d["rn"], d["rm"]), ("cmp_reg", 0, 1))

    def test_shifts(self) -> None:
        for op, base in (("lsls", 0x08), ("lsrs", 0x48), ("asrs", 0xC8)):
            _, d = self.roundtrip((op, 0, 1, 2))
            self.assertEqual((d["op"], d["rd"], d["rm"], d["imm5"]), (op, 0, 1, 2))

    def test_ldr_str(self) -> None:
        _, d = self.roundtrip(("ldr", 0, 1, 4))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["imm5"]), ("ldr", 0, 1, 4))
        _, d = self.roundtrip(("str", 0, 1, 0))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["imm5"]), ("str", 0, 1, 0))

    def test_bx_lr(self) -> None:
        hw, d = self.roundtrip(("bx", 14))
        self.assertEqual(hw, b"\x70\x47")  # 0x4770 little-endian
        self.assertEqual((d["op"], d["rm"]), ("bx", 14))

    def test_branch_label_resolution(self) -> None:
        prog = [
            ("movs", 0, 0),
            ("b", "eq", "end"),
            ("adds_imm", 0, 0, 1),
            ("label", "end"),
            ("bx", 14),
        ]
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        branch = instrs[1]
        self.assertEqual(branch["op"], "b")
        self.assertEqual(branch["cond"], 0x0)  # eq
        # end label is at address 6 (after movs, b, adds_imm); target = 2 + 4 + (off<<1) = 6
        self.assertEqual(branch["target"], 6)


class FlagSemanticsTests(unittest.TestCase):
    def test_add_overflow(self) -> None:
        r, n, z, c, v = flags.add32(0x7FFFFFFF, 1, 0)
        self.assertEqual(r, 0x80000000)
        self.assertEqual((n, z, c, v), (1, 0, 0, 1))

    def test_add_carry_wrap(self) -> None:
        r, n, z, c, v = flags.add32(0xFFFFFFFF, 1, 0)
        self.assertEqual(r, 0)
        self.assertEqual((n, z, c, v), (0, 1, 1, 0))

    def test_sub_borrow(self) -> None:
        # 0 - 1 = borrow; C (carry/no-borrow) = 0
        r, n, z, c, v = flags.sub32(0, 1, 1)
        self.assertEqual(r, 0xFFFFFFFF)
        self.assertEqual((n, z, c, v), (1, 0, 0, 0))

    def test_sub_no_borrow(self) -> None:
        r, n, z, c, v = flags.sub32(5, 3, 1)
        self.assertEqual(r, 2)
        self.assertEqual((n, z, c, v), (0, 0, 1, 0))


class InterpreterProgramTests(unittest.TestCase):
    def run_prog(self, prog, regs=None, mem_words=None):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        cpu = interpret.QsCpu()
        if regs:
            for k, v in regs.items():
                cpu.r[k] = v & 0xFFFFFFFF
        memory = bytearray(4096)
        if mem_words:
            for addr, val in mem_words.items():
                memory[addr : addr + 4] = val.to_bytes(4, "little")
        interpret.run(cpu, memory, instrs)
        return cpu, memory

    def test_arithmetic_and_return(self) -> None:
        # r1 = r0 + 3; r0 = r1 - 1; return (bx lr).
        cpu, _ = self.run_prog(
            [
                ("adds_imm", 1, 0, 3),
                ("subs_imm", 0, 1, 1),
                ("bx", 14),
            ],
            regs={0: 5},
        )
        self.assertEqual(cpu.r[1], 8)
        self.assertEqual(cpu.r[0], 7)

    def test_64bit_add_carry_chain(self) -> None:
        # 64-bit add: (r1:r0) += (r3:r2) using adcs.
        # r0 = 0xFFFFFFFF, r2 = 1 -> low word wraps to 0 with carry.
        cpu, _ = self.run_prog(
            [
                ("adds_reg", 0, 0, 2),   # r0 += r2 (low)
                ("adcs", 1, 3),          # r1 += r3 + carry (high)
                ("bx", 14),
            ],
            regs={0: 0xFFFFFFFF, 1: 0, 2: 1, 3: 0},
        )
        self.assertEqual(cpu.r[0], 0)
        self.assertEqual(cpu.r[1], 1)  # carry propagated
        self.assertEqual(cpu.c, 0)

    def test_load_store(self) -> None:
        cpu, memory = self.run_prog(
            [
                ("ldr", 0, 1, 1),   # r0 = [r1 + 4]
                ("str", 0, 1, 2),   # [r1 + 8] = r0
                ("bx", 14),
            ],
            regs={1: 0x100},
            mem_words={0x104: 0xDEADBEEF},
        )
        self.assertEqual(cpu.r[0], 0xDEADBEEF)
        self.assertEqual(int.from_bytes(memory[0x108 : 0x10C], "little"), 0xDEADBEEF)

    def test_conditional_branch(self) -> None:
        # if r0 == 0 then r1 = 1 else r1 = 2
        cpu, _ = self.run_prog(
            [
                ("cmp_imm", 0, 0),
                ("b", "ne", "else"),
                ("movs", 1, 1),
                ("b", "al", "done"),
                ("label", "else"),
                ("movs", 1, 2),
                ("label", "done"),
                ("bx", 14),
            ],
            regs={0: 0},
        )
        self.assertEqual(cpu.r[1], 1)

        cpu, _ = self.run_prog(
            [
                ("cmp_imm", 0, 0),
                ("b", "ne", "else"),
                ("movs", 1, 1),
                ("b", "al", "done"),
                ("label", "else"),
                ("movs", 1, 2),
                ("label", "done"),
                ("bx", 14),
            ],
            regs={0: 7},
        )
        self.assertEqual(cpu.r[1], 2)


if __name__ == "__main__":
    unittest.main()
