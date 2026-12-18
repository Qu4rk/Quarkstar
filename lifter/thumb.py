"""Thumb-1 (16-bit) assembler and decoder for the lifter micro-spike subset.

The subset covers the instruction families that exercise the hard parts of
lifting: arithmetic with flags (N/Z/C/V), carry/borrow chains (ADC/SBC),
shift-generated carry, memory load/store, and conditional/unconditional branches.

Supported instructions (assembler name → Thumb-1 encoding):

  movs     Rd, #imm8         00100 RRR IIIIIIII
  cmp_imm  Rn, #imm8         00101 RRR IIIIIIII
  adds_imm Rd, Rn, #imm3     0001110 iii rrr rdd
  subs_imm Rd, Rn, #imm3     0001111 iii rrr rdd
  adds_reg Rd, Rn, Rm        0001100 mmm rrr rdd
  subs_reg Rd, Rn, Rm        0001101 mmm rrr rdd
  adcs     Rd, Rm            010000 0101 mmm rdd
  sbcs     Rd, Rm            010000 0110 mmm rdd
  cmp_reg  Rn, Rm            010000 1010 mmm rnn
  lsls     Rd, Rm, #imm5     00000 iiiii mmm rrr
  lsrs     Rd, Rm, #imm5     00001 iiiii mmm rrr
  asrs     Rd, Rm, #imm5     00010 iiiii mmm rrr
  ldr      Rd, [Rn, #imm5*4] 01101 iiiii rrr rdd
  str      Rd, [Rn, #imm5*4] 01100 iiiii rrr rdd
  b        <cond> <label>    1101 cccc oooooooo   (PC-relative)
  bx       Rm                01000111 0 RRR 000

A program is a list of items: an instruction is a tuple ``(name, ...)`` and a
label is ``("label", name)``. Branch targets are symbolic labels, resolved by the
two-pass assembler.
"""

from __future__ import annotations

import struct

# Condition-code field for the `b` instruction.
COND = {
    "eq": 0, "ne": 1, "cs": 2, "hs": 2, "cc": 3, "lo": 3,
    "mi": 4, "pl": 5, "vs": 6, "vc": 7, "hi": 8, "ls": 9,
    "ge": 10, "lt": 11, "gt": 12, "le": 13, "al": 14,
}


def _reg(v: int, lo: int, hi: int) -> int:
    assert lo <= v <= hi, f"register {v} out of range {lo}..{hi}"
    return v


def _encode_instr(item: tuple) -> int:
    op = item[0]
    if op == "movs":
        _, rd, imm8 = item
        return (0b00100 << 11) | (_reg(rd, 0, 7) << 8) | (imm8 & 0xFF)
    if op == "cmp_imm":
        _, rn, imm8 = item
        return (0b00101 << 11) | (_reg(rn, 0, 7) << 8) | (imm8 & 0xFF)
    if op == "adds_imm":
        _, rd, rn, imm3 = item
        return (0b0001110 << 9) | ((imm3 & 7) << 6) | (_reg(rn, 0, 7) << 3) | _reg(rd, 0, 7)
    if op == "subs_imm":
        _, rd, rn, imm3 = item
        return (0b0001111 << 9) | ((imm3 & 7) << 6) | (_reg(rn, 0, 7) << 3) | _reg(rd, 0, 7)
    if op == "adds_reg":
        _, rd, rn, rm = item
        return (0b0001100 << 9) | (_reg(rm, 0, 7) << 6) | (_reg(rn, 0, 7) << 3) | _reg(rd, 0, 7)
    if op == "subs_reg":
        _, rd, rn, rm = item
        return (0b0001101 << 9) | (_reg(rm, 0, 7) << 6) | (_reg(rn, 0, 7) << 3) | _reg(rd, 0, 7)
    if op in ("adcs", "sbcs", "cmp_reg"):
        _, rd, rm = item
        sub = {"adcs": 0b0101, "sbcs": 0b0110, "cmp_reg": 0b1010}[op]
        return (0b010000 << 10) | (sub << 6) | (_reg(rm, 0, 7) << 3) | _reg(rd, 0, 7)
    if op in ("lsls", "lsrs", "asrs"):
        _, rd, rm, imm5 = item
        base = {"lsls": 0b00000, "lsrs": 0b00001, "asrs": 0b00010}[op]
        return (base << 11) | ((imm5 & 31) << 6) | (_reg(rm, 0, 7) << 3) | _reg(rd, 0, 7)
    if op in ("ldr", "str"):
        _, rd, rn, imm5 = item
        base = 0b01101 if op == "ldr" else 0b01100
        return (base << 11) | ((imm5 & 31) << 6) | (_reg(rn, 0, 7) << 3) | _reg(rd, 0, 7)
    if op == "bx":
        _, rm = item
        return (0b010001110 << 7) | (_reg(rm, 0, 15) << 3)
    raise ValueError(f"unknown instruction {op!r}")


