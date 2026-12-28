"""Thumb-2 (32-bit) lifter tests (clang-verified encodings + differential).

Encodings were derived from `clang --target=armv7-apple-ios -mthumb` output
(see comments in the test). Differential tests compare the reference
interpreter against the compiled lifted C on synthetic programs.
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

# (item, expected halfwords in instruction order) verified against clang.
ENCODINGS = [
    (("movw", 0, 0x1234), [0xF241, 0x2034]),
    (("movt", 0, 0xABCD), [0xF6CA, 0x30CD]),
    (("ldr_wide", 1, 2, 0x40), [0xF8D2, 0x1040]),
    (("str_wide", 1, 2, 0xFFC), [0xF8C2, 0x1FFC]),
    (("ldrb_wide", 1, 2, 5), [0xF892, 0x1005]),
    (("strb_wide", 1, 2, 7), [0xF882, 0x1007]),
    (("ldrh_wide", 1, 2, 6), [0xF8B2, 0x1006]),
    (("strh_wide", 1, 2, 10), [0xF8A2, 0x100A]),
    (("ldrsb_reg", 1, 2, 3), [0x56D1]),
    (("ldrsh_reg", 1, 2, 3), [0x5ED1]),
    (("ldrsb_wide", 1, 2, 3), [0xF992, 0x1003]),
    (("ldrsh_wide", 1, 2, 3), [0xF9B2, 0x1003]),
    (("ldr_wide_reg", 1, 2, 3, 0), [0xF852, 0x1003]),
    (("str_wide_reg", 1, 2, 3, 0), [0xF842, 0x1003]),
    (("ldrb_wide_reg", 1, 2, 3, 0), [0xF812, 0x1003]),
    (("strb_wide_reg", 1, 2, 3, 0), [0xF802, 0x1003]),
    (("ldrh_wide_reg", 1, 2, 3, 0), [0xF832, 0x1003]),
    (("strh_wide_reg", 1, 2, 3, 0), [0xF822, 0x1003]),
    (("ldrsb_wide_reg", 1, 2, 3, 0), [0xF912, 0x1003]),
    (("ldrsh_wide_reg", 1, 2, 3, 0), [0xF932, 0x1003]),
    (("ldr_wide_reg", 1, 2, 3, 2), [0xF852, 0x1023]),
    (("str_wide_pre", 1, 2, 8), [0xF842, 0x1F08]),
    (("ldr_wide_pre", 1, 2, 8), [0xF852, 0x1F08]),
    (("str_wide_post", 1, 2, 8), [0xF842, 0x1B08]),
    (("ldr_wide_post", 1, 2, 8), [0xF852, 0x1B08]),
    (("ldrb_wide_post", 1, 2, 4), [0xF812, 0x1B04]),
    (("strb_wide_pre", 1, 2, -4), [0xF802, 0x1D04]),
    (("ldrh_wide_post", 1, 2, -4), [0xF832, 0x1904]),
    (("ldrb_wide_off8", 1, 2, -2), [0xF812, 0x1C02]),
    (("blx_reg", 3), [0x4798]),
    (("push_w", [4, 8, 14]), [0xE92D, 0x4110]),
    (("pop_w", [4, 8, 15]), [0xE8BD, 0x8110]),
    (("add_w_imm", 1, 2, 0x40), [0xF102, 0x0140]),
    (("sub_w_imm", 1, 2, 0x40), [0xF1A2, 0x0140]),
    (("adds_w_imm", 1, 2, 0x40), [0xF112, 0x0140]),
    (("subs_w_imm", 1, 2, 0x40), [0xF1B2, 0x0140]),
    (("addw", 1, 2, 0x123), [0xF202, 0x1123]),
    (("subw", 1, 2, 0x456), [0xF2A2, 0x4156]),
    (("sub_w_imm", 13, 13, 0x20C), [0xF5AD, 0x7D03]),
    (("add_w_imm", 1, 1, 0x1A8), [0xF501, 0x71D4]),
    (("bic_w", 4, 4, 0xF), [0xF024, 0x040F]),
    (("mov_w_imm", 1, 0x80000000), [0xF04F, 0x4100]),
    (("movs_w_imm", 1, 0xFF000000), [0xF05F, 0x417F]),
    (("mvn_w_imm", 1, 0xFF), [0xF06F, 0x01FF]),
    (("ands_w", 1, 2, 0xFF), [0xF012, 0x01FF]),
    (("tst_w_imm", 1, 0x80000000), [0xF011, 0x4F00]),
    (("cmp_w_imm", 1, 0x100), [0xF5B1, 0x7F80]),
    (("cmn_w_imm", 1, 0x100), [0xF511, 0x7F80]),
    (("orr_w", 1, 2, 0xFF), [0xF042, 0x01FF]),
    (("orn_w", 1, 2, 0xFF), [0xF062, 0x01FF]),
    (("eor_w", 1, 2, 0xFF), [0xF082, 0x01FF]),
    (("teq_w_imm", 1, 0xFF), [0xF091, 0x0FFF]),
    (("bic_w", 3, 4, 0xFF), [0xF024, 0x03FF]),
    (("mov_w_imm", 1, 0x00AB00AB), [0xF04F, 0x11AB]),
    (("mov_w_imm", 1, 0xAB00AB00), [0xF04F, 0x21AB]),
    (("mov_w_imm", 1, 0xABABABAB), [0xF04F, 0x31AB]),
    (("add_w_imm", 1, 2, 0xFF00FF00), [0xF102, 0x21FF]),
    (("sub_w_imm", 1, 2, 0xABABABAB), [0xF1A2, 0x31AB]),
    (("it", "", "eq"), [0xBF08]),
    (("it", "t", "eq"), [0xBF04]),
    (("it", "e", "ne"), [0xBF14]),
    (("it", "tt", "eq"), [0xBF02]),
    (("it", "te", "eq"), [0xBF06]),
    (("it", "tee", "eq"), [0xBF07]),
    (("it", "t", "ne"), [0xBF1C]),
    (("it", "te", "ne"), [0xBF1A]),
    (("and_w_reg", 1, 2, 3), [0xEA02, 0x0103]),
    (("ands_w_reg", 7, 8, 9, "lsr", 4), [0xEA18, 0x1719]),
    (("bic_w_reg", 1, 2, 3), [0xEA22, 0x0103]),
    (("orr_w_reg", 1, 2, 3), [0xEA42, 0x0103]),
    (("orn_w_reg", 1, 2, 3), [0xEA62, 0x0103]),
    (("eor_w_reg", 1, 2, 3), [0xEA82, 0x0103]),
    (("add_w_reg", 1, 2, 3), [0xEB02, 0x0103]),
    (("adds_w_reg", 1, 2, 3), [0xEB12, 0x0103]),
    (("adc_w_reg", 1, 2, 3), [0xEB42, 0x0103]),
    (("sbc_w_reg", 1, 2, 3), [0xEB62, 0x0103]),
    (("sub_w_reg", 1, 2, 3), [0xEBA2, 0x0103]),
    (("subs_w_reg", 1, 2, 3), [0xEBB2, 0x0103]),
    (("rsb_w_reg", 1, 2, 3), [0xEBC2, 0x0103]),
    (("mov_w_reg", 1, 2), [0xEA4F, 0x0102]),
    (("mvn_w_reg", 1, 2), [0xEA6F, 0x0102]),
    (("mov_w_reg", 1, 2, "lsl", 3), [0xEA4F, 0x01C2]),
    (("mov_w_reg", 3, 4, "lsr", 0), [0xEA4F, 0x0314]),
    (("mov_w_reg", 5, 6, "asr", 0), [0xEA4F, 0x0526]),
    (("mov_w_reg", 7, 8, "ror", 0), [0xEA4F, 0x0738]),
    (("movs_w_reg", 3, 4, "asr", 1), [0xEA5F, 0x0364]),
    (("sub_w_reg", 4, 5, 6, "lsl", 3), [0xEBA5, 0x04C6]),
    (("subs_w_reg", 4, 5, 6, "ror", 2), [0xEBB5, 0x04B6]),
    (("rsb_w_reg", 7, 8, 9), [0xEBC8, 0x0709]),
    (("ldr_wide", 1, 15, 0x13C), [0xF8DF, 0x113C]),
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


class Thumb2EncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_branch_encodings_match_clang(self) -> None:
        # Same instruction layout as the clang fixture: bl @0 -> target 14
        # (off 10 -> F000 F805), b.w @6 (off 4 -> F000 B802),
        # beq.w @10 (off 0 -> F000 8000).
        prog = [
            ("bl", "t"),
            ("blx_reg", 3),
            ("b_uncond_w", "t"),
            ("b_w", "eq", "t"),
            ("label", "t"),
            ("bx", 14),
        ]
        data = thumb.encode(prog)
        hws = list(struct.unpack(f"<{len(data) // 2}H", data))
        self.assertEqual(
            hws,
            [0xF000, 0xF805, 0x4798, 0xF000, 0xB802, 0xF000, 0x8000, 0x4770],
        )
        # Self-loop beq.w (off -4) matches clang's F43F AFFE.
        loop = thumb.encode([("label", "top"), ("b_w", "eq", "top")])
        self.assertEqual(struct.unpack("<2H", loop), (0xF43F, 0xAFFE))
        self.assertEqual(thumb.decode(loop)[0]["target"], 0)
        decoded = thumb.decode(thumb.encode(prog))
        self.assertEqual((decoded[0]["op"], decoded[0]["target"]), ("bl", 14))
        self.assertEqual((decoded[2]["op"], decoded[2]["target"]), ("b_uncond", 14))
        self.assertEqual((decoded[3]["op"], decoded[3]["cond"], decoded[3]["target"]),
                         ("b", 0, 14))

    def test_modified_immediate_expansion(self) -> None:
        self.assertEqual(thumb.thumb_expand_imm(0x040), (0x40, None))
        self.assertEqual(thumb.thumb_expand_imm(0x1AB), (0x00AB00AB, None))
        self.assertEqual(thumb.thumb_expand_imm(0x2AB), (0xAB00AB00, None))
        self.assertEqual(thumb.thumb_expand_imm(0x3AB), (0xABABABAB, None))
        self.assertEqual(thumb.thumb_expand_imm(0xF03), (0x20C, 0))
        self.assertEqual(thumb.thumb_expand_imm(0xFD4), (0x1A8, 0))
        self.assertEqual(thumb.thumb_expand_imm(0x400), (0x80000000, 1))
        with self.assertRaises(ValueError):
            thumb.encode_thumb_imm(0x12341234)

    def test_decode_fields(self) -> None:
        def decode_one(item):
            (instr,) = thumb.decode(thumb.encode([item]))
            return instr

        d = decode_one(("movw", 0, 0x1234))
        self.assertEqual((d["op"], d["rd"], d["imm16"], d["size"]), ("movw", 0, 0x1234, 4))
        d = decode_one(("movt", 0, 0xABCD))
        self.assertEqual((d["op"], d["rd"], d["imm16"]), ("movt", 0, 0xABCD))
        d = decode_one(("ldr_wide", 1, 2, 0x40))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["imm"], d["wb"], d["post"]),
                         ("ldr_wide", 1, 2, 0x40, False, False))
        d = decode_one(("strb_wide_pre", 1, 2, -4))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["imm"], d["wb"], d["post"]),
                         ("strb_wide", 1, 2, -4, True, False))
        d = decode_one(("ldrh_wide_post", 1, 2, -4))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["imm"], d["wb"], d["post"]),
                         ("ldrh_wide", 1, 2, -4, True, True))
        d = decode_one(("ldr_wide_reg", 1, 2, 3, 2))
        self.assertEqual((d["op"], d["rd"], d["rb"], d["ro"], d["shift"]),
                         ("ldr_wide_reg", 1, 2, 3, 2))
        d = decode_one(("ldrsb_reg", 1, 2, 3))
        self.assertEqual((d["op"], d["rd"], d["rb"], d["ro"], d["size"]),
                         ("ldrsb_reg", 1, 2, 3, 2))
        d = decode_one(("ldrsh_reg", 1, 2, 3))
        self.assertEqual((d["op"], d["rd"], d["rb"], d["ro"]), ("ldrsh_reg", 1, 2, 3))
        d = decode_one(("ldrsb_wide", 1, 2, 3))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["imm"]), ("ldrsb_wide", 1, 2, 3))
        d = decode_one(("blx_reg", 3))
        self.assertEqual((d["op"], d["rm"], d["size"]), ("blx_reg", 3, 2))
        d = decode_one(("push_w", [4, 8, 14]))
        self.assertEqual((d["op"], d["regs"], d["size"]), ("push_w", [4, 8, 14], 4))
        d = decode_one(("pop_w", [4, 8, 15]))
        self.assertEqual((d["op"], d["regs"]), ("pop_w", [4, 8, 15]))
        d = decode_one(("mov_w_imm", 1, 0x80000000))
        self.assertEqual(
            (d["op"], d["mdop"], d["s"], d["rd"], d["rn"], d["imm32"], d["carry"]),
            ("dp_imm", 2, 0, 1, 15, 0x80000000, 1),
        )
        d = decode_one(("sub_w_imm", 13, 13, 0x20C))
        self.assertEqual(
            (d["op"], d["mdop"], d["rd"], d["rn"], d["imm32"]),
            ("dp_imm", 13, 13, 13, 0x20C),
        )
        d = decode_one(("cmp_w_imm", 2, 0x100))
        self.assertEqual((d["op"], d["mdop"], d["s"], d["rd"], d["rn"]),
                         ("dp_imm", 13, 1, 15, 2))
        d = decode_one(("addw", 1, 2, 0x123))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["imm12"]), ("addw", 1,2,0x123))
        d = decode_one(("subw", 1, 2, 0x456))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["imm12"]), ("subw", 1,2,0x456))
        d = decode_one(("subs_w_reg", 4, 5, 6, "ror", 2))
        self.assertEqual(
            (d["op"], d["mdop"], d["s"], d["rd"], d["rn"], d["rm"],
             d["shift_type"], d["shift_amount"]),
            ("dp_reg", 13, 1, 4, 5, 6, 3, 2),
        )
        d = decode_one(("mov_w_reg", 1, 2, "lsr", 0))
        self.assertEqual((d["op"], d["mdop"], d["rn"], d["shift_type"], d["shift_amount"]),
                         ("dp_reg", 2, 15, 1, 0))
        d = decode_one(("ldr_wide", 1, 15, 0x13C))
        self.assertEqual((d["op"], d["rd"], d["target"]), ("ldr_wide_literal", 1, 0x140))

    def test_it_block_decode_and_encode(self) -> None:
        prog = [
            ("it", "t", "eq"),
            ("add_w_reg", 1, 2, 3),
            ("str_wide", 1, 4, 0),
            ("bx", 14),
        ]
        d = thumb.decode(thumb.encode(prog))
        self.assertEqual((d[0]["op"], d[0]["firstcond"], d[0]["mask"]), ("it", 0, 4))
        self.assertEqual(d[1].get("it_cond"), 0)
        self.assertEqual(d[2].get("it_cond"), 0)
        self.assertNotIn("it_cond", d[3])

        prog = [
            ("it", "e", "ne"),
            ("add_w_reg", 1, 2, 3),
            ("mov_w_reg", 4, 5),
            ("bx", 14),
        ]
        d = thumb.decode(thumb.encode(prog))
        self.assertEqual((d[0]["op"], d[0]["firstcond"], d[0]["mask"]), ("it", 1, 4))
        self.assertEqual(d[1].get("it_cond"), 1)
        self.assertEqual(d[2].get("it_cond"), 0)
        self.assertNotIn("it_cond", d[3])

    def test_blx_imm_encode_decode(self) -> None:
        prog = [
            ("blx_imm", "t"),
            ("nop",),
            ("nop",),
            ("label", "t"),
            ("bx", 14),
        ]
        data = thumb.encode(prog)
        hws = list(struct.unpack(f"<{len(data) // 2}H", data))
        self.assertEqual(hws, [0xF000, 0xE802, 0xBF00, 0xBF00, 0x4770])
        d = thumb.decode(data)
        self.assertEqual((d[0]["op"], d[0]["target"]), ("blx_imm", 8))

    def test_it_condition_emission_avoids_extraneous_parentheses(self) -> None:
        for cond in ("hi", "ge"):
            instrs = thumb.decode(
                thumb.encode([("it", "t", cond), ("add_w_reg", 1, 2, 3), ("bx", 14)])
            )
            body = emit_c.emit_fn(instrs[:2])
            self.assertNotIn("if ((", body)
        ge = thumb.decode(thumb.encode([("it", "t", "ge"), ("add_w_reg", 1, 2, 3), ("bx", 14)]))
        self.assertIn("if (cpu->n == cpu->v)", emit_c.emit_fn(ge[:2]))

    def test_pkhtb_shift_operand_is_parenthesized(self) -> None:
        body = emit_c.emit_fn([
            {"addr": 0x1000, "op": "pkhtb", "rd": 1, "rn": 2, "rm": 3, "imm": 16}
        ])
        self.assertIn("(((uint32_t)((int32_t)cpu->r[3] >> 16)) & 0xFFFFu)", body)


@unittest.skipUnless(CLANG is not None, "clang not available")
class Thumb2DifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, flags=(0, 0, 0, 0), mem_words=None):
        expected = interpreter_state(prog, regs, flags, mem_words)
        got = compiled_state(prog, regs, flags, mem_words)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")

    def test_movw_movt(self) -> None:
        self.check(
            [("movw", 0, 0x1234), ("movt", 0, 0xABCD), ("bx", 14)],
            regs={0: 0xFFFFFFFF},
        )

    def test_wide_positive_load_store(self) -> None:
        self.check(
            [
                ("movw", 0, 0x3344),
                ("movt", 0, 0x1122),
                ("str_wide", 0, 2, 0x40),
                ("strb_wide", 0, 2, 0x50),
                ("strh_wide", 0, 2, 0x52),
                ("ldr_wide", 1, 2, 0x40),
                ("ldrb_wide", 3, 2, 0x50),
                ("ldrh_wide", 4, 2, 0x52),
                ("bx", 14),
            ],
            regs={2: 0x200},
        )

    def test_signed_loads(self) -> None:
        self.check(
            [
                ("ldrsb_reg", 0, 2, 3),
                ("ldrsh_reg", 1, 2, 3),
                ("ldrsb_wide", 4, 2, 3),
                ("ldrsh_wide", 5, 2, 2),
                ("bx", 14),
            ],
            regs={2: 0x200, 3: 0},
            mem_words={0x200: 0xFF80FF80},
        )

    def test_wide_pre_post_and_negative_offset(self) -> None:
        self.check(
            [
                ("str_wide_pre", 3, 2, 8),
                ("ldr_wide_post", 4, 2, -8),
                ("strb_wide_post", 0, 2, 4),
                ("ldrb_wide_off8", 5, 2, -4),
                ("bx", 14),
            ],
            regs={2: 0x100, 3: 0xCAFEBABE, 0: 0xDEADBEEF},
        )

    def test_wide_register_forms_with_shift(self) -> None:
        self.check(
            [
                ("str_wide_reg", 0, 2, 3, 2),
                ("ldr_wide_reg", 1, 2, 3, 2),
                ("ldrb_wide_reg", 4, 2, 3, 2),
                ("ldrh_wide_reg", 5, 2, 3, 2),
                ("bx", 14),
            ],
            regs={2: 0x200, 3: 2, 0: 0x12345678},
        )

    def test_wide_branches(self) -> None:
        self.check(
            [
                ("movs", 0, 0),
                ("b_w", "eq", "skip"),
                ("adds_imm8", 0, 10),
                ("bx", 14),
                ("label", "skip"),
                ("adds_imm8", 0, 2),
                ("b_uncond_w", "done"),
                ("adds_imm8", 0, 4),
                ("label", "done"),
                ("bx", 14),
            ]
        )

    def test_bl_sets_lr_and_branches(self) -> None:
        self.check(
            [
                ("movs", 0, 0),
                ("bl", "sub"),
                ("movs", 1, 0x99),
                ("bx", 14),
                ("label", "sub"),
                ("adds_imm8", 0, 1),
                ("bx", 14),
            ]
        )

    def test_blx_reg_leaves_lifted_unit(self) -> None:
        self.check(
            [("movs", 0, 1), ("blx_reg", 3)],
            regs={3: 0x201},
        )

    def test_wide_push_pop_high_registers(self) -> None:
        self.check(
            [
                ("push_w", [4, 8, 14]),
                ("add_hi", 8, 1),
                ("pop_w", [4, 8, 15]),
            ],
            regs={4: 0x11111111, 8: 0x22222222, 1: 1, 13: 0x800, 14: 0x101},
        )

    def test_modified_immediate_arithmetic(self) -> None:
        self.check(
            [
                ("sub_w_imm", 13, 13, 0x20C),
                ("add_w_imm", 1, 13, 0x1A8),
                ("mov_w_imm", 2, 0x80000000),
                ("mvn_w_imm", 3, 0xFF),
                ("add_w_imm", 4, 2, 0xFF00FF00),
                ("sub_w_imm", 5, 1, 0x20C),
                ("bx", 14),
            ],
            regs={13: 0x1000},
            flags=(1, 0, 1, 1),
        )
        self.check(
            [("addw", 1, 2, 0xFFF), ("subw", 3, 1, 0x123), ("bx", 14)],
            regs={2: 0x1000},
            flags=(1, 1, 0, 1),
        )

    def test_addw_subw_pc_relative(self) -> None:
        self.check(
            [
                ("nop",),
                ("addw", 0, 15, 0x123),
                ("subw", 2, 15, 0x45),
                ("bx", 14),
            ],
            regs={15: 0xDEADBEEF},
        )

    def test_modified_immediate_logical_and_flags(self) -> None:
        self.check(
            [
                ("ands_w", 1, 2, 0x80000000),
                ("orr_w", 3, 4, 0xFF),
                ("bic_w", 5, 6, 0xFF),
                ("orn_w", 7, 8, 0xFF),
                ("eor_w", 9, 10, 0xFF),
                ("bx", 14),
            ],
            regs={2: 0xFFFFFFFF, 4: 0x100, 6: 0xFF00, 8: 0x0, 10: 0xAA},
            flags=(0, 0, 1, 1),
        )
        # AND with a non-rotated small immediate preserves C and V.
        self.check(
            [("ands_w", 1, 2, 0xFF), ("bx", 14)],
            regs={2: 0x1234},
            flags=(0, 0, 1, 1),
        )
        # AND with a rotated immediate updates C from the expanded value.
        self.check(
            [("ands_w", 1, 2, 0x40000000), ("bx", 14)],
            regs={2: 0xFFFFFFFF},
            flags=(0, 0, 1, 0),
        )

    def test_modified_immediate_compare_test_and_s_ops(self) -> None:
        self.check(
            [
                ("cmp_w_imm", 1, 0x100),
                ("cmn_w_imm", 1, 0x100),
                ("tst_w_imm", 1, 0x80000000),
                ("teq_w_imm", 1, 0x80000000),
                ("bx", 14),
            ],
            regs={1: 0xFFFFFF00},
            flags=(0, 1, 1, 0),
        )
        self.check(
            [
                ("mov_w_imm", 1, 0xFFFFFFFF),
                ("adcs_w_imm", 2, 1, 0),
                ("sbcs_w_imm", 3, 1, 0),
                ("rsbs_w_imm", 4, 5, 5),
                ("bx", 14),
            ],
            regs={5: 3},
            flags=(0, 0, 1, 0),
        )

    def test_it_blocks_conditional_execution(self) -> None:
        prog = [
            ("it", "t", "eq"),
            ("add_w_reg", 1, 2, 3),
            ("str_wide", 1, 4, 0),
            ("it", "e", "ne"),
            ("add_w_reg", 5, 6, 7),
            ("mov_w_reg", 8, 9),
            ("bx", 14),
        ]
        regs = {2: 7, 3: 5, 4: 0x200, 6: 9, 7: 11, 9: 33}
        self.check(prog, regs=regs, flags=(0, 1, 0, 0))  # Z=1: EQ true, NE false
        self.check(prog, regs=regs, flags=(0, 0, 0, 0))  # Z=0: EQ false, NE true

    def test_it_non_last_flag_suppression(self) -> None:
        # The same Thumb-1 shape as the real 0xbf04dc sequence: the
        # flag-setting movs is not last in the IT block, so the condition
        # flags seen by the final IT instruction must not change.
        prog = [
            ("it", "t", "eq"),
            ("movs", 0, 1),
            ("adds_imm8", 1, 5),
            ("bx", 14),
        ]
        expected = interpreter_state(prog, regs={0: 0, 1: 0}, flags=(0, 1, 0, 0))
        got = compiled_state(prog, regs={0: 0, 1: 0}, flags=(0, 1, 0, 0))
        self.assertEqual(got, expected)
        # EQ was true on entry, so the last instruction must still execute
        # even though movs would have cleared Z if it updated flags.
        self.assertEqual(expected[0][1], 5)
        self.assertEqual(expected[1][1], 1)  # final 16-bit adds in IT preserves Z

        # A 16-bit flag-setting instruction does not update flags even when
        # it is last in a one-instruction IT block (ARMv7 rule: 16-bit ALU
        # ops never set flags inside IT, except CMP/CMN/TST).
        one = [("it", "", "eq"), ("movs", 0, 1), ("bx", 14)]
        self.assertEqual(
            interpreter_state(one, regs={0: 0}, flags=(0, 1, 0, 0)),
            compiled_state(one, regs={0: 0}, flags=(0, 1, 0, 0)),
        )
        self.assertEqual(
            interpreter_state(one, regs={0: 0}, flags=(0, 1, 0, 0))[1],
            (0, 1, 0, 0),
        )
        # A 32-bit instruction with S=1 does update flags inside IT.
        wide = [
            ("it", "t", "eq"),
            ("adds_w_imm", 0, 1, 1),
            ("mov_w_imm", 2, 9),
            ("bx", 14),
        ]
        self.assertEqual(
            interpreter_state(wide, regs={0: 0}, flags=(0, 1, 0, 0)),
            compiled_state(wide, regs={0: 0}, flags=(0, 1, 0, 0)),
        )
        self.assertEqual(
            interpreter_state(wide, regs={0: 0}, flags=(0, 1, 0, 0))[1],
            (0, 0, 0, 0),
        )

    def test_dp_reg_shifted_operands_and_flags(self) -> None:
        self.check(
            [
                ("mov_w_reg", 0, 1, "lsr", 0),
                ("movs_w_reg", 2, 3, "asr", 0),
                ("mov_w_reg", 4, 5, "ror", 0),
                ("mov_w_reg", 6, 7, "lsl", 0),
                ("and_w_reg", 8, 9, 10, "lsl", 4),
                ("ands_w_reg", 11, 12, 13, "lsr", 3),
                ("orr_w_reg", 14, 0, 1, "ror", 5),
                ("bx", 14),
            ],
            regs={
                1: 0x80000001, 3: 0x80000000, 5: 0x00000001,
                7: 0x12345678, 9: 0xFFFFFFFF, 10: 3, 12: 0xFFFFFFFF,
                13: 0xF0,
            },
            flags=(1, 0, 0, 1),
        )
        self.check(
            [
                ("add_w_reg", 1, 2, 3),
                ("adds_w_reg", 4, 5, 6, "lsl", 2),
                ("sub_w_reg", 7, 8, 9),
                ("subs_w_reg", 10, 11, 12, "lsr", 4),
                ("rsb_w_reg", 13, 14, 0),
                ("adc_w_reg", 1, 2, 3),
                ("sbcs_w_reg", 4, 5, 6),
                ("bx", 14),
            ],
            regs={
                2: 0xFFFFFFFF, 3: 1, 5: 0x7FFFFFFF, 6: 0x40000000,
                8: 10, 9: 20, 11: 0, 12: 0xF0000000, 14: 5, 0: 7,
            },
            flags=(1, 1, 1, 0),
        )
        self.check(
            [
                ("mvn_w_reg", 1, 2, "lsl", 1),
                ("movs_w_reg", 3, 4, "lsl", 0),
                ("bx", 14),
            ],
            regs={2: 0x0F0F0F0F, 4: 0x80000000},
            flags=(0, 0, 1, 0),
        )

    def test_wide_literal_load(self) -> None:
        self.check(
            [("ldr_wide", 1, 15, 0x13C), ("bx", 14)],
            mem_words={0x140: 0xDEADBEEF},
        )

    def test_blx_imm_sets_lr_and_branches(self) -> None:
        self.check(
            [
                ("blx_imm", "sub"),
                ("nop",),
                ("nop",),
                ("label", "sub"),
                ("adds_imm8", 0, 5),
                ("bx", 12),
            ],
            regs={12: 0},
        )

    def test_real_main_prefix_decodes_further(self) -> None:
        # Synthetic encoding of the real main prologue shape (push.w, sub.w sp,
        # movw/movt, ldr.w, str, etc.) to exercise a longer mixed Thumb-1/2 unit.
        self.check(
            [
                ("push", [4, 5, 6, 7, 14]),
                ("add_rd_sp", 7, 3),
                ("push_w", [8, 10, 14]),
                ("sub_w_imm", 13, 13, 0x20C),
                ("mov_hi", 5, 0),
                ("movw", 0, 0x3250),
                ("movt", 0, 0x26),
                ("mov_hi", 10, 1),
                ("movs", 4, 0),
                ("str_sp", 0, 0x82),
                ("ldr_sp", 4, 0x82),
                ("add_w_imm", 13, 13, 0x20C),
                ("pop_w", [8, 10, 15]),
            ],
            regs={0: 0, 1: 0, 13: 0x1000, 3: 3, 14: 0x201},
        )


@unittest.skipUnless(CLANG is not None, "clang not available")
class ExternalBranchEmissionTests(unittest.TestCase):
    """Cross-function/shard branches return to the host dispatch loop."""

    def compile_and_run(self, instrs, regs, flags=(0, 0, 0, 0)):
        csrc = emit_c.emit_c_program(instrs, regs, flags, {})
        with tempfile.TemporaryDirectory() as td:
            cpath = Path(td) / "lifted.c"
            epath = Path(td) / "lifted"
            cpath.write_text(csrc)
            subprocess.run([CLANG, "-O2", "-w", str(cpath), "-o", str(epath), "-lm"], check=True)
            out = subprocess.run([str(epath)], check=True, capture_output=True, text=True).stdout
        lines = out.strip().splitlines()
        return tuple(int(x, 16) for x in lines[0].split())

    def test_external_bl_sets_lr_and_returns_with_pc(self) -> None:
        prog = [
            ("movs", 0, 7),
            ("bl", "ext"),
            ("bx", 14),
            ("label", "ext"),
            ("adds_imm8", 0, 1),
            ("bx", 14),
        ]
        instrs = thumb.decode(thumb.encode(prog))[:3]
        self.assertEqual(instrs[1]["op"], "bl")
        body = emit_c.emit_fn(instrs)
        self.assertNotIn("outside lifted function", body)
        regs = self.compile_and_run(instrs, {13: 0x1000, 14: 0x101})
        addr = instrs[1]["addr"]
        target = instrs[1]["target"]
        self.assertEqual(regs[0], 7)
        self.assertEqual(regs[14], (addr + 4) | 1)
        self.assertEqual(regs[15], target & 0xFFFFFFFF)

    def test_external_conditional_branch_only_returns_when_taken(self) -> None:
        prog = [
            ("mov_w_imm", 0, 0),
            ("b_w", "eq", "ext"),
            ("adds_imm8", 0, 9),
            ("bx", 14),
            ("label", "ext"),
            ("adds_imm8", 0, 1),
            ("bx", 14),
        ]
        instrs = thumb.decode(thumb.encode(prog))[:4]
        target = next(i["target"] for i in instrs if i["op"] == "b")
        # Z=1 (flags n,z,c,v = 0,1,0,0): branch taken -> PC set to target.
        regs = self.compile_and_run(instrs, {13: 0x1000}, flags=(0, 1, 0, 0))
        self.assertEqual(regs[15], target & 0xFFFFFFFF)
        self.assertEqual(regs[0], 0)
        # Z=0: falls through to adds + bx lr (r14=0 -> PC=0).
        regs = self.compile_and_run(instrs, {13: 0x1000}, flags=(0, 0, 0, 0))
        self.assertEqual(regs[15], 0)
        self.assertEqual(regs[0], 9)

    def test_conditional_branch_at_unit_end_falls_through_to_next_seq(self) -> None:
        prog = [
            ("mov_w_imm", 0, 0),
            ("b_w", "eq", "ext"),
            ("adds_imm8", 0, 9),
            ("bx", 14),
            ("label", "ext"),
            ("adds_imm8", 0, 1),
            ("bx", 14),
        ]
        instrs = thumb.decode(thumb.encode(prog))[:2]
        br = instrs[1]
        self.assertEqual(br["op"], "b")
        next_pc = (br["addr"] + br["size"]) & 0xFFFFFFFF
        # Not taken: inside a split routine the next sequential chunk runs,
        # not the link register (which may hold a data pointer).
        regs = self.compile_and_run(instrs, {13: 0x1000, 14: 0x501}, flags=(0, 0, 0, 0))
        self.assertEqual(regs[15], next_pc)
        self.assertEqual(regs[14], 0x501)
        # Taken: external branch target.
        regs = self.compile_and_run(instrs, {13: 0x1000, 14: 0x501}, flags=(0, 1, 0, 0))
        self.assertEqual(regs[15], br["target"] & 0xFFFFFFFF)
        self.assertEqual(regs[14], 0x501)

    def test_mid_function_resume_and_fallthrough_next_seq(self) -> None:
        prog = [
            ("movs", 0, 1),
            ("adds_imm8", 0, 2),
            ("adds_imm8", 0, 4),
            ("adds_imm8", 0, 8),
        ]
        instrs = thumb.decode(thumb.encode(prog))
        end_pc = instrs[-1]["addr"] + instrs[-1]["size"]
        # Enter at the third instruction with r15 already inside the function.
        regs = self.compile_and_run(
            instrs, {0: 1, 13: 0x1000, 14: 0x501, 15: instrs[2]["addr"]}
        )
        self.assertEqual(regs[0], 13)
        self.assertEqual(regs[15], end_pc)
        self.assertEqual(regs[14], 0x501)
        # Normal entry executes the whole range and falls through to the next
        # sequential PC (matching the interpreter and split ARM chunks).
        regs = self.compile_and_run(
            instrs, {0: 1, 13: 0x1000, 14: 0x501}
        )
        self.assertEqual(regs[0], 15)
        self.assertEqual(regs[15], end_pc)


if __name__ == "__main__":
    unittest.main()
