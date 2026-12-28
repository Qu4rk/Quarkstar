"""NEON vector widen long (VMOVL) tests."""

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
    (("neon_vmovl", 16, 16, 32, 1), [0xFFE0, 0x0A30]),
    (("neon_vmovl", 16, 17, 32, 1), [0xFFE0, 0x0A31]),
    (("neon_vmovl", 16, 20, 32, 1), [0xFFE0, 0x0A34]),
    (("neon_vmovl", 16, 31, 32, 1), [0xFFE0, 0x0A3F]),
    (("neon_vmovl", 18, 16, 32, 1), [0xFFE0, 0x2A30]),
    (("neon_vmovl", 20, 16, 32, 1), [0xFFE0, 0x4A30]),
    (("neon_vmovl", 30, 16, 32, 1), [0xFFE0, 0xEA30]),
    (("neon_vmovl", 0, 0, 32, 1), [0xFFA0, 0x0A10]),
    (("neon_vmovl", 16, 16, 16, 1), [0xFFD0, 0x0A30]),
    (("neon_vmovl", 16, 16, 8, 1), [0xFFC8, 0x0A30]),
    (("neon_vmovl", 16, 16, 32, 0), [0xEFE0, 0x0A30]),
    (("neon_vmovl", 16, 16, 16, 0), [0xEFD0, 0x0A30]),
    (("neon_vmovl", 16, 16, 8, 0), [0xEFC8, 0x0A30]),
    (("neon_vmovl", 18, 17, 16, 1), [0xFFD0, 0x2A31]),
    (("neon_vmovl", 20, 18, 8, 1), [0xFFC8, 0x4A32]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


@unittest.skipUnless(CLANG is not None, "clang not available")
class NeonVmovlTests(unittest.TestCase):
    def interpreter_state(self, prog, vfp_bytes):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        cpu = interpret.QsCpu()
        cpu.vfp[:] = vfp_bytes
        memory = bytearray(ARENA)
        interpret.run(cpu, memory, instrs)
        return tuple(cpu.r), fnv32(bytes(memory)), bytes(cpu.vfp)

    def compiled_state(self, prog, vfp_bytes):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        csrc = emit_c.emit_c_program(instrs, {14: 0}, (0, 0, 0, 0), {}, ARENA,
                                     vfp_bytes=vfp_bytes)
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
        cksum = int(lines[2], 16)
        vfp_out = b"".join(int(x, 16).to_bytes(4, "little") for x in lines[3].split())
        return regs_out, cksum, vfp_out

    def check(self, prog, vfp_bytes):
        er, ec, ev = self.interpreter_state(prog, vfp_bytes)
        gr, gc, gv = self.compiled_state(prog, vfp_bytes)
        self.assertEqual(gr, er)
        self.assertEqual(gc, ec)
        self.assertEqual(gv, ev)

    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_real_bytes_decode(self) -> None:
        # Real bytes at 0xbe2814: e0 ff 30 0a = vmovl.u32 q8, d16.
        d = thumb.decode(bytes.fromhex("e0ff300a"), base_addr=0xBE2814)[0]
        self.assertEqual(
            (d["op"], d["vd"], d["vm"], d["bits"], d["unsigned"]),
            ("neon_vmovl", 16, 16, 32, True),
        )

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("neon_vmovl", 20, 18, 8, 1)]))[0]
        self.assertEqual((d["op"], d["vd"], d["vm"], d["bits"], d["unsigned"]),
                         ("neon_vmovl", 20, 18, 8, True))
        d = thumb.decode(thumb.encode([("neon_vmovl", 18, 17, 16, 0)]))[0]
        self.assertEqual((d["op"], d["vd"], d["vm"], d["bits"], d["unsigned"]),
                         ("neon_vmovl", 18, 17, 16, False))

    def test_invalid_forms(self) -> None:
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vmovl", 17, 16, 32, 1)])
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vmovl", 16, 16, 64, 1)])
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vmovl", 32, 16, 32, 1)])

    def test_differential_widen_signed_unsigned(self) -> None:
        vfp = bytearray(256)
        for i in range(256):
            vfp[i] = (i * 37 + 11) & 0xFF
        # Force high sign bits for signed checks.
        vfp[16 * 8 : 16 * 8 + 8] = bytes.fromhex("80fffe7f0001027f")
        vfp[20 * 8 : 20 * 8 + 8] = bytes.fromhex("8001feff817f0080")
        vfp[24 * 8 : 24 * 8 + 8] = bytes.fromhex("80ff7f00807f0180")
        prog = [
            ("neon_vmovl", 0, 20, 32, 1),
            ("neon_vmovl", 2, 20, 32, 0),
            ("neon_vmovl", 4, 24, 16, 1),
            ("neon_vmovl", 6, 24, 16, 0),
            ("neon_vmovl", 8, 16, 8, 1),
            ("neon_vmovl", 10, 16, 8, 0),
            ("neon_vmovl", 30, 31, 16, 1),
            ("bx", 14),
        ]
        self.check(prog, bytes(vfp))

    def test_in_place_and_overlapping_source_differential(self) -> None:
        # ARM VMOVL reads the whole 64-bit source before writing the Q destination.
        # Vd == Vm (same D register) and Vd == Vm+1 (source in upper half of Q) are legal.
        vfp = bytearray(256)
        vfp[16 * 8 : 16 * 8 + 8] = bytes.fromhex("0100020003000400")
        vfp[19 * 8 : 19 * 8 + 8] = bytes.fromhex("050006000700f8ff")
        prog = [
            ("neon_vmovl", 16, 16, 16, 1),  # q8 = widen d16 (u16) -> d16=[1,2], d17=[3,4]
            ("neon_vmovl", 20, 20, 16, 0),  # q10 = widen d20 (s16)
            ("neon_vmovl", 22, 23, 16, 0),  # q11 = widen d23 (source overlaps upper half)
            ("neon_vmovl", 16, 16, 8, 1),   # q8 = in-place widen 8x8 -> 8x16
            ("neon_vmovl", 24, 25, 32, 1),  # q12 = widen d25 (source overlaps upper half)
            ("bx", 14),
        ]
        self.check(prog, bytes(vfp))