# VFP/NEON (32-bit Thumb-2) operations supported by the micro-spike. Encodings
# were derived from clang --target=armv7-apple-ios output (see the ADR/notes);
# single vs double register field positions differ (VFP splits the 5th register
# bit across the two halfwords).
VFP_OPS = {
    "vadd_f32", "vadd_f64", "vsub_f32", "vsub_f64",
    "vmul_f32", "vmul_f64", "vcmp_f32", "vcmp_f64",
}


def _encode_vfp(item: tuple) -> list:
    op = item[0]
    kind, sz = {
        "vadd_f32": ("add", 0), "vadd_f64": ("add", 1),
        "vsub_f32": ("sub", 0), "vsub_f64": ("sub", 1),
        "vmul_f32": ("mul", 0), "vmul_f64": ("mul", 1),
        "vcmp_f32": ("cmp", 0), "vcmp_f64": ("cmp", 1),
    }[op]
    if kind == "cmp":
        _, vd, vm = item
        vn = 0  # vcmp's Vn field is fixed (not a register)
    else:
        _, vd, vn, vm = item

    if kind == "cmp":
        hw1 = 0xEEB4
        if sz == 0:
            hw1 |= (vd & 1) << 6
        hw2 = (0xA << 8 if sz == 0 else 0xB << 8) | (1 << 6)
    else:
        hw1 = 0xEE20  # bit5 set; bit4 = 0 for mul
        if kind in ("add", "sub"):
            hw1 |= 1 << 4
        if sz == 0:
            hw1 |= ((vn >> 1) & 0xF) | ((vd & 1) << 6)
        else:
            hw1 |= vn & 0xF
        hw2 = 0xA << 8 if sz == 0 else 0xB << 8
        if kind == "sub":
            hw2 |= 1 << 6
    if sz == 0:
        hw2 |= ((vd >> 1) & 0xF) << 12 | ((vn & 1) << 7) | ((vm & 1) << 5) | ((vm >> 1) & 0xF)
    else:
        hw2 |= (vd & 0xF) << 12 | (vm & 0xF)
    return [hw1, hw2]


def _halfwords(item: tuple) -> list:
    """Return the 16-bit halfwords for a non-label, non-branch instruction."""
    if item[0] in VFP_OPS:
        return _encode_vfp(item)
    return [_encode_instr(item)]


def encode(program: list) -> bytes:
    """Assemble a program (list of instruction tuples and ("label", name) items)."""
    labels: dict[str, int] = {}
    addr = 0
    for item in program:
        if item[0] == "label":
            labels[item[1]] = addr
        else:
            addr += 4 if item[0] in VFP_OPS else 2

    out = bytearray()
    addr = 0
    for item in program:
        if item[0] == "label":
            continue
        if item[0] == "b":
            _, cond, label = item
            target = labels[label]
            off = (target - addr - 4) >> 1
            assert -128 <= off <= 127, f"branch out of range: {off}"
            hws = [(0b1101 << 12) | (COND[cond] << 8) | (off & 0xFF)]
        else:
            hws = _halfwords(item)
        for hw in hws:
            out += struct.pack("<H", hw)
            addr += 2
    return bytes(out)


# ---------------------------------------------------------------------------
# Decoder
# ---------------------------------------------------------------------------

def decode(data: bytes) -> list[dict]:
    """Decode halfwords into instruction dicts; branches carry absolute targets."""
    instrs: list[dict] = []
    addr = 0
    while addr + 2 <= len(data):
        hw1 = struct.unpack_from("<H", data, addr)[0]
        if (hw1 >> 11) >= 0b11101:  # 32-bit Thumb-2 (VFP/NEON)
            hw2 = struct.unpack_from("<H", data, addr + 2)[0]
            d = _decode_vfp(hw1, hw2, addr)
            addr += 4
        else:
            d = _decode_halfword(hw1, addr)
            addr += 2
        d["size"] = 4 if d["op"] in VFP_OPS else 2
        instrs.append(d)
    return instrs


