# ADR-0001 — Path B Lifter Architecture

- **Status:** Accepted (Phase 2, NA-09 slice 2); **2026-12-28 real-game state:** lifted real-game exe plays real menu/new-game/Continue, writes and reloads real saves and renders 3D cutscene and real gameplay/HUD under software GLES (`audp11` passed f262 and reached gameplay/HUD f500–f618 with no fault — U-29 confirmed fixed; `_M_destroy` leak fixed); real ANGLE→D3D11 `angle11` ran 206 frames status=0 with 13,980 draws after the GL map/unmap writeback fix, saved-data `angle13` faulted at f201 (U-30), and leak-fixed `angle15` completed 900 frames status=0 with zero faults (U-30 not reproduced; ANGLE visible gameplay/HUD unverified under U-31); fresh-process `soft14` reloaded `soft13` saves and reached gameplay/HUD at f500–f503; implementation extended through Phase 4 NA-11 slices 1–16 and **Phase 4 closed 2026-12-20** (full Thumb/Thumb-2 decode coverage + ARM scalar core/parallel/VFP/NEON + Mach-O dyld metadata/dynamic guest executor; Python reference-runtime bring-up with M1–M5 observed, U-22–U-26 resolved, 425 Python tests pass; C runtime loader/4 GiB sparse arena in `runtime/c/qs_loader.[ch]` with dyld bind/rebase/initializer enumeration; C runtime modules `qs_sjlj`, `qs_heap`, `qs_objc`, `qs_objc_bridge`, `qs_exec` with explicit FPSCR and guest-memory binding; external branch emission for lifted shards; CTest 10/10 with Phase 5 slices 1–15 C runtime shim modules (`qs_cxx`, `qs_vfs`, `qs_foundation`, `qs_libc` incl. softfp math, `qs_gcd` incl. real worker pool, `qs_services`, `qs_objc_bridge` blocks/sync/autorelease depth, `qs_sjlj` setjmp/longjmp + guest ARM EABI LSDA parse/unwind/rethrow, and `qs_host` host loop with mid-function range continuation; 789 registered imports, 690/1,138 real names); Phase 6 slices 1–5 complete on host (2026-12-21, ~98% by rubric; host implementation complete; native hardware backends, real game traces and real hook VAs unverified): slice 1 `qs_gles` 123 names and `qs_audio` 12 names; slice 2 `qs_texture`, `qs_shader`, `qs_save`, `qs_adapt`, `qs_input`, `qs_mixer`, `qs_media`, `qs_host` wiring; slice 3 software GLES 2.0/GLSL ES subset (`qs_glsl`, `qs_softgles`), optional SDL2 host (`qs_host_sdl`), Y4M video (`qs_video`) + `qs_media` integration, WAV PCM8/24/32 + IMA ADPCM/resample; slice 4 `qs_texture_cache` (LRU cache), `qs_angle` (optional ANGLE/EGL backend abstraction + dynamic libEGL pbuffer context), `qs_hooks` (verified-fingerprint/evidence registry, no preloaded VAs), `qs_media_backend` (RGB32/PCM16 + decoder vtable), `qs_audio_device` (queued PCM device), save↔VFS bridge, A5/A12 HUD state and unified `qs_host_frame`; slice 5 `qs_angle_try_dynamic_window` native-window surface path and SDL2 queued audio through `qs_audio_device`; **924 registered imports / 825 of 1,138 real names (72.5%)**, CTest **16/16** (`qs_phase6_tests` 688 checks, `qs_host_tests` 59 checks, `qs_softgles_tests` 120 checks, `qs_host_sdl_tests` 41 checks, `qs_video_tests` 84 checks); Builder lifted-shard host-loop E2E test; ARM cluster decode 2,941/2,941 aligned words with 0 failures; clean-room **652 files / 0 violations**)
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
- **Coverage update (Phase 4 NA-11 slices 1–13):** the decoder/interpreter/emitter
  cover the full Thumb/Thumb-2 instruction set present in the local binary:
  **4,694,959 Thumb instruction lines decoded with 0 failures** in the local
  disassembly (ARM ranges and data markers excluded). Coverage includes the major
  16-bit Thumb-1 formats, `cbz`/`cbnz`, Thumb-2 `movw/movt`, wide/signed/64-bit
  loads-stores, branches/BLX, `push.w`/`pop.w`, modified-immediate and
  register/shifted data-processing, IT blocks, wide literal loads,
  variable-register shifts (`FA0x`), `ldrd`/`strd`, `tbb`/`tbh` jump tables with
  unit-label dispatch, wide LDM/STM, multiply/long-multiply/halfword multiply and
  `smmul`, bitfield ops, extend/reverse ops, CLZ, atomics/exclusives/barriers,
  VFP scalar/multiple loads-stores, core↔VFP moves, arithmetic/compare, and major
  NEON load/store, lane/replicate, integer/float data-processing, shift,
  permute, compare, integer/float/fixed-point `vcvt`, diff-length and
  long-multiply families. `QsCpu.vfp` was expanded to 256 bytes for d0–d31
  (resolves U-21).
