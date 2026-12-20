"""Compiler-rt / libgcc integer and soft-float conversion shims.

AAPCS32 softfp passes and returns 64-bit fundamentals in an even core register
pair, low word first: r0 = low, r1 = high. 32-bit float results are returned as
raw IEEE-754 bits in r0.
"""

from __future__ import annotations

import math
import struct


def _u32(v: int) -> int:
    return v & 0xFFFFFFFF


def _s32(v: int) -> int:
    v &= 0xFFFFFFFF
    return v - 0x100000000 if v & 0x80000000 else v


def _u64_pair(lo: int, hi: int) -> int:
    return _u32(lo) | (_u32(hi) << 32)


def _split64(v: int) -> dict:
    v &= (1 << 64) - 1
    return {0: v & 0xFFFFFFFF, 1: (v >> 32) & 0xFFFFFFFF}


def _f32_bits(v: float) -> int:
    return int.from_bytes(struct.pack("<f", float(v)), "little")


def _f64_pair(v: float) -> dict:
    bits = int.from_bytes(struct.pack("<d", float(v)), "little")
    return {0: bits & 0xFFFFFFFF, 1: (bits >> 32) & 0xFFFFFFFF}


def _pair_as_f64(cpu) -> float:
    bits = _u64_pair(cpu.r[0], cpu.r[1])
    return struct.unpack("<d", struct.pack("<Q", bits))[0]


def _r0_as_f32(cpu) -> float:
    return struct.unpack("<f", struct.pack("<I", _u32(cpu.r[0])))[0]


def _trunc_toward_zero(v: float) -> int:
    if math.isnan(v) or math.isinf(v):
        return 0
    return int(v)


def shims() -> dict:
    def floatdidf(_exe, cpu, _mem):
        return _f64_pair(float(_s64_pair(cpu)))

    def floatundidf(_exe, cpu, _mem):
        return _f64_pair(float(_s64_pair(cpu, signed=False)))

    def floatdisf(_exe, cpu, _mem):
        return _f32_bits(float(_s64_pair(cpu)))

    def floatundisf(_exe, cpu, _mem):
        return _f32_bits(float(_s64_pair(cpu, signed=False)))

    def fixdfdi(_exe, cpu, _mem):
        try:
            v = _trunc_toward_zero(_pair_as_f64(cpu))
        except Exception:
            v = 0
        return _split64(v)

    def fixunsdfdi(_exe, cpu, _mem):
        v = _trunc_toward_zero(_pair_as_f64(cpu))
        if v < 0:
            v = 0
        return _split64(v)

    def fixsfdi(_exe, cpu, _mem):
        try:
            v = _trunc_toward_zero(_r0_as_f32(cpu))
        except Exception:
            v = 0
        return _split64(v)

    def fixunssfdi(_exe, cpu, _mem):
        v = _trunc_toward_zero(_r0_as_f32(cpu))
        if v < 0:
            v = 0
        return _split64(v)

    def divsi3(_exe, cpu, _mem):
        a, b = _s32(cpu.r[0]), _s32(cpu.r[1])
        if b == 0:
            return 0
        q = abs(a) // abs(b)
        if (a < 0) ^ (b < 0):
            q = -q
        return _u32(q)

    def udivsi3(_exe, cpu, _mem):
        b = _u32(cpu.r[1])
        return 0 if b == 0 else _u32(cpu.r[0]) // b

    def modsi3(_exe, cpu, _mem):
        a, b = _s32(cpu.r[0]), _s32(cpu.r[1])
        if b == 0:
            return 0
        r = abs(a) % abs(b)
        return _u32(-r if a < 0 else r)

    def umodsi3(_exe, cpu, _mem):
        b = _u32(cpu.r[1])
        return 0 if b == 0 else _u32(cpu.r[0]) % b

    def divmodsi4(_exe, cpu, mem):
        a, b, rem_ptr = _s32(cpu.r[0]), _s32(cpu.r[1]), cpu.r[2]
        if b == 0:
            if rem_ptr:
                mem.write32(rem_ptr, 0)
            return 0
        q = abs(a) // abs(b)
        r = abs(a) % abs(b)
        if (a < 0) ^ (b < 0):
            q = -q
        if a < 0:
            r = -r
        if rem_ptr:
            mem.write32(rem_ptr, _u32(r))
        return _u32(q)

    def udivmodsi4(_exe, cpu, mem):
        a, b, rem_ptr = _u32(cpu.r[0]), _u32(cpu.r[1]), cpu.r[2]
        if b == 0:
            if rem_ptr:
                mem.write32(rem_ptr, 0)
            return 0
        if rem_ptr:
            mem.write32(rem_ptr, a % b)
        return a // b

    def divdi3(_exe, cpu, _mem):
        a = _s64_pair(cpu, 0, 1)
        b = _s64_pair(cpu, 2, 3)
        if b == 0:
            return _split64(0)
        q = abs(a) // abs(b)
        if (a < 0) ^ (b < 0):
            q = -q
        return _split64(q)

    def udivdi3(_exe, cpu, _mem):
        a = _s64_pair(cpu, 0, 1, signed=False)
        b = _s64_pair(cpu, 2, 3, signed=False)
        return _split64(0 if b == 0 else a // b)

    def moddi3(_exe, cpu, _mem):
        a = _s64_pair(cpu, 0, 1)
        b = _s64_pair(cpu, 2, 3)
        if b == 0:
            return _split64(0)
        r = abs(a) % abs(b)
        return _split64(-r if a < 0 else r)

    def umoddi3(_exe, cpu, _mem):
        a = _s64_pair(cpu, 0, 1, signed=False)
        b = _s64_pair(cpu, 2, 3, signed=False)
        return _split64(0 if b == 0 else a % b)

    return {
        "___floatdidf": floatdidf,
        "___floatundidf": floatundidf,
        "___floatdisf": floatdisf,
        "___floatundisf": floatundisf,
        "___fixdfdi": fixdfdi,
        "___fixunsdfdi": fixunsdfdi,
        "___fixsfdi": fixsfdi,
        "___fixunssfdi": fixunssfdi,
        "___divsi3": divsi3,
        "___udivsi3": udivsi3,
        "___modsi3": modsi3,
        "___umodsi3": umodsi3,
        "___divmodsi4": divmodsi4,
        "___udivmodsi4": udivmodsi4,
        "___divdi3": divdi3,
        "___udivdi3": udivdi3,
        "___moddi3": moddi3,
        "___umoddi3": umoddi3,
    }


def _s64_pair(cpu, lo_reg: int = 0, hi_reg: int = 1, signed: bool = True) -> int:
    v = _u64_pair(cpu.r[lo_reg], cpu.r[hi_reg])
    if signed and v & (1 << 63):
        v -= 1 << 64
    return v