def _decode_vfp(hw1: int, hw2: int, addr: int) -> dict:
    """Decode a 32-bit VFP instruction (vadd/vsub/vmul/vcmp, single & double)."""
    sz = (hw2 >> 8) & 1  # 0 = single, 1 = double
    if sz == 0:
        vd = (((hw2 >> 12) & 0xF) << 1) | ((hw1 >> 6) & 1)
        vn = ((hw1 & 0xF) << 1) | ((hw2 >> 7) & 1)
        vm = ((hw2 & 0xF) << 1) | ((hw2 >> 5) & 1)
    else:
        vd = (hw2 >> 12) & 0xF
        vn = hw1 & 0xF
        vm = hw2 & 0xF

    if ((hw1 >> 4) & 0xF) == 0b1011:  # vcmp
        op = "vcmp"
    elif (hw1 >> 4) & 1:  # add/sub
        op = "vsub" if (hw2 >> 6) & 1 else "vadd"
    else:  # mul
        op = "vmul"
    name = f"{op}_{'f64' if sz else 'f32'}"
    if op == "vcmp":
        return {"op": name, "vd": vd, "vm": vm, "addr": addr}
    return {"op": name, "vd": vd, "vn": vn, "vm": vm, "addr": addr}


def _decode_halfword(hw: int, addr: int) -> dict:
    # Field positions differ per instruction format; extract them explicitly.
    rd_low = hw & 0x7              # bits [2:0]
    rn_low = (hw >> 3) & 0x7       # bits [5:3]
    rm_high = (hw >> 6) & 0x7      # bits [8:6]
    imm3 = (hw >> 6) & 0x7
    imm5 = (hw >> 6) & 0x1F
    imm8 = hw & 0xFF
    reg_high = (hw >> 8) & 0x7     # bits [10:8]

    if (hw >> 11) == 0b00100:
        return {"op": "movs", "rd": reg_high, "imm8": imm8, "addr": addr}
    if (hw >> 11) == 0b00101:
        return {"op": "cmp_imm", "rn": reg_high, "imm8": imm8, "addr": addr}
    if (hw >> 9) == 0b0001110:
        return {"op": "adds_imm", "rd": rd_low, "rn": rn_low, "imm3": imm3, "addr": addr}
    if (hw >> 9) == 0b0001111:
        return {"op": "subs_imm", "rd": rd_low, "rn": rn_low, "imm3": imm3, "addr": addr}
    if (hw >> 9) == 0b0001100:
        return {"op": "adds_reg", "rd": rd_low, "rn": rn_low, "rm": rm_high, "addr": addr}
    if (hw >> 9) == 0b0001101:
        return {"op": "subs_reg", "rd": rd_low, "rn": rn_low, "rm": rm_high, "addr": addr}
    if (hw >> 10) == 0b010000:
        sub = (hw >> 6) & 0xF
        if sub == 0b0101:
            return {"op": "adcs", "rd": rd_low, "rm": rn_low, "addr": addr}
        if sub == 0b0110:
            return {"op": "sbcs", "rd": rd_low, "rm": rn_low, "addr": addr}
        if sub == 0b1010:
            return {"op": "cmp_reg", "rn": rd_low, "rm": rn_low, "addr": addr}
        raise ValueError(f"unsupported 010000 sub-op {sub:#x} at {addr:#x}")
    if (hw >> 11) == 0b00000:
        return {"op": "lsls", "rd": rd_low, "rm": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 11) == 0b00001:
        return {"op": "lsrs", "rd": rd_low, "rm": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 11) == 0b00010:
        return {"op": "asrs", "rd": rd_low, "rm": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 11) == 0b01101:
        return {"op": "ldr", "rd": rd_low, "rn": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 11) == 0b01100:
        return {"op": "str", "rd": rd_low, "rn": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 12) == 0b1101:
        cond = (hw >> 8) & 0xF
        off = hw & 0xFF
        if off & 0x80:
            off -= 0x100
        target = addr + 4 + (off << 1)
        return {"op": "b", "cond": cond, "target": target, "addr": addr}
    if (hw >> 7) == 0b010001110 and (hw & 0x7) == 0:
        return {"op": "bx", "rm": (hw >> 3) & 0xF, "addr": addr}
    raise ValueError(f"unsupported halfword {hw:#06x} at {addr:#x}")
