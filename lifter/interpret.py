"""Reference interpreter for the lifter micro-spike subset (oracle).

Executes decoded Thumb-1 instruction dicts against an explicit ``QsCpu``-like
state. Written directly from the ISA semantics, independently of the C emitter,
so the differential test can catch bugs in either side. The guest memory arena is
a flat little-endian ``bytearray``; test programs use in-bounds addresses.
"""

from __future__ import annotations

import math
import struct

from . import flags as f


class QsCpu:
    """Guest CPU state: 16 registers (r0-r15) + N/Z/C/V flags + VFP registers.

    ``vfp`` is the 128-byte VFP register file: 32 single-precision registers
    (s0-s31) aliased as 16 double-precision registers (d0-d15), little-endian
    (s(2n), s(2n+1) are the low/high halves of d(n)).
    """

    __slots__ = ("r", "n", "z", "c", "v", "vfp")

    def __init__(self) -> None:
        self.r = [0] * 16
        self.n = self.z = self.c = self.v = 0
        self.vfp = bytearray(128)

    def state(self) -> tuple:
        return (tuple(self.r), self.n, self.z, self.c, self.v, bytes(self.vfp))


def _set_nz(cpu: QsCpu, result: int) -> None:
    cpu.n = (result >> 31) & 1
    cpu.z = 1 if (result & 0xFFFFFFFF) == 0 else 0


def run(cpu: QsCpu, memory: bytearray, instrs: list[dict], entry: int = 0, max_steps: int = 100000) -> QsCpu:
    """Execute decoded instructions starting at ``entry`` until ``bx`` returns.

    Execution stops on ``bx`` (function return) or when the next PC has no
    instruction. Returns ``cpu`` with r15 set to the final PC.
    """
    by_addr = {i["addr"]: i for i in instrs}
    pc = entry
    steps = 0
    while True:
        instr = by_addr.get(pc)
        if instr is None:
            cpu.r[15] = pc & 0xFFFFFFFF
            break
        op = instr["op"]
        if op == "bx":
            cpu.r[15] = (cpu.r[instr["rm"]] & ~1) & 0xFFFFFFFF
            break
        if op == "b":
            pc = instr["target"] if _cond_holds(cpu, instr["cond"]) else pc + 2
        else:
            _step(cpu, memory, instr)
            pc += instr.get("size", 2)
        steps += 1
        if steps > max_steps:
            raise RuntimeError("interpreter step limit exceeded (infinite loop?)")
    return cpu


def _cond_holds(cpu: QsCpu, cond: int) -> bool:
    n, z, c, v = cpu.n, cpu.z, cpu.c, cpu.v
    return {
        0x0: z == 1,                # EQ
        0x1: z == 0,                # NE
        0x2: c == 1,                # CS/HS
        0x3: c == 0,                # CC/LO
        0x4: n == 1,                # MI
        0x5: n == 0,                # PL
        0x6: v == 1,                # VS
        0x7: v == 0,                # VC
        0x8: c == 1 and z == 0,     # HI
        0x9: c == 0 or z == 1,      # LS
        0xA: n == v,                # GE
        0xB: n != v,                # LT
        0xC: z == 0 and n == v,     # GT
        0xD: z == 1 or n != v,      # LE
        0xE: True,                  # AL
    }[cond]


