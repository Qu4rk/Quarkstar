"""Reference interpreter for the lifter instruction subset (oracle).

Executes decoded Thumb instruction dicts against an explicit ``QsCpu``-like
state. Written directly from the ISA semantics, independently of the C emitter,
so differential tests can catch bugs in either side. The guest memory may be a
flat little-endian ``bytearray`` (unit tests) or a guest address space object
that provides ``read8``/``write8`` methods (the Phase 4 loader).
"""

from __future__ import annotations

import math
import struct

from . import flags as f


class QsCpu:
    """Guest CPU state: 16 registers (r0-r15) + N/Z/C/V flags + VFP registers.

    ``vfp`` is the 256-byte VFP/NEON register file: 32 single-precision
    registers (s0-s31) aliased as 32 double-precision registers (d0-d31),
    little-endian (s(2n), s(2n+1) are the low/high halves of d(n)).
    """

    __slots__ = ("r", "n", "z", "c", "v", "ge", "q", "fpscr", "vfp",
                 "excl_addr", "excl_valid")

    def __init__(self) -> None:
        self.r = [0] * 16
        self.n = self.z = self.c = self.v = self.ge = self.q = 0
        self.fpscr = 0
        self.vfp = bytearray(256)
        self.excl_addr = 0
        self.excl_valid = 0

    def state(self) -> tuple:
        return (tuple(self.r), self.n, self.z, self.c, self.v, bytes(self.vfp))


FPSCR_CTRL_MASK = 0x07FF9F9F
FPSCR_NZCV_MASK = 0xF0000000


def fpscr_read(cpu: QsCpu) -> int:
    """Compose FPSCR from stored control/NZCV bits and the QC flag."""
    return (cpu.fpscr & (FPSCR_CTRL_MASK | FPSCR_NZCV_MASK)) | ((cpu.q & 1) << 27)


def fpscr_write(cpu: QsCpu, value: int) -> None:
    """Write FPSCR control/NZCV bits and QC; APSR flags are not changed."""
    w = value & 0xFFFFFFFF
    cpu.fpscr = w & (FPSCR_CTRL_MASK | FPSCR_NZCV_MASK)
    cpu.q = (w >> 27) & 1


def _set_nz(cpu: QsCpu, result: int) -> None:
    cpu.n = (result >> 31) & 1
    cpu.z = 1 if (result & 0xFFFFFFFF) == 0 else 0


