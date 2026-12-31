# Phase 1 — Reverse Engineering & Boundary Mapping (Findings)

> **Note (2026-12-31, latest):** Run `live25` (real ANGLE+SDL, `builder_real_fix2`, 8918 frames, clean exit `LIVE25_RC=0`, `status=0`, zero faults, 11 VFS files exported) exercised the multi-touch slot runtime, pause long-press resume at (17,15), MAIN MENU (380,291) -> YES (293,188) -> CONTINUE (55,221) save reload, the car tutorial and the mission chase "BUSTING THROUGH / Vera" (11 RESTART attempts via (417,300); warning banner "Follow Vera's escape path!", 15 s countdown, MISSION FAILED and RESTART viewed; best target distance ~30 m; mission completion/cutscene/checkpoint not reached; `QS_VFS_WRITE` count 0 in the log while `profile0.gs4` grew 12,520 -> 12,536 B at exit flush). After the 2026-12-31 exit-criteria review M6–M8 are complete (M8: character, camera, vehicle driving and world streaming observed) and Phase 6 exit criteria are met; mission finish and checkpoint save are M9 (Phase 7 gate, not started); details in `AGENTS.md` section 11 entries 2026-12-31 and U-34.
>
> **Note (2026-12-27 working tree; real-game observations from 2026-12-28 runs):** Current continuation state: Phase 5 runtime scope complete on host; Phase 6 slices 1–5 complete/pushed; native Windows x86-64 tasks 1–3 validated locally. The lifted real-game C executable plays the real main menu, new-game and Continue (saved data reload), writes real saves, renders 3D cutscene frames and reached real gameplay/HUD under software GLES (`audp11`: U-29 fixed, f262 passed, 618 frames status=0/no fault); the real ANGLE→D3D11 GPU path (`angle11`) ran 206 frames with `status=0`, no crash, 13,980 draws and 207/207 linked programs after the GL map/unmap writeback fix, but saved-data `angle13` faulted at f201 (U-30). Leak-fixed ANGLE `angle15` completed 900 frames with `status=0` and zero faults (U-30 not reproduced), and soft-GLES `soft13` flushed fresh saves at f205 while fresh-process `soft14` reloaded them and reached gameplay/HUD at f500–f503. U-31 root cause fixed: the EAGL `renderbufferStorage:fromDrawable:` shim now gives the screen renderbuffer RGBA8 storage, so `glCheckFramebufferStatusOES` returns `0x8CD5`, the guest keeps FBO1, and short ANGLE validation `fix1` produced an f3 frame byte-identical to `angle15_f3` with zero GL errors; fixed-ANGLE run `angle17` completed 900/900 frames (`ANGLE17_RC=0`, `status=0`, zero faults, `gles_draws=77967`, 316 shaders, 210 programs/links, `present_calls=1785`, `QS_VFS_FLUSH exported=11 skipped=2`) and rendered the real GPU boot warning (f3), cover art/Havok splash (f5–f20), gyro dialog (f65/f119), main menu (f150), highlighted CONTINUE (f152) and 3D cutscene (f222/f264) into FBO1 (f3–f264) and continuous real GPU gameplay/HUD from f500 to f900 (f520–f900 viewed; 3D cage scene with Frank and a masked character, pause icon, tutorial prompt, joystick, Frank subtitles, player seen from behind at f700/f900; `angle17_f500.png`, full-res `angle17_f500_fb3/fb4.ppm`); soft `soft15` completed 700/700 frames (`SOFT15_RC=0`, `status=0`, `gles_draws=63040`, 8 touches delivered) and its f540 and f620 stick touches (150,245 / 105,215) were dispatched to `MainGLView touchesBegan:withEvent:` and visibly deflected the virtual joystick (f545–f560, f626 viewed; HUD over a white world from ~f560). SDL2 2.32.10 DLL validation passes on Windows (`qs_host_sdl_tests` 111 checks) with an SDL pointer/keyboard/gamepad -> guest-touch bridge; the real game's AudioUnit render callback (44.1 kHz 16-bit stereo LPCM, flags 0x0c) is captured into the host audio queue (`qs_audio_tests` 282 checks), confirmed in the real game by 2-frame run `aud2` (11 callbacks, `pushed=44100 dropped=0`, `host_sdl ... audio=1 guest_frames_pushed=44100 guest_frames_rendered=4096`, `AUD2_RC=0`). String `_M_destroy` leak fixed; `builder_angle` and `builder_real_fix` exes rebuilt. SDL fixture focus/mouse-look/gamepad events were added and an audio backlog drain (`qs_audio_device_pump_to` + `qs_host_sdl_pump`; `qs_phase6_tests` 723/0, dev CTest 18/18) fixed guest-ring drops at 1-second frames. Real-game SDL run `sdl2` completed **780/780 frames** (`SDL2_RC=0`, `status=0`, zero faults, `touches_delivered=41`, 11 files flushed): mouse clicks dismissed NO, opened Options/settings tabs and Continue; keyboard W/D and gamepad left stick bridged to virtual-joystick touches on `MainGLView`; mouse-look and right-stick look bridged to look-drag touches; holding W advanced the tutorial prompt ("Use the Stick to walk" → "Use the Punch icon to Attack"); audio `pushed=34353900 dropped=263780` had zero drops while focused and drops only in the real focus-loss window f283–289. Bridge look-drag state fixes are unit-tested (`qs_host_sdl_tests` 111 checks) and the exe was rebuilt (`REBUILD_REAL_SDL2_RC=0`, 19:04); a real-game re-check of the look fixes, pause/resume, action buttons, tutorial completion/free-roam, real audio device output, hook VA activation and M6–M9 remain open. See `AGENTS.md` §11/§14 and `docs/dev/BUILD.md`. **Update (2026-12-30):** optimized lifted exe `builder_real_fix2` (sorted dispatch fix) completed real ANGLE+SDL runs `live1` (800 f), `live2` (1200), `live3` (1500), `live4` (1200) and `reload2` (530): boot/menu/cutscene/gameplay, mouse settings screens, keyboard/mouse/gamepad movement/look/punch, Esc/Start pause menu and mouse-click resume, and a 1200 s simulated-time audio soak with 0 dropped frames (13,189 callbacks, 52,875,900 frames pushed/rendered; `QS_AUDIO_NULL_DRAIN=1`). M6 and M7 complete; M8 partial (tutorial punch prompt reached, free-roam completion/vehicles not observed); M9/Phase 7 not started. Details: `AGENTS.md` section 11 entry 2026-12-30. **End update.**
>
> **Earlier note (2026-12-22):** This document is the frozen Phase 1 analysis snapshot. Later phases resolved many of its open unknowns. The current continuation state: Phase 5 runtime scope is complete on host; Phase 6 slices 1–5 are committed/pushed; native Windows x86-64 tasks 1–3 are validated locally (ANGLE→D3D11 HWND/swapchain readback on NVIDIA GTX 1650, direct WASAPI shared playback, Media Foundation H.264/AAC MP4 + MP3 decode). The authorized local `cryptid == 0` IPA under ignored `local_inputs/` builds the lifted real-game executable, which boots 72/180 frames with no fault and reaches startup state 32 at frame 65, attaches the root view and delivers touch to `MainGLView`, and writes a 720-pixel line into bound FBO 1 via software GLES (new client-index and line/point rendering). Latest verified checks (2026-12-23): Windows dev CTest **18/18** on the working tree after the diagnostic edits, builder pytest **11 passed / 5 skipped** (not rerun in latest pass), clean-room **960 files / 0 violations** after the 2026-12-23 doc edits (908 before). The current exe links **183/183** programs (the old 32/52 failure count was stale). Diagnostic finding: the startup state machine at `0x3de2c4` reaches state 32 at frame 65 in 72/180-frame runs after the host frame time-delta fix and the real lifted exe rebuild (`status=0`, no fault, 72 draws / 72 presents, screenshot still only the 720-pixel line). SNS request tracing: the INIT request is processed and removed in frame 1; `ClientSNSInterface::login(CLIENT_SNS_GAME_CENTER) canBeMade = 1` (frame 65) queues a LOGIN request whose state field `+4` stays 0 (INACTIVE) through frame 72 with no GameKit calls or block invokes. Static decode points to the `[helper+1]` gate in SNS update `0x6a4ca0` on the global helper at `0xED9358` (not yet confirmed at runtime). Phase 6 is **not complete**: real game logo/menu/gameplay frames, interactive UI progression, real save writes/format, hook VA activation, and M6–M9 remain open; Phase 7 is blocked. See `AGENTS.md` §14 (2026-12-22 entries) and `docs/dev/BUILD.md` "Windows x86 laptop handoff (primary continuation)".