- **Coverage update (Phase 4 NA-11 slice 14):** added `lifter/arm.py`, an ARM-mode
  (A32) scalar-core assembler/decoder with condition fields: `push`/`pop`, `bx`,
  conditional/unconditional `b`, immediate and register/shifted data-processing,
  `ubfx`, and word `LDR`/`STR` immediate/pre-index/post-index/shifted-register
  forms. Interpreter/emitter handle ARM condition guards and `addr+8` PC-relative
  memory ops. 21 clang-verified encodings and 13 tests (semantics + differential).
  Real ARM clusters decode two pushes then stop at VFP `vpush` `0xED2D0B20`
  (`0x555d08`/`0xb51008`); 982 aligned scalar words decode with 0 core-named
  misses.
- **Coverage update (Phase 4 NA-11 slice 16):** ARM-mode VFP load/store multiple
  (`vpush`/`vpop`/`vldmia`/`vldmdb`/`vstmia`/`vstmdb`, `0xED2D0B20` = `vpush
  {d0-d15}` / `0xED6D0B20` = `vpush {d16-d31}` at the real clusters): assembler
  and decoder (`lifter/arm.py`), reusing the interpreter/emitter `vldm`/`vstm`
  paths with ARM condition guards; single (s0–s31) and double (d0–d31) lists,
  IA/DB addressing, writeback, invalid-list checks, unsupported single `vldr`/
  `vstr` and other VFP forms rejected with encoding address. 15 clang-verified
  encoding rows and 17 focused tests (encoding, decode fields, real cluster bytes,
  differential semantics, conditional guard). Real ARM clusters now decode 1,056
  aligned scalar words with 0 core-named misses; linear decode runs 15 (`0x555d00`)
  and 12 (`0xb51000`) instructions before stopping at NEON (`0xf427075f` /
  `0xf3c0aa50`).
