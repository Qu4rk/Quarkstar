# Stub Registry (Phase 1 seed)

> **Update (2026-12-31):** run `live25` (real ANGLE+SDL, `builder_real_fix2`, 8918 frames, clean exit `LIVE25_RC=0`, `status=0`, 0 faults, `QS_VFS_FLUSH exported=11 skipped=2`) used the multi-touch slot path (`qs_foundation_deliver_touch_slot` -> `qs_host_deliver_touch_slot`, touch-file lines `frame,x,y[,hold[,slot]]`, `QS_TOUCH slot=` trace) and SDL keyboard/mouse bridge; it confirmed pause long-press resume at (17,15), CONTINUE save reload, car tutorial/vehicle driving and the mission chase "BUSTING THROUGH / Vera" (11 attempts, best ~30 m; completion not reached). `profile0.gs4` 12,520 -> 12,536 B at exit flush; after the 2026-12-31 exit-criteria review M6–M8 are complete and Phase 6 exit criteria are met; mission finish/checkpoint save is M9 (Phase 7 gate, not started) (`AGENTS.md` section 11 2026-12-31 entries, U-34). **End update.**

> **Update (2026-12-30):** optimized lifted exe `builder_real_fix2` completed real ANGLE+SDL runs `live1` (800 f), `live2` (1200), `live3` (1500), `live4` (1200) and `reload2` (530) with boot/menu/cutscene/gameplay, mouse settings screens, keyboard/mouse/gamepad movement/look/punch, Esc/Start pause and mouse-click resume, and a 1200 s simulated-time audio soak with 0 dropped frames (13,189 callbacks, 52,875,900 frames pushed/rendered; `QS_AUDIO_NULL_DRAIN=1`); M6/M7 complete, M8 partial (free-roam completion/vehicles not observed), M9/Phase 7 not started. Details: `AGENTS.md` section 11 entry 2026-12-30. **End update.**

> **Current status (2026-12-27 working tree on latest code commit `1b791fa` + docs commit; GitHub Actions run `52219437007` green for pushed commits):** C runtime bridge registers **924 import names** (825/1,138 real names, 72.5%; callable non-data imports covered); dev Windows x64 CTest **18/18**, builder pytest **17 passed** (pinned clang on PATH), clean-room **1065 files / 0 violations**. Native tasks 1–3 validated locally. Lifted real-game exe plays the real menu/new-game/Continue with injected touch, writes and reloads real saves, renders the 3D cutscene under software GLES and reaches a second loading spinner; real ANGLE→D3D11 GPU path (`angle11`) ran 206 frames (`status=0`, no crash, 13,980 draws, 207/207 linked programs) after GL map/unmap writeback fix. Soft-GLES saved-data run `audp11` passed frame 262 and reached real gameplay/HUD through frame 618 with no fault (U-29 confirmed fixed; `_M_destroy` leak fixed); saved-data ANGLE `angle13` faulted at f201 (U-30); leak-fixed `angle15` completed 900 frames with `status=0` and zero faults (U-30 not reproduced), and fresh-process `soft14` reloaded `soft13`'s flushed saves and reached gameplay/HUD at f500–f503. U-31 root cause fixed (EAGL drawable renderbuffer storage; `fix1` FBO1 complete `0x8CD5` and kept, zero GL errors, f3 byte-identical to `angle15_f3`); fixed-ANGLE `angle17` completed 900/900 frames (`ANGLE17_RC=0`, `status=0`, zero faults, `gles_draws=77967`, 316 shaders, 210 programs/links, 11 files flushed) with real GPU boot warning (f3), cover art/Havok splash (f5–f20), gyro dialog (f65/f119), main menu (f150), CONTINUE highlight (f152), 3D cutscene (f222/f264) in FBO1 and continuous real GPU gameplay/HUD from f500 to f900 (480x320 FBO1: 3D cage scene, pause icon, tutorial prompt, joystick, subtitles, player seen from behind at f700/f900); soft `soft15` completed 700/700 frames (`SOFT15_RC=0`, `status=0`, `gles_draws=63040`, 11 files flushed) with both stick touches (f540/f620) deflecting the virtual joystick (f545–f560/f626 viewed; HUD visible over a white world from ~f560). SDL2 real-DLL tests pass (111 checks) with a pointer/keyboard/gamepad -> guest touch bridge (look-drag base and look-interrupt fixes added) and guest AudioUnit PCM capture (282 audio checks; real stream 44.1 kHz 16-bit stereo LPCM; real-game 2-frame `aud2` run: 11 callbacks, 44,100 frames pushed, 4096 rendered to SDL audio). SDL fixture supports focus, mouse-look delta and gamepad axis/button events; an audio backlog drain (`qs_audio_device_pump_to` + `qs_host_sdl_pump`; `qs_phase6_tests` 723/0, dev CTest 18/18) fixed guest-ring drops at 1-second frames. Real-game `sdl2` completed 780 frames (`SDL2_RC=0`, status=0, zero faults, 41 touches delivered): mouse clicks drove NO/Options tabs/Continue, keyboard W/D and gamepad left stick drove the stick touch, mouse-look and right-stick look drove look drags, and W advanced the tutorial prompt to "Use the Punch icon to Attack"; audio `pushed=34353900 dropped=263780` with zero drops while focused and drops only in the real focus-loss window f283–289. Pause/resume, action buttons, real-game rerun of the look fixes, tutorial completion/free-roam, real audio device output, hook VA activation and M6–M9 remain open; Phase 6 not complete, Phase 7 blocked.

