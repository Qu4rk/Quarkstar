"""Thumb-2 exclusive load/store and barrier hint tests.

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
    (("ldrex", 1, 2), [0xE852, 0x1F00]),
    (("ldrex", 1, 2, 4), [0xE852, 0x1F01]),
    (("ldrex", 5, 6, 8), [0xE856, 0x5F02]),
    (("strex", 3, 1, 2), [0xE842, 0x1300]),
    (("strex", 7, 5, 6), [0xE846, 0x5700]),
    (("strex", 7, 5, 6, 8), [0xE846, 0x5702]),
    (("ldrexb", 1, 2), [0xE8D2, 0x1F4F]),
    (("strexb", 3, 1, 2), [0xE8C2, 0x1F43]),
    (("ldrexb", 5, 6), [0xE8D6, 0x5F4F]),
    (("strexb", 7, 5, 6), [0xE8C6, 0x5F47]),
    (("ldrexh", 1, 2), [0xE8D2, 0x1F5F]),
    (("strexh", 3, 1, 2), [0xE8C2, 0x1F53]),
    (("ldrexh", 5, 6), [0xE8D6, 0x5F5F]),
    (("strexh", 7, 5, 6), [0xE8C6, 0x5F57]),
    (("ldrexd", 1, 2, 3), [0xE8D3, 0x127F]),
    (("strexd", 4, 1, 2, 3), [0xE8C3, 0x1274]),
    (("ldrexd", 2, 3, 6), [0xE8D6, 0x237F]),
    (("strexd", 7, 2, 3, 6), [0xE8C6, 0x2377]),
    (("clrex",), [0xF3BF, 0x8F2F]),
    (("dmb",), [0xF3BF, 0x8F5F]),
    (("dmb", 11), [0xF3BF, 0x8F5B]),
    (("dsb",), [0xF3BF, 0x8F4F]),
    (("dsb", 11), [0xF3BF, 0x8F4B]),
    (("isb",), [0xF3BF, 0x8F6F]),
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


class AtomicEncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_decode_fields_real_bytes(self) -> None:
        # Raw instruction memory bytes are little-endian per halfword.
        d = thumb.decode(bytes.fromhex("52e8001f"), base_addr=0xbd98cc)[0]
        self.assertEqual((d["op"], d["rt"], d["rn"], d["imm"], d["size"]),
                         ("ldrex", 1, 2, 0, 4))
        d = thumb.decode(bytes.fromhex("46e80257"), base_addr=0)[0]
        self.assertEqual((d["op"], d["rd"], d["rt"], d["rn"], d["imm"]),
                         ("strex", 7, 5, 6, 8))
        d = thumb.decode(bytes.fromhex("d6e87f23"), base_addr=0)[0]
        self.assertEqual((d["op"], d["rt"], d["rt2"], d["rn"]),
                         ("ldrexd", 2, 3, 6))
        d = thumb.decode(bytes.fromhex("c6e87723"), base_addr=0)[0]
        self.assertEqual((d["op"], d["rd"], d["rt"], d["rt2"], d["rn"]),
                         ("strexd", 7, 2, 3, 6))
        d = thumb.decode(bytes.fromhex("d6e84f5f"), base_addr=0)[0]
        self.assertEqual((d["op"], d["rt"], d["rn"]), ("ldrexb", 5, 6))
        d = thumb.decode(bytes.fromhex("bff35b8f"), base_addr=0)[0]
        self.assertEqual((d["op"], d["option"]), ("dmb", 11))
        d = thumb.decode(bytes.fromhex("bff32f8f"), base_addr=0)[0]
        self.assertEqual(d["op"], "clrex")

    def test_invalid_forms_rejected(self) -> None:
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xE8D6, 0x1F60))  # bad size code
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xE8D6, 0x5F40))  # LDREXB low != F
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xE8C6, 0x5F45))  # STREXB status == Rt
        with self.assertRaises(AssertionError):
            thumb.encode([("strexd", 1, 1, 2, 0)])  # status == Rt


@unittest.skipUnless(CLANG is not None, "clang not available")
class AtomicDifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, flags=(0, 0, 0, 0), mem_words=None):
        expected = interpreter_state(prog, regs, flags, mem_words)
        got = compiled_state(prog, regs, flags, mem_words)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")

    def test_ldrex_strex_success_and_failure(self) -> None:
        # First STREX fails (no reservation); LDREX then STREX succeeds.
        prog = [
            ("strex", 5, 1, 0),
            ("ldrex", 3, 0),
            ("strex", 4, 1, 0),
            ("strex", 6, 1, 0),
            ("bx", 14),
        ]
        self.check(
            prog,
            regs={0: 0x100, 1: 0xCAFEBABE},
            mem_words={0x100: 0x11111111},
        )
        # Offset LDREX reads/STREX writes at rn + imm.
        prog2 = [("ldrex", 3, 0, 4), ("strex", 4, 1, 0, 4), ("bx", 14)]
        self.check(
            prog2,
            regs={0: 0x100, 1: 0x01020304},
            mem_words={0x100: 0xAAAAAAAA, 0x104: 0xBBBBBBBB},
        )

    def test_clrex_clears_reservation(self) -> None:
        prog = [("ldrex", 3, 0), ("clrex",), ("strex", 4, 1, 0), ("bx", 14)]
        self.check(prog, regs={0: 0x100, 1: 0x55AA55AA},
                   mem_words={0x100: 0x11111111})

    def test_byte_and_halfword_exclusives(self) -> None:
        prog = [
            ("ldrexb", 2, 0),
            ("strexb", 3, 1, 0),
            ("ldrexh", 4, 0),
            ("strexh", 5, 1, 0),
            ("bx", 14),
        ]
        self.check(prog, regs={0: 0x200, 1: 0x0000BEEF},
                   mem_words={0x200: 0x11223344})

    def test_doubleword_exclusives(self) -> None:
        prog = [
            ("ldrexd", 2, 3, 0),
            ("adds_imm8", 2, 1),
            ("strexd", 4, 2, 3, 0),
            ("bx", 14),
        ]
        self.check(prog, regs={0: 0x200},
                   mem_words={0x200: 0x11111111, 0x204: 0x22222222})

    def test_barriers_are_noops(self) -> None:
        prog = [("dmb",), ("dsb", 11), ("isb",), ("nop",), ("bx", 14)]
        self.check(prog, regs={0: 0x12345678}, flags=(1, 0, 1, 0))


if __name__ == "__main__":
    unittest.main()
