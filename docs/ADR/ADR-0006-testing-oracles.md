# ADR-0006 — Testing Oracles & Deterministic Runtime Controls

- **Status:** Accepted (Phase 2, NA-09 slice 4)
- **Date:** 2026-12-18
- **Deciders:** build-mode agent (OpenCode)
- **Relates to:** D-011 (verification backends)

## Context

Path B lifts ARMv7 to C. Without an original iOS device (§4.3, risk #17), parity
must be proven by differential testing against independent oracles, plus
deterministic runtime controls that make the guest reproducible. This ADR fixes
the oracle hierarchy and the determinism knobs.

## Decision

### 1. Oracle hierarchy

1. **Reference interpreter (primary oracle + fallback).** A hand-written
   interpreter (`lifter/interpret.py`) executes the decoded instruction IR
   directly from ISA semantics, independent of the C emitter. It is the
   first-divergence oracle and the runtime fallback for unsupported opcodes and
   unresolved indirect targets. **Built and exercised in Spike 2.**
2. **Lifted C (the artifact under test).** Generated C (`lifter/emit_c.py`) is
   compiled and executed; its final guest state is compared bit-exact against the
   interpreter. **Built and exercised in Spike 2** (`tests/lift/test_lift_micro.py`).
3. **Unicorn** — an independent emulator used for *pure* instruction/function
   cases to catch bugs shared by the interpreter and emitter. Not installed on
   the current macOS host; wired in when available (optional, never a gate).
4. **QEMU** — used only to adjudicate FP/SIMD accuracy disputes. Optional.

### 2. Differential discipline

- Compare registers (r0–r15), the N/Z/C/V flags, and memory (checksum, with
  per-word dumps on failure). First divergence stops the test with the offending
  instruction address.
- The interpreter and emitter must stay independently written so they do not
  agree by construction; this is why `lifter/flags.py` (interpreter) and the C
  helper in `emit_c.py` duplicate the same formulas rather than share code.

### 3. Deterministic runtime controls

For reproducible replay and tests (§5.11):

- virtual monotonic clock (separate from wall clock),
- fixed date,
- seeded RNG,
- scripted input,
- recorded import responses,
- optional serialized scheduling (single-thread/serial mode).

### 4. Test layers

| Layer | Content |
|---|---|
| unit | decoder, flags, interpreter, ABI model, SJLJ model, path normalization |
| integration | synthetic guest programs exercising OS/ObjC/GL/audio/GCD bridges |
| differential | all implemented instruction families + representative real functions |
| visual/perf | local-only golden frames, RenderDoc captures, frame-time histograms |

## Consequences

- The interpreter is not throwaway: it is the fallback in the shipped runtime, so
  it must stay correct and be kept in sync with each new instruction family.
- Unicorn/QEMU are optional; their absence must never block a gate that the
  interpreter+emitter differential can decide.
- Determinism controls are required before any real-binary replay work (Phase 4+).

## Verification

```bash
python3 -m unittest tests.lift.test_lift_micro -v   # interpreter vs lifted C (6 cases)
python3 -m unittest tests.sjlj.test_sjlj -v         # SJLJ model (8 cases)
```

Observed passing 2026-12-18.