- **Coverage update (Phase 4 NA-11, ARM parallel/SEL + NEON saturating/halving/min-max/qdmulh):** `QsCpu` gained explicit 4-bit `ge` and sticky `q` fields (Python interpreter, emitted C, and `runtime/c/qs_runtime.[ch]`); emitted state output is unchanged. Added ARM-mode parallel add/sub (`S/Q/SH/U/UQ/UH` × `add16/sub16/add8/sub8/asx/sax`) and `SEL` in `lifter/arm.py`, interpreter, emitter, and C runtime (`qs_arm_parallel`, `qs_arm_sel`), with 18 clang-verified encodings and semantics/differential tests. Added NEON `VHADD`/`VHSUB` (8/16/32), `VQADD`/`VQSUB` (8/16/32/64), integer `VMAX`/`VMIN`, `VQDMULH`/`VQRDMULH` (vector and scalar-by-element), and `VQNEG`/`VQABS` across `lifter/thumb.py`, interpreter, emitter, and C runtime (`qs_neon_hqaddsub`, `qs_neon_minmax_i`, `qs_neon_qdmulh`, `qs_neon_qdmulh_scalar`, `qs_neon_qnegabs_i`); 36 clang-verified encodings and four differential tests in `tests/lift/test_neon_sat.py`. Fixed `SEL` decode mask, `vqneg` sign-bit encode check, vqneg/vqabs width decode, and unsigned 64-bit saturating-add overflow detection. Real ARM cluster linear decode now runs 109/891 instructions before stopping at NEON shift `0xEF90CAC7` and two-register misc `0xFFB44986`. Full Python suite **402 tests, 0 failures**; CTest 2/2; `run_ci.py` exit 0; clean-room 321 files / 0 violations.
- **Coverage update (Phase 4 NA-11, ARM-cluster NEON decode closure):** added scalar long multiply-by-element (`neon_vmull_scalar`/`neon_vmlal_scalar`/`neon_vmlsl_scalar`), shift-narrow (`vshrn`/`vrshrn`/`vqshrn`/`vqrshrn`/`vqshrn_u`/`vqrshrn_u`/`vqshrun`/`vqrshrun`), saturating narrowing move (`vqmovn`/`vqmovn_u`/`vqmovun`), `vtbl`/`vtbx`, add/subtract-high-narrow (`vaddhn`/`vraddhn`/`vsubhn`/`vrsubhn`), saturating doubling long multiply/accumulate (`vqdmlal`/`vqdmlsl`/`vqdmull`), and structure load/store multiple (`vld2_multi`..`vst4_multi`) across `lifter/thumb.py`, interpreter, emitter, and C runtime helpers. Fixed `VLD3` itype 4/5 alignment restriction. Added `tests/lift/test_arm_neon.py` (58 clang-verified encodings, decode/ARM-mapping tests, invalid-form rejections, interpreter semantics, four interpreter-vs-compiled-C differential tests). Real ARM clusters decode **2,941/2,941 aligned words with 0 failures** (`0x555d00` 960, `0xb51000` 1,981). Full Python suite **418 tests, 0 failures**; CTest 2/2; `run_ci.py` exit 0; clean-room 322 files / 0 violations.
- **Coverage update (Phase 4 NA-11 slice 15):** Mach-O dyld/import metadata
  parsing (`runtime/loader.py`) and a dynamic guest executor (`runtime/executor.py`)
  now run real `main` `0xbd8e10` under the reference interpreter with valid guest
  argc/argv/envp (**M1 complete on the reference runtime**); the run dispatches
  import stubs to host shims and stops at unimplemented C++ import
  `__ZNSsC1EPKcRKSaIcE` (`0xbe2558`). Fixed `add_hi`/`cmp_hi`/`mov_hi` Rm=15
  PC-operand semantics in interpreter and emitter.
