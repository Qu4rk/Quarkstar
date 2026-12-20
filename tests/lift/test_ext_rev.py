"""Thumb-2 extend/add (SXT*/UXT*) and byte-reversal (REV*/RBIT) tests.

Encodings verified with clang --target=armv7-apple-ios -mthumb; differential
tests compare the reference interpreter against compiled lifted C.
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
    (("sxtab", 2, 2, 1), [0xFA42, 0xF281]),
    (("sxtah", 2, 2, 1), [0xFA02, 0xF281]),
    (("uxtab", 2, 2, 1), [0xFA52, 0xF281]),
    (("uxtah", 2, 2, 1), [0xFA12, 0xF281]),
    (("sxtab", 2, 14, 1), [0xFA4E, 0xF281]),
    (("sxtab", 5, 6, 7), [0xFA46, 0xF587]),
    (("uxtah", 5, 6, 7), [0xFA16, 0xF587]),
    (("sxtb16", 5, 7), [0xFA2F, 0xF587]),
    (("sxth", 2, 1), [0xFA0F, 0xF281]),
    (("sxtb", 2, 1), [0xFA4F, 0xF281]),
    (("uxth", 2, 1), [0xFA1F, 0xF281]),
    (("uxtb", 2, 1), [0xFA5F, 0xF281]),
    (("rev", 2, 1), [0xFA91, 0xF281]),
    (("rev16", 2, 1), [0xFA91, 0xF291]),
    (("rbit", 2, 1), [0xFA91, 0xF2A1]),
    (("rev", 5, 6), [0xFA96, 0xF586]),
    (("rev16", 5, 6), [0xFA96, 0xF596]),
    (("rbit", 5, 6), [0xFA96, 0xF5A6]),
    (("revsh", 5, 6), [0xFA96, 0xF5B6]),
    (("revsh", 2, 1), [0xFA91, 0xF2B1]),
]

ENCODINGS16 = [
    (("sxth_16", 2, 1), [0xB20A]),
    (("sxtb_16", 2, 1), [0xB24A]),
    (("uxth_16", 2, 1), [0xB28A]),
    (("uxtb_16", 2, 1), [0xB2CA]),
    (("rev_16", 2, 1), [0xBA0A]),
    (("rev16_16", 2, 1), [0xBA4A]),
    (("revsh_16", 2, 1), [0xBACA]),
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


class ExtRevEncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS + ENCODINGS16:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_decode_16bit_and_real_bytes(self) -> None:
        d = thumb.decode(thumb.encode([("uxtb_16", 2, 1)]))[0]
        self.assertEqual((d["op"], d["kind"], d["rd"], d["rn"], d["rm"], d["size"]),
                         ("ext", "uxtb", 2, 15, 1, 2))
        d = thumb.decode(thumb.encode([("revsh_16", 2, 1)]))[0]
        self.assertEqual((d["op"], d["kind"], d["rd"], d["rm"], d["size"]),
                         ("rev", "revsh", 2, 1, 2))
        # Real bytes at 0xbda43a: c0 b2 = uxtb r0, r0.
        d = thumb.decode(bytes.fromhex("c0b2"), base_addr=0xbda43a)[0]
        self.assertEqual((d["op"], d["kind"], d["rd"], d["rm"]),
                         ("ext", "uxtb", 0, 0))

    def test_decode_fields(self) -> None:
        def dec(item):
            return thumb.decode(thumb.encode([item]))[0]

        d = dec(("sxtab", 5, 6, 7))
        self.assertEqual((d["op"], d["kind"], d["rd"], d["rn"], d["rm"], d["size"]),
                         ("ext", "sxtab", 5, 6, 7, 4))
        d = dec(("sxtb", 2, 1))
        self.assertEqual((d["op"], d["kind"], d["rd"], d["rn"], d["rm"]),
                         ("ext", "sxtb", 2, 15, 1))
        d = dec(("sxtb16", 5, 7))
        self.assertEqual((d["op"], d["kind"], d["rd"], d["rn"], d["rm"]),
                         ("ext", "sxtb16", 5, 15, 7))
        d = dec(("rbit", 5, 6))
        self.assertEqual((d["op"], d["kind"], d["rd"], d["rm"]),
                         ("rev", "rbit", 5, 6))

    def test_invalid_forms_rejected(self) -> None:
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xFA40, 0xF28F))  # Rm = pc
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xFA22, 0xF281))  # sxtb16 with Rn != pc
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xFA96, 0xF586 + 1))  # mismatched Rm
        with self.assertRaises(AssertionError):
            thumb.encode([("sxtab", 5, 6, 15)])


@unittest.skipUnless(CLANG is not None, "clang not available")
class ExtRevDifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, flags=(0, 0, 0, 0), mem_words=None):
        expected = interpreter_state(prog, regs, flags, mem_words)
        got = compiled_state(prog, regs, flags, mem_words)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")

    def test_sxtab_sxtah(self) -> None:
        prog = [("sxtab", 2, 3, 1), ("sxtah", 4, 3, 1), ("bx", 14)]
        for v in (0x7F, 0x80, 0xFF, 0x1234, 0x8000, 0xFFFF, 0x12345678):
            self.check(prog, regs={1: v, 3: 0x1000, 2: 0, 4: 0}, flags=(1, 0, 1, 0))

    def test_uxtab_uxtah(self) -> None:
        prog = [("uxtab", 2, 3, 1), ("uxtah", 4, 3, 1), ("bx", 14)]
        for v in (0x7F, 0x80, 0xFF, 0x1234, 0x8000, 0xFFFF, 0x12345678):
            self.check(prog, regs={1: v, 3: 0xFFFFFFF0, 2: 0, 4: 0})

    def test_plain_extend_and_b16(self) -> None:
        prog = [
            ("sxtb", 2, 1), ("sxth", 4, 1), ("uxtb", 6, 1), ("uxth", 8, 1),
            ("sxtb16", 10, 1), ("uxtb16", 11, 1), ("bx", 14),
        ]
        for v in (0x00000000, 0x0000007F, 0x00000080, 0x0000807F,
                  0x00807F80, 0x1234ABCD, 0xFFFFFFFF):
            self.check(prog, regs={1: v}, flags=(0, 1, 0, 1))

    def test_rev_family(self) -> None:
        prog = [("rev", 2, 1), ("rev16", 4, 1), ("rbit", 6, 1), ("revsh", 8, 1), ("bx", 14)]
        for v in (0x00000000, 0x12345678, 0x80FF7F01, 0x8000FFFF, 0xFFFFFFFF, 0x0000FF80):
            self.check(prog, regs={1: v}, flags=(1, 1, 0, 1))

    def test_16bit_extend_and_rev(self) -> None:
        prog = [
            ("sxth_16", 0, 1), ("sxtb_16", 2, 1), ("uxth_16", 3, 1), ("uxtb_16", 4, 1),
            ("rev_16", 5, 1), ("rev16_16", 6, 1), ("revsh_16", 7, 1), ("bx", 14),
        ]
        for v in (0x00000000, 0x0000007F, 0x00000080, 0x0000807F,
                  0x12345678, 0x80FF7F01, 0xFFFFFFFF):
            self.check(prog, regs={1: v}, flags=(0, 1, 0, 1))


if __name__ == "__main__":
    unittest.main()
