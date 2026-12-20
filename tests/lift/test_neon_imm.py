"""NEON modified-immediate tests (VMOV/VMVN/VORR/VBIC immediate, VMOV.F32).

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
    (("neon_imm", 16, 0, 0, 0x00, 0), [0xEFC0, 0x0010]),  # vmov.i32 d16,#0
    (("neon_imm", 0, 0, 0, 0x00, 0), [0xEF80, 0x0010]),   # vmov.i32 d0,#0
    (("neon_imm", 1, 0, 0, 0x01, 0), [0xEF80, 0x1011]),   # vmov.i32 d1,#1
    (("neon_imm", 0, 0, 0, 0x01, 0), [0xEF80, 0x0011]),
    (("neon_imm", 0, 0, 0, 0x02, 0), [0xEF80, 0x0012]),
    (("neon_imm", 0, 2, 0, 0x01, 0), [0xEF80, 0x0211]),   # vmov.i32 #0x100
    (("neon_imm", 0, 0, 0, 0xFF, 0), [0xFF87, 0x001F]),   # vmov.i32 #0xff
    (("neon_imm", 0, 0, 1, 0x00, 0), [0xEF80, 0x0030]),   # vmvn.i32 #0
    (("neon_imm", 0, 0, 1, 0x01, 0), [0xEF80, 0x0031]),   # vmvn.i32 #1
    (("neon_imm", 0, 1, 0, 0x01, 0), [0xEF80, 0x0111]),   # vorr.i32 #1
    (("neon_imm", 0, 1, 1, 0xFF, 0), [0xFF87, 0x013F]),   # vbic.i32 #0xff
    (("neon_imm", 0, 8, 0, 0x00, 0), [0xEF80, 0x0810]),   # vmov.i16 #0
    (("neon_imm", 0, 8, 0, 0x12, 0), [0xEF81, 0x0812]),   # vmov.i16 #0x12
    (("neon_imm", 0, 8, 0, 0x3C, 0), [0xEF83, 0x081C]),   # vmov.i16 #0x3c
    (("neon_imm", 0, 10, 0, 0x01, 0), [0xEF80, 0x0A11]),  # vmov.i16 #0x100
    (("neon_imm", 0, 14, 0, 0x00, 0), [0xEF80, 0x0E10]),  # vmov.i8 #0
    (("neon_imm", 0, 14, 0, 0x5A, 0), [0xEF85, 0x0E1A]),  # vmov.i8 #0x5a
    (("neon_imm", 6, 14, 0, 0xFF, 1), [0xFF87, 0x6E5F]),  # vmov.i8 q3,#0xff
    (("neon_imm", 0, 14, 1, 0x00, 0), [0xEF80, 0x0E30]),  # vmov.i64 #0
    (("neon_imm", 0, 14, 1, 0xFF, 0), [0xFF87, 0x0E3F]),  # vmov.i64 #all-ff
    (("neon_imm", 0, 15, 0, 0x70, 0), [0xEF87, 0x0F10]),  # vmov.f32 #1.0
    (("neon_imm", 0, 15, 0, 0x08, 0), [0xEF80, 0x0F18]),  # vmov.f32 #3.0
    (("neon_imm", 0, 15, 0, 0x40, 0), [0xEF84, 0x0F10]),  # vmov.f32 #0.125
    (("neon_imm", 0, 15, 0, 0xE0, 0), [0xFF86, 0x0F10]),  # vmov.f32 #-0.5
    (("neon_imm", 2, 15, 0, 0xA0, 1), [0xFF82, 0x2F50]),  # vmov.f32 q1,#-8.0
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


def vfp_words(vfp: bytes) -> tuple[int, ...]:
    return tuple(int.from_bytes(vfp[i * 4 : i * 4 + 4], "little") for i in range(64))


def interpreter_state(prog, regs=None, mem_words=None, vfp_bytes=None):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    cpu = interpret.QsCpu()
    for k, v in (regs or {}).items():
        cpu.r[k] = v & 0xFFFFFFFF
    if vfp_bytes is not None:
        cpu.vfp[:] = vfp_bytes
    memory = bytearray(ARENA)
    for addr, val in (mem_words or {}).items():
        memory[addr : addr + 4] = (val & 0xFFFFFFFF).to_bytes(4, "little")
    interpret.run(cpu, memory, instrs)
    return (tuple(cpu.r), (cpu.n, cpu.z, cpu.c, cpu.v), fnv32(bytes(memory)), vfp_words(bytes(cpu.vfp)))


def compiled_state(prog, regs=None, mem_words=None, vfp_bytes=None):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    kwargs = {}
    if vfp_bytes is not None:
        kwargs["vfp_bytes"] = vfp_bytes
    csrc = emit_c.emit_c_program(instrs, regs or {}, (0, 0, 0, 0), mem_words or {}, ARENA, **kwargs)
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


class NeonImmEncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("neon_imm", 16, 0, 0, 0, 0)]))[0]
        self.assertEqual((d["op"], d["vd"], d["cmode"], d["opbit"], d["imm8"], d["q"]),
                         ("neon_imm", 16, 0, 0, 0, 0))
        d = thumb.decode(thumb.encode([("neon_imm", 6, 14, 0, 0xFF, 1)]))[0]
        self.assertEqual((d["op"], d["vd"], d["cmode"], d["opbit"], d["imm8"], d["q"]),
                         ("neon_imm", 6, 14, 0, 0xFF, 1))
        d = thumb.decode(thumb.encode([("neon_imm", 0, 15, 0, 0xE0, 0)]))[0]
        self.assertEqual((d["op"], d["vd"], d["cmode"], d["opbit"], d["imm8"], d["q"]),
                         ("neon_imm", 0, 15, 0, 0xE0, 0))

    def test_real_bytes_decode(self) -> None:
        # Real bytes at 0xbda880: c0 ef 10 00 = vmov.i32 d16, #0.
        d = thumb.decode(bytes.fromhex("c0ef1000"), base_addr=0xBDA880)[0]
        self.assertEqual((d["op"], d["vd"], d["cmode"], d["opbit"], d["imm8"], d["q"]),
                         ("neon_imm", 16, 0, 0, 0, 0))

    def test_invalid_forms_rejected(self) -> None:
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xEF80, 0x0F30))  # cmode15 op1 undefined
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xEF80, 0x5050))  # odd Q register
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_imm", 32, 0, 0, 0, 0)])
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_imm", 1, 0, 0, 0, 1)])


@unittest.skipUnless(CLANG is not None, "clang not available")
class NeonImmDifferentialTests(unittest.TestCase):
    def check(self, prog, vfp_bytes=None):
        expected = interpreter_state(prog, vfp_bytes=vfp_bytes)
        got = compiled_state(prog, vfp_bytes=vfp_bytes)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")
        self.assertEqual(got[3], expected[3], "VFP divergence")

    def test_integer_and_float_immediates(self) -> None:
        words = {
            6: 0x12345678, 7: 0x9ABCDEF0,       # d3
            8: 0xFFFFFFFF, 9: 0x00FF00FF,       # d4
            28: 1, 29: 2, 30: 3, 31: 4,         # d14..d15
            32: 5, 33: 6, 34: 7, 35: 8,         # d16..d17
        }
        prog = [
            ("neon_imm", 16, 0, 0, 0x00, 0),
            ("neon_imm", 1, 0, 0, 0xFF, 0),
            ("neon_imm", 2, 0, 1, 0x01, 0),
            ("neon_imm", 3, 1, 0, 0x0F, 0),
            ("neon_imm", 4, 1, 1, 0x0F, 0),
            ("neon_imm", 6, 8, 0, 0x12, 0),
            ("neon_imm", 7, 10, 0, 0x34, 0),
            ("neon_imm", 8, 14, 0, 0x5A, 0),
            ("neon_imm", 9, 14, 1, 0xA5, 0),
            ("neon_imm", 10, 12, 0, 0x02, 0),
            ("neon_imm", 11, 13, 1, 0x01, 0),
            ("neon_imm", 12, 15, 0, 0x70, 0),
            ("neon_imm", 13, 15, 0, 0xA0, 0),
            ("neon_imm", 14, 0, 0, 0x00, 1),
            ("neon_imm", 14, 14, 1, 0xFF, 1),
            ("neon_imm", 16, 15, 0, 0x00, 1),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=vfp_from_words(words))

    def test_float_immediate_expansion(self) -> None:
        # vmov.f32 values encoded by clang: 1.0=0x70, 3.0=0x08, 0.125=0x40,
        # -0.5=0xE0, -8.0=0xA0; check exact bits through interpreter vs C.
        prog = [
            ("neon_imm", 0, 15, 0, 0x70, 0),
            ("neon_imm", 1, 15, 0, 0x08, 0),
            ("neon_imm", 2, 15, 0, 0x40, 0),
            ("neon_imm", 3, 15, 0, 0xE0, 0),
            ("neon_imm", 4, 15, 0, 0xA0, 0),
            ("neon_imm", 5, 15, 0, 0x01, 0),  # 2.125
            ("neon_imm", 6, 15, 0, 0x70, 1),  # q3 = 1.0 in both lanes
            ("bx", 14),
        ]
        self.check(prog)