- **Coverage update (Phase 4 reference-runtime bring-up, 2026-12-20):** Python
  reference-runtime shims (`runtime/{cxx,darwin,foundation,objc,uikit,gles,audio,libc,libm,compiler_rt}.py`)
  carry real `main` through app launch into `GameDelegate drawViewEventPump:`
  asset loading (real `.g4` archives open and guest `0xbf3f68` LZ4-decompresses
  asset data; 6 decompressions / 4,260,309 bytes in the latest run, no fallbacks).
  U-22/U-23 are resolved: implemented copy-on-write `std::string::reserve` and
  guest `stringstream`/VTT/locale ABI shims (`runtime/cxx.py`, `runtime/executor.py`),
  and fixed NaN payload/sign propagation in the interpreter. A clean replay from
  ignored `local_run/tmp/snap_vfx_ctor.pkl` returns from `main` at step 5,559,665
  (`r0=0`) and enters the pump; later pump replays returned callbacks 4–15
  (callback 11 read `city_high.g4`) and reached **GL 18 draws / 18 presents /
  183 programs / 282 shaders** with real asset streaming (58 fast LZ4
  decompressions / 2,636,619 bytes, 0 fallbacks), then hit guest heap exhaustion
  in `runtime/cxx.py` `push_back` (`_new_rep` -> `exe.alloc`) at pc `0xcc548`
  after 124,105,909 steps (U-25; fault snapshot saved). Guest `stringstream` primary/secondary vptr and ios-state-byte initialization
  plus `istream`/`getline` state updates and `basic_ios::clear` state resets
  (`runtime/cxx.py`, 17 focused tests including float/double `_M_extract` shims) make guest extraction loops terminate. A
  resumed pump replay returned from `drawViewEventPump:` callbacks 4–15 and
  reached **GL 18 draws / 18 presents / 183 programs / 282 shaders** after the
  callback-16 fault at `__ZNSi10_M_extractIfEERSiRT_` (`std::istream::_M_extract<float>`)
  was shimmed with float/double extraction helpers. U-24 was stale snapshot
  instruction-cache entries, fixed in the ignored `local_run/tmp/snap.py` helper.
  Full Python suite: **419 tests, 0 failures** (after the U-25/U-26 fixes,
  ARM parallel/SEL + NEON saturating/halving/min-max/qdmulh/qneg/qabs, the
  ARM-cluster NEON decode closure, and the C runtime/FPSCR slice);
  `scripts/run_ci.py` passes CMake/CTest (3/3), Rust fmt/clippy/tests (9), Python
  419 tests, and clean-room (`331 files / 0 violations`). The C runtime loader/4 GiB sparse arena is ported
  (`runtime/c/qs_loader.[ch]`, `qs_loader_tests`), including dyld bind/rebase and
  initializer enumeration helpers (`qs_find_stub_address`, `qs_find_export_value`,
  `qs_apply_bindings`, `qs_apply_rebases`, `qs_initializer_entries`); new C runtime
  modules add `qs_sjlj` (register/unregister, setjmp/longjmp, landing pads, throw),
  `qs_heap` (free-reusing/splitting guest heap with sparse 64 MiB chunk growth),
  `qs_objc` (`__objc_classlist`/categories/protocols/methods/categories merge/host
  placeholders/super-chain lookup), and `qs_exec` (VA dispatch, import bridge with
  call log/missing tracking, core Darwin imports, `qs_run_initializers`); explicit
  `QsCpu.fpscr` with `qs_fpscr_read`/`qs_fpscr_write` (mask `0x07FF9F9F`) is in the
  interpreter, emitted C prologue, and C runtime; lifted C memory helpers now bind
  to `QsGuestMemory` with a fault hook (static test arena when unbound). A fresh
  reference-executor probe runs all 898 initializers to return (1,417,771 steps,
  3.2 s), and a clean boot from entry returns from `main` and reaches run-loop
  callback 6 (`drawViewEventPump:`, returned with GL `0/0/40/62`). A real-binary C
  probe (`local_run/tmp/probe_c_runtime.c`, ignored) matched Phase 1 counts (208
  non-host classes, 8 categories, 58 protocols, 3,351 selrefs, 316 classrefs,
  3,532 instance + 604 class methods; 30 sections, 8,628 binds, 896 stubs),
  resolved `AppDelegate Present:` → `0xbf5c5d` and `GameDelegate drawView:` →
  `0xa88d`, and ran all 898 real `__mod_init_func` entries via counted C dispatch
  (898 distinct registrations, 0 duplicates). Static FPSCR evidence is closed for
  this binary: Thumb 8,175 `vmrs` (8,057 plain + conditional), 0 `vmsr`; ARM
  clusters 0 `vmrs`/`vmsr` — control bits stay reset (control storage/read/write
  implemented for completeness).
