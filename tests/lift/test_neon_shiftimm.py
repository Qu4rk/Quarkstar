"""NEON shift-by-immediate tests (VSHL/VSHR/VSRA/VSLI/VSRI)."""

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
    (("neon_vshl_i", 16, 16, 1, 32, 8), [0xEFE8, 0x0570]),
    (("neon_vshl_i", 5, 7, 0, 32, 8), [0xEFA8, 0x5517]),
    (("neon_vshl_i", 10, 14, 1, 32, 8), [0xEFA8, 0xA55E]),
    (("neon_vshl_i", 21, 23, 0, 32, 8), [0xEFE8, 0x5537]),
    (("neon_vshl_i", 0, 1, 0, 8, 1), [0xEF89, 0x0511]),
    (("neon_vshl_i", 0, 2, 1, 16, 3), [0xEF93, 0x0552]),
    (("neon_vshl_i", 0, 1, 0, 64, 5), [0xEF85, 0x0591]),
    (("neon_vshl_i", 0, 2, 1, 64, 0), [0xEF80, 0x05D2]),
    (("neon_vshl_i", 16, 16, 1, 32, 16), [0xEFF0, 0x0570]),
    (("neon_vshl_i", 0, 0, 0, 32, 31), [0xEFBF, 0x0510]),
    (("neon_vsli", 16, 17, 0, 32, 4), [0xFFE4, 0x0531]),
    (("neon_vsli", 0, 2, 1, 8, 2), [0xFF8A, 0x0552]),
    (("neon_vsli", 0, 1, 0, 64, 8), [0xFF88, 0x0591]),
    (("neon_vsli", 0, 2, 1, 64, 40), [0xFFA8, 0x05D2]),
    (("neon_vshr_s", 16, 16, 1, 32, 8), [0xEFF8, 0x0070]),
    (("neon_vshr_u", 16, 16, 1, 32, 8), [0xFFF8, 0x0070]),
    (("neon_vshr_s", 5, 7, 0, 32, 8), [0xEFB8, 0x5017]),
    (("neon_vshr_u", 21, 23, 0, 32, 8), [0xFFF8, 0x5037]),
    (("neon_vshr_s", 0, 2, 1, 8, 8), [0xEF88, 0x0052]),
    (("neon_vshr_u", 0, 2, 1, 16, 16), [0xFF90, 0x0052]),
    (("neon_vshr_s", 0, 1, 0, 64, 1), [0xEFBF, 0x0091]),
    (("neon_vshr_s", 0, 1, 0, 64, 63), [0xEF81, 0x0091]),
    (("neon_vshr_u", 0, 1, 0, 64, 64), [0xFF80, 0x0091]),
    (("neon_vsra_s", 0, 2, 1, 32, 8), [0xEFB8, 0x0152]),
    (("neon_vsra_u", 0, 2, 1, 32, 32), [0xFFA0, 0x0152]),
    (("neon_vsra_u", 0, 1, 0, 16, 5), [0xFF9B, 0x0111]),
    (("neon_vsra_s", 21, 23, 0, 32, 8), [0xEFF8, 0x5137]),
    (("neon_vsra_u", 0, 2, 1, 64, 8), [0xFFB8, 0x01D2]),
    (("neon_vsri", 0, 2, 1, 16, 3), [0xFF9D, 0x0452]),
    (("neon_vsri", 16, 18, 1, 32, 8), [0xFFF8, 0x0472]),
    (("neon_vsri", 10, 14, 1, 32, 8), [0xFFB8, 0xA45E]),
    (("neon_vsri", 0, 1, 0, 64, 8), [0xFFB8, 0x0491]),
    (("neon_vsri", 0, 2, 1, 64, 40), [0xFF98, 0x04D2]),
    (("neon_vsri", 0, 2, 1, 8, 7), [0xFF89, 0x0452]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


@unittest.skipUnless(CLANG is not None, "clang not available")
class NeonShiftImmTests(unittest.TestCase):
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
        # Real bytes at 0xc11b48: e8 ef 70 05 = vshl.i32 q8, q8, #8.
        d = thumb.decode(bytes.fromhex("e8ef7005"), base_addr=0xC11B48)[0]
        self.assertEqual(
            (d["op"], d["vd"], d["vn"], d["q"], d["width"], d["imm"]),
            ("neon_vshl_i", 16, 16, 1, 32, 8),
        )

    def test_invalid_forms(self) -> None:
        for item in [
            ("neon_vshl_i", 0, 1, 0, 32, 32),
            ("neon_vshr_s", 0, 1, 0, 8, 9),
            ("neon_vsli", 1, 0, 1, 16, 1),
            ("neon_vshl_i", 0, 1, 0, 24, 4),
        ]:
            with self.assertRaises(AssertionError):
                thumb.encode([item])

    def test_differential(self) -> None:
        vfp = bytearray(256)
        for i in range(256):
            vfp[i] = (i * 53 + 7) & 0xFF
        prog = [
            ("neon_vshl_i", 16, 16, 1, 32, 8),
            ("neon_vshr_s", 16, 16, 1, 32, 8),
            ("neon_vshr_u", 16, 16, 1, 32, 8),
            ("neon_vsra_s", 0, 2, 1, 32, 8),
            ("neon_vsra_u", 0, 2, 1, 16, 5),
            ("neon_vsli", 16, 17, 0, 32, 4),
            ("neon_vsri", 10, 14, 1, 32, 8),
            ("neon_vshl_i", 0, 1, 0, 64, 5),
            ("neon_vshr_s", 0, 1, 0, 64, 1),
            ("neon_vshr_u", 0, 1, 0, 64, 64),
            ("neon_vsra_u", 0, 2, 1, 64, 8),
            ("neon_vsli", 0, 2, 1, 64, 40),
            ("neon_vsri", 0, 2, 1, 64, 40),
            ("neon_vshr_s", 0, 2, 1, 8, 8),
            ("neon_vsli", 0, 2, 1, 8, 2),
            ("neon_vsri", 0, 2, 1, 16, 3),
            ("bx", 14),
        ]
        self.check(prog, bytes(vfp))
