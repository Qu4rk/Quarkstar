"""Explicit 32-bit flag semantics for the lifter micro-spike.

The lifted code must compute the ARM condition flags (N/Z/C/V) *without* relying
on host flags (D-004, §5.2). This module is the single reference for those
formulas, used by the Python reference interpreter; the C emitter emits the same
formulas in C (`lifter/emit_c.py`).
"""

from __future__ import annotations


def add32(a: int, b: int, cin: int) -> tuple[int, int, int, int, int]:
    """Compute ``a + b + cin`` and return ``(result, N, Z, C, V)``.

    All arithmetic is 32-bit; ``cin`` is 0 or 1. C is the carry out of bit 31;
    V is the signed overflow (carry into bit 31 XOR carry out of bit 31).
    """
    a &= 0xFFFFFFFF
    b &= 0xFFFFFFFF
    cin &= 1
    s = a + b + cin
    result = s & 0xFFFFFFFF
    n = (result >> 31) & 1
    z = 1 if result == 0 else 0
    c = (s >> 32) & 1
    carry_in_bit31 = ((a & 0x7FFFFFFF) + (b & 0x7FFFFFFF) + cin) >> 31
    v = (carry_in_bit31 ^ c) & 1
    return result, n, z, c, v


def sub32(a: int, b: int, cin: int) -> tuple[int, int, int, int, int]:
    """Compute ``a - b - (1 - cin)`` = ``a + ~b + cin`` (i.e. ADC with ``~b``).

    ``cin`` is the carry-in flag (C). Returns ``(result, N, Z, C, V)`` where C is
    the *carry* (no-borrow) result, exactly as ARM defines for SUB/SBC/RSUB.
    """
    return add32(a, (~b) & 0xFFFFFFFF, cin)


def shift_carry_lsl(value: int, shift: int) -> int:
    """Carry out of an LSL by ``shift`` (the last bit shifted out)."""
    return (value >> (32 - shift)) & 1


def shift_carry_lsr(value: int, shift: int) -> int:
    """Carry out of an LSR by ``shift`` (bit ``shift-1`` of the source)."""
    return (value >> (shift - 1)) & 1
