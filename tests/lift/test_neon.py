"""NEON multiple single-element load/store and variable-register shift tests.

Encodings were verified with clang --target=armv7-apple-ios -mthumb (probe
output recorded in the progress log). Differential tests compare the reference
interpreter against compiled lifted C on registers, flags, memory checksum and
the 128-byte VFP register file.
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
    (("lsl_w", 1, 2, 3), [0xFA02, 0xF103]),
    (("lsls_w", 1, 2, 3), [0xFA12, 0xF103]),
    (("lsr_w", 1, 2, 3), [0xFA22, 0xF103]),
    (("lsrs_w", 1, 2, 3), [0xFA32, 0xF103]),
    (("asr_w", 1, 2, 3), [0xFA42, 0xF103]),
    (("asrs_w", 1, 2, 3), [0xFA52, 0xF103]),
    (("ror_w", 1, 2, 3), [0xFA62, 0xF103]),
    (("rors_w", 1, 2, 3), [0xFA72, 0xF103]),
    (("vld1_multi", 64, 0, 1, 4), [0xF924, 0x07CF]),
    (("vst1_multi", 64, 0, 1, 4), [0xF904, 0x07CF]),
    (("vld1_multi", 64, 0, 2, 4), [0xF924, 0x0ACF]),
    (("vst1_multi", 64, 0, 2, 4), [0xF904, 0x0ACF]),
    (("vld1_multi", 64, 0, 3, 4), [0xF924, 0x06CF]),
    (("vst1_multi", 64, 0, 3, 4), [0xF904, 0x06CF]),
    (("vld1_multi", 64, 0, 4, 4), [0xF924, 0x02CF]),
    (("vst1_multi", 64, 0, 4, 4), [0xF904, 0x02CF]),
    (("vld1_multi", 8, 0, 1, 4), [0xF924, 0x070F]),
    (("vst1_multi", 8, 0, 1, 4), [0xF904, 0x070F]),
    (("vld1_multi", 16, 0, 1, 4), [0xF924, 0x074F]),
    (("vst1_multi", 16, 0, 1, 4), [0xF904, 0x074F]),
    (("vld1_multi", 32, 0, 1, 4), [0xF924, 0x078F]),
    (("vst1_multi", 32, 0, 1, 4), [0xF904, 0x078F]),
    (("vst1_multi", 8, 0, 4, 4), [0xF904, 0x020F]),
    (("vst1_multi", 16, 0, 4, 4), [0xF904, 0x024F]),
    (("vst1_multi", 32, 0, 4, 4), [0xF904, 0x028F]),
    (("vld1_multi", 64, 0, 1, 4, 5), [0xF924, 0x07C5]),
    (("vst1_multi", 64, 0, 1, 4, 5), [0xF904, 0x07C5]),
    (("vld1_multi", 64, 0, 4, 4, 2), [0xF924, 0x02C2]),
    (("vst1_multi", 64, 0, 4, 4, 2), [0xF904, 0x02C2]),
    (("vld1_multi", 64, 8, 4, 4, 2), [0xF924, 0x82C2]),
    (("vst1_multi", 64, 8, 4, 4, 2), [0xF904, 0x82C2]),
    (("vld1_multi", 64, 3, 1, 2), [0xF922, 0x37CF]),
    (("vst1_multi", 64, 3, 1, 2), [0xF902, 0x37CF]),
    (("vld1_multi", 64, 16, 1, 4), [0xF964, 0x07CF]),
    (("vst1_multi", 64, 16, 1, 4), [0xF944, 0x07CF]),
    (("vld1_multi", 64, 16, 4, 4), [0xF964, 0x02CF]),
    (("vst1_multi", 64, 16, 4, 4), [0xF944, 0x02CF]),
    (("vld1_multi", 64, 0, 4, 4, 0, 2), [0xF924, 0x02E0]),
    (("vst1_multi", 64, 8, 4, 4, 0, 2), [0xF904, 0x82E0]),
    (("vld1_multi", 64, 0, 4, 4, 0, 3), [0xF924, 0x02F0]),
    (("vst1_multi", 64, 8, 4, 4, 0, 3), [0xF904, 0x82F0]),
    (("vld1_multi", 64, 8, 4, 4, 2, 2), [0xF924, 0x82E2]),
    (("vst1_multi", 64, 8, 4, 4, 2, 2), [0xF904, 0x82E2]),
    (("vst1_multi", 64, 8, 4, 4, 2, 3), [0xF904, 0x82F2]),
    # Real-binary post-index (Rm=13, align=128-bit) and offset (Rm=15) forms.
    (("vst1_multi", 64, 8, 4, 4, 13, 2), [0xF904, 0x82ED]),
    (("vst1_multi", 64, 12, 4, 4, 15, 2), [0xF904, 0xC2EF]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def _vfp_bytes(vfp_words) -> bytes:
    buf = bytearray(256)
    for idx, val in vfp_words or []:
        struct.pack_into("<I", buf, idx * 4, val & 0xFFFFFFFF)
    return bytes(buf)


def interpreter_state(prog, regs=None, flags=(0, 0, 0, 0), mem_words=None, vfp_words=None):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    cpu = interpret.QsCpu()
    for k, v in (regs or {}).items():
        cpu.r[k] = v & 0xFFFFFFFF
    cpu.n, cpu.z, cpu.c, cpu.v = flags
    cpu.vfp[:] = _vfp_bytes(vfp_words)
    memory = bytearray(ARENA)
    for addr, val in (mem_words or {}).items():
        memory[addr : addr + 4] = (val & 0xFFFFFFFF).to_bytes(4, "little")
    interpret.run(cpu, memory, instrs)
    vfp_out = tuple(struct.unpack_from("<64I", cpu.vfp, 0))
    return (tuple(cpu.r), (cpu.n, cpu.z, cpu.c, cpu.v), fnv32(bytes(memory)), vfp_out)


def compiled_state(prog, regs=None, flags=(0, 0, 0, 0), mem_words=None, vfp_words=None):
    data = thumb.encode(prog)
    instrs = thumb.decode(data)
    csrc = emit_c.emit_c_program(
        instrs, regs or {}, flags, mem_words or {}, ARENA, _vfp_bytes(vfp_words)
    )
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


class NeonEncodingDecodeTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_variable_shift_decode_fields(self) -> None:
        (d,) = thumb.decode(thumb.encode([("lsrs_w", 5, 1, 2)]))
        self.assertEqual(
            (d["op"], d["shift_type"], d["s"], d["rd"], d["rn"], d["rm"], d["size"]),
            ("shift_reg", 1, 1, 5, 1, 2, 4),
        )
        for name, st, s in (
            ("lsl_w", 0, 0), ("lsls_w", 0, 1),
            ("lsr_w", 1, 0), ("lsrs_w", 1, 1),
            ("asr_w", 2, 0), ("asrs_w", 2, 1),
            ("ror_w", 3, 0), ("rors_w", 3, 1),
        ):
            (d,) = thumb.decode(thumb.encode([(name, 7, 15, 14)]))
            self.assertEqual(
                (d["op"], d["shift_type"], d["s"], d["rd"], d["rn"], d["rm"]),
                ("shift_reg", st, s, 7, 15, 14),
            )

    def test_neon_decode_fields(self) -> None:
        (d,) = thumb.decode(thumb.encode([("vld1_multi", 64, 8, 4, 4, 13, 2)]))
        self.assertEqual(
            (d["op"], d["elem_size"], d["vd"], d["count"], d["rn"], d["rm"],
             d["align"], d["wback"], d["register_index"], d["size"]),
            ("vld1_multi", 64, 8, 4, 4, 13, 2, True, False, 4),
        )
        (d,) = thumb.decode(thumb.encode([("vst1_multi", 64, 8, 4, 4, 2)]))
        self.assertEqual(
            (d["op"], d["vd"], d["count"], d["rn"], d["rm"], d["wback"], d["register_index"]),
            ("vst1_multi", 8, 4, 4, 2, True, True),
        )
        for size in (8, 16, 32, 64):
            for vd, count in ((0, 1), (8, 2), (16, 3), (28, 4)):
                (d,) = thumb.decode(thumb.encode([("vld1_multi", size, vd, count, 4)]))
                self.assertEqual(
                    (d["op"], d["elem_size"], d["vd"], d["count"], d["rn"], d["rm"],
                     d["wback"], d["register_index"]),
                    ("vld1_multi", size, vd, count, 4, 15, False, False),
                )

    def test_real_binary_neon_bytes_decode(self) -> None:
        # 0xbd8f12: vst1.64 {d8,d9,d10,d11}, [r4], ... (Rm=13 immediate form)
        (d,) = thumb.decode(bytes.fromhex("04f9ed82"), base_addr=0xBD8F12)
        self.assertEqual(
            (d["op"], d["elem_size"], d["vd"], d["count"], d["rn"], d["rm"],
             d["align"], d["wback"], d["register_index"], d["addr"]),
            ("vst1_multi", 64, 8, 4, 4, 13, 2, True, False, 0xBD8F12),
        )
        # 0xbd8f16: vst1.64 {d12,d13,d14,d15}, [r4] (Rm=15 offset form)
        (d,) = thumb.decode(bytes.fromhex("04f9efc2"), base_addr=0xBD8F16)
        self.assertEqual(
            (d["op"], d["elem_size"], d["vd"], d["count"], d["rn"], d["rm"],
             d["align"], d["wback"], d["register_index"], d["addr"]),
            ("vst1_multi", 64, 12, 4, 4, 15, 2, False, False, 0xBD8F16),
        )

    def test_neon_encoder_range_checks(self) -> None:
        with self.assertRaises(AssertionError):
            thumb.encode([("vst1_multi", 64, 29, 4, 4)])  # d29..d32 invalid
        with self.assertRaises(AssertionError):
            thumb.encode([("vst1_multi", 64, 0, 4, 15)])  # base pc invalid
        with self.assertRaises(AssertionError):
            thumb.encode([("vld1_multi", 64, 0, 2, 4, 15, 3)])  # 256-bit needs 4 regs


@unittest.skipUnless(CLANG is not None, "clang not available")
class NeonDifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, flags=(0, 0, 0, 0), mem_words=None, vfp_words=None):
        expected = interpreter_state(prog, regs, flags, mem_words, vfp_words)
        got = compiled_state(prog, regs, flags, mem_words, vfp_words)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")
        self.assertEqual(got[3], expected[3], "VFP divergence")

    def test_vst1_vld1_multi_roundtrip_with_writeback(self) -> None:
        vfp_words = [(idx, 0x10203000 + idx) for idx in range(16, 32)]
        vfp_words[16 - 16] = (16, 0x11223344)
        vfp_words[31 - 16] = (31, 0xC3D2E1F0)
        prog = [
            ("mov_hi", 5, 4),                     # r5 = base for the reload
            ("vst1_multi", 64, 8, 4, 4, 13, 2),   # [r4..r4+31] = d8-d11, r4 += 32
            ("vst1_multi", 64, 12, 4, 4, 15, 2),  # [r4..r4+31] = d12-d15, no wb
            ("vld1_multi", 64, 8, 4, 5),          # d8-d11 = memory at r5
            ("ldr_wide", 0, 5, 0),
            ("ldr_wide", 1, 5, 0x3C),
            ("bx", 14),
        ]
        self.check(prog, regs={4: 0x200}, vfp_words=vfp_words)
        # Check the folded layout explicitly: 32-byte bump then sequential store.
        expected = interpreter_state(prog, regs={4: 0x200}, vfp_words=vfp_words)
        self.assertEqual(expected[0][4], 0x220)
        self.assertEqual(expected[0][0], 0x11223344)
        self.assertEqual(expected[0][1], 0xC3D2E1F0)

    def test_all_register_counts_and_sizes_load_store(self) -> None:
        vfp_words = [(idx, 0x01020300 + idx) for idx in range(16, 32)]
        for size in (8, 16, 32, 64):
            for count in (1, 2, 3, 4):
                prog = [
                    ("vst1_multi", size, 8, count, 2, 13),
                    ("vld1_multi", size, 8, count, 3),
                    ("bx", 14),
                ]
                self.check(
                    prog,
                    regs={2: 0x300, 3: 0x300, 4: 0x800},
                    vfp_words=vfp_words,
                )

    def test_register_indexed_and_rn_eq_rm_writeback(self) -> None:
        prog = [
            ("vst1_multi", 64, 4, 2, 2, 1),      # [r2] = d4,d5; r2 += r1
            ("vld1_multi", 64, 8, 2, 2),         # d8,d9 = [r2] (r2 now 0x220)
            ("vst1_multi", 64, 8, 2, 3, 3),      # rn == rm: [r3] store; r3 = 2*r3
            ("bx", 14),
        ]
        vfp_words = [(8, 0xCAFEBABE), (9, 0xDEADBEEF)]
        self.check(prog, regs={1: 0x20, 2: 0x200, 3: 0x400}, vfp_words=vfp_words)

    def test_register_shifts_s_flag_and_amount_edges(self) -> None:
        prog = [
            ("lsl_w", 0, 1, 2), ("lsls_w", 3, 1, 2),
            ("lsr_w", 4, 1, 2), ("lsrs_w", 5, 1, 2),
            ("asr_w", 6, 1, 2), ("asrs_w", 7, 1, 2),
            ("ror_w", 8, 1, 2), ("rors_w", 9, 1, 2),
            ("bx", 14),
        ]
        for amount in (0, 1, 31, 32, 33, 0x100, 0x103):
            for value in (0x80000001, 0x7FFFFFFF, 0x00000000):
                self.check(
                    prog,
                    regs={1: value, 2: amount},
                    flags=(0, 0, 1, 0),
                )

    def test_register_shifts_non_s_preserve_flags(self) -> None:
        prog = [
            ("lsl_w", 0, 1, 2),
            ("lsr_w", 3, 1, 2),
            ("asr_w", 4, 1, 2),
            ("ror_w", 5, 1, 2),
            ("bx", 14),
        ]
        for amount in (0, 1, 32, 0x103):
            self.check(
                prog,
                regs={1: 0x80000001, 2: amount},
                flags=(1, 1, 0, 1),
            )


if __name__ == "__main__":
    unittest.main()
