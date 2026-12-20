"""Host shims for imported libm functions (AAPCS32 softfp)."""

from __future__ import annotations

import math
import struct


def _f32(bits: int) -> float:
    return struct.unpack("<f", struct.pack("<I", bits & 0xFFFFFFFF))[0]


def _bits32(value: float) -> int:
    return struct.unpack("<I", struct.pack("<f", float(value)))[0]


def _f64(cpu) -> float:
    bits = (cpu.r[0] & 0xFFFFFFFF) | ((cpu.r[1] & 0xFFFFFFFF) << 32)
    return struct.unpack("<d", struct.pack("<Q", bits))[0]


def _ret64(cpu, value: float) -> None:
    bits = struct.unpack("<Q", struct.pack("<d", float(value)))[0]
    cpu.r[0] = bits & 0xFFFFFFFF
    cpu.r[1] = (bits >> 32) & 0xFFFFFFFF


def _f64_arg2(cpu, first: bool = False) -> float:
    if first:
        return _f64(cpu)
    bits = (cpu.r[2] & 0xFFFFFFFF) | ((cpu.r[3] & 0xFFFFFFFF) << 32)
    return struct.unpack("<d", struct.pack("<Q", bits))[0]


def _unary32(fn):
    def shim(_exe, cpu, _mem):
        try:
            value = fn(_f32(cpu.r[0]))
        except ValueError:
            value = float("nan")
        except OverflowError:
            value = float("inf")
        cpu.r[0] = _bits32(value)
        return None

    return shim


def _unary64(fn):
    def shim(_exe, cpu, _mem):
        try:
            value = fn(_f64(cpu))
        except ValueError:
            value = float("nan")
        except OverflowError:
            value = float("inf")
        _ret64(cpu, value)
        return None

    return shim


def _round64(fn):
    def shim(_exe, cpu, _mem):
        value = _f64(cpu)
        if math.isnan(value) or math.isinf(value):
            _ret64(cpu, value)
            return None
        result = float(fn(value))
        if math.isnan(result) or math.isinf(result):
            result = value if abs(value) >= 1.0 else result
        _ret64(cpu, result)
        return None

    return shim


def _round32(fn):
    def shim(_exe, cpu, _mem):
        value = _f32(cpu.r[0])
        if math.isnan(value) or math.isinf(value):
            cpu.r[0] = _bits32(value)
            return None
        cpu.r[0] = _bits32(float(fn(value)))
        return None

    return shim


def _fmod_safe(x: float, y: float) -> float:
    if y == 0.0 or math.isnan(x) or math.isnan(y) or math.isinf(x):
        return float("nan")
    if math.isinf(y):
        return x
    return math.fmod(x, y)


def _pow_safe(x: float, y: float) -> float:
    try:
        return math.pow(x, y)
    except ValueError:
        return float("nan") if x < 0.0 else 0.0
    except OverflowError:
        return float("inf")


def _log_safe(x: float) -> float:
    if x == 0.0:
        return float("-inf")
    if x < 0.0:
        return float("nan")
    return math.log(x)


