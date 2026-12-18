"""Guest-state SJLJ exception model (Spike 3).

The ARM SjLj ABI works as follows (see ``docs/ADR/ADR-0003`` §8):

* A function with a ``try`` scope allocates a *function context* and calls
  ``__Unwind_SjLj_Register`` to push it onto a singly-linked list.
* ``setjmp`` saves the callee-saved registers (r4-r11), SP, and LR, and returns 0.
* ``longjmp`` restores those registers, returns the given value in r0, and resumes
  at the saved LR.
* ``__cxa_throw`` walks the context list; for each context the personality routine
  consults the LSDA to find a landing pad. The first match restores that context's
  registers and resumes at the landing pad (with the exception object in r0).

This module models exactly that state machine on a ``QsCpu``. The real runtime
maps the ``__Unwind_SjLj_*`` / ``__cxa_throw`` imports onto these methods.
"""

from __future__ import annotations

from lifter.interpret import QsCpu  # reuse the guest-state type

# Callee-saved registers saved/restored by setjmp/longjmp.
CALLEE_SAVED = (4, 5, 6, 7, 8, 9, 10, 11)  # r4..r11


class SjLjContext:
    """One active function context (a ``try`` scope)."""

    __slots__ = ("prev", "saved", "landing_pads")

    def __init__(self) -> None:
        self.prev: "SjLjContext | None" = None
        self.saved: dict | None = None
        self.landing_pads: dict[int, int] = {}  # exception id -> resume pc


class SjLjManager:
    """Maintains the linked list of active contexts and performs unwinding."""

    def __init__(self) -> None:
        self.head: "SjLjContext | None" = None

    # -- __Unwind_SjLj_Register / _Unregister --------------------------------
    def register(self, ctx: SjLjContext) -> None:
        ctx.prev = self.head
        self.head = ctx

    def unregister(self, ctx: SjLjContext) -> None:
        assert self.head is ctx, "unregister out of LIFO order"
        self.head = ctx.prev
        ctx.prev = None

    # -- setjmp / longjmp ----------------------------------------------------
    def setjmp(self, ctx: SjLjContext, cpu: QsCpu) -> int:
        """Save r4-r11, SP, LR into ``ctx`` and return 0 (the initial return)."""
        ctx.saved = self._save(cpu)
        return 0

    def longjmp(self, ctx: SjLjContext, cpu: QsCpu, value: int) -> int:
        """Restore saved registers, set r0 = value, resume at the saved LR."""
        assert ctx.saved is not None, "longjmp before setjmp"
        self._restore(cpu, ctx.saved)
        cpu.r[0] = value & 0xFFFFFFFF
        cpu.r[15] = ctx.saved["lr"] & 0xFFFFFFFF
        return value

    # -- __cxa_throw (unwind) -------------------------------------------------
    def throw(self, cpu: QsCpu, exc_id: int) -> int:
        """Unwind to the nearest context with a landing pad for ``exc_id``.

        Restores that context's registers, puts ``exc_id`` in r0, and returns the
        landing-pad address (resume pc). Raises if no handler exists.
        """
        ctx = self.head
        while ctx is not None:
            pad = ctx.landing_pads.get(exc_id)
            if pad is not None:
                self._restore(cpu, ctx.saved)
                cpu.r[0] = exc_id & 0xFFFFFFFF
                cpu.r[15] = pad & 0xFFFFFFFF
                return pad
            ctx = ctx.prev
        raise RuntimeError(f"uncaught exception id={exc_id}")

    # -- helpers -------------------------------------------------------------
    def _save(self, cpu: QsCpu) -> dict:
        s = {f"r{r}": cpu.r[r] for r in CALLEE_SAVED}
        s["sp"] = cpu.r[13]
        s["lr"] = cpu.r[14]
        return s

    def _restore(self, cpu: QsCpu, saved: dict) -> None:
        for r in CALLEE_SAVED:
            cpu.r[r] = saved[f"r{r}"]
        cpu.r[13] = saved["sp"]
        cpu.r[14] = saved["lr"]