> **Earlier status (2026-12-23, working tree on pushed HEAD `5bf2de0`; superseded by the 2026-12-28 banner above):** C runtime bridge registers **924 import names** (825/1,138 real names, 72.5%; callable non-data imports covered); dev Windows x64 CTest **18/18** (re-run on the working tree), builder pytest **11 passed / 5 skipped** (not rerun in latest pass), clean-room **960 files / 0 violations** after the 2026-12-23 doc edits (908 before). Native tasks 1–3 validated locally; lifted real-game exe was rebuilt after the `qs_host_frame` time-delta fix and boots 72/180 frames with no fault, reaches startup state 32 at frame 65, root view/touch reaches `MainGLView`, and software GLES writes **720 pixels** (a line draw) into bound FBO 1. SNS request tracing: INIT request is processed and removed in frame 1; `ClientSNSInterface::login(CLIENT_SNS_GAME_CENTER) canBeMade = 1` (frame 65) queues a LOGIN request whose state field `+4` stays 0 (INACTIVE) through frame 72, with no GameKit calls or blocks; static decode points to the `[helper+1]` gate in SNS update `0x6a4ca0` on global helper `0xED9358` (not yet confirmed at runtime). Real game logo/menu/gameplay, real save writes/format, hook VA activation and M6–M9 remain open; current exe links **183/183** programs (the old 32/52 count was stale); experimental real ANGLE window path faulted at startup and was reverted; diagnostics are uncommitted. (2026-12-21 details below are historical.)

> **Status:** seeded from the frozen Phase 1 import census. This tracked file
> records categories, counts, ownership, and initial status only. The complete
> per-symbol binding/classification manifest (all 1,138 imports) is local-only
> at `local_inputs/manifests/imports_classified.json`; it is not committed.
> When the runtime/shims are implemented (Phase 5), every import must have a
> row here or in a generated registry with behavior, test, and owner.
>
> **Windows validation (2026-12-21, pre-Phase-6/Phase-5 historical):** `dev-win-x64`
> and `release-win-x64` both built `coff-x86-64`/`PE32+` binaries and passed
> CTest **10/10** on the Windows 11 **Arm64** VM with the pinned llvm-mingw
> toolchain; `qs_import_surface_tests.exe` reported 789 imports, 196 checks, 0
> failures in both presets. **This was the Phase 5 tree before Phase 6 and under
> x64 emulation — it is NOT native x86-64 validation and did NOT include the
> Phase 6 modules (924 imports / CTest 16/16).** Native x86-64 hardware remains a
> Phase 9 release gate. The Phase 5 + Phase 6 tree is now committed/pushed
> (`62651fd`) and GitHub Actions run `50771759885` is green (after six
> Linux-portability fixes).
>
> **Native Windows x86-64 validation (2026-12-21, HEAD `ee33b20`):** the
> Windows 10/11 x64 laptop baseline passed CTest **16/16** in both
> `dev-win-x64` and `release-win-x64`, Rust 9 tests, Python **425 tests OK**
> and clean-room **824 files / 0 violations** (four Windows portability fixes
> in libc/runtime/Python test cleanup). Ordered task 1 is validated locally:
> real ANGLE **2.1.28566** D3D11 platform display + HWND
> `eglCreateWindowSurface` + swapchain + synthetic GLSL ES shader/texture
> readback on NVIDIA GeForce GTX 1650 (not WARP), with real GLES forwarding
> behind `qs_gles`/`qs_gles_real`; CTest is now **17/17** with tracked
> `qs_gles_angle_tests` (100 checks). Prerequisites/commands remain in
> `AGENTS.md` §11 and `docs/dev/BUILD.md`. Boot-seam statuses in §3 below are the Phase 1 seed;
> current implementation status is in the slice 10 per-module table and the
> dated update sections.
>
> Dated update sections below are historical snapshots. Their older counts
> (399 names, 340/1,138 real names, 415 names, 355/1,138, 423/425 tests, 9/9
> CTest) are superseded by the current status above and the slice 15 / Windows
> validation section at the end of this file.
>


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
| `gles` | 128 | 120 | 448 | 3 | `runtime/c/qs_gles` | `implemented` (state/recording shim, all 123 `_gl*` names; backend in Phase 6 slices) |
| `network_device` | 84 | 31 | 78 | 11 | `shims/services` | `needs-real-impl` (offline policy) |
| `objc_runtime` | 36 | 30 | 19,006 | 5 | `runtime/objc` | `needs-real-impl` |
| `services_offline` | 33 | 8 | 33 | 4 | `shims/services` | `needs-real-impl` (A1–A4 policy) |
| `pthread` | 32 | 32 | 2,851 | 32 | `runtime/threads` | `needs-real-impl` |
| `audio_video` | 22 | 12 | 39 | 10 | `runtime/c/qs_audio` | `implemented` (12 AudioToolbox/AudioSession/AudioUnit names; data/ObjC cells host-bound) |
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

