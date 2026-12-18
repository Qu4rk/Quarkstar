# ADR-0001 — Path B Lifter Architecture

- **Status:** Accepted (Phase 2, NA-09 slice 2)
- **Date:** 2026-12-18
- **Deciders:** build-mode agent (OpenCode)
- **Relates to:** D-001 (Path B), D-004 (lifted ABI), D-011 (oracles)

## Context

Path B lifts the ARMv7/Thumb executable to C11 and compiles it to x64. This ADR
fixes the shape of that pipeline and was validated by Spike 2 (lifter
micro-spike), which decodes a synthetic Thumb-1 subset, lifts it to C, and
checks it bit-exact against a reference interpreter.

## Decision

### 1. Pipeline: decode → lift to C → compile

```
Thumb-2/ARM binary
  → decoder (normalized instruction IR)          lifter/thumb.py
  → C emitter (qs_fn_<VA>(QsCpu*) with goto control flow)   lifter/emit_c.py
  → reference interpreter (oracle + fallback)     lifter/interpret.py
  → clang → native x64
```

Each lifted function has the D-004 shape `void qs_fn_<VA>(QsCpu *cpu)`: guest
arguments/results live in guest registers (`cpu->r[0..15]`), guest stack, and the
guest arena; there is no host calling-convention boundary across lifted frames.

### 2. Guest state: `QsCpu`

The lifted ABI surface is a single struct: 16 32-bit registers (`r0–r15`) plus the
four condition flags N/Z/C/V. r13 is the guest stack pointer, r14 the link
register, r15 the program counter. Flags are stored explicitly, not as host
flags, so a lifted call boundary never depends on host status flags (§5.2).

### 3. Explicit flag semantics

The lifter computes N/Z/C/V from explicit formulas (no reliance on host flags).
The reference formulas live in `lifter/flags.py` (`add32`/`sub32`), and the C
emitter emits the same formulas in C. Subtraction is reduced to `add(a, ~b, cin)`,
so ADD/SUB/CMP/ADC/SBC share one core primitive — verified bit-exact by the
differential test, including signed overflow (V) and carry chains.

### 4. Control flow

Direct/conditional branches lift to C `goto` labels keyed by guest VA; `bx lr`
lifts to `return`. Indirect branches and calls (VA dispatch) are not exercised by
this spike and remain the interpreter's job in the full lifter (D-011 fallback).

### 5. Reference interpreter as oracle and fallback

A hand-written interpreter (`lifter/interpret.py`) executes the same decoded IR
directly from ISA semantics, independent of the emitter. It is the primary
differential oracle (D-011), and in the full runtime any uncovered/unsupported
instruction or unresolved indirect target falls back to it and is logged.

### 6. Translation units and sharding (deferred detail)

The full binary will be sharded into ~100–250-function C translation units
(§5.7), each generated from a reachable-function manifest. This spike lifts a
single flat function; the sharding/VA-annotation machinery is Phase 3/4 work and
is not settled here.

## Consequences

- **Positive:** the core loop — decode, emit C, run, match the oracle — is proven
  on the subset that exercises the hard parts (flags, carry/borrow, shifts, load/
  store, branches). `tests/lift/` now carries 23 tests (17 unit + 6 differential).
- **Cost:** flag semantics and the `QsCpu` boundary must be kept explicit in every
  future instruction family; the interpreter and emitter must stay independent to
  preserve the oracle's value.
- **Open:** NEON *vector* lowering, atomics/exclusives, IT blocks, ARM-mode
  (non-Thumb) decode, and indirect dispatch are not yet in the subset. VFP
  *scalar* FP is now covered: `vadd/vsub/vmul/vcmp` (single + double) with
  explicit IEEE-754 semantics and FPSCR→NZCV flag mapping (vcmp), whose Thumb-2
  encodings were derived byte-exact from clang `armv7-apple-ios`. Still deferred:
  `vmov`/`vcvt`, full FPSCR (rounding-mode/FTZ/denormal) control, and NEON
  vectors — the next lifter increments (Spike 2 continuation / Phase 4).

## Verification

```bash
python3 -m unittest tests.lift.test_thumb -v        # 17 decoder/flag/interpreter tests
python3 -m unittest tests.lift.test_lift_micro -v   # 6 differential tests (clang)
python3 -m unittest tests.lift.test_vfp -v          # 13 VFP encoding + FP-semantics differential tests
```

Observed passing on 2026-12-18 (see the Phase 2 progress-log entry).