- **Phase 4 closed (2026-12-20):** M2–M5 closed; pump replay reaches GL 29 draws /
  27 presents (183 programs / 282 shaders) with no fault. Phase 5+ residue:
  full C++/libstdc++/Foundation/UIKit bridge shims in the C runtime and real
  lifted-function execution from the built exe; atomics runtime lowering
  details; single `vldr`/`vstr` and unobserved ARM core forms if reached;
  continued pump callbacks/asset loading (see `AGENTS.md` §11/§14
  U-02/U-03/U-04/U-17/U-27).

## Verification

```bash
python3 -m unittest discover -s tests -v            # full suite: 425 tests, 0 failures on 2026-12-20
python3 scripts/run_ci.py                             # CMake/CTest + Cargo fmt/clippy/tests + Python + clean-room
python3 -m unittest tests.lift.test_arm -v          # 22 ARM-mode encoding + differential tests
python3 -m unittest tests.lift.test_arm_neon -v     # ARM-cluster NEON decode closure tests (16 tests)
python3 -m unittest tests.lift.test_thumb -v        # 17 decoder/flag/interpreter tests
python3 -m unittest tests.lift.test_thumb2 -v       # 23 Thumb-2 encoding + differential tests
python3 -m unittest tests.lift.test_thumb2_neon2 -v # NEON/Thumb-2 extension encoding + differential tests
python3 -m unittest tests.lift.test_neon_dp -v      # NEON data-processing tests
python3 -m unittest tests.lift.test_neon_sat -v     # NEON halving/saturating/min-max/qdmulh/qneg/qabs tests
python3 -m unittest tests.lift.test_vfp -v          # 13 VFP encoding + FP-semantics differential tests
python3 -m unittest tests.lift.test_control_64 -v   # 7 CBZ/CBNZ + LDRD/STRD tests
python3 -m unittest tests.lift.test_tbb -v          # 6 TBB/TBH jump-table tests
python3 -m unittest tests.loader.test_executor -v   # 5 dyld metadata + dynamic executor tests
```

Observed passing on 2026-12-18 (Phase 2 base tests) and 2026-12-19: full Python suite 318 tests OK, `tests.lift.test_arm` 13 OK, `tests.loader.test_executor` 5 OK, CMake build exit 0 / CTest 1/1 PASS, clean-room 299 files / 0 violations; full Thumb disassembly decode census 4,694,959 instructions / 0 failures; ARM clusters decode 982 aligned scalar words / 0 core-named misses (both stop at VFP `vpush`); real `main` entered on reference runtime with valid argc/argv/envp (M1 complete). On 2026-12-20 the reference runtime advanced through launch and real asset loading (M4 evidence observed); after the U-22/U-23 fixes a clean replay returns from `main` and the pump reports GL 2 draws / 2 presents (M5 evidence observed on the reference runtime; not formally closed). Final verification on 2026-12-20: **421 Python tests, 0 failures** (after ARM VFP load/store multiple slice 16, the M2 static-initializer evidence slice, the C runtime loader slice, the CFUUID shim, guest `stringstream`/`istream` ABI/state fixes, U-24 snapshot-cache fix, float/double `_M_extract` shims, U-25/U-26 string/allocator fixes, C runtime dyld fixup/initializer helpers, ARM parallel/SEL + NEON saturating/halving/min-max/qdmulh/qneg/qabs coverage, the ARM-cluster NEON decode closure, and the C runtime ObjC bridge/closeout; see `AGENTS.md` §11); reference-runtime pump replay reaches GL `29/27/183/282` with real asset streaming (300M+ steps, still running at handoff, no fault/import); `scripts/run_ci.py` passes CMake/CTest (3/3: `qs_runtime_tests`, `qs_loader_tests`, `qs_exec_tests`), Rust fmt/clippy/tests (9), Python 421 tests, and clean-room scan; clean-room scan `checked 333 file(s); 0 violation(s)`. On 2026-12-20 the C runtime added `qs_sjlj`, `qs_heap`, `qs_objc`, `qs_exec`, explicit FPSCR read/write, guest-memory binding/fault hook, and the real-binary C probe validated Phase 1 ObjC counts and ran all 898 initializers via counted C dispatch. See `AGENTS.md` §11 for full evidence.


