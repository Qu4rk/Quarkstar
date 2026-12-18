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
| `gles` | 128 | 120 | 448 | 3 | `shims/gfx` | `needs-real-impl` (Phase 2 graphics spike first) |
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
| SJLJ exceptions | 3 | 9 | `__Unwind_SjLj_Register` 3, `__Unwind_SjLj_Unregister` 3, `__Unwind_SjLj_Resume` 3 | `runtime/sjlj` | `needs-real-impl` (Phase 2 SJLJ spike first) |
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
