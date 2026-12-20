"""NEON VBSL/VBIT/VBIF bitwise select tests."""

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
    (("neon_vbsl", 16, 10, 8, 1), [0xFF5A, 0x0158]),
    (("neon_vbsl", 0, 1, 2, 0), [0xFF11, 0x0112]),
    (("neon_vbsl", 0, 2, 4, 1), [0xFF12, 0x0154]),
    (("neon_vbsl", 16, 17, 18, 0), [0xFF51, 0x01B2]),
    (("neon_vbsl", 16, 8, 10, 1), [0xFF58, 0x015A]),
    (("neon_vbit", 16, 10, 8, 1), [0xFF6A, 0x0158]),
    (("neon_vbif", 16, 10, 8, 1), [0xFF7A, 0x0158]),
    (("neon_vbit", 0, 1, 2, 0), [0xFF21, 0x0112]),
    (("neon_vbif", 0, 1, 2, 0), [0xFF31, 0x0112]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


@unittest.skipUnless(CLANG is not None, "clang not available")
class NeonBslTests(unittest.TestCase):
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
        # Real bytes at 0xbfa436: 5a ff 58 01 = vbsl q8, q5, q4.
        d = thumb.decode(bytes.fromhex("5aff5801"), base_addr=0xBFA436)[0]
        self.assertEqual(
            (d["op"], d["vd"], d["vn"], d["vm"], d["q"]),
            ("neon_vbsl", 16, 10, 8, 1),
        )

    def test_invalid_forms(self) -> None:
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vbsl", 17, 16, 18, 1)])

    def test_differential(self) -> None:
        vfp = bytearray(256)
        for i in range(256):
            vfp[i] = (i * 41 + 9) & 0xFF
        vfp[16 * 8 : 16 * 8 + 16] = bytes(range(16))
        vfp[10 * 8 : 10 * 8 + 16] = bytes((i * 17 + 3) & 0xFF for i in range(16))
        vfp[8 * 8 : 8 * 8 + 16] = bytes((i * 73 + 5) & 0xFF for i in range(16))
        prog = [
            ("neon_vbsl", 16, 10, 8, 1),
            ("neon_vbit", 16, 8, 10, 1),
            ("neon_vbif", 16, 10, 8, 1),
            ("neon_vbsl", 0, 1, 2, 0),
            ("neon_vbit", 0, 2, 1, 0),
            ("neon_vbif", 2, 1, 2, 0),
            ("bx", 14),
        ]
        self.check(prog, bytes(vfp))