def _step(cpu: QsCpu, mem: bytearray, i: dict) -> None:
    op = i["op"]
    r = cpu.r

    if op == "movs":
        val = i["imm8"] & 0xFF
        r[i["rd"]] = val
        cpu.n = (val >> 7) & 1
        cpu.z = 1 if val == 0 else 0
        cpu.c = 0
        cpu.v = 0
    elif op == "cmp_imm":
        _, n, z, c, v = f.sub32(r[i["rn"]], i["imm8"] & 0xFF, 1)
        cpu.n, cpu.z, cpu.c, cpu.v = n, z, c, v
    elif op == "adds_imm":
        res, n, z, c, v = f.add32(r[i["rn"]], i["imm3"] & 7, 0)
        r[i["rd"]] = res
        cpu.n, cpu.z, cpu.c, cpu.v = n, z, c, v
    elif op == "subs_imm":
        res, n, z, c, v = f.sub32(r[i["rn"]], i["imm3"] & 7, 1)
        r[i["rd"]] = res
        cpu.n, cpu.z, cpu.c, cpu.v = n, z, c, v
    elif op == "adds_reg":
        res, n, z, c, v = f.add32(r[i["rn"]], r[i["rm"]], 0)
        r[i["rd"]] = res
        cpu.n, cpu.z, cpu.c, cpu.v = n, z, c, v
    elif op == "subs_reg":
        res, n, z, c, v = f.sub32(r[i["rn"]], r[i["rm"]], 1)
        r[i["rd"]] = res
        cpu.n, cpu.z, cpu.c, cpu.v = n, z, c, v
    elif op == "adcs":
        res, n, z, c, v = f.add32(r[i["rd"]], r[i["rm"]], cpu.c)
        r[i["rd"]] = res
        cpu.n, cpu.z, cpu.c, cpu.v = n, z, c, v
    elif op == "sbcs":
        res, n, z, c, v = f.sub32(r[i["rd"]], r[i["rm"]], cpu.c)
        r[i["rd"]] = res
        cpu.n, cpu.z, cpu.c, cpu.v = n, z, c, v
    elif op == "cmp_reg":
        _, n, z, c, v = f.sub32(r[i["rn"]], r[i["rm"]], 1)
        cpu.n, cpu.z, cpu.c, cpu.v = n, z, c, v
    elif op == "lsls":
        shift = i["imm5"]
        if shift == 0:
            r[i["rd"]] = r[i["rm"]]  # LSL #0 = MOV (C unchanged)
        else:
            r[i["rd"]] = (r[i["rm"]] << shift) & 0xFFFFFFFF
            cpu.c = f.shift_carry_lsl(r[i["rm"]], shift)
        _set_nz(cpu, r[i["rd"]])
    elif op == "lsrs":
        shift = i["imm5"]
        if shift == 0:  # LSR #0 = LSR #32
            r[i["rd"]] = 0
            cpu.c = (r[i["rm"]] >> 31) & 1
        else:
            r[i["rd"]] = r[i["rm"]] >> shift
            cpu.c = f.shift_carry_lsr(r[i["rm"]], shift)
        _set_nz(cpu, r[i["rd"]])
    elif op == "asrs":
        shift = i["imm5"]
        val = r[i["rm"]]
        if shift == 0:  # ASR #0 = ASR #32
            r[i["rd"]] = 0xFFFFFFFF if (val >> 31) & 1 else 0
            cpu.c = (val >> 31) & 1
        else:
            if (val >> 31) == 0:
                r[i["rd"]] = val >> shift
            else:
                r[i["rd"]] = ((val >> shift) | (0xFFFFFFFF << (32 - shift))) & 0xFFFFFFFF
            cpu.c = f.shift_carry_lsr(val, shift)
        _set_nz(cpu, r[i["rd"]])
    elif op == "ldr":
        addr = r[i["rn"]] + i["imm5"] * 4
        r[i["rd"]] = _load32(mem, addr)
    elif op == "str":
        addr = r[i["rn"]] + i["imm5"] * 4
        _store32(mem, addr, r[i["rd"]])
    elif op in ("vadd_f32", "vsub_f32", "vmul_f32"):
        a = _s_read(cpu, i["vn"])
        b = _s_read(cpu, i["vm"])
        res = {"vadd_f32": a + b, "vsub_f32": a - b, "vmul_f32": a * b}[op]
        _s_write(cpu, i["vd"], res)
    elif op in ("vadd_f64", "vsub_f64", "vmul_f64"):
        a = _d_read(cpu, i["vn"])
        b = _d_read(cpu, i["vm"])
        res = {"vadd_f64": a + b, "vsub_f64": a - b, "vmul_f64": a * b}[op]
        _d_write(cpu, i["vd"], res)
    elif op in ("vcmp_f32", "vcmp_f64"):
        a = _s_read(cpu, i["vd"]) if op == "vcmp_f32" else _d_read(cpu, i["vd"])
        b = _s_read(cpu, i["vm"]) if op == "vcmp_f32" else _d_read(cpu, i["vm"])
        _vcmp_flags(cpu, a, b)
    else:
        raise ValueError(f"unknown op {op!r}")


def _vcmp_flags(cpu: QsCpu, a: float, b: float) -> None:
    """Set N/Z/C/V for a VFP compare (vcmp + vmrs APSR_nzcv, FPSCR semantics)."""
    if math.isnan(a) or math.isnan(b):
        cpu.n = cpu.z = 0
        cpu.c = cpu.v = 1
    elif a == b:
        cpu.n = cpu.v = 0
        cpu.z = cpu.c = 1
    elif a > b:
        cpu.n = cpu.z = cpu.v = 0
        cpu.c = 1
    else:
        cpu.n = 1
        cpu.z = cpu.c = cpu.v = 0


def _s_read(cpu: QsCpu, n: int) -> float:
    return struct.unpack_from("<f", cpu.vfp, 4 * n)[0]


def _s_write(cpu: QsCpu, n: int, val: float) -> None:
    struct.pack_into("<f", cpu.vfp, 4 * n, val)


def _d_read(cpu: QsCpu, n: int) -> float:
    return struct.unpack_from("<d", cpu.vfp, 8 * n)[0]


def _d_write(cpu: QsCpu, n: int, val: float) -> None:
    struct.pack_into("<d", cpu.vfp, 8 * n, val)


def _load32(mem: bytearray, addr: int) -> int:
    return mem[addr] | (mem[addr + 1] << 8) | (mem[addr + 2] << 16) | (mem[addr + 3] << 24)


def _store32(mem: bytearray, addr: int, val: int) -> None:
    mem[addr] = val & 0xFF
    mem[addr + 1] = (val >> 8) & 0xFF
    mem[addr + 2] = (val >> 16) & 0xFF
    mem[addr + 3] = (val >> 24) & 0xFF
