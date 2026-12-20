"""NEON three-register same-length data-processing tests.

Encodings verified with clang --target=armv7-apple-ios -mthumb; differential
tests compare the reference interpreter against compiled lifted C, including
the full 256-byte VFP/NEON register file (d0-d31).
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
    (("neon_add_i", 1, 2, 3, 8, 0), [0xEF02, 0x1803]),
    (("neon_add_i", 1, 2, 3, 16, 0), [0xEF12, 0x1803]),
    (("neon_add_i", 1, 2, 3, 32, 0), [0xEF22, 0x1803]),
    (("neon_add_i", 1, 2, 3, 64, 0), [0xEF32, 0x1803]),
    (("neon_sub_i", 1, 2, 3, 8, 0), [0xFF02, 0x1803]),
    (("neon_sub_i", 1, 2, 3, 16, 0), [0xFF12, 0x1803]),
    (("neon_sub_i", 1, 2, 3, 32, 0), [0xFF22, 0x1803]),
    (("neon_sub_i", 1, 2, 3, 64, 0), [0xFF32, 0x1803]),
    (("neon_mul_i", 1, 2, 3, 8, 0), [0xEF02, 0x1913]),
    (("neon_mul_i", 1, 2, 3, 16, 0), [0xEF12, 0x1913]),
    (("neon_mul_i", 1, 2, 3, 32, 0), [0xEF22, 0x1913]),
    (("neon_and", 1, 2, 3, 0), [0xEF02, 0x1113]),
    (("neon_orr", 1, 2, 3, 0), [0xEF22, 0x1113]),
    (("neon_eor", 1, 2, 3, 0), [0xFF02, 0x1113]),
    (("neon_bic", 1, 2, 3, 0), [0xEF12, 0x1113]),
    (("neon_add_f32", 1, 2, 3, 0), [0xEF02, 0x1D03]),
    (("neon_sub_f32", 1, 2, 3, 0), [0xEF22, 0x1D03]),
    (("neon_mul_f32", 1, 2, 3, 0), [0xFF02, 0x1D13]),
    (("neon_mul_f32", 18, 2, 0, 0), [0xFF42, 0x2D10]),
    (("neon_add_i", 18, 20, 22, 16, 0), [0xEF54, 0x28A6]),
    (("neon_add_i", 4, 6, 10, 16, 1), [0xEF16, 0x484A]),
    (("neon_add_f32", 2, 4, 6, 1), [0xEF04, 0x2D46]),
    (("neon_mul_f32", 2, 4, 6, 1), [0xFF04, 0x2D56]),
    (("neon_sub_f32", 2, 4, 6, 1), [0xEF24, 0x2D46]),
    (("neon_and", 2, 4, 6, 1), [0xEF04, 0x2156]),
    (("neon_orr", 2, 4, 6, 1), [0xEF24, 0x2156]),
    (("neon_eor", 2, 4, 6, 1), [0xFF04, 0x2156]),
    (("neon_bic", 2, 4, 6, 1), [0xEF14, 0x2156]),
    (("neon_orn", 2, 4, 6, 1), [0xEF34, 0x2156]),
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


class NeonDpEncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("neon_add_i", 18, 20, 22, 16, 0)]))[0]
        self.assertEqual((d["op"], d["vd"], d["vn"], d["vm"], d["bits"], d["q"]),
                         ("neon_add_i", 18, 20, 22, 16, 0))
        d = thumb.decode(thumb.encode([("neon_mul_f32", 2, 4, 6, 1)]))[0]
        self.assertEqual((d["op"], d["vd"], d["vn"], d["vm"], d["q"]),
                         ("neon_mul_f32", 2, 4, 6, 1))

    def test_real_bytes_decode(self) -> None:
        # Real bytes at 0xbda7be: 42 ff 10 2d = vmul.f32 d18, d2, d0.
        d = thumb.decode(bytes.fromhex("42ff102d"), base_addr=0xBDA7BE)[0]
        self.assertEqual((d["op"], d["vd"], d["vn"], d["vm"], d["q"]),
                         ("neon_mul_f32", 18, 2, 0, 0))

    def test_invalid_forms_rejected(self) -> None:
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xEF03, 0x2D46))  # odd Vn for Q
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xEF02, 0x1E13))  # unknown NEON op (reserved bit4)
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_add_i", 1, 2, 3, 128, 0)])
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_mul_i", 1, 2, 3, 64, 0)])
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_add_f32", 3, 4, 6, 1)])


@unittest.skipUnless(CLANG is not None, "clang not available")
class NeonDpDifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, flags=(0, 0, 0, 0), mem_words=None, vfp_bytes=None):
        expected = interpreter_state(prog, regs, flags, mem_words, vfp_bytes)
        got = compiled_state(prog, regs, flags, mem_words, vfp_bytes)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")
        self.assertEqual(got[3], expected[3], "VFP divergence")

    def test_integer_add_sub_mul_d_and_q(self) -> None:
        words = {(i * 37 + 11) & 0xFFFFFFFF: 0 for i in range(0)}
        vfp = bytearray(256)
        for i in range(256):
            vfp[i] = (i * 29 + 7) & 0xFF
        vfp = bytes(vfp)
        prog = [
            ("neon_add_i", 2, 0, 1, 8, 0),
            ("neon_sub_i", 3, 1, 2, 16, 0),
            ("neon_mul_i", 4, 2, 3, 32, 0),
            ("neon_add_i", 8, 6, 4, 64, 0),
            ("neon_add_i", 10, 12, 14, 8, 1),
            ("neon_sub_i", 16, 18, 20, 32, 1),
            ("neon_mul_i", 26, 28, 30, 16, 1),
            ("bx", 14),
        ]
        self.check(prog, flags=(1, 0, 1, 0), vfp_bytes=vfp)

    def test_integer_edge_wraps(self) -> None:
        vfp = vfp_from_words({
            0: 0xFFFFFFFF, 1: 0xFFFFFFFF,       # d0 = all ones
            2: 0x80000000, 3: 0x80000000,       # d1
            4: 0x00000001, 5: 0x00000001,       # d2
            6: 0x7FFFFFFF, 7: 0x7FFFFFFF,       # d3
        })
        prog = [
            ("neon_add_i", 8, 0, 4, 8, 0),
            ("neon_add_i", 9, 0, 4, 16, 0),
            ("neon_add_i", 10, 0, 4, 32, 0),
            ("neon_add_i", 11, 0, 4, 64, 0),
            ("neon_sub_i", 12, 6, 2, 32, 0),
            ("neon_mul_i", 13, 6, 6, 32, 0),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=vfp)

    def test_float_add_sub_mul_d_and_q(self) -> None:
        floats = {
            0: 3.0, 1: 0.5,
            4: 1.5, 5: -2.25,
            8: 0.5, 9: 0.25, 10: 1.0, 11: -2.0,
            12: 1.5, 13: -2.25,
            16: 1.0, 17: 2.0, 18: -0.75, 19: 4.0,
            20: 0.0, 21: -0.0, 22: 1.0e20, 23: -3.5,
            24: -0.75, 25: 4.0, 26: 0.125, 27: 2.0,
            40: 1.0, 41: 2.0, 42: 3.0, 43: 4.0,
            48: 7.0, 49: -3.0, 50: 0.125, 51: 2.0,
        }
        vfp = vfp_from_floats(floats)
        prog = [
            ("neon_add_f32", 4, 2, 0, 0),
            ("neon_sub_f32", 10, 8, 6, 0),
            ("neon_mul_f32", 16, 14, 12, 0),
            ("neon_add_f32", 18, 8, 10, 1),
            ("neon_sub_f32", 22, 20, 12, 1),
            ("neon_mul_f32", 26, 24, 4, 1),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=vfp)

    def test_bitwise_d_and_q(self) -> None:
        vfp = bytes([(i * 73 + 17) & 0xFF for i in range(256)])
        prog = [
            ("neon_and", 2, 0, 1, 0),
            ("neon_orr", 3, 1, 2, 0),
            ("neon_eor", 4, 2, 3, 0),
            ("neon_bic", 5, 3, 4, 0),
            ("neon_orn", 6, 4, 5, 0),
            ("neon_and", 18, 20, 22, 1),
            ("neon_orr", 24, 26, 28, 1),
            ("neon_eor", 30, 18, 24, 1),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=vfp)
