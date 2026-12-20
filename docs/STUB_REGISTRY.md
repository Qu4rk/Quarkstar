# Stub Registry (Phase 1 seed)

> **Status:** seeded from the frozen Phase 1 import census. This tracked file
> records categories, counts, ownership, and initial status only. The complete
> per-symbol binding/classification manifest (all 1,138 imports) is local-only
> at `local_inputs/manifests/imports_classified.json`; it is not committed.
> When the runtime/shims are implemented (Phase 5), every import must have a
> row here or in a generated registry with behavior, test, and owner.

## 1. Contract

- Every undefined external import in the authorized v1.6.1 ARMv7 executable is
  classified (1,138 / 1,138; 0 unknown) and bound by the Mach-O bind stream.
- **No silent fallbacks.** Unimplemented imports reached at runtime must log
  and trap with guest thread/VA context.
- Status values: `needs-real-impl` (no host behavior yet), `no-op` (approved
  deliberate no-op with test), `partial` (behavior incomplete), `implemented`
  (tested), `blocked` (cannot implement without decision/spike).
- Owner values are phase/component placeholders until implementation starts.
- Boot seam evidence is in `docs/PHASE1_FINDINGS.md` §4.
- 96 of the 896 `__picsymbolstub4` entries point to in-binary defined exports
  (local PIC stubs), not to external imports. They are **not** host import
  shims; the loader must resolve them to guest targets.

## 2. Import census by category

Counts are distinct undefined symbols; "called" = at least one static
`__picsymbolstub4` call site in `local_inputs/analysis/text_disasm.txt`;
"weak" = weak import binding.

| Category | Imported | Called | Call sites | Weak | Owner | Initial status |
|---|---:|---:|---:|---:|---|---|
| `darwin_libc` | 273 | 262 | 20,183 | 273 | `shims/darwin` | `needs-real-impl` |
| `cpp_runtime` (`libstdc++.6`/C++ ABI) | 234 | 175 | 60,312 | 0 | `shims/cxx` | `needs-real-impl` |
| `foundation_corefoundation` | 140 | 41 | 308 | 0 | `shims/foundation` | `needs-real-impl` |
| `uikit_quartzcore_coregraphics` | 129 | 62 | 250 | 70 | `shims/uikit` | `needs-real-impl` |
| `gles` | 128 | 120 | 448 | 3 | `shims/gfx` | `needs-real-impl` (Phase 2 graphics spike passed; shim pending) |
| `network_device` | 84 | 31 | 78 | 11 | `shims/services` | `needs-real-impl` (offline policy) |
| `objc_runtime` | 36 | 30 | 19,006 | 5 | `runtime/objc` | `needs-real-impl` |
| `services_offline` | 33 | 8 | 33 | 4 | `shims/services` | `needs-real-impl` (A1–A4 policy) |
| `pthread` | 32 | 32 | 2,851 | 32 | `runtime/threads` | `needs-real-impl` |
| `audio_video` | 22 | 12 | 39 | 10 | `shims/audio` | `needs-real-impl` |
| `gcd` | 9 | 8 | 103 | 9 | `runtime/gcd` | `needs-real-impl` |
| `darwin_blocks` | 5 | 3 | 455 | 5 | `runtime/objc` | `needs-real-impl` |
| `input_motion` | 4 | 0 | 0 | 4 | `shims/input` | `needs-real-impl` (dynamic use check) |
| `file_types` | 4 | 2 | 2 | 0 | `shims/foundation` | `needs-real-impl` |
| `sjlj_exceptions` | 3 | 3 | 19,162 | 3 | `runtime/sjlj` | `needs-real-impl` |
| `atomics_barriers` | 2 | 2 | 16 | 2 | `shims/darwin` | `needs-real-impl` |
| **Total** | **1,138** | **791** | **124,022** | **431** | | |

## 3. Boot-seam reached imports (first implementation priority)

Across 41 selected boot-seam functions there are 88 direct stub call sites over
16 distinct imports. No unmatched stub names remain.