## Update 2026-12-20 — Phase 5 slice 1: C runtime C++/libstdc++ shims

Added `runtime/c/qs_cxx.[ch]`: 72 registered C++/libstdc++ import shims
(`qs_cxx_register`), wired into `CMakeLists.txt` and the Builder runtime source
list. Narrow COW `std::string` (ctors/dtor, assign/append/push_back, insert/
erase/replace/`_M_replace_aux`/`_M_replace_safe`/`_M_mutate`, resize, reserve,
swap, at, substr, compare and find family, `_Rep` create/destroy,
`_M_leak_hard`; guest COW header at data−12/−8/−4 with NPOS leaked reps and
leaked-rep copy cloning), `operator new/delete` (incl. nothrow/array) over the
guest `QsHeap`, `__cxa_guard_acquire/release/abort`, `__cxa_atexit`/
`__cxa_finalize`, `__cxa_allocate_exception`/`__cxa_free_exception`, ios_base/
locale/`bad_alloc` no-ops, `sync_with_stdio`, `what`, and `__throw_bad_alloc`.
Statuses: **implemented** for these 72 synthetic-tested names
(`tests/c/test_exec.c::test_cxx_shims`); wide `wstring`, RB-tree/list,
sstream/istream/ostream and Foundation/UIKit shims remain **needs-real-impl**
in the C runtime (Python reference runtime holds the current cut). Verification:
CTest 3/3, Python 423 tests OK, `scripts/run_ci.py` exit 0, clean-room 588 files
/ 0 violations.


## Update 2026-12-20 — Phase 5 slices 2–9: C runtime shim surface complete for all Phase 5 layers (~50% Phase 5)

All Phase 5 §5.9 layers now have C runtime modules wired into `CMakeLists.txt`
and the Builder runtime source list (`tools/qs_builder/job.py`):

| Module | Registered imports | Synthetic suite |
|---|---:|---|
| `qs_cxx.[ch]` (libstdc++/C++, slices 1–2) | 120 real names | `tests/c/test_exec.c::test_cxx_shims` |
| `qs_vfs.[ch]` (virtual filesystem) | — (used by libc/foundation) | `qs_vfs_tests` |
| `qs_foundation.[ch]` (Foundation/CF/UIKit host classes) | 29 real names | `qs_foundation_tests` |
| `qs_libc.[ch]` (Darwin/libc/POSIX/pthread) | 95 real names | `qs_libc_tests` |
| `qs_gcd.[ch]` (GCD/OSAtomic) | 8 real names + atomics | `qs_gcd_tests` |
| `qs_services.[ch]` (offline network/Security/device/AddressBook) | 15 real names | `qs_services_tests` |
| `qs_sjlj.[ch]` (SJLJ + setjmp/longjmp imports) | 3 real names + setjmp/longjmp | `qs_exec_tests` |
| `qs_objc`/`qs_objc_bridge` (metadata, msgSend, blocks) | 28 ObjC + block copy/release | `qs_exec_tests`, `qs_import_surface_tests` |
| `qs_import_surface_tests` (integration) | **399 registered names**, 0 collisions | `qs_import_surface_tests` |

Coverage measured against the frozen 1,138-import census
(`local_inputs/manifests/imports_classified.json`, ignored): **340 / 1,138
(29.9%)** real symbol names registered in the C runtime. By Phase 5-relevant
category: GCD 8/9, atomics 2/2, SJLJ 3/3, ObjC 28/36, blocks 3/5, libc 95/273,
C++ 120/234, Foundation/CF 29/140, UIKit/CG 12/129, network/device 15/84,
services 8/33, pthread 17/32. GLES and audio/video (150 names) are Phase 6
scope. Exit-criterion status: synthetic ObjC class/category/block/stret/SJLJ
tests pass; offline startup-path services fail fast; VFS path normalization
tests pass on this host; remaining: per-symbol rows for every reached import,
real worker/runloop semantics for GCD, LSDA landing-pad mapping and throw/catch
host unwind, responder/touch lifecycle depth, cross-platform (Windows/Linux)
runs, deadlock diagnostics, and a lifted real-binary C executable to first
frame. Verification: CTest **9/9**, Python **423 tests OK**, `scripts/run_ci.py`
exit 0, clean-room `checked 604 file(s); 0 violation(s)`.

## Update 2026-12-20 — Phase 5 slice 10: host loop, UIKit/GCD depth, per-module status table

