"""CBZ/CBNZ (16-bit) and LDRD/STRD (Thumb-2 T1) lifter tests.

Encodings were verified with clang --target=armv7-apple-ios -mthumb output
(probe recorded in the progress log). Differential tests compare the reference
interpreter against compiled lifted C on registers, flags and memory checksum.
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

# (item, expected halfwords in instruction order) verified against clang.
ENCODINGS = [
    (("ldrd", 0, 1, 0, 8), [0xE9D0, 0x0102]),
    (("strd", 2, 3, 4, 16), [0xE9C4, 0x2304]),
    (("ldrd", 0, 1, 2, -8), [0xE952, 0x0102]),
    (("strd", 4, 5, 6, -4), [0xE946, 0x4501]),
    (("ldrd", 0, 1, 13, 8), [0xE9DD, 0x0102]),
    (("ldrd_pre", 0, 1, 2, 8), [0xE9F2, 0x0102]),
    (("ldrd_post", 0, 1, 2, 8), [0xE8F2, 0x0102]),
    (("strd_pre", 0, 1, 2, 8), [0xE9E2, 0x0102]),
    (("strd_post", 0, 1, 2, 8), [0xE8E2, 0x0102]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def interpreter_state(prog, regs=None, flags=(0, 0, 0, 0), mem_words=None):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    cpu = interpret.QsCpu()
    for k, v in (regs or {}).items():
        cpu.r[k] = v & 0xFFFFFFFF
    cpu.n, cpu.z, cpu.c, cpu.v = flags
    memory = bytearray(ARENA)
    for addr, val in (mem_words or {}).items():
        memory[addr : addr + 4] = (val & 0xFFFFFFFF).to_bytes(4, "little")
    interpret.run(cpu, memory, instrs)
    return (tuple(cpu.r), (cpu.n, cpu.z, cpu.c, cpu.v), fnv32(bytes(memory)))


def compiled_state(prog, regs=None, flags=(0, 0, 0, 0), mem_words=None):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    csrc = emit_c.emit_c_program(instrs, regs or {}, flags, mem_words or {}, ARENA)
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
    n, z, c, v = (int(x) for x in lines[1].split())
    cksum = int(lines[2], 16)
    return (regs_out, (n, z, c, v), cksum)


class Control64EncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_cbz_cbnz_encodings_and_decode(self) -> None:
        prog = [
            ("cbz", 4, "t"),
            ("nop",),
            ("label", "t"),
            ("cbnz", 0, "u"),
            ("nop",),
            ("label", "u"),
            ("bx", 14),
        ]
        data = thumb.encode(prog)
        hws = list(struct.unpack(f"<{len(data) // 2}H", data))
        self.assertEqual(hws, [0xB104, 0xBF00, 0xB900, 0xBF00, 0x4770])
        d = thumb.decode(data)
        self.assertEqual((d[0]["op"], d[0]["rn"], d[0]["target"], d[0]["size"]),
                         ("cbz", 4, 4, 2))
        self.assertEqual((d[2]["op"], d[2]["rn"], d[2]["target"]),
                         ("cbnz", 0, 8))
        # High immediate bit (i=1, imm5=5 -> imm=37) matches the real-binary
        # CBNZ r4 at 0xbd8f56 (bytes 2C BB).
        d = thumb.decode(bytes.fromhex("2cbb"), base_addr=0xbd8f56)
        self.assertEqual((d[0]["op"], d[0]["rn"], d[0]["target"], d[0]["size"]),
                         ("cbnz", 4, 0xbd8fa4, 2))
        # Immediate 32 sets the i bit (cbz r0 -> 0xB300; offset 64 bytes).
        d = thumb.decode(struct.pack("<H", 0xB300), base_addr=0x100)
        self.assertEqual((d[0]["op"], d[0]["rn"], d[0]["target"]),
                         ("cbz", 0, 0x104 + 64))

    def test_ldrd_strd_decode_fields(self) -> None:
        def decode_one(item):
            (instr,) = thumb.decode(thumb.encode([item]))
            return instr

        d = decode_one(("ldrd", 0, 1, 0, 8))
        self.assertEqual((d["op"], d["rt"], d["rt2"], d["rn"], d["imm"], d["size"]),
                         ("ldrd", 0, 1, 0, 8, 4))
        d = decode_one(("strd", 2, 3, 4, -16))
        self.assertEqual((d["op"], d["rt"], d["rt2"], d["rn"], d["imm"]),
                         ("strd", 2, 3, 4, -16))
        d = decode_one(("ldrd_pre", 6, 7, 1, 4))
        self.assertEqual((d["op"], d["imm"]), ("ldrd_pre", 4))
        d = decode_one(("strd_post", 8, 9, 10, 12))
        self.assertEqual((d["op"], d["imm"]), ("strd_post", 12))
        # Real-binary entry instruction at 0xbd90f8: e9d0 0102.
        d = thumb.decode(bytes.fromhex("d0e90201"), base_addr=0xbd90f8)
        self.assertEqual((d[0]["op"], d[0]["rt"], d[0]["rt2"], d[0]["rn"], d[0]["imm"]),
                         ("ldrd", 0, 1, 0, 8))

    def test_invalid_ldrd_strd_encodings_rejected(self) -> None:
        with self.assertRaises(AssertionError):
            thumb.encode([("ldrd", 1, 1, 0, 8)])
        with self.assertRaises(AssertionError):
            thumb.encode([("ldrd", 0, 1, 0, 6)])
        with self.assertRaises(AssertionError):
            thumb.encode([("ldrd", 0, 1, 0, 1024)])


@unittest.skipUnless(CLANG is not None, "clang not available")
class Control64DifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, flags=(0, 0, 0, 0), mem_words=None):
        expected = interpreter_state(prog, regs, flags, mem_words)
        got = compiled_state(prog, regs, flags, mem_words)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")

    def test_cbz_cbnz_taken_and_not_taken(self) -> None:
        prog = [
            ("cbz", 0, "after1"),
            ("adds_imm8", 1, 5),
            ("label", "after1"),
            ("cbnz", 0, "after2"),
            ("adds_imm8", 3, 7),
            ("label", "after2"),
            ("bx", 14),
        ]
        self.check(prog, regs={0: 0})
        self.check(prog, regs={0: 1})

    def test_ldrd_strd_offset_pre_post_and_negative(self) -> None:
        prog = [
            ("ldrd", 2, 3, 0, 8),
            ("strd", 4, 5, 0, -8),
            ("ldrd_pre", 6, 7, 1, 16),
            ("strd_post", 8, 9, 1, 4),
            ("ldrd_post", 10, 11, 1, -4),
            ("bx", 14),
        ]
        self.check(
            prog,
            regs={0: 0x100, 1: 0x300, 4: 0xAABBCCDD, 5: 0xEEFF0011,
                  8: 0x01020304, 9: 0x05060708},
            mem_words={
                0x108: 0x11223344, 0x10C: 0x55667788,
                0x310: 0xDEADBEEF, 0x314: 0xCAFEBABE,
                0x318: 0x0BADF00D, 0x31C: 0x12345678,
            },
        )

    def test_ldrd_strd_negative_pre_post(self) -> None:
        prog = [
            ("ldrd_pre", 0, 1, 2, -8),
            ("strd_post", 3, 4, 2, -8),
            ("bx", 14),
        ]
        self.check(
            prog,
            regs={2: 0x208, 3: 0x11111111, 4: 0x22222222},
            mem_words={0x200: 0x33334444, 0x204: 0x55556666,
                       0x208: 0x77778888, 0x20C: 0x9999AAAA},
        )


if __name__ == "__main__":
    unittest.main()