> **Commit-safe summary.** No game code, assets, extracted binaries, raw symbol
> dumps, disassembly, shaders, screenshots, or raw strings are included here.
> Full local manifests and analysis outputs remain under ignored
> `local_inputs/`. This file records aggregate counts, verified VAs/facts, and
> open questions only.

| Field | Value |
|---|---|
| Date | 2026-12-18 |
| Phase | 1 — complete (2026-12-18; NA-04–NA-08 done; remaining items deferred to Phase 4/6) |
| Analysis host | macOS development host (analysis only; Windows remains the parity/builder target) |
| Authorized input | Local unencrypted v1.6.1 IPA (Phase 0 §4.1); executable `cryptid == 0`, thin ARMv7 |
| Tooling used | REA/Hopper integration for read-only procedure inspection; original Python + `objdump`/Mach-O parsing scripts under `scripts/` |
| Ghidra status | Not run — no working Ghidra install on this host (Java unavailable). Boundary mapping uses REA/Hopper plus independent Mach-O parsing; requirements/exit criteria for Phase 1 are met without a Ghidra database |
| Tracked analysis scripts | `scripts/phase1_manifest.py`, `scripts/phase1_imports.py`, `scripts/phase1_hazards.py`, `scripts/phase1_g4_census.py` |
| Synthetic tests | `tests/test_phase1_tools.py` (11 tests + 8 clean-room tests) |

## 1. Executable fingerprint & Mach-O manifest

Evidence method: `scripts/phase1_manifest.py` parsing the local ignored copy of
the authorized executable and the IPA ZIP/Mach-O headers; cross-checked with
REA/Hopper procedure boundaries and disassembly counts.

| Fact | Value |
|---|---|
| Executable SHA-256 | `071dc23adfa06b55371dd689da74a6f5b80279e0dbc4b32cf985e732c4ef9d50` |
| Executable size | `16,467,696` bytes |
| Code-section fingerprint SHA-256 | `d5df10efa664582624b6da2fcf91ebad0b6c6942e21a6f1b93edba406d4cfec2` |
| `__TEXT,__text` | VA `0xa1c0`, size `0xcaecb8` (13,298,872 B), SHA-256 `96b06d509258de3ddeda9b065a5acbf90c7baf7e57fe9d6e5c606358d6e38039` |
| `__TEXT,__picsymbolstub4` | VA `0xcb8e78`, size `0x3800` (14,336 B), SHA-256 `0f40ad1755e4938ab3cf9a5e7be5d5c7da7844060be8e25ccdd834ebdf2118da` |
| `__TEXT,__stub_helper` | VA `0xcbc678`, size `0x25a4` (9,636 B), SHA-256 `85298251f49f45feca188b90607cabc9ae6d81d2062a218cbc76e3c2346621d0` |
| Segments | `__PAGEZERO` (`0x0`, `0x4000`), `__TEXT` (`0x4000`, `0xe38000`), `__DATA` (`0xe3c000`, `0x108000`), `__LINKEDIT` (`0xf44000`, `0xcd000`) |
| Sections | 30 |
| Entry point | `LC_MAIN entryoff 0xbd4fed` → entry VA `0xbd8fed` (Thumb bit set; code `0xbd8fec`); `main` starts at `0xbd8e11` (code `0xbd8e10`) |
| UUID | `1a2fb261f2703efa95faf5a786301dae` |
| Version min | `0x60000` (iOS 6.0), SDK `0x80000` (iOS 8.0) |
| Code signature | `dataoff 16377696`, `datasize 90000` |
| Data-in-code table | `dataoff 16149328`, `datasize 119504` |
| Linked dylibs | 32 load commands; 25 referenced by at least one undefined import; 7 with zero undefined imports (`libsqlite3`, `Accounts`, `AVFoundation`, `CoreLocation`, `Social`, `libxml2.2`, `OpenAL`) |
| Function starts | **48,585** = **48,503 Thumb** (odd) + **82 ARM** (even) |
| ARM-mode clusters | 2 clusters: `0x555d00..0x556c01` (63 starts, 3,841 B) and `0xb51000..0xb52ef5` (19 starts, 7,925 B); total 11,766 B |
| Symbol table | 1,850 raw entries = 1,138 undefined imports + 711 defined exports + 1 STAB entry |
| Function stubs | **896** entries in `__picsymbolstub4` (16 B each): 800 map to undefined imports; **96 are PIC stubs to in-binary defined exports** (must resolve to local guest targets, not host imports) |
| Pointer slots | 1,214 indirect symbol pointer slots (`__nl_symbol_ptr` 0x2748 at `0xe3c000`, `__la_symbol_ptr` 0xe00 at `0xe3e748`) |
| Bind/rebase | 8,628 bind records = 6,980 bind + 793 lazy + 855 weak; 112,364 rebase records |
| Static initializers | `__mod_init_func` at `0xe3f548`, size `0xe08` = **898** pointers |

### 1.1 Objective-C metadata (cross-checked)

| Fact | Count |
|---|---|
| Classes (`__objc_classlist`) | 208 (all 208 parsed; 2 non-lazy classes) |
| Categories (`__objc_catlist`) | 8 (all resolved to host classes: 4 on `NSString`, 3 across `NSObject`/`NSArray`/`NSMutableArray`, 1 on `NSError`) |
| Protocols (`__objc_protolist`) | 58 |
| Selector refs (`__objc_selrefs`) | 3,351 (all named) |
| Class refs / super refs | 316 / 162 (all named) |
| Instance / class methods | 3,532 / 604 |
| Category / protocol methods | 22 / 311 |
| Ivars / properties | 1,149 / 858 |

Counts agree with the independent Phase 0 triage (208 / 8 / 58).

## 2. Import classification (frozen list)

All **1,138** undefined imports are classified (0 unknown) and present in the
bind stream. Full per-symbol classification is local-only at
`local_inputs/manifests/imports_classified.json`; call-site counts are local at
`local_inputs/manifests/import_call_sites.json`.

| Category | Imported | With static call sites | Call sites | Weak |
|---|---:|---:|---:|---:|
| `darwin_libc` | 273 | 262 | 20,183 | 273 |
| `cpp_runtime` (`libstdc++.6`/C++ ABI) | 234 | 175 | 60,312 | 0 |
| `foundation_corefoundation` | 140 | 41 | 308 | 0 |
| `uikit_quartzcore_coregraphics` | 129 | 62 | 250 | 70 |
| `gles` | 128 | 120 | 448 | 3 |
| `network_device` | 84 | 31 | 78 | 11 |
| `objc_runtime` | 36 | 30 | 19,006 | 5 |
| `services_offline` | 33 | 8 | 33 | 4 |
| `pthread` | 32 | 32 | 2,851 | 32 |
| `audio_video` | 22 | 12 | 39 | 10 |
| `gcd` | 9 | 8 | 103 | 9 |
| `darwin_blocks` | 5 | 3 | 455 | 5 |
| `input_motion` | 4 | 0 | 0 | 4 |
| `file_types` | 4 | 2 | 2 | 0 |
| `sjlj_exceptions` | 3 | 3 | 19,162 | 3 |
| `atomics_barriers` | 2 | 2 | 16 | 2 |
| **Total** | **1,138** | **791** | **124,022** | **431** |