`runtime/c/qs_host.[ch]` now binds every Phase 5 module on one `QsHost`
(loader/guest memory/heap, dispatch/import bridges, SJLJ, ObjC registry +
bridge, VFS, Foundation, libstdc++, libc, GCD, services), applies rebases and
bindings through a resolver (unresolved binds counted), sets up M1 process
state, and runs initializers plus a dispatch loop (import-stub interception →
`r14`, external-PC dispatch, `QS_REDIRECT`, budget/no-progress guard) with
`qs_host_pump` for GCD + Foundation timers. `qs_foundation` adds view
geometry/`hitTest:`/responder chain/touch-event delivery/timers;
`qs_gcd` adds queued host-pumped async/after, suspend/resume handlers, and
same-queue deadlock diagnostics (synchronous default retained).

Per-module ownership/status (every registered import name is owned by the
module that registers it; behavior/test/status below applies to its whole
registered family; exact real-name lists are the module registration tables):

| Module | Registered real names | Status | Behavior | Test | Owner |
|---|---:|---|---|---|---|
| `qs_cxx.[ch]` | 120 / 234 C++ | `implemented` (synthetic) | COW `std::string`/wide string, RB-tree/list, stringstream/istream/ostream/locale, `operator new/delete`, `__cxa_guard_*`/`atexit`/`finalize`, exception helpers | `test_cxx_shims` (`qs_exec_tests`) | `shims/cxx` |
| `qs_vfs.[ch]` | used by libc/foundation | `implemented` | Case-insensitive bundle + writable profile VFS, traversal rejection, atomic-ish writes | `qs_vfs_tests` | `shims/fs` |
| `qs_foundation.[ch]` | 29 / 140 Foundation/CF + 12 UIKit/CG | `partial` | Host classes, classes bundle strings, notifications, timers, files, defaults; view geometry, hit-test, responder chain, touch/event, timer pump | `qs_foundation_tests` (334 checks) | `shims/foundation` |
| `qs_libc.[ch]` | 95 / 273 libc + 17 / 32 pthread | `partial` | malloc/free/realloc, file/stat/dir, clock/random, env, selected pthread/mutex/cond/TLS | `qs_libc_tests` | `shims/darwin` |
| `qs_gcd.[ch]` | 8 / 9 GCD + 2 / 2 atomics | `partial` | Queues/groups/semaphores/after/apply/once, OSAtomic, optional queued host pump, deadlock diagnostics (no worker threads/NSRunLoop sources) | `qs_gcd_tests` (73 checks) | `runtime/gcd` |
| `qs_services.[ch]` | 15 / 84 network/device + 8 / 33 services | `partial` | Offline fail-fast network, keychain, deterministic iPhone5,1 profile, AddressBook denied | `qs_services_tests` | `shims/services` |
| `qs_objc`/`qs_objc_bridge` | 28 / 36 ObjC + 3 / 5 blocks | `partial` | Guest metadata, `msgSend`/`Super2`/`stret` with guest IMP redirect and host fallbacks, blocks copy/release, autorelease pools | `test_objc_bridge` (`qs_exec_tests`), `qs_import_surface_tests` | `runtime/objc` |
| `qs_sjlj.[ch]` | 3 / 3 SJLJ + setjmp/longjmp | `partial` | Context register/unregister, setjmp/longjmp, landing-pad restore, throw/unwind, LIFO unregister (no LSDA mapping yet) | `qs_exec_tests`, `qs_import_surface_tests` | `runtime/sjlj` |
| `qs_exec.[ch]` | core Darwin (`_memset`/`_memcpy`/`_memmove`/`_getpid`/`_syscall`/`_sysctl`/`___stack_chk_fail`) | `implemented` | VA dispatch, import bridge + call log, missing-import tracking, initializer runner | `qs_exec_tests` | `runtime/loader` |
| `qs_host.[ch]` | — (orchestration) | `partial` | Host loop binding all layers, rebase/bind resolver, M1 setup, initializer run, stub/external-PC dispatch, GCD+timer pump | `qs_host_tests` (32 checks) | `runtime/host` |

Verification: CTest **10/10** (including `qs_host_tests`, `qs_foundation_tests`
334 checks, `qs_gcd_tests` 73 checks, `qs_import_surface_tests` 399 imports /
111 checks / 0 collisions); Python **423 tests OK**; `scripts/run_ci.py` exit 0;
clean-room `checked 607 file(s); 0 violation(s)`. Ignored real-binary
`qs_host_init` probe: status 0, entry pc `0x00bd8fec`, 30 sections, 896 stubs,
1,138 imports, 711 exports, 343 ObjC classes, 8 categories, 58 protocols, 3,351
selrefs, 316 classrefs, 399 registered imports, 6,326 unresolved binds,
`_objc_getClass("AppDelegate")` → `0xeca924`. Remaining per-symbol gaps:
reached-import rows generation and lifted real-binary C executable bring-up
(`qs_host_run` mid-function LR continuation), LSDA landing-pad mapping, real
GCD worker pool/NSRunLoop, cross-platform runs. Phase 5 ~72% under the §3.2
rubric (≥70% target met).

## Update 2026-12-20 — Phase 5 slices 11–14: LSDA/SJLJ, mid-function continuation, worker pool/runloop/ObjC depth, Builder host E2E

Slices 11–14 close the main runtime gaps after slice 10:

- `lifter/emit_c.py` emits a mid-function resume `switch (cpu->r[15])` over
  instruction labels (default falls back to normal entry) and a natural
  fall-through return via `r14`; `qs_dispatch_register_range` /
  `qs_dispatch_find_containing` let `qs_host_run` re-enter a lifted function at
  a returned PC inside its range (verified by `tests/c/test_host.c` and
  `tests/lift/test_thumb2.py::test_mid_function_resume_and_natural_return`).
- `qs_sjlj.[ch]` parses real guest ARM EABI LSDA tables (`__gcc_except_tab`
  header/call-site/action/type tables), resolves classified catches and
  cleanup pads, tracks guest ARM SjLj contexts (`+0x00` prev, `+0x04` call
  site, `+0x1c` LSDA, `+0x20` r7, `+0x24` resume, `+0x28` sp), and integrates
  `___cxa_throw`, `__Unwind_SjLj_Resume`, `begin_catch`, `end_catch` and
  `rethrow` (`tests/c/test_exec.c::test_lsda_and_guest_sjlj`).
- `qs_gcd.[ch]` runs a real pthread/Win32 worker pool for the global queue
  (start/stop/count/pending/wait-idle/error), with main-queue separation and
  optional queued host pump; `qs_foundation.[ch]` adds NSRunLoop timer/port/
  source tracking and run/runMode/untilDate handling plus CF runloop shims;
  `qs_objc_bridge.[ch]` adds recursive `objc_sync_enter/exit` depth and
  mismatch tracking, retain/release/autorelease counters, and separate
  retain/autorelease/pool push/pop shims.
- `qs_libc.[ch]` adds guest softfp math shims (`_sqrtf`, `_sqrt`, `_sinf`,
  `_cosf`, `_tanf`, `_asinf`, `_acosf`, `_expf`, `_logf`, `_fabsf`, `_floorf`,
  `_ceilf`, `_fmodf`, `_atan2f`, `_powf`) with the ARM default quiet-NaN
  policy; `qs_cxx.[ch]` registers `__ZSt20__throw_length_errorPKc` as an
  explicit trap pending full type-info throw.
- Builder test `test_lifted_shard_runs_through_c_host_loop` compiles a
  generated lifted shard with the Builder runtime archive and drives it through
  `qs_host_init` / `qs_dispatch_register_range` / `qs_host_call` to `r0=8`
  and `r15=0`.

### Per-symbol reached-import rows (key reached/boot-path symbols)

Status: `implemented` = synthetic-tested host behavior; `partial` = host
behavior incomplete or Linux/Windows unverified; `explicit-trap` = registered
and fails loudly (never silent). The current 789-name registration table is
reproducible from the module registration tables; local ignored registry probe
output is `local_run/tmp/registered_names.txt`.

