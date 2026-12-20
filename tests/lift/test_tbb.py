"""TBB/TBH table-branch lifter tests.

Encodings were verified with clang --target=armv7-apple-ios -mthumb output
(UAL syntax requires `lsl #1` for TBH). Differential tests compare the
reference interpreter against compiled lifted C; table data lives in memory as
ordinary bytes/halfwords.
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
    (("tbb", 0, 1), [0xE8D0, 0xF001]),
    (("tbh", 2, 3), [0xE8D2, 0xF013]),
    (("tbb", 15, 0), [0xE8DF, 0xF000]),
    (("tbh", 15, 4), [0xE8DF, 0xF014]),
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


class TbbEncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_decode_fields_and_real_bytes(self) -> None:
        def decode_one(item):
            (instr,) = thumb.decode(thumb.encode([item]))
            return instr

        d = decode_one(("tbb", 0, 1))
        self.assertEqual((d["op"], d["rn"], d["rm"], d["size"]), ("tbb", 0, 1, 4))
        d = decode_one(("tbh", 2, 3))
        self.assertEqual((d["op"], d["rn"], d["rm"], d["size"]), ("tbh", 2, 3, 4))
        # Real main / entry bytes at 0xbd8fc8 and 0xbd9128: df e8 00 f0.
        for va in (0xbd8fc8, 0xbd9128):
            d = thumb.decode(bytes.fromhex("dfe800f0"), base_addr=va)
            self.assertEqual((d[0]["op"], d[0]["rn"], d[0]["rm"]),
                             ("tbb", 15, 0))

    def test_invalid_rm_pc_rejected(self) -> None:
        with self.assertRaises(AssertionError):
            thumb.encode([("tbb", 0, 15)])
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xE8D0, 0xF00F))


@unittest.skipUnless(CLANG is not None, "clang not available")
class TbbDifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, flags=(0, 0, 0, 0), mem_words=None):
        expected = interpreter_state(prog, regs, flags, mem_words)
        got = compiled_state(prog, regs, flags, mem_words)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")

    def test_tbb_pc_relative_table(self) -> None:
        # Layout: movs @0, nop @2, tbb @4 (PC=8, table at 8), table hw 0x0402
        # (entries 2 and 4 -> targets 0x0C and 0x10), nop @0xA, case0 @0xC,
        # b done @0xE, case1 @0x10, done @0x12.
        prog = [
            ("movs", 0, 0),
            ("nop",),
            ("tbb", 15, 0),
            ("lsls", 2, 0, 16),  # raw table bytes 02 04
            ("nop",),
            ("adds_imm8", 1, 0x11),
            ("b_uncond", "done"),
            ("adds_imm8", 1, 0x22),
            ("label", "done"),
            ("bx", 14),
        ]
        self.check(prog, regs={0: 0, 1: 0})
        self.check(prog, regs={0: 1, 1: 0})

    def test_tbh_pc_relative_table(self) -> None:
        # Layout: tbl halfwords 0x0002 and 0x0004 at 0x08/0x0A.
        prog = [
            ("movs", 0, 0),
            ("nop",),
            ("tbh", 15, 0),
            ("lsls", 2, 0, 0),  # table halfword 0x0002
            ("lsls", 4, 0, 0),  # table halfword 0x0004
            ("adds_imm8", 1, 0x33),
            ("b_uncond", "done"),
            ("adds_imm8", 1, 0x44),
            ("label", "done"),
            ("bx", 14),
        ]
        self.check(prog, regs={0: 0, 1: 0})
        self.check(prog, regs={0: 1, 1: 0})

    def test_tbh_unaligned_table_base(self) -> None:
        # The TBH table is placed directly after the 4-byte instruction, so
        # when TBH sits at 2 mod 4 the PC-relative base is not word aligned.
        # Layout: movs @0, nop @2, nop @4, tbh @6 (base 0xA), table halfwords
        # 0x0002/0x0004 at 0xA/0xC, cases at 0xE and 0x12.
        prog = [
            ("movs", 0, 0),
            ("nop",),
            ("nop",),
            ("tbh", 15, 0),
            ("lsls", 2, 0, 0),  # table halfword 0x0002 at 0xA
            ("lsls", 4, 0, 0),  # table halfword 0x0004 at 0xC
            ("adds_imm8", 1, 0x11),
            ("b_uncond", "done"),
            ("b_uncond", "done"),
            ("adds_imm8", 1, 0x22),
            ("label", "done"),
            ("bx", 14),
        ]
        self.check(prog, regs={0: 0, 1: 0})
        self.check(prog, regs={0: 1, 1: 0})

    def test_tbb_register_base_and_index(self) -> None:
        # Table lives at 0x200: byte 0 = 0, byte 1 = 2.
        prog = [
            ("tbb", 2, 3),
            ("adds_imm8", 1, 0x55),
            ("b_uncond", "done"),
            ("adds_imm8", 1, 0x66),
            ("label", "done"),
            ("bx", 14),
        ]
        words = {0x200: 0x00000200}
        self.check(prog, regs={1: 0, 2: 0x200, 3: 0}, mem_words=words)
        self.check(prog, regs={1: 0, 2: 0x200, 3: 1}, mem_words=words)


if __name__ == "__main__":
    unittest.main()
