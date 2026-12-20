"""Thumb-2 wide load/store multiple (LDMIA/LDMDB/STMIA/STMDB T2).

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
    (("ldm_w", 2, [2, 9], False, False), [0xE892, 0x0204]),      # ldm.w r2,{r2,r9}
    (("ldm_w", 5, [0, 1, 2], True, False), [0xE8B5, 0x0007]),    # ldm.w r5!,{r0-r2}
    (("ldm_w", 5, [0, 1, 2], True, True), [0xE935, 0x0007]),     # ldmdb r5!,{r0-r2}
    (("stm_w", 5, [0, 1, 2], True, False), [0xE8A5, 0x0007]),    # stm.w r5!,{r0-r2}
    (("stm_w", 5, [0, 1, 2], True, True), [0xE925, 0x0007]),     # stmdb r5!,{r0-r2}
    (("ldm_w", 5, [0, 1, 2], False, False), [0xE895, 0x0007]),   # ldm.w r5,{r0-r2}
    (("stm_w", 5, [0, 1, 2], False, False), [0xE885, 0x0007]),   # stm.w r5,{r0-r2}
    (("stm_w", 5, [0, 1, 2], False, True), [0xE905, 0x0007]),    # stmdb r5,{r0-r2}
    (("ldm_w", 5, [0, 1, 2], False, True), [0xE915, 0x0007]),    # ldmdb r5,{r0-r2}
    (("stm_w", 2, [2, 9], False, False), [0xE882, 0x0204]),      # stm.w r2,{r2,r9}
    (("stm_w", 5, [0, 1, 2, 14], False, True), [0xE905, 0x4007]),  # stmdb r5,{r0-r2,lr}
    (("ldm_w", 5, [0, 1, 2, 14], False, True), [0xE915, 0x4007]),  # ldmdb r5,{r0-r2,lr}
    (("ldm_w", 5, [0, 1, 2, 15], False, False), [0xE895, 0x8007]),  # ldm.w r5,{r0-r2,pc}
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


@unittest.skipUnless(CLANG is not None, "clang not available")
class Thumb2LdmTests(unittest.TestCase):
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
        return tuple(cpu.r), fnv32(bytes(memory))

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
        er, ec = self.interpreter_state(prog, regs, mem_words)
        gr, gc = self.compiled_state(prog, regs, mem_words)
        self.assertEqual(gr, er, "register divergence")
        self.assertEqual(gc, ec, "memory divergence")

    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_real_bytes_decode(self) -> None:
        # Real bytes at 0xbda916: 92 e8 04 02 = ldm.w r2, {r2, r9}.
        d = thumb.decode(bytes.fromhex("92e80402"), base_addr=0xBDA916)[0]
        self.assertEqual(
            (d["op"], d["rn"], d["regs"], d["wback"], d["db"]),
            ("ldm_w", 2, [2, 9], False, False),
        )

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("ldm_w", 5, [0, 1, 2, 15], False, False)]))[0]
        self.assertEqual((d["op"], d["rn"], d["regs"], d["wback"], d["db"]),
                         ("ldm_w", 5, [0, 1, 2, 15], False, False))
        d = thumb.decode(thumb.encode([("stm_w", 5, [0, 1, 2], True, True)]))[0]
        self.assertEqual((d["op"], d["rn"], d["regs"], d["wback"], d["db"]),
                         ("stm_w", 5, [0, 1, 2], True, True))

    def test_invalid_register_list(self) -> None:
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xE895, 0x0000))
        with self.assertRaises(AssertionError):
            thumb.encode([("ldm_w", 5, [], True, False)])

    def test_differential_ia_db_and_base_in_list(self) -> None:
        mem = {
            0x1000: 0x11111111,
            0x1004: 0x22222222,
            0x1008: 0x33333333,
            0x1014: 0xAAAAAAAA,
            0x1038: 0xBBBBBBBB,
        }
        prog = [
            ("stm_w", 5, [0, 1, 2], True, False),
            ("ldm_w", 6, [3, 4, 7], False, False),
            ("ldm_w", 8, [3, 4, 7], True, True),
            ("stm_w", 9, [3, 4, 7], True, True),
            ("stm_w", 10, [0, 1], False, True),
            ("ldm_w", 11, [2, 9], False, False),
            ("ldm_w", 2, [2, 12], False, False),
            ("stm_w", 12, [12, 2], False, False),
            ("stm_w", 2, [2, 12], False, False),
            ("bx", 14),
        ]
        regs = {
            0: 0xA0, 1: 0xA1, 2: 0xA2, 3: 0xB3, 4: 0xB4, 7: 0xB7,
            5: 0x1000, 6: 0x1000, 8: 0x100C, 9: 0x1020, 10: 0x1040,
            11: 0x1000, 12: 0x1050, 14: 0,
        }
        self.check(prog, regs, mem)

    def test_differential_db_no_writeback(self) -> None:
        mem = {0x2000: 0xCAFEBABE, 0x2004: 0xDEADBEEF}
        prog = [
            ("ldm_w", 3, [0, 1, 2], False, True),
            ("stm_w", 4, [0, 1, 2], False, True),
            ("bx", 14),
        ]
        regs = {0: 0x10, 1: 0x20, 2: 0x30, 3: 0x2008, 4: 0x2010, 14: 0}
        self.check(prog, regs, mem)

    def test_interpreter_pc_load(self) -> None:
        prog = [("ldm_w", 1, [0, 15], False, False), ("bx", 14)]
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        cpu = interpret.QsCpu()
        cpu.r[1] = 0x3000
        cpu.r[14] = 0
        memory = bytearray(ARENA)
        memory[0x3000:0x3004] = (0x12345678).to_bytes(4, "little")
        memory[0x3004:0x3008] = (4).to_bytes(4, "little")
        interpret.run(cpu, memory, instrs)
        self.assertEqual(cpu.r[0], 0x12345678)
        self.assertEqual(cpu.r[1], 0x3000)
        self.assertEqual(cpu.r[15], 0)