### 2.1 Key runtime import facts

- **ObjC runtime (36 imports, 30 called)**: `_objc_msgSend` 15,765 sites,
  `_objc_msgSendSuper2` 240, `_objc_msgSend_stret` 249, `_objc_getProperty` 170,
  `_objc_setProperty` 311, `_objc_copyStruct` 23, `_objc_sync_enter` 53,
  `_objc_sync_exit` 100, `_objc_retainAutoreleasedReturnValue` 510,
  `_objc_storeStrong` 42, block-related helpers and protocol-query helpers.
  No `objc_msgSend_fpret` import exists. Zero static call sites for
  `_OBJC_CLASS_$_NSObject`, `_OBJC_METACLASS_$_NSObject`,
  `___objc_personality_v0`, `__objc_empty_cache`, `__objc_empty_vtable`,
  `_objc_setProperty_nonatomic`. Block symbols (`__Block_copy` 1,
  `__Block_object_assign` 222, `__Block_object_dispose` 232,
  `__NSConcreteGlobalBlock`/`__NSConcreteStackBlock` 0) are weak imports.
- **SJLJ/C++ exceptions**: `__Unwind_SjLj_Register` 6,394 sites,
  `__Unwind_SjLj_Resume` 6,371, `__Unwind_SjLj_Unregister` 6,397 (all weak);
  `___cxa_atexit` 1,859, `___cxa_begin_catch` 517, `___cxa_end_catch` 516,
  `___cxa_rethrow` 513, `___cxa_guard_acquire` 670,
  `___cxa_guard_release` 618, `___cxa_guard_abort` 113, `___cxa_throw` 3,
  `_objc_exception_throw` 3, `_objc_exception_rethrow` 17,
  `_longjmp` 52, `_setjmp` 23, `_siglongjmp` 1, `_sigsetjmp` 1.
- **Dylib-level zero-import frameworks** (link-time only; must not be assumed
  actively used): `libsqlite3`, `Accounts`, `AVFoundation`, `CoreLocation`,
  `Social`, `libxml2.2`, `OpenAL`.

### 2.2 Boot-path stub call census

Across the 41 selected boot-seam functions (see §4), static disassembly shows
**88 direct `__picsymbolstub4` call sites over 16 distinct symbols**, all of
which match classified imports (0 unmatched): 7 `cpp_runtime`, 4 `darwin_libc`,
3 `sjlj_exceptions`, 2 `objc_runtime`. `GameDelegate didFinishLaunching`
accounts for 62 sites and `sub_27730` for 15; most remaining functions have 0
direct stub calls and rely on ObjC message dispatch/indirect engine calls.

### 2.3 Stub-name reconciliation

All **896** `__picsymbolstub4` targets were reconciled against imports/exports:

- 800 target undefined imports;
- **96 target defined exports in the executable itself** (symbol indices in the
  export range); these are PIC stubs for local definitions and include Havok
  template/algorithm exports. Loader must resolve those 96 stubs to their
  in-binary targets rather than the host import table.
- 338 imports have no stub entry (data imports, direct binds, or lazily bound
  pointers) and are present in the bind stream.

## 3. Hazard & instruction census

### 3.1 Method

Raw `objdump` disassembly of `__TEXT,__text` is local-only at
`local_inputs/analysis/text_disasm.txt`. Because `objdump` decoded the two ARM
clusters as Thumb, the Thumb-only census excludes all 82 ARM-mode function
ranges (using next-function boundaries from `functions.json`) and counts only
the remaining Thumb/Thumb-2 regions. The ARM clusters were independently
disassembled in ARM mode via REA/Hopper (12 unique procedures covering all 82
starts). Local ignored outputs: `local_inputs/manifests/hazard_summary_thumb.json`,
`local_inputs/manifests/arm_cluster_summary.json`.

### 3.2 Thumb/Thumb-2 regions (excludes 82 ARM functions)

| Metric | Count |
|---|---:|
| Instructions | 4,766,070 |
| `.byte` data-in-code lines (jump-table data) | 39,580 |
| IT blocks | 46,926 |
| PC-relative operand instructions | 22,935 |
| SIMD/FP (VFP/NEON) instructions | 257,935 |
| FP-control/system-register reference instructions | 8,175 |
| Switch-table branches (`tbb`/`tbh`) | 7,151 |
| Register-indirect branches | 53,952 |
| Symbol-stub call sites | 124,022 |
| `ldrex` / `strex` | 36,333 / 36,333 |
| `ldrexb` / `strexb` | 1 / 1 |
| `ldrexh`/`ldrexd`/`strexh`/`strexd`/`clrex` | 0 |
| `dmb` / `dsb` / `isb` | 74,078 / 0 / 0 |
| `bkpt` | 94 |
| `svc`/`swi`/`mrs`/`msr`/`cps`/`mrc`/`mcr`/`rfe`/`srs`/`udf`/`hvc`/`smc` | 0 |

Notes:
- Top raw mnemonics are loads/stores, arithmetic, `bl`/`blx`, `movw`/`movt`,
  and conditional branches; the full raw mnemonic/family histogram is in the
  local hazard manifest.
- The `0x555d00..0x556c01` and `0xb51000..0xb52ef5` ranges are ARM mode. Raw
  `objdump` output there produced spurious `mcr` (64) and branch artifacts;
  those are excluded and must never be fed to the Thumb lifter.
- No `mprotect`/`vm_protect` imports exist; `_dlopen` = 1, `_dlsym` = 1,
  `_munmap` = 1 call site; `_syscall` = 42 sites; `_pthread_create` = 7 sites.
  Static evidence shows no mprotect-based code generation/JIT path; the single
  `dlopen`/`dlsym` pair requires a later xref check.
- TLS/TLV: no `__thread_vars`/`__tlv_bootstrap` section observed; loader must
  still handle `pthread_*`/thread-local runtime cases found in Phase 4.

### 3.3 ARM-mode clusters (REA/Hopper, 12 unique procedures)

| Metric | Count |
|---|---:|
| Distinct instruction VAs | 2,941 |
| Address span | `0x555d00..0xb52ef1` (11,766 B) |
| SIMD/FP instructions | 1,573 |
| Register-indirect branches | 7 |
| PC-relative operands / FP-control refs / IT blocks | 0 / 0 / 0 |
| Exclusives / barriers / system instructions | 0 / 0 / 0 |

Risk implications: Thumb-2 mixed-width decode, IT predication, VFP/NEON
(≈258k static instructions), 36k exclusive atomic pairs, 74k DMB barriers, heavy
SJLJ call volume, and 7k switch-table branches dominate lifter scope. The ARM
clusters are primarily dense SIMD/NEON routines (likely middleware math/physics)
and require an ARM-mode decoder path; they contain no exclusives, barriers,
FP-control writes, or system calls.

## 4. Boot-to-first-frame seam (verified so far)

All addresses below are guest VAs; where a function starts with bit 0 set in
`LC_FUNCTION_STARTS`, the even code address is shown. Evidence: `objdump` text
disassembly + REA/Hopper pseudocode read-only inspection.

