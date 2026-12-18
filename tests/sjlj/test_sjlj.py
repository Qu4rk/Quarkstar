"""Synthetic tests for the SJLJ exception model (Spike 3).

Proves register save/restore, longjmp resume, and throw-to-landing-pad unwinding
on guest state — the semantics the real ``__Unwind_SjLj_*`` / ``__cxa_throw``
runtime must reproduce. No game data.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from lifter.interpret import QsCpu  # noqa: E402
from runtime.sjlj import CALLEE_SAVED, SjLjContext, SjLjManager  # noqa: E402


def make_cpu(regs: dict[int, int]) -> QsCpu:
    cpu = QsCpu()
    for k, v in regs.items():
        cpu.r[k] = v & 0xFFFFFFFF
    return cpu


def frame(r4base: int, sp: int, lr: int) -> dict:
    """A saved frame dict in the ``ctx.saved`` format."""
    return {**{f"r{r}": r4base + r for r in CALLEE_SAVED}, "sp": sp, "lr": lr}


class SetjmpLongjmpTests(unittest.TestCase):
    def test_setjmp_returns_zero_and_saves(self) -> None:
        m = SjLjManager()
        ctx = SjLjContext()
        m.register(ctx)
        cpu = make_cpu({**{r: 0x1000 + r for r in CALLEE_SAVED}, 13: 0xDEAD, 14: 0xBEEF})
        self.assertEqual(m.setjmp(ctx, cpu), 0)
        self.assertEqual(ctx.saved["r4"], 0x1004)
        self.assertEqual(ctx.saved["sp"], 0xDEAD)
        self.assertEqual(ctx.saved["lr"], 0xBEEF)

    def test_longjmp_restores_registers_and_returns_value(self) -> None:
        m = SjLjManager()
        ctx = SjLjContext()
        m.register(ctx)
        cpu = make_cpu({**{r: 0xA0 + r for r in CALLEE_SAVED}, 13: 0x100, 14: 0x200})
        m.setjmp(ctx, cpu)
        for r in CALLEE_SAVED:  # clobber
            cpu.r[r] = 0
        cpu.r[13] = cpu.r[14] = 0
        self.assertEqual(m.longjmp(ctx, cpu, 42), 42)
        for r in CALLEE_SAVED:
            self.assertEqual(cpu.r[r], 0xA0 + r, f"r{r} not restored")
        self.assertEqual(cpu.r[13], 0x100)
        self.assertEqual(cpu.r[0], 42)
        self.assertEqual(cpu.r[15], 0x200)  # resume at saved LR

    def test_caller_saved_registers_not_restored(self) -> None:
        m = SjLjManager()
        ctx = SjLjContext()
        m.register(ctx)
        cpu = make_cpu({0: 1, 1: 2, 2: 3, 3: 4, 12: 5, 13: 0x100, 14: 0x200})
        m.setjmp(ctx, cpu)
        cpu.r[1], cpu.r[2], cpu.r[3], cpu.r[12] = 99, 99, 99, 99
        m.longjmp(ctx, cpu, 7)
        self.assertEqual(cpu.r[0], 7)
        self.assertEqual(cpu.r[1], 99)  # untouched (caller-saved)
        self.assertEqual(cpu.r[12], 99)


class ThrowUnwindTests(unittest.TestCase):
    def _chain(self, *frames):
        """Build a context list; list order = registration order (last = head)."""
        m = SjLjManager()
        for ctx, saved, pads in frames:
            ctx.landing_pads = pads
            ctx.saved = saved
            m.register(ctx)
        return m

    def test_throw_unwinds_to_nearest_matching_pad(self) -> None:
        # head = inner (no pad for 1); outer has the pad -> unwind one frame.
        outer, inner = SjLjContext(), SjLjContext()
        m = self._chain(
            (outer, frame(0x20, 0x800, 0x2000), {1: 0x3000}),
            (inner, frame(0x10, 0x900, 0x1000), {}),
        )
        cpu = QsCpu()
        pad = m.throw(cpu, 1)
        self.assertEqual(pad, 0x3000)
        self.assertEqual(cpu.r[0], 1)
        self.assertEqual(cpu.r[15], 0x3000)
        self.assertEqual(cpu.r[13], 0x800)   # outer sp restored
        self.assertEqual(cpu.r[14], 0x2000)  # outer lr restored
        self.assertEqual(cpu.r[4], 0x24)     # outer r4 restored

    def test_throw_catches_at_innermost_matching_pad(self) -> None:
        # both frames catch id 1; innermost (head) wins.
        outer, inner = SjLjContext(), SjLjContext()
        m = self._chain(
            (outer, frame(0x20, 0x800, 0x2000), {1: 0x3000}),
            (inner, frame(0x10, 0x900, 0x1000), {1: 0x1100}),
        )
        cpu = QsCpu()
        pad = m.throw(cpu, 1)
        self.assertEqual(pad, 0x1100)         # innermost pad
        self.assertEqual(cpu.r[13], 0x900)    # inner sp restored

    def test_uncaught_exception_raises(self) -> None:
        outer = SjLjContext()
        m = self._chain((outer, frame(0x20, 0x800, 0x2000), {1: 0x3000}),)
        with self.assertRaises(RuntimeError):
            m.throw(QsCpu(), 99)

    def test_unregister_is_lifo(self) -> None:
        m = SjLjManager()
        a, b = SjLjContext(), SjLjContext()
        m.register(a)
        m.register(b)
        self.assertIs(m.head, b)
        m.unregister(b)
        self.assertIs(m.head, a)
        with self.assertRaises(AssertionError):
            m.unregister(b)


class NestedTryCatchScenarioTests(unittest.TestCase):
    def test_full_nested_scenario(self) -> None:
        """main -> foo -> bar, where bar throws id 7 and main catches."""
        m = SjLjManager()
        cpu = QsCpu()

        # main enters try: save its frame (distinct registers), register a pad for 7.
        cpu.r[13] = 0x7000
        for r in CALLEE_SAVED:
            cpu.r[r] = 0x20 + r
        main_ctx = SjLjContext()
        m.register(main_ctx)
        m.setjmp(main_ctx, cpu)
        main_ctx.landing_pads[7] = 0x4000  # main's "catch"

        # foo enters an inner try (no handler for 7): save a deeper frame.
        cpu.r[13] = 0x7100
        for r in CALLEE_SAVED:
            cpu.r[r] = 0x10 + r
        foo_ctx = SjLjContext()
        m.register(foo_ctx)
        m.setjmp(foo_ctx, cpu)

        # bar throws id 7: unwind foo (no pad) -> main (pad).
        cpu.r[0] = 0
        pad = m.throw(cpu, 7)

        self.assertEqual(pad, 0x4000)        # main's landing pad
        self.assertEqual(cpu.r[0], 7)        # exception id in r0
        self.assertEqual(cpu.r[15], 0x4000)  # resumed at main's handler
        self.assertEqual(cpu.r[13], 0x7000)  # main's SP restored
        self.assertEqual(cpu.r[4], 0x24)     # main's r4 restored
        self.assertIs(m.head, foo_ctx)       # contexts still linked for cleanup


if __name__ == "__main__":
    unittest.main()
