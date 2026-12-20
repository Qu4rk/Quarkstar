"""Extended scalar VFP decode/emitter tests (clang-verified + differential).

Covers vdiv/vnmul/vsqrt/vneg/vabs/vmov (reg + immediate), compare-zero,
scalar/int conversions, 8/16/32-bit core lane moves, and core VDUP across
the interpreter and lifted C. All fixtures are synthetic.
"""

from __future__ import annotations

import math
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
    # arithmetic / division / negated multiply
    (("vdiv_f32", 0, 1, 2), [0xEE80, 0x0A81]),
    (("vdiv_f64", 0, 1, 2), [0xEE81, 0x0B02]),
    (("vdiv_f32", 17, 3, 4), [0xEEC1, 0x8A82]),
    (("vdiv_f64", 17, 3, 4), [0xEEC3, 0x1B04]),
    (("vnmul_f32", 0, 1, 2), [0xEE20, 0x0AC1]),
    (("vnmul_f64", 0, 1, 2), [0xEE21, 0x0B42]),
    (("vnmul_f32", 17, 3, 4), [0xEE61, 0x8AC2]),
    (("vnmul_f64", 17, 3, 4), [0xEE63, 0x1B44]),
    (("vmul_f32", 17, 3, 4), [0xEE61, 0x8A82]),
    (("vmul_f64", 17, 3, 4), [0xEE63, 0x1B04]),
    (("vadd_f32", 17, 3, 4), [0xEE71, 0x8A82]),
    (("vadd_f64", 17, 3, 4), [0xEE73, 0x1B04]),
    (("vsub_f32", 17, 3, 4), [0xEE71, 0x8AC2]),
    (("vsub_f64", 17, 3, 4), [0xEE73, 0x1B44]),
    # immediate and register moves
    (("vmov_f32_imm", 0, 0x70), [0xEEB7, 0x0A00]),
    (("vmov_f32_imm", 3, 0xE0), [0xEEFE, 0x1A00]),
    (("vmov_f64_imm", 2, 0x70), [0xEEB7, 0x2B00]),
    (("vmov_f64_imm", 17, 0xE0), [0xEEFE, 0x1B00]),
    (("vmov_f32", 0, 5), [0xEEB0, 0x0A62]),
    (("vmov_f64", 2, 17), [0xEEB0, 0x2B61]),
    (("vmov_f32", 17, 0), [0xEEF0, 0x8A40]),
    (("vmov_f64", 17, 2), [0xEEF0, 0x1B42]),
    # neg / abs / sqrt
    (("vneg_f32", 0, 5), [0xEEB1, 0x0A62]),
    (("vneg_f64", 2, 17), [0xEEB1, 0x2B61]),
    (("vneg_f32", 17, 0), [0xEEF1, 0x8A40]),
    (("vabs_f32", 0, 5), [0xEEB0, 0x0AE2]),
    (("vabs_f64", 2, 17), [0xEEB0, 0x2BE1]),
    (("vsqrt_f32", 0, 5), [0xEEB1, 0x0AE2]),
    (("vsqrt_f64", 2, 17), [0xEEB1, 0x2BE1]),
    # compares
    (("vcmp_f32", 3, 1), [0xEEF4, 0x1A60]),
    (("vcmp_f64", 3, 1), [0xEEB4, 0x3B41]),
    (("vcmp_f64", 17, 2), [0xEEF4, 0x1B42]),
    (("vcmpz_f32", 3), [0xEEF5, 0x1A40]),
    (("vcmpz_f32", 0), [0xEEB5, 0x0A40]),
    (("vcmpz_f64", 3), [0xEEB5, 0x3B40]),
    (("vcmpz_f64", 17), [0xEEF5, 0x1B40]),
    # conversions
    (("vcvt_f64_f32", 3, 1), [0xEEB7, 0x3AE0]),
    (("vcvt_f32_f64", 3, 1), [0xEEF7, 0x1BC1]),
    (("vcvt_f64_f32", 17, 1), [0xEEF7, 0x1AE0]),
    (("vcvt_f32_f64", 17, 1), [0xEEF7, 0x8BC1]),
    (("vcvt_f64_s32", 3, 1), [0xEEB8, 0x3BE0]),
    (("vcvt_f64_u32", 3, 1), [0xEEB8, 0x3B60]),
    (("vcvt_f32_s32", 3, 1), [0xEEF8, 0x1AE0]),
    (("vcvt_f32_u32", 3, 1), [0xEEF8, 0x1A60]),
    (("vcvt_s32_f64", 3, 1), [0xEEFD, 0x1BC1]),
    (("vcvt_u32_f64", 3, 1), [0xEEFC, 0x1BC1]),
    (("vcvt_s32_f32", 3, 1), [0xEEFD, 0x1AE0]),
    (("vcvt_u32_f32", 3, 1), [0xEEFC, 0x1AE0]),
    # scalar lane moves (write / read, 8/16/32-bit)
    (("vmov_d8_lane_r", 0, 0, 0), [0xEE40, 0x0B10]),
    (("vmov_d8_lane_r", 0, 7, 0), [0xEE60, 0x0B70]),
    (("vmov_d8_lane_r", 17, 3, 5), [0xEE41, 0x5BF0]),
    (("vmov_d16_lane_r", 0, 0, 0), [0xEE00, 0x0B30]),
    (("vmov_d16_lane_r", 0, 1, 0), [0xEE00, 0x0B70]),
    (("vmov_d16_lane_r", 0, 2, 0), [0xEE20, 0x0B30]),
    (("vmov_d16_lane_r", 0, 3, 0), [0xEE20, 0x0B70]),
    (("vmov_d16_lane_r", 17, 3, 5), [0xEE21, 0x5BF0]),
    (("vmov_d_lane_r", 0, 0, 0), [0xEE00, 0x0B10]),
    (("vmov_d_lane_r", 0, 1, 0), [0xEE20, 0x0B10]),
    (("vmov_d_lane_r", 17, 1, 5), [0xEE21, 0x5B90]),
    (("vmov_r_d8_lane", 0, 0, 0), [0xEED0, 0x0B10]),
    (("vmov_r_d8_lane", 0, 0, 7), [0xEEF0, 0x0B70]),
    (("vmov_r_d8_lane", 5, 17, 3), [0xEED1, 0x5BF0]),
    (("vmov_r_d16_lane", 0, 0, 0), [0xEE90, 0x0B30]),
    (("vmov_r_d16_lane", 0, 0, 1), [0xEE90, 0x0B70]),
    (("vmov_r_d16_lane", 0, 0, 2), [0xEEB0, 0x0B30]),
    (("vmov_r_d16_lane", 0, 0, 3), [0xEEB0, 0x0B70]),
    (("vmov_r_d16_lane", 5, 17, 3), [0xEEB1, 0x5BF0]),
    (("vmov_r_d_lane", 0, 0, 0), [0xEE10, 0x0B10]),
    (("vmov_r_d_lane", 0, 0, 1), [0xEE30, 0x0B10]),
    (("vmov_r_d_lane", 5, 17, 1), [0xEE31, 0x5B90]),
    # core vdup
    (("vdup_core", 0, 0, 8, 1), [0xEEE0, 0x0B10]),
    (("vdup_core", 18, 2, 8, 1), [0xEEE2, 0x2B90]),
    (("vdup_core", 0, 0, 16, 1), [0xEEA0, 0x0B30]),
    (("vdup_core", 18, 2, 16, 1), [0xEEA2, 0x2BB0]),
    (("vdup_core", 0, 0, 32, 1), [0xEEA0, 0x0B10]),
    (("vdup_core", 18, 2, 32, 1), [0xEEA2, 0x2B90]),
    (("vdup_core", 0, 0, 8, 0), [0xEEC0, 0x0B10]),
    (("vdup_core", 0, 0, 16, 0), [0xEE80, 0x0B30]),
    (("vdup_core", 0, 0, 32, 0), [0xEE80, 0x0B10]),
]