| Step | VA | What is verified |
|---|---|---|
| Entry | `0xbd8fed` (code `0xbd8fec`) | `LC_MAIN` entry stub |
| `main` | `0xbd8e10` | Calls `UIApplicationMain(..., @"GameDelegate")` |
| Delegate launch override | `0xb770` | `-[GameDelegate application:didFinishLaunchingWithOptions:]` calls super `-[AppDelegate application:didFinishLaunchingWithOptions:]` at `0xbf4e3c`, then does reachability/locale/options setup |
| App launch | `0xbf4e3c` | Stores delegate self at global `0xf051c8`; sets foreground flag; allocates engine object (0x410 B) via `sub_2b9b0`/`0x2b9b0` → constructor `0x23ed4` (vtable `0xe40538`); stores pointer at `0xf051cc`; calls `sub_bd9364` |
| Engine bring-up | `0xbd9364` | Calls `sub_be2f88`, `sub_be324c`, `sub_be37cc`, `sub_bd93b0`; invokes engine vtable slot +0x14 (`0x2a8bc`) with platform info pointer; if returns 1 calls `sub_be3be8` |
| Engine init slot +0x14 | `0x2a8bc` (`0x276f4` is slot +0x28) | Builds platform info; calls `0xbd9404` → `0xbdabac` (queries `glGetString(GL_VENDOR)` for `gfx.gl.vendor` logging) and `-[AppDelegate InitView:infos:]` `0xbf4b04`; also `sub_bda738`, `sub_becac8`, `sub_2a6f4`, `operator new(0x7c)` |
| View/controller init | `0xbf4b04` | Copies 0x294-byte `CreationSettings` into a new object; creates `GLRenderingFramework` via `getRenderingFrameworkWith:andUpdate:` if absent; sets `mUpdateMode` (self+0x20) = `CreationSettings[0x18]` (`0xbf4c4a`/`0xbf4c50`); calls `createMainWindow`; registers orientation notifications; calls `startAnimation`; calls `0xbeb968`/`0xbdf214` based on status-bar orientation |
| Rendering framework init | `0xbf9920` | Creates `EAGLContext` with API 2 when settings flags have bit 2, else API 1 when bit 0 + flag bit 1; creates shared contexts via `initWithAPI:sharegroup:`; stores context; sets current context |
| Window creation | `0xbf61c0` | Creates `UIWindow`; `createUIViewController` `0xbf618c`; `createViewForScreen:` `0xbf663c` selects `MainGLView` or `GenericGLView` via framework `newView:` `0xbf9b40` (`+getRenderingFrameworkWith:andUpdate:` `0xbf9b70`) |
| Animation start | `0xbf55c8` | If not animating, `tbb` switch on `mUpdateMode-1` for modes 1..4 (else no-op): mode 1 → `CADisplayLink` `displayLinkWithTarget:selector:` with `@selector(drawView:)` + `setFrameInterval:` + `addToRunLoop:forMode:`; mode 2 → `NSTimer` repeating `drawView:`; mode 3 → `NSThread` `detachNewThreadSelector:@selector(cocoaThread:)` (update-thread object at self+0x28, vtable `0xeeae00`); mode 4 → `NSTimer` one-shot `drawViewEventPump:`. Sets `animating = 1` |
| Update thread loop | `0xbf807c` | Checks engine global `0xf051cc`; calls `sub_bd93b0` (sets EAGL current context); calls `sub_bda418(engine, 0)` (dispatches `Prepare:` and normalizes bool); while engine field `arg0[0x5]` (`sub_bda368`) == 1: creates `NSAutoreleasePool`, calls engine vtable slot +0x28 = `0x276f4`, drains pool |
| Engine tick/render slot +0x28 | `0x276f4` | Calls `0x27730` when global byte `0xecb6c4 != 0`; calls `0x27c88(engine, 0)`; calls `(**0x46bbe0())()`; calls `0x2cf224(0x3d8b8())`. `0x27730` contains `ldrex`/`strex` + `dmb` initialization work; `0x27c88` (frame tick: delta-time, then render/update subroutines `0x281f8`/`0x27e54`/`0x28d34`/`0x28218`/`0x2869c`) ends with `0xbda378` (prepare path `0xbd8494`/`0xbdb0c8`, tail `0xbdf28c`). First-frame `present` is dispatched through a C++ vtable thunk `0xbdd754` (see §4.4); exact `blx` site still open (requires runtime trace) |
| Direct draw path | `0xbf5958` | `-[AppDelegate drawView:]`: resolves active `EAGLContext` via `0xbf7f38`; if not modal, engine non-nil, foreground, calls engine vtable +0x28 (`0x276f4`); restores previous context |
| Delegate draw override | `0xa88c` | `-[GameDelegate drawView:]` 1,876-byte state machine; calls motion hooks and `[super drawView:]` in branches guarded by `hasEnteredLink == 0` and `b_enableRender != 0`; exact first-frame branch unresolved |
| Event-pump variant | `0xbf5b44` / `0xbf5aa4` | `drawViewEventPump:` calls `PumpEvents:AndDraw:`; pump drains run loop (`CFRunLoopRunInMode` default mode, timeout `0xffff`) while status == 4 and calls `[self drawView:0]` when requested |
| Prepare / Present | `0xbf5c0c` / `0xbf5c5c` | `-[AppDelegate Prepare:]` calls `[mMainView prepare]` for arg 0 (or `mSecondView` for arg 1); `Present:` tail-calls view `present` for arg 0 |
| GL view setup/present | `0xbf8e2c` / `0xbf8e78` | `GenericGLView prepare` binds framebuffer OES; `present` handles MSAA resolve/blit or `glResolveMultisampleFramebufferAPPLE` then `presentRenderbuffer`; `createFrameBuffer` `0xbf86fc`, `setupFrameBuffer` `0xbf877c`, `initGL` `0xbf9168`, `layoutSubviews` `0xbf8ff0` |
| Lifecycle | `0xbf5314`, `0xbf50b0`, `0xbf4e88`, `0xbf4ebc`, `0xbf5014` | Become-active sets foreground=1 + `GetDisplayStatus:1`; resign-active calls `DisconnectDisplay:1`, foreground=0; background/foreground/terminate mutate foreground flag and call `0xbeb968`/`0xbdf214` |

### 4.1 `mUpdateMode` resolution (verified)

The active `mUpdateMode` is fixed at startup to **4** (no runtime variance observed in
the initializer):

- `0x2a8bc` (engine init slot +0x14) builds a `CreationSettings` struct and
  unconditionally writes `4` to offset `+0x18` (`0x2a908 movs r0,#4` →
  `0x2a91c str r0,[r4,#0x18]`), then calls `0xbd9404(engine, settings)`.
- `0xbd9404` copies `settings[0x24] → engine[0x28]` and
  `settings[0x28] → engine[0x34]`, then calls `0xbdabac(engine[0x30c], settings)`.
- `0xbdabac` sends `[AppDelegate InitView:infos:]` with `arg1 = settings` and
  `arg2 = delegate+0x34` (an inline `PlatformInfo`).
- `0xbf4b04` stores `settings[0x18]` into `mUpdateMode` (self+0x20).

Consequently `startAnimation` selects **mode 4** on a clean boot: a one-shot
`NSTimer` (`scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:NO`)
targeting `@selector(drawViewEventPump:)`. `drawViewEventPump:` (`0xbf5b44`)
pumps the run loop (`CFRunLoopRunInMode`, default mode) while status == 4 and
dispatches `[self drawView:0]` when requested.

### 4.2 GL capability probe evidence

- `0xbf814c` (local pseudo) calls `glGetString(0x1f02)` / `glGetString(0x1f03)`
  and `strstr`-checks for: `GL_OES_stencil1`, `GL_OES_stencil4`,
  `GL_OES_stencil8`, `GL_OES_packed_depth_stencil`, `GL_OES_depth24`,
  `GL_OES_depth32`, `GL_APPLE_framebuffer_multisample`,
  `GL_EXT_discard_framebuffer`.