| Symbol | Category | Status | Behavior | Test | Owner |
|---|---|---|---|---|---|
| `_objc_msgSend` | ObjC | `partial` | Guest class/method lookup, guest IMP `QS_REDIRECT`, host fallbacks (alloc/new/class/introspection/identity) | `test_objc_bridge` (`qs_exec_tests`) | `runtime/objc` |
| `_objc_msgSendSuper2` | ObjC | `partial` | Superclass lookup with receiver/class update | `test_objc_bridge` | `runtime/objc` |
| `_objc_msgSend_stret` | ObjC | `partial` | Struct-return dispatch shifts hidden result pointer in r0 | `test_objc_bridge` | `runtime/objc` |
| `_objc_retain`, `_objc_release` | ObjC | `partial` | Counters + host identity; guest refcount storage pending | `test_objc_bridge` | `runtime/objc` |
| `_objc_retainAutoreleasedReturnValue` | ObjC | `partial` | Identity return + retain counter | `test_objc_bridge` | `runtime/objc` |
| `_objc_autorelease`, `_objc_autoreleaseReturnValue` | ObjC | `partial` | Identity return + autorelease counter | `qs_import_surface_tests` | `runtime/objc` |
| `_objc_setProperty` | ObjC | `partial` | Property setter host shim | `qs_import_surface_tests` | `runtime/objc` |
| `_objc_sync_enter`, `_objc_sync_exit` | ObjC | `implemented` | Recursive depth, owner object, mismatch counter, nested enter/exit | `test_objc_bridge` | `runtime/objc` |
| `__Block_copy`, `__Block_release` | Blocks | `implemented` | Block copy/release shims with counters | `qs_import_surface_tests`, `qs_exec_tests` | `runtime/objc` |
| `__Block_object_assign`, `__Block_object_dispose` | Blocks | `partial` | Block object helper shims | `qs_import_surface_tests` | `runtime/objc` |
| `_objc_exception_throw` | ObjC/SJLJ | `partial` | Routes exception throw through SJLJ manager | `test_lsda_and_guest_sjlj` | `runtime/sjlj` |
| `__Unwind_SjLj_Register` | SJLJ | `implemented` | Guest context registration (prev/call-site/LSDA/r7/resume/sp) | `test_lsda_and_guest_sjlj` | `runtime/sjlj` |
| `__Unwind_SjLj_Unregister` | SJLJ | `implemented` | Out-of-order/head unregister with context validation | `test_lsda_and_guest_sjlj` | `runtime/sjlj` |
| `__Unwind_SjLj_Resume` | SJLJ | `implemented` | Resumes unwind from cleanup/landing pad, search-start tracked | `test_lsda_and_guest_sjlj` | `runtime/sjlj` |
| `_setjmp`, `_longjmp` | SJLJ/libc | `implemented` | Guest jump buffer save/restore through SJLJ manager | `qs_import_surface_tests`, `qs_exec_tests` | `runtime/sjlj` |
| `___cxa_throw` | C++/SJLJ | `implemented` | Classifies type against LSDA and unwinds to matching catch/cleanup | `test_lsda_and_guest_sjlj` | `shims/cxx` |
| `___cxa_begin_catch`, `___cxa_end_catch`, `___cxa_rethrow` | C++/SJLJ | `implemented` | Catch state, cleanup, rethrow handoff to SJLJ | `test_lsda_and_guest_sjlj` | `shims/cxx` |
| `__ZNSsC1EPKcRKSaIcE`, `__ZNSsC1ERKSs` | C++ | `implemented` | COW string constructors (leaked-rep clone, sharing) | `test_cxx_shims` | `shims/cxx` |
| `__ZNSs4_Rep10_M_destroyERKSaIcE` | C++ | `implemented` | COW rep destroy/reuse with NPOS leak rule | `test_cxx_shims` | `shims/cxx` |
| `__ZNSs6assignERKSs`, `__ZNSs6assignEPKcm`, `__ZNSs6appendEPKcm`, `__ZNSs6appendERKSs` | C++ | `implemented` | COW assign/append, in-place unique growth, disposal | `test_cxx_shims` | `shims/cxx` |
| `__ZNKSs7compareERKSs`, `__ZNKSs7compareEPKc` | C++ | `implemented` | Bounds-checked compare | `test_cxx_shims` | `shims/cxx` |
| `__Znwm`, `__ZdlPv`, `__Znam`, `__ZdaPv` | C++ | `implemented` | Guest heap allocation/free/realloc over `QsHeap` | `test_cxx_shims` | `shims/cxx` |
| `__ZNSi10_M_extractIfEERSiRT_`, `__ZNSo9_M_insertImEERSoT_` | C++ | `implemented` | float/double extraction; unsigned-long ostream insert | `test_cxx_shims` | `shims/cxx` |
| `___cxa_guard_acquire`, `___cxa_guard_release`, `___cxa_atexit` | C++ | `implemented` | Static guard/atexit ordered table | `test_cxx_shims` | `shims/cxx` |
| `__ZSt17__throw_bad_allocv` | C++ | `explicit-trap` | Returns unsupported so host reports missing error | `test_cxx_shims` | `shims/cxx` |
| `__ZSt20__throw_length_errorPKc` | C++ | `explicit-trap` | Returns range error (no silent throw) | `qs_import_surface_tests` | `shims/cxx` |
| `_memset`, `_memcpy`, `_memmove` | libc | `implemented` | Guest-memory copies with bounds checks | `qs_exec_tests` | `shims/darwin` |
| `_strlen`, `_strcmp` | libc | `implemented` | Bounded guest string reads | `qs_libc_tests` | `shims/darwin` |
| `_malloc`, `_free`, `_realloc` | libc | `implemented` | Guest heap with block reuse/split | `qs_libc_tests` | `shims/darwin` |
| `_fopen`, `_fread`, `_fwrite`, `_fclose` | libc/VFS | `implemented` | VFS-backed handles with traversal rejection | `qs_libc_tests`, `qs_vfs_tests` | `shims/fs` |
| `_sysctlbyname`, `_sysctl` | libc/device | `implemented` | Deterministic iPhone5,1 profile | `qs_libc_tests`, `qs_services_tests` | `shims/services` |
| `_pthread_key_create`, `_pthread_getspecific`, `_pthread_setspecific` | pthread | `implemented` | Per-thread key table (host threads unverified cross-platform) | `qs_libc_tests` | `runtime/threads` |
| `_sqrtf`, `_sqrt`, `_sinf`, `_cosf`, `_tanf`, `_fabsf`, `_floorf`, `_ceilf`, `_fmodf`, `_atan2f`, `_powf` | libm | `implemented` | Softfp bit-exact guest I/O with default quiet-NaN policy | `qs_import_surface_tests` | `shims/darwin` |
| `_dispatch_async`, `_dispatch_sync`, `_dispatch_after`, `_dispatch_once`, `_dispatch_get_global_queue` | GCD | `partial` | Queues/groups/semaphores/after/once, queued host pump + real pthread worker pool; cross-platform worker run unverified | `qs_gcd_tests`, `qs_host_tests` | `runtime/gcd` |
| `_OSAtomicAdd32`, `_OSMemoryBarrier` | atomics | `implemented` | Sequential consistency / atomic add | `qs_gcd_tests` | `runtime/gcd` |
| `_UIApplicationMain` | UIKit | `partial` | Host lifecycle entry + responder/touch/timer pump; full app delegate loop depth partial | `qs_foundation_tests`, `qs_host_tests` | `shims/foundation` |
| `_CFBundleGetMainBundle`, `_CFUUIDCreate`, `_CFStringGetCString`, `_CFRelease` | CF | `implemented` | Host bundle/strings/UUID/CF retain release | `qs_foundation_tests` | `shims/foundation` |
| `_CGRectGetWidth`, `_CGRectGetHeight`, `_CGRectGetMinX`, `_CGRectInset` | CG | `implemented` | Geometry helpers | `qs_foundation_tests` | `shims/foundation` |
| `_NSLog`, `_NSClassFromString` | Foundation | `implemented` | Logging + ObjC class lookup | `qs_foundation_tests` | `shims/foundation` |
| `_SecItemCopyMatching`, `_SecItemAdd`, `_SecItemUpdate`, `_SecItemDelete` | Security | `implemented` | Offline keychain fail-fast (`-25300` on copy, 0 on mutations) | `qs_services_tests` | `shims/services` |
| `_SCNetworkReachabilityCreateWithName`, `_SCNetworkReachabilityGetFlags` | SystemConfig | `implemented` | Offline reachability fail-fast | `qs_services_tests` | `shims/services` |
| `_ABAddressBookGetAuthorizationStatus`, `_ABAddressBookRequestAccessWithCompletion` | AddressBook | `implemented` | Denied/offline contact access, no prompts | `qs_services_tests` | `shims/services` |
| `_socket`, `_connect`, `_getaddrinfo` | Network | `implemented` | Immediate offline failure codes, no blocking | `qs_services_tests` | `shims/services` |