def run(cpu: QsCpu, memory, instrs: list[dict], entry: int = 0, max_steps: int = 100000) -> QsCpu:
    """Execute decoded instructions starting at ``entry`` until return/stop.

    Stops on ``bx`` (function return), on a ``pop {..., pc}`` that lands on an
    unmapped instruction address (for example the null return sentinel), or
    when the next PC has no decoded instruction. Returns ``cpu`` with r15 set
    to the final PC.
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
        cc = instr.get("cc")
        if op in ("it", "nop") or (
            instr.get("it_cond") is not None
            and not _cond_holds(cpu, instr["it_cond"])
        ) or (
            cc is not None and cc != 0xE and not _cond_holds(cpu, cc)
        ):
            pc += instr.get("size", 2)
            steps += 1
            if steps > max_steps:
                raise RuntimeError("interpreter step limit exceeded (infinite loop?)")
            continue
        if op == "bx":
            cpu.r[15] = (cpu.r[instr["rm"]] & ~1) & 0xFFFFFFFF
            break
        if op == "b":
            pc = instr["target"] if _cond_holds(cpu, instr["cond"]) else pc + instr.get("size", 2)
        elif op == "b_uncond":
            pc = instr["target"]
        elif op in ("cbz", "cbnz"):
            val = cpu.r[instr["rn"]]
            take = (val == 0) if op == "cbz" else (val != 0)
            pc = instr["target"] if take else pc + instr.get("size", 2)
        elif op == "bl":
            cpu.r[14] = (pc + 4) | 1
            pc = instr["target"]
        elif op == "blx_imm":
            cpu.r[14] = (pc + 4) | 1
            pc = instr["target"]
        elif op == "blx_reg":
            cpu.r[14] = (pc + 2) | 1
            cpu.r[15] = (cpu.r[instr["rm"]] & ~1) & 0xFFFFFFFF
            break
        else:
            saved_flags = None
            if (
                instr.get("it_cond") is not None
                and instr.get("size", 2) == 2
                and op not in ("cmp_imm", "cmp_reg", "cmp_hi", "cmn", "tst")
            ):
                # ARMv7 Thumb: 16-bit instructions that normally set flags do
                # not set them inside an IT block (CMP/CMN/TST still do).
                saved_flags = (cpu.n, cpu.z, cpu.c, cpu.v)
            new_pc = _step(cpu, memory, instr)
            if saved_flags is not None:
                cpu.n, cpu.z, cpu.c, cpu.v = saved_flags
            pc = new_pc if new_pc is not None else pc + instr.get("size", 2)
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


def _lsls_reg(cpu: QsCpu, value: int, shift: int) -> int:
    shift &= 0xFF
    if shift == 0:
        result = value
    elif shift < 32:
        cpu.c = (value >> (32 - shift)) & 1
        result = (value << shift) & 0xFFFFFFFF
    elif shift == 32:
        cpu.c = value & 1
        result = 0
    else:
        cpu.c = 0
        result = 0
    _set_nz(cpu, result)
    return result


def _lsrs_reg(cpu: QsCpu, value: int, shift: int) -> int:
    shift &= 0xFF
    if shift == 0:
        result = value
    elif shift < 32:
        cpu.c = (value >> (shift - 1)) & 1
        result = value >> shift
    elif shift == 32:
        cpu.c = (value >> 31) & 1
        result = 0
    else:
        cpu.c = 0
        result = 0
    _set_nz(cpu, result)
    return result


def _asrs_reg(cpu: QsCpu, value: int, shift: int) -> int:
    shift &= 0xFF
    if shift == 0:
        result = value
    else:
        sign = (value >> 31) & 1
        if shift < 32:
            cpu.c = (value >> (shift - 1)) & 1
            high = (0xFFFFFFFF << (32 - shift)) & 0xFFFFFFFF if sign else 0
            result = ((value >> shift) | high) & 0xFFFFFFFF
        else:
            cpu.c = sign
            result = 0xFFFFFFFF if sign else 0
    _set_nz(cpu, result)
    return result


def _rors_reg(cpu: QsCpu, value: int, shift: int) -> int:
    shift &= 0xFF
    if shift == 0:
        result = value
    else:
        amount = shift & 31
        if amount == 0:
            result = value
            cpu.c = (value >> 31) & 1
        else:
            result = ((value >> amount) | (value << (32 - amount))) & 0xFFFFFFFF
            cpu.c = (result >> 31) & 1
    _set_nz(cpu, result)
    return result


def _shift_reg_value(value: int, shift_type: int, amount: int, cin: int):
    """Register-controlled shift (T2): return (result, carry_out).

    Amount is the low byte of Rm. A zero amount leaves C unchanged. LSR/ASR
    amount 32 produce zero (sign fill for ASR); larger amounts zero (or sign
    fill for ASR); ROR uses amount mod 32 and updates C from bit 31.
    """
    value &= 0xFFFFFFFF
    amount &= 0xFF
    if shift_type == 0:  # LSL
        if amount == 0:
            return value, cin
        if amount < 32:
            return (value << amount) & 0xFFFFFFFF, (value >> (32 - amount)) & 1
        if amount == 32:
            return 0, value & 1
        return 0, 0
    if shift_type == 1:  # LSR
        if amount == 0:
            return value, cin
        if amount < 32:
            return value >> amount, (value >> (amount - 1)) & 1
        if amount == 32:
            return 0, (value >> 31) & 1
        return 0, 0
    if shift_type == 2:  # ASR
        if amount == 0:
            return value, cin
        sign = (value >> 31) & 1
        if amount < 32:
            high = (0xFFFFFFFF << (32 - amount)) & 0xFFFFFFFF if sign else 0
            return ((value >> amount) | high) & 0xFFFFFFFF, (value >> (amount - 1)) & 1
        return (0xFFFFFFFF if sign else 0), sign
    # ROR
    if amount == 0:
        return value, cin
    rotate = amount & 31
    if rotate == 0:
        return value, (value >> 31) & 1
    res = ((value >> rotate) | (value << (32 - rotate))) & 0xFFFFFFFF
    return res, (res >> 31) & 1


def _shifted_operand(value: int, shift_type: int, amount: int, cin: int):
    """Thumb-2 shifted register operand: return (value, carry_out).

    LSL #0 leaves C unchanged (carry_out == cin); LSR/ASR #0 mean a shift of
    32; ROR #0 means RRX (old C into bit 31, bit 0 into C).
    """
    value &= 0xFFFFFFFF
    if shift_type == 0:  # LSL
        if amount == 0:
            return value, cin
        return (value << amount) & 0xFFFFFFFF, (value >> (32 - amount)) & 1
    if shift_type == 1:  # LSR
        if amount == 0:
            return 0, (value >> 31) & 1
        return value >> amount, (value >> (amount - 1)) & 1
    if shift_type == 2:  # ASR
        sign = (value >> 31) & 1
        if amount == 0:
            return (0xFFFFFFFF if sign else 0), sign
        high = (0xFFFFFFFF << (32 - amount)) & 0xFFFFFFFF if sign else 0
        return ((value >> amount) | high) & 0xFFFFFFFF, (value >> (amount - 1)) & 1
    # ROR / RRX
    if amount == 0:
        return (((cin & 1) << 31) | (value >> 1)) & 0xFFFFFFFF, value & 1
    res = ((value >> amount) | (value << (32 - amount))) & 0xFFFFFFFF
    return res, (res >> 31) & 1


def _step(cpu: QsCpu, mem, i: dict):
    op = i["op"]
    r = cpu.r

    if op in ("it", "nop"):
        return None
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
    elif op == "adds_imm8":
        res, n, z, c, v = f.add32(r[i["rd"]], i["imm8"] & 0xFF, 0)
        r[i["rd"]] = res
        cpu.n, cpu.z, cpu.c, cpu.v = n, z, c, v
    elif op == "subs_imm8":
        res, n, z, c, v = f.sub32(r[i["rd"]], i["imm8"] & 0xFF, 1)
        r[i["rd"]] = res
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
    elif op == "ands":
        r[i["rd"]] = (r[i["rd"]] & r[i["rm"]]) & 0xFFFFFFFF
        _set_nz(cpu, r[i["rd"]])
    elif op == "eors":
        r[i["rd"]] = (r[i["rd"]] ^ r[i["rm"]]) & 0xFFFFFFFF
        _set_nz(cpu, r[i["rd"]])
    elif op == "orrs":
        r[i["rd"]] = (r[i["rd"]] | r[i["rm"]]) & 0xFFFFFFFF
        _set_nz(cpu, r[i["rd"]])
    elif op == "bics":
        r[i["rd"]] = (r[i["rd"]] & ~r[i["rm"]]) & 0xFFFFFFFF
        _set_nz(cpu, r[i["rd"]])
    elif op == "mvns":
        r[i["rd"]] = (~r[i["rm"]]) & 0xFFFFFFFF
        _set_nz(cpu, r[i["rd"]])
    elif op == "muls":
        r[i["rd"]] = (r[i["rd"]] * r[i["rm"]]) & 0xFFFFFFFF
        _set_nz(cpu, r[i["rd"]])
    elif op == "tst":
        _set_nz(cpu, (r[i["rd"]] & r[i["rm"]]) & 0xFFFFFFFF)
    elif op == "rsbs":
        res, n, z, c, v = f.sub32(0, r[i["rm"]], 1)
        r[i["rd"]] = res
        cpu.n, cpu.z, cpu.c, cpu.v = n, z, c, v
    elif op == "cmn":
        _, n, z, c, v = f.add32(r[i["rd"]], r[i["rm"]], 0)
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
    elif op == "lsls_reg":
        r[i["rd"]] = _lsls_reg(cpu, r[i["rd"]], r[i["rm"]])
    elif op == "lsrs_reg":
        r[i["rd"]] = _lsrs_reg(cpu, r[i["rd"]], r[i["rm"]])
    elif op == "asrs_reg":
        r[i["rd"]] = _asrs_reg(cpu, r[i["rd"]], r[i["rm"]])
    elif op == "rors":
        r[i["rd"]] = _rors_reg(cpu, r[i["rd"]], r[i["rm"]])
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
    elif op == "add_hi":
        # High-register ADD/CMP/MOV with Rm=PC use instruction address + 4
        # directly (no word alignment; verified against real game code at
        # 0xbe3306 and 0x4db132).
        src = ((i["addr"] + 4) & 0xFFFFFFFF) if i["rm"] == 15 else r[i["rm"]]
        r[i["rd"]] = (r[i["rd"]] + src) & 0xFFFFFFFF
    elif op == "cmp_hi":
        rhs = ((i["addr"] + 4) & 0xFFFFFFFF) if i["rm"] == 15 else r[i["rm"]]
        _, n, z, c, v = f.sub32(r[i["rd"]], rhs, 1)
        cpu.n, cpu.z, cpu.c, cpu.v = n, z, c, v
    elif op == "mov_hi":
        r[i["rd"]] = ((i["addr"] + 4) & 0xFFFFFFFF) if i["rm"] == 15 else r[i["rm"]]
    elif op == "ldr":
        addr = (r[i["rn"]] + i["imm5"] * 4) & 0xFFFFFFFF
        r[i["rd"]] = _load32(mem, addr)
    elif op == "str":
        addr = (r[i["rn"]] + i["imm5"] * 4) & 0xFFFFFFFF
        _store32(mem, addr, r[i["rd"]])
    elif op == "arm_parallel":
        r = cpu.r
        a = r[i["rn"]] & 0xFFFFFFFF
        b = r[i["rm"]] & 0xFFFFFFFF
        kind = i["kind"]
        shape = i["shape"]
        res = 0
        ge = 0
        if shape in ("add8", "sub8"):
            lanes, width, is_byte = 4, 8, True
        else:
            lanes, width, is_byte = 2, 16, False
        mask = (1 << width) - 1
        smax = mask >> 1
        smin = -smax - 1
        for lane in range(lanes):
            if is_byte:
                x = (a >> (8 * lane)) & 0xFF
                y = (b >> (8 * lane)) & 0xFF
                is_sub = shape == "sub8"
            elif shape in ("add16", "sub16"):
                x = (a >> (16 * lane)) & 0xFFFF
                y = (b >> (16 * lane)) & 0xFFFF
                is_sub = shape == "sub16"
            elif shape == "asx":
                if lane == 0:
                    x, y, is_sub = a & 0xFFFF, (b >> 16) & 0xFFFF, True
                else:
                    x, y, is_sub = (a >> 16) & 0xFFFF, b & 0xFFFF, False
            else:  # sax
                if lane == 0:
                    x, y, is_sub = a & 0xFFFF, (b >> 16) & 0xFFFF, False
                else:
                    x, y, is_sub = (a >> 16) & 0xFFFF, b & 0xFFFF, True
            sx = x - (1 << width) if x & (1 << (width - 1)) else x
            sy = y - (1 << width) if y & (1 << (width - 1)) else y
            sraw = (sx - sy) if is_sub else (sx + sy)
            ge_bit = (1 << lane) if is_byte else (3 << (2 * lane))
            if kind == "s":
                if sraw >= 0:
                    ge |= ge_bit
                out = sraw & mask
            elif kind == "u":
                if is_sub:
                    if x >= y:
                        ge |= ge_bit
                    out = (x - y) & mask
                else:
                    s = x + y
                    if s > mask:
                        ge |= ge_bit
                    out = s & mask
            elif kind == "q":
                if sraw > smax:
                    out = smax
                    cpu.q = 1
                elif sraw < smin:
                    out = smin & mask
                    cpu.q = 1
                else:
                    out = sraw & mask
            elif kind == "uq":
                if is_sub:
                    if x < y:
                        out = 0
                        cpu.q = 1
                    else:
                        out = (x - y) & mask
                else:
                    s = x + y
                    if s > mask:
                        out = mask
                        cpu.q = 1
                    else:
                        out = s
            else:
                if kind == "uh":
                    hraw = (x - y) if is_sub else (x + y)
                else:
                    hraw = sraw
                out = (hraw >> 1) & mask
            res |= out << (width * lane)
        r[i["rd"]] = res & 0xFFFFFFFF
        if kind in ("s", "u"):
            cpu.ge = ge & 0xF
    elif op == "arm_sel":
        a = cpu.r[i["rn"]]
        b = cpu.r[i["rm"]]
        out = 0
        for k in range(4):
            src = a if (cpu.ge >> k) & 1 else b
            out |= ((src >> (8 * k)) & 0xFF) << (8 * k)
        cpu.r[i["rd"]] = out
    elif op in ("arm_ldr", "arm_str"):
        rn = i["rn"]
        base = ((i["addr"] + 8) & 0xFFFFFFFF) if rn == 15 else r[rn]
        if i.get("rm") is not None:
            off, _ = _shifted_operand(
                r[i["rm"]], i["shift_type"], i["shift_amount"], cpu.c
            )
            if i.get("negate"):
                off = (-off) & 0xFFFFFFFF
        else:
            off = i["imm"] & 0xFFFFFFFF
        if i["post"]:
            addr = base
            if i["wb"] and rn != 15:
                r[rn] = (base + off) & 0xFFFFFFFF
        else:
            addr = (base + off) & 0xFFFFFFFF
            if i["wb"] and rn != 15:
                r[rn] = addr
        if op == "arm_ldr":
            r[i["rd"]] = _load32(mem, addr)
        else:
            _store32(mem, addr, r[i["rd"]])
    elif op == "ldr_literal":
        addr = (((i["addr"] + 4) & ~3) + i["imm8"] * 4) & 0xFFFFFFFF
        r[i["rd"]] = _load32(mem, addr)
    elif op == "ldr_wide_literal":
        r[i["rd"]] = _load32(mem, i["target"])
    elif op == "ldr_reg":
        addr = (r[i["rb"]] + r[i["ro"]]) & 0xFFFFFFFF
        r[i["rd"]] = _load32(mem, addr)
    elif op == "str_reg":
        addr = (r[i["rb"]] + r[i["ro"]]) & 0xFFFFFFFF
        _store32(mem, addr, r[i["rd"]])
    elif op == "ldrb_reg":
        addr = (r[i["rb"]] + r[i["ro"]]) & 0xFFFFFFFF
        r[i["rd"]] = _read8(mem, addr)
    elif op == "strb_reg":
        addr = (r[i["rb"]] + r[i["ro"]]) & 0xFFFFFFFF
        _write8(mem, addr, r[i["rd"]] & 0xFF)
    elif op == "ldrh_reg":
        addr = (r[i["rb"]] + r[i["ro"]]) & 0xFFFFFFFF
        r[i["rd"]] = _load16(mem, addr)
    elif op == "strh_reg":
        addr = (r[i["rb"]] + r[i["ro"]]) & 0xFFFFFFFF
        _store16(mem, addr, r[i["rd"]] & 0xFFFF)
    elif op == "ldrb_imm":
        addr = (r[i["rb"]] + i["imm5"]) & 0xFFFFFFFF
        r[i["rd"]] = _read8(mem, addr)
    elif op == "strb_imm":
        addr = (r[i["rb"]] + i["imm5"]) & 0xFFFFFFFF
        _write8(mem, addr, r[i["rd"]] & 0xFF)
    elif op == "ldrh_imm":
        addr = (r[i["rb"]] + i["imm5"] * 2) & 0xFFFFFFFF
        r[i["rd"]] = _load16(mem, addr)
    elif op == "strh_imm":
        addr = (r[i["rb"]] + i["imm5"] * 2) & 0xFFFFFFFF
        _store16(mem, addr, r[i["rd"]] & 0xFFFF)
    elif op == "ldr_sp":
        addr = (r[13] + i["imm8"] * 4) & 0xFFFFFFFF
        r[i["rd"]] = _load32(mem, addr)
    elif op == "str_sp":
        addr = (r[13] + i["imm8"] * 4) & 0xFFFFFFFF
        _store32(mem, addr, r[i["rd"]])
    elif op == "add_rd_sp":
        r[i["rd"]] = (r[13] + i["imm8"] * 4) & 0xFFFFFFFF
    elif op == "adr":
        r[i["rd"]] = (((i["addr"] + 4) & ~3) + i["imm8"] * 4) & 0xFFFFFFFF
    elif op == "ldrsb_reg":
        addr = (r[i["rb"]] + r[i["ro"]]) & 0xFFFFFFFF
        val = _read8(mem, addr)
        r[i["rd"]] = (val | 0xFFFFFF00) & 0xFFFFFFFF if val & 0x80 else val
    elif op == "ldrsh_reg":
        addr = (r[i["rb"]] + r[i["ro"]]) & 0xFFFFFFFF
        val = _load16(mem, addr)
        r[i["rd"]] = (val | 0xFFFF0000) & 0xFFFFFFFF if val & 0x8000 else val
    elif op == "addw":
        base = (((i["addr"] + 4) & ~3) if i["rn"] == 15 else r[i["rn"]])
        r[i["rd"]] = (base + i["imm12"]) & 0xFFFFFFFF
    elif op == "subw":
        base = (((i["addr"] + 4) & ~3) if i["rn"] == 15 else r[i["rn"]])
        r[i["rd"]] = (base - i["imm12"]) & 0xFFFFFFFF
    elif op == "dp_imm":
        mdop = i["mdop"]
        imm = i["imm32"] & 0xFFFFFFFF
        rn = i["rn"]
        rd = i["rd"]
        if mdop == 2 and rn == 15:
            res = imm
        elif mdop == 3 and rn == 15:
            res = (~imm) & 0xFFFFFFFF
        else:
            a = r[rn]
            if mdop == 0:
                res = a & imm
            elif mdop == 1:
                res = a & ((~imm) & 0xFFFFFFFF)
            elif mdop == 2:
                res = a | imm
            elif mdop == 3:
                res = (a | ((~imm) & 0xFFFFFFFF)) & 0xFFFFFFFF
            elif mdop == 4:
                res = a ^ imm
            elif mdop == 8:
                res, n, z, c, v = f.add32(a, imm, 0)
            elif mdop == 10:
                res, n, z, c, v = f.add32(a, imm, cpu.c)
            elif mdop == 11:
                res, n, z, c, v = f.sub32(a, imm, cpu.c)
            elif mdop == 13:
                res, n, z, c, v = f.sub32(a, imm, 1)
            else:  # 14 RSB: imm - Rn
                res, n, z, c, v = f.sub32(imm, a, 1)
        if mdop in (0, 1, 2, 3, 4):
            if i["s"]:
                _set_nz(cpu, res)
                if i["carry"] is not None:
                    cpu.c = i["carry"]
        elif i["s"]:
            cpu.n, cpu.z, cpu.c, cpu.v = n, z, c, v
        if rd != 15:
            r[rd] = res & 0xFFFFFFFF
    elif op in ("pkhbt", "pkhtb"):
        rd, rn, rm, imm = i["rd"], i["rn"], i["rm"], i["imm"]
        if op == "pkhbt":
            shifted = (r[rm] << imm) & 0xFFFFFFFF
            res = (r[rn] & 0xFFFF) | (shifted & 0xFFFF0000)
        else:
            sh = 32 if imm == 0 else imm
            val = r[rm] & 0x80000000
            shifted = (r[rm] >> sh) | (0xFFFFFFFF if (sh < 32 and val) else 0)
            if sh == 32:
                shifted = 0xFFFFFFFF if val else 0
            res = (r[rn] & 0xFFFF0000) | (shifted & 0xFFFF)
        if rd != 15:
            r[rd] = res & 0xFFFFFFFF
    elif op == "dp_reg":
        mdop = i["mdop"]
        rn = i["rn"]
        rd = i["rd"]
        op2, shift_carry = _shifted_operand(
            r[i["rm"]], i["shift_type"], i["shift_amount"], cpu.c
        )
        if mdop in (0, 1, 2, 3, 4):
            if mdop == 2 and rn == 15:
                res = op2
            elif mdop == 3 and rn == 15:
                res = (~op2) & 0xFFFFFFFF
            else:
                a = r[rn]
                if mdop == 0:
                    res = a & op2
                elif mdop == 1:
                    res = a & ((~op2) & 0xFFFFFFFF)
                elif mdop == 2:
                    res = a | op2
                elif mdop == 3:
                    res = (a | ((~op2) & 0xFFFFFFFF)) & 0xFFFFFFFF
                else:
                    res = a ^ op2
            if i["s"]:
                _set_nz(cpu, res)
                cpu.c = shift_carry
        else:
            a = r[rn]
            if mdop == 8:
                res, n, z, c, v = f.add32(a, op2, 0)
            elif mdop == 10:
                res, n, z, c, v = f.add32(a, op2, cpu.c)
            elif mdop == 11:
                res, n, z, c, v = f.sub32(a, op2, cpu.c)
            elif mdop == 13:
                res, n, z, c, v = f.sub32(a, op2, 1)
            else:  # 14 RSB: op2 - Rn
                res, n, z, c, v = f.sub32(op2, a, 1)
            if i["s"]:
                cpu.n, cpu.z, cpu.c, cpu.v = n, z, c, v
        if rd != 15:
            r[rd] = res & 0xFFFFFFFF
    elif op == "shift_reg":
        rd = i["rd"]
        val, carry = _shift_reg_value(
            r[i["rn"]], i["shift_type"], r[i["rm"]], cpu.c
        )
        if rd != 15:
            r[rd] = val
        if i["s"]:
            cpu.c = carry
            _set_nz(cpu, val)
    elif op == "ext":
        kind = i["kind"]
        v = r[i["rm"]]
        if i.get("rotate", 0):
            n = i["rotate"] * 8
            v = ((v >> n) | (v << (32 - n))) & 0xFFFFFFFF
        base = 0 if i["rn"] == 15 else r[i["rn"]]

        def _sx8(x: int) -> int:
            b = x & 0xFF
            return (b | 0xFFFFFF00) if b & 0x80 else b

        def _sx16(x: int) -> int:
            h = x & 0xFFFF
            return (h | 0xFFFF0000) if h & 0x8000 else h

        if kind in ("sxtab", "sxtb"):
            val = _sx8(v)
        elif kind in ("uxtab", "uxtb"):
            val = v & 0xFF
        elif kind in ("sxtah", "sxth"):
            val = _sx16(v)
        elif kind in ("uxtah", "uxth"):
            val = v & 0xFFFF
        elif kind == "sxtb16":
            val = ((_sx8(v >> 16) & 0xFFFF) << 16) | (_sx8(v) & 0xFFFF)
        elif kind == "uxtb16":
            val = ((v >> 16) & 0xFF00) | (v & 0xFF)
        else:
            raise ValueError(f"unknown extend kind {kind}")
        r[i["rd"]] = (base + val) & 0xFFFFFFFF
    elif op == "rev":
        v = r[i["rm"]]
        kind = i["kind"]
        if kind == "rev":
            val = ((v & 0xFF) << 24) | (((v >> 8) & 0xFF) << 16) | (((v >> 16) & 0xFF) << 8) | ((v >> 24) & 0xFF)
        elif kind == "rev16":
            val = ((v & 0x00FF00FF) << 8) | ((v >> 8) & 0x00FF00FF)
        elif kind == "rbit":
            x = v & 0xFFFFFFFF
            x = ((x & 0x55555555) << 1) | ((x >> 1) & 0x55555555)
            x = ((x & 0x33333333) << 2) | ((x >> 2) & 0x33333333)
            x = ((x & 0x0F0F0F0F) << 4) | ((x >> 4) & 0x0F0F0F0F)
            x = ((x & 0x00FF00FF) << 8) | ((x >> 8) & 0x00FF00FF)
            val = ((x >> 16) | (x << 16)) & 0xFFFFFFFF
        elif kind == "revsh":
            h = ((v & 0xFF) << 8) | ((v >> 8) & 0xFF)
            val = (h | 0xFFFF0000) & 0xFFFFFFFF if h & 0x8000 else h
        else:
            raise ValueError(f"unknown rev kind {kind}")
        r[i["rd"]] = val & 0xFFFFFFFF
    elif op == "vmrs":
        rt = i["rt"]
        if rt == 15:
            cpu.n = (cpu.fpscr >> 31) & 1
            cpu.z = (cpu.fpscr >> 30) & 1
            cpu.c = (cpu.fpscr >> 29) & 1
            cpu.v = (cpu.fpscr >> 28) & 1
        else:
            r[rt] = fpscr_read(cpu)
    elif op == "vmsr":
        fpscr_write(cpu, r[i["rt"]])
    elif op in ("vmov_s_r", "vmov_r_s"):
        sn, rt = i["sn"], i["rt"]
        if op == "vmov_s_r":
            cpu.vfp[sn * 4 : sn * 4 + 4] = struct.pack("<I", r[rt])
        else:
            r[rt] = struct.unpack_from("<I", cpu.vfp, sn * 4)[0]
    elif op in ("vmov_d_lane_r", "vmov_r_d_lane",
                "vmov_d16_lane_r", "vmov_r_d16_lane",
                "vmov_d8_lane_r", "vmov_r_d8_lane"):
        if op in ("vmov_d_lane_r", "vmov_r_d_lane"):
            width = 32
        elif op in ("vmov_d16_lane_r", "vmov_r_d16_lane"):
            width = 16
        else:
            width = 8
        nbytes = width // 8
        vd, idx, rt = i["vd"], i["index"], i["rt"]
        off = vd * 8 + idx * nbytes
        if op.startswith("vmov_d"):
            val = r[rt] & ((1 << width) - 1)
            cpu.vfp[off : off + nbytes] = val.to_bytes(nbytes, "little")
        else:
            r[rt] = int.from_bytes(cpu.vfp[off : off + nbytes], "little")
    elif op == "vdup_core":
        bits, eb = i["bits"], i["bits"] // 8
        total = 16 if i["q"] else 8
        val = r[i["rt"]] & ((1 << bits) - 1)
        unit = val.to_bytes(eb, "little")
        base = i["vd"] * 8
        for off in range(0, total, eb):
            cpu.vfp[base + off : base + off + eb] = unit
    elif op in ("vmov_f32", "vmov_f64"):
        vd, vm = i["vd"], i["vm"]
        width = 8 if op == "vmov_f64" else 4
        cpu.vfp[vd * width : vd * width + width] = bytes(
            cpu.vfp[vm * width : vm * width + width]
        )
    elif op == "vmov_f32_imm":
        struct.pack_into("<I", cpu.vfp, i["vd"] * 4, i["bits"] & 0xFFFFFFFF)
    elif op == "vmov_f64_imm":
        vd = i["vd"]
        cpu.vfp[vd * 8 : vd * 8 + 8] = int(i["bits"] & 0xFFFFFFFFFFFFFFFF).to_bytes(8, "little")
    elif op in ("vneg_f32", "vabs_f32", "vneg_f64", "vabs_f64"):
        double = op.endswith("f64")
        neg = op.startswith("vneg")
        vd, vm = i["vd"], i["vm"]
        if not double:
            w = struct.unpack_from("<I", cpu.vfp, vm * 4)[0]
            w = (w ^ 0x80000000) if neg else (w & 0x7FFFFFFF)
            struct.pack_into("<I", cpu.vfp, vd * 4, w & 0xFFFFFFFF)
        else:
            w = struct.unpack_from("<Q", cpu.vfp, vm * 8)[0]
            w = (w ^ (1 << 63)) if neg else (w & ((1 << 63) - 1))
            struct.pack_into("<Q", cpu.vfp, vd * 8, w & 0xFFFFFFFFFFFFFFFF)
    elif op in ("vmov_d_rr", "vmov_rr_d"):
        vd, rt, rt2 = i["vd"], i["rt"], i["rt2"]
        if op == "vmov_d_rr":
            cpu.vfp[vd * 8 : vd * 8 + 4] = struct.pack("<I", r[rt])
            cpu.vfp[vd * 8 + 4 : vd * 8 + 8] = struct.pack("<I", r[rt2])
        else:
            r[rt] = struct.unpack_from("<I", cpu.vfp, vd * 8)[0]
            r[rt2] = struct.unpack_from("<I", cpu.vfp, vd * 8 + 4)[0]
    elif op in ("vldr_f32", "vldr_f64", "vstr_f32", "vstr_f64"):
        rn = i["rn"]
        vd = i["vd"]
        elem = 8 if op.endswith("f64") else 4
        base = ((i["addr"] + 4) & ~3) if rn == 15 else r[rn]
        target = (base + i["imm"]) & 0xFFFFFFFF
        load = op.startswith("vldr")
        vfp_off = vd * elem
        for k in range(elem):
            a = (target + k) & 0xFFFFFFFF
            if load:
                cpu.vfp[vfp_off + k] = _read8(mem, a)
            else:
                _write8(mem, a, cpu.vfp[vfp_off + k])
    elif op in ("vldm", "vstm"):
        rn = i["rn"]
        base = r[rn]
        elem = i["elem"]
        count = i["count"]
        total = elem * count
        if i["mode"] == "ia":
            start = base
        else:
            start = (base - total) & 0xFFFFFFFF
        load = op == "vldm"
        for j in range(count):
            vfp_off = (i["vd"] + j) * elem
            for k in range(elem):
                a = (start + j * elem + k) & 0xFFFFFFFF
                if load:
                    cpu.vfp[vfp_off + k] = _read8(mem, a)
                else:
                    _write8(mem, a, cpu.vfp[vfp_off + k])
        if i["wback"]:
            if i["mode"] == "ia":
                r[rn] = (base + total) & 0xFFFFFFFF
            else:
                r[rn] = start
    elif op in ("vld1_lane", "vst1_lane"):
        base = r[i["rn"]]
        elem_bytes = i["elem_size"] // 8
        off = i["vd"] * 8 + i["index"] * elem_bytes
        is_load = op == "vld1_lane"
        for k in range(elem_bytes):
            addr = (base + k) & 0xFFFFFFFF
            if is_load:
                cpu.vfp[off + k] = _read8(mem, addr)
            else:
                _write8(mem, addr, cpu.vfp[off + k])
        if i["wback"]:
            if i["register_index"]:
                r[i["rn"]] = (base + r[i["rm"]]) & 0xFFFFFFFF
            else:
                r[i["rn"]] = (base + elem_bytes) & 0xFFFFFFFF
    elif op == "vld1_replicate":
        base = r[i["rn"]]
        eb = i["elem_size"] // 8
        count = i.get("count", 1)
        val = 0
        for k in range(eb):
            val |= _read8(mem, (base + k) & 0xFFFFFFFF) << (8 * k)
        vd = i["vd"]
        for off in range(0, 8 * count, eb):
            cpu.vfp[vd * 8 + off : vd * 8 + off + eb] = val.to_bytes(eb, "little")
        if i["wback"]:
            if i["register_index"]:
                r[i["rn"]] = (base + r[i["rm"]]) & 0xFFFFFFFF
            else:
                r[i["rn"]] = (base + eb) & 0xFFFFFFFF
    elif op in ("vld1_multi", "vst1_multi"):
        base = r[i["rn"]]
        vd = i["vd"]
        count = i["count"]
        is_load = op == "vld1_multi"
        for idx in range(count):
            off = 8 * (vd + idx)
            for k in range(8):
                addr = (base + 8 * idx + k) & 0xFFFFFFFF
                if is_load:
                    cpu.vfp[off + k] = _read8(mem, addr)
                else:
                    _write8(mem, addr, cpu.vfp[off + k])
        if i["wback"]:
            if i["register_index"]:
                r[i["rn"]] = (r[i["rn"]] + r[i["rm"]]) & 0xFFFFFFFF
            else:
                r[i["rn"]] = (base + 8 * count) & 0xFFFFFFFF
    elif op in ("vld2_multi", "vst2_multi", "vld3_multi", "vst3_multi",
                "vld4_multi", "vst4_multi"):
        base = r[i["rn"]]
        streams = int(op[3])
        spacing = i["spacing"]
        pairs = i["pairs"]
        eb = i["elem_size"] // 8
        elements = 8 // eb
        vd = i["vd"]
        is_load = op.startswith("vld")
        addr = base
        for pair in range(pairs):
            for e in range(elements):
                for s in range(streams):
                    dreg = vd + s * spacing + pair
                    off = dreg * 8 + e * eb
                    for k in range(eb):
                        if is_load:
                            cpu.vfp[off + k] = _read8(mem, (addr + k) & 0xFFFFFFFF)
                        else:
                            _write8(mem, (addr + k) & 0xFFFFFFFF, cpu.vfp[off + k])
                    addr = (addr + eb) & 0xFFFFFFFF
        if i["wback"]:
            if i["register_index"]:
                r[i["rn"]] = (base + r[i["rm"]]) & 0xFFFFFFFF
            else:
                r[i["rn"]] = (base + 8 * streams * pairs) & 0xFFFFFFFF
    elif op == "bkpt":
        raise RuntimeError(f"guest bkpt #{i['imm8']} at {i['addr']:#x}")
    elif op == "movw":
        r[i["rd"]] = i["imm16"] & 0xFFFF
    elif op == "movt":
        r[i["rd"]] = ((r[i["rd"]] & 0xFFFF) | ((i["imm16"] & 0xFFFF) << 16)) & 0xFFFFFFFF
    elif op in _WIDE_OPS:
        size, signed, is_load = _WIDE_OPS[op]
        base = r[i["rn"]]
        imm = i["imm"]
        if i["post"]:
            addr = base
            r[i["rn"]] = (base + imm) & 0xFFFFFFFF
        else:
            addr = (base + imm) & 0xFFFFFFFF
            if i["wb"]:
                r[i["rn"]] = addr
        if is_load:
            r[i["rd"]] = _load_wide(mem, addr, size, signed)
        else:
            _store_wide(mem, addr, r[i["rd"]], size)
    elif op.endswith("_wide_reg") and op[: -len("_reg")] in _WIDE_OPS:
        size, signed, is_load = _WIDE_OPS[op[: -len("_reg")]]
        addr = (r[i["rb"]] + ((r[i["ro"]] << i["shift"]) & 0xFFFFFFFF)) & 0xFFFFFFFF
        if is_load:
            r[i["rd"]] = _load_wide(mem, addr, size, signed)
        else:
            _store_wide(mem, addr, r[i["rd"]], size)
    elif op in ("ldrex", "ldrexb", "ldrexh"):
        addr = (r[i["rn"]] + i.get("imm", 0)) & 0xFFFFFFFF
        cpu.excl_addr = addr
        cpu.excl_valid = 1
        if op == "ldrex":
            r[i["rt"]] = _load32(mem, addr)
        elif op == "ldrexb":
            r[i["rt"]] = _read8(mem, addr)
        else:
            r[i["rt"]] = _load16(mem, addr)
    elif op in ("strex", "strexb", "strexh"):
        addr = (r[i["rn"]] + i.get("imm", 0)) & 0xFFFFFFFF
        ok = bool(cpu.excl_valid) and cpu.excl_addr == addr
        cpu.excl_valid = 0
        if ok:
            if op == "strex":
                _store32(mem, addr, r[i["rt"]])
            elif op == "strexb":
                _write8(mem, addr, r[i["rt"]] & 0xFF)
            else:
                _store16(mem, addr, r[i["rt"]] & 0xFFFF)
            r[i["rd"]] = 0
        else:
            r[i["rd"]] = 1
    elif op == "ldrexd":
        addr = r[i["rn"]]
        cpu.excl_addr = addr
        cpu.excl_valid = 1
        lo = _load32(mem, addr)
        hi = _load32(mem, (addr + 4) & 0xFFFFFFFF)
        r[i["rt"]] = lo
        r[i["rt2"]] = hi
    elif op == "strexd":
        addr = r[i["rn"]]
        ok = bool(cpu.excl_valid) and cpu.excl_addr == addr
        cpu.excl_valid = 0
        if ok:
            _store32(mem, addr, r[i["rt"]])
            _store32(mem, (addr + 4) & 0xFFFFFFFF, r[i["rt2"]])
            r[i["rd"]] = 0
        else:
            r[i["rd"]] = 1
    elif op == "clrex":
        cpu.excl_valid = 0
    elif op in ("dmb", "dsb", "isb"):
        pass
    elif op in ("tbb", "tbh"):
        rn = i["rn"]
        rm = i["rm"]
        base = (i["addr"] + 4) if rn == 15 else r[rn]
        if op == "tbb":
            off = _read8(mem, (base + r[rm]) & 0xFFFFFFFF)
        else:
            off = _load16(mem, (base + (r[rm] << 1)) & 0xFFFFFFFF)
        return (i["addr"] + 4 + (off << 1)) & 0xFFFFFFFF
    elif op in _DOUBLE_OPS:
        p, w, l = _DOUBLE_OPS[op]
        base = r[i["rn"]]
        imm = i["imm"]
        if p:
            addr = (base + imm) & 0xFFFFFFFF
            if w:
                r[i["rn"]] = addr
        else:
            addr = base
            r[i["rn"]] = (base + imm) & 0xFFFFFFFF
        if l:
            lo = _load32(mem, addr)
            hi = _load32(mem, (addr + 4) & 0xFFFFFFFF)
            r[i["rt"]] = lo
            r[i["rt2"]] = hi
        else:
            _store32(mem, addr, r[i["rt"]])
            _store32(mem, (addr + 4) & 0xFFFFFFFF, r[i["rt2"]])
    elif op == "add_sp":
        r[13] = (r[13] + i["imm7"] * 4) & 0xFFFFFFFF
    elif op == "sub_sp":
        r[13] = (r[13] - i["imm7"] * 4) & 0xFFFFFFFF
    elif op in ("push", "push_w"):
        regs = i["regs"]
        sp = (r[13] - 4 * len(regs)) & 0xFFFFFFFF
        for idx, reg in enumerate(regs):
            _store32(mem, (sp + 4 * idx) & 0xFFFFFFFF, r[reg])
        r[13] = sp
    elif op in ("pop", "pop_w"):
        regs = i["regs"]
        sp = r[13]
        vals = [
            (reg, _load32(mem, (sp + 4 * idx) & 0xFFFFFFFF))
            for idx, reg in enumerate(regs)
        ]
        r[13] = (sp + 4 * len(regs)) & 0xFFFFFFFF
        new_pc = None
        for reg, val in vals:
            if reg == 15:
                new_pc = val & ~1
                r[15] = new_pc & 0xFFFFFFFF
            else:
                r[reg] = val
        return new_pc
    elif op == "stmia":
        base = r[i["rb"]]
        regs = i["regs"]
        for idx, reg in enumerate(regs):
            _store32(mem, (base + 4 * idx) & 0xFFFFFFFF, r[reg])
        r[i["rb"]] = (base + 4 * len(regs)) & 0xFFFFFFFF
    elif op == "ldmia":
        base = r[i["rb"]]
        regs = i["regs"]
        vals = [_load32(mem, (base + 4 * idx) & 0xFFFFFFFF) for idx in range(len(regs))]
        for reg, val in zip(regs, vals):
            r[reg] = val
        if i["rb"] not in regs:
            r[i["rb"]] = (base + 4 * len(regs)) & 0xFFFFFFFF
    elif op == "clz":
        val = r[i["rm"]] & 0xFFFFFFFF
        r[i["rd"]] = 32 if val == 0 else 32 - val.bit_length()
    elif op in ("ubfx", "sbfx", "bfi", "bfc"):
        rd, rn, lsb, width = i["rd"], i["rn"], i["lsb"], i["width"]
        mask = (1 << width) - 1
        if op == "ubfx":
            r[rd] = (r[rn] >> lsb) & mask
        elif op == "sbfx":
            val = (r[rn] >> lsb) & mask
            if width < 32 and val & (1 << (width - 1)):
                val |= (~mask) & 0xFFFFFFFF
            r[rd] = val & 0xFFFFFFFF
        else:
            field_mask = (mask << lsb) & 0xFFFFFFFF
            if op == "bfc":
                r[rd] = r[rd] & ~field_mask & 0xFFFFFFFF
            else:
                r[rd] = ((r[rd] & ~field_mask) | ((r[rn] & mask) << lsb)) & 0xFFFFFFFF
    elif op in ("mul", "mla", "mls"):
        prod = (r[i["rn"]] * r[i["rm"]]) & 0xFFFFFFFF
        if op == "mul":
            val = prod
        elif op == "mla":
            val = (r[i["ra"]] + prod) & 0xFFFFFFFF
        else:
            val = (r[i["ra"]] - prod) & 0xFFFFFFFF
        r[i["rd"]] = val
    elif op in ("smmul", "smmulr", "smmla", "smmlar", "smmls", "smmlsr"):
        def s32(v):
            return v - 0x100000000 if v & 0x80000000 else v
        prod = s32(r[i["rn"]]) * s32(r[i["rm"]])
        if op in ("smmls", "smmlsr"):
            res = (s32(r[i["ra"]]) << 32) - prod
        elif op in ("smmla", "smmlar"):
            res = (s32(r[i["ra"]]) << 32) + prod
        else:
            res = prod
        if op.endswith("r"):
            res += 0x80000000
        r[i["rd"]] = (res >> 32) & 0xFFFFFFFF
    elif op in ("smulbb", "smulbt", "smultb", "smultt", "smulwb", "smulwt",
               "smlabb", "smlabt", "smlatb", "smlatt", "smlawb", "smlawt"):
        def s16(v):
            v &= 0xFFFF
            return v - 0x10000 if v & 0x8000 else v
        def s32(v):
            return v - 0x100000000 if v & 0x80000000 else v
        rn_val = r[i["rn"]]
        rm_val = r[i["rm"]]
        ra_val = r[i["ra"]]
        if op in ("smulwb", "smulwt", "smlawb", "smlawt"):
            half = s16((rm_val >> 16) & 0xFFFF if op.endswith("t") else rm_val & 0xFFFF)
            val = ((s32(rn_val) * half) >> 16) & 0xFFFFFFFF
            if op.startswith("smla"):
                val = (val + ra_val) & 0xFFFFFFFF
        else:
            a16 = s16((rn_val >> 16) & 0xFFFF if op[-2] == "t" else rn_val & 0xFFFF)
            b16 = s16((rm_val >> 16) & 0xFFFF if op[-1] == "t" else rm_val & 0xFFFF)
            val = (a16 * b16) & 0xFFFFFFFF
            if op.startswith("smla"):
                val = (val + ra_val) & 0xFFFFFFFF
        r[i["rd"]] = val
    elif op in ("umull", "smull", "umlal", "smlal"):
        a = r[i["rn"]]
        b = r[i["rm"]]
        if op in ("smull", "smlal"):
            sa = a - 0x100000000 if a & 0x80000000 else a
            sb = b - 0x100000000 if b & 0x80000000 else b
            prod = sa * sb
        else:
            prod = a * b
        if op in ("umlal", "smlal"):
            cur = r[i["rdlo"]] | (r[i["rdhi"]] << 32)
            prod += cur
        prod &= 0xFFFFFFFFFFFFFFFF
        r[i["rdlo"]] = prod & 0xFFFFFFFF
        r[i["rdhi"]] = (prod >> 32) & 0xFFFFFFFF
    elif op in ("ldm_w", "stm_w"):
        rn = i["rn"]
        regs = i["regs"]
        base = r[rn]
        n = len(regs)
        start = (base - 4 * n) & 0xFFFFFFFF if i["db"] else base
        if op == "ldm_w":
            vals = [_load32(mem, (start + 4 * idx) & 0xFFFFFFFF) for idx in range(n)]
            new_pc = None
            for reg, val in zip(regs, vals):
                if reg == 15:
                    new_pc = val & ~1
                    r[15] = new_pc & 0xFFFFFFFF
                else:
                    r[reg] = val
            if i["wback"] and rn not in regs:
                r[rn] = start if i["db"] else (base + 4 * n) & 0xFFFFFFFF
            return new_pc
        for idx, reg in enumerate(regs):
            _store32(mem, (start + 4 * idx) & 0xFFFFFFFF, r[reg])
        if i["wback"] and rn not in regs:
            r[rn] = start if i["db"] else (base + 4 * n) & 0xFFFFFFFF
    elif op in ("neon_vhadd_i", "neon_vhsub_i", "neon_vqadd_i", "neon_vqsub_i"):
        width = i["bits"]
        eb = width // 8
        lanes = (16 if i["q"] else 8) // eb
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        mask = (1 << width) - 1
        smax = mask >> 1
        smin = -smax - 1
        unsigned = i["unsigned"]
        is_sub = op in ("neon_vhsub_i", "neon_vqsub_i")
        is_sat = op in ("neon_vqadd_i", "neon_vqsub_i")
        for lane in range(lanes):
            offn = vn * 8 + lane * eb
            offm = vm * 8 + lane * eb
            a = int.from_bytes(cpu.vfp[offn : offn + eb], "little")
            b = int.from_bytes(cpu.vfp[offm : offm + eb], "little")
            if is_sat:
                if unsigned:
                    if is_sub:
                        if a < b:
                            out = 0
                            cpu.q = 1
                        else:
                            out = a - b
                    else:
                        s = a + b
                        if s > mask:
                            out = mask
                            cpu.q = 1
                        else:
                            out = s
                else:
                    sa = a - (1 << width) if a & (1 << (width - 1)) else a
                    sb = b - (1 << width) if b & (1 << (width - 1)) else b
                    sraw = (sa - sb) if is_sub else (sa + sb)
                    if sraw > smax:
                        out = smax
                        cpu.q = 1
                    elif sraw < smin:
                        out = smin & mask
                        cpu.q = 1
                    else:
                        out = sraw & mask
            else:
                if unsigned:
                    hraw = (a - b) if is_sub else (a + b)
                else:
                    sa = a - (1 << width) if a & (1 << (width - 1)) else a
                    sb = b - (1 << width) if b & (1 << (width - 1)) else b
                    hraw = (sa - sb) if is_sub else (sa + sb)
                out = (hraw >> 1) & mask
            offd = vd * 8 + lane * eb
            cpu.vfp[offd : offd + eb] = (out & mask).to_bytes(eb, "little")
    elif op in ("neon_vmax_i", "neon_vmin_i"):
        width = i["bits"]
        eb = width // 8
        lanes = (16 if i["q"] else 8) // eb
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        is_min = op == "neon_vmin_i"
        unsigned = i["unsigned"]
        for lane in range(lanes):
            offn = vn * 8 + lane * eb
            offm = vm * 8 + lane * eb
            a = int.from_bytes(cpu.vfp[offn : offn + eb], "little")
            b = int.from_bytes(cpu.vfp[offm : offm + eb], "little")
            if unsigned:
                choose_a = a <= b if is_min else a >= b
            else:
                sa = a - (1 << width) if a & (1 << (width - 1)) else a
                sb = b - (1 << width) if b & (1 << (width - 1)) else b
                choose_a = sa <= sb if is_min else sa >= sb
            out = a if choose_a else b
            offd = vd * 8 + lane * eb
            cpu.vfp[offd : offd + eb] = out.to_bytes(eb, "little")
    elif op in ("neon_vqdmulh", "neon_vqrdmulh"):
        width = i["bits"]
        eb = width // 8
        lanes = (16 if i["q"] else 8) // eb
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        mask = (1 << width) - 1
        smax = mask >> 1
        smin = -smax - 1
        rnd = (1 << (width - 2)) if op == "neon_vqrdmulh" else 0
        for lane in range(lanes):
            offn = vn * 8 + lane * eb
            offm = vm * 8 + lane * eb
            a = int.from_bytes(cpu.vfp[offn : offn + eb], "little")
            b = int.from_bytes(cpu.vfp[offm : offm + eb], "little")
            sa = a - (1 << width) if a & (1 << (width - 1)) else a
            sb = b - (1 << width) if b & (1 << (width - 1)) else b
            r = (sa * sb + rnd) >> (width - 1)
            if r > smax:
                r = smax
                cpu.q = 1
            elif r < smin:
                r = smin
                cpu.q = 1
            offd = vd * 8 + lane * eb
            cpu.vfp[offd : offd + eb] = (r & mask).to_bytes(eb, "little")
    elif op in ("neon_vqdmulh_scalar", "neon_vqrdmulh_scalar"):
        width = i["bits"]
        eb = width // 8
        lanes = (16 if i["q"] else 8) // eb
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        mask = (1 << width) - 1
        smax = mask >> 1
        smin = -smax - 1
        rnd = (1 << (width - 2)) if op == "neon_vqrdmulh_scalar" else 0
        offm = vm * 8 + i["lane"] * eb
        b = int.from_bytes(cpu.vfp[offm : offm + eb], "little")
        sb = b - (1 << width) if b & (1 << (width - 1)) else b
        for lane in range(lanes):
            offn = vn * 8 + lane * eb
            a = int.from_bytes(cpu.vfp[offn : offn + eb], "little")
            sa = a - (1 << width) if a & (1 << (width - 1)) else a
            r = (sa * sb + rnd) >> (width - 1)
            if r > smax:
                r = smax
                cpu.q = 1
            elif r < smin:
                r = smin
                cpu.q = 1
            offd = vd * 8 + lane * eb
            cpu.vfp[offd : offd + eb] = (r & mask).to_bytes(eb, "little")
    elif op in ("neon_vqneg_i", "neon_vqabs_i"):
        width = i["bits"]
        eb = width // 8
        lanes = (16 if i["q"] else 8) // eb
        vd, vm = i["vd"], i["vm"]
        mask = (1 << width) - 1
        smax = mask >> 1
        smin = -smax - 1
        is_neg = op == "neon_vqneg_i"
        for lane in range(lanes):
            offm = vm * 8 + lane * eb
            a = int.from_bytes(cpu.vfp[offm : offm + eb], "little")
            sa = a - (1 << width) if a & (1 << (width - 1)) else a
            r = -sa if is_neg else abs(sa)
            if r > smax:
                r = smax
                cpu.q = 1
            elif r < smin:
                r = smin
                cpu.q = 1
            offd = vd * 8 + lane * eb
            cpu.vfp[offd : offd + eb] = (r & mask).to_bytes(eb, "little")
    elif op in ("neon_vshl_i", "neon_vshr_s", "neon_vshr_u", "neon_vsra_s", "neon_vsra_u", "neon_vsli", "neon_vsri"):
        width = i["width"]
        imm = i["imm"]
        q = i["q"]
        nbytes = width // 8
        total = 128 if q else 64
        lanes = total // width
        vd, vn = i["vd"], i["vn"]
        mask = (1 << width) - 1
        for lane in range(lanes):
            offn = vn * 8 + lane * nbytes
            offd = vd * 8 + lane * nbytes
            a = int.from_bytes(cpu.vfp[offn : offn + nbytes], "little")
            d = int.from_bytes(cpu.vfp[offd : offd + nbytes], "little")
            if op == "neon_vshl_i":
                res = ((a << imm) & mask) if imm < 64 else 0
            elif op == "neon_vsli":
                lowmask = 0 if imm == 0 else (mask if imm >= 64 else (1 << imm) - 1)
                res = (((a << imm) & mask) if imm < 64 else 0) | (d & lowmask)
            else:
                if op.endswith("_u"):
                    sh = (a >> imm) if imm < 64 else 0
                else:
                    sign = (a >> (width - 1)) & 1
                    if imm >= width:
                        sh = mask if sign else 0
                    else:
                        sh = (a >> imm) if imm < 64 else 0
                        if sign and imm > 0:
                            sh |= mask & ~((1 << (width - imm)) - 1)
                if op in ("neon_vshr_s", "neon_vshr_u"):
                    res = sh & mask
                elif op in ("neon_vsra_s", "neon_vsra_u"):
                    res = (d + sh) & mask
                else:  # neon_vsri
                    shbits = (width - imm) if imm < width else 0
                    lowmask = mask if shbits >= 64 else ((1 << shbits) - 1)
                    topmask = mask ^ (lowmask & mask)
                    res = (((a >> imm) & mask) if imm < 64 else 0) | (d & topmask)
            res &= mask
            cpu.vfp[offd : offd + nbytes] = res.to_bytes(nbytes, "little")
    elif op == "neon_vmvn":
        nb = 16 if i["q"] else 8
        vd, vm = i["vd"], i["vm"]
        for k in range(nb):
            cpu.vfp[vd * 8 + k] = (~cpu.vfp[vm * 8 + k]) & 0xFF
    elif op == "neon_vrev":
        eb = i["elem"] // 8
        revb = i["reverse"]
        nb = 16 if i["q"] else 8
        chunk_bytes = revb // 8
        elems = revb // (eb * 8)
        chunks = nb // chunk_bytes
        vd, vm = i["vd"], i["vm"]
        src = bytes(cpu.vfp[vm * 8 : vm * 8 + nb])
        for ci in range(chunks):
            for ei in range(elems):
                src_elem = ci * elems + (elems - 1 - ei)
                dst_off = vd * 8 + ci * chunk_bytes + ei * eb
                cpu.vfp[dst_off : dst_off + eb] = src[src_elem * eb : src_elem * eb + eb]
    elif op in ("neon_vrecpe", "neon_vrsqrte"):
        lanes = 4 if i["q"] else 2
        vd, vm = i["vd"], i["vm"]
        kind = 1 if op == "neon_vrsqrte" else 0
        for lane in range(lanes):
            off = vm * 8 + 4 * lane
            raw = int.from_bytes(cpu.vfp[off : off + 4], "little")
            sign = raw & 0x80000000
            ab = raw & 0x7FFFFFFF
            if ab == 0:
                out = sign | 0x7F800000
            elif ab >= 0x7F800000:
                out = 0x7FC00000 if ab > 0x7F800000 else sign
            elif kind == 1 and sign:
                out = 0x7FC00000
            else:
                if kind == 0:
                    gb = (0x7EF311C3 - ab) | sign
                else:
                    gb = (0x5F3759DF - (ab >> 1)) | sign
                x = struct.unpack("<f", raw.to_bytes(4, "little"))[0]
                y = struct.unpack("<f", (gb & 0xFFFFFFFF).to_bytes(4, "little"))[0]
                if kind == 0:
                    for _ in range(2):
                        t = _f32(x * y)
                        t = _f32(2.0 - t)
                        y = _f32(y * t)
                else:
                    for _ in range(2):
                        t = _f32(_f32(_f32(0.5 * x) * y) * y)
                        t = _f32(1.5 - t)
                        y = _f32(y * t)
                out = struct.unpack("<I", struct.pack("<f", y))[0]
            cpu.vfp[vd * 8 + 4 * lane : vd * 8 + 4 * lane + 4] = out.to_bytes(4, "little")
    elif op == "neon_vdup":
        vd, vm = i["vd"], i["vm"]
        eb = i["bits"] // 8
        src = vm * 8 + i["index"] * eb
        val = bytes(cpu.vfp[src : src + eb])
        total = 16 if i["q"] else 8
        for off in range(0, total, eb):
            cpu.vfp[vd * 8 + off : vd * 8 + off + eb] = val
    elif op in ("neon_vtbl", "neon_vtbx"):
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        length = i["length"]
        snapshot = bytes(cpu.vfp[vm * 8 : vm * 8 + 8])
        table = bytearray()
        for r in range(length):
            off = (vn + r) * 8
            table += bytes(cpu.vfp[off : off + 8])
        old = bytes(cpu.vfp[vd * 8 : vd * 8 + 8])
        out = bytearray(8)
        for k in range(8):
            idx = snapshot[k]
            if idx < 8 * length:
                out[k] = table[idx]
            elif op == "neon_vtbx":
                out[k] = old[k]
            else:
                out[k] = 0
        cpu.vfp[vd * 8 : vd * 8 + 8] = out
    elif op in ("neon_vmovn", "neon_vqmovn", "neon_vqmovn_u", "neon_vqmovun"):
        vd, vm = i["vd"], i["vm"]
        width = i["bits"]
        sb = width // 8
        db = sb // 2
        lanes = 128 // width
        snapshot = bytes(cpu.vfp[vm * 8 : vm * 8 + 16])
        dmask = (1 << (db * 8)) - 1
        dsmax = (1 << (db * 8 - 1)) - 1
        dsmin = -(1 << (db * 8 - 1))
        for lane in range(lanes):
            raw = int.from_bytes(snapshot[lane * sb : lane * sb + sb], "little")
            if op == "neon_vmovn":
                val = raw
            elif op == "neon_vqmovn_u":
                val = raw
                if val > dmask:
                    val = dmask
                    cpu.q = 1
            else:
                sval = raw - (1 << width) if raw & (1 << (width - 1)) else raw
                if op == "neon_vqmovun":
                    if sval > dmask:
                        val = dmask
                        cpu.q = 1
                    elif sval < 0:
                        val = 0
                        cpu.q = 1
                    else:
                        val = sval
                else:
                    if sval > dsmax:
                        val = dsmax
                        cpu.q = 1
                    elif sval < dsmin:
                        val = dsmin
                        cpu.q = 1
                    else:
                        val = sval
            dst = vd * 8 + lane * db
            cpu.vfp[dst : dst + db] = (val & dmask).to_bytes(db, "little")
    elif op == "neon_vcmp0":
        lanes = 4 if i["q"] else 2
        vd, vm = i["vd"], i["vm"]
        pred = i["pred"]
        kinds = {"gt": 0, "ge": 1, "eq": 2, "le": 3, "lt": 4}
        kind = kinds[pred]
        for lane in range(lanes):
            off = vm * 8 + 4 * lane
            a = struct.unpack_from("<f", cpu.vfp, off)[0]
            if kind == 0:
                cond = a > 0.0
            elif kind == 1:
                cond = a >= 0.0
            elif kind == 2:
                cond = a == 0.0
            elif kind == 3:
                cond = a <= 0.0
            else:
                cond = a < 0.0
            out = 0xFFFFFFFF if cond else 0
            struct.pack_into("<I", cpu.vfp, vd * 8 + 4 * lane, out)
    elif op == "neon_vcmp0_i":
        width = i["bits"]
        eb = width // 8
        total = 16 if i["q"] else 8
        lanes = total // eb
        vd, vm = i["vd"], i["vm"]
        pred = i["pred"]
        mask = (1 << width) - 1
        for lane in range(lanes):
            src = vm * 8 + lane * eb
            a = int.from_bytes(cpu.vfp[src : src + eb], "little")
            sa = a - (1 << width) if a & (1 << (width - 1)) else a
            if pred == "eq":
                cond = a == 0
            elif pred == "gt":
                cond = sa > 0
            elif pred == "ge":
                cond = sa >= 0
            elif pred == "le":
                cond = sa <= 0
            else:
                cond = sa < 0
            out = mask if cond else 0
            dst = vd * 8 + lane * eb
            cpu.vfp[dst : dst + eb] = out.to_bytes(eb, "little")
    elif op in ("neon_vtrn", "neon_vzip", "neon_vuzp"):
        eb = i["bits"] // 8
        total = 16 if i["q"] else 8
        n = total // eb
        vd, vm = i["vd"], i["vm"]
        a = [bytes(cpu.vfp[vd * 8 + k * eb : vd * 8 + k * eb + eb]) for k in range(n)]
        b = [bytes(cpu.vfp[vm * 8 + k * eb : vm * 8 + k * eb + eb]) for k in range(n)]
        da = [b""] * n
        db = [b""] * n
        if op == "neon_vtrn":
            chunk = 8 // eb
            pairs = chunk // 2
            chunks = n // chunk
            for ci in range(chunks):
                for p in range(pairs):
                    i0 = ci * chunk + 2 * p
                    i1 = i0 + 1
                    da[i0] = a[i0]
                    da[i1] = b[i0]
                    db[i0] = a[i1]
                    db[i1] = b[i1]
        elif op == "neon_vzip":
            for idx in range(n):
                pos = 2 * idx
                if pos < n:
                    da[pos] = a[idx]
                    da[pos + 1] = b[idx]
                else:
                    db[pos - n] = a[idx]
                    db[pos - n + 1] = b[idx]
        else:
            for idx in range(n):
                je = 2 * idx
                jo = je + 1
                da[idx] = a[je] if je < n else b[je - n]
                db[idx] = a[jo] if jo < n else b[jo - n]
        for k in range(n):
            cpu.vfp[vd * 8 + k * eb : vd * 8 + k * eb + eb] = da[k]
            cpu.vfp[vm * 8 + k * eb : vm * 8 + k * eb + eb] = db[k]
    elif op == "neon_vext":
        nb = 16 if i["q"] else 8
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        src = bytes(cpu.vfp[vn * 8 : vn * 8 + nb]) + bytes(cpu.vfp[vm * 8 : vm * 8 + nb])
        off = i["byte_off"]
        cpu.vfp[vd * 8 : vd * 8 + nb] = src[off : off + nb]
    elif op in ("neon_vaddl", "neon_vsubl", "neon_vaddw", "neon_vsubw"):
        width = i["bits"]
        sb = width // 8
        db = sb * 2
        lanes = 64 // width
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        unsigned = i["unsigned"]
        mask = (1 << (db * 8)) - 1
        add = op in ("neon_vaddl", "neon_vaddw")
        wide_a = op in ("neon_vaddw", "neon_vsubw")
        snap_n = bytes(cpu.vfp[vn * 8 : vn * 8 + (16 if wide_a else 8)])
        snap_m = bytes(cpu.vfp[vm * 8 : vm * 8 + 8])
        for lane in range(lanes):
            if wide_a:
                a = int.from_bytes(snap_n[lane * db : lane * db + db], "little")
                b = int.from_bytes(snap_m[lane * sb : lane * sb + sb], "little")
                if not unsigned and b & (1 << (sb * 8 - 1)):
                    b -= 1 << (sb * 8)
            else:
                a = int.from_bytes(snap_n[lane * sb : lane * sb + sb], "little")
                b = int.from_bytes(snap_m[lane * sb : lane * sb + sb], "little")
                if not unsigned:
                    if a & (1 << (sb * 8 - 1)):
                        a -= 1 << (sb * 8)
                    if b & (1 << (sb * 8 - 1)):
                        b -= 1 << (sb * 8)
            res = (a + b) if add else (a - b)
            res &= mask
            dst = vd * 8 + lane * db
            cpu.vfp[dst : dst + db] = res.to_bytes(db, "little")
    elif op in ("neon_vmull", "neon_vmlal", "neon_vmlsl"):
        width = i["bits"]
        sb = width // 8
        db = sb * 2
        lanes = 64 // width
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        unsigned = i["unsigned"]
        mask = (1 << (db * 8)) - 1
        snap_n = bytes(cpu.vfp[vn * 8 : vn * 8 + 8])
        snap_m = bytes(cpu.vfp[vm * 8 : vm * 8 + 8])
        snap_d = bytes(cpu.vfp[vd * 8 : vd * 8 + 16])
        for lane in range(lanes):
            a = int.from_bytes(snap_n[lane * sb : lane * sb + sb], "little")
            b = int.from_bytes(snap_m[lane * sb : lane * sb + sb], "little")
            if not unsigned:
                if a & (1 << (sb * 8 - 1)):
                    a -= 1 << (sb * 8)
                if b & (1 << (sb * 8 - 1)):
                    b -= 1 << (sb * 8)
            prod = a * b
            if op == "neon_vmull":
                res = prod
            else:
                dval = int.from_bytes(snap_d[lane * db : lane * db + db], "little")
                res = dval + prod if op == "neon_vmlal" else dval - prod
            res &= mask
            dst = vd * 8 + lane * db
            cpu.vfp[dst : dst + db] = res.to_bytes(db, "little")
    elif op in ("neon_vaddhn", "neon_vraddhn", "neon_vsubhn", "neon_vrsubhn"):
        bits = i["bits"]
        sb = bits // 8
        db = sb // 2
        lanes = 128 // bits
        src_mask = (1 << bits) - 1
        dst_mask = (1 << (db * 8)) - 1
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        snap_n = bytes(cpu.vfp[vn * 8 : vn * 8 + 16])
        snap_m = bytes(cpu.vfp[vm * 8 : vm * 8 + 16])
        add = op in ("neon_vaddhn", "neon_vraddhn")
        rnd = (1 << (db * 8 - 1)) if op in ("neon_vraddhn", "neon_vrsubhn") else 0
        for lane in range(lanes):
            a = int.from_bytes(snap_n[lane * sb : lane * sb + sb], "little")
            b = int.from_bytes(snap_m[lane * sb : lane * sb + sb], "little")
            raw = ((a + b) if add else (a - b)) + rnd
            raw &= src_mask
            res = (raw >> (db * 8)) & dst_mask
            dst = vd * 8 + lane * db
            cpu.vfp[dst : dst + db] = res.to_bytes(db, "little")
    elif op in ("neon_vqdmlal", "neon_vqdmlsl", "neon_vqdmull"):
        bits = i["bits"]
        sb = bits // 8
        db = sb * 2
        dbits = db * 8
        lanes = 64 // bits
        d_mask = (1 << dbits) - 1
        d_smax = (1 << (dbits - 1)) - 1
        d_smin = -(1 << (dbits - 1))
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        snap_n = bytes(cpu.vfp[vn * 8 : vn * 8 + 8])
        snap_m = bytes(cpu.vfp[vm * 8 : vm * 8 + 8])
        snap_d = bytes(cpu.vfp[vd * 8 : vd * 8 + 16])
        for lane in range(lanes):
            a = int.from_bytes(snap_n[lane * sb : lane * sb + sb], "little")
            b = int.from_bytes(snap_m[lane * sb : lane * sb + sb], "little")
            if a & (1 << (bits - 1)):
                a -= 1 << bits
            if b & (1 << (bits - 1)):
                b -= 1 << bits
            prod = 2 * a * b
            sat = False
            if prod > d_smax:
                prod = d_smax
                sat = True
            elif prod < d_smin:
                prod = d_smin
                sat = True
            if op != "neon_vqdmull":
                dval = int.from_bytes(snap_d[lane * db : lane * db + db], "little")
                if dval & (1 << (dbits - 1)):
                    dval -= 1 << dbits
                res = dval + prod if op == "neon_vqdmlal" else dval - prod
                if res > d_smax:
                    res = d_smax
                    sat = True
                elif res < d_smin:
                    res = d_smin
                    sat = True
            else:
                res = prod
            if sat:
                cpu.q = 1
            dst = vd * 8 + lane * db
            cpu.vfp[dst : dst + db] = (res & d_mask).to_bytes(db, "little")
    elif op in ("neon_vshrn", "neon_vrshrn", "neon_vqshrn", "neon_vqrshrn",
                "neon_vqshrn_u", "neon_vqrshrn_u", "neon_vqshrun", "neon_vqrshrun"):
        width = i["width"]
        sb = width // 8
        db = sb // 2
        lanes = 128 // width
        vd, vm = i["vd"], i["vm"]
        imm = i["imm"]
        snapshot = bytes(cpu.vfp[vm * 8 : vm * 8 + 16])
        dmask = (1 << (db * 8)) - 1
        dsmax = (1 << (db * 8 - 1)) - 1
        dsmin = -(1 << (db * 8 - 1))
        rounded = op in ("neon_vrshrn", "neon_vqrshrn", "neon_vqrshrn_u", "neon_vqrshrun")
        signed_src = op in ("neon_vqshrn", "neon_vqrshrn", "neon_vqshrun", "neon_vqrshrun")
        saturating = op not in ("neon_vshrn", "neon_vrshrn")
        unsigned_dst = op in ("neon_vqshrn_u", "neon_vqrshrn_u", "neon_vqshrun", "neon_vqrshrun")
        for lane in range(lanes):
            src = lane * sb
            raw = int.from_bytes(snapshot[src : src + sb], "little")
            if signed_src:
                val = raw - (1 << width) if raw & (1 << (width - 1)) else raw
            else:
                val = raw
            if rounded:
                val = (val + (1 << (imm - 1))) >> imm
            else:
                val = val >> imm
            if saturating:
                if unsigned_dst:
                    if val > dmask:
                        val = dmask
                        cpu.q = 1
                    elif val < 0:
                        val = 0
                        cpu.q = 1
                else:
                    if val > dsmax:
                        val = dsmax
                        cpu.q = 1
                    elif val < dsmin:
                        val = dsmin
                        cpu.q = 1
            res = val & dmask
            dst = vd * 8 + lane * db
            cpu.vfp[dst : dst + db] = res.to_bytes(db, "little")
    elif op in ("neon_vmla_f32_scalar", "neon_vmls_f32_scalar", "neon_vmul_f32_scalar"):
        lanes = 4 if i["q"] else 2
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        b = struct.unpack_from("<f", cpu.vfp, vm * 8 + 4 * i["lane"])[0]
        for lane in range(lanes):
            a = struct.unpack_from("<f", cpu.vfp, vn * 8 + 4 * lane)[0]
            d = struct.unpack_from("<f", cpu.vfp, vd * 8 + 4 * lane)[0]
            p = _f32(a * b)
            if op == "neon_vmla_f32_scalar":
                r = _f32(d + p)
            elif op == "neon_vmls_f32_scalar":
                r = _f32(d - p)
            else:
                r = p
            struct.pack_into("<f", cpu.vfp, vd * 8 + 4 * lane, r)
    elif op in ("neon_vmla_i_scalar", "neon_vmls_i_scalar", "neon_vmul_i_scalar"):
        width = i["bits"]
        eb = width // 8
        total = 16 if i["q"] else 8
        lanes = total // eb
        mask = (1 << width) - 1
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        src = bytes(cpu.vfp[vm * 8 : vm * 8 + 8])
        lane_idx = i["lane"]
        b = int.from_bytes(src[lane_idx * eb : lane_idx * eb + eb], "little")
        for lane in range(lanes):
            src = vn * 8 + lane * eb
            a = int.from_bytes(cpu.vfp[src : src + eb], "little")
            dst = vd * 8 + lane * eb
            d = int.from_bytes(cpu.vfp[dst : dst + eb], "little")
            p = (a * b) & mask
            if op == "neon_vmla_i_scalar":
                res = (d + p) & mask
            elif op == "neon_vmls_i_scalar":
                res = (d - p) & mask
            else:
                res = p
            cpu.vfp[dst : dst + eb] = res.to_bytes(eb, "little")
    elif op in ("neon_vmull_scalar", "neon_vmlal_scalar", "neon_vmlsl_scalar"):
        bits = i["bits"]
        sb = bits // 8
        db = sb * 2
        dbits = db * 8
        lanes = 64 // bits
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        unsigned = i["unsigned"]
        mask = (1 << dbits) - 1
        src_m = bytes(cpu.vfp[vm * 8 : vm * 8 + 8])
        b = int.from_bytes(src_m[i["lane"] * sb : i["lane"] * sb + sb], "little")
        if not unsigned and b & (1 << (bits - 1)):
            b -= 1 << bits
        snap_n = bytes(cpu.vfp[vn * 8 : vn * 8 + 8])
        snap_d = bytes(cpu.vfp[vd * 8 : vd * 8 + 16])
        for lane in range(lanes):
            a = int.from_bytes(snap_n[lane * sb : lane * sb + sb], "little")
            if not unsigned and a & (1 << (bits - 1)):
                a -= 1 << bits
            prod = a * b
            if op == "neon_vmull_scalar":
                res = prod
            else:
                dval = int.from_bytes(snap_d[lane * db : lane * db + db], "little")
                res = dval + prod if op == "neon_vmlal_scalar" else dval - prod
            dst = vd * 8 + lane * db
            cpu.vfp[dst : dst + db] = (res & mask).to_bytes(db, "little")
    elif op == "neon_vshl_reg":
        width = i["bits"]
        eb = width // 8
        total = 16 if i["q"] else 8
        lanes = total // eb
        vd, shift_vn, data_vm = i["vd"], i["vn"], i["vm"]
        unsigned = i["unsigned"]
        mask = (1 << width) - 1
        for lane in range(lanes):
            data = int.from_bytes(cpu.vfp[data_vm * 8 + lane * eb : data_vm * 8 + lane * eb + eb], "little")
            shbits = int.from_bytes(cpu.vfp[shift_vn * 8 + lane * eb : shift_vn * 8 + lane * eb + eb], "little")
            if unsigned:
                res = 0 if shbits >= width else ((data << shbits) & mask)
            else:
                sh = shbits - (1 << width) if shbits & (1 << (width - 1)) else shbits
                if sh >= 0:
                    res = 0 if sh >= width else ((data << sh) & mask)
                else:
                    rshift = -sh
                    if rshift >= width:
                        res = mask if (data >> (width - 1)) & 1 else 0
                    else:
                        sd = data - (1 << width) if data & (1 << (width - 1)) else data
                        res = (sd >> rshift) & mask
            dst = vd * 8 + lane * eb
            cpu.vfp[dst : dst + eb] = res.to_bytes(eb, "little")
    elif op in ("neon_vcgt_i", "neon_vcge_i", "neon_vceq_i", "neon_vtst"):
        width = i["bits"]
        eb = width // 8
        total = 16 if i["q"] else 8
        lanes = total // eb
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        unsigned = i.get("unsigned", False)
        mask = (1 << width) - 1
        for lane in range(lanes):
            a = int.from_bytes(cpu.vfp[vn * 8 + lane * eb : vn * 8 + lane * eb + eb], "little")
            b = int.from_bytes(cpu.vfp[vm * 8 + lane * eb : vm * 8 + lane * eb + eb], "little")
            if op in ("neon_vcgt_i", "neon_vcge_i"):
                if unsigned:
                    cond = (a > b) if op == "neon_vcgt_i" else (a >= b)
                else:
                    sa = a - (1 << width) if a & (1 << (width - 1)) else a
                    sb = b - (1 << width) if b & (1 << (width - 1)) else b
                    cond = (sa > sb) if op == "neon_vcgt_i" else (sa >= sb)
            elif op == "neon_vceq_i":
                cond = a == b
            else:
                cond = (a & b) != 0
            out = mask if cond else 0
            dst = vd * 8 + lane * eb
            cpu.vfp[dst : dst + eb] = out.to_bytes(eb, "little")
    elif op in ("neon_vcgt_f32", "neon_vcge_f32", "neon_vceq_f32"):
        lanes = 4 if i["q"] else 2
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        for lane in range(lanes):
            a = struct.unpack_from("<f", cpu.vfp, vn * 8 + 4 * lane)[0]
            b = struct.unpack_from("<f", cpu.vfp, vm * 8 + 4 * lane)[0]
            if op == "neon_vcgt_f32":
                cond = a > b
            elif op == "neon_vcge_f32":
                cond = a >= b
            else:
                cond = a == b
            out = 0xFFFFFFFF if cond else 0
            struct.pack_into("<I", cpu.vfp, vd * 8 + 4 * lane, out)
    elif op in ("neon_vrecps_f32", "neon_vrsqrts_f32"):
        lanes = 4 if i["q"] else 2
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        for lane in range(lanes):
            a = struct.unpack_from("<f", cpu.vfp, vn * 8 + 4 * lane)[0]
            b = struct.unpack_from("<f", cpu.vfp, vm * 8 + 4 * lane)[0]
            p = _f32(a * b)
            if op == "neon_vrecps_f32":
                r = _f32(2.0 - p)
            else:
                r = _f32(_f32(3.0 - p) * 0.5)
            struct.pack_into("<f", cpu.vfp, vd * 8 + 4 * lane, r)
    elif op in ("neon_vpadd_i", "neon_vpmax_i", "neon_vpmin_i"):
        width = i["bits"]
        eb = width // 8
        src_lanes = 64 // width
        pairs = src_lanes // 2
        mask = (1 << width) - 1
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        unsigned = i.get("unsigned", False)
        out = [0] * src_lanes
        for side, base in enumerate((vn, vm)):
            for p in range(pairs):
                a = int.from_bytes(cpu.vfp[base * 8 + (2 * p) * eb : base * 8 + (2 * p) * eb + eb], "little")
                b = int.from_bytes(cpu.vfp[base * 8 + (2 * p + 1) * eb : base * 8 + (2 * p + 1) * eb + eb], "little")
                if op == "neon_vpadd_i":
                    res = (a + b) & mask
                elif unsigned:
                    res = (a if a > b else b) if op == "neon_vpmax_i" else (a if a < b else b)
                else:
                    sa = a - (1 << width) if a & (1 << (width - 1)) else a
                    sb = b - (1 << width) if b & (1 << (width - 1)) else b
                    if op == "neon_vpmax_i":
                        res = a if sa > sb else b
                    else:
                        res = a if sa < sb else b
                out[side * pairs + p] = res
        for k in range(src_lanes):
            dst = vd * 8 + k * eb
            cpu.vfp[dst : dst + eb] = out[k].to_bytes(eb, "little")
    elif op in ("neon_vpadd_f32", "neon_vpmax_f32", "neon_vpmin_f32"):
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        res_bytes = [0, 0]
        for side, base in enumerate((vn, vm)):
            o0 = base * 8
            o1 = base * 8 + 4
            b0 = int.from_bytes(cpu.vfp[o0 : o0 + 4], "little")
            b1 = int.from_bytes(cpu.vfp[o1 : o1 + 4], "little")
            if op == "neon_vpadd_f32":
                f0 = struct.unpack("<f", b0.to_bytes(4, "little"))[0]
                f1 = struct.unpack("<f", b1.to_bytes(4, "little"))[0]
                r = _f32(f0 + f1)
                res = struct.unpack("<I", struct.pack("<f", r))[0]
            else:
                fa = struct.unpack("<f", b0.to_bytes(4, "little"))[0]
                fb = struct.unpack("<f", b1.to_bytes(4, "little"))[0]
                is_min = op == "neon_vpmin_f32"
                if math.isnan(fa) or math.isnan(fb):
                    res = 0x7FC00000
                elif fa == 0.0 and fb == 0.0:
                    sa, sb = b0 & 0x80000000, b1 & 0x80000000
                    res = (sa | sb) if is_min else (sa & sb)
                elif fa > fb:
                    res = b1 if is_min else b0
                else:
                    res = b0 if is_min else b1
            res_bytes[side] = res
        for side in range(2):
            struct.pack_into("<I", cpu.vfp, vd * 8 + 4 * side, res_bytes[side] & 0xFFFFFFFF)
    elif op in ("neon_vmla_i", "neon_vmls_i"):
        width = i["bits"]
        eb = width // 8
        total = 16 if i["q"] else 8
        lanes = total // eb
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        mask = (1 << width) - 1
        for lane in range(lanes):
            a = int.from_bytes(cpu.vfp[vn * 8 + lane * eb : vn * 8 + lane * eb + eb], "little")
            b = int.from_bytes(cpu.vfp[vm * 8 + lane * eb : vm * 8 + lane * eb + eb], "little")
            d = int.from_bytes(cpu.vfp[vd * 8 + lane * eb : vd * 8 + lane * eb + eb], "little")
            res = (d + a * b) if op == "neon_vmla_i" else (d - a * b)
            res &= mask
            dst = vd * 8 + lane * eb
            cpu.vfp[dst : dst + eb] = res.to_bytes(eb, "little")
    elif op in ("neon_add_i", "neon_sub_i", "neon_mul_i"):
        nbytes = 16 if i["q"] else 8
        width = i["bits"] // 8
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        mask = (1 << (8 * width)) - 1
        for off in range(0, nbytes, width):
            a = int.from_bytes(cpu.vfp[vn * 8 + off : vn * 8 + off + width], "little")
            b = int.from_bytes(cpu.vfp[vm * 8 + off : vm * 8 + off + width], "little")
            if op == "neon_add_i":
                res = a + b
            elif op == "neon_sub_i":
                res = a - b
            else:
                res = a * b
            res &= mask
            cpu.vfp[vd * 8 + off : vd * 8 + off + width] = res.to_bytes(width, "little")
    elif op == "neon_vmovl":
        vd, vm = i["vd"], i["vm"]
        nb_in = i["bits"] // 8
        nb_out = nb_in * 2
        lanes = 8 // nb_in
        # ARM reads the full 64-bit source before writing the 128-bit destination;
        # Vd may equal Vm or Vm+1 (source in the upper half of the destination Q).
        src_bytes = bytes(cpu.vfp[vm * 8 : vm * 8 + 8])
        for lane in range(lanes):
            raw = int.from_bytes(src_bytes[lane * nb_in : (lane + 1) * nb_in], "little")
            if i["unsigned"] or not (raw & (1 << (nb_in * 8 - 1))):
                val = raw
            else:
                val = raw - (1 << (nb_in * 8))
            val &= (1 << (nb_out * 8)) - 1
            dst = vd * 8 + lane * nb_out
            cpu.vfp[dst : dst + nb_out] = val.to_bytes(nb_out, "little")
    elif op in ("neon_vneg_f32", "neon_vabs_f32"):
        lanes = 4 if i["q"] else 2
        vd, vm = i["vd"], i["vm"]
        for lane in range(lanes):
            off = vm * 8 + 4 * lane
            val = int.from_bytes(cpu.vfp[off : off + 4], "little")
            if op == "neon_vneg_f32":
                val ^= 0x80000000
            else:
                val &= 0x7FFFFFFF
            cpu.vfp[vd * 8 + 4 * lane : vd * 8 + 4 * lane + 4] = val.to_bytes(4, "little")
    elif op in ("neon_vneg_i", "neon_vabs_i"):
        nbytes = 16 if i["q"] else 8
        width = i["bits"] // 8
        vd, vm = i["vd"], i["vm"]
        mask = (1 << (8 * width)) - 1
        for off in range(0, nbytes, width):
            val = int.from_bytes(cpu.vfp[vm * 8 + off : vm * 8 + off + width], "little")
            if op == "neon_vneg_i":
                res = (-val) & mask
            else:
                signed = val - (1 << (8 * width)) if val & (1 << (8 * width - 1)) else val
                res = (-signed if signed < 0 else signed) & mask
            cpu.vfp[vd * 8 + off : vd * 8 + off + width] = res.to_bytes(width, "little")
    elif op in ("neon_vmax_f32", "neon_vmin_f32"):
        lanes = 4 if i["q"] else 2
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        is_min = op == "neon_vmin_f32"
        for lane in range(lanes):
            oa = vn * 8 + 4 * lane
            ob = vm * 8 + 4 * lane
            ba = int.from_bytes(cpu.vfp[oa : oa + 4], "little")
            bb = int.from_bytes(cpu.vfp[ob : ob + 4], "little")
            fa = struct.unpack("<f", ba.to_bytes(4, "little"))[0]
            fb = struct.unpack("<f", bb.to_bytes(4, "little"))[0]
            if math.isnan(fa) or math.isnan(fb):
                out = 0x7FC00000
            elif fa == 0.0 and fb == 0.0:
                sa, sb = ba & 0x80000000, bb & 0x80000000
                out = (sa | sb) if is_min else (sa & sb)
            elif fa > fb:
                out = ba if not is_min else bb
            else:
                out = bb if not is_min else ba
            cpu.vfp[vd * 8 + 4 * lane : vd * 8 + 4 * lane + 4] = out.to_bytes(4, "little")
    elif op in ("neon_add_f32", "neon_sub_f32", "neon_mul_f32"):
        lanes = 4 if i["q"] else 2
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        for lane in range(lanes):
            a = struct.unpack_from("<f", cpu.vfp, vn * 8 + 4 * lane)[0]
            b = struct.unpack_from("<f", cpu.vfp, vm * 8 + 4 * lane)[0]
            if op == "neon_add_f32":
                res = _f32(a + b)
            elif op == "neon_sub_f32":
                res = _f32(a - b)
            else:
                res = _f32(a * b)
            struct.pack_into("<f", cpu.vfp, vd * 8 + 4 * lane, res)
    elif op == "neon_imm":
        vd, cmode, opbit, imm8, q = i["vd"], i["cmode"], i["opbit"], i["imm8"], i["q"]
        nwords = 4 if q else 2
        base = vd * 8
        old = [struct.unpack_from("<I", cpu.vfp, base + 4 * w)[0] for w in range(nwords)]
        logic = None
        words = None
        if cmode <= 7:
            shift = (cmode >> 1) * 8
            val = (imm8 << shift) & 0xFFFFFFFF
            if cmode & 1:
                logic = (0 if opbit == 0 else 1, val)
            else:
                val = val if opbit == 0 else (~val) & 0xFFFFFFFF
                words = [val] * nwords
        elif cmode <= 11:
            shift = 8 if (cmode & 2) else 0
            val = ((imm8 << shift) & 0xFFFF) * 0x00010001
            if cmode & 1:
                logic = (0 if opbit == 0 else 1, val)
            else:
                val = val if opbit == 0 else (~val) & 0xFFFFFFFF
                words = [val] * nwords
        elif cmode == 12:
            val = ((imm8 << 8) | 0xFF) & 0xFFFFFFFF
            val = val if opbit == 0 else (~val) & 0xFFFFFFFF
            words = [val] * nwords
        elif cmode == 13:
            val = ((imm8 << 16) | 0xFFFF) & 0xFFFFFFFF
            val = val if opbit == 0 else (~val) & 0xFFFFFFFF
            words = [val] * nwords
        elif cmode == 14:
            if opbit == 0:
                val = imm8 * 0x01010101
                words = [val] * nwords
            else:
                v64 = 0
                for b in range(8):
                    if imm8 & (1 << b):
                        v64 |= 0xFF << (8 * b)
                w0, w1 = v64 & 0xFFFFFFFF, (v64 >> 32) & 0xFFFFFFFF
                words = [w0, w1] * (nwords // 2)
        else:  # cmode 15 float
            bit6 = (imm8 >> 6) & 1
            exp = (((bit6 ^ 1) & 1) << 7) | ((0x1F if bit6 else 0) << 2) | ((imm8 >> 4) & 3)
            bits = (((imm8 >> 7) & 1) << 31) | (exp << 23) | ((imm8 & 0xF) << 19)
            words = [bits] * nwords
        if logic is not None:
            is_bic, val = logic
            for w in range(nwords):
                out = (old[w] | val) if is_bic == 0 else (old[w] & ~val)
                struct.pack_into("<I", cpu.vfp, base + 4 * w, out & 0xFFFFFFFF)
        else:
            for w in range(nwords):
                struct.pack_into("<I", cpu.vfp, base + 4 * w, words[w] & 0xFFFFFFFF)
    elif op in ("neon_vcvt_s32_f32", "neon_vcvt_u32_f32", "neon_vcvt_f32_s32", "neon_vcvt_f32_u32"):
        lanes = 4 if i["q"] else 2
        vd, vm = i["vd"], i["vm"]
        for lane in range(lanes):
            off = vm * 8 + 4 * lane
            if op == "neon_vcvt_s32_f32":
                val = struct.unpack_from("<f", cpu.vfp, off)[0]
                if math.isnan(val):
                    res = 0
                elif val >= 2147483648.0:
                    res = 0x7FFFFFFF
                elif val <= -2147483648.0:
                    res = 0x80000000
                else:
                    res = int(val) & 0xFFFFFFFF
            elif op == "neon_vcvt_u32_f32":
                val = struct.unpack_from("<f", cpu.vfp, off)[0]
                if math.isnan(val) or val <= 0.0:
                    res = 0
                elif val >= 4294967296.0:
                    res = 0xFFFFFFFF
                else:
                    res = int(val) & 0xFFFFFFFF
            elif op == "neon_vcvt_f32_s32":
                raw = struct.unpack_from("<I", cpu.vfp, off)[0]
                ival = raw - 0x100000000 if raw & 0x80000000 else raw
                res = struct.unpack("<I", struct.pack("<f", float(ival)))[0]
            else:
                raw = struct.unpack_from("<I", cpu.vfp, off)[0]
                res = struct.unpack("<I", struct.pack("<f", float(raw)))[0]
            struct.pack_into("<I", cpu.vfp, vd * 8 + 4 * lane, res & 0xFFFFFFFF)
    elif op in ("neon_vcvt_s32_f32_fix", "neon_vcvt_u32_f32_fix",
                "neon_vcvt_f32_s32_fix", "neon_vcvt_f32_u32_fix"):
        lanes = 4 if i["q"] else 2
        vd, vm, fbits = i["vd"], i["vm"], i["fbits"]
        scale = float(1 << fbits)
        for lane in range(lanes):
            off = vm * 8 + 4 * lane
            if op == "neon_vcvt_s32_f32_fix":
                val = struct.unpack_from("<f", cpu.vfp, off)[0]
                if math.isnan(val):
                    res = 0
                else:
                    scaled = val * scale
                    if scaled >= 2147483648.0:
                        res = 0x7FFFFFFF
                    elif scaled <= -2147483648.0:
                        res = 0x80000000
                    else:
                        res = int(scaled) & 0xFFFFFFFF
            elif op == "neon_vcvt_u32_f32_fix":
                val = struct.unpack_from("<f", cpu.vfp, off)[0]
                if math.isnan(val):
                    res = 0
                else:
                    scaled = val * scale
                    if scaled <= 0.0:
                        res = 0
                    elif scaled >= 4294967296.0:
                        res = 0xFFFFFFFF
                    else:
                        res = int(scaled) & 0xFFFFFFFF
            elif op == "neon_vcvt_f32_s32_fix":
                raw = struct.unpack_from("<I", cpu.vfp, off)[0]
                ival = raw - 0x100000000 if raw & 0x80000000 else raw
                res = struct.unpack("<I", struct.pack("<f", float(ival) / scale))[0]
            else:
                raw = struct.unpack_from("<I", cpu.vfp, off)[0]
                res = struct.unpack("<I", struct.pack("<f", float(raw) / scale))[0]
            struct.pack_into("<I", cpu.vfp, vd * 8 + 4 * lane, res & 0xFFFFFFFF)
    elif op in ("neon_vbsl", "neon_vbit", "neon_vbif"):
        nbytes = 16 if i["q"] else 8
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        for k in range(nbytes):
            a = cpu.vfp[vn * 8 + k]
            b = cpu.vfp[vm * 8 + k]
            d = cpu.vfp[vd * 8 + k]
            if op == "neon_vbsl":
                out = (a & d) | (b & ~d)
            elif op == "neon_vbit":
                out = (d & ~b) | (a & b)
            else:
                out = (d & b) | (a & ~b)
            cpu.vfp[vd * 8 + k] = out & 0xFF
    elif op in ("neon_and", "neon_orr", "neon_eor", "neon_bic", "neon_orn"):
        nbytes = 16 if i["q"] else 8
        vd, vn, vm = i["vd"], i["vn"], i["vm"]
        for k in range(nbytes):
            a = cpu.vfp[vn * 8 + k]
            b = cpu.vfp[vm * 8 + k]
            if op == "neon_and":
                res = a & b
            elif op == "neon_orr":
                res = a | b
            elif op == "neon_eor":
                res = a ^ b
            elif op == "neon_bic":
                res = a & (~b & 0xFF)
            else:
                res = a | (~b & 0xFF)
            cpu.vfp[vd * 8 + k] = res & 0xFF
    elif op in ("vadd_f32", "vsub_f32", "vmul_f32", "vnmul_f32", "vdiv_f32"):
        a = _s_read(cpu, i["vn"])
        b = _s_read(cpu, i["vm"])
        if op == "vdiv_f32":
            res = _div_f32(a, b)
        else:
            if op == "vadd_f32":
                r = a + b
            elif op == "vsub_f32":
                r = a - b
            elif op == "vmul_f32":
                r = a * b
            else:
                r = -(a * b)
            res = _arm_nan(r, a, b, _ARM_QNAN32)
        _s_write(cpu, i["vd"], _f32(res))
    elif op in ("vadd_f64", "vsub_f64", "vmul_f64", "vnmul_f64", "vdiv_f64"):
        a = _d_read(cpu, i["vn"])
        b = _d_read(cpu, i["vm"])
        if op == "vdiv_f64":
            res = _div_f64(a, b)
        else:
            if op == "vadd_f64":
                r = a + b
            elif op == "vsub_f64":
                r = a - b
            elif op == "vmul_f64":
                r = a * b
            else:
                r = -(a * b)
            res = _arm_nan(r, a, b, _ARM_QNAN64)
        _d_write(cpu, i["vd"], res)
    elif op in ("vsqrt_f32", "vsqrt_f64"):
        if op == "vsqrt_f32":
            a = _s_read(cpu, i["vm"])
            if math.isnan(a) or a == 0.0:
                res = a
            elif a < 0.0:
                res = _ARM_QNAN32
            else:
                res = _f32(math.sqrt(a))
            _s_write(cpu, i["vd"], res)
        else:
            a = _d_read(cpu, i["vm"])
            if math.isnan(a) or a == 0.0:
                res = a
            elif a < 0.0:
                res = _ARM_QNAN64
            else:
                res = math.sqrt(a)
            _d_write(cpu, i["vd"], res)
    elif op in ("vcmp_f32", "vcmp_f64"):
        a = _s_read(cpu, i["vd"]) if op == "vcmp_f32" else _d_read(cpu, i["vd"])
        b = _s_read(cpu, i["vm"]) if op == "vcmp_f32" else _d_read(cpu, i["vm"])
        _vcmp_flags(cpu, a, b)
    elif op in ("vcmpz_f32", "vcmpz_f64"):
        a = _s_read(cpu, i["vd"]) if op == "vcmpz_f32" else _d_read(cpu, i["vd"])
        _vcmp_flags(cpu, a, 0.0)
    elif op == "vcvt_f64_f32":
        _d_write(cpu, i["vd"], float(_s_read(cpu, i["vm"])))
    elif op == "vcvt_f32_f64":
        _s_write(cpu, i["vd"], _f32(_d_read(cpu, i["vm"])))
    elif op in ("vcvt_f32_s32", "vcvt_f32_u32", "vcvt_f64_s32", "vcvt_f64_u32"):
        raw = struct.unpack_from("<I", cpu.vfp, i["vm"] * 4)[0]
        if op.endswith("s32"):
            val = raw - 0x100000000 if raw & 0x80000000 else raw
        else:
            val = raw
        if op.startswith("vcvt_f32"):
            _s_write(cpu, i["vd"], _f32(float(val)))
        else:
            _d_write(cpu, i["vd"], float(val))
    elif op in ("vcvt_s32_f32", "vcvt_u32_f32", "vcvt_s32_f64", "vcvt_u32_f64"):
        if op.endswith("_f64"):
            a = _d_read(cpu, i["vm"])
        else:
            a = _s_read(cpu, i["vm"])
        bits = _f2i_bits(a, op.startswith("vcvt_s32"))
        struct.pack_into("<I", cpu.vfp, i["vd"] * 4, bits & 0xFFFFFFFF)
    else:
        raise ValueError(f"unknown op {op!r}")
    return None


def _vcmp_flags(cpu: QsCpu, a: float, b: float) -> None:
    """Set FPSCR NZCV for a VFP compare; APSR flags are unchanged until vmrs."""
    if math.isnan(a) or math.isnan(b):
        bits = 0x30000000  # N=0, Z=0, C=1, V=1
    elif a == b:
        bits = 0x60000000  # N=0, Z=1, C=1, V=0
    elif a > b:
        bits = 0x20000000  # N=0, Z=0, C=1, V=0
    else:
        bits = 0x80000000  # N=1, Z=0, C=0, V=0
    cpu.fpscr = (cpu.fpscr & ~FPSCR_NZCV_MASK) | bits


def _f32(x: float) -> float:
    """Round a Python float to IEEE-754 single precision (overflow -> inf).

    NaN values keep their payload/sign through the double<->single conversion,
    matching ARM NaN propagation instead of canonicalizing every NaN.
    """
    if math.isinf(x):
        return x
    try:
        return struct.unpack("<f", struct.pack("<f", x))[0]
    except OverflowError:
        return float("inf") if x > 0 else float("-inf")


_ARM_QNAN32 = struct.unpack("<f", struct.pack("<I", 0x7FC00000))[0]
_ARM_QNAN64 = struct.unpack("<d", struct.pack("<Q", 0x7FF8000000000000))[0]


def _arm_nan(res: float, a: float, b: float, qnan: float) -> float:
    """ARM VFP arithmetic NaN policy (FPSCR.DN=0): propagate NaN inputs,
    otherwise invalid operations produce the positive default NaN."""
    if math.isnan(a):
        return a
    if math.isnan(b):
        return b
    if math.isnan(res):
        return qnan
    return res


def _div_f32(a: float, b: float) -> float:
    if math.isnan(a):
        return a
    if math.isnan(b):
        return b
    if b == 0.0:
        if a == 0.0:
            return _ARM_QNAN32
        sign = math.copysign(1.0, a) * math.copysign(1.0, b)
        return math.copysign(float("inf"), sign)
    res = a / b
    return _ARM_QNAN32 if math.isnan(res) else _f32(res)


def _div_f64(a: float, b: float) -> float:
    if math.isnan(a):
        return a
    if math.isnan(b):
        return b
    if b == 0.0:
        if a == 0.0:
            return _ARM_QNAN64
        sign = math.copysign(1.0, a) * math.copysign(1.0, b)
        return math.copysign(float("inf"), sign)
    res = a / b
    return _ARM_QNAN64 if math.isnan(res) else res


def _f2i_bits(x: float, signed: bool) -> int:
    """VCVT float->integer (round toward zero); 0x80000000 on NaN/range."""
    if math.isnan(x) or math.isinf(x):
        return 0x80000000
    if signed:
        if x >= 2147483648.0 or x <= -2147483649.0:
            return 0x80000000
        return int(x) & 0xFFFFFFFF
    if x >= 4294967296.0 or x <= -1.0:
        return 0x80000000
    return int(x) & 0xFFFFFFFF


def _s_read(cpu: QsCpu, n: int) -> float:
    return struct.unpack_from("<f", cpu.vfp, 4 * n)[0]


def _s_write(cpu: QsCpu, n: int, val: float) -> None:
    struct.pack_into("<f", cpu.vfp, 4 * n, _f32(val))


def _d_read(cpu: QsCpu, n: int) -> float:
    return struct.unpack_from("<d", cpu.vfp, 8 * n)[0]


def _d_write(cpu: QsCpu, n: int, val: float) -> None:
    struct.pack_into("<d", cpu.vfp, 8 * n, val)


_DOUBLE_OPS = {
    "ldrd": (1, 0, 1), "ldrd_pre": (1, 1, 1), "ldrd_post": (0, 1, 1),
    "strd": (1, 0, 0), "strd_pre": (1, 1, 0), "strd_post": (0, 1, 0),
}

_WIDE_OPS = {
    "strb_wide": (1, False, False),
    "ldrb_wide": (1, False, True),
    "strh_wide": (2, False, False),
    "ldrh_wide": (2, False, True),
    "str_wide": (4, False, False),
    "ldr_wide": (4, False, True),
    "ldrsb_wide": (1, True, True),
    "ldrsh_wide": (2, True, True),
}


def _load_wide(mem, addr: int, size: int, signed: bool) -> int:
    if size == 1:
        val = _read8(mem, addr)
        if signed and (val & 0x80):
            return (val | 0xFFFFFF00) & 0xFFFFFFFF
        return val
    if size == 2:
        val = _load16(mem, addr)
        if signed and (val & 0x8000):
            return (val | 0xFFFF0000) & 0xFFFFFFFF
        return val
    return _load32(mem, addr)


def _store_wide(mem, addr: int, val: int, size: int) -> None:
    if size == 1:
        _write8(mem, addr, val & 0xFF)
    elif size == 2:
        _store16(mem, addr, val & 0xFFFF)
    else:
        _store32(mem, addr, val)


def _read8(mem, addr: int) -> int:
    if hasattr(mem, "read8"):
        return mem.read8(addr)
    return mem[addr & 0xFFFFFFFF]


def _write8(mem, addr: int, val: int) -> None:
    if hasattr(mem, "write8"):
        mem.write8(addr, val & 0xFF)
    else:
        mem[addr & 0xFFFFFFFF] = val & 0xFF


def _load16(mem, addr: int) -> int:
    return _read8(mem, addr) | (_read8(mem, (addr + 1) & 0xFFFFFFFF) << 8)


def _store16(mem, addr: int, val: int) -> None:
    _write8(mem, addr, val & 0xFF)
    _write8(mem, (addr + 1) & 0xFFFFFFFF, (val >> 8) & 0xFF)


def _load32(mem, addr: int) -> int:
    return (
        _read8(mem, addr)
        | (_read8(mem, (addr + 1) & 0xFFFFFFFF) << 8)
        | (_read8(mem, (addr + 2) & 0xFFFFFFFF) << 16)
        | (_read8(mem, (addr + 3) & 0xFFFFFFFF) << 24)
    )


def _store32(mem, addr: int, val: int) -> None:
    _write8(mem, addr, val & 0xFF)
    _write8(mem, (addr + 1) & 0xFFFFFFFF, (val >> 8) & 0xFF)
    _write8(mem, (addr + 2) & 0xFFFFFFFF, (val >> 16) & 0xFF)
    _write8(mem, (addr + 3) & 0xFFFFFFFF, (val >> 24) & 0xFF)
