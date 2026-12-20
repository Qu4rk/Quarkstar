"""NEON VMAX/VMAX.F32 tests."""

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
    (("neon_vmax_f32", 0, 18, 16, 0), [0xEF02, 0x0FA0]),
    (("neon_vmin_f32", 0, 18, 16, 0), [0xEF22, 0x0FA0]),
    (("neon_vmax_f32", 1, 2, 3, 0), [0xEF02, 0x1F03]),
    (("neon_vmin_f32", 0, 2, 4, 1), [0xEF22, 0x0F44]),
    (("neon_vmax_f32", 16, 18, 20, 1), [0xEF42, 0x0FE4]),
    (("neon_vmax_f32", 16, 17, 18, 0), [0xEF41, 0x0FA2]),
    (("neon_vmin_f32", 16, 17, 18, 0), [0xEF61, 0x0FA2]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


@unittest.skipUnless(CLANG is not None, "clang not available")
class NeonFMinMaxTests(unittest.TestCase):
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
        # Real bytes at 0xbf4b9a: 02 ef a0 0f = vmax.f32 d0, d18, d16.
        d = thumb.decode(bytes.fromhex("02efa00f"), base_addr=0xBF4B9A)[0]
        self.assertEqual(
            (d["op"], d["vd"], d["vn"], d["vm"], d["q"]),
            ("neon_vmax_f32", 0, 18, 16, 0),
        )

    def test_differential(self) -> None:
        vfp = bytearray(256)
        for i in range(256):
            vfp[i] = (i * 29 + 13) & 0xFF
        f = lambda x: struct.pack("<f", x)  # noqa: E731
        # d16 lanes: [1.5, -2.0, +0.0, NaN]
        vfp[16 * 8 : 16 * 8 + 16] = f(1.5) + f(-2.0) + f(0.0) + b"\x00\x00\xc0\x7f"
        # d18 lanes: [-3.0, 4.0, -0.0, 2.0]
        vfp[18 * 8 : 18 * 8 + 16] = f(-3.0) + f(4.0) + f(-0.0) + f(2.0)
        prog = [
            ("neon_vmax_f32", 0, 18, 16, 0),
            ("neon_vmin_f32", 1, 18, 16, 0),
            ("neon_vmax_f32", 0, 18, 16, 0),
            ("neon_vmin_f32", 2, 18, 16, 0),
            ("neon_vmax_f32", 4, 18, 16, 1),
            ("neon_vmin_f32", 6, 18, 16, 1),
            ("bx", 14),
        ]
        self.check(prog, bytes(vfp))