def vfp_from_words(words: dict[int, int]) -> bytes:
    v = bytearray(256)
    for idx, val in words.items():
        struct.pack_into("<I", v, idx * 4, val & 0xFFFFFFFF)
    return bytes(v)


def f32_pair(x: float, y: float) -> bytes:
    v = bytearray(256)
    struct.pack_into("<I", v, 4, struct.unpack("<I", struct.pack("<f", x))[0])
    struct.pack_into("<I", v, 8, struct.unpack("<I", struct.pack("<f", y))[0])
    return bytes(v)


def f64_pair(x: float, y: float) -> bytes:
    v = bytearray(256)
    struct.pack_into("<d", v, 8, x)
    struct.pack_into("<d", v, 16, y)
    return bytes(v)


def run_both(prog, regs=None, vfp_bytes=None):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    cpu = interpret.QsCpu()
    for k, val in (regs or {}).items():
        cpu.r[k] = val & 0xFFFFFFFF
    if vfp_bytes is not None:
        cpu.vfp[:] = vfp_bytes
    interpret.run(cpu, bytearray(ARENA), instrs)
    expected = (tuple(cpu.r), (cpu.n, cpu.z, cpu.c, cpu.v), bytes(cpu.vfp))
    csrc = emit_c.emit_c_program(instrs, regs or {}, (0, 0, 0, 0), {}, ARENA, vfp_bytes or bytes(256))
    with tempfile.TemporaryDirectory() as td:
        cpath = Path(td) / "lifted.c"
        epath = Path(td) / "lifted"
        cpath.write_text(csrc)
        subprocess.run(
            [CLANG, "-O2", "-ffp-contract=off", "-fno-fast-math", "-w", str(cpath), "-o", str(epath), "-lm"],
            check=True,
        )
        out = subprocess.run([str(epath)], check=True, capture_output=True, text=True).stdout
    lines = out.strip().splitlines()
    regs_out = tuple(int(x, 16) for x in lines[0].split())
    n, z, c, v = (int(x) for x in lines[1].split())
    vfp_words = [int(x, 16) for x in lines[3].split()]
    vfp = b"".join(w.to_bytes(4, "little") for w in vfp_words)
    return expected, (regs_out, (n, z, c, v), vfp)


class VfpExtEncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_decode_round_trips(self) -> None:
        for item, _hws in ENCODINGS:
            (d,) = thumb.decode(thumb.encode([item]))
            self.assertEqual(d["op"], item[0], f"{item}")
            if item[0] == "vdup_core":
                self.assertEqual((d["vd"], d["rt"], d["bits"], d["q"]),
                                 (item[1], item[2], item[3], item[4]))
            elif len(item) == 3 and item[0].startswith("vmov_f") and item[0].endswith("imm"):
                self.assertEqual(() if False else (d["vd"], d["imm8"]), (item[1], item[2]))

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("vdiv_f32", 17, 3, 4)]))[0]
        self.assertEqual((d["vd"], d["vn"], d["vm"]), (17, 3, 4))
        d = thumb.decode(thumb.encode([("vmov_d8_lane_r", 17, 3, 5)]))[0]
        self.assertEqual((d["vd"], d["index"], d["rt"]), (17, 3, 5))
        d = thumb.decode(thumb.encode([("vmov_r_d16_lane", 5, 17, 3)]))[0]
        self.assertEqual((d["vd"], d["index"], d["rt"]), (17, 3, 5))
        d = thumb.decode(thumb.encode([("vdup_core", 18, 2, 16, 1)]))[0]
        self.assertEqual((d["vd"], d["rt"], d["bits"], d["q"]), (18, 2, 16, 1))
        d = thumb.decode(thumb.encode([("vcvt_f64_f32", 3, 1)]))[0]
        self.assertEqual((d["vd"], d["vm"]), (3, 1))
        d = thumb.decode(thumb.encode([("vcvt_f32_f64", 17, 1)]))[0]
        self.assertEqual((d["vd"], d["vm"]), (17, 1))

    def test_invalid_vdup_q_rejected(self) -> None:
        with self.assertRaises(AssertionError):
            thumb.encode([("vdup_core", 1, 0, 32, 1)])