- `0xbdabac` queries `glGetString(0x1f00)` (`GL_VENDOR`) for host logging.
- `GenericGLView present` references `glResolveMultisampleFramebufferAPPLE`
  and `presentRenderbuffer` selector; `GenericGLView prepare` binds
  framebuffer OES.
- Static GLES imports: 128 imported, 120 with call sites, 448 sites; 8 without
  call sites (`EAGLContext` class, `glBeginQueryEXT`, `glEndQueryEXT`,
  `glInvalidateFramebuffer`, EAGL color-format/drawable-property constants).

### 4.3 Device capabilities & bundle constraints (Info.plist)

- `UIRequiredDeviceCapabilities`: `gamekit`, `gyroscope`, `armv7`,
  `opengles-2`.
- `MinimumOSVersion 6.0`; `UIDeviceFamily [1, 2]`; supported orientations:
  Portrait, LandscapeRight, LandscapeLeft.
- `UIApplicationExitsOnSuspend = YES`; `LSRequiresIPhoneOS = YES`.
- `UIPrerenderedIcon = YES`; no entitlement plist file in the extracted main
  app bundle (entitlements not yet parsed from code signature).

### 4.4 First-frame `present` dispatch (corrected + narrowed)

Evidence method: read-only `objdump` text disassembly, PIC (`movw`/`movt` +
`add rX, pc`) reference reconstruction, `__DATA` byte dumps, and ObjC metadata
cross-check. This corrects the earlier `0xee62b4` note (which conflated VA and
file offset) and pins the dispatch mechanism.

- **VA/file-offset correction.** The `Present:` thunk IMP pointer (`0xbdd755`)
  is stored at **VA `0xeea2b4`** (`__DATA,__data`, file offset `0xee62b4`),
  not VA `0xee62b4`. The `__data` section slides VA↔file offset by `0x4000`
  (`addr 0xecb390` vs `fileoff 0xec7390`). The value at VA `0xee62b4` is
  `0xac735d` — a slot of a *different* vtable (base ≈ `0xee6288`).
- **`0xbdd754` is a thunk, not the implementation.** It decodes to
  `objc_msgSend([0xec7d0c] = AppDelegate class, [0xec682c] = @selector("Present:"), arg)`
  — i.e. it forwards to the **class method `+[AppDelegate Present:]`** (IMP
  `0xbf4888`). The actual present implementation is the instance method
  `-[AppDelegate Present:]` (IMP `0xbf5c5c`), which tail-calls the view
  `present`.
- **Vtable placement.** `0xbdd754` sits at vtable slot VA `0xeea2b4` =
  offset `0x2c` of the C++ vtable at base **`0xeea288`**.
- **Owning object (singleton).** The vtable `0xeea288` belongs to a singleton
  object at global VA **`0xf04f48`**: allocated `operator new(0x250)` in
  `0xbd8f00` (called from `main` at `0xbd8e8a`); base-constructed by `0xbdb518`
  (sets vtable `0xeea298`); then re-vtabled to `0xeea288` by `0xbd8f00`;
  stored at `0xf04f48`; returned by getter **`0xbd917c`**. Two constructor
  args are kept at `[0x240]`/`[0x244]` (read as `argc`/`argv`-like by
  `0xbd9404`).
- **Call mechanism.** `Present:` (`0xbdd754`) has **no direct `bl`/`blx` site**
  — it is reachable only through `vtable[0x2c]`. In contrast, the `Prepare:`
  thunk `0xbda418` *is* called directly (update loop `0xbf809e`; also
  `0xbfa4e0`, `0xbfa5e6`, `0xa665b2`, `0xa665da`). The `0xf04f48` object is
  reached via getter `0xbd917c` (callers `0xbe638c`, `0xbe6628`, `0xbeb8f4`,
  `0xbf15b8`, `0xbf3188`, `0xbf3208`, `0xbf3230`, `0xbf3248`, `0xbf3260`,
  `0xbf4e3c`) or directly via global `0xf04f48` (`0xbd8f00`, `0xbd8ff0`,
  `0xbd9404`); none of these sites performs the `vtable[+0x2c]` dispatch
  directly — the object/sub-objects are passed interprocedurally.
- **Remaining.** The exact first-frame `blx` (`vtable[+0x2c]` on this object)
  is not statically decidable from the offset alone (offset `0x2c` has 671
  static virtual-call sites across the binary; disambiguation needs
  interprocedural dataflow). This is a **Phase-4 runtime-trace item** (see
  U-01), consistent with the "shim-log trace" probe already planned.

### 4.5 `-[GameDelegate drawView:]` (`0xa88c`) state machine (annotated)

The 1,876-byte `-[GameDelegate drawView:]` is the per-frame game-loop entry
point. Evidence: `objdump` disassembly + ObjC ivar/selector cross-check.

- **State dispatch.** A `tbh [pc, r0, lsl #1]` at `0xa95a` switches on the
  `GameDelegate` ivar **`m_mainLoopState`** (ivar offset stored at `0xec8124`),
  an 18-way (`0..0x11`) main-loop state machine.
- **Motion setup** (head of method): `stopMotion`/`testMotion`/`startMotion`
  (`0xa8c6`/`0xa8d8`/`0xa8ee`), then, only when ivar `m_motionManager`
  (`0xec8134`) is non-nil, `setAccelerometerUpdateInterval:`/`setDeviceMotionUpdateInterval:`
  (`0xa926`/`0xa944`) using a motion interval read from `0xee62e0`-adjacent data.
- **Render gate.** `[super drawView:]` (→ `AppDelegate drawView:` `0xbf5958` →
  engine tick `0x276f4`) is invoked by `objc_msgSendSuper2` at three sites
  (`0xa9c6`, `0xabf2`, `0xaf04`), each guarded by BOTH:
  1. `[self hasEnteredLink]` (method; backing ivar `b_isInLink` `0xec8128`) being non-zero, and
  2. ivar **`b_enableRender`** (`0xec812c`) being non-zero (`ldrb` + `cbz` at `0xa9a2`/`0xa9a4`).
- **Screen-state handling.** The machine checks welcome-screen
  (`sharedWelcomeScreen`/`isInWelcomeScreen`/`launchWelcomeScreen`), freemium
  (`launchFreemiumIGP`/`sharedFreemiumIGP`/`isInFreemiumIGP`), and free-cash/ad
  (`showFreeCash`/`sharedAdViewController`/`isInShowFreeCash`) states, toggling
  `AppDelegate` ivar `useEventPump` (`0xec8d38`) via `setUseEventPump:` to
  switch between the one-shot `drawViewEventPump:` timer and direct per-frame
  drawing.
- **Audio pause/resume.** `[MPMusicPlayerController iPodMusicPlayer]` `play`
  (`0xad9c`) / `pause` (`0xae74`) is driven by `GameDelegate` ivar
  `m_iPodNeedsResume` (`0xec8130`) — the game suspends the user's music when
  entering the game and resumes it when leaving.
- **`enterLink::` transition.** `0xaf68` sends `enterLink::` with two args:
  `vtable[0x1c]` of `engine→[0x34c]` (`ldr r2,[r3,#0x1c]`) and a mode `5`/`6`
  — the welcome/freemium → in-game handoff.

This resolves the previously-open "`GameDelegate drawView:` first-frame branch"
(§6 item 2) and the audio-callback portion of U-01.

## 5. Feature / middleware / adaptation evidence

### 5.1 Audio / video

- Audio imports are **AudioToolbox/AudioSession/AudioUnit** (12/12 imported
  symbols called, 39 sites; `AudioSessionInitialize`/`SetActive`/`SetProperty`,
  `AudioComponentFindNext`/`InstanceNew`/`Dispose`, `AudioUnitInitialize`/
  `Uninitialize`/`SetProperty`, `AudioOutputUnitStart`/`Stop`).