def libm_shims() -> dict:
    def modff(_exe, cpu, mem):
        value = _f32(cpu.r[0])
        if math.isnan(value) or math.isinf(value):
            frac = value
            ipart = value
        else:
            ipart, frac = math.modf(value)
        if cpu.r[1]:
            mem.write32(cpu.r[1], _bits32(ipart))
        cpu.r[0] = _bits32(frac)
        return None

    def fmodf(_exe, cpu, _mem):
        cpu.r[0] = _bits32(_fmod_safe(_f32(cpu.r[0]), _f32(cpu.r[1])))
        return None

    def fmod(_exe, cpu, _mem):
        _ret64(cpu, _fmod_safe(_f64(cpu), _f64_arg2(cpu)))
        return None

    def powf(_exe, cpu, _mem):
        cpu.r[0] = _bits32(_pow_safe(_f32(cpu.r[0]), _f32(cpu.r[1])))
        return None

    def pow_(_exe, cpu, _mem):
        _ret64(cpu, _pow_safe(_f64(cpu), _f64_arg2(cpu)))
        return None

    def atan2f(_exe, cpu, _mem):
        cpu.r[0] = _bits32(math.atan2(_f32(cpu.r[0]), _f32(cpu.r[1])))
        return None

    def atan2_(_exe, cpu, _mem):
        _ret64(cpu, math.atan2(_f64(cpu), _f64_arg2(cpu)))
        return None

    def ldexp_(_exe, cpu, _mem):
        x = _f64(cpu)
        exp = cpu.r[2]
        if exp & 0x80000000:
            exp -= 1 << 32
        try:
            value = math.ldexp(x, exp)
        except OverflowError:
            value = math.copysign(float("inf"), x)
        _ret64(cpu, value)
        return None

    def fabs32(_exe, cpu, _mem):
        cpu.r[0] = cpu.r[0] & 0x7FFFFFFF
        return None

    def fabs64(_exe, cpu, _mem):
        cpu.r[1] = cpu.r[1] & 0x7FFFFFFF
        return None

    def fmax32(_exe, cpu, _mem):
        x, y = _f32(cpu.r[0]), _f32(cpu.r[1])
        if math.isnan(x):
            r = y
        elif math.isnan(y):
            r = x
        else:
            r = max(x, y)
        cpu.r[0] = _bits32(r)
        return None

    def fmax64(_exe, cpu, _mem):
        x, y = _f64(cpu), _f64_arg2(cpu)
        if math.isnan(x):
            r = y
        elif math.isnan(y):
            r = x
        else:
            r = max(x, y)
        _ret64(cpu, r)
        return None

    def fmin32(_exe, cpu, _mem):
        x, y = _f32(cpu.r[0]), _f32(cpu.r[1])
        if math.isnan(x):
            r = y
        elif math.isnan(y):
            r = x
        else:
            r = min(x, y)
        cpu.r[0] = _bits32(r)
        return None

    def fmin64(_exe, cpu, _mem):
        x, y = _f64(cpu), _f64_arg2(cpu)
        if math.isnan(x):
            r = y
        elif math.isnan(y):
            r = x
        else:
            r = min(x, y)
        _ret64(cpu, r)
        return None

    def sinh32(_exe, cpu, _mem):
        v = _f32(cpu.r[0])
        try:
            r = math.sinh(v)
        except OverflowError:
            r = math.copysign(float("inf"), v)
        cpu.r[0] = _bits32(r)
        return None

    def sin64(_exe, cpu, _mem):
        try:
            r = math.sin(_f64(cpu))
        except ValueError:
            r = float("nan")
        _ret64(cpu, r)
        return None

    def sinh64(_exe, cpu, _mem):
        v = _f64(cpu)
        try:
            r = math.sinh(v)
        except OverflowError:
            r = math.copysign(float("inf"), v)
        _ret64(cpu, r)
        return None

    def log10_(_exe, cpu, _mem):
        v = _f64(cpu)
        if v <= 0.0:
            r = float("-inf") if v == 0.0 else float("nan")
        else:
            r = math.log10(v)
        _ret64(cpu, r)
        return None

    def logf(_exe, cpu, _mem):
        v = _f32(cpu.r[0])
        if v == 0.0:
            r = float("-inf")
        elif v < 0.0:
            r = float("nan")
        else:
            r = math.log(v)
        cpu.r[0] = _bits32(r)
        return None

    def log_(_exe, cpu, _mem):
        _ret64(cpu, _log_safe(_f64(cpu)))
        return None

    def round32(_exe, cpu, _mem):
        return _round32(lambda v: math.floor(v + 0.5) if v >= 0 else math.ceil(v - 0.5))(_exe, cpu, _mem)

    def round64(_exe, cpu, _mem):
        return _round64(lambda v: math.floor(v + 0.5) if v >= 0 else math.ceil(v - 0.5))(_exe, cpu, _mem)

    return {
        "_sqrtf": _unary32(math.sqrt),
        "_sqrt": _unary64(math.sqrt),
        "_sinf": _unary32(math.sin),
        "_sin": _unary64(math.sin),
        "_cosf": _unary32(math.cos),
        "_cos": _unary64(math.cos),
        "_tanf": _unary32(math.tan),
        "_tan": _unary64(math.tan),
        "_asinf": _unary32(math.asin),
        "_asin": _unary64(math.asin),
        "_acosf": _unary32(math.acos),
        "_acos": _unary64(math.acos),
        "_atanf": _unary32(math.atan),
        "_atan": _unary64(math.atan),
        "_atan2f": atan2f,
        "_atan2": atan2_,
        "_expf": _unary32(math.exp),
        "_exp": _unary64(math.exp),
        "_logf": logf,
        "_log": log_,
        "_log10": log10_,
        "_powf": powf,
        "_pow": pow_,
        "_fabsf": fabs32,
        "_fabs": fabs64,
        "_floorf": _round32(math.floor),
        "_floor": _round64(math.floor),
        "_ceilf": _round32(math.ceil),
        "_ceil": _round64(math.ceil),
        "_roundf": round32,
        "_round": round64,
        "_fmodf": fmodf,
        "_fmod": fmod,
        "_fmax": fmax64,
        "_fmin": fmin64,
        "_fmaxf": fmax32,
        "_fminf": fmin32,
        "_ldexp": ldexp_,
        "_modff": modff,
        "_sinh": sinh64,
        "_sinhf": sinh32,
    }
