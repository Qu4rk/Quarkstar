"""VFP load/store (VLDR/VSTR and VLM/VSTM multiple) tests.

Encodings verified with clang --target=armv7-apple-ios -mthumb; differential
tests compare the reference interpreter against compiled lifted C, including
the VFP register file and memory checksum.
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
    (("vldr_f32", 0, 1), [0xED91, 0x0A00]),
    (("vstr_f32", 0, 1), [0xED81, 0x0A00]),
    (("vldr_f32", 2, 1, 8), [0xED91, 0x1A02]),
    (("vstr_f32", 3, 1, -4), [0xED41, 0x1A01]),
    (("vldr_f64", 0, 1), [0xED91, 0x0B00]),
    (("vstr_f64", 1, 1, 8), [0xED81, 0x1B02]),
    (("vldr_f32", 5, 15, 16), [0xEDDF, 0x2A04]),
    (("vldmia", 1, 5, 32, 3), [0xECF1, 0x2A03]),
    (("vstmia", 2, 10, 32, 3), [0xECA2, 0x5A03]),
    (("vldmia", 3, 2, 64, 2), [0xECB3, 0x2B04]),
    (("vstmia", 4, 5, 64, 2), [0xECA4, 0x5B04]),
    (("vldmdb", 1, 0, 32, 3), [0xED31, 0x0A03]),
    (("vstmdb", 1, 0, 64, 2), [0xED21, 0x0B04]),
    (("vstmdb", 13, 0, 64, 2), [0xED2D, 0x0B04]),
    (("vldmia", 13, 0, 64, 2), [0xECBD, 0x0B04]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def vfp_words(vfp: bytes) -> tuple[int, ...]:
    return tuple(int.from_bytes(vfp[i * 4 : i * 4 + 4], "little") for i in range(len(vfp) // 4))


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
    return (tuple(cpu.r), (cpu.n, cpu.z, cpu.c, cpu.v), fnv32(bytes(memory)), vfp_words(bytes(cpu.vfp)))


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
            [CLANG, "-O2", "-ffp-contract=off", "-w", str(cpath), "-o", str(epath), "-lm"],
            check=True,
        )
        out = subprocess.run([str(epath)], check=True, capture_output=True, text=True).stdout
    lines = out.strip().splitlines()
    regs_out = tuple(int(x, 16) for x in lines[0].split())
    n, z, c, v = (int(x) for x in lines[1].split())
    cksum = int(lines[2], 16)
    vfp_out = tuple(int(x, 16) for x in lines[3].split())
    return (regs_out, (n, z, c, v), cksum, vfp_out)


class VfpMemEncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_decode_fields(self) -> None:
        def dec(item):
            return thumb.decode(thumb.encode([item]))[0]

        d = dec(("vldr_f32", 2, 1, -8))
        self.assertEqual((d["op"], d["vd"], d["rn"], d["imm"], d["size"]),
                         ("vldr_f32", 2, 1, -8, 4))
        d = dec(("vstr_f64", 1, 1, 8))
        self.assertEqual((d["op"], d["vd"], d["rn"], d["imm"], d["size"]),
                         ("vstr_f64", 1, 1, 8, 4))
        d = dec(("vldmia", 1, 5, 32, 3))
        self.assertEqual((d["op"], d["mode"], d["vd"], d["rn"], d["elem"], d["count"], d["wback"]),
                         ("vldm", "ia", 5, 1, 4, 3, True))
        d = dec(("vstmdb", 1, 0, 64, 2))
        self.assertEqual((d["op"], d["mode"], d["vd"], d["rn"], d["elem"], d["count"], d["wback"]),
                         ("vstm", "db", 0, 1, 8, 2, True))
        d = dec(("vldmia", 13, 0, 64, 2))
        self.assertEqual((d["op"], d["mode"], d["vd"], d["rn"], d["elem"], d["count"], d["wback"]),
                         ("vldm", "ia", 0, 13, 8, 2, True))

    def test_real_bytes_decode(self) -> None:
        # Real bytes at 0xbda7b0: 91 ed 00 0a = vldr s0, [r1].
        d = thumb.decode(bytes.fromhex("91ed000a"), base_addr=0xBDA7B0)[0]
        self.assertEqual((d["op"], d["vd"], d["rn"], d["imm"], d["addr"]),
                         ("vldr_f32", 0, 1, 0, 0xBDA7B0))

    def test_d16_to_d31_supported(self) -> None:
        d = thumb.decode(struct.pack("<2H", 0xEDD1, 0x0B00))[0]
        self.assertEqual((d["op"], d["vd"], d["rn"]), ("vldr_f64", 16, 1))
        prog = [("vldr_f64", 18, 1, 8)]
        self.assertEqual(thumb.decode(thumb.encode(prog))[0]["vd"], 18)

    def test_invalid_forms_rejected(self) -> None:
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xECB3, 0x2B03))  # odd double list count
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xEC33, 0x0A03))  # invalid multiple mode
        with self.assertRaises(AssertionError):
            thumb.encode([("vldr_f64", 32, 1)])
        with self.assertRaises(AssertionError):
            thumb.encode([("vldmia", 1, 30, 32, 3)])


@unittest.skipUnless(CLANG is not None, "clang not available")
class VfpMemDifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, flags=(0, 0, 0, 0), mem_words=None, vfp_bytes=None):
        expected = interpreter_state(prog, regs, flags, mem_words, vfp_bytes)
        got = compiled_state(prog, regs, flags, mem_words, vfp_bytes)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")
        self.assertEqual(got[3], expected[3], "VFP divergence")

    def test_vldr_vstr_single_and_double(self) -> None:
        vfp = bytes([(i * 7 + 3) & 0xFF for i in range(256)])
        mem = {
            0x100: 0x3F800000,
            0x104: 0x40000000,
            0x1F8: 0x11223344,
            0x1FC: 0x55667788,
            0x200: 0x400921FB,
            0x204: 0x54442D18,
        }
        prog = [
            ("vldr_f32", 2, 1),
            ("vstr_f32", 3, 1, 4),
            ("vldr_f64", 1, 2),
            ("vstr_f64", 2, 2, -8),
            ("bx", 14),
        ]
        self.check(prog, regs={1: 0x100, 2: 0x200}, mem_words=mem, vfp_bytes=vfp)

    def test_vldr_pc_literal(self) -> None:
        vfp = bytes([(i * 5 + 1) & 0xFF for i in range(256)])
        # VLDR at 0: Align(0 + 4, 4) + 4 = 8.
        prog = [("vldr_f32", 3, 15, 4), ("bx", 14)]
        self.check(prog, mem_words={8: 0xDEADBEEF}, vfp_bytes=vfp)

    def test_vldm_vstm_ia_db_writeback(self) -> None:
        vfp = bytes([(i * 11 + 5) & 0xFF for i in range(256)])
        mem = {
            0x400: 0x01020304,
            0x404: 0x05060708,
            0x408: 0x090A0B0C,
            0x5F0: 0x11121314,
            0x5F4: 0x21222324,
            0x5F8: 0x31323334,
            0x5FC: 0x41424344,
        }
        prog = [
            ("vldmia", 0, 2, 32, 3),
            ("vstmia", 1, 5, 32, 2),
            ("vldmdb", 2, 4, 64, 2),
            ("vstmdb", 3, 0, 64, 2),
            ("bx", 14),
        ]
        self.check(prog, regs={0: 0x400, 1: 0x500, 2: 0x600, 3: 0x700},
                   mem_words=mem, vfp_bytes=vfp)

    def test_vldm_vstm_without_writeback(self) -> None:
        vfp = bytes([(i * 3 + 9) & 0xFF for i in range(256)])
        mem = {0x410: 0xA1B2C3D4, 0x414: 0xE5F60718}
        prog = [
            ("vldmia", 0, 2, 32, 2, False),
            ("vstmdb", 1, 0, 32, 2, False),
            ("bx", 14),
        ]
        self.check(prog, regs={0: 0x410, 1: 0x600}, mem_words=mem, vfp_bytes=vfp)

    def test_vpush_vpop_alias(self) -> None:
        vfp = bytes([(i * 13 + 7) & 0xFF for i in range(256)])
        prog = [
            ("vstmdb", 13, 0, 64, 2),
            ("vldmia", 13, 2, 64, 2),
            ("bx", 14),
        ]
        self.check(prog, regs={13: 0x800}, vfp_bytes=vfp)