- `MediaPlayer` has 10 imported symbols with **0 static call sites**;
  `AVFoundation` and `OpenAL` have zero imports despite being linked. No
  evidence of AVFoundation/OpenAL playback API use; actual codec/stream format
  and MediaPlayer dynamic use remain open.
- `input_motion`: 4 imports, all weak, **0 call sites** — GameController
  (`GCController` class + connect/disconnect notifications) and CoreMotion
  (`CMMotionManager`). The binary contains a small number of framework/class
  name strings (GameController/GCController/CMMotionManager), so dynamic lookup
  (`NSClassFromString`) cannot be ruled out; static linkage is weak/optional.
- StoreKit (4 imports), GameKit (11), iAd (2), AdSupport (1), MessageUI (2),
  AddressBookUI (1): **0 static call sites** each. AddressBook has 12 imports,
  8 called (33 sites) for contacts access; `CoreTelephony` 13 imports all 0
  call sites; network layer: `CFNetwork` 45 imported/19 called (32 sites),
  `SystemConfiguration` 9/8 (29 sites, including reachability), `Security`
  17/4 (17 sites), `MobileCoreServices` 4/2 (2 sites).
- `GCD`: 9 weak imports, 8 called (103 sites; `dispatch_async` 70,
  `dispatch_once` 13, `dispatch_get_global_queue` 8, queues/groups hooks).
  `pthread`: 32/32 called (2,851 sites). `atomics_barriers`: `OSAtomicAdd32` 1,
  `OSMemoryBarrier` 15.

### 5.1b Dynamic service usage (NSClassFromString / NSSelectorFromString)

Static call-site counts alone understate service usage because several
frameworks are reached **dynamically**. Evidence: `_NSClassFromString`
(46 sites, stub `0xcbb568`), `_NSSelectorFromString` (1 site),
`_objc_getClass` (2), `_dlsym` (1), `_dlopen` (1) — argument class names
decoded from the referenced `__cfstring` records.

| Dynamic class (framework) | Sites | Adaptation relevance |
|---|---|---|
| `ASIdentifierManager` (AdSupport) | 8 | A3/A9 — advertising identifier |
| `MFMessageComposeViewController` (MessageUI) | 3 | A10 — SMS composer |
| `UIDevice` / `NSUUID` (UIKit/Foundation) | 2 / 2 | A9 — device identity / UUID |
| `CTCarrier` (CoreTelephony) | 2 | A9 — carrier identity |
| `UIAlertController` / `UIAlertAction` (UIKit, iOS 8) | 1 / 1 | iOS-8-conditional alerts |
| `MPMoviePlayerViewController` (MediaPlayer) | 1 | video/cutscenes (resolves U-08) |
| `MFMailComposeViewController` (MessageUI) | 1 | A10 — email composer |
| `GKLocalPlayer` (GameKit) | 1 | A2 — Game Center |
| `CADisplayLink` (QuartzCore) | 1 | display-link mode |
| `SnoopiServer` (custom) | 1 | in-app debug server (`NSSelectorFromString:@"stopServer"`) |

Additional service evidence:

- **StoreKit is linked but not statically or dynamically referenced**: the
  4 imports are only ObjC class bindings (`SKPayment`, `SKPaymentQueue`,
  `SKProductsRequest`, `SKReceiptRefreshRequest`) with 0 call sites and **no
  `SK*` class-name strings**. Purchases go through Gameloft's custom **IGP**
  (in-game purchase) layer (strings `igp_code`, `injected_igp`, `IGP_TRACKING`),
  not StoreKit directly.
- **GameKit is actively used** (not dead): `GKLocalPlayer` dynamic lookup plus
  `GKLeaderboard`/`GKAchievement`/`GKGameCenterViewController`/`GKTurnBasedMatch`
  class bindings and strings `callGameCenterTrophies`, `GameCenterTrophy`,
  `GAMECENTER`.
- **Ads/analytics**: an ad-network config string enumerates **Flurry**
  (analytics), **Tapjoy**, **AdColony**, **Chartboost**; plus a Gameloft
  "Gaia/GLOT" analytics event-schema JSON (~40 events incl. `IAP Pack Purchased`,
  `Click on IAP Packs`, `Launch/Resume Game`) and a device-spec/FPS reporter.
- **iAd** (`ADBannerView`, `ADClient`) is linked but has 0 static call sites and
  no `AD*` dynamic strings — not the primary ad path.
- **GameController** (`GCController` + connect/disconnect notifications) and
  **CoreMotion** (`CMMotionManager`, the `m_motionManager` ivar used in
  `drawView:`) remain weak-import, 0-static-call; GameController presence is
  only a block type string (`@"GCController"`).

### 5.1c Input & third-party social/network SDK surfaces

- **Touch → engine:** the main GL view is `GenericView`, whose four responders
  `touchesBegan:withEvent:` (`0xbf9390`), `touchesMoved:withEvent:`
  (`0xbf94e4`), `touchesEnded:withEvent:` (`0xbf9638`),
  `touchesCancelled:withEvent:` (`0xbf978c`) read touch locations via ObjC and
  dispatch into the engine. A video-player overlay `TheMPMoviePlayerViewController`
  has its own `touchesBegan:` (`0x540b20`).
- **Keyboard:** `AppDelegate` `keyPressed:` (`0xbf6f94`),
  `UpdateKeyboard:DefaultText:DefaultTextID:Type:` (`0xbf6c40`), and
  `iPadKeyboardWillHide` (`0xbf6f4c`) handle text entry (A7).
- **Semantic input:** `GameDelegate` `buttonEventGet:` (`0x10e40`) is the
  engine's polled button/action source — the preferred hook for A5 semantic
  control mapping.
- **Third-party social/network SDKs present** (extra A3/A4 surface): Facebook
  (`FB*`, `FBDialog`, `FBRequestConnection*`), **Kakao** (Korean social;
  `KakaoSDKViewController`, `KakaoStoryView`, `KAAuthWebLoginController`), and
  `ASIHTTPRequest` (as `RMASIHTTPRequest`, an HTTP client with gzip
  compress/decompress helpers). These must be suppressed or fail-fast offline.

### 5.2 Middleware / asset evidence

- Havok: 571 `hk*`-namespace defined symbols (Phase 0). Phase-1 string
  evidence: compatibility banners `Havok-3.0.0`, `Havok-3.1.0` (plus a `7.0.0`
  diagnostic seen in Phase 0), and a build path
  `.../Gameloft/2012_1_Release/Source/Common/Serialize/Version/hkVersionPatchManager.cpp`
  — strong evidence for **Havok 2012.1.x** (exact patch still unconfirmed;
  hypothesis-labelled). Integration classes: `HavokVehicleStats`,
  `HavokRagdoll`, `HavokTask`, `PhysicsHavokBuoyancyAction`,
  `havokUpdateThreaded`, `hkVersionPatchManager`. Treat Havok FP/atomics/barriers
  as high-risk (see §3).
- **GLES texture-format census (static strings):** the renderer references
  `COMPRESSED_RGB/RGBA_PVRTC_2BPP/4BPP` and `PVRTCII_2BPP` (PVRTC v1 + v2, +
  `GL_IMG_texture_compression_pvrtc`), `GL_OES_compressed_ETC1_RGB8_texture`
  (ETC1), `COMPRESSED_ATC_*` (`GL_AMD_compressed_ATC_texture`), and
  `COMPRESSED_RGBA_S3TC_DXT1/3/5` (`GL_EXT_texture_compression_s3tc`) plus
  `GL_OES_compressed_paletted_texture`. A "decompression of DXT formats not
  implemented" string indicates a software-decode path is partly stubbed.
  These are the formats the host shim must decode/transcode (none is ES2-core).