## Update 2026-12-20 — Phase 4 closeout

Phase 4 is complete. External `bl`/`blx_imm`/`b`/`b_uncond`/`cbz`/`cbnz` targets
outside a lifted unit now emit as guest-PC set + return for host dispatch, and
the C runtime has the sparse 4 GiB arena/Mach-O loader, dyld bind/rebase and
initializer enumeration, guest heap, SJLJ manager, dispatch/executor, ObjC
registry and `qs_objc_bridge` (objc_msgSend/Super2/stret with `QS_REDIRECT`
guest IMP dispatch and host fallbacks, verified against the real binary:
`AppDelegate Present:` -> `0xbf5c5c`, `GameDelegate drawView:` -> `0xa88c`).
On the reference runtime, M1–M5 are observed: real `main`, all 898 static
initializers, ObjC launch and run-loop callbacks, real `.g4` asset loading/LZ4
decompression, and 29 GL draws / 27 presents (183 programs / 282 shaders).
All 4,694,959 local Thumb instructions and all 2,941 aligned ARM words decode
with 0 failures. Verification: 421 Python tests OK; CTest 3/3
(`qs_runtime_tests`, `qs_loader_tests`, `qs_exec_tests`); `scripts/run_ci.py`
exit 0; clean-room 333 files / 0 violations. Phase 5+ residue: full
C++/libstdc++/Foundation/UIKit import shims in the C runtime and the lifted
real-binary C frame, residual ARM NEON/DSP/FPSCR hardening.

## Update 2026-12-21 — Phase 5 slices 1–15 complete; Windows presets validated (pre-Phase-6 historical)

Phase 5 runtime scope is **complete on host** (slices 1–15), and Windows x64 presets (`dev-win-x64`, `release-win-x64`) built and passed CTest **10/10** on the Windows 11 Arm64 VM under x64 emulation — **pre-Phase-6/Phase-5 historical validation only (789 imports / 196 checks): not native x86-64 and not the Phase 6 modules (CTest 16/16, 924 imports / 227 checks).** Primary continuation is the Windows x86 laptop — exact state, commands and ordered native tasks in `AGENTS.md` §11 "Windows x86 laptop handoff" and `docs/dev/BUILD.md` §"Windows x86 laptop handoff". The C
runtime now carries shim modules for every §5.9 layer: `qs_cxx`
(C++/libstdc++), `qs_vfs`, `qs_foundation` (Foundation/CF/UIKit + NSRunLoop
timers/sources), `qs_libc` (Darwin/POSIX/pthread + 15 softfp math shims),
`qs_gcd` (GCD/OSAtomic + real pthread/Win32 worker pool + queued host pump),
`qs_services` (offline network/Security/device/AddressBook), `qs_objc_bridge`
(blocks, autorelease pools, recursive sync depth/counters), `qs_sjlj`
(setjmp/longjmp imports + guest ARM EABI LSDA parse/classify/unwind/rethrow),
and `qs_host` (host loop binding every layer, M1 setup, initializer runner,
rebase/bind resolver, import-stub/external-PC dispatch, mid-function range
continuation, and GCD/timer pump). Lifted C emits a mid-function resume switch
(`r15` → instruction label; out-of-range normal entry) and next-sequential fall-through at the end of a lifted range (matching the interpreter for split ARM chunks);
`qs_dispatch_register_range`/`qs_dispatch_find_containing` re-enter returned
PCs. A Builder host-loop E2E test compiles a generated lifted shard with the
runtime archive and runs it through `qs_host_init`/`qs_host_call` (`r0=8`,
`r15=0`). The frozen import census has **789 registered names with 0 collisions
(690 / 1,138 real names, 60.6%)**; remaining real names are 123 GLES + 12
audio/video (Phase 6 scope), with data symbols/ObjC classes resolved by host
binding. Per-symbol reached-import rows live in `docs/STUB_REGISTRY.md`.
Verification: **CTest 10/10** on macOS and **pre-Phase-6** Windows presets (the
Phase 6 tree is CTest **16/16** on macOS only, not yet on Windows), **Python 425
tests OK**, `scripts/run_ci.py` exit 0 (Rust fmt/clippy/9 tests, clean-room
**610 files / 0 violations** at Phase 5 close; **652 files / 0 violations** with
Phase 6). Remaining Phase 5 validation/integration work:
lifted real-binary C executable to first frame through `qs_host_run`,
per-symbol rows for remaining reached imports, full NSRunLoop source
integration, growable catch type-info matching, and native x86-64 Windows 11
hardware validation (Phase 9 gate). The Phase 5 + Phase 6 tree is now
committed/pushed through `62651fd` and GitHub Actions run `50771759885` is green
(after six Linux-portability fixes). See `AGENTS.md` §11, §13 NA-12/NA-13 and §14.

