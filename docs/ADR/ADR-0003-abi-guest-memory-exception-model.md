# ADR-0003 — Guest ABI, Memory Model & Exception Model

- **Status:** Accepted (Phase 2, NA-09 slice 1)
- **Date:** 2026-12-18
- **Deciders:** build-mode agent (OpenCode)
- **Relates to:** D-004 (lifted ABI), D-005 (guest memory), D-006 (C++/exceptions), D-011 (oracles)

## Context

Path B lifts the ARMv7/Thumb executable to C11 compiled to x64. Lifted guest code
and host bridge code (shims, ObjC runtime, imported C functions) exchange values
only through guest CPU state (`QsCpu`) and the 4 GiB guest arena (D-004, D-005).
For that exchange to be bit-exact, both sides must agree on exactly where each
argument and result lives in guest registers and stack. This ADR pins down the
calling convention the binary actually uses, the memory model, and the exception
model — with evidence, not assumptions.

The binary is **ARMv7-A (32-bit), Thumb-2**, an iOS build (`armv7-apple-ios`,
SDK 8.0 era). This is not the ARM64 hard-float ABI: there is no arm64 slice
(Phase 0), so the ARM64 variadic/FP ABI complexity is retired up front.

## Decision

### 1. Calling convention: AAPCS32 base standard, *softfp*

The floating-point calling convention is **softfp**: `float` and `double` values
travel in core registers (or the stack), never in VFP/NEON registers. VFP/NEON
instructions are used only *inside* a function for computation.

**Evidence.** Synthetic fixtures cross-compiled with
`clang --target=armv7-apple-ios` and disassembled (reproducible via
`tests/abi/check_compiler.py`):

- `float add_f(float,float)` loads its operands with `vmov s0, r1` / `vmov s2, r0`
  — the floats arrive in r0 and r1, then move into s-registers.
- `double hfa_probe(double,double)` loads `vmov d16, r2, r3` / `vmov d17, r0, r1`
  — the doubles arrive in r0:r1 and r2:r3.

**Consequence.** The Homogeneous Floating-point Aggregate (HFA) convention — which
places 1–4 float/double struct members in VFP registers — **does not apply** to
this binary. A struct of floats/doubles is treated as an ordinary composite.

### 2. Argument assignment (the model)

This is encoded as an executable reference model in `tests/abi/aapcs32.py`
(`assign_arguments`), asserted by `tests/abi/test_aapcs32.py`. Rules, each
verified against the compiler (AAPCS32 spec rule referenced in parentheses):

| Argument kind | Placement |
|---|---|
| fundamental word (`int`, `float`, pointer, `char`, `short`, `bool`, enum) | one register r0→r3, then one stack word |
| fundamental dword (`long long`, `double`) | **even** register pair (r0:r1 or r2:r3), else 8-byte-aligned stack slot (C.3/C.7) |
| composite (struct/union/array) | **tight-packed**: members flattened to 4-byte words, no internal padding, no even-register alignment, assigned left-to-right r0→r3 then the stack |
| memory result (`sret`) | hidden result pointer in r0; NCRN advances to r1 (A.4) |

An argument that does not fully fit the remaining registers is split between the
registers and the stack (C.5). At most one split occurs in practice for the
composite forms we observed.

**Verified examples** (all from the fixture disassembly):

- `combine64(int a, long long b, int c)` → a@r0, b@r2:r3 (r1 skipped), c on stack.
- `{int,int}` → r0:r1; `{int×4}` → r0–r3; `{int×5}` → r0–r3 + 1 stack word;
  `{int×8}` → r0–r3 + 4 stack words.
- `{char c; long long ll; char d}` → c@r0, ll@r1:r2, d@r3 — the 64-bit member is
  **not** moved to an even pair.
- `f(int x, {int,double,int} m, int y)` → m starts at r1 (tight), splitting
  r1:r2:r3 + one stack word; y follows on the stack.

### 3. Result assignment

| Result kind | Placement |
|---|---|
| fundamental word | r0 |
| fundamental dword | r0:r1 |
| composite ≤ 4 bytes | r0 |
| composite > 4 bytes | memory via hidden `sret` pointer in r0 |

An 8-byte composite (even `{double}` or `{long long}`) returns **via sret**, not
in r0:r1 — only fundamental 64-bit types return in the register pair. Verified:
`ret_s8` stores through `[r0]` and `[r0,#4]`.

### 4. `objc_msgSend_stret`

For an ObjC message whose result is a composite > 4 bytes, the `sret` pointer
occupies r0, shifting the receiver to r1 and the selector to r2. This is why the
binary imports `objc_msgSend_stret` (249 static call sites, Phase 1) as a
separate entry point. Phase 1 also recorded `objc_msgSend` (15,765 sites),
`objc_msgSendSuper2` (240), and no `objc_msgSend_fpret` (consistent with softfp:
`fpret` is an x86-ism).

