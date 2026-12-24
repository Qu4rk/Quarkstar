"""VFP/NEON lifter micro-spike tests: encoding (clang-verified) + FP semantics.

Covers single/double add/sub/mul and compare (vcmp) with explicit IEEE-754
semantics, plus a differential test (reference interpreter vs. lifted C). All
fixtures are synthetic bit patterns; no game data.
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

# f32 / f64 bit helpers ------------------------------------------------

def f32_bits(x: float) -> int:
    return struct.unpack("<I", struct.pack("<f", x))[0]


def f32_from_bits(bits: int) -> float:
    return struct.unpack("<f", struct.pack("<I", bits & 0xFFFFFFFF))[0]


def f64_bits(x: float) -> int:
    return struct.unpack("<Q", struct.pack("<d", x))[0]


def f64_from_bits(bits: int) -> float:
    return struct.unpack("<d", struct.pack("<Q", bits & 0xFFFFFFFFFFFFFFFF))[0]


def vfp_bytes(singles=None, doubles=None) -> bytes:
    v = bytearray(256)
    for n, val in (singles or {}).items():
        struct.pack_into("<f", v, 4 * n, val)
    for n, val in (doubles or {}).items():
        struct.pack_into("<d", v, 8 * n, val)
    return bytes(v)


# interpreter / compiled state -----------------------------------------

def interp_state(prog, vfp=None, regs=None):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    cpu = interpret.QsCpu()
    if vfp:
        cpu.vfp = bytearray(vfp)
    if regs:
        for k, val in regs.items():
            cpu.r[k] = val & 0xFFFFFFFF
    interpret.run(cpu, bytearray(ARENA), instrs)
    return (tuple(cpu.r), (cpu.n, cpu.z, cpu.c, cpu.v), bytes(cpu.vfp))


def compiled_state(prog, vfp=None, regs=None):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    csrc = emit_c.emit_c_program(instrs, regs or {}, (0, 0, 0, 0), {}, ARENA, vfp or bytes(256))
    with tempfile.TemporaryDirectory() as td:
        cpath = Path(td) / "lifted.c"
        epath = Path(td) / "lifted"
        cpath.write_text(csrc)
        subprocess.run([CLANG, "-O2", "-ffp-contract=off", "-w", str(cpath), "-o", str(epath), "-lm"], check=True)
        out = subprocess.run([str(epath)], check=True, capture_output=True, text=True).stdout
    lines = out.strip().splitlines()
    regs = tuple(int(x, 16) for x in lines[0].split())
    n, z, c, v = (int(x) for x in lines[1].split())
    vfp_words = [int(x, 16) for x in lines[3].split()]
    vfp = b"".join(w.to_bytes(4, "little") for w in vfp_words)
    return (regs, (n, z, c, v), vfp)


# encoding tests -------------------------------------------------------

class VfpEncodingTests(unittest.TestCase):
    # (item, hw1, hw2) clang-verified encodings
    CASES = [
        (("vadd_f32", 0, 1, 2), 0xEE30, 0x0A81),
        (("vadd_f64", 0, 1, 2), 0xEE31, 0x0B02),
        (("vsub_f32", 0, 1, 2), 0xEE30, 0x0AC1),
        (("vsub_f64", 0, 1, 2), 0xEE31, 0x0B42),
        (("vmul_f32", 0, 1, 2), 0xEE20, 0x0A81),
        (("vmul_f64", 0, 1, 2), 0xEE21, 0x0B02),
        (("vcmp_f32", 0, 1), 0xEEB4, 0x0A60),
        (("vcmp_f64", 0, 1), 0xEEB4, 0x0B41),
        (("vadd_f32", 4, 5, 6), 0xEE32, 0x2A83),
        (("vadd_f64", 3, 4, 5), 0xEE34, 0x3B05),
        (("vsub_f32", 4, 5, 6), 0xEE32, 0x2AC3),
        (("vmul_f32", 4, 5, 6), 0xEE22, 0x2A83),
        (("vcmp_f32", 4, 5), 0xEEB4, 0x2A62),
        (("vcmp_f64", 3, 4), 0xEEB4, 0x3B44),
    ]

    def test_encodings_match_clang(self) -> None:
        for item, hw1, hw2 in self.CASES:
            hws = thumb._encode_vfp(item)
            self.assertEqual((hws[0], hws[1]), (hw1, hw2), f"{item}")

    def test_decode_round_trips(self) -> None:
        for item, hw1, hw2 in self.CASES:
            data = struct.pack("<HH", hw1, hw2)
            (d,) = thumb.decode(data)
            self.assertEqual(d["op"], item[0])
            self.assertEqual(d["vd"], item[1])
            self.assertEqual(d["vm"], item[-1])

    def test_assembled_bytes_round_trip(self) -> None:
        prog = [("vadd_f32", 4, 5, 6), ("vcmp_f64", 3, 4)]
        data = thumb.encode(prog)
        self.assertEqual(len(data), 8)  # two 32-bit instructions
        instrs = thumb.decode(data)
        self.assertEqual([i["op"] for i in instrs], ["vadd_f32", "vcmp_f64"])


# FP semantics differential tests ---------------------------------------

@unittest.skipUnless(CLANG is not None, "clang not available")
class VfpDifferentialTests(unittest.TestCase):
    def check(self, prog, vfp=None, regs=None):
        expected = interp_state(prog, vfp, regs)
        got = compiled_state(prog, vfp, regs)
        # r15 is the PC (control-flow artifact), not a data result — exclude it.
        self.assertEqual(got[0][:15], expected[0][:15], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "VFP register divergence")

    def test_f32_add_rounding(self) -> None:
        # 0.1f + 0.2f rounds to nearest single.
        self.check([("vadd_f32", 0, 1, 2)], vfp=vfp_bytes(singles={1: 0.1, 2: 0.2}))

    def test_f64_add(self) -> None:
        self.check([("vadd_f64", 0, 1, 2)], vfp=vfp_bytes(doubles={1: 1.5, 2: 2.25}))

    def test_f32_sub_mul(self) -> None:
        self.check(
            [("vsub_f32", 3, 1, 2), ("vmul_f32", 4, 1, 2)],
            vfp=vfp_bytes(singles={1: 10.0, 2: 3.0}),
        )

    def test_signed_zero(self) -> None:
        # -0.0 - 0.0 == -0.0; 0.0 - 0.0 == +0.0
        self.check(
            [("vsub_f32", 2, 0, 1)],
            vfp=vfp_bytes(singles={0: -0.0, 1: 0.0}),
        )

    def test_subnormal_f32(self) -> None:
        # smallest subnormal * 2 == next subnormal
        small = f32_from_bits(0x00000001)
        self.check([("vmul_f32", 0, 1, 2)], vfp=vfp_bytes(singles={1: small, 2: 2.0}))

    def test_infinity_and_nan(self) -> None:
        # inf - inf == NaN (ARM positive default NaN); NaN * x == NaN
        prog = [("vsub_f64", 0, 1, 1), ("vmul_f64", 2, 0, 3)]
        vfp = vfp_bytes(doubles={1: float("inf"), 3: 2.0})
        self.check(prog, vfp=vfp)
        expected = interp_state(prog, vfp)
        self.assertEqual(expected[2][0:8], struct.pack("<Q", 0x7FF8000000000000))

    def test_vcmp_flags_equal(self) -> None:
        # equal -> Z=1, C=1 (copied to APSR by vmrs APSR_nzcv, fpscr)
        self.check([("vcmp_f32", 0, 1), ("vmrs", 15)],
                   vfp=vfp_bytes(singles={0: 1.5, 1: 1.5}))

    def test_vcmp_flags_less(self) -> None:
        # less -> N=1, C=0
        self.check([("vcmp_f64", 0, 1), ("vmrs", 15)],
                   vfp=vfp_bytes(doubles={0: 1.0, 1: 2.0}))

    def test_vcmp_flags_nan_unordered(self) -> None:
        # NaN -> unordered: Z=0, C=1, V=1
        nan = f32_from_bits(0x7FC00001)
        self.check([("vcmp_f32", 0, 1), ("vmrs", 15)],
                   vfp=vfp_bytes(singles={0: nan, 1: 1.0}))

    def test_vcmp_writes_fpscr_not_apsr(self) -> None:
        data = thumb.encode([("vcmp_f32", 0, 1)])
        cpu = interpret.QsCpu()
        cpu.vfp[:] = vfp_bytes(singles={0: 2.0, 1: 2.0})
        cpu.n, cpu.z, cpu.c, cpu.v = 1, 0, 1, 0
        interpret.run(cpu, bytearray(ARENA), thumb.decode(data))
        self.assertEqual((cpu.n, cpu.z, cpu.c, cpu.v), (1, 0, 1, 0))
        self.assertEqual(cpu.fpscr & 0xF0000000, 0x60000000)

    def test_vcmp_vmrs_separates_first_and_second_compare(self) -> None:
        # Mirrors the range-sanitize sequence: compare 1, vmrs APSR_nzcv,
        # compare 2, use the FIRST compare's condition flags (it ls), then
        # vmrs APSR_nzcv to use the second compare's flags.
        vfp = vfp_bytes(singles={0: 1.0, 1: 2.0, 2: 0.0})
        prog = [
            ("vcmp_f32", 0, 1),          # less: N=1,Z=0,C=0,V=0
            ("vmrs", 15),                # APSR = first compare
            ("vcmp_f32", 0, 2),          # greater: FPSCR = N=0,Z=0,C=1,V=0
            ("b", "mi", "still_less"),   # must still see first compare N=1
            ("movs", 3, 0),
            ("b", "al", "done"),
            ("label", "still_less"),
            ("movs", 3, 1),
            ("label", "done"),
            ("vmrs", 15),                # APSR = second compare (C=1)
            ("bx", 14),
        ]
        self.check(prog, vfp=vfp, regs={14: 0})
        data = thumb.encode(prog)
        cpu = interpret.QsCpu()
        cpu.r[14] = 0
        cpu.vfp[:] = vfp
        interpret.run(cpu, bytearray(ARENA), thumb.decode(data))
        self.assertEqual(cpu.r[3], 1)
        self.assertEqual((cpu.n, cpu.z, cpu.c, cpu.v), (0, 0, 1, 0))
        self.assertEqual(cpu.fpscr & 0xF0000000, 0x20000000)

    def test_fp_flag_to_branch(self) -> None:
        # vcmp + vmrs APSR_nzcv then conditional branch: r0 = 1 if s0 <= s1 else 2
        prog = [
            ("vcmp_f32", 0, 1),
            ("vmrs", 15),
            ("b", "gt", "greater"),
            ("movs", 0, 1),
            ("b", "al", "done"),
            ("label", "greater"),
            ("movs", 0, 2),
            ("label", "done"),
            ("bx", 14),
        ]
        self.check(prog, vfp=vfp_bytes(singles={0: 1.0, 1: 2.0}))  # 1.0 <= 2.0 -> r0=1
        self.check(prog, vfp=vfp_bytes(singles={0: 3.0, 1: 2.0}))  # 3.0 > 2.0 -> r0=2


if __name__ == "__main__":
    unittest.main()