- **GLES shader pipeline:** full GLSL ES program API is imported
  (`glShaderSource`/`glCompileShader`/`glCreateProgram`/`glLinkProgram`/
  `glGetUniformLocation`/`glVertexAttribPointer`/`glUniform*`…). Shader source
  is not embedded in `__cstring`; it ships as **383 `.glml`** entries in the
  `Voxarch2` archives (Gameloft shader-asset format) — GLSL ES is confirmed by
  `uniform mediump mat4 WorldViewProjectionMatrix;` / `gl_FragColor` /
  `gl_Position` fragments and "vertex attribute"/"uniform" diagnostics.
- **Voxarch2 archives censused (read-only, in-memory from local IPA; no extraction):**
  `scripts/phase1_g4_census.py` parsed all 13 `.g4` archives:
  **2,110,225,824 bytes, 13,086 entries, 29 content classes**. All 13 satisfy
  the same structural invariants; local aggregate manifest is
  `local_inputs/manifests/g4_census.json`.

  **Observed layout (format value 2):**
  - 128-byte header (32 LE u32): bytes `0..7` magic `Voxarch2`, word 2 = 0,
    word 3 = format 2, word 4 = entry count, word 5 = name-table bytes,
    word 6 = `0x80`, word 7 = second directory offset,
    word 8/9 = name-offset array offsets, word 10 = name-table offset;
    words 11/12 are constants `0x1a7daf1c`/`0x12b9b0a1`, word 13/14 = copy-1/
    copy-2 secondary-identifier array offsets, word 15 = 0, and words 16..23
    hold two 64-bit archive IDs, each duplicated twice.
  - Two byte-identical directory copies follow at `0x80` each of size
    `36 * entry_count`: per entry a 24-byte `<Q4I>` record
    (`hash`, `flag`, `stored_size`, `original_size`, `absolute_offset`),
    then `entry_count * 4` name-table offsets, then `entry_count * 8`
    secondary identifiers.
  - NUL-terminated name table follows both copies; `texts.g4` names are
    translation keys (e.g. group/language), while other archives use
    filenames/extensions. Names are unique in all 13 archives.
  - Payloads live after the name table; entry offsets are **absolute file
    offsets**, and all non-empty payload ranges tile the payload region to
    EOF exactly (0 gaps, 0 overlaps in all archives). There are **2
    zero-length entries** in `city_common.g4`.
  - `flag=0` entries: **6,265** (no dual size; `original_size == 0`);
    `flag=1` entries: **6,821** (stored vs original size present, e.g. 341 vs
    137 bytes; exact codec for flag=1 streams remains unidentified).
  - Content classes (count): `mpc` 5,353, `tga` 4,373, `bdae` 1,564, `bin`
    358, `glml` 383, `wav` 355, `swf` 46, `vxn` 36, `vxvs` 40, `lzb` 14,
    `hkt` 128, `xml.bin` 112, `text-key` 276, `xml` 10, `ttf` 6, `json` 4,
    plus 13 smaller classes totalling 28 entries (1–11 each). `tga` appears in
    `city_textures_osx.g4` (383), `textures_osx.g4` (1,156), `menu_high.g4`
    (1,408), and `menu_low.g4` (1,426); no `.pvr`/`.pkm`/`.ktx`/`.etc`
    filenames were observed in the name tables, so texture transport is
    primarily TGA at the archive layer (runtime upload/path still needs
    tracing). `sounds.g4` holds 5,353 `mpc` + 355 `wav` + 76 `.vx*`/bank
    entries.
  - Per-archive entry counts: `city_common` 16, `city_high` 1, `city_low` 1,
    `city_textures_osx` 383, `gamedata` 393, `grapherbin` 384, `menu_high`
    1,431, `menu_low` 1,449, `raw_data` 1,697, `sounds` 5,787, `texts` 276,
    `textures_osx` 1,156, `xmldata` 112. Full per-entry/offset data is
    local-only in `local_inputs/manifests/g4_census.json`.

### 5.3 Adaptation candidate hooks (evidence status)

| ID | Candidate evidence / hook surface | Status |
|---|---|---|
| A1 | StoreKit is **linked-but-unused**: 4 class bindings, 0 static calls, **0 `SK*` dynamic strings**; purchases flow through Gameloft's custom **IGP** layer (`igp_code`/`injected_igp`/`IGP_TRACKING`) + Gaia analytics (`IAP Pack Purchased`, `Click on IAP Packs`) | Suppress at the IGP layer (not StoreKit); grant non-consumable ownership offline; no fabricated consumables |
| A2 | GameKit **actively used**: `GKLocalPlayer` dynamic lookup + `GKLeaderboard`/`GKAchievement`/`GKGameCenterViewController`/`GKTurnBasedMatch` bindings + `callGameCenterTrophies`/`GAMECENTER` strings | GameKit shim returns offline local-player; hide leaderboard/achievement/trophy UI |
| A3 | iAd linked-but-unused (0 calls, no `AD*` strings); ads served via **Flurry/Tapjoy/AdColony/Chartboost** config + **AdSupport `ASIdentifierManager`** (8 dynamic sites) + Gaia analytics; AddressBook 8 called | Block ad-network SDK init + no-op banner/interstitial; zero/stable advertising ID; disable Gaia/GLOT telemetry; AddressBook access denial |
| A4 | SystemConfiguration/CFNetwork imports active; no online service call sites confirmed on boot path; reachability setup in `GameDelegate didFinishLaunching` `0xb770` | Offline reachability false + URL/socket fail-fast; boot-seam hook candidates around `0xb770`/`0xbd9364` |
| A5 | Controls/HUD: input surfaces now mapped — touch via `GenericView` (4 responders) → engine, semantic poll via `GameDelegate buttonEventGet:` `0x10e40`, keyboard via `AppDelegate keyPressed:`. `input_motion` 0 call sites; GameDelegate draw override `0xa88c` render gate = `hasEnteredLink && b_enableRender` | Prefer semantic hook at `buttonEventGet:`/engine input layer; touch-injection fallback; trace HUD-visibility flags next |
| A6 | Lifecycle methods `0xbf5314`, `0xbf50b0`, `0xbf4e88`, `0xbf4ebc`, `0xbf5014`; `startAnimation` `0xbf55c8`; `UIApplicationExitsOnSuspend=YES` noted | Candidate host/UIKit lifecycle hooks; `mUpdateMode` resolved = 4 (one-shot `drawViewEventPump:` timer) |
| A7 | UIKit text input/IME path not yet traced | Open |
| A8 | Save/archive APIs not yet traced; `__NSKeyedArchiver` usage to census | Open |
| A9 | Device identity via `UIDevice` (2 dynamic), `NSUUID` (2), `CTCarrier` (2), `ASIdentifierManager` (8), plus `sysctl` (2) and device-spec analytics | Stable synthetic profile; no hardware IDs; deterministic clock only in tests |
| A10 | `MFMessageComposeViewController` (3) / `MFMailComposeViewController` (1) dynamic composers; external-link/notification path not yet traced | Suppress composers; no external app launches by default |
| A11 | `CADisplayLink` referenced dynamically in `startAnimation` `0xbf55c8`; animation modes 0–4; no timestep decoupling | Preserve original cadence; candidate timing hook at update thread/timer/display-link selector |
| A12 | Tutorial flow not yet traced | Open; candidate key-hint overlay only after action inventory |

### 5.4 Resolved / narrowed unknowns