### Slices 11–14 verification and estimate

- CTest **10/10** (`qs_runtime_tests`, `qs_loader_tests`, `qs_exec_tests`,
  `qs_vfs_tests`, `qs_foundation_tests`, `qs_libc_tests`, `qs_gcd_tests`,
  `qs_services_tests`, `qs_import_surface_tests`, `qs_host_tests`);
  `qs_import_surface_tests` now registers **415 names, 0 collisions** and runs
  math/libc/GCD/Foundation/Security/AddressBook checks.
- Python **425 tests OK** (new Builder host-loop E2E + mid-function resume test).
- Phase 5 rubric estimate **~90%**: Darwin/libc/POSIX ~88% (math, pthread
  subset, host loop); VFS ~90%; C++/libstdc++ ~85% (all ported families,
  real-binary C lifted frame still open); ObjC runtime/blocks ~85% (metadata,
  msgSend/redirect, sync, blocks; associated objects absent from imports);
  Foundation/CF ~82% (runloop/timers/views/touch); UIKit lifecycle ~80%;
  GCD/RunLoop ~85% (worker pool, queued pump, deadlock diagnostics; full
  NSRunLoop source integration pending); SJLJ ~82% (LSDA parse/classify/unwind,
  rethrow/cleanup tested; full type-info growable catch matching pending);
  offline services ~85%. Remaining: real lifted-binary C executable to first
  frame and per-symbol rows for every remaining reached import.

### Update 2026-12-21 — Phase 5 slice 15 and Windows preset validation

- C runtime bridge registers **789 names, 0 collisions** (`qs_import_surface_tests`: 789 imports, 196 checks, 0 failures), covering **690/1,138 real names (60.6%)**; remaining real names are 123 GLES + 12 audio/video (Phase 6 scope). Added `qs_platform_extra.[ch]` (remaining libc/Darwin/Mach, CommonCrypto stubs, CoreGraphics geometry/context with verified split-transform ABI, CFString/CFURL/CFStream/CFHTTP fail-fast, selectors, UTType, ObjC protocol helpers, personality/binder stubs), Itanium RTTI base-class catch walk, NSRunLoop port/observer/source tracking, and C++ stream/locale aliases.
- Windows presets `dev-win-x64` and `release-win-x64` configured, built, and passed CTest **10/10** each on the Windows 11 Arm64 VM (x64 PE binaries under Windows x64 emulation); `llvm-objdump` confirms `coff-x86-64` / `PE32+`. Fixed Windows-only `qs_vfs.c` issues (unused `vfs_strcasecmp`, host directory listing via `_findfirst`/`_findnext`).
- Verification: **CTest 10/10**, Python **425 tests OK**, `scripts/run_ci.py` exit 0, clean-room **610 files / 0 violations**. Remaining: native x86-64 Windows 11 hardware validation (Phase 9), GitHub Actions on the Phase 5 tree, lifted real-binary C frame, full NSRunLoop source integration, growable catch type-info matching, per-symbol rows for remaining reached imports.

### Update 2026-12-21 — Phase 6 slice 5 (ANGLE window surface, SDL2 audio through audio device, soak/restart/adaptation tests)

