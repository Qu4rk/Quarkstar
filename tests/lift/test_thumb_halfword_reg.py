"""Format-8 halfword register-offset load/store tests (STRH/LDRH)."""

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


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


@unittest.skipUnless(CLANG is not None, "clang not available")
class ThumbHalfwordRegTests(unittest.TestCase):
    def interpreter_state(self, prog, regs, mem_words):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        cpu = interpret.QsCpu()
        for k, v in regs.items():
            cpu.r[k] = v & 0xFFFFFFFF
        memory = bytearray(ARENA)
        for addr, val in mem_words.items():
            memory[addr : addr + 4] = (val & 0xFFFFFFFF).to_bytes(4, "little")
        interpret.run(cpu, memory, instrs)
        return tuple(cpu.r), fnv32(bytes(memory)), bytes(memory[0x100:0x110])

    def compiled_state(self, prog, regs, mem_words):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        csrc = emit_c.emit_c_program(instrs, regs, (0, 0, 0, 0), mem_words, ARENA)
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
        return regs_out, cksum

    def check(self, prog, regs, mem_words):
        er, ec, _ = self.interpreter_state(prog, regs, mem_words)
        gr, gc = self.compiled_state(prog, regs, mem_words)
        self.assertEqual(gr, er)
        self.assertEqual(gc, ec)

    def test_encodings_match_clang(self) -> None:
        rows = [
            (("strh_reg", 1, 4, 0), 0x5221),  # strh r1, [r4, r0]
            (("strh_reg", 0, 1, 2), 0x5288),
            (("ldrh_reg", 0, 1, 2), 0x5A88),
            (("ldrh_reg", 3, 4, 5), 0x5B63),
            (("ldrsb_reg", 0, 1, 2), 0x5688),
            (("ldrsh_reg", 0, 1, 2), 0x5E88),
        ]
        for item, hw in rows:
            data = thumb.encode([item])
            got = struct.unpack("<H", data)[0]
            self.assertEqual(got, hw, f"{item}")

    def test_real_bytes_decode(self) -> None:
        d = thumb.decode(bytes.fromhex("2152"), base_addr=0xBE637E)[0]
        self.assertEqual((d["op"], d["rd"], d["rb"], d["ro"]),
                         ("strh_reg", 1, 4, 0))

    def test_differential(self) -> None:
        regs = {0: 0x104, 1: 0xA1B2C3D4, 2: 0x4, 3: 0x0, 4: 0x100, 14: 0}
        mem = {0x104: 0x55667788}
        prog = [
            ("strh_reg", 1, 4, 0),
            ("ldrh_reg", 3, 4, 0),
            ("strh_reg", 3, 4, 2),
            ("ldrh_reg", 0, 4, 2),
            ("ldrsh_reg", 1, 4, 0),
            ("ldrsb_reg", 2, 4, 0),
            ("bx", 14),
        ]
        self.check(prog, regs, mem)