| ID | Current status | Evidence |
|---|---|---|
| U-01 | **Partially resolved** | Entry → delegate → engine init → view/GL setup → animation/update-loop chain mapped (§4); `mUpdateMode` resolved to 4 (one-shot `drawViewEventPump:`); `Present:` dispatch mechanism mapped and VA corrected (§4.4: vtable `0xeea288` slot `0x2c` → thunk `0xbdd754` → `+[AppDelegate Present:]` `0xbf4888` → `-[AppDelegate Present:]` `0xbf5c5c`); exact first-frame `blx` and input/audio/pause/shutdown callbacks remain open (runtime trace) |
| U-02 | **Partially resolved** | 48,585 function starts: 48,503 Thumb + 82 ARM; ARM clusters=12 unique procedures; per-instruction reachability/executed-family list still needs runtime coverage trace |
| U-03 | **Partially resolved** | Thumb/ARM FP/NEON census: 257,935 Thumb SIMD/FP instructions, 1,573 ARM; 8,175 FP-control refs; 36,333 LDREX/STREX; 74,078 DMB. Phase 2 added scalar VFP arithmetic/compare (`vadd/vsub/vmul/vcmp`, single+double, FPSCR→NZCV flags) in the lifter; full FPSCR control (rounding/FTZ/denormal), `vmov`/`vcvt`, and NEON vector ops remain |
| U-04 | **Resolved (runtime, later phases)** | SJLJ call sites counted (`__Unwind_SjLj_Register/Resume/Unregister` 6,394/6,371/6,397); `__gcc_except_tab` (0x3a390 B, VA `0xd94be0`) contains **~2,819 LSDA entries** in ARM EABI SJLJ form (`ff ff 03` header = LPStart default, TType none, call-site encoding udata4). Phase 2 Spike 3 proved the unwind/restore state machine (`runtime/sjlj.py`); Phase 5 completed guest ARM EABI LSDA header/call-site/action/type parsing, classified catch/cleanup lookup, Itanium RTTI base-class catch walk, and guest SjLj unwind/rethrow in `runtime/c/qs_sjlj.[ch]` (real-binary exception execution remains the residual probe) |
| U-05 | **Partially resolved** | `libstdc++.6` imports 234 (175 called, 60,312 sites); exact reached-symbol set pending |
| U-06 | **Partially resolved** | GLES imports 128/120 called; probes for 8 extension/capability strings identified; `Voxarch2` census shows 4,373 `.tga` entries and no `.pvr`/`.pkm`/`.ktx`/`.etc` filenames; **texture-format census done** (PVRTC v1+v2 / ETC1 / ATC / S3TC-DXT / paletted) and **shader pipeline confirmed** (GLSL ES via 383 `.glml` assets). Remaining: runtime-format reachability + actual `glTexImage2D`/`glCompressedTexImage2D` format codes |
| U-07 | **Resolved (static)** | Audio path = AudioToolbox/AudioSession/AudioUnit (12/12 called); MediaPlayer 0 calls, AVFoundation/OpenAL unreferenced; codecs still open |
| U-08 | **Resolved (API-level)** | Video = MediaPlayer `MPMoviePlayerViewController` (dynamic) + `MPMoviePlayerController`/notifications; music = `MPMusicPlayerController` (`iPodMusicPlayer` play/pause in `drawView:`); no AVFoundation/OpenAL. Exact codec/stream still runtime/asset |
| U-09 | **Partially resolved** | Havok namespace symbols + compatibility banners (`Havok-3.0.0`/`3.1.0`) + build path `.../Gameloft/2012_1_Release/...` → **Havok 2012.1.x** (hypothesis); exact patch + runtime integration boundary unresolved |
| U-10 | **Partially resolved** | `Voxarch2` header/index/name-table layout + 13-archive census complete (§5.2). `flag=1` stream **partially characterized**: dual sizes (stored vs original); not zlib/gzip/LZ4 (no standard magic). Two sub-patterns observed — small entries where `stored = original + 1` (a 1-byte tag + payload; tags `0xc0`/`0xd0`/`0x40` in `xmldata.g4`, `0x10`/`0x20` elsewhere) and `texts.g4` entries where a 15-byte record (`5f`-tagged) decompresses to 29–203-byte UTF-8 text. Exact algorithm remains unknown — but **not blocking** (the game's own Voxarch2 reader is lifted and decompresses at runtime per §5.5 task 6). Inner `.bdae`/`.hkt`/`.mpc` layouts remain open |
| U-11 | **Resolved (API-level)** | StoreKit is linked-but-unused (4 class bindings, 0 static calls, **0 `SK*` strings**); purchases flow through Gameloft's custom **IGP** layer + Gaia analytics |
| U-12 | **Partially resolved** | GameController still weak/0-call (only a `@"GCController"` block-type string); CoreMotion `CMMotionManager` is *used* (motion setup in `drawView:`). GameController not confirmed active |
| U-13 | **Resolved (bundle-level)** | Info.plist capabilities/orientation/suspend facts recorded (§4.2); code-signature entitlements not parsed |
| U-14 | **Partially resolved** | No `mprotect`/`vm_protect` imports; no svc/mrs/msr in Thumb or ARM; 1 `dlopen`/1 `dlsym` xref check pending |
| U-15 | **Resolved (single supported build so far)** | Executable SHA-256 + code-section fingerprint recorded (§1); no other variants checked |
| U-16 | **Resolved for toolchain selection** | Phase 2 Spike 5 passed on a clean Windows 11 VM: pinned `llvm-mingw-20261215-ucrt-x86_64` compiled a lifted synthetic shard + runtime offline into a standalone x86-64 exe with no dev tools; toolchain bundle trimming/SPDX audit and native x64 revalidation remain Phase 9 |
| U-17 | Open | Loader/init ordering needs interpreter trace; `__mod_init_func` 898 entries mapped |
| U-18 | **Partially resolved** | Input surfaces mapped: touch = `GenericView` 4 responders (`0xbf9390`/`0xbf94e4`/`0xbf9638`/`0xbf978c`) → engine; keyboard = `AppDelegate keyPressed:` `0xbf6f94`; semantic poll = `GameDelegate buttonEventGet:` `0x10e40`; video overlay touches `0x540b20`. Exact touch→action mapping + multi-touch/gesture needs the engine input-consumer trace (Phase 6) |

## 6. Remaining Phase 1 work

Phase 1 exit criteria (§5.5) are now met. Item status:

1. ~~`mUpdateMode` runtime default~~ **resolved** (§4.1). ~~First-frame `present`~~ **mapped** (§4.4).
2. ~~`GameDelegate drawView:` branch~~ **done** (§4.5): 18-state machine; render gate `hasEnteredLink && b_enableRender`; iPod music play/pause; `enterLink::` handoff.
3. ~~`__gcc_except_tab` SJLJ landing-pad ranges~~ **censused** (§5.4 U-04): ~2,819 ARM-EABI-SJLJ LSDA entries; per-function landing-pad mapping + FP/NEON test vectors are **Phase-2 spikes** (spikes 2–3), not Phase 1.
4. ~~`Voxarch2` flag=1 codec~~ **characterized** (§5.4 U-10): custom (not zlib/LZ4); dual-size; small entries `stored=original+1` (1-byte tag), `texts.g4` 15-byte records. Exact algorithm + inner `.bdae`/`.hkt`/`.mpc` layout are **Phase-6** (game's own reader decompresses at runtime).
5. ~~Services dynamic usage + input/touch + A1–A12~~ **done** (§5.1b/§5.1c/§5.3): `NSClassFromString` census, StoreKit linked-but-unused, GameKit/AdSupport/MessageUI/MediaPlayer/CoreTelephony dynamic, input surfaces, A1–A12 refined.
6. ~~GLES shader/texture census~~ **done** (§5.2): GLSL ES via 383 `.glml` assets; texture formats PVRTC v1+v2 / ETC1 / ATC / S3TC-DXT / paletted. Runtime-format reachability is **Phase-6**.

No critical safety/clean-room blocker found; all derived evidence remains
local and ignored.
