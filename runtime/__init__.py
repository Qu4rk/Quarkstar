"""Guest-state SJLJ (setjmp/longjmp) exception machinery — Phase 2 Spike 3.

Models the ARM set-jump/long-jump exception model this binary uses (imports
``__Unwind_SjLj_Register`` / ``_Resume`` / ``_Unregister`` and ``__cxa_throw``;
Phase 1). The spike proves, on synthetic guest state, that a throw unwinds to the
correct landing pad and restores the saved callee-saved registers + SP + LR
exactly — the behavior the real runtime must reproduce in Phase 4/5.
"""
