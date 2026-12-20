"""ARM/Thumb NEON families added for the ARM-cluster decode closure.

Covers scalar long multiply-by-element, shift-narrow, saturating narrowing
move, VTBL/VTBX, add/subtract-high-narrow, saturating doubling long multiply,
and structure load/store multiple (VLD2/VLD3/VLD4/VST2/VST3/VST4). Encodings
were verified with clang --target=armv7-apple-ios; differential tests compare
the reference interpreter against compiled lifted C over registers, memory and
the full 256-byte VFP/NEON register file. Synthetic fixtures only.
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

from lifter import arm, emit_c, interpret, thumb  # noqa: E402

ARENA = 65536
CLANG = shutil.which("clang")

ENCODINGS = [
    # Scalar long multiply by element: (op, vd, vn, vm, lane, bits, unsigned)
    (("neon_vmull_scalar", 4, 16, 6, 2, 16, False), [0xEF90, 0x4AE6]),
    (("neon_vmull_scalar", 12, 17, 9, 1, 32, True), [0xFFA1, 0xCAE9]),
    (("neon_vmlal_scalar", 8, 18, 9, 1, 32, True), [0xFFA2, 0x82E9]),
    (("neon_vmlsl_scalar", 12, 28, 7, 1, 16, False), [0xEF9C, 0xC6CF]),
    (("neon_vmlal_scalar", 2, 3, 4, 3, 16, False), [0xEF93, 0x226C]),
    (("neon_vmlsl_scalar", 10, 7, 8, 0, 32, True), [0xFFA7, 0xA648]),
    # Shift narrow: (op, vd, vm_evenD, width, imm)
    (("neon_vqshrn", 3, 2, 32, 14), [0xEF92, 0x3912]),
    (("neon_vqshrn_u", 4, 4, 16, 5), [0xFF8B, 0x4914]),
    (("neon_vqrshrn_u", 17, 18, 32, 3), [0xFFDD, 0x1972]),
    (("neon_vqrshrn", 18, 20, 16, 4), [0xEFCC, 0x2974]),
    (("neon_vqshrun", 18, 20, 16, 4), [0xFFCC, 0x2834]),
    (("neon_vqrshrun", 19, 22, 32, 7), [0xFFD9, 0x3876]),
    (("neon_vqshrun", 20, 24, 32, 1), [0xFFDF, 0x4838]),
    (("neon_vqshrn", 5, 6, 64, 17), [0xEFAF, 0x5916]),
    (("neon_vqrshrn_u", 21, 26, 64, 31), [0xFFE1, 0x597A]),
    (("neon_vshrn", 2, 2, 16, 3), [0xEF8D, 0x2812]),
    (("neon_vrshrn", 2, 2, 32, 3), [0xEF9D, 0x2852]),
    # Narrowing move: (op, vd, vm_evenD, bits)
    (("neon_vqmovn", 17, 20, 32), [0xFFF6, 0x12A4]),
    (("neon_vqmovn_u", 18, 22, 32), [0xFFF6, 0x22E6]),
    (("neon_vqmovun", 19, 24, 32), [0xFFF6, 0x3268]),
    (("neon_vqmovn", 20, 24, 16), [0xFFF2, 0x42A8]),
    (("neon_vqmovn_u", 21, 26, 16), [0xFFF2, 0x52EA]),
    (("neon_vqmovun", 1, 2, 16), [0xFFB2, 0x1242]),
    (("neon_vqmovn", 2, 4, 64), [0xFFBA, 0x2284]),
    (("neon_vqmovn_u", 3, 6, 64), [0xFFBA, 0x32C6]),
    (("neon_vqmovun", 4, 8, 64), [0xFFBA, 0x4248]),
    # Table lookup: (op, vd, vn, vm, length)
    (("neon_vtbl", 4, 20, 6, 2), [0xFFB4, 0x4986]),
    (("neon_vtbx", 5, 1, 7, 3), [0xFFB1, 0x5A47]),
    (("neon_vtbl", 16, 1, 4, 3), [0xFFF1, 0x0A04]),
    (("neon_vtbl", 22, 21, 30, 4), [0xFFF5, 0x6BAE]),
    (("neon_vtbx", 17, 5, 3, 2), [0xFFF5, 0x1943]),
    # Add/subtract high narrow: (op, vd, vn_evenD, vm_evenD, bits)
    (("neon_vaddhn", 16, 16, 18, 16), [0xEFC0, 0x04A2]),
    (("neon_vaddhn", 16, 16, 18, 32), [0xEFD0, 0x04A2]),
    (("neon_vraddhn", 17, 20, 22, 32), [0xFFD4, 0x14A6]),
    (("neon_vsubhn", 18, 18, 20, 16), [0xEFC2, 0x26A4]),
    (("neon_vrsubhn", 19, 24, 26, 64), [0xFFE8, 0x36AA]),
    # Saturating doubling long multiply: (op, vd_evenD, vn, vm, bits)
    (("neon_vqdmlal", 4, 16, 17, 16), [0xEF90, 0x49A1]),
    (("neon_vqdmlsl", 8, 18, 19, 32), [0xEFA2, 0x8BA3]),
    (("neon_vqdmull", 12, 20, 21, 16), [0xEF94, 0xCDA5]),
    (("neon_vqdmlal", 16, 20, 21, 32), [0xEFE4, 0x09A5]),
    (("neon_vqdmlsl", 20, 22, 23, 16), [0xEFD6, 0x4BA7]),
    (("neon_vqdmull", 24, 24, 25, 32), [0xEFE8, 0x8DA9]),
    # Structure load/store multiple:
    # (op, elem_size, vd, rn, rm, align, spacing, pairs)
    (("vld2_multi", 8, 0, 1), [0xF921, 0x080F]),
    (("vld2_multi", 16, 16, 4, 12, 0, 2, 1), [0xF964, 0x094C]),
    (("vld2_multi", 32, 16, 4, 15, 0, 2, 2), [0xF964, 0x038F]),
    (("vst2_multi", 16, 0, 4, 13, 0, 2, 2), [0xF904, 0x034D]),
    (("vld3_multi", 16, 4, 3, 12, 0, 1, 1), [0xF923, 0x444C]),
    (("vld3_multi", 32, 16, 7, 15, 0, 2, 1), [0xF967, 0x058F]),
    (("vld4_multi", 16, 0, 0, 15, 0, 1, 1), [0xF920, 0x004F]),
    (("vld4_multi", 32, 0, 0, 15, 0, 2, 1), [0xF920, 0x018F]),
    (("vst4_multi", 16, 0, 0, 15, 0, 1, 1), [0xF900, 0x004F]),
    (("vld3_multi", 8, 0, 0, 15, 0, 1, 1), [0xF920, 0x040F]),
    (("vst3_multi", 8, 0, 0, 15, 0, 1, 1), [0xF900, 0x040F]),
    (("vld4_multi", 8, 4, 2, 15, 0, 1, 1), [0xF922, 0x400F]),
    (("vld2_multi", 16, 0, 0, 15, 0, 2, 1), [0xF920, 0x094F]),
    (("vst2_multi", 16, 0, 0, 15, 0, 2, 1), [0xF900, 0x094F]),
    (("vst3_multi", 16, 0, 0, 15, 0, 2, 1), [0xF900, 0x054F]),
    (("vst4_multi", 16, 0, 0, 15, 0, 2, 1), [0xF900, 0x014F]),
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


def run_interp(prog, vfp: bytes, regs=None, mem_bytes=None) -> interpret.QsCpu:
    instrs = thumb.decode(thumb.encode(prog))
    cpu = interpret.QsCpu()
    for k, v in (regs or {}).items():
        cpu.r[k] = v & 0xFFFFFFFF
    cpu.vfp[:] = vfp
    memory = bytearray(ARENA)
    if mem_bytes:
        for addr, data in mem_bytes.items():
            memory[addr : addr + len(data)] = data
    interpret.run(cpu, memory, instrs)
    return cpu


def put_lanes(vfp: bytearray, off: int, width: int, values) -> None:
    eb = width // 8
    mask = (1 << width) - 1
    for k, v in enumerate(values):
        vfp[off + k * eb : off + (k + 1) * eb] = (v & mask).to_bytes(eb, "little")


def mem_words_from_bytes(base: int, data: bytes) -> dict[int, int]:
    assert len(data) % 4 == 0
    return {
        base + 4 * k: int.from_bytes(data[4 * k : 4 * k + 4], "little")
        for k in range(len(data) // 4)
    }


def t32_to_arm_word(hws: list[int]) -> int:
    hw1, hw2 = hws
    arm_top = {0xEF: 0xF2, 0xFF: 0xF3, 0xF9: 0xF4}[hw1 >> 8]
    return (arm_top << 24) | ((hw1 & 0xFF) << 16) | hw2


class ArmNeonEncodingTests(unittest.TestCase):
    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("neon_vmull_scalar", 4, 16, 6, 2, 16, False)]))[0]
        self.assertEqual(
            (d["op"], d["vd"], d["vn"], d["vm"], d["lane"], d["bits"], d["unsigned"]),
            ("neon_vmull_scalar", 4, 16, 6, 2, 16, False),
        )
        d = thumb.decode(thumb.encode([("neon_vqshrun", 18, 20, 16, 4)]))[0]
        self.assertEqual(
            (d["op"], d["vd"], d["vm"], d["width"], d["imm"]),
            ("neon_vqshrun", 18, 20, 16, 4),
        )
        d = thumb.decode(thumb.encode([("neon_vtbl", 4, 20, 6, 2)]))[0]
        self.assertEqual(
            (d["op"], d["vd"], d["vn"], d["vm"], d["length"]),
            ("neon_vtbl", 4, 20, 6, 2),
        )
        d = thumb.decode(thumb.encode([("neon_vrsubhn", 19, 24, 26, 64)]))[0]
        self.assertEqual(
            (d["op"], d["vd"], d["vn"], d["vm"], d["bits"]),
            ("neon_vrsubhn", 19, 24, 26, 64),
        )
        d = thumb.decode(thumb.encode([("neon_vqdmlal", 16, 20, 21, 32)]))[0]
        self.assertEqual(
            (d["op"], d["vd"], d["vn"], d["vm"], d["bits"]),
            ("neon_vqdmlal", 16, 20, 21, 32),
        )
        d = thumb.decode(thumb.encode([("neon_vqmovn_u", 21, 26, 16)]))[0]
        self.assertEqual(
            (d["op"], d["vd"], d["vm"], d["bits"]),
            ("neon_vqmovn_u", 21, 26, 16),
        )
        d = thumb.decode(thumb.encode([("vld3_multi", 16, 4, 3, 12, 0, 1, 1)]))[0]
        self.assertEqual(
            (d["op"], d["elem_size"], d["vd"], d["rn"], d["rm"], d["align"],
             d["spacing"], d["pairs"], d["wback"], d["register_index"]),
            ("vld3_multi", 16, 4, 3, 12, 0, 1, 1, True, True),
        )
        d = thumb.decode(thumb.encode([("vst2_multi", 16, 0, 4, 13, 0, 2, 2)]))[0]
        self.assertEqual(
            (d["op"], d["elem_size"], d["vd"], d["rn"], d["rm"], d["spacing"],
             d["pairs"], d["wback"], d["register_index"]),
            ("vst2_multi", 16, 0, 4, 13, 2, 2, True, False),
        )
        d = thumb.decode(thumb.encode([("vld2_multi", 32, 16, 4, 15, 0, 2, 2)]))[0]
        self.assertEqual(
            (d["op"], d["elem_size"], d["vd"], d["rn"], d["spacing"], d["pairs"],
             d["wback"]),
            ("vld2_multi", 32, 16, 4, 2, 2, False),
        )

    def test_arm_mode_decode_mapping(self) -> None:
        for item in [
            ("neon_vqshrn", 3, 2, 32, 14),
            ("neon_vtbl", 4, 20, 6, 2),
            ("neon_vqdmull", 24, 24, 25, 32),
            ("neon_vaddhn", 16, 16, 18, 16),
            ("vld3_multi", 16, 4, 3, 12, 0, 1, 1),
            ("vst4_multi", 16, 0, 0, 15, 0, 1, 1),
        ]:
            hws = list(struct.unpack("<2H", thumb.encode([item])))
            tw = thumb.decode(thumb.encode([item]))[0]
            adec = arm._decode_one(t32_to_arm_word(hws), 0x1000)
            self.assertEqual(adec["op"], tw["op"], f"{item}")
            self.assertEqual(adec["cc"], 0xE, f"{item}")
            for key in ("vd", "vn", "vm", "bits", "width", "imm", "length",
                        "spacing", "pairs", "elem_size"):
                if key in tw:
                    self.assertEqual(adec[key], tw[key], f"{item} {key}")

    def test_invalid_forms_rejected(self) -> None:
        for item in [
            ("vld3_multi", 16, 4, 3, 12, 2, 1, 1),   # itype 4 align=2
            ("vld3_multi", 16, 4, 3, 12, 2, 2, 1),   # itype 5 align=2
            ("vld2_multi", 8, 0, 1, 15, 3, 1, 1),    # itype 8 align=3
            ("vld4_multi", 8, 30, 0, 15, 0, 1, 1),   # register list overflow
            ("vld2_multi", 8, 0, 15),                # base pc
            ("neon_vqmovn", 0, 3, 32),               # odd Q source
            ("neon_vtbl", 0, 31, 0, 2),              # table overflow
            ("neon_vtbl", 0, 0, 0, 5),               # bad length
            ("neon_vqdmull", 3, 2, 3, 16),           # odd Q destination
            ("neon_vmull_scalar", 3, 0, 1, 0, 16, False),
            ("neon_vqshrn", 0, 3, 32, 1),            # odd source
            ("neon_vqshrn", 0, 2, 16, 9),            # shift out of range
            ("neon_vaddhn", 0, 3, 2, 16),            # odd Q source
        ]:
            with self.assertRaises(AssertionError, msg=f"{item}"):
                thumb.encode([item])

        raw_invalid = [
            (0xF920, 0x042F),  # itype 4 align=2
            (0xF920, 0x052F),  # itype 5 align=2
            (0xF920, 0x093F),  # itype 9 align=3
            (0xF920, 0x08CF),  # structure size=64 (size_code 3)
            (0xF920, 0x0B0F),  # unsupported structure itype 0xB
            (0xF960, 0xE00F),  # VLD4 d30 register overflow
            (0xFFF6, 0x12A3),  # vqmovn odd source
            (0xFFBF, 0x098F),  # vtbl table overflow (vn=31, length=2)
            (0xFF90, 0x49A1),  # unsigned qdml
            (0xEF90, 0x19A1),  # qdml odd destination
            (0xEF90, 0x1AE6),  # long scalar odd destination
            (0xEF80, 0x0F30),  # undefined NEON immediate cmode=15 op=1
            (0xEF8D, 0x2813),  # vshrn odd source
            (0xEFC0, 0x0403),  # addhn odd source
            (0xEF92, 0x3A12),  # unsupported shift-narrow opcode
        ]
        for hw1, hw2 in raw_invalid:
            with self.assertRaises(ValueError, msg=f"{hw1:#06x} {hw2:#06x}"):
                thumb.decode(struct.pack("<2H", hw1, hw2))


class ArmNeonSemanticsTests(unittest.TestCase):
    def test_long_scalar_multiply(self) -> None:
        vfp = bytearray(256)
        put_lanes(vfp, 0 * 8, 16, [2, -3, 100, -32768])
        put_lanes(vfp, 1 * 8, 16, [1, 2, 3, -4])
        put_lanes(vfp, 2 * 8, 32, [7, -1])
        put_lanes(vfp, 3 * 8, 32, [1, 5])
        put_lanes(vfp, 4 * 8, 32, [10, -20, 0, 100000])
        put_lanes(vfp, 8 * 8, 64, [100, 50])
        prog = [
            ("neon_vmull_scalar", 4, 0, 1, 2, 16, False),
            ("neon_vmull_scalar", 6, 2, 3, 1, 32, True),
            ("neon_vmlal_scalar", 4, 0, 1, 2, 16, False),
            ("neon_vmlsl_scalar", 8, 2, 3, 1, 32, True),
            ("bx", 14),
        ]
        cpu = run_interp(prog, bytes(vfp))
        self.assertEqual(struct.unpack_from("<4i", cpu.vfp, 4 * 8), (12, -18, 600, -196608))
        self.assertEqual(struct.unpack_from("<2Q", cpu.vfp, 6 * 8), (35, 4294967295 * 5))
        self.assertEqual(struct.unpack_from("<2Q", cpu.vfp, 8 * 8), (65, (50 - 4294967295 * 5) & ((1 << 64) - 1)))
        self.assertEqual(cpu.q, 0)

    def test_shift_narrow_saturation_and_q(self) -> None:
        vfp = bytearray(256)
        put_lanes(vfp, 2 * 8, 32, [0x7FFFFFFF, -0x80000000, 100, -3])
        cpu = run_interp([("neon_vqshrn", 0, 2, 32, 1), ("bx", 14)], bytes(vfp))
        self.assertEqual(struct.unpack_from("<4H", cpu.vfp, 0), (0x7FFF, 0x8000, 50, 0xFFFE))
        self.assertEqual(cpu.q, 1)

        vfp = bytearray(256)
        put_lanes(vfp, 2 * 8, 32, [100, -100, 7, -7])
        cpu = run_interp([("neon_vqshrn", 0, 2, 32, 1), ("bx", 14)], bytes(vfp))
        self.assertEqual(struct.unpack_from("<4h", cpu.vfp, 0), (50, -50, 3, -4))
        self.assertEqual(cpu.q, 0)

        vfp = bytearray(256)
        put_lanes(vfp, 2 * 8, 32, [3, -3, 5, -5])
        cpu = run_interp([("neon_vqrshrn", 0, 2, 32, 1), ("bx", 14)], bytes(vfp))
        self.assertEqual(struct.unpack_from("<4h", cpu.vfp, 0), (2, -1, 3, -2))
        self.assertEqual(cpu.q, 0)

        vfp = bytearray(256)
        put_lanes(vfp, 2 * 8, 16, [32767, -32768, 100, -3, 4, 5, 6, 7])
        cpu = run_interp([("neon_vqshrun", 0, 2, 16, 2), ("bx", 14)], bytes(vfp))
        self.assertEqual(bytes(cpu.vfp[0:8]), bytes([255, 0, 25, 0, 1, 1, 1, 1]))
        self.assertEqual(cpu.q, 1)

        vfp = bytearray(256)
        put_lanes(vfp, 2 * 8, 16, [0xFFFF, 0x00FF, 0x0100, 0, 1, 2, 3, 4])
        cpu = run_interp([("neon_vqshrn_u", 0, 2, 16, 4), ("bx", 14)], bytes(vfp))
        self.assertEqual(bytes(cpu.vfp[0:8]), bytes([255, 15, 16, 0, 0, 0, 0, 0]))
        self.assertEqual(cpu.q, 1)

        vfp = bytearray(256)
        put_lanes(vfp, 2 * 8, 16, [0x1234, 0xFFFF, 0x8000, 7, 0, 1, 2, 3])
        cpu = run_interp([("neon_vshrn", 0, 2, 16, 3), ("bx", 14)], bytes(vfp))
        self.assertEqual(tuple(cpu.vfp[0:4]), (0x46, 0xFF, 0x00, 0x00))
        self.assertEqual(cpu.q, 0)

    def test_saturating_narrowing_move(self) -> None:
        vfp = bytearray(256)
        put_lanes(vfp, 2 * 8, 32, [0x7FFFFFFF, -0x80000000, 0x8000, -32769])
        cpu = run_interp([("neon_vqmovn", 0, 2, 32), ("bx", 14)], bytes(vfp))
        self.assertEqual(struct.unpack_from("<4h", cpu.vfp, 0), (32767, -32768, 32767, -32768))
        self.assertEqual(cpu.q, 1)

        vfp = bytearray(256)
        put_lanes(vfp, 2 * 8, 32, [100, -100, 32767, -32768])
        cpu = run_interp([("neon_vqmovn", 0, 2, 32), ("bx", 14)], bytes(vfp))
        self.assertEqual(struct.unpack_from("<4h", cpu.vfp, 0), (100, -100, 32767, -32768))
        self.assertEqual(cpu.q, 0)

        vfp = bytearray(256)
        put_lanes(vfp, 2 * 8, 32, [0xFFFFFFFF, 0x10000, 0xFFFF, 7])
        cpu = run_interp([("neon_vqmovn_u", 0, 2, 32), ("bx", 14)], bytes(vfp))
        self.assertEqual(struct.unpack_from("<4H", cpu.vfp, 0), (0xFFFF, 0xFFFF, 0xFFFF, 7))
        self.assertEqual(cpu.q, 1)

        vfp = bytearray(256)
        put_lanes(vfp, 2 * 8, 32, [-1, 0, 0x10000, 0x7FFFFFFF])
        cpu = run_interp([("neon_vqmovun", 0, 2, 32), ("bx", 14)], bytes(vfp))
        self.assertEqual(struct.unpack_from("<4H", cpu.vfp, 0), (0, 0, 0xFFFF, 0xFFFF))
        self.assertEqual(cpu.q, 1)

    def test_table_lookup_and_index_snapshot(self) -> None:
        vfp = bytearray(256)
        vfp[1 * 8 : 4 * 8] = bytes(range(24))
        vfp[6 * 8 : 6 * 8 + 8] = bytes([0, 1, 7, 8, 15, 16, 23, 24])
        cpu = run_interp([("neon_vtbl", 4, 1, 6, 3), ("bx", 14)], bytes(vfp))
        self.assertEqual(bytes(cpu.vfp[4 * 8 : 4 * 8 + 8]), bytes([0, 1, 7, 8, 15, 16, 23, 0]))
        cpu = run_interp([("neon_vtbl", 4, 1, 6, 2), ("bx", 14)], bytes(vfp))
        self.assertEqual(bytes(cpu.vfp[4 * 8 : 4 * 8 + 8]), bytes([0, 1, 7, 8, 15, 0, 0, 0]))

        vfp = bytearray(256)
        vfp[1 * 8 : 4 * 8] = bytes(range(24))
        vfp[4 * 8 : 4 * 8 + 8] = bytes([0xAA] * 8)
        vfp[6 * 8 : 6 * 8 + 8] = bytes([24, 5, 200, 23, 16, 0, 15, 8])
        cpu = run_interp([("neon_vtbx", 4, 1, 6, 3), ("bx", 14)], bytes(vfp))
        self.assertEqual(bytes(cpu.vfp[4 * 8 : 4 * 8 + 8]),
                         bytes([0xAA, 5, 0xAA, 23, 16, 0, 15, 8]))

        # vd == vm: index bytes are read before the destination overwrite.
        vfp = bytearray(256)
        vfp[1 * 8 : 2 * 8] = bytes(range(8))
        vfp[0:8] = bytes([7, 6, 5, 4, 3, 2, 1, 0])
        cpu = run_interp([("neon_vtbl", 0, 1, 0, 1), ("bx", 14)], bytes(vfp))
        self.assertEqual(bytes(cpu.vfp[0:8]), bytes([7, 6, 5, 4, 3, 2, 1, 0]))

    def test_add_subtract_high_narrow(self) -> None:
        vfp = bytearray(256)
        put_lanes(vfp, 0 * 8, 16, [0x1280, 0xFFFF, 0x0000, 0xFF80])
        put_lanes(vfp, 2 * 8, 16, [0x0000, 0x0000, 0x0000, 0x0100])
        cpu = run_interp([("neon_vaddhn", 4, 0, 2, 16), ("bx", 14)], bytes(vfp))
        self.assertEqual(tuple(cpu.vfp[4 * 8 : 4 * 8 + 4]), (0x12, 0xFF, 0x00, 0x00))
        cpu = run_interp([("neon_vraddhn", 4, 0, 2, 16), ("bx", 14)], bytes(vfp))
        self.assertEqual(tuple(cpu.vfp[4 * 8 : 4 * 8 + 4]), (0x13, 0x00, 0x00, 0x01))

        vfp = bytearray(256)
        put_lanes(vfp, 0 * 8, 16, [0x0000, 0x0100, 0x8000, 0x1234])
        put_lanes(vfp, 2 * 8, 16, [0x0080, 0x0000, 0x0001, 0x0000])
        cpu = run_interp([("neon_vsubhn", 4, 0, 2, 16), ("bx", 14)], bytes(vfp))
        self.assertEqual(tuple(cpu.vfp[4 * 8 : 4 * 8 + 4]), (0xFF, 0x01, 0x7F, 0x12))
        cpu = run_interp([("neon_vrsubhn", 4, 0, 2, 16), ("bx", 14)], bytes(vfp))
        self.assertEqual(tuple(cpu.vfp[4 * 8 : 4 * 8 + 4]), (0x00, 0x01, 0x80, 0x12))

    def test_saturating_doubling_long_multiply(self) -> None:
        vfp = bytearray(256)
        put_lanes(vfp, 2 * 8, 16, [-32768, 100, 2, -3])
        put_lanes(vfp, 3 * 8, 16, [-32768, -200, 3, 4])
        cpu = run_interp([("neon_vqdmull", 0, 2, 3, 16), ("bx", 14)], bytes(vfp))
        self.assertEqual(struct.unpack_from("<4i", cpu.vfp, 0),
                         (2147483647, -40000, 12, -24))
        self.assertEqual(cpu.q, 1)

        vfp = bytearray(256)
        put_lanes(vfp, 2 * 8, 16, [1, 2, 3, 4])
        put_lanes(vfp, 3 * 8, 16, [-5, 6, -7, 8])
        cpu = run_interp([("neon_vqdmull", 0, 2, 3, 16), ("bx", 14)], bytes(vfp))
        self.assertEqual(struct.unpack_from("<4i", cpu.vfp, 0), (-10, 24, -42, 64))
        self.assertEqual(cpu.q, 0)

        vfp = bytearray(256)
        put_lanes(vfp, 0 * 8, 32, [0, 0x7FFFFFFF, -0x80000000, 1000])
        put_lanes(vfp, 2 * 8, 16, [1, 2, 3, 4])
        put_lanes(vfp, 3 * 8, 16, [-5, 6, -7, 8])
        cpu = run_interp([("neon_vqdmlal", 0, 2, 3, 16), ("bx", 14)], bytes(vfp))
        self.assertEqual(struct.unpack_from("<4i", cpu.vfp, 0),
                         (-10, 2147483647, -2147483648, 1064))
        self.assertEqual(cpu.q, 1)

        vfp = bytearray(256)
        put_lanes(vfp, 0 * 8, 32, [0, -0x80000000, 0x7FFFFFFF, 1000])
        put_lanes(vfp, 2 * 8, 16, [1, 2, 3, 4])
        put_lanes(vfp, 3 * 8, 16, [-5, 6, -7, 8])
        cpu = run_interp([("neon_vqdmlsl", 0, 2, 3, 16), ("bx", 14)], bytes(vfp))
        self.assertEqual(struct.unpack_from("<4i", cpu.vfp, 0),
                         (10, -2147483648, 2147483647, 936))
        self.assertEqual(cpu.q, 1)

        vfp = bytearray(256)
        put_lanes(vfp, 2 * 8, 32, [-0x80000000, 5])
        put_lanes(vfp, 3 * 8, 32, [-0x80000000, -3])
        cpu = run_interp([("neon_vqdmull", 0, 2, 3, 32), ("bx", 14)], bytes(vfp))
        self.assertEqual(struct.unpack_from("<2q", cpu.vfp, 0),
                         (0x7FFFFFFFFFFFFFFF, -30))
        self.assertEqual(cpu.q, 1)

    def test_structure_load_layouts(self) -> None:
        mem = {0x100: bytes(range(64))}
        # VLD2 A1 16-bit {d4,d6}: d4 gets offsets 0,4,8,12; d6 gets 2,6,10,14.
        cpu = run_interp(
            [("vld2_multi", 16, 4, 0, 15, 0, 2, 1), ("bx", 14)],
            bytes(256), regs={0: 0x100}, mem_bytes=mem,
        )
        self.assertEqual(struct.unpack_from("<4H", cpu.vfp, 4 * 8),
                         (0x0100, 0x0504, 0x0908, 0x0D0C))
        self.assertEqual(struct.unpack_from("<4H", cpu.vfp, 6 * 8),
                         (0x0302, 0x0706, 0x0B0A, 0x0F0E))

        # VLD2 A2 32-bit pairs=2 {d16..d19}, [r4]! reads 32 bytes and r4 += 32.
        cpu = run_interp(
            [("vld2_multi", 32, 16, 4, 13, 0, 2, 2), ("bx", 14)],
            bytes(256), regs={4: 0x100}, mem_bytes=mem,
        )
        self.assertEqual(cpu.r[4], 0x120)
        self.assertEqual(struct.unpack_from("<2I", cpu.vfp, 16 * 8),
                         (0x03020100, 0x0B0A0908))
        self.assertEqual(struct.unpack_from("<2I", cpu.vfp, 17 * 8),
                         (0x13121110, 0x1B1A1918))
        self.assertEqual(struct.unpack_from("<2I", cpu.vfp, 18 * 8),
                         (0x07060504, 0x0F0E0D0C))
        self.assertEqual(struct.unpack_from("<2I", cpu.vfp, 19 * 8),
                         (0x17161514, 0x1F1E1D1C))

        # VLD4 32-bit spacing=2 {d0,d2,d4,d6}: pairs (word0,word4), etc.
        cpu = run_interp(
            [("vld4_multi", 32, 0, 0, 15, 0, 2, 1), ("bx", 14)],
            bytes(256), regs={0: 0x100}, mem_bytes=mem,
        )
        self.assertEqual(struct.unpack_from("<2I", cpu.vfp, 0 * 8),
                         (0x03020100, 0x13121110))
        self.assertEqual(struct.unpack_from("<2I", cpu.vfp, 2 * 8),
                         (0x07060504, 0x17161514))
        self.assertEqual(struct.unpack_from("<2I", cpu.vfp, 4 * 8),
                         (0x0B0A0908, 0x1B1A1918))
        self.assertEqual(struct.unpack_from("<2I", cpu.vfp, 6 * 8),
                         (0x0F0E0D0C, 0x1F1E1D1C))

        # VLD2 8-bit with register-index writeback: r0 += r1.
        cpu = run_interp(
            [("vld2_multi", 8, 4, 0, 1, 0, 1, 1), ("bx", 14)],
            bytes(256), regs={0: 0x100, 1: 6}, mem_bytes=mem,
        )
        self.assertEqual(cpu.r[0], 0x106)
        self.assertEqual(bytes(cpu.vfp[4 * 8 : 4 * 8 + 8]),
                         bytes([0, 2, 4, 6, 8, 10, 12, 14]))
        self.assertEqual(bytes(cpu.vfp[5 * 8 : 5 * 8 + 8]),
                         bytes([1, 3, 5, 7, 9, 11, 13, 15]))

    def test_structure_store_load_roundtrip(self) -> None:
        vfp = bytearray((i * 37 + 11) & 0xFF for i in range(256))
        # VST3 16-bit d4,d5,d6 -> 0x200, writeback 24; then VLD3 into d8,d9,d10.
        prog = [
            ("vst3_multi", 16, 4, 0, 13, 0, 1, 1),
            ("vld3_multi", 16, 8, 1, 15, 0, 1, 1),
            ("bx", 14),
        ]
        instrs = thumb.decode(thumb.encode(prog))
        cpu = interpret.QsCpu()
        cpu.r[0] = 0x200
        cpu.r[1] = 0x200
        cpu.vfp[:] = vfp
        memory = bytearray(ARENA)
        interpret.run(cpu, memory, instrs)
        self.assertEqual(cpu.r[0], 0x218)
        self.assertEqual(bytes(cpu.vfp[8 * 8 : 11 * 8]), bytes(cpu.vfp[4 * 8 : 7 * 8]))
        # VST3 16-bit interleaves d4, d5, d6 per 16-bit element.
        expected = bytearray()
        for i in range(4):
            for stream in range(3):
                off = (4 + stream) * 8 + 2 * i
                expected += cpu.vfp[off : off + 2]
        self.assertEqual(bytes(memory[0x200 : 0x218]), bytes(expected))


@unittest.skipUnless(CLANG is not None, "clang not available")
class ArmNeonDifferentialTests(unittest.TestCase):
    def check(self, prog, regs=None, flags=(0, 0, 0, 0), mem_words=None, vfp_bytes=None):
        expected = interpreter_state(prog, regs, flags, mem_words, vfp_bytes)
        got = compiled_state(prog, regs, flags, mem_words, vfp_bytes)
        self.assertEqual(got[0], expected[0], "register divergence")
        self.assertEqual(got[1], expected[1], "flag divergence")
        self.assertEqual(got[2], expected[2], "memory divergence")
        self.assertEqual(got[3], expected[3], "VFP divergence")

    def test_long_scalar_qdml_and_narrowing_move(self) -> None:
        vfp = bytearray((i * 53 + 19) & 0xFF for i in range(256))
        put_lanes(vfp, 3 * 8, 16, [3, -4, 5, -6])
        put_lanes(vfp, 4 * 8, 32, [0x00000005, 0xFFFFFFFD])
        # Signed sources with extreme values for 16/32-bit scalar and qdml.
        put_lanes(vfp, 20 * 8, 16, [1, -2, 3, -4])
        put_lanes(vfp, 21 * 8, 16, [5, 6, 7, 8])
        put_lanes(vfp, 20 * 8, 32, [0x00000007, 0xFFFFFFFE])
        put_lanes(vfp, 21 * 8, 32, [0x7FFFFFFF, 0x80000000])
        put_lanes(vfp, 22 * 8, 32, [0x00000002, 0xFFFFFFF0])
        put_lanes(vfp, 23 * 8, 32, [0x00008000, 0xFFFF8000])
        put_lanes(vfp, 24 * 8, 32, [0x7FFFFFFF, 0x80000000])
        put_lanes(vfp, 25 * 8, 32, [0x0000FFFF, 0xFFFF0001])
        put_lanes(vfp, 26 * 8, 32, [0x00000000, 0xFFFFFFFF])
        put_lanes(vfp, 27 * 8, 32, [0x00000001, 0x00000001])
        put_lanes(vfp, 16 * 8, 64, [0x0000000100000002, 0xFFFFFFFFFFFFFFFE])
        prog = [
            ("neon_vmull_scalar", 0, 20, 3, 2, 16, False),
            ("neon_vmull_scalar", 2, 21, 3, 1, 16, True),
            ("neon_vmull_scalar", 4, 22, 4, 1, 32, False),
            ("neon_vmull_scalar", 6, 23, 4, 0, 32, True),
            ("neon_vmlal_scalar", 8, 20, 3, 0, 16, False),
            ("neon_vmlsl_scalar", 10, 21, 3, 3, 16, True),
            ("neon_vmlal_scalar", 12, 22, 4, 0, 32, False),
            ("neon_vmlsl_scalar", 14, 23, 4, 1, 32, True),
            ("neon_vqdmlal", 16, 20, 21, 16),
            ("neon_vqdmlsl", 16, 22, 23, 16),
            ("neon_vqdmull", 18, 24, 25, 16),
            ("neon_vqdmlal", 16, 22, 23, 32),
            ("neon_vqdmlsl", 16, 20, 21, 32),
            ("neon_vqdmull", 18, 26, 27, 32),
            ("neon_vqmovn", 0, 20, 32),
            ("neon_vqmovn_u", 1, 22, 32),
            ("neon_vqmovun", 2, 24, 32),
            ("neon_vqmovn", 3, 20, 16),
            ("neon_vqmovn_u", 4, 22, 16),
            ("neon_vqmovun", 5, 24, 16),
            ("neon_vqmovn", 6, 20, 64),
            ("neon_vqmovn_u", 7, 22, 64),
            ("neon_vqmovun", 8, 24, 64),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=bytes(vfp))

    def test_vshrn_family_all_widths(self) -> None:
        vfp = bytearray((i * 91 + 7) & 0xFF for i in range(256))
        put_lanes(vfp, 20 * 8, 16, [0x7FFF, 0x8000, 0xFFFF, 0x0001, 0x7FFE, 0x8001, 0x1234, 0xFFFF])
        put_lanes(vfp, 22 * 8, 32, [0x7FFFFFFF, 0x80000000, 0x00010000, 0xFFFFFFFF])
        put_lanes(vfp, 24 * 8, 64, [0x7FFFFFFFFFFFFFFF, 0x8000000000000000])
        prog = [
            ("neon_vshrn", 0, 20, 16, 3),
            ("neon_vrshrn", 1, 20, 16, 3),
            ("neon_vqshrn", 2, 20, 16, 1),
            ("neon_vqrshrn", 3, 20, 16, 4),
            ("neon_vqshrn_u", 4, 20, 16, 3),
            ("neon_vqrshrn_u", 5, 20, 16, 5),
            ("neon_vqshrun", 6, 20, 16, 2),
            ("neon_vqrshrun", 7, 20, 16, 7),
            ("neon_vshrn", 8, 22, 32, 5),
            ("neon_vrshrn", 9, 22, 32, 5),
            ("neon_vqshrn", 10, 22, 32, 16),
            ("neon_vqrshrn", 11, 22, 32, 16),
            ("neon_vqshrn_u", 12, 22, 32, 3),
            ("neon_vqrshrn_u", 13, 22, 32, 15),
            ("neon_vqshrun", 14, 22, 32, 7),
            ("neon_vqrshrun", 15, 22, 32, 1),
            ("neon_vshrn", 16, 24, 64, 17),
            ("neon_vrshrn", 17, 24, 64, 31),
            ("neon_vqshrn", 18, 24, 64, 17),
            ("neon_vqrshrn", 19, 24, 64, 31),
            ("neon_vqshrn_u", 20, 24, 64, 5),
            ("neon_vqrshrn_u", 21, 24, 64, 13),
            ("neon_vqshrun", 22, 24, 64, 9),
            ("neon_vqrshrun", 23, 24, 64, 32),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=bytes(vfp))

    def test_table_and_addhn_family(self) -> None:
        vfp = bytearray((i * 29 + 13) & 0xFF for i in range(256))
        vfp[20 * 8 : 23 * 8] = bytes(range(40, 64))  # table for vtbl/vtbx
        vfp[6 * 8 : 6 * 8 + 8] = bytes([0, 7, 8, 15, 16, 23, 24, 255])
        put_lanes(vfp, 24 * 8, 16, [0xFFFF, 0x8000, 0x0001, 0x7FFF, 0x0100, 0xFE00, 0x0080, 0x7F80])
        put_lanes(vfp, 26 * 8, 16, [0x0001, 0x8000, 0xFFFF, 0x0001, 0x0200, 0x0200, 0x0080, 0x0080])
        put_lanes(vfp, 10 * 8, 32, [0x7FFFFFFF, 0x80000000])
        put_lanes(vfp, 12 * 8, 32, [0x00000001, 0xFFFFFFFF])
        prog = [
            ("neon_vtbl", 4, 20, 6, 1),
            ("neon_vtbl", 5, 20, 6, 2),
            ("neon_vtbl", 6, 21, 6, 3),
            ("neon_vtbx", 7, 20, 6, 4),
            ("neon_vtbx", 17, 21, 6, 2),
            ("neon_vaddhn", 0, 24, 26, 16),
            ("neon_vraddhn", 1, 24, 26, 16),
            ("neon_vsubhn", 2, 24, 26, 16),
            ("neon_vrsubhn", 3, 24, 26, 16),
            ("neon_vaddhn", 8, 10, 12, 32),
            ("neon_vraddhn", 9, 10, 12, 32),
            ("neon_vsubhn", 12, 10, 12, 32),
            ("neon_vrsubhn", 13, 10, 12, 32),
            ("neon_vaddhn", 14, 24, 26, 16),
            ("bx", 14),
        ]
        self.check(prog, vfp_bytes=bytes(vfp))

    def test_structure_load_store_multiple(self) -> None:
        vfp = bytearray((i * 43 + 3) & 0xFF for i in range(256))
        mem = mem_words_from_bytes(0x100, bytes((i * 17 + 5) & 0xFF for i in range(128)))
        regs = {0: 0x100, 1: 0x200, 2: 8, 3: 0x300}
        prog = [
            ("vld2_multi", 8, 0, 0, 13, 0, 1, 1),
            ("vld2_multi", 16, 2, 0, 15, 0, 2, 1),
            ("vld3_multi", 32, 4, 0, 15, 0, 2, 1),
            ("vld4_multi", 8, 6, 0, 2, 0, 1, 1),
            ("vld2_multi", 32, 16, 0, 13, 0, 2, 2),
            ("vst4_multi", 16, 8, 1, 13, 0, 2, 1),
            ("vst2_multi", 16, 16, 1, 15, 0, 2, 2),
            ("vst3_multi", 8, 0, 3, 13, 0, 1, 1),
            ("vst4_multi", 8, 4, 3, 2, 0, 1, 1),
            ("vst2_multi", 8, 0, 1, 13, 0, 1, 1),
            ("bx", 14),
        ]
        self.check(prog, regs=regs, mem_words=mem, vfp_bytes=bytes(vfp))


if __name__ == "__main__":
    unittest.main()
