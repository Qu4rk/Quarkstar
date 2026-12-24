"""Extended Thumb-1 lifter tests (clang-verified encodings + differential).

Encodings were derived from `clang --target=armv7-apple-ios -mthumb` output for
the synthetic instruction list. Differential tests compare the reference
interpreter against the compiled lifted C on synthetic programs.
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

# (item, expected halfword) verified against clang -mthumb output
ENCODINGS = [
    (("adds_imm8", 0, 5), 0x3005),
    (("subs_imm8", 2, 3), 0x3A03),
    (("adds_imm", 0, 1, 5), 0x1D48),
    (("subs_imm", 2, 3, 7), 0x1FDA),
    (("ands", 0, 1), 0x4008),
    (("eors", 2, 3), 0x405A),
    (("lsls_reg", 4, 5), 0x40AC),
    (("lsrs_reg", 6, 7), 0x40FE),
    (("asrs_reg", 0, 1), 0x4108),
    (("rors", 2, 3), 0x41DA),
    (("adcs", 4, 5), 0x416C),
    (("sbcs", 6, 7), 0x41BE),
    (("tst", 0, 1), 0x4208),
    (("rsbs", 2, 3), 0x425A),
    (("cmp_reg", 4, 5), 0x42AC),
    (("cmn", 6, 7), 0x42FE),
    (("orrs", 0, 1), 0x4308),
    (("muls", 2, 3), 0x435A),
    (("bics", 4, 5), 0x43AC),
    (("mvns", 6, 7), 0x43FE),
    (("add_hi", 8, 1), 0x4488),
    (("cmp_hi", 8, 1), 0x4588),
    (("mov_hi", 8, 1), 0x4688),
    (("ldr_literal", 0, 2), 0x4802),
    (("ldr_reg", 0, 1, 2), 0x5888),
    (("str_reg", 0, 1, 2), 0x5088),
    (("strb_reg", 0, 1, 2), 0x5488),
    (("ldrb_reg", 0, 1, 2), 0x5C88),
    (("strb_imm", 0, 1, 3), 0x70C8),
    (("ldrb_imm", 0, 1, 3), 0x78C8),
    (("strh_imm", 0, 1, 2), 0x8088),
    (("ldrh_imm", 0, 1, 2), 0x8888),
    (("str_sp", 0, 2), 0x9002),
    (("ldr_sp", 0, 2), 0x9802),
    (("add_rd_sp", 0, 2), 0xA802),
    (("add_sp", 4), 0xB004),
    (("sub_sp", 4), 0xB084),
    (("push", [4, 5, 14]), 0xB530),
    (("pop", [4, 5, 15]), 0xBD30),
    (("ldmia", 0, [1, 2]), 0xC806),
    (("stmia", 0, [1, 2]), 0xC006),
    (("bx", 14), 0x4770),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def interpreter_state(prog, regs=None, flags=(0, 0, 0, 0), mem_words=None):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    cpu = interpret.QsCpu()
    for k, v in (regs or {}).items():
        cpu.r[k] = v & 0xFFFFFFFF
    cpu.n, cpu.z, cpu.c, cpu.v = flags
    memory = bytearray(ARENA)
    for addr, val in (mem_words or {}).items():
        memory[addr : addr + 4] = (val & 0xFFFFFFFF).to_bytes(4, "little")
    interpret.run(cpu, memory, instrs)
    return (tuple(cpu.r), (cpu.n, cpu.z, cpu.c, cpu.v), fnv32(bytes(memory)))


def compiled_state(prog, regs=None, flags=(0, 0, 0, 0), mem_words=None):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    csrc = emit_c.emit_c_program(instrs, regs or {}, flags, mem_words or {}, ARENA)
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
    n, z, c, v = (int(x) for x in lines[1].split())
    cksum = int(lines[2], 16)
    return (regs_out, (n, z, c, v), cksum)


class EncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hw in ENCODINGS:
            self.assertEqual(thumb._encode_instr(item), hw, f"{item}")

    def test_decode_round_trip_fields(self) -> None:
        cases = [
            (0x3005, {"op": "adds_imm8", "rd": 0, "imm8": 5}),
            (0x3A03, {"op": "subs_imm8", "rd": 2, "imm8": 3}),
            (0x5888, {"op": "ldr_reg", "rd": 0, "rb": 1, "ro": 2}),
            (0x5088, {"op": "str_reg", "rd": 0, "rb": 1, "ro": 2}),
            (0x5488, {"op": "strb_reg", "rd": 0, "rb": 1, "ro": 2}),
            (0x5C88, {"op": "ldrb_reg", "rd": 0, "rb": 1, "ro": 2}),
            (0x70C8, {"op": "strb_imm", "rd": 0, "rb": 1, "imm5": 3}),
            (0x78C8, {"op": "ldrb_imm", "rd": 0, "rb": 1, "imm5": 3}),
            (0x8088, {"op": "strh_imm", "rd": 0, "rb": 1, "imm5": 2}),
            (0x8888, {"op": "ldrh_imm", "rd": 0, "rb": 1, "imm5": 2}),
            (0x9002, {"op": "str_sp", "rd": 0, "imm8": 2}),
            (0x9802, {"op": "ldr_sp", "rd": 0, "imm8": 2}),
            (0xA802, {"op": "add_rd_sp", "rd": 0, "imm8": 2}),
            (0xB004, {"op": "add_sp", "imm7": 4}),
            (0xB084, {"op": "sub_sp", "imm7": 4}),
            (0x4488, {"op": "add_hi", "rd": 8, "rm": 1}),
            (0x4588, {"op": "cmp_hi", "rd": 8, "rm": 1}),
            (0x4688, {"op": "mov_hi", "rd": 8, "rm": 1}),
            (0x4802, {"op": "ldr_literal", "rd": 0, "imm8": 2}),
        ]
        for hw, expected in cases:
            (decoded,) = thumb.decode(hw.to_bytes(2, "little"))
            for key, value in expected.items():
                self.assertEqual(decoded[key], value, f"{hw:#06x} key {key}: {decoded}")
        (push,) = thumb.decode((0xB530).to_bytes(2, "little"))
        self.assertEqual((push["op"], push["regs"]), ("push", [4, 5, 14]))
        (pop,) = thumb.decode((0xBD30).to_bytes(2, "little"))
        self.assertEqual((pop["op"], pop["regs"]), ("pop", [4, 5, 15]))
        (ldmia,) = thumb.decode((0xC806).to_bytes(2, "little"))
        self.assertEqual((ldmia["op"], ldmia["rb"], ldmia["regs"]), ("ldmia", 0, [1, 2]))
        (stmia,) = thumb.decode((0xC006).to_bytes(2, "little"))
        self.assertEqual((stmia["op"], stmia["rb"], stmia["regs"]), ("stmia", 0, [1, 2]))

    def test_unconditional_branch_encoding(self) -> None:
        data = thumb.encode([("b_uncond", "back"), ("label", "back"), ("bx", 14)])
        # branch at offset 0 targets offset 2 -> off = (2 - 0 - 4) >> 1 = -1
        self.assertEqual(data[:2], ((0xE000 | (-1 & 0x7FF))).to_bytes(2, "little"))
        decoded = thumb.decode(data)
        self.assertEqual(decoded[0]["op"], "b_uncond")
        self.assertEqual(decoded[0]["target"], 2)


@unittest.skipUnless(CLANG is not None, "clang not available")
class ExtendedDifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, flags=(0, 0, 0, 0), mem_words=None):
        expected = interpreter_state(prog, regs, flags, mem_words)
        got = compiled_state(prog, regs, flags, mem_words)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")

    def test_adds_subs_imm8_flags(self) -> None:
        self.check(
            [("movs", 0, 0xF0), ("adds_imm8", 0, 0x20), ("subs_imm8", 1, 1), ("bx", 14)],
            regs={1: 0},
        )
        self.check(
            [("movs", 0, 0x7F), ("adds_imm8", 0, 1), ("bx", 14)],
        )

    def test_logical_alu_ops(self) -> None:
        self.check(
            [
                ("ands", 0, 1),
                ("eors", 2, 3),
                ("orrs", 4, 5),
                ("bics", 6, 7),
                ("mvns", 0, 3),
                ("muls", 2, 4),
                ("tst", 4, 5),
                ("cmn", 6, 7),
                ("rsbs", 1, 3),
                ("bx", 14),
            ],
            regs={
                0: 0xF0F0F0F0,
                1: 0x0FF00FF0,
                2: 0x00010002,
                3: 0x00000003,
                4: 0x80000001,
                5: 0x00000001,
                6: 0xFFFFFFFF,
                7: 0x80000000,
            },
        )

    def test_register_shifts_edge_counts(self) -> None:
        for count in (0, 1, 8, 31, 32, 33, 255):
            prog = [
                ("lsls_reg", 0, 4),
                ("lsrs_reg", 1, 4),
                ("asrs_reg", 2, 4),
                ("rors", 3, 4),
                ("bx", 14),
            ]
            self.check(
                prog,
                regs={0: 0x80000001, 1: 0x80000001, 2: 0x80000001, 3: 0x80000001, 4: count},
            )

    def test_high_register_ops(self) -> None:
        self.check(
            [("add_hi", 8, 1), ("cmp_hi", 8, 1), ("mov_hi", 9, 8), ("bx", 14)],
            regs={1: 0x10, 8: 0xFFFFFFF0},
        )
        # MOV high must not change flags.
        self.check(
            [("mov_hi", 8, 1), ("bx", 14)],
            regs={1: 0x12345678},
            flags=(1, 0, 1, 0),
        )

    def test_high_register_pc_operand(self) -> None:
        # add_hi/mov_hi/cmp_hi with Rm=PC use instruction address + 4 directly;
        # unlike ADR/LDR literal, bit[1] is NOT cleared (verified against real
        # game code at 0xbe3306 and 0x4db132).
        prog = [("add_hi", 0, 15), ("mov_hi", 1, 15), ("cmp_hi", 2, 15), ("bx", 14)]
        self.check(prog, regs={0: 0x1000, 2: 8})
        regs, flags, _ = interpreter_state(prog, regs={0: 0x1000, 2: 8})
        self.assertEqual(regs[0], 0x1004)
        self.assertEqual(regs[1], 6)  # mov_hi at addr 2 -> PC = 2 + 4 = 6
        self.assertEqual(flags[1], 1)  # cmp_hi at addr 4 -> PC = 8, 8-8==0 sets Z
        # 2-mod-4 instruction addresses:
        # 0: mov_hi(9,9), 2: add_hi(0,pc)->6, 4: mov_hi(1,pc)->8, 6: cmp_hi(2,pc)->10
        prog2 = [
            ("mov_hi", 9, 9),
            ("add_hi", 0, 15),
            ("mov_hi", 1, 15),
            ("cmp_hi", 2, 15),
            ("bx", 14),
        ]
        self.check(prog2, regs={0: 0x100, 2: 10})
        regs2, flags2, _ = interpreter_state(prog2, regs={0: 0x100, 2: 10})
        self.assertEqual(regs2[0], 0x106)
        self.assertEqual(regs2[1], 8)
        self.assertEqual(flags2[1], 1)

    def test_byte_and_halfword_memory(self) -> None:
        self.check(
            [
                ("ldrb_imm", 0, 1, 3),     # byte at 0x103
                ("strb_imm", 0, 1, 4),     # byte at 0x104
                ("ldrh_imm", 2, 1, 2),     # halfword at 0x104
                ("strh_imm", 2, 1, 3),     # halfword at 0x106
                ("ldr_reg", 3, 1, 4),      # word at 0x100 + r4
                ("str_reg", 3, 1, 5),
                ("ldrb_reg", 4, 1, 6),
                ("strb_reg", 4, 1, 7),
                ("bx", 14),
            ],
            regs={1: 0x100, 4: 4, 5: 8, 6: 1, 7: 9},
            mem_words={0x100: 0x11223344, 0x104: 0xAABBCCDD},
        )

    def test_sp_relative_and_add_sp(self) -> None:
        self.check(
            [
                ("add_sp", 4),
                ("str_sp", 0, 0),
                ("sub_sp", 1),
                ("ldr_sp", 1, 1),
                ("add_rd_sp", 2, 2),
                ("bx", 14),
            ],
            regs={0: 0xDEADBEEF, 13: 0x400},
        )

    def test_literal_load_and_adr(self) -> None:
        # ldr_literal at addr 0 with imm8=1 reads align4(4)+4 = 8.
        self.check([("ldr_literal", 0, 1), ("bx", 14)], mem_words={8: 0xCAFEBABE})
        # adr at addr 0 with imm8=2 = 8.
        self.check([("adr", 0, 2), ("bx", 14)])

    def test_push_pop_and_ldmia_stmia(self) -> None:
        self.check(
            [
                ("push", [4, 6, 14]),
                ("movs", 5, 1),
                ("pop", [4, 6, 15]),
            ],
            regs={4: 0x11111111, 6: 0x22222222, 13: 0x800, 14: 0x101},
        )
        self.check(
            [
                ("stmia", 0, [1, 2]),
                ("ldmia", 0, [3, 4]),
                ("bx", 14),
            ],
            regs={0: 0x300, 1: 0xAAAA5555, 2: 0x12345678},
        )

    def test_branch_unconditional_skips(self) -> None:
        self.check(
            [
                ("b_uncond", "skip"),
                ("movs", 0, 1),
                ("label", "skip"),
                ("movs", 1, 2),
                ("bx", 14),
            ]
        )

    def test_conditional_loop_with_new_ops(self) -> None:
        self.check(
            [
                ("movs", 0, 4),
                ("movs", 1, 0),
                ("label", "loop"),
                ("cmp_imm", 0, 0),
                ("b", "eq", "done"),
                ("adds_reg", 1, 1, 0),
                ("subs_imm8", 0, 1),
                ("b_uncond", "loop"),
                ("label", "done"),
                ("bx", 14),
            ]
        )


if __name__ == "__main__":
    unittest.main()
