"""NEON halving/saturating/min-max/qdmulh/qneg/qabs lifter tests.

Encodings verified with clang --target=armv7-apple-ios -mthumb; differential
tests compare the reference interpreter against compiled lifted C over the full
256-byte VFP/NEON register file. Synthetic fixtures only.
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
    (("neon_vhadd_i", 0, 1, 2, 8, 0, 0), [0xEF01, 0x0002]),
    (("neon_vhadd_i", 0, 1, 2, 8, 1, 0), [0xFF01, 0x0002]),
    (("neon_vhadd_i", 0, 1, 2, 16, 0, 0), [0xEF11, 0x0002]),
    (("neon_vhadd_i", 0, 1, 2, 32, 0, 0), [0xEF21, 0x0002]),
    (("neon_vhsub_i", 0, 1, 2, 8, 0, 0), [0xEF01, 0x0202]),
    (("neon_vhsub_i", 0, 2, 4, 16, 1, 1), [0xFF12, 0x0244]),
    (("neon_vqadd_i", 0, 1, 2, 8, 0, 0), [0xEF01, 0x0012]),
    (("neon_vqadd_i", 3, 4, 5, 8, 1, 0), [0xFF04, 0x3015]),
    (("neon_vqadd_i", 0, 1, 2, 16, 0, 0), [0xEF11, 0x0012]),
    (("neon_vqadd_i", 0, 2, 4, 32, 1, 1), [0xFF22, 0x0054]),
    (("neon_vqadd_i", 0, 1, 2, 64, 0, 0), [0xEF31, 0x0012]),
    (("neon_vqadd_i", 0, 2, 4, 64, 1, 1), [0xFF32, 0x0054]),
    (("neon_vqsub_i", 0, 1, 2, 8, 0, 0), [0xEF01, 0x0212]),
    (("neon_vqsub_i", 0, 1, 2, 64, 1, 0), [0xFF31, 0x0212]),
    (("neon_vmax_i", 0, 1, 2, 8, 0, 0), [0xEF01, 0x0602]),
    (("neon_vmax_i", 0, 1, 2, 16, 1, 0), [0xFF11, 0x0602]),
    (("neon_vmin_i", 0, 1, 2, 32, 0, 0), [0xEF21, 0x0612]),
    (("neon_vmin_i", 3, 4, 5, 8, 1, 0), [0xFF04, 0x3615]),
    (("neon_vqdmulh", 0, 1, 2, 16, 0), [0xEF11, 0x0B02]),
    (("neon_vqdmulh", 0, 1, 2, 32, 0), [0xEF21, 0x0B02]),
    (("neon_vqrdmulh", 0, 1, 2, 16, 0), [0xFF11, 0x0B02]),
    (("neon_vqrdmulh", 0, 1, 2, 32, 0), [0xFF21, 0x0B02]),
    (("neon_vqneg_i", 0, 1, 8, 0), [0xFFB0, 0x0781]),
    (("neon_vqneg_i", 0, 1, 16, 0), [0xFFB4, 0x0781]),
    (("neon_vqneg_i", 0, 1, 32, 0), [0xFFB8, 0x0781]),
    (("neon_vqabs_i", 0, 1, 8, 0), [0xFFB0, 0x0701]),
    (("neon_vqabs_i", 0, 1, 16, 0), [0xFFB4, 0x0701]),
    (("neon_vqabs_i", 0, 1, 32, 0), [0xFFB8, 0x0701]),
    (("neon_vqabs_i", 0, 4, 8, 1), [0xFFB0, 0x0744]),
    (("neon_vqneg_i", 4, 8, 16, 1), [0xFFB4, 0x47C8]),
    (("neon_vqdmulh_scalar", 28, 2, 0, 0, 1, 16), [0xFFD2, 0xCC40]),
    (("neon_vqdmulh_scalar", 28, 2, 1, 0, 1, 32), [0xFFE2, 0xCC41]),
    (("neon_vqrdmulh_scalar", 28, 2, 0, 1, 1, 16), [0xFFD2, 0xCD48]),
    (("neon_vqrdmulh_scalar", 4, 6, 4, 1, 1, 32), [0xFFA6, 0x4D64]),
    (("neon_vqdmulh_scalar", 3, 4, 5, 2, 0, 16), [0xEF94, 0x3C65]),
    (("neon_vqdmulh_scalar", 5, 6, 7, 1, 0, 32), [0xEFA6, 0x5C67]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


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
    return (tuple(cpu.r), (cpu.n, cpu.z, cpu.c, cpu.v), fnv32(bytes(memory)),
            vfp_words(bytes(cpu.vfp)))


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


def run_interp(prog, vfp: bytes) -> interpret.QsCpu:
    instrs = thumb.decode(thumb.encode(prog))
    cpu = interpret.QsCpu()
    cpu.vfp[:] = vfp
    interpret.run(cpu, bytearray(ARENA), instrs)
    return cpu


class NeonSatEncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("neon_vqsub_i", 0, 1, 2, 64, 1, 0)]))[0]
        self.assertEqual((d["op"], d["vd"], d["vn"], d["vm"], d["bits"],
                          d["unsigned"], d["q"]),
                         ("neon_vqsub_i", 0, 1, 2, 64, True, 0))
        d = thumb.decode(thumb.encode([("neon_vmax_i", 0, 1, 2, 16, 1, 0)]))[0]
        self.assertEqual((d["op"], d["unsigned"], d["bits"]),
                         ("neon_vmax_i", True, 16))
        d = thumb.decode(thumb.encode([("neon_vqdmulh", 0, 1, 2, 32, 0)]))[0]
        self.assertEqual((d["op"], d["bits"], d["q"]),
                         ("neon_vqdmulh", 32, 0))
        d = thumb.decode(thumb.encode([("neon_vqrdmulh_scalar", 4, 6, 4, 1, 1, 32)]))[0]
        self.assertEqual((d["op"], d["vd"], d["vn"], d["vm"], d["lane"], d["q"], d["bits"]),
                         ("neon_vqrdmulh_scalar", 4, 6, 4, 1, 1, 32))
        d = thumb.decode(thumb.encode([("neon_vqneg_i", 4, 8, 16, 1)]))[0]
        self.assertEqual((d["op"], d["vd"], d["vm"], d["bits"], d["q"]),
                         ("neon_vqneg_i", 4, 8, 16, 1))

    def test_invalid_forms_rejected(self) -> None:
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vmax_i", 0, 1, 2, 64, 0, 0)])
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vhadd_i", 0, 1, 2, 64, 0, 0)])
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vqdmulh", 0, 1, 2, 8, 0)])
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vqneg_i", 1, 2, 8, 1)])
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xEF01, 0x0B02))  # vqdmulh size 0
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xEF31, 0x0602))  # vmax size 3
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xFFB0, 0x1744))  # odd Q register

    def test_interpreter_saturation_and_q_flag(self) -> None:
        vfp = bytearray(256)
        vfp[0] = 0x7F
        vfp[8] = 0x01
        cpu = run_interp([("neon_vqadd_i", 2, 0, 1, 8, 0, 0), ("bx", 14)], bytes(vfp))
        self.assertEqual((cpu.vfp[16], cpu.q), (0x7F, 1))

        vfp = bytearray(256)
        vfp[0] = 0x01
        vfp[8] = 0x02
        cpu = run_interp([("neon_vqadd_i", 2, 0, 1, 8, 0, 0), ("bx", 14)], bytes(vfp))
        self.assertEqual((cpu.vfp[16], cpu.q), (0x03, 0))

        vfp = bytearray(256)
        vfp[0] = 0x7F
        vfp[8] = 0x02
        cpu = run_interp([("neon_vhadd_i", 2, 0, 1, 8, 0, 0), ("bx", 14)], bytes(vfp))
        self.assertEqual((cpu.vfp[16], cpu.q), (0x40, 0))

        vfp = bytearray(256)
        vfp[0:4] = bytes([0x80, 0x7F, 0xFF, 0x01])
        cpu = run_interp([("neon_vqneg_i", 1, 0, 8, 0), ("bx", 14)], bytes(vfp))
        self.assertEqual(bytes(cpu.vfp[8:12]), bytes([0x7F, 0x81, 0x01, 0xFF]))
        self.assertEqual(cpu.q, 1)
        cpu = run_interp([("neon_vqabs_i", 2, 0, 8, 0), ("bx", 14)], bytes(vfp))
        self.assertEqual(bytes(cpu.vfp[16:20]), bytes([0x7F, 0x7F, 0x01, 0x01]))
        self.assertEqual(cpu.q, 1)

        vfp = bytearray(256)
        struct.pack_into("<4h", vfp, 0, 32767, -32768, 16384, -16384)
        struct.pack_into("<4h", vfp, 4 * 8, 0, -32768, 0, 0)
        cpu = run_interp([("neon_vqdmulh_scalar", 6, 0, 4, 1, 0, 16), ("bx", 14)],
                         bytes(vfp))
        self.assertEqual(struct.unpack_from("<4h", cpu.vfp, 6 * 8),
                         (-32767, 32767, -16384, 16384))
        self.assertEqual(cpu.q, 1)

        vfp = bytearray(256)
        struct.pack_into("<4b", vfp, 0, -5, 7, -128, 100)
        struct.pack_into("<4b", vfp, 8, 3, -9, 127, -100)
        cpu = run_interp([("neon_vmax_i", 2, 0, 1, 8, 0, 0), ("bx", 14)], bytes(vfp))
        self.assertEqual(tuple(struct.unpack_from("<4b", cpu.vfp, 16)), (3, 7, 127, 100))
        cpu = run_interp([("neon_vmin_i", 2, 0, 1, 8, 1, 0), ("bx", 14)], bytes(vfp))
        self.assertEqual(bytes(cpu.vfp[16:20]), bytes([3, 7, 127, 100]))


@unittest.skipUnless(CLANG is not None, "clang not available")
class NeonSatDifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, flags=(0, 0, 0, 0), mem_words=None, vfp_bytes=None):
        expected = interpreter_state(prog, regs, flags, mem_words, vfp_bytes)
        got = compiled_state(prog, regs, flags, mem_words, vfp_bytes)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")
        self.assertEqual(got[3], expected[3], "VFP divergence")

    def test_halving_and_saturating(self) -> None:
        vfp = bytearray((i * 53 + 19) & 0xFF for i in range(256))
        struct.pack_into("<Q", vfp, 6 * 8, 0x7FFFFFFFFFFFFFFF)
        struct.pack_into("<Q", vfp, 7 * 8, 1)
        struct.pack_into("<Q", vfp, 8 * 8, 0x8000000000000000)
        struct.pack_into("<Q", vfp, 9 * 8, 0xFFFFFFFFFFFFFFFF)
        struct.pack_into("<Q", vfp, 10 * 8, 0xFFFFFFFFFFFFFFFF)
        struct.pack_into("<Q", vfp, 11 * 8, 1)
        struct.pack_into("<Q", vfp, 12 * 8, 0)
        struct.pack_into("<Q", vfp, 13 * 8, 1)
        prog = [
            ("neon_vqadd_i", 20, 6, 7, 64, 0, 0),
            ("neon_vqadd_i", 21, 8, 9, 64, 0, 0),
            ("neon_vqadd_i", 22, 10, 11, 64, 1, 0),
            ("neon_vqsub_i", 23, 12, 13, 64, 1, 0),
            ("neon_vqsub_i", 24, 6, 9, 64, 0, 0),
            ("neon_vqsub_i", 25, 8, 7, 64, 0, 0),
            ("neon_vhadd_i", 10, 0, 1, 8, 0, 0),
            ("neon_vhadd_i", 11, 0, 1, 16, 1, 0),
            ("neon_vhsub_i", 12, 0, 1, 32, 0, 0),
            ("neon_vhsub_i", 13, 0, 1, 8, 1, 0),
            ("neon_vqadd_i", 14, 0, 1, 8, 0, 0),
            ("neon_vqadd_i", 15, 0, 1, 16, 1, 0),
            ("neon_vqsub_i", 16, 0, 1, 32, 0, 0),
            ("neon_vqsub_i", 17, 0, 1, 8, 1, 0),
            ("neon_vqadd_i", 26, 0, 2, 8, 1, 1),
            ("neon_vqsub_i", 28, 0, 2, 16, 0, 1),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=bytes(vfp))

    def test_minmax_integer(self) -> None:
        vfp = bytes((i * 71 + 3) & 0xFF for i in range(256))
        prog = [
            ("neon_vmax_i", 10, 0, 1, 8, 0, 0),
            ("neon_vmin_i", 11, 0, 1, 8, 0, 0),
            ("neon_vmax_i", 12, 0, 1, 16, 1, 0),
            ("neon_vmin_i", 13, 0, 1, 16, 1, 0),
            ("neon_vmax_i", 14, 0, 1, 32, 0, 0),
            ("neon_vmin_i", 15, 0, 1, 32, 1, 0),
            ("neon_vmax_i", 26, 0, 2, 16, 0, 1),
            ("neon_vmin_i", 28, 0, 2, 32, 1, 1),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=vfp)

    def test_qdmulh_vector_and_scalar(self) -> None:
        vfp = bytearray(256)
        struct.pack_into("<4h", vfp, 0, 32767, -32768, 16384, -16384)
        struct.pack_into("<4h", vfp, 8, 32767, 32767, 16384, 16384)
        struct.pack_into("<ii", vfp, 16, 0x7FFFFFFF, -0x80000000)
        struct.pack_into("<ii", vfp, 24, 0x7FFFFFFF, 0x7FFFFFFF)
        struct.pack_into("<4h", vfp, 32, 0, -32768, 0x1234, -1234)
        struct.pack_into("<ii", vfp, 40, 0, 0x40000000)
        prog = [
            ("neon_vqdmulh", 10, 0, 1, 16, 0),
            ("neon_vqrdmulh", 11, 0, 1, 16, 0),
            ("neon_vqdmulh", 14, 0, 4, 16, 1),
            ("neon_vqrdmulh", 16, 0, 4, 16, 1),
            ("neon_vqdmulh", 12, 2, 3, 32, 0),
            ("neon_vqrdmulh", 13, 2, 3, 32, 0),
            ("neon_vqdmulh", 18, 2, 4, 32, 1),
            ("neon_vqrdmulh", 20, 2, 4, 32, 1),
            ("neon_vqdmulh_scalar", 22, 0, 4, 1, 0, 16),
            ("neon_vqrdmulh_scalar", 23, 0, 4, 2, 0, 16),
            ("neon_vqdmulh_scalar", 24, 2, 5, 1, 0, 32),
            ("neon_vqrdmulh_scalar", 25, 2, 5, 1, 0, 32),
            ("neon_vqdmulh_scalar", 26, 0, 4, 2, 1, 16),
            ("neon_vqrdmulh_scalar", 28, 2, 4, 0, 1, 32),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=bytes(vfp))

    def test_qnegabs(self) -> None:
        vfp = bytearray((i * 97 + 5) & 0xFF for i in range(256))
        vfp[0] = 0x80
        struct.pack_into("<h", vfp, 2, -32768)
        struct.pack_into("<i", vfp, 4, -0x80000000)
        prog = [
            ("neon_vqneg_i", 10, 0, 8, 0),
            ("neon_vqabs_i", 11, 0, 8, 0),
            ("neon_vqneg_i", 12, 0, 16, 0),
            ("neon_vqabs_i", 13, 0, 16, 0),
            ("neon_vqneg_i", 14, 0, 32, 0),
            ("neon_vqabs_i", 15, 0, 32, 0),
            ("neon_vqneg_i", 26, 0, 8, 1),
            ("neon_vqabs_i", 28, 0, 32, 1),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=bytes(vfp))


if __name__ == "__main__":
    unittest.main()