## Phase 6 slices 1–5 update (2026-12-21)

Phase 6 slices 1–5 are complete on host (uncommitted, ~98% by rubric; host implementation complete; native hardware backends, real game traces and real hook VAs remain unverified):
slice 1 adds `runtime/c/qs_gles.[ch]` (all 123 callable GLES 2.0/EAGL names)
and `qs_audio.[ch]` (all 12 callable AudioToolbox/AudioSession/AudioUnit
names); slice 2 adds `qs_texture.[ch]` (8 GL texture formats, software
transcode to RGBA8888), `qs_shader.[ch]` (GLSL ES preflight/link/logs),
`qs_save.[ch]` (atomic save container, rotation, recovery, export/import),
`qs_adapt.[ch]` (A1–A12 matrix/config/checks), `qs_input.[ch]` (bindings,
capture, focus, pointer map), `qs_mixer.[ch]` (float mixer, 3D pan, WAV
decode, s16, A/V clock) and `qs_media.[ch]` (MediaPlayer state machine),
wired into `qs_gles`/`qs_audio` and `qs_host`; slice 3 adds `qs_glsl.[ch]` +
`qs_softgles.[ch]` (GLSL ES 1.00 subset interpreter and CPU GLES 2.0
rasterizer, opt-in via `QsGles.soft`), `qs_host_sdl.[ch]` (optional dynamically
loaded SDL2 window/input/audio backend), `qs_video.[ch]` (Y4M decoder) wired
into `qs_media`, and WAV PCM8/24/32 + IMA ADPCM decode and resampling in
`qs_mixer`; slice 4 adds `qs_texture_cache.[ch]` (LRU decoded-RGBA cache wired
into compressed GLES uploads), `qs_angle.[ch]` (injectable backend + dynamic
libEGL ES2 pbuffer context, `QS_ANGLE_LIBRARY` override), `qs_hooks.[ch]`
(verified-fingerprint/evidence registry, no preloaded game VAs),
`qs_media_backend.[ch]` (RGB32/PCM16 conversion + `QsMediaBackend` vtable in
`qs_media` tick), `qs_audio_device.[ch]` (queued PCM device pumped by the host
frame), save↔VFS export/import, A5/A12 HUD state and unified `qs_host_frame`;
slice 5 adds `qs_angle_try_dynamic_window`/`qs_host_angle_try_dynamic_window`
(native-window `eglCreateWindowSurface` path with software fallback) and routes
SDL2 queued audio through `qs_audio_device` (`sdl_audio_backend`,
`qs_host_sdl_audio_device_open`).
**Current update (2026-12-22):** see `Real-game update (2026-12-22, HEAD
599737b)` at the end of this file for the lifted real-game boot, touch and
software-GLES evidence; the 2026-12-21 paragraph below is historical.
The C runtime bridge registers **924 import names / 825 of 1,138 real names
(72.5%)**. Verification: CTest **16/16** (`qs_gles_tests` 691 checks,
`qs_audio_tests` 206 checks, `qs_phase6_tests` 688 checks, `qs_host_tests` 59
checks, `qs_softgles_tests` 120 checks, `qs_host_sdl_tests` 41 checks,
`qs_video_tests` 84 checks, `qs_import_surface_tests` 924 imports / 227
checks), Python **425 tests OK**, `scripts/run_ci.py` exit 0, clean-room **652
files / 0 violations**. Phase 6 rubric weighted ~98% (graphics ~98%, audio ~98%,
video ~95%, input/A1–A12 ~98%, saves ~98%, Builder/host ~98%; host implementation
complete). Not yet observed:
real ANGLE→D3D11/HW GPU rendering, real WASAPI/miniaudio/MP3 output, Media
Foundation H.264/AAC decode, real game save-format/hook activation, Windows
runs of the slice 4–5 modules, lifted real-binary C frame. Next: backend
integration and M6–M9 bring-up (see `AGENTS.md` §11, §13 NA-13 and §14).