| Subsystem | Distinct symbols | Boot call sites | Examples / notes | Owner | Status |
|---|---:|---:|---|---|---|
| C++ runtime/`libstdc++.6` | 7 | 29 | allocation (`operator new`/`delete`), string construct/assign/destroy, exception cleanup helpers | `shims/cxx` | `needs-real-impl` |
| Darwin libc | 4 | 10 | `strlen` 5, `sysctl` 2, `__stack_chk_fail` 2, `sprintf` 1 | `shims/darwin` | `needs-real-impl` |
| SJLJ exceptions | 3 | 9 | `__Unwind_SjLj_Register` 3, `__Unwind_SjLj_Unregister` 3, `__Unwind_SjLj_Resume` 3 | `runtime/sjlj` | `needs-real-impl` (Phase 2 SJLJ spike passed; shim pending) |
| ObjC runtime | 2 | 40 | `_objc_msgSend` 39, `_objc_msgSendSuper2` 1 | `runtime/objc` | `needs-real-impl` |

Notes:
- Boot-path Objective-C dispatch also occurs through runtime imports counted in
  the full census; the boot-seam range count is a direct-stub lower bound.
- `GameDelegate didFinishLaunching` (`0xb770`) contains 62 of the 88 direct
  boot-seam stub sites, mostly `objc_msgSend` plus C++ string helpers.
- `sysctl` is the first device-identity hook candidate (A9); see
  `docs/PHASE1_FINDINGS.md` §5.3.

## 4. Runtime/ABI surface priorities

| Surface | Imported | Called | Key facts |
|---|---:|---:|---|
| ObjC messaging/ABI | 36 total | 30 | `objc_msgSend` 15,765 sites; `objc_msgSend_stret` 249; `objc_msgSendSuper2` 240; no `objc_msgSend_fpret` import; `objc_retain`/`release` weak; `objc_storeStrong` 42; `objc_sync_*`; property get/set; blocks weak (`__Block_object_assign` 222, `__Block_object_dispose` 232) |
| SJLJ/C++ exceptions | 3 SJLJ + 234 C++ | 3 + 175 | `__Unwind_SjLj_*` 19,162 combined sites; `__cxa_atexit` 1,859; `__cxa_guard_*`; `__cxa_begin/end_catch`; `__cxa_throw` 3; `__cxa_rethrow` 513; `longjmp` 52; `setjmp` 23 |
| GLES | 128 | 120 | Uncalled: `EAGLContext` class, `glBeginQueryEXT`, `glEndQueryEXT`, `glInvalidateFramebuffer`, 4 EAGL constants. Capability probing via `glGetString` + `strstr` (8 extension checks) |
| Audio | 22 | 12 | AudioToolbox/AudioSession/AudioUnit all 12 called; MediaPlayer 10 imported/0 called; AVFoundation/OpenAL not imported |
| Services/offline | 33 | 8 | Only AddressBook has call sites (8 symbols, 33 sites). StoreKit 4, GameKit 11, iAd 2, AdSupport 1, MessageUI 2, AddressBookUI 1 have 0 static calls and are candidates for A1–A3/A10 policy shims |
| Network/device | 84 | 31 | CFNetwork 19 called; SystemConfiguration 8 called (reachability); Security 4 called; CoreTelephony 13 imported/0 called; MobileCoreServices 4 imported/2 called |
| GCD/pthread/atomics | 9 + 32 + 2 | 8 + 32 + 2 | all pthread/atomics weak; `dispatch_async` 70, `dispatch_once` 13; `OSAtomicAdd32` 1, `OSMemoryBarrier` 15 |

## 5. Offline/service policy candidates (Phase 6 A1–A4, A10)

