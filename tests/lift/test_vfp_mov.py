"""VFP core-register move tests (VMOV single/lane/two-register forms).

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
    (("vmov_s_r", 0, 1), [0xEE00, 0x1A10]),
    (("vmov_r_s", 1, 0), [0xEE10, 0x1A10]),
    (("vmov_s_r", 5, 3), [0xEE02, 0x3A90]),
    (("vmov_r_s", 3, 5), [0xEE12, 0x3A90]),
    (("vmov_s_r", 31, 12), [0xEE0F, 0xCA90]),
    (("vmov_r_s", 12, 31), [0xEE1F, 0xCA90]),
    (("vmov_s_r", 0, 0), [0xEE00, 0x0A10]),
    (("vmov_r_s", 0, 0), [0xEE10, 0x0A10]),
    (("vmov_d_rr", 0, 1, 2), [0xEC42, 0x1B10]),
    (("vmov_rr_d", 1, 2, 0), [0xEC52, 0x1B10]),
    (("vmov_d_rr", 16, 3, 3), [0xEC43, 0x3B30]),
    (("vmov_d_rr", 0, 1, 0), [0xEC40, 0x1B10]),
    (("vmov_rr_d", 1, 0, 0), [0xEC50, 0x1B10]),
    (("vmov_d_rr", 1, 1, 2), [0xEC42, 0x1B11]),
    (("vmov_d_rr", 17, 1, 2), [0xEC42, 0x1B31]),
    (("vmov_d_rr", 31, 1, 2), [0xEC42, 0x1B3F]),
    (("vmov_d_lane_r", 0, 0, 1), [0xEE00, 0x1B10]),
    (("vmov_d_lane_r", 0, 1, 1), [0xEE20, 0x1B10]),
    (("vmov_r_d_lane", 1, 0, 0), [0xEE10, 0x1B10]),
    (("vmov_r_d_lane", 1, 0, 1), [0xEE30, 0x1B10]),
    (("vmov_d_lane_r", 1, 0, 1), [0xEE01, 0x1B10]),
    (("vmov_d_lane_r", 17, 0, 1), [0xEE01, 0x1B90]),
    (("vmov_d_lane_r", 17, 1, 1), [0xEE21, 0x1B90]),
    (("vmov_d_lane_r", 31, 1, 12), [0xEE2F, 0xCB90]),
    (("vmov_r_d_lane", 1, 1, 0), [0xEE11, 0x1B10]),
    (("vmov_r_d_lane", 1, 2, 1), [0xEE32, 0x1B10]),
    (("vmov_r_d_lane", 12, 31, 1), [0xEE3F, 0xCB90]),
    (("vmrs", 15), [0xEEF1, 0xFA10]),
    (("vmrs", 0), [0xEEF1, 0x0A10]),
    (("vmrs", 1), [0xEEF1, 0x1A10]),
    (("vmsr", 2), [0xEEE1, 0x2A10]),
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


class VfpMovEncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("vmov_s_r", 5, 3)]))[0]
        self.assertEqual((d["op"], d["sn"], d["rt"]), ("vmov_s_r", 5, 3))
        d = thumb.decode(thumb.encode([("vmov_r_s", 12, 31)]))[0]
        self.assertEqual((d["op"], d["sn"], d["rt"]), ("vmov_r_s", 31, 12))
        d = thumb.decode(thumb.encode([("vmov_d_rr", 17, 1, 2)]))[0]
        self.assertEqual((d["op"], d["vd"], d["rt"], d["rt2"]), ("vmov_d_rr", 17, 1, 2))
        d = thumb.decode(thumb.encode([("vmov_rr_d", 12, 3, 17)]))[0]
        self.assertEqual((d["op"], d["vd"], d["rt"], d["rt2"]), ("vmov_rr_d", 17, 12, 3))
        d = thumb.decode(thumb.encode([("vmov_d_lane_r", 31, 1, 12)]))[0]
        self.assertEqual((d["op"], d["vd"], d["index"], d["rt"]), ("vmov_d_lane_r", 31, 1, 12))
        d = thumb.decode(thumb.encode([("vmov_r_d_lane", 12, 31, 1)]))[0]
        self.assertEqual((d["op"], d["vd"], d["index"], d["rt"]), ("vmov_r_d_lane", 31, 1, 12))
        d = thumb.decode(bytes.fromhex("f1ee10fa"), base_addr=0xBDB082)[0]
        self.assertEqual((d["op"], d["rt"]), ("vmrs", 15))

    def test_real_bytes_decode(self) -> None:
        # Real bytes at 0xbda846: 43 ec 30 3b = vmov d16, r3, r3.
        d = thumb.decode(bytes.fromhex("43ec303b"), base_addr=0xBDA846)[0]
        self.assertEqual((d["op"], d["vd"], d["rt"], d["rt2"]),
                         ("vmov_d_rr", 16, 3, 3))

    def test_invalid_forms_rejected(self) -> None:
        with self.assertRaises(AssertionError):
            thumb.encode([("vmov_s_r", 32, 1)])
        with self.assertRaises(AssertionError):
            thumb.encode([("vmov_d_lane_r", 0, 2, 1)])
        with self.assertRaises(AssertionError):
            thumb.encode([("vmov_rr_d", 1, 2, 32)])


@unittest.skipUnless(CLANG is not None, "clang not available")
class VfpMovDifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, vfp_bytes=None):
        expected = interpreter_state(prog, regs=regs, vfp_bytes=vfp_bytes)
        got = compiled_state(prog, regs=regs, vfp_bytes=vfp_bytes)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")
        self.assertEqual(got[3], expected[3], "VFP divergence")

    def test_single_lane_and_pair_moves(self) -> None:
        regs = {1: 0x11223344, 2: 0xAABBCCDD, 3: 0xDEADBEEF, 12: 0x01020304}
        words = {
            0: 0x11111111, 1: 0x22222222,
            17: 0x33333333, 34: 0x44444444, 35: 0x55555555,
            39: 0x66666666,
        }
        prog = [
            ("vmov_s_r", 0, 1),
            ("vmov_s_r", 5, 12),
            ("vmov_r_s", 4, 5),
            ("vmov_d_rr", 16, 2, 3),
            ("vmov_rr_d", 6, 7, 16),
            ("vmov_d_lane_r", 17, 1, 12),
            ("vmov_r_d_lane", 8, 17, 1),
            ("vmov_r_d_lane", 9, 17, 0),
            ("vmov_s_r", 31, 3),
            ("vmov_r_s", 10, 31),
            ("bx", 14),
        ]
        self.check(prog, regs=regs, vfp_bytes=vfp_from_words(words))

    def test_fpscr_flag_transfers(self) -> None:
        regs = {0: 0xA0000000, 3: 0x30000000, 14: 0}
        prog = [
            ("vmsr", 0),
            ("vmrs", 1),
            ("vmrs", 15),
            ("vmrs", 2),
            ("vmsr", 3),
            ("vmrs", 4),
            ("bx", 14),
        ]
        self.check(prog, regs=regs)
        expected = interpreter_state(prog, regs=regs)
        got = compiled_state(prog, regs=regs)
        self.assertEqual(expected[0][1], 0xA0000000)
        self.assertEqual(expected[0][2], 0xA0000000)
        self.assertEqual(expected[0][4], 0x30000000)
        # vmsr writes FPSCR only; vmrs APSR_nzcv copies NZCV into APSR.
        self.assertEqual(expected[1], (1, 0, 1, 0))
        self.assertEqual(got[0], expected[0])
        self.assertEqual(got[1], expected[1])

    def test_fpscr_control_bits_roundtrip(self) -> None:
        ctrl = 0x01C00000  # FZ (bit 24) and RMode=3 (bits 23:22)
        regs = {0: ctrl, 1: 0, 2: ctrl | 0x08000000, 3: 0, 4: 0, 14: 0}
        prog = [
            ("vmsr", 0),
            ("vmrs", 1),
            ("vmsr", 2),
            ("vmrs", 3),
            ("vmsr", 4),
            ("vmrs", 5),
            ("bx", 14),
        ]
        expected = interpreter_state(prog, regs=regs)
        got = compiled_state(prog, regs=regs)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(expected[0][1], ctrl)
        self.assertEqual(expected[0][3], ctrl | 0x08000000)  # QC preserved
        self.assertEqual(expected[0][5], 0)  # cleared control/flags
        self.assertEqual(expected[1], (0, 0, 0, 0))
