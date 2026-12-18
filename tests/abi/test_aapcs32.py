"""Unit tests for the AAPCS32 (softfp) reference model.

Each case encodes a fact verified by cross-compiling a synthetic A32 fixture
with ``clang --target=armv7-apple-ios`` and reading the emitted assembly (see
``tests/abi/fixtures/`` and ``tests/abi/check_compiler.py``). These rules are
what the QsRuntime guest<->host bridge must implement to read/write ``QsCpu``
state correctly.

All fixtures are synthetic C types written for this project; no game data.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

ABI_DIR = Path(__file__).resolve().parent
if str(ABI_DIR) not in sys.path:
    sys.path.insert(0, str(ABI_DIR))

from aapcs32 import (  # noqa: E402
    assign_arguments,
    assign_result,
    composite,
    dword,
    word,
)


class ResultAssignmentTests(unittest.TestCase):
    def test_fundamental_word_returns_in_r0(self) -> None:
        self.assertEqual(assign_result(word()), "r0")
        self.assertEqual(assign_result(word("float")), "r0")

    def test_fundamental_dword_returns_in_r0r1(self) -> None:
        # double/long long return in r0:r1 (not via memory).
        self.assertEqual(assign_result(dword()), "r0r1")

    def test_small_composite_returns_in_r0(self) -> None:
        # A 1-byte or 4-byte struct returns in r0.
        self.assertEqual(assign_result(composite(word("char"))), "r0")
        self.assertEqual(assign_result(composite(word())), "r0")

    def test_large_composite_returns_via_sret(self) -> None:
        # struct {int,int} (8 bytes), {double} (8 bytes), {long long} (8 bytes)
        # all return via a hidden pointer in r0.
        self.assertEqual(assign_result(composite(word(), word())), "sret")
        self.assertEqual(assign_result(composite(dword("double"))), "sret")
        self.assertEqual(assign_result(composite(dword("long long"))), "sret")


class ArgumentAssignmentTests(unittest.TestCase):
    def test_fixed_integer_args_fill_r0_r3(self) -> None:
        locs, _ = assign_arguments([word()] * 6)
        self.assertEqual(locs[:4], [("reg", 0, 1), ("reg", 1, 1), ("reg", 2, 1), ("reg", 3, 1)])
        self.assertEqual(locs[4:], [("stack", 0, 1), ("stack", 4, 1)])

    def test_fundamental_dword_skips_odd_register(self) -> None:
        # int, long long, int  ->  a@r0, b@r2:r3, c on the stack.
        locs, _ = assign_arguments([word(), dword(), word()])
        self.assertEqual(locs, [("reg", 0, 1), ("reg", 2, 2), ("stack", 0, 1)])

    def test_dword_on_stack_is_8_byte_aligned(self) -> None:
        # int,int,int,int,double -> first four in r0-r3, double on stack at an
        # 8-byte-aligned offset (rule C.7).
        locs, _ = assign_arguments([word(), word(), word(), word(), dword("double")])
        self.assertEqual(locs[4], ("stack", 0, 2))

    def test_dword_on_stack_rounds_after_partial_stack(self) -> None:
        # int,int,int,int,int,double -> the double rounds nsaa up to 8 bytes.
        locs, nsaa = assign_arguments([word(), word(), word(), word(), word(), dword("double")])
        self.assertEqual(locs[4], ("stack", 0, 1))
        self.assertEqual(locs[5], ("stack", 8, 2))
        self.assertEqual(nsaa, 16)

    def test_8_byte_composite_packs_two_registers(self) -> None:
        # struct {int,int} -> r0:r1.
        locs, _ = assign_arguments([composite(word(), word())])
        self.assertEqual(locs, [("reg", 0, 2)])

    def test_16_byte_composite_fills_all_registers(self) -> None:
        # struct {int,int,int,int} -> r0-r3.
        locs, _ = assign_arguments([composite(word(), word(), word(), word())])
        self.assertEqual(locs, [("reg", 0, 4)])

    def test_20_byte_composite_splits_register_and_stack(self) -> None:
        # struct {int x5} (20 bytes) -> r0-r3 + one stack word.
        locs, _ = assign_arguments([composite(word(), word(), word(), word(), word())])
        self.assertEqual(locs, [("split", 0, 4, 0, 1)])

    def test_composite_with_dword_member_is_tight_packed(self) -> None:
        # struct {char, long long, char} -> c@r0, ll@r1:r2, d@r3 (NO even
        # alignment for the 64-bit member).
        locs, _ = assign_arguments([composite(word("char"), dword("long long"), word("char"))])
        self.assertEqual(locs, [("reg", 0, 4)])

    def test_composite_align8_not_rounded_after_word_arg(self) -> None:
        # int, struct{int,double,int}, int -> the composite starts at r1 (tight),
        # splitting r1:r2:r3 + one stack word; the trailing int is next on stack.
        m = composite(word(), dword("double"), word())
        locs, _ = assign_arguments([word(), m, word()])
        self.assertEqual(locs, [
            ("reg", 0, 1),
            ("split", 1, 3, 0, 1),
            ("stack", 4, 1),
        ])

    def test_sret_shifts_arguments_right(self) -> None:
        # struct-returning f(char, long long, char): sret ptr @r0, c@r1,
        # ll@r2:r3 (even-aligned, now a top-level fundamental), d on stack.
        locs, _ = assign_arguments([word("char"), dword("long long"), word("char")], sret=True)
        self.assertEqual(locs, [
            ("sret",),
            ("reg", 1, 1),
            ("reg", 2, 2),
            ("stack", 0, 1),
        ])

    def test_float_is_a_word_in_softfp(self) -> None:
        # softfp: float travels in a core register, not a VFP register.
        locs, _ = assign_arguments([word("float"), word("float")])
        self.assertEqual(locs, [("reg", 0, 1), ("reg", 1, 1)])


if __name__ == "__main__":
    unittest.main()
