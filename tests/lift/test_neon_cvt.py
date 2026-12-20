"""NEON float <-> 32-bit integer conversion (VCVT) tests.

Encodings verified with clang --target=armv7-apple-ios -mthumb; differential
tests compare the reference interpreter against compiled lifted C over the
full 256-byte VFP/NEON register file.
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

ENCODINGS = [
    (("neon_vcvt_s32_f32", 1, 18, 0), [0xFFBB, 0x1722]),
    (("neon_vcvt_u32_f32", 1, 18, 0), [0xFFBB, 0x17A2]),
    (("neon_vcvt_f32_s32", 1, 18, 0), [0xFFBB, 0x1622]),
    (("neon_vcvt_f32_u32", 1, 18, 0), [0xFFBB, 0x16A2]),
    (("neon_vcvt_s32_f32", 18, 2, 0), [0xFFFB, 0x2702]),
    (("neon_vcvt_u32_f32", 18, 2, 0), [0xFFFB, 0x2782]),
    (("neon_vcvt_f32_s32", 18, 2, 0), [0xFFFB, 0x2602]),
    (("neon_vcvt_f32_u32", 18, 2, 0), [0xFFFB, 0x2682]),
    (("neon_vcvt_s32_f32", 2, 10, 1), [0xFFBB, 0x274A]),
    (("neon_vcvt_u32_f32", 2, 10, 1), [0xFFBB, 0x27CA]),
    (("neon_vcvt_f32_s32", 2, 10, 1), [0xFFBB, 0x264A]),
    (("neon_vcvt_f32_u32", 2, 10, 1), [0xFFBB, 0x26CA]),
    (("neon_vcvt_s32_f32", 4, 6, 1), [0xFFBB, 0x4746]),
    (("neon_vcvt_u32_f32", 4, 6, 1), [0xFFBB, 0x47C6]),
    (("neon_vcvt_f32_s32", 4, 6, 1), [0xFFBB, 0x4646]),
    (("neon_vcvt_f32_u32", 4, 6, 1), [0xFFBB, 0x46C6]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def vfp_from_words(words: dict[int, int]) -> bytes:
    v = bytearray(256)
    for idx, val in words.items():
        struct.pack_into("<I", v, idx * 4, val & 0xFFFFFFFF)
    return bytes(v)


def vfp_from_floats(floats: dict[int, float]) -> bytes:
    v = bytearray(256)
    for s, val in floats.items():
        struct.pack_into("<f", v, s * 4, val)
    return bytes(v)


def vfp_words(vfp: bytes) -> tuple[int, ...]:
    return tuple(int.from_bytes(vfp[i * 4 : i * 4 + 4], "little") for i in range(64))


def interpreter_state(prog, regs=None, flags=(0, 0, 0, 0), mem_words=None, vfp_bytes=None):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    cpu = interpret.QsCpu()
    for k, v in (regs or {}).items():
        cpu.r[k] = v & 0xFFFFFFFF
    cpu.n, cpu.z, cpu.c, cpu.v = flags
    if vfp_bytes is not None:
        cpu.vfp[:] = vfp_bytes
    memory = bytearray(ARENA)
    for addr, val in (mem_words or {}).items():
        memory[addr : addr + 4] = (val & 0xFFFFFFFF).to_bytes(4, "little")
    interpret.run(cpu, memory, instrs)
    return (tuple(cpu.r), (cpu.n, cpu.z, cpu.c, cpu.v), fnv32(bytes(memory)), vfp_words(bytes(cpu.vfp)))


def compiled_state(prog, regs=None, flags=(0, 0, 0, 0), mem_words=None, vfp_bytes=None):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    kwargs = {}
    if vfp_bytes is not None:
        kwargs["vfp_bytes"] = vfp_bytes
    csrc = emit_c.emit_c_program(instrs, regs or {}, flags, mem_words or {}, ARENA, **kwargs)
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
    cksum = int(lines[2], 16)
    vfp_out = tuple(int(x, 16) for x in lines[3].split())
    return (regs_out, (n, z, c, v), cksum, vfp_out)


class NeonCvtEncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("neon_vcvt_s32_f32", 1, 18, 0)]))[0]
        self.assertEqual((d["op"], d["vd"], d["vm"], d["q"]),
                         ("neon_vcvt_s32_f32", 1, 18, 0))
        d = thumb.decode(thumb.encode([("neon_vcvt_u32_f32", 4, 6, 1)]))[0]
        self.assertEqual((d["op"], d["vd"], d["vm"], d["q"]),
                         ("neon_vcvt_u32_f32", 4, 6, 1))

    def test_real_bytes_decode(self) -> None:
        # Real bytes at 0xbda7c6: bb ff 22 17 = vcvt.s32.f32 d1, d18.
        d = thumb.decode(bytes.fromhex("bbff2217"), base_addr=0xBDA7C6)[0]
        self.assertEqual((d["op"], d["vd"], d["vm"], d["q"]),
                         ("neon_vcvt_s32_f32", 1, 18, 0))

    def test_invalid_forms_rejected(self) -> None:
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xFFBB, 0x4747))  # odd Q register
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vcvt_s32_f32", 3, 4, 1)])
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vcvt_s32_f32", 32, 4, 0)])


@unittest.skipUnless(CLANG is not None, "clang not available")
class NeonCvtDifferentialTests(unittest.TestCase):
    def check(self, prog, vfp_bytes=None):
        expected = interpreter_state(prog, vfp_bytes=vfp_bytes)
        got = compiled_state(prog, vfp_bytes=vfp_bytes)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")
        self.assertEqual(got[3], expected[3], "VFP divergence")

    def test_round_trip_d_and_q(self) -> None:
        floats = {
            36: 3.75, 37: -3.75,          # d18
            40: 2147483648.0, 41: -2147483648.0, 42: 0.5, 43: -0.5,  # d20,d21
            44: 4294967296.0, 45: -1.0, 46: 123.9, 47: 0.0,          # d22,d23
        }
        vfp = vfp_from_floats(floats)
        prog = [
            ("neon_vcvt_s32_f32", 1, 18, 0),
            ("neon_vcvt_u32_f32", 2, 18, 0),
            ("neon_vcvt_f32_s32", 4, 1, 0),
            ("neon_vcvt_f32_u32", 6, 2, 0),
            ("neon_vcvt_s32_f32", 8, 20, 1),
            ("neon_vcvt_u32_f32", 12, 22, 1),
            ("neon_vcvt_f32_s32", 16, 8, 1),
            ("neon_vcvt_f32_u32", 20, 12, 1),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=vfp)

    def test_special_values_saturation(self) -> None:
        nan = float("nan")
        inf = float("inf")
        floats = {
            48: nan, 49: inf, 50: -inf, 51: 1.0e30,
            52: -1.0e30, 53: 0.0, 54: -0.0, 55: 1.999,
            56: 2.0, 57: -2.0, 58: 1.0e9, 59: -1.0e9,
        }
        vfp = vfp_from_floats(floats)
        prog = [
            ("neon_vcvt_s32_f32", 8, 24, 1),
            ("neon_vcvt_u32_f32", 12, 24, 1),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=vfp)

    def test_int_to_float_rounding(self) -> None:
        words = {
            32: 0, 33: 0xFFFFFFFF,              # d16: 0, -1
            34: 1, 35: 42,
            36: 0x80000000, 37: 0x7FFFFFFF,     # d18: INT_MIN, INT_MAX
            38: 16777217, 39: 0x7FFFFF81,
            40: 16777217, 41: 0xFFFFFFFF,       # d20 unsigned
            42: 0x80000000, 43: 1,
        }
        vfp = vfp_from_words(words)
        prog = [
            ("neon_vcvt_f32_s32", 2, 16, 0),
            ("neon_vcvt_f32_s32", 4, 18, 0),
            ("neon_vcvt_f32_u32", 6, 20, 0),
            ("neon_vcvt_f32_s32", 8, 16, 1),
            ("neon_vcvt_f32_u32", 10, 20, 1),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=vfp)