## Real-game update (2026-12-22, HEAD `599737b`)

- The authorized local IPA (`local_inputs/game.ipa`, `cryptid == 0`) lifts to a
  native Windows executable under `local_run/builder_real`; the exe boots 8
  frames through `qs_host_run` with no guest fault, `initializers=898`,
  `foundation_missing=0`, and touch reaching `MainGLView`.
- `runtime/c/qs_foundation.c` now attaches the root view to the key window and
  implements `NSArray -countByEnumeratingWithState:objects:count:`;
  `runtime/c/qs_softgles.c` copies client-side indices and renders point/line
  modes, producing 720 visible pixels (a line) in bound FBO 1. This is not yet
  a real game logo/menu/gameplay frame; the current exe links 183/183 observed
  programs (`link_fail=0`; the old 32/52 count was stale).
- **2026-12-23 startup finding:** the state machine at `0x3de2c4` increments
  from state 0 to 31 once per host frame via a TBH table at `0x3de346`; state
  31 (`0x3df506`) waits about 3 s on guest `_time()` (`0x3ddf54`, stub
  `0xcba718`), then state 32 runs completion and returns 1; caller `0x411824`
  runs post-init `0x5ac74/0x66530/0x5aed8`. `runtime/c/qs_host.c` fixed a
  frame time-delta bug so guest time advances with `QS_HOST_FRAME_MS`; the
  real lifted exe was rebuilt after the fix and 72/180-frame runs reach state
  32 at frame 65 (`status=0`, no fault, 72 draws / 72 presents, 183/183
  programs linked).
- **2026-12-23 SNS trace:** `ClientSNSInterface::login(CLIENT_SNS_GAME_CENTER)
  canBeMade = 1` at frame 64→65 queues a 204-byte LOGIN request in the SNS
  manager list (`this=0x80511508`, list at `this+0x1c`); the request stays
  state 0 (INACTIVE) through frame 72 with no GameKit calls/blocks, while the
  earlier INIT request was processed and removed in frame 1. Static decode:
  SNS update `0x6a4ca0` (called from `0x558424` ← `0x47fb3c` ← per-frame
  `0x2866c`) skips the INACTIVE→PROCESSING transition when byte `[helper+1]`
  of the global 88-byte helper at `0xED9358` is non-zero (not yet confirmed at
  runtime; next probe dumps that helper). Env-gated diagnostics added in
  `qs_libc_extra.c`/`qs_host.c`/`qs_runtime.c` are uncommitted.
- Latest local verification: dev preset CTest 18/18 on the working tree,
  builder pytest 11 passed / 5 skipped, clean-room 960 files / 0 violations
  after the 2026-12-23 doc edits (908 before). Phase 6 tasks 5–6/M6–M9 remain open (no guessed
  save format or hook VA).
