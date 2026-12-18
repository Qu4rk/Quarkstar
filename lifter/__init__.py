"""Lifter micro-spike: minimal ARMv7/Thumb decoder, C emitter, reference interpreter.

Phase 2 Spike 2 — proves the core Path B loop on a synthetic instruction subset:
decode Thumb-1 instructions, lift them to C, and check the lifted result against
an independent reference interpreter. No game code is involved.
"""