| Import group | Imported | Called | Policy candidate (not yet implemented) | Evidence needed before locking |
|---|---:|---:|---|---|
| StoreKit | 4 | 0 | A1: suppress purchase/store UI; offline entitlement/ownership policy; never fabricate consumable currency | Runtime Xref of dynamic class lookup + StoreKit flow trace |
| GameKit | 11 | 0 | A2: offline local player/no sign-in/multiplayer; hide Game Center view controllers | Dynamic usage trace; `UIRequiredDeviceCapabilities` requires `gamekit` |
| iAd + AdSupport | 3 | 0 | A3: zero-size banner/no ad requests/no ad tracking identifiers | Dynamic usage trace; banner view callbacks |
| AddressBook/AddressBookUI | 13 | 8 | A3/Privacy: deny/minimize contact access; no permission prompts blocking boot | Trace `ABAddressBook*` call sites and UI prompts |
| MessageUI | 2 | 0 | A10: disable mail/message compose presentation | Dynamic usage trace |
| CoreTelephony | 13 | 0 | Offline: stable carrier/radio info without device prompts | Dynamic usage trace |
| Reachability (`SystemConfiguration`) | 9 (8 called) | 29 sites incl. reachability | A4: report offline immediately; ensure no boot stalls | Trace reachability callback/queue behavior |
| GameController/CoreMotion | 4 | 0 | A5: not confirmed active; if dynamically queried, report no controller/motion | Trace dynamic class lookup and responder input |

## 6. Maintenance rules

1. Update the local per-symbol manifest whenever an import is reclassified or
   its call-site census changes; regenerate aggregate tables here.
2. Every shim PR must update status/owner/test and add a synthetic fixture test
   (no game data in tests).
3. Any import resolved as a deliberate `no-op` must record the policy ID
   (A1–A12) and test that would fail if it unexpectedly becomes reached.
4. Do not commit generated per-import tables containing full symbol dumps; keep
   the inspectable full list in ignored `local_inputs/` and commit only
   aggregate/registry documentation unless a later ADR approves a generated
   registry format.

## 7. Phase 4 reference-runtime status (2026-12-20, partial; not the final registry)

The Python reference runtime now has partial shims used by real-binary replay:
`runtime/{libc,darwin,foundation,objc,uikit,gles,audio,libm,compiler_rt,cxx}.py`
(plus `runtime/executor.py` dispatch). These cover reached boot/asset-loading
imports, including Security keychain (`_SecItemCopyMatching` returns `-25300`,
writes 0 to `*r1`; add/update/delete return 0), `_CFBundleGetValueForInfoDictionaryKey`
(nil key defaults to `CFBundleVersion`), `std::ostream::_M_insert<unsigned long>` /
`Im`/`Ij`/`Il`/`Ii`, the COW `std::string::_leak_hard()` fix, and basic `_sqrtf`,
GL, ObjC, and UIKit behavior. U-22/U-23 are resolved: real copy-on-write
`std::string::reserve` and guest `stringstream`/VTT/locale ABI shims fixed the
shared-empty-string corruption and the null-page fault at `0x14ae78`; NaN
propagation is fixed in the interpreter. U-24 was stale pickled instruction-cache
entries in old local snapshots, fixed in the ignored `local_run/tmp/snap.py`
helper (no tracked decoder change). Guest `stringstream` primary/secondary vptr
and ios-state-byte initialization, `istream`/`getline` state updates,
`basic_ios::clear` state resets, and float/double `std::istream::_M_extract`
shims (`runtime/cxx.py`; 17 focused tests in `tests/loader/test_cxx_shims.py`)
make guest extraction loops terminate. A clean replay returns from `main` at
step 5,559,665 and enters the pump. Resumed pump replays returned
`drawViewEventPump:` callbacks 4–15 (callback 11 read `city_high.g4`), hit
`__ZNSi10_M_extractIfEERSiRT_` at `0xcd250`, and after that shim reached **GL 18
draws / 18 presents / 183 programs / 282 shaders** with real asset streaming;
they later hit guest heap exhaustion in `push_back` at pc `0xcc548` (U-25,
resolved by guest allocator reuse/growth, COW string rep disposal, and in-place
`push_back`) and a leaked-string map-key fault (U-26, resolved by cloning
leaked reps on copy). A later pump replay reached **GL 28 draws / 27 presents /
183 programs / 282 shaders** and ended at its 500M-step callback budget in
`0xbf5b45` at pc `0x142156` with no fault or unimplemented import (log
`local_run/tmp/pump_u26fix.txt`). A fresh-process `GuestExecutor` runs all 898 `__mod_init_func`
initializers in section order to return (1,417,771 total steps, 3.2 s, no fault —
M2 evidence observed on the reference runtime). A clean-process boot from entry
runs all 898 initializers, returns from `main` (`r0=0`) after 45,807,448 total
steps, and the run loop delivers callbacks 0–6 (`drawViewEventPump:` callback 6
returns after 571.5 s with GL `0/0/40/62`); callback 7 hit `_CFUUIDCreate`
(`0x7cd6cc`), now shimmed deterministically along with `_CFUUIDCreateString` in
`runtime/foundation.py`. The C runtime loader adds dyld bind/rebase and
initializer enumeration helpers (`qs_find_stub_address`, `qs_find_export_value`,
`qs_apply_bindings`, `qs_apply_rebases`, `qs_initializer_entries` in
`runtime/c/qs_loader.[ch]`). The C runtime now also has `qs_sjlj` (SJLJ manager),
`qs_heap` (guest heap), `qs_objc` (ObjC metadata registry: real-binary probe matches
Phase 1 counts — 208 non-host classes, 8 categories, 58 protocols, 3,351 selrefs,
316 classrefs, 3,532 instance + 604 class methods), and `qs_exec` (VA dispatch,
import bridge, core Darwin imports `_memset`/`_memcpy`/`_memmove`/`_getpid`/`_syscall`/
`_sysctl`/`___stack_chk_fail`, missing-import tracking, and `qs_run_initializers`,
which ran all 898 real `__mod_init_func` entries via counted dispatch). Explicit
`QsCpu.fpscr` read/write is implemented across interpreter, emitted C and C runtime;
static FPSCR evidence shows 8,175 Thumb `vmrs` and 0 `vmsr` (ARM clusters 0/0), so
control bits stay reset on this binary. Full Python suite: **421 tests, 0 failures**;
CTest **3/3** (`qs_runtime_tests`, `qs_loader_tests`, `qs_exec_tests`); clean-room
scan: 333 files / 0 violations. ARM parallel/SEL and NEON
halving/saturating/min-max/qdmulh/qneg/qabs decoder/runtime coverage was added
with explicit `QsCpu.ge`/`q` state. The C runtime import bridge is still partial
(most C++/ObjC/Foundation/UIKit imports remain Python-only). These rows are **partial** and
are not yet mapped to per-symbol registry entries; Phase 5 must still give every
reached import a status/test/owner row. See `AGENTS.md` §11 and §14.