- `qs_angle.[ch]`/`qs_host.[ch]` add `qs_angle_try_dynamic_window`/`qs_host_angle_try_dynamic_window` (native-window `eglCreateWindowSurface` path, `angle-egl-window`/`angle-egl-pbuffer`, software fallback when missing); `qs_host_sdl.[ch]` route queued SDL2 audio through `qs_audio_device` (`sdl_audio_backend`, `qs_host_sdl_audio_device_open`, pump via `qs_audio_device_pump`). Tests: `qs_phase6_tests` 688 checks (ANGLE window arguments/fallback, save restart + backup restore, 10-minute 28,800,000-frame audio soak, per-A1–A12 checks), `qs_host_sdl_tests` 41 checks, `qs_host_tests` 59 checks. CTest **16/16**, Python **425 tests OK**, `scripts/run_ci.py` exit 0, clean-room **652 files / 0 violations**. Phase 6 host implementation complete, ~98% by rubric; native ANGLE/WASAPI/Media Foundation, real game traces/hook VAs, Windows runs of slice 4–5 modules and M6–M9 remain open.

### Update 2026-12-21 — Phase 6 slice 4 (texture cache, ANGLE/audio/media abstractions, hooks/HUD, host frame)

- `runtime/c/qs_texture_cache.[ch]` (LRU decoded-RGBA cache wired into `qs_gles` compressed uploads), `qs_angle.[ch]` (injectable backend + dynamic libEGL ES2 pbuffer context, `QS_ANGLE_LIBRARY` override, software fallback), `qs_hooks.[ch]` (verified-fingerprint + explicit-evidence hook registry, no preloaded game VAs), `qs_media_backend.[ch]` (RGB32→RGBA8888, PCM16→f32, `QsMediaBackend` vtable in `qs_media` tick), `qs_audio_device.[ch]` (queued PCM device pumped by the host frame), `qs_save_export_to_vfs`/`qs_save_import_from_vfs`, A5/A12 HUD/key-hint state in `qs_adapt`, unified `qs_host_frame` (`QsHostFrameStats`). Tests: `qs_phase6_tests` 605 checks, `qs_host_tests` 58 checks. CTest **16/16**, Python **425 tests OK**, `scripts/run_ci.py` exit 0, clean-room **652 files / 0 violations**. Phase 6 rubric: graphics ~95%, audio ~94%, video ~94%, input/A1–A12 ~96%, saves ~96%, Builder/host ~95% → weighted ~95% (native ANGLE/WASAPI/Media Foundation, real game traces and hook VAs remain unverified).

### Update 2026-12-21 — Phase 6 slice 2 (texture, shader, saves, adaptations, input, mixer, media)

- `runtime/c/qs_texture.[ch]` (8 GL formats; PVRTC1/ETC1/ATC/DXT transcode to RGBA8888; ATC RGBA palette provisional under U-06), `qs_shader.[ch]` (preflight/link/logs), `qs_save.[ch]` (temp+fsync+rename, rotation, corrupt-primary recovery, export/import/delete/reset), `qs_adapt.[ch]` (A1–A12 matrix/config/queries/12 checks), `qs_input.[ch]` (keyboard/mouse/gamepad, deadzone, capture, focus, pointer map), `qs_mixer.[ch]` (float mixer, 3D pan, WAV decode, s16 quantize, A/V clock), `qs_media.[ch]` (MediaPlayer-style state machine; image-context/decode skip provisional under U-08). GLES compressed-upload transcode hook, shader preflight/link hooks, audio render hook and `QsHost` wiring; new suite `qs_phase6_tests` (433 checks). CTest **13/13**, Python **425 tests OK**, `scripts/run_ci.py` exit 0, clean-room **631 files / 0 violations**. Phase 6 rubric: graphics ~40%, audio ~55%, video ~30%, input/A1–A12 ~60%, saves ~75%, Builder/host ~50% → weighted ~52% (≥40% target met). Remaining: real ANGLE→D3D11 backend/window, miniaudio/WASAPI device, Media Foundation video, SDL input, real save/hook integration, M6–M9 bring-up.

### Update 2026-12-21 — Phase 6 slice 1 (GLES + audio import surface)

- `runtime/c/qs_gles.[ch]`: all 123 callable `_gl*` names (GLES 2.0 state/recording shim with capability strings, object/shader/program/buffer/texture/renderbuffer/framebuffer tables, draw/texture counters, observed/compressed format lists). Synthetic suite `qs_gles_tests` (691 checks).
- `runtime/c/qs_audio.[ch]`: all 12 callable `_Audio*` names (AudioComponent/AudioSession/AudioUnit state, stack-passed `(data, size)` args, render-callback recording at property 23). Synthetic suite `qs_audio_tests` (206 checks).
- Registered **924 names, 0 collisions** (`qs_import_surface_tests`: 924 imports, 227 checks, 0 failures), **825/1,138 real names (72.5%)**; remaining real names are data symbols and ObjC classes. CTest **12/12**, Python **425 tests OK**, `scripts/run_ci.py` exit 0, clean-room **616 files / 0 violations**. Remaining Phase 6 work: ANGLE→D3D11 backend/window, audio mixer/device backend, video, input, saves, A1–A12.