### 5. Stack and register discipline

- SP is **8-byte aligned** at public interfaces (AAPCS base). Observed via the
  `bfc r4, #0, #3` alignment in a variadic fixture and by the compiler's call sites.
- r0–r3 argument/scratch; r12 (IP) scratch; r14 (LR); r13 (SP); r4–r11 callee-saved
  (v1–v8, FP). CPSR flags are **not** preserved across calls — the lifter must not
  rely on flags surviving a lifted call boundary.
- r9 (SB/TR) is platform-defined; the compiler emits it as an ordinary scratch
  register for this target, so the bridge may treat r9 as caller-saved.
- Little-endian; unaligned LDR/STR permitted (ARMv7 + EABI attribute
  `Tag_CPU_unaligned_access = 1`); `LDREX`/`STREX` still require natural alignment.

### 6. Variadic functions

Named arguments marshal exactly as above (base standard). A variadic callee saves
r0–r3 into a contiguous register-save area on the stack and walks it with
`va_arg` in 4-byte (or 8-byte for 64-bit) slots; anonymous arguments (the 5th
word onward) come from the stack. Softfp keeps FP variadic arguments in core
registers. Host shims that are variadic (e.g. `NSLog`) read the named prefix from
r0–r3 and the anonymous tail from the guest stack.

### 7. Guest memory model (D-005)

- Every guest address is a `GuestAddr32` (`uint32_t`); arithmetic wraps mod 2³².
- Guest memory is a 4 GiB arena; host pointers are **never** stored in guest
  memory; all guest reads/writes go through arena helpers.
- Segments (Phase 1, Mach-O): `__PAGEZERO`, `__TEXT` (vm 0x4000, 0xe38000),
  `__DATA` (vm 0xe3c000, 0x108000), `__LINKEDIT` (vm 0xf44000, 0xcd000).
- Little-endian throughout; per-word loads/stores for composite marshalling.

### 8. Exception model (D-006, SJLJ)

The binary uses the **set-jmp/long-jmp (SJLJ)** exception ABI, not the ARM EHABI
table-driven unwinder. Verified import surface (Phase 1): `__Unwind_SjLj_Register`
/ `_Resume` / `_Unregister` (6,394 / 6,371 / 6,397 call sites),
`__cxa_allocate_exception`, `__cxa_throw`, `__cxa_begin_catch`, `__cxa_end_catch`,
`objc_exception_throw`, `objc_exception_rethrow`; `__gcc_except_tab` ≈2,819 LSDA
entries; `setjmp` 23 / `longjmp` 52 sites.

**Rule:** guest exceptions are handled by a dedicated SJLJ manager that restores
guest registers/SP/PC to the correct landing pad. Host C++ unwinding must **never**
cross lifted guest frames. Generated C is compiled without host exception
dependence, and lifted functions do not use host `setjmp`/`throw`.

### 9. `libstdc++.6` shims (D-006)

`libstdc++.6` contributes 234 imports (175 called, 60,312 sites). These are bridged
with guest-ABI implementations (`__cxa_*`, `operator new`/`delete`, guards, RTTI
helpers) driven by the frozen import list — never by linking the host C++ ABI
across the guest boundary.

## Consequences

- **Positive:** the softfp + no-HFA finding removes the FP-in-VFP-registers and HFA
  complexity from the bridge. The composite rules are simple enough to encode as a
  small, testable model (done).
- **Cost:** the bridge codegen must consult the model (or an equivalent table) for
  every typed import/callback signature; `sret` and composite splitting must be
  handled explicitly.
- **Residual risk (flagged, not blocked):** the composite *tight-packing* observed
  here matches modern clang for `armv7-apple-ios`; the AAPCS32 spec text instead
  phrases composite marshalling as "store to memory + LDM". The two agree for all
  uniform-member structs (e.g. `CGRect`/`CGPoint`/`CGSize` — the common import
  surface), and differ only for mixed 4-byte/8-byte member structs. Because the
  game was compiled by an Apple-era clang, we treat the observed clang behavior as
  authoritative, and re-verify against the actual binary (Phase 5) before
  generating bridges for any import that takes a mixed-member struct.
- **Follow-on:** ABI conformance tests now live under `tests/abi/` (satisfies the
  §5.6 exit criterion). The model will be consumed by Phase 3/4 bridge codegen.

## Verification

```bash
python3 -m unittest tests.abi.test_aapcs32 -v      # 15 model tests
python3 tests/abi/check_compiler.py                # empirical re-derivation (clang)
```

Both observed passing on 2026-12-18 (see the Phase 2 progress-log entry).