## Update 2026-12-20 — Phase 4 C runtime ObjC bridge

Added `runtime/c/qs_objc_bridge.[ch]` (registered in CMake and Builder job
sources): `qs_objc_bridge_msg_send` resolves `objc_msgSend`,
`objc_msgSendSuper2` and `objc_msgSend_stret` against the parsed C ObjC
registry, returns `QS_REDIRECT` with the guest IMP in `cpu->r[15]` for guest
methods, and implements host fallbacks for alloc/new/class/introspection/
identity selectors; `qs_objc_bridge_register` registers 28 ObjC runtime import
shims. Synthetic coverage: `tests/c/test_exec.c::test_objc_bridge`. Real-binary
probe (ignored) confirmed `_objc_getClass("AppDelegate")` -> `0xeca924`,
`Present:` -> `0xbf5c5c`, `GameDelegate drawView:` -> `0xa88c`; the C
initializer runner executed all 898 initializers (`ran=898 hits=898`). The
broader C++/libstdc++/Foundation/UIKit import surface remains the Python
reference runtime's scope and is carried into Phase 5 per-symbol registry work
(see `AGENTS.md` §14 U-27).

Phase 4 closed on 2026-12-20: final verification 421 Python tests OK, CTest 3/3,
`scripts/run_ci.py` exit 0, clean-room 333 files / 0 violations; the reference
pump replay reached GL 29 draws / 27 presents / 183 programs / 282 shaders
(300M+ steps, no fault at last observation; background replay still running at
handoff). Phase 5 starts with porting the reached C++/libstdc++/Foundation/UIKit
import shims into the C runtime and giving each reached import a per-symbol row.