@unittest.skipUnless(CLANG is not None, "clang not available")
class VfpExtDifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, vfp_bytes=None):
        expected, got = run_both(prog, regs=regs, vfp_bytes=vfp_bytes)
        self.assertEqual(got[0][:15], expected[0][:15], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "VFP divergence")

    def test_div_f32_values(self) -> None:
        for a, b in [(40000.0, 12500.0), (1.0, 3.0), (-7.5, 2.5), (1.0, 0.0),
                     (-1.0, 0.0), (0.0, 0.0)]:
            self.check([("vdiv_f32", 0, 1, 2)], vfp_bytes=f32_pair(a, b))

    def test_div_f64_values(self) -> None:
        for a, b in [(1.0, 3.0), (-1.0, 0.0), (0.0, 0.0), (5.0, 0.25)]:
            self.check([("vdiv_f64", 0, 1, 2)], vfp_bytes=f64_pair(a, b))

    def test_vnmul_and_high_regs(self) -> None:
        v = bytearray(256)
        struct.pack_into("<f", v, 12, 2.0)
        struct.pack_into("<f", v, 16, -3.5)
        self.check([("vnmul_f32", 17, 3, 4), ("vdiv_f32", 2, 17, 4)],
                   vfp_bytes=bytes(v))

    def test_sqrt_neg_abs_moves_imm(self) -> None:
        v = bytearray(256)
        struct.pack_into("<f", v, 5 * 4, 2.25)
        struct.pack_into("<f", v, 6 * 4, -4.0)
        struct.pack_into("<d", v, 2 * 8, 9.0)
        self.check([
            ("vsqrt_f32", 0, 5),
            ("vsqrt_f32", 1, 6),
            ("vneg_f32", 2, 5),
            ("vabs_f32", 3, 6),
            ("vmov_f32_imm", 4, 0x70),
            ("vmov_f64_imm", 5, 0xE0),
            ("vsqrt_f64", 6, 2),
            ("vmov_f64", 7, 2),
            ("vmov_f32", 21, 0),
        ], vfp_bytes=bytes(v))

    def test_compare_zero(self) -> None:
        v = bytearray(256)
        struct.pack_into("<f", v, 3 * 4, 0.0)
        struct.pack_into("<d", v, 1 * 8, -1.0)
        for prog, vf in [([("vcmpz_f32", 3)], v),
                         ([("vcmpz_f64", 1)], v)]:
            self.check(prog, vfp_bytes=vf)

    def test_conversions(self) -> None:
        v = bytearray(256)
        struct.pack_into("<f", v, 1 * 4, -2.75)
        struct.pack_into("<d", v, 1 * 8, 1234.9)
        struct.pack_into("<f", v, 2 * 4, 3.99)
        struct.pack_into("<f", v, 3 * 4, -3.99)
        struct.pack_into("<d", v, 4 * 8, 1e20)
        struct.pack_into("<I", v, 5 * 4, (-7) & 0xFFFFFFFF)
        struct.pack_into("<I", v, 6 * 4, 4000000000)
        self.check([
            ("vcvt_f64_f32", 0, 1),
            ("vcvt_f32_f64", 0, 1),
            ("vcvt_s32_f32", 2, 2),
            ("vcvt_u32_f32", 3, 3),
            ("vcvt_s32_f64", 4, 4),
            ("vcvt_s32_f64", 6, 1),
            ("vcvt_f32_s32", 7, 5),
            ("vcvt_f32_u32", 8, 6),
            ("vcvt_f64_s32", 1, 5),
            ("vcvt_f64_u32", 2, 6),
            ("vcvt_s32_f32", 9, 1),
        ], vfp_bytes=bytes(v))

    def test_lane_widths_and_vdup(self) -> None:
        words = {0: 0x11223344, 1: 0x55667788, 5: 0x99AABBCC, 2: 0xDEADBEEF}
        self.check([
            ("vmov_d8_lane_r", 0, 7, 0),
            ("vmov_d16_lane_r", 0, 3, 1),
            ("vmov_d_lane_r", 17, 1, 2),
            ("vmov_r_d8_lane", 3, 0, 7),
            ("vmov_r_d16_lane", 4, 0, 3),
            ("vmov_r_d_lane", 5, 17, 1),
            ("vdup_core", 2, 0, 8, 1),
            ("vdup_core", 4, 0, 16, 1),
            ("vdup_core", 6, 0, 32, 1),
            ("vmov_r_d8_lane", 6, 2, 7),
            ("vdup_core", 8, 1, 16, 0),
            ("vmov_r_d16_lane", 7, 8, 3),
        ], regs=words, vfp_bytes=vfp_from_words({0: 0xCAFEBABE}))


if __name__ == "__main__":
    unittest.main()
