"""NEON VNEG/VABS (two-register miscellaneous) tests."""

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
    (("neon_vneg_f32", 9, 9, 32, 0), [0xFFB9, 0x9789]),
    (("neon_vneg_f32", 16, 17, 32, 0), [0xFFF9, 0x07A1]),
    (("neon_vneg_f32", 16, 18, 32, 1), [0xFFF9, 0x07E2]),
    (("neon_vabs_f32", 9, 9, 32, 0), [0xFFB9, 0x9709]),
    (("neon_vabs_f32", 16, 18, 32, 1), [0xFFF9, 0x0762]),
    (("neon_vneg_i", 9, 9, 32, 0), [0xFFB9, 0x9389]),
    (("neon_vneg_i", 9, 9, 16, 0), [0xFFB5, 0x9389]),
    (("neon_vneg_i", 9, 9, 8, 0), [0xFFB1, 0x9389]),
    (("neon_vabs_i", 9, 9, 32, 0), [0xFFB9, 0x9309]),
    (("neon_vabs_i", 16, 18, 16, 1), [0xFFF5, 0x0362]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


@unittest.skipUnless(CLANG is not None, "clang not available")
class NeonNegAbsTests(unittest.TestCase):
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
        # Real bytes at 0xbed978: b9 ff 89 97 = vneg.f32 d9, d9.
        d = thumb.decode(bytes.fromhex("b9ff8997"), base_addr=0xBED978)[0]
        self.assertEqual(
            (d["op"], d["vd"], d["vm"], d["bits"], d["q"]),
            ("neon_vneg_f32", 9, 9, 32, 0),
        )

    def test_invalid_forms(self) -> None:
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vneg_f32", 16, 17, 16, 0)])
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vneg_f32", 17, 16, 32, 1)])
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vneg_i", 0, 0, 64, 0)])

    def test_differential(self) -> None:
        vfp = bytearray(256)
        for i in range(256):
            vfp[i] = (i * 53 + 7) & 0xFF
        vfp[9 * 8 : 9 * 8 + 8] = bytes.fromhex("0000803f000080bf")  # +1.0, -1.0
        vfp[18 * 8 : 18 * 8 + 16] = bytes.fromhex(
            "0000803f000080bf0000807f000080ff"
        )
        vfp[20 * 8 : 20 * 8 + 8] = bytes.fromhex("80007f00ff80017f")
        vfp[28 * 8 : 28 * 8 + 16] = bytes.fromhex(
            "80007f0001fffe0080ff01027f800080"
        )
        prog = [
            ("neon_vneg_f32", 9, 9, 32, 0),
            ("neon_vabs_f32", 16, 18, 32, 1),
            ("neon_vneg_f32", 16, 18, 32, 1),
            ("neon_vneg_i", 0, 20, 8, 0),
            ("neon_vabs_i", 2, 20, 8, 0),
            ("neon_vneg_i", 4, 28, 16, 1),
            ("neon_vabs_i", 6, 28, 16, 1),
            ("neon_vneg_i", 8, 20, 32, 0),
            ("neon_vabs_i", 10, 20, 32, 0),
            ("bx", 14),
        ]
        self.check(prog, bytes(vfp))
        er, _, ev = self.interpreter_state(prog, bytes(vfp))
        _, _, gv = self.compiled_state(prog, bytes(vfp))
        want_neg = bytes.fromhex("000080bf0000803f")
        self.assertEqual(ev[9 * 8 : 9 * 8 + 8], want_neg)
        self.assertEqual(gv[9 * 8 : 9 * 8 + 8], want_neg)
        want_neg4 = bytes.fromhex("000080bf0000803f000080ff0000807f")
        self.assertEqual(ev[16 * 8 : 16 * 8 + 16], want_neg4)
        self.assertEqual(gv[16 * 8 : 16 * 8 + 16], want_neg4)
        del er
