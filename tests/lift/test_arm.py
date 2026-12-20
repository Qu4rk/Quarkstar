"""ARM-mode (A32) core integer, VFP and NEON lifter tests.

Encodings were verified with Apple clang/llvm-objdump
(`--target=armv7-apple-ios`, `.arm`) for the scalar, VFP and NEON forms below.
A32 VFP data-processing and NEON encodings share their lower 24 bits with the
Thumb-2 encodings; the ARM decoder maps the top byte and reuses the Thumb
decoder. Differential tests compare the reference interpreter against compiled
lifted C on synthetic programs; all fixtures are original synthetic code.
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

from lifter import arm, emit_c, interpret  # noqa: E402

ARENA = 65536
CLANG = shutil.which("clang")

# A32 NEON/VFP data-processing words and the decoded fields they must produce
# (clang-verified encodings; lower 24 bits match Thumb-2).
ARM_NEON_ENCODINGS = [
    (0xF2810E52, {"op": "neon_imm", "vd": 0, "cmode": 14, "imm8": 18, "q": 1}),
    (0xF2832E54, {"op": "neon_imm", "vd": 2, "cmode": 14, "imm8": 52, "q": 1}),
    (0xF2000842, {"op": "neon_add_i", "vd": 0, "vn": 0, "vm": 2,
                   "bits": 8, "q": 1}),
    (0xF2204842, {"op": "neon_add_i", "vd": 4, "vn": 0, "vm": 2,
                   "bits": 32, "q": 1}),
    (0xF420178F, {"op": "vld1_multi", "elem_size": 32, "vd": 1, "count": 1,
                   "rn": 0, "rm": 15}),
    (0xEE002B70, {"op": "vmov_d16_lane_r", "vd": 0, "index": 1, "rt": 2}),
]

# Real ARM-cluster words (clang-confirmed forms).
ARM_CLUSTER_NEON_WORDS = [
    (0xED2D0B20, {"op": "vstm", "mode": "db", "vd": 0, "rn": 13, "elem": 8,
                   "count": 16, "wback": True}),
    (0xF3C0AA50, {"op": "neon_imm", "vd": 26, "cmode": 10, "imm8": 128, "q": 1}),
    (0xEE0B2B30, {"op": "vmov_d16_lane_r", "vd": 11, "index": 0, "rt": 2}),
    (0xEE0B3B70, {"op": "vmov_d16_lane_r", "vd": 11, "index": 1, "rt": 3}),
    (0xF21BB82A, {"op": "neon_add_i", "vd": 11, "vn": 11, "vm": 26,
                   "bits": 16, "q": 0}),
    (0xF464C24F, {"op": "vld1_multi", "elem_size": 16, "vd": 28, "count": 4,
                   "rn": 4, "rm": 15}),
    (0xF444C27F, {"op": "vst1_multi", "elem_size": 16, "vd": 28, "count": 4,
                   "rn": 4, "rm": 15, "align": 3}),
]

# (item, expected little-endian ARM word) verified against clang.
ENCODINGS = [
    (("push", [4, 5, 6, 7, 8, 9]), 0xE92D03F0),
    (("push", [10, 11, 12, 14]), 0xE92D5C00),
    (("pop", [4, 5, 6, 7, 8, 9]), 0xE8BD03F0),
    (("bx", 14), 0xE12FFF1E),
    (("mov_reg", 14, 0), 0xE1A0E000),
    (("mov_imm", 9, 39), 0xE3A09027),
    (("ldr_imm", 8, 14, 0x244), 0xE59E8244),
    (("add_imm", 7, 14, 592), 0xE28E7E25),
    (("add_imm", 6, 6, 39), 0xE2866027),
    (("cmp_reg", 0, 1), 0xE1500001),
    (("ubfx", 2, 0, 0, 4), 0xE7E32050),
    (("str_pre", 11, 13, -4), 0xE52DB004),
    (("str_pre", 0, 13, -4), 0xE52D0004),
    (("str_post", 6, 0, 4), 0xE4806004),
    (("ldr_post", 6, 0, 4), 0xE4906004),
    (("ldr_reg", 4, 14, 6, "lsl", 2), 0xE79E4106),
    (("subs_imm", 14, 14, 2), 0xE25EE002),
    (("lsr_imm", 0, 4, 14), 0xE1A00724),
    (("lsl_imm", 14, 14, 3), 0xE1A0E18E),
    (("ands_imm", 4, 0, 31), 0xE210401F),
    (("rsb_imm", 4, 4, 28), 0xE264401C),
    # Parallel add/subtract + SEL (clang-verified).
    (("arm_parallel", 1, 2, 3, "s", "add8"), 0xE6121F93),
    (("arm_parallel", 1, 2, 3, "q", "add8"), 0xE6221F93),
    (("arm_parallel", 1, 2, 3, "sh", "add8"), 0xE6321F93),
    (("arm_parallel", 1, 2, 3, "u", "add8"), 0xE6521F93),
    (("arm_parallel", 1, 2, 3, "uq", "add8"), 0xE6621F93),
    (("arm_parallel", 1, 2, 3, "u", "sub8"), 0xE6521FF3),
    (("arm_parallel", 1, 2, 3, "q", "sub8"), 0xE6221FF3),
    (("arm_parallel", 1, 2, 3, "uq", "sub8"), 0xE6621FF3),
    (("arm_parallel", 1, 2, 3, "s", "add16"), 0xE6121F13),
    (("arm_parallel", 1, 2, 3, "u", "add16"), 0xE6521F13),
    (("arm_parallel", 1, 2, 3, "uq", "add16"), 0xE6621F13),
    (("arm_parallel", 1, 2, 3, "s", "sub16"), 0xE6121F73),
    (("arm_parallel", 1, 2, 3, "u", "sub16"), 0xE6521F73),
    (("arm_parallel", 1, 2, 3, "sh", "sub16"), 0xE6321F73),
    (("arm_parallel", 1, 2, 3, "uh", "sub16"), 0xE6721F73),
    (("arm_parallel", 1, 2, 3, "uq", "asx"), 0xE6621F33),
    (("arm_parallel", 1, 2, 3, "sh", "sax"), 0xE6321F53),
    (("arm_sel", 1, 2, 3), 0xE6821FB3),
    # VFP load/store multiple (VPUSH/VPOP/VLDMIA/VSTMDB), clang-verified.
    (("vpush", 0, 64, 16), 0xED2D0B20),
    (("vpush", 16, 64, 16), 0xED6D0B20),
    (("vpop", 0, 64, 16), 0xECBD0B20),
    (("vpop", 16, 64, 16), 0xECFD0B20),
    (("vpush", 8, 64, 8), 0xED2D8B10),
    (("vpop", 8, 64, 8), 0xECBD8B10),
    (("vpush", 0, 64, 4), 0xED2D0B08),
    (("vpush", 16, 32, 16), 0xED2D8A10),
    (("vpush", 1, 32, 4), 0xED6D0A04),
    (("vpop", 0, 32, 4), 0xECBD0A04),
    (("vpush", 1, 64, 1), 0xED2D1B02),
    (("vpop", 31, 64, 1), 0xECFDFB02),
    (("vpush", 31, 32, 1), 0xED6DFA01),
    (("vldmia", 0, 8, 64, 8), 0xECB08B10),
    (("vstmdb", 1, 0, 64, 4), 0xED210B08),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def interpreter_state(instrs, regs=None, flags=(0, 0, 0, 0), mem_words=None, vfp=None):
    cpu = interpret.QsCpu()
    if vfp is not None:
        cpu.vfp = bytearray(vfp)
    for k, v in (regs or {}).items():
        cpu.r[k] = v & 0xFFFFFFFF
    cpu.n, cpu.z, cpu.c, cpu.v = flags
    memory = bytearray(ARENA)
    for addr, val in (mem_words or {}).items():
        memory[addr : addr + 4] = (val & 0xFFFFFFFF).to_bytes(4, "little")
    interpret.run(cpu, memory, instrs)
    return (tuple(cpu.r), (cpu.n, cpu.z, cpu.c, cpu.v), fnv32(bytes(memory)),
            bytes(cpu.vfp))


def compiled_state(instrs, regs=None, flags=(0, 0, 0, 0), mem_words=None, vfp=None):
    csrc = emit_c.emit_c_program(
        instrs, regs or {}, flags, mem_words or {}, ARENA, vfp or bytes(256)
    )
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
    vfp_words = [int(x, 16) for x in lines[3].split()]
    vfp_out = b"".join(w.to_bytes(4, "little") for w in vfp_words)
    return (regs_out, (n, z, c, v), cksum, vfp_out)


def decode_program(program):
    return arm.decode(arm.encode(program))


def encode_with_cond(program, conds):
    """Encode a label-free program, overriding condition bits by instruction index."""
    data = bytearray(arm.encode(program))
    for idx, cond in conds.items():
        word = struct.unpack_from("<I", data, idx * 4)[0]
        word = (word & 0x0FFFFFFF) | (arm.COND[cond] << 28)
        struct.pack_into("<I", data, idx * 4, word)
    return bytes(data)


class ArmEncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, expected in ENCODINGS:
            data = arm.encode([item])
            got = struct.unpack("<I", data)[0]
            self.assertEqual(got, expected, f"{item}")

    def test_branch_encodings_match_clang(self) -> None:
        # Mirrors the clang fixture: six instructions with target at 0x18.
        prog = [
            ("b_uncond", "target"),
            ("b", "eq", "target"),
            ("b", "hs", "target"),
            ("b", "lo", "target"),
            ("b", "ne", "target"),
            ("add_imm", 0, 0, 1),
            ("label", "target"),
            ("bx", 14),
        ]
        data = arm.encode(prog)
        words = list(struct.unpack(f"<{len(data) // 4}I", data))
        self.assertEqual(
            words,
            [
                0xEA000004, 0x0A000003, 0x2A000002,
                0x3A000001, 0x1A000000, 0xE2800001, 0xE12FFF1E,
            ],
        )
        decoded = arm.decode(data)
        self.assertEqual((decoded[0]["op"], decoded[0]["cond"], decoded[0]["target"]),
                         ("b", 14, 0x18))
        self.assertEqual((decoded[1]["op"], decoded[1]["cond"], decoded[1]["target"]),
                         ("b", 0, 0x18))
        self.assertEqual((decoded[2]["op"], decoded[2]["cond"], decoded[2]["target"]),
                         ("b", 2, 0x18))
        # Backward self-loop: offset -8 -> imm24 -2.
        loop = arm.encode([("label", "loop"), ("b_uncond", "loop")])
        self.assertEqual(struct.unpack("<I", loop)[0], 0xEAFFFFFE)
        self.assertEqual(arm.decode(loop)[0]["target"], 0)

    def test_decode_fields(self) -> None:
        def decode_one(item):
            (instr,) = arm.decode(arm.encode([item]))
            return instr

        d = decode_one(("push", [4, 5, 14]))
        self.assertEqual((d["op"], d["regs"], d["cc"], d["size"]),
                         ("push", [4, 5, 14], 14, 4))
        d = decode_one(("pop", [4, 5, 14]))
        self.assertEqual((d["op"], d["regs"], d["cc"]), ("pop", [4, 5, 14], 14))
        d = decode_one(("bx", 14))
        self.assertEqual((d["op"], d["rm"], d["cc"]), ("bx", 14, 14))

        d = decode_one(("mov_reg", 14, 0))
        self.assertEqual((d["op"], d["mdop"], d["rd"], d["rn"], d["rm"],
                          d["shift_type"], d["shift_amount"], d["s"]),
                         ("dp_reg", 2, 14, 15, 0, 0, 0, False))
        d = decode_one(("lsr_imm", 0, 4, 14))
        self.assertEqual((d["op"], d["mdop"], d["rd"], d["rn"], d["rm"],
                          d["shift_type"], d["shift_amount"]),
                         ("dp_reg", 2, 0, 15, 4, 1, 14))
        d = decode_one(("ands_imm", 4, 0, 0xFF000000))
        self.assertEqual((d["op"], d["mdop"], d["s"], d["rd"], d["rn"],
                          d["imm32"], d["carry"]),
                         ("dp_imm", 0, True, 4, 0, 0xFF000000, 1))
        d = decode_one(("ands_imm", 4, 0, 31))
        self.assertEqual((d["op"], d["mdop"], d["s"], d["imm32"], d["carry"]),
                         ("dp_imm", 0, True, 31, None))
        d = decode_one(("cmp_imm", 0, 5))
        self.assertEqual((d["op"], d["mdop"], d["s"], d["rd"], d["rn"], d["imm32"]),
                         ("dp_imm", 13, True, 15, 0, 5))

        d = decode_one(("ldr_imm", 8, 14, 0x244))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["imm"], d["rm"],
                          d["post"], d["wb"], d["negate"], d["cc"]),
                         ("arm_ldr", 8, 14, 0x244, None, False, False, False, 14))
        d = decode_one(("str_pre", 11, 13, -4))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["imm"], d["post"], d["wb"]),
                         ("arm_str", 11, 13, -4, False, True))
        d = decode_one(("ldr_post", 6, 0, 4))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["imm"], d["post"], d["wb"]),
                         ("arm_ldr", 6, 0, 4, True, True))
        d = decode_one(("ldr_reg", 4, 14, 6, "lsl", 2))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["rm"], d["shift_type"],
                          d["shift_amount"], d["negate"]),
                         ("arm_ldr", 4, 14, 6, 0, 2, False))
        d = decode_one(("ubfx", 2, 0, 0, 4))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["lsb"], d["width"], d["cc"]),
                         ("ubfx", 2, 0, 0, 4, 14))

        d = decode_one(("arm_parallel", 1, 2, 3, "uq", "add16"))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["rm"], d["kind"],
                          d["shape"], d["cc"]),
                         ("arm_parallel", 1, 2, 3, "uq", "add16", 14))
        d = decode_one(("arm_sel", 1, 2, 3))
        self.assertEqual((d["op"], d["rd"], d["rn"], d["rm"], d["cc"]),
                         ("arm_sel", 1, 2, 3, 14))

        d = decode_one(("vpush", 0, 64, 16))
        self.assertEqual((d["op"], d["mode"], d["vd"], d["rn"], d["elem"],
                          d["count"], d["wback"], d["cc"]),
                         ("vstm", "db", 0, 13, 8, 16, True, 14))
        d = decode_one(("vpop", 16, 64, 16))
        self.assertEqual((d["op"], d["mode"], d["vd"], d["rn"], d["elem"],
                          d["count"], d["wback"]),
                         ("vldm", "ia", 16, 13, 8, 16, True))
        d = decode_one(("vpush", 1, 32, 4))
        self.assertEqual((d["op"], d["mode"], d["vd"], d["elem"], d["count"]),
                         ("vstm", "db", 1, 4, 4))
        d = decode_one(("vldmia", 0, 8, 64, 8))
        self.assertEqual((d["op"], d["mode"], d["vd"], d["rn"], d["wback"]),
                         ("vldm", "ia", 8, 0, True))
        d = decode_one(("vldmia", 0, 8, 64, 8, False))
        self.assertEqual((d["op"], d["mode"], d["wback"]), ("vldm", "ia", False))

    def test_real_cluster_vfp_pushes_decode(self) -> None:
        # Real ARM-cluster bytes at 0x555d08 / 0xb51008 (clang-confirmed forms).
        data = struct.pack("<II", 0xED2D0B20, 0xED6D0B20)
        instrs = arm.decode(data, base_addr=0x555D08)
        self.assertEqual(
            [(i["op"], i["mode"], i["vd"], i["count"], i["rn"], i["addr"])
             for i in instrs],
            [("vstm", "db", 0, 16, 13, 0x555D08),
             ("vstm", "db", 16, 16, 13, 0x555D0C)],
        )

    def test_arm_neon_encodings_decode(self) -> None:
        for word, expected in ARM_NEON_ENCODINGS:
            (d,) = arm.decode(struct.pack("<I", word), base_addr=0x1000)
            for key, val in expected.items():
                self.assertEqual(d[key], val, f"{word:#010x} field {key}")
            self.assertEqual((d["cc"], d["size"], d["addr"]), (14, 4, 0x1000))

    def test_real_cluster_vfp_and_neon_words_decode(self) -> None:
        for word, expected in ARM_CLUSTER_NEON_WORDS:
            (d,) = arm.decode(struct.pack("<I", word), base_addr=0x1000)
            for key, val in expected.items():
                self.assertEqual(d[key], val, f"{word:#010x} field {key}")
            self.assertEqual((d["cc"], d["size"], d["addr"]), (14, 4, 0x1000))

    def test_arm_vfp_data_processing_decode_and_condition(self) -> None:
        # vaddne.f64 d0, d1, d2 (clang-verified): lower 24 bits match Thumb EE31 0B02.
        (d,) = arm.decode(struct.pack("<I", 0x1E310B02), base_addr=0x2000)
        self.assertEqual(
            (d["op"], d["vd"], d["vn"], d["vm"], d["cc"], d["size"]),
            ("vadd_f64", 0, 1, 2, 1, 4),
        )
        (d,) = arm.decode(struct.pack("<I", 0xEE310B02), base_addr=0x2000)
        self.assertEqual((d["op"], d["cc"]), ("vadd_f64", 14))

    def test_condition_field_decode(self) -> None:
        data = encode_with_cond(
            [("add_imm", 0, 0, 1), ("bx", 14)], {0: "eq", 1: "ne"}
        )
        instrs = arm.decode(data)
        self.assertEqual((instrs[0]["op"], instrs[0]["cc"]), ("dp_imm", 0))
        self.assertEqual((instrs[1]["op"], instrs[1]["cc"]), ("bx", 1))

    def test_invalid_and_unsupported_encodings(self) -> None:
        with self.assertRaises(ValueError):
            arm.encode([("add_imm", 0, 0, 0x12345678)])
        with self.assertRaises(ValueError):
            arm.encode([("unknown_op", 0)])
        # Other VFP coprocessor and ARM media forms remain unsupported (clang encodings).
        for word in (0xED900B00, 0xEC410B10):  # vldr, vmov d,r,r
            with self.assertRaises(ValueError) as ctx:
                arm.decode(struct.pack("<I", word), base_addr=0x1000)
            self.assertIn("unsupported", str(ctx.exception))
            self.assertIn("0x00001000", str(ctx.exception))
        # Malformed VFP register lists are rejected.
        for word in (
            0xED2D0B11,  # odd double-precision word count
            0xED2D0A00,  # zero single-precision registers
            0xED2D0B00,  # zero double-precision registers
            0xECFDFB04,  # d31 + 2 doubles overflows d31
        ):
            with self.assertRaises(ValueError):
                arm.decode(struct.pack("<I", word))
        with self.assertRaises(ValueError):
            arm.encode([("vpush", 31, 64, 2)])
        with self.assertRaises(ValueError):
            arm.encode([("vpush", 0, 16, 1)])
        with self.assertRaises(ValueError):
            arm.decode(b"\x00\x00\x00")


class ArmSemanticsTests(unittest.TestCase):
    def test_arithmetic_flags_and_shifts(self) -> None:
        instrs = decode_program([
            ("mov_imm", 0, 45),
            ("add_imm", 1, 0, 16),
            ("subs_imm", 2, 0, 1),
            ("rsb_imm", 3, 0, 5),
            ("ands_imm", 4, 0, 15),
            ("lsl_imm", 5, 0, 2),
            ("lsr_imm", 6, 0, 2),
            ("ubfx", 7, 0, 1, 4),
            ("bx", 14),
        ])
        cpu = interpret.QsCpu()
        memory = bytearray(ARENA)
        interpret.run(cpu, memory, instrs)
        self.assertEqual(cpu.r[0:8], [45, 61, 44, 0xFFFFFFD8, 13, 180, 11, 6])
        # subs 45-1 clears borrow (C=1), V=0; later logical/test ops with an
        # unrotated immediate leave C unchanged.
        self.assertEqual((cpu.n, cpu.z, cpu.c, cpu.v), (0, 0, 1, 0))

    def test_parallel_add_sub_and_sel(self) -> None:
        instrs = decode_program([
            ("arm_parallel", 1, 2, 3, "s", "add8"),
            ("arm_sel", 4, 1, 5),
            ("bx", 14),
        ])
        cpu = interpret.QsCpu()
        cpu.r[2] = 0x7F802010
        cpu.r[3] = 0x0101E005
        cpu.r[5] = 0xAABBCCDD
        memory = bytearray(ARENA)
        interpret.run(cpu, memory, instrs)
        # Signed full-precision add>=0 per 8-bit lane gives GE=0b1011.
        self.assertEqual(cpu.r[1], 0x80810015)
        self.assertEqual(cpu.ge, 0xB)
        self.assertEqual(cpu.r[4], 0x80BB0015)
        self.assertEqual(cpu.q, 0)

        instrs = decode_program([
            ("arm_parallel", 1, 2, 3, "q", "add8"),
            ("arm_parallel", 4, 2, 3, "uq", "sub8"),
            ("arm_parallel", 6, 2, 3, "u", "add8"),
            ("bx", 14),
        ])
        cpu = interpret.QsCpu()
        cpu.ge = 0xA
        cpu.r[2] = 0x7F802010
        cpu.r[3] = 0x0101E005
        interpret.run(cpu, memory, instrs)
        self.assertEqual(cpu.r[1], 0x7F810015)
        self.assertEqual(cpu.q, 1)
        self.assertEqual(cpu.r[4], 0x7E7F000B)
        # Unsigned plain add sets GE fresh from carries; saturating ops leave GE alone.
        self.assertEqual(cpu.r[6], 0x80810015)
        self.assertEqual(cpu.ge, 0x2)

    def test_pc_relative_load_uses_addr_plus_8(self) -> None:
        instrs = decode_program([
            ("ldr_imm", 0, 15, 4),
            ("bx", 14),
        ])
        cpu = interpret.QsCpu()
        memory = bytearray(ARENA)
        memory[12:16] = (0xAABBCCDD).to_bytes(4, "little")
        interpret.run(cpu, memory, instrs)
        self.assertEqual(cpu.r[0], 0xAABBCCDD)


@unittest.skipUnless(CLANG is not None, "clang not available")
class ArmDifferentialTests(unittest.TestCase):
    def check(self, instrs, regs=None, flags=(0, 0, 0, 0), mem_words=None,
              expected=None, vfp=None):
        want = interpreter_state(instrs, regs, flags, mem_words, vfp)
        got = compiled_state(instrs, regs, flags, mem_words, vfp)
        self.assertEqual(got[0], want[0], "register divergence")
        self.assertEqual(got[1], want[1], "flag divergence")
        self.assertEqual(got[2], want[2], "memory divergence")
        self.assertEqual(got[3], want[3], "VFP state divergence")
        if expected is not None:
            for reg, val in expected.items():
                self.assertEqual(want[0][reg], val & 0xFFFFFFFF,
                                 f"r{reg} semantic expectation")
        return want

    def test_arithmetic_flags_and_shifts(self) -> None:
        instrs = decode_program([
            ("mov_imm", 0, 45),
            ("add_imm", 1, 0, 16),
            ("subs_imm", 2, 0, 1),
            ("rsb_imm", 3, 0, 5),
            ("ands_imm", 4, 0, 15),
            ("lsl_imm", 5, 0, 2),
            ("lsr_imm", 6, 0, 2),
            ("ubfx", 7, 0, 1, 4),
            ("bx", 14),
        ])
        want = self.check(instrs, expected={
            0: 45, 1: 61, 2: 44, 3: 0xFFFFFFD8,
            4: 13, 5: 180, 6: 11, 7: 6,
        })
        self.assertEqual(want[1], (0, 0, 1, 0))

    def test_conditional_nonbranch_guard(self) -> None:
        data = encode_with_cond([
            ("mov_imm", 0, 1),
            ("cmp_imm", 0, 1),
            ("add_imm", 0, 0, 5),  # EQ: executes
            ("add_imm", 0, 0, 9),  # NE: skipped
            ("bx", 14),
        ], {2: "eq", 3: "ne"})
        instrs = arm.decode(data)
        self.check(instrs, expected={0: 6})

    def test_conditional_nonbranch_skips_when_false(self) -> None:
        data = encode_with_cond([
            ("mov_imm", 0, 2),
            ("cmp_imm", 0, 2),
            ("add_imm", 0, 0, 5),  # NE: skipped
            ("add_imm", 1, 1, 9),  # EQ: executes
            ("bx", 14),
        ], {2: "ne", 3: "eq"})
        instrs = arm.decode(data)
        self.check(instrs, regs={1: 3}, expected={0: 2, 1: 12})

    def test_memory_addressing_modes(self) -> None:
        instrs = decode_program([
            ("str_pre", 0, 1, -4),
            ("str_imm", 2, 1, 0),
            ("ldr_imm", 3, 1, 0),
            ("ldr_post", 4, 1, 4),
            ("str_post", 5, 1, 4),
            ("ldr_reg", 6, 1, 7, "lsl", 2),
            ("bx", 14),
        ])
        self.check(
            instrs,
            regs={0: 0x1111, 1: 0x100, 2: 0x2222, 5: 0x5555, 7: 2},
            mem_words={0x10C: 0xCAFEBABE},
            expected={
                1: 0x104, 3: 0x2222, 4: 0x2222,
                5: 0x5555, 6: 0xCAFEBABE,
            },
        )

    def test_push_pop_and_branch_conditions(self) -> None:
        prog = [
            ("mov_imm", 1, 0),
            ("cmp_imm", 0, 5),
            ("b", "ne", "skip"),
            ("add_imm", 1, 1, 7),
            ("label", "skip"),
            ("b", "hs", "end"),
            ("add_imm", 1, 1, 9),
            ("label", "end"),
            ("bx", 14),
        ]
        instrs = decode_program(prog)
        # r0 == 5: cmp sets Z=1,C=1 -> bne not taken (r1=7), bhs taken.
        self.check(instrs, regs={0: 5}, expected={1: 7})
        # r0 == 0: cmp 0-5 borrows -> Z=0,C=0 -> bne taken, bhs not taken (r1=9).
        self.check(instrs, regs={0: 0}, expected={1: 9})

        stack_prog = [
            ("push", [4, 5, 14]),
            ("mov_imm", 4, 7),
            ("mov_imm", 5, 9),
            ("cmp_imm", 4, 7),
            ("b", "ne", "fail"),
            ("pop", [4, 5, 14]),
            ("bx", 14),
            ("label", "fail"),
            ("mov_imm", 0, 1),
            ("bx", 14),
        ]
        self.check(
            decode_program(stack_prog),
            regs={4: 0x44, 5: 0x55, 13: 0x200, 14: 0},
            expected={0: 0, 4: 0x44, 5: 0x55, 13: 0x200},
        )

    def test_pc_relative_load(self) -> None:
        instrs = decode_program([
            ("ldr_imm", 0, 15, 4),
            ("bx", 14),
        ])
        self.check(instrs, mem_words={12: 0xAABBCCDD}, expected={0: 0xAABBCCDD})

    def test_vfp_push_pop_store_load_roundtrip(self) -> None:
        # sp=0x200 holds two doubles; vpop loads d8/d9; vstmdb stores them at
        # 0x2f0 via r0=0x300; vldmia loads d10/d11; vpush re-stores at 0x200.
        prog = [
            ("vpop", 8, 64, 2),
            ("vstmdb", 0, 8, 64, 2),
            ("vldmia", 0, 10, 64, 2),
            ("vpush", 10, 64, 2),
            ("bx", 14),
        ]
        instrs = decode_program(prog)
        mem_words = {
            0x200: 0x11111111, 0x204: 0x22222222,
            0x208: 0x33333333, 0x20C: 0x44444444,
        }
        want = self.check(
            instrs, regs={0: 0x300, 13: 0x200}, mem_words=mem_words,
            expected={0: 0x300, 13: 0x200},
        )
        vfp = want[3]
        self.assertEqual(
            vfp[8 * 8 : 8 * 8 + 16],
            bytes.fromhex("11111111222222223333333344444444"),
        )
        self.assertEqual(vfp[8 * 8 : 8 * 8 + 16], vfp[10 * 8 : 10 * 8 + 16])

    def test_vfp_push_pop_single_precision(self) -> None:
        # vpush {s1-s4} at sp=0x400 writes s1..s4 at 0x3f0..0x400; vpop {s0-s3}
        # reads them back shifted by one register.
        prog = [
            ("vpush", 1, 32, 4),
            ("vpop", 0, 32, 4),
            ("bx", 14),
        ]
        vfp_in = bytearray(256)
        for idx in range(4):
            vfp_in[4 * (1 + idx) : 4 * (1 + idx) + 4] = (0xA0 + idx).to_bytes(4, "little")
        instrs = decode_program(prog)
        want = self.check(
            instrs, regs={13: 0x400}, vfp=bytes(vfp_in),
            expected={13: 0x400},
        )
        self.assertEqual(
            want[3][0:16],
            bytes(vfp_in[4:20]),
        )
        # Writing into the shared register times: vpop also changes s4 (the high
        # half of d2) from the top word of s1's slot? No: vpop reads 16 bytes
        # from sp which now holds the pushed s1..s4 values.
        self.assertEqual(want[3][4 * 4 : 4 * 5], bytes(vfp_in[4 * 4 : 4 * 5]))

    def test_neon_mapped_sequence(self) -> None:
        # clang-verified A32 words: vmov.i8 q0,#0x12; vmov.i8 q1,#0x34;
        # vadd.i8 q0,q0,q1; vmov.16 d0[1],r2; vmov.16 d0[2],r3;
        # vld1.32 {d1},[r0]; vst1.32 {d1},[r1]; vadd.i32 q2,q0,q1; bx lr.
        words = (
            0xF2810E52, 0xF2832E54, 0xF2000842, 0xEE002B70, 0xEE203B30,
            0xF420178F, 0xF401178F, 0xF2204842, 0xE12FFF1E,
        )
        instrs = arm.decode(struct.pack(f"<{len(words)}I", *words))
        want = self.check(
            instrs,
            regs={0: 0x100, 1: 0x200, 2: 0x11223344, 3: 0x55667788},
            mem_words={0x100: 0xAABBCCDD, 0x104: 0x11223344},
            expected={0: 0x100, 1: 0x200, 2: 0x11223344, 3: 0x55667788},
        )
        vfp = want[3]
        # d0 after vadd.i8 + lane writes; d1 after vld1.32 from 0x100; d4 after
        # vadd.i32 q2,q0,q1.
        self.assertEqual(vfp[0:8], bytes.fromhex("4646443388774646"))
        self.assertEqual(vfp[8:16], bytes.fromhex("ddccbbaa44332211"))
        self.assertEqual(vfp[32:40], bytes.fromhex("7a7a7867bcab7a7a"))

    def test_conditional_vfp_data_processing_guard(self) -> None:
        # vaddne.f64 d0, d1, d2; bx lr (clang-verified words).
        instrs = arm.decode(struct.pack("<II", 0x1E310B02, 0xE12FFF1E))
        vfp_in = bytearray(256)
        vfp_in[8:16] = struct.pack("<d", 1.5)
        vfp_in[16:24] = struct.pack("<d", 2.25)
        # Z=1 -> NE false: skipped, d0 stays zero.
        skipped = self.check(
            instrs, flags=(0, 1, 0, 0), vfp=bytes(vfp_in),
        )
        self.assertEqual(skipped[3][0:8], bytes(8))
        # Z=0 -> NE true: d0 = 3.75.
        taken = self.check(
            instrs, flags=(0, 0, 0, 0), vfp=bytes(vfp_in),
        )
        self.assertEqual(taken[3][0:8], struct.pack("<d", 3.75))

    def test_conditional_vfp_push_guard(self) -> None:
        mem_words = {0x1F0: 0, 0x1F4: 0, 0x1F8: 0, 0x1FC: 0}
        data = encode_with_cond([
            ("vpush", 0, 64, 4),
            ("bx", 14),
        ], {0: "ne", 1: "al"})
        instrs_taken = arm.decode(data)
        self.check(
            instrs_taken, regs={13: 0x200}, flags=(0, 1, 0, 0),
            mem_words=mem_words, expected={13: 0x200},
        )
        self.check(
            instrs_taken, regs={13: 0x200}, flags=(0, 0, 0, 0),
            mem_words=mem_words, expected={13: 0x1E0},
        )

    def test_parallel_and_sel(self) -> None:
        prog = [
            ("arm_parallel", 0, 2, 3, "s", "add8"),
            ("arm_sel", 7, 0, 6),
            ("arm_parallel", 1, 2, 3, "u", "sub16"),
            ("arm_sel", 8, 1, 6),
            ("arm_parallel", 4, 2, 3, "q", "add16"),
            ("arm_parallel", 9, 2, 3, "uq", "sub8"),
            ("arm_parallel", 10, 2, 3, "sh", "sax"),
            ("arm_parallel", 11, 2, 3, "uh", "asx"),
            ("arm_parallel", 12, 2, 3, "q", "sub8"),
            ("bx", 14),
        ]
        instrs = decode_program(prog)
        self.check(
            instrs,
            regs={2: 0x7F802010, 3: 0x0101E005, 6: 0xAABBCCDD},
            expected={7: 0x80BB0015},
        )


if __name__ == "__main__":
    unittest.main()