class NeonVmovlInterpreterSemanticsTests(unittest.TestCase):
    def run_vmovl(self, prog, vfp):
        cpu = interpret.QsCpu()
        cpu.vfp[:] = vfp
        interpret.run(cpu, bytearray(ARENA), thumb.decode(thumb.encode(prog)))
        return bytes(cpu.vfp)

    def test_in_place_u16_widen_reads_full_source(self) -> None:
        vfp = bytearray(256)
        vfp[16 * 8 : 16 * 8 + 8] = bytes.fromhex("0100020003000400")
        out = self.run_vmovl([("neon_vmovl", 16, 16, 16, 1)], vfp)
        self.assertEqual(out[16 * 8 : 16 * 8 + 16],
                         bytes.fromhex("01000000020000000300000004000000"))

    def test_overlapping_upper_half_signed_widen(self) -> None:
        vfp = bytearray(256)
        vfp[19 * 8 : 19 * 8 + 8] = bytes.fromhex("050006000700f8ff")
        out = self.run_vmovl([("neon_vmovl", 18, 19, 16, 0)], vfp)
        self.assertEqual(out[18 * 8 : 18 * 8 + 16],
                         bytes.fromhex("050000000600000007000000f8ffffff"))

    def test_in_place_u32_widen(self) -> None:
        vfp = bytearray(256)
        vfp[16 * 8 : 16 * 8 + 8] = bytes.fromhex("78563412efcdab89")
        out = self.run_vmovl([("neon_vmovl", 16, 16, 32, 1)], vfp)
        self.assertEqual(out[16 * 8 : 16 * 8 + 16],
                         bytes.fromhex("7856341200000000efcdab8900000000"))
