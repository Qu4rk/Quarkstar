# Quarkstar — Master Plan & Living Progress Ledger

> **READ THIS FILE COMPLETELY BEFORE DOING ANYTHING.**
> This is the single source of truth for the Quarkstar project: binding clean-room rules, locked decisions, verified evidence, the full engineering plan, and the running progress log. Every agent must update it after any meaningful work, decision, failure, or newly discovered unknown.

| Field | Value |
|---|---|
| Last updated | 2026-12-19 |
| Current phase | **Phase 3 in progress** — Phase 2 complete; NA-10 slice 1 done (CMake runtime core, CLI tools, shard codegen, builder backend MVP, synthetic E2E); next: NA-10 follow-ups |
| Current milestone | M0 complete — M1 not started |
| Overall status | Phase 1 and Phase 2 complete; all six ADRs accepted; spikes 1–6 passed (ABI, lifter+VFP, SJLJ, ANGLE→D3D11+PVRTC, clean-VM toolchain, audio/video); D-007, D-008, D-012 locked; 106 Python + 1 CTest tests passing; Phase 3 scaffolded (runtime C core, crash symbolizer, Builder CLI) |
| Repository state | Local git repository on branch `main`; Phase 0 clean-room baseline committed; Phase 1 analysis tooling/docs complete; Phase 2 ADRs, ABI/lifter/SJLJ/PVRTC/AV models + clean-VM toolchain fixture added; Phase 3 CMake build, `runtime/c/` core, `tools/` CLIs + `tools/qs_builder/` backend MVP |

---

## 0. Rule Zero — Clean-Room & Evidence Rules (Non-Negotiable)

1. **Never commit game IP or game-derived artifacts.** The tracked repository may contain only original tooling, runtime source, shims, tests with synthetic fixtures, and documentation. Never commit:
   - the IPA, `Payload/*.app`, `.g4` archives, game textures/audio/video, or extracted assets;
   - copies of the Mach-O executable, decrypted/decrypted-equivalent binaries, or code dumps;
   - Ghidra projects/databases, decompiler exports, class-dump output, or full symbol/strings dumps;
   - generated lifted C/C++, generated objects, linked game executables, compiler caches containing game-derived code;
   - game shaders, game screenshots/golden frames, or long proprietary strings/log output.
2. **Generated and extracted material stays local and ignored.** Use `local_inputs/`, `local_run/`, and `build/` only after they are gitignored. Verify with `git check-ignore -v` before writing derived material.
3. **Public packages ship zero game code and zero game assets.** The Builder may ship original tools, runtime libraries, and open-source compiler components. Lifting, compiling, extracting, and playing happen locally with the player's own compatible IPA.
4. **No DRM circumvention.** Only an authorized, already-unencrypted (`cryptid == 0`) input is supported. FairPlay-encrypted executables are rejected with a clear error; never implement decryption or bypass.
5. **Evidence first, no invented internals.** Never guess function names, addresses, offsets, versions, asset schemas, or API usage. Verified facts cite their method. Unknowns go to §12 with a concrete probe. Hypotheses are labelled as hypotheses.
6. **Synthetic fixtures in tests.** Committed tests may use hand-built Mach-O files, synthetic shaders/textures/audio, fake block fixtures, and synthetic guest code. Real game data is only used in local, ignored runs.
7. **Update this file continuously.** Any change to status, verified facts, decisions, files, test results, blockers, or next actions must be recorded in §11 (Progress Log), §12 (Active Work), §13 (Next Actions), and/or §14 (Unknowns) in the same work session.

**Conflict order:** latest explicit user instruction → Rule Zero / safety boundaries → locked decisions in §2 → everything else.

---

## 1. Agent Operating Protocol

### 1.1 Start-of-session checklist

1. Read this entire file.
2. Check §12 (Active Work) and §14 (Unknowns); do not touch files claimed by another agent.
3. Choose one unchecked item from §13 (Next Actions). If none fits, add a proposed next action to this file before starting.
4. Record your claim in §12: agent/session, scope, files, start time.
5. If a task requires reading the game binary, do it read-only from a local ignored path and keep outputs local.

### 1.2 Work loop (vertical slices only)

1. **Reproduce / probe first.** Capture evidence (VA, trace, failing test, diff report, tool output summary).
2. **Write or identify a failing synthetic test** when the task is testable without game code.
3. **Implement the smallest change** that satisfies the slice. Do not combine unrelated subsystems.
4. **Verify** with the exact commands recorded in the plan or progress log. Never claim success without observed output.
5. **Clean-room check** before commit: review changes, run the staged leak scan, and confirm no generated/derived files are tracked.
6. **Update this file**: progress entry, decision/unknown changes, next actions, clear your claim.
7. **Commit** original source/docs/tests only, with a focused message.

### 1.3 Evidence record format

Each meaningful progress entry should state:

- **Date / agent / scope**
- **Result:** what now works or what was learned
- **Evidence:** command, test name/result, VA, trace ID, or local artifact path (never paste proprietary content)
- **Files changed:** tracked paths only
- **Remaining blockers / next step**

### 1.4 Mandatory escalation triggers — stop and ask the user

- Any needed usable slice is FairPlay-encrypted and no authorized `cryptid == 0` copy exists.
- A task would require copying game code/assets/strings into tracked files or a distributable package.
- A spike shows the selected architecture cannot meet a gate without a major ADR change.
- A bug requires changing gameplay rules, physics, economy, or mission logic beyond documented PC adaptations.
- Automated tests cannot decide a visual/physics parity question.
- Repeated gate failures with no evidence-backed hypothesis, or a change crossing unrelated subsystems.

---

## 2. Project Definition & Locked Decisions

### 2.1 Product

**Quarkstar** is a clean-room native PC compatibility/recompilation project for *Gangstar Vegas* v1.6.1 (`com.gameloft.gangstar4`, 2014 iOS release).

**Player experience:** a premium Windows desktop **Quarkstar Builder** app accepts the player's own compatible IPA, verifies it, unpacks assets locally, lifts the ARMv7 code to C locally, compiles it with a bundled open-source toolchain, links an original runtime/PC host, and produces a local `QuarkstarGame.exe`. The player then launches and plays a PC-adapted version of the original game. No game code or assets are redistributed by Quarkstar.

**Non-negotiable input limit:** the player must supply an authorized v1.6.1 IPA whose executable is unencrypted (`cryptid == 0`), thin ARMv7, and matches a supported binary fingerprint. `cryptid == 1` copies are rejected, not decrypted.

### 2.2 Locked decisions

| ID | Decision | Status | Notes |
|---|---|---|---|
| D-001 | **Execution path: Path B** — static lift of the ARMv7/Thumb executable to C11, compiled to native x64 | **Locked** | Single thin 32-bit ARMv7 slice verified |
| D-002 | **Distribution: local AOT Builder** — players generate/compile locally; public package contains no game-derived code/assets | **Locked** | Chosen by user over runtime-JIT and private-AOT options |
| D-003 | **Targets:** Windows 10/11 x64 primary; macOS/Linux developer presets optional; Windows PC is the parity/builder acceptance target | **Locked** | Mac is acceptable for Phase 1–3 analysis/lifter work |
| D-004 | **Internal lifted ABI:** `void qs_fn_<VA>(QsCpu *cpu)`; guest args/results live in guest CPU state + stack; typed host bridges only | **Locked** | Avoids direct Apple ARM ABI on x64 |
| D-005 | **Guest memory:** explicit `GuestAddr32`, 4 GiB guest address arena, no host pointers in guest memory, all guest accesses via helpers/arena | **Locked** | 32-bit pointer fidelity |
| D-006 | **C++/exceptions:** implement observed SJLJ guest exception ABI and required `libstdc++.6`/`__cxa_*` bridges; no host exceptions across guest frames | **Locked** | SJLJ imports verified; design in ADR-0003 |
| D-007 | **Graphics:** ANGLE → Direct3D 11 primary on Windows; host window/input via SDL; software decode/transcode for unsupported mobile texture formats | **Locked** | ADR-0004 accepted for graphics; Spike 4 passed 2026-12-19 (ANGLE D3D11 WARP, GLES2 shader, PVRTC1 4bpp software decode→FBO/default framebuffer); HW GPU + HWND swapchain revalidation in Phase 6 |
| D-008 | **Builder stack:** Tauri + Rust backend + React/TypeScript frontend, offline-only, bundled LLVM/Clang+LLD+MinGW-w64-UCRT toolchain | **Locked** | ADR-0002 accepted; Spike 5 passed on clean Windows 11 VM 2026-12-19 (toolchain pinned: llvm-mingw 20261215 ucrt x86_64; x64 toolchain+exe run under Windows x64 emulation on Arm64 VM; native x64 re-check remains Phase 9 gate) |
| D-009 | **PC Adaptation Layer** (IDs A1–A12): offline services, no IAP store, no ads/telemetry, PC controls, local saves, window/display/input adaptations; no unprompted gameplay balance changes | **Locked scope** | Details in §5.7 |
| D-010 | **Fingerprint registry:** every supported executable build has a fingerprint + adaptation/hook manifest; unknown builds are rejected in normal mode | **Locked** | Hooks depend on exact VAs/layout |
| D-011 | **Verification backends:** shared ISA semantics → (a) C lifter, (b) slow reference interpreter; Unicorn/QEMU used as independent oracles; no original iOS device available | **Locked** | Catch lifter bugs via first-divergence reports |
| D-012 | **Audio/video backend:** miniaudio 0.11.26 (MIT-0/public domain) + WASAPI shared playback + custom float mixer + audio-driven A/V clock; video/audio decode via Media Foundation Source Reader (H.264/AAC→RGB32/PCM16), FFmpeg LGPL fallback only if Phase 6 codec probe requires | **Locked** | ADR-0004 Spike 6 passed 2026-12-19 on clean Windows VM (WAV/MP3 decode+mix+WASAPI stream; H.264/AAC MP4 decode) |

---

## 3. Current Status Snapshot

### 3.1 Completed

- Full project planning (clean-room, phases 0–9, milestones, risk register, agent protocol, Builder UX, PC adaptation framework).
- Resolved planning questions:
  1. Local input IPA located in the user's MicroSD downloads folder; executable is unencrypted.
  2. User requires a public-facing, every-player-can-play result; selected **Local AOT Builder**.
  3. User has a Windows PC (primary target) and this Mac (development host); no iOS device.
  4. User has REA and Ghidra available for Phase 1 reverse engineering.
- Phase 0 **read-only triage evidence** captured via in-memory ZIP/Mach-O parsing on 2026-12-18 (see §4).
- Architecture decisions D-001 through D-011 recorded.
- Phase 0 hygiene complete: git repository initialized on `main`; root `.gitignore` verified; `scripts/check_clean_room.py` implemented (worktree/staged/history/release scans, allowlist, size cap, binary sniffing) with 8 synthetic self-tests passing; tracked `.githooks/pre-commit` configured via `core.hooksPath=.githooks`; commit-safe `docs/PHASE0_REPORT.md` and `docs/dev/CLEAN_ROOM.md`; local-only notes under ignored `local_inputs/triage/`.
- Phase 1 (NA-04 complete; NA-05–08 partial): original manifest extractor/import classifier/hazard census/g4 parser scripts (`scripts/phase1_manifest.py`, `scripts/phase1_imports.py`, `scripts/phase1_hazards.py`, `scripts/phase1_g4_census.py`) with 11 synthetic tests (`tests/test_phase1_tools.py`); all 1,138 imports classified (0 unknown); executable/code-section fingerprints and 48,585 function starts recorded; 898 static initializers; 896 symbol stubs reconciled (800 imports + 96 in-binary export PIC stubs); corrected Thumb/ARM hazard census; boot-to-animation seam mapped; `Voxarch2` 13-archive/13,086-entry census with duplicate directory copies, exact payload tiling, and 29 content classes recorded; commit-safe `docs/PHASE1_FINDINGS.md` and `docs/STUB_REGISTRY.md` written. Local ignored manifests/disassembly under `local_inputs/manifests/` and `local_inputs/analysis/`.
- **Phase 1 closeout (2026-12-18):** first-frame `Present:` dispatch corrected + mapped (§4.4); `-[GameDelegate drawView:]` state machine annotated (§4.5); dynamic-service (`NSClassFromString`) census (§5.1b); input + social/network SDK surfaces (§5.1c); GLES shader/texture-format census + Havok 2012.1.x evidence (§5.2); `Voxarch2` `flag=1` codec characterized; A1–A12 adaptation hooks refined (§5.3). All §5.5 exit criteria met → **Phase 1 complete**.
- **Phase 2 complete (2026-12-19):** all six ADRs written/accepted (`docs/ADR/ADR-0001..0006`); Spikes 1–6 passed: ABI probe (`tests/abi/`), lifter micro-spike + VFP scalar FP (`lifter/`, `tests/lift/`), SJLJ model (`runtime/sjlj.py`), ANGLE→D3D11 + PVRTC1 4bpp decode/upload (`runtime/pvrtc.py`, `tests/gfx/`), clean-VM builder toolchain fixtures (`tests/builder/spike5/`), audio/video (`runtime/avclock.py`, `tests/av/`); D-007/D-008/D-012 locked; 94 synthetic tests passing (host plus VM spike runs).
- **Phase 3 slice 1 (2026-12-19, NA-10):** CMake build + presets (`CMakeLists.txt`, `CMakePresets.json`) for the strict-FP C runtime core (`runtime/c/qs_runtime.[ch]`, `qs_crash.[ch]`, `qs-symbolize`) with CTest (`tests/c/test_runtime.c`); Python CLI tools (`tools/qs_ipa.py`, `tools/qs_lift.py`, `tools/qs_diff.py`, `tools/qs_run.py` skeleton, `tools/qs_build.py`); Builder backend MVP (`tools/qs_builder/`: strict IPA validation + fingerprint registry, error taxonomy, truth-only NDJSON events, synthetic Mach-O analysis + function manifest, sharded codegen with VA map, parallel compile with cache/resume, cancel, link); synthetic E2E (`tests/builder/fixture.py`, `tests/builder/test_builder_mvp.py`) producing a local exe whose output matches the reference interpreter and symbolizing a guest PC.

### 3.2 In progress

- **NA-10 Phase 3 scaffolding** — slice 1 complete (see §11); remaining: Cargo workspace, CI workflow, native x64/Windows validation, real-binary manifest run.
- Remaining Phase 1 sub-items deferred per plan: exact first-frame present `blx` (Phase 4), `Voxarch2` `flag=1` algorithm + inner payload layouts + GLES runtime-format reachability (Phase 6), input touch→action mapping (Phase 6).

### 3.3 Not started

- Phases 4–9 and milestones M1–M9.
- Phase 3 remainder: Cargo workspace for Rust tooling, CI workflow, Tauri GUI, full runtime launcher (`qs-run`).
- No game runtime/host implementation yet; current artifacts are the Phase 2 ADRs/models/fixture plus the Phase 3 scaffold (C runtime core, CLI tools, builder backend MVP).

### 3.4 Milestone status

| Milestone | Meaning | Status |
|---|---|---|
| M0 | Clean workspace, hygiene gate, Phase 0 Go/No-Go evidence | **Complete** — git hygiene, leak scanner + tests, hook, Phase 0 report; Go for Path B |
| M1 | Original `main` entered with valid guest `argc/argv/envp` | Not started |
| M2 | All 898 static initializers / `__mod_init_func` complete | Not started |
| M3 | ObjC bootstrap; launch/root view/engine init callback returns | Not started |
| M4 | First game asset file opened/read successfully | Not started |
| M5 | GLES context created; original code renders and swaps first frame | Not started |
| M6 | Boot logos/splash display and transition cleanly | Not started |
| M7 | Interactive menu with audio, input, settings, pause/resume | Not started |
| M8 | Free-roam playable: character, camera, vehicles, streaming | Not started |
| M9 | First mission start-to-finish + clean save/reload across restart | Not started |

---

## 4. Verified Phase 0 Triage Evidence

> **Method:** read-only, in-memory inspection of the local IPA ZIP and Mach-O headers/sections/symbol table using Python (`zipfile`, `struct`, `plistlib`). Nothing was extracted into the workspace. Not yet independently re-verified in Ghidra/REA. These are the only confirmed game facts; update this section as Phase 1 confirms more.

### 4.1 Input and bundle

| Fact | Verified value |
|---|---|
| Local input location | User's MicroSD downloads folder (do not commit the file or hardcode machine-specific paths in code) |
| IPA size | `1,363,168,226` bytes |
| IPA SHA-256 | `165a1266fe65406fc0aca18d0a07d0937029bc0caaa51185e8c1fc9a4bf08e9a` |
| App bundle | `Payload/gangstar4.app` |
| Bundle ID | `com.gameloft.gangstar4` |
| Name / display name | `gangstar4` / `gangstar4` |
| Version / build | `CFBundleShortVersionString = 1.6.1`, `CFBundleVersion = 1.6.1` |
| Platform | `iPhoneOS`, `MinimumOSVersion 6.0`, linked SDK 8.0 |
| Device family | `[1, 2]` (iPhone/iPad) |
| Orientations | Portrait, LandscapeLeft, LandscapeRight |
| Main executable | `Payload/gangstar4.app/gangstar4`, `16,467,696` bytes |
| Plugin | `Payload/gangstar4.app/PlugIns/TodayExtension.appex` exists with its own `SC_Info`; **out of scope** for PC game runtime |
| Unpacked main-app files | 67 files under `gangstar4.app` excluding `PlugIns`, ≈`2.133 GB` uncompressed |

### 4.2 Executable / Mach-O facts

| Fact | Verified value |
|---|---|
| Format | Thin Mach-O 32-bit (not a fat binary) |
| CPU | `cputype 12` (ARM), `cpusubtype 9` = **ARMv7**; no arm64 slice |
| FairPlay | `LC_ENCRYPTION_INFO` present; `cryptoff=16384`, `cryptsize=14893056`, **`cryptid = 0`** |
| Load commands / sections | 49 load commands; 30 sections |
| Entry point | `LC_MAIN entryoff = 0xbd4fed`; `__TEXT` vmaddr = `0x4000` |
| Segments | `__PAGEZERO`, `__TEXT` (`vm 0x4000`, size `0xe38000`), `__DATA` (`vm 0xe3c000`, size `0x108000`), `__LINKEDIT` (`vm 0xf44000`, size `0xcd000`) |
| Linked dylibs | 32 total: 27 frameworks + 5 libraries |
| Frameworks | iAd, GameController, Accounts, AdSupport, AVFoundation, OpenGLES, CoreLocation, MessageUI, CoreTelephony, SystemConfiguration, Social, UIKit, QuartzCore, MediaPlayer, CoreGraphics, OpenAL, AudioToolbox, AddressBook, AddressBookUI, Foundation, GameKit, StoreKit, CoreMotion, Security, MobileCoreServices, CFNetwork, CoreFoundation |
| Libraries | `libSystem.B`, `libsqlite3`, `libxml2.2`, `libobjc.A`, **`libstdc++.6`** |
| Embedded frameworks/dylibs | None observed in main app |
| Symbol table | 1,850 symbols: 1,138 undefined external imports, 711 defined external symbols, 1 local symbol |
| ObjC metadata | `__objc_classlist` = **208 classes**; `__objc_nlclslist` = 2; `__objc_catlist` = 8 categories; `__objc_protolist` = 58 protocols |
| ObjC runtime imports | 28 total; includes `objc_msgSend`, `objc_msgSendSuper2`, **`objc_msgSend_stret`**, `objc_getProperty`, `objc_setProperty`, `objc_setProperty_nonatomic`; no `objc_msgSend_fpret` observed |
| ObjC metadata sizes | `__objc_selrefs` = `0x345c` bytes; `__objc_classrefs` = `0x4f0` bytes; `__objc_superrefs` = `0x288` bytes; `__objc_ivar` = `0x11f4` bytes |
| Static initializers | `__mod_init_func` size `0xe08` = **898 entries** |
| C++ exceptions | `__gcc_except_tab` = `0x3a390` bytes (≈238 KB); 9 exception-related imports: `__Unwind_SjLj_Register`, `__Unwind_SjLj_Resume`, `__Unwind_SjLj_Unregister`, `__cxa_allocate_exception`, `__cxa_begin_catch`, `__cxa_end_catch`, `__cxa_throw`, `objc_exception_throw`, `objc_exception_rethrow` → **SJLJ model** |
| Physics middleware | **Havok confirmed embedded**: 571 defined symbols in `hk*` namespaces (e.g. `hkp*`, RTTI/typeinfo); exact Havok version unknown |
| Graphics imports | 123 undefined imports with `gl*` prefix (OpenGL ES surface); exact ES version/extensions still to verify |
| Threading imports | 32 `pthread*` imports; 8 `dispatch*` imports |
| GL/Foundation-ish imports | 79 symbols starting `NS`/`CF`; other UIKit/QuartzCore symbols also exist and must be classified |
| Assets | 13 `.g4` files totaling ≈2.11 GB; all begin with magic **`Voxarch2`** and format value `2`. Largest: `raw_data.g4` 686.2 MB, `city_textures_osx.g4` 344.5 MB, `sounds.g4` 295.2 MB, `city_high.g4` 292.3 MB, `textures_osx.g4` 195.7 MB |

### 4.3 Immediate consequences

- **Phase 0 Go/No-Go:** GO for PATH B analysis; encryption hard gate **passed** (`cryptid == 0`). No arm64 path; Apple ARM64 variadic ABI risk is retired.
- **Highest new technical risks:** SJLJ exception lifting across generated frames; `libstdc++.6` ABI surface; 898 static initializers; Havok FP/FTZ parity; 32-bit guest addressing; 1,138-import shim surface.
- **Public distribution consequence:** a precompiled static-lift executable cannot be shipped; hence the Local AOT Builder (D-002).
- **No reference device:** verification depends on lifted-vs-interpreter and Unicorn/QEMU differential testing, plus targeted hardware-free ABI/FP tests. Visual parity cannot be compared against original iOS hardware.
- **Linked GameController framework:** may provide a native controller path; actual usage must be verified before choosing between GameController shim and synthesized touch input.
- **Linked OpenAL/SDL note:** framework linkage is not proof of usage; API-level import/trace census is a Phase 1 task.
- **TodayExtension** is out of scope; do not spend runtime work on `SC_Info`/extension components.

### 4.4 Phase 1 confirmation addendum (2026-12-18)

> Phase 1 re-verified the Mach-O/bundle facts using original Python parsers and
> REA/Hopper read-only procedure inspection (Ghidra unavailable on this host).
> Full commit-safe findings: `docs/PHASE1_FINDINGS.md`; import stub registry:
> `docs/STUB_REGISTRY.md`. Local ignored manifests remain under
> `local_inputs/manifests/` and disassembly under `local_inputs/analysis/`.

| Phase 1 verified fact | Value |
|---|---|
| Executable SHA-256 | `071dc23adfa06b55371dd689da74a6f5b80279e0dbc4b32cf985e732c4ef9d50` |
| Code-section fingerprint SHA-256 | `d5df10efa664582624b6da2fcf91ebad0b6c6942e21a6f1b93edba406d4cfec2` |
| Entry VA | `LC_MAIN 0xbd4fed` → `0xbd8fed` Thumb (code `0xbd8fec`); `main` at `0xbd8e10` |
| Function starts | 48,585 = 48,503 Thumb + 82 ARM; ARM in two clusters (`0x555d00..0x556c01`, `0xb51000..0xb52ef5`), 11,766 B, 12 unique procedures via Hopper |
| Stub/pointer/bind counts | 896 `__picsymbolstub4` (800 undefined imports + 96 PIC stubs to in-binary defined exports); 338 imports without stubs; 1,214 pointer slots; 8,628 bind records (6,980 bind / 793 lazy / 855 weak); 112,364 rebase records |
| Import classification | 1,138 / 1,138 classified (0 unknown); 791 with static call sites / 124,022 sites; 431 weak; 25/32 dylibs reference imports (7 zero-import dylibs listed in `docs/PHASE1_FINDINGS.md` §1) |
| ObjC runtime imports | 36 by libobjc ordinal (Phase 0's 28 = strict runtime functions; addendum includes class/meta/var refs); 30 called. `objc_msgSend` 15,765 sites; `objc_msgSendSuper2` 240; `objc_msgSend_stret` 249; no `objc_msgSend_fpret` import |
| ObjC metadata | 208 classes, 8 categories (resolved to host classes), 58 protocols, 3,351 selector refs, 316 class refs, 162 super refs; 3,532 instance + 604 class methods, 22 category + 311 protocol methods; 1,149 ivars, 858 properties |
| Hazard census (Thumb-only, ARM excluded) | 4,766,070 instructions; 39,580 data-in-code bytes; 46,926 IT blocks; 22,935 PC-relative operands; 257,935 SIMD/FP; 8,175 FP-control refs; 7,151 `tbb`/`tbh`; 53,952 register-indirect branches; 36,333 `ldrex`/36,333 `strex` (+1 each `b` form); 74,078 `dmb`; 94 `bkpt`; 0 `svc`/`mrs`/`msr`/`mcr`/`cps`/`udf` |
| ARM cluster census (Hopper) | 2,941 instruction VAs; 1,573 SIMD/FP; 7 register-indirect branches; 0 IT/PC-relative/FP-control/exclusive/barrier/system instructions |
| Selected exception/atomic sites | `__Unwind_SjLj_*` 6,394/6,371/6,397; `__cxa_atexit` 1,859; `__cxa_guard_acquire` 670; `__cxa_begin_catch` 517; `__cxa_end_catch` 516; `__cxa_rethrow` 513; `__cxa_throw` 3; `longjmp` 52; `setjmp` 23 |
| Boot seam | `0xbd8fed` → `main` `0xbd8e10` → `GameDelegate didFinishLaunching` `0xb770` → `AppDelegate` `0xbf4e3c` → engine alloc `0x2b9b0`/ctor `0x23ed4` (vtable `0xe40538`) → `0xbd9364` → slot +0x14 `0x2a8bc` → `InitView:infos:` `0xbf4b04` → `createMainWindow` `0xbf61c0` → `startAnimation` `0xbf55c8` → mode dispatch (CADisplayLink / NSTimer / update thread `0xbf807c`) → engine slot +0x28 `0x276f4`; `Prepare:` `0xbf5c0c`; `GenericGLView` prepare/present `0xbf8e2c`/`0xbf8e78` |
| GL probes | `0xbf814c` checks `GL_OES_stencil1/4/8`, `GL_OES_packed_depth_stencil`, `GL_OES_depth24/32`, `GL_APPLE_framebuffer_multisample`, `GL_EXT_discard_framebuffer`; GLES 128 imports / 120 called |
| Audio/services static usage | AudioToolbox/AudioSession/AudioUnit 12/12 called; MediaPlayer 10 imports/0 calls; AVFoundation/OpenAL unreferenced. Services: AddressBook 8 called; StoreKit/GameKit/iAd/AdSupport/MessageUI/AddressBookUI 0 calls; input_motion 4 weak imports/0 calls |
| Bundle constraints | `UIRequiredDeviceCapabilities = [gamekit, gyroscope, armv7, opengles-2]`; `MinimumOSVersion 6.0`; `UIApplicationExitsOnSuspend = YES`; orientations Portrait + Landscape L/R |
| `mUpdateMode` resolved | Active = **4**, written by `0x2a8bc` → `CreationSettings[0x18]`, copied by `0xbf4b04` into self+0x20; `startAnimation` `tbb` switch maps modes 1..4 = CADisplayLink `drawView:` / NSTimer `drawView:` / NSThread `cocoaThread:` / NSTimer one-shot `drawViewEventPump:` |
| First-frame `present` dispatch (corrected) | `0xbdd754` is a C++ vtable thunk → `objc_msgSend(AppDelegate, @selector("Present:"))` = `+[AppDelegate Present:]` (`0xbf4888`); real impl is `-[AppDelegate Present:]` (`0xbf5c5c`). Thunk IMP `0xbdd755` stored at vtable slot **VA `0xeea2b4`** (offset `0x2c` of vtable `0xeea288`), *not* `0xee62b4` (that VA holds `0xac735d`; prior note conflated VA↔file offset, slide `0x4000`). Vtable `0xeea288` belongs to singleton at global `0xf04f48` (alloc `0xbd8f00` from `main` `0xbd8e8a`; base ctor `0xbdb518` vtable `0xeea298`; re-vtabled `0xeea288`; getter `0xbd917c`). `Present:` has no direct call site; `Prepare:` thunk `0xbda418` is called directly (update loop `0xbf809e`) |
| Unresolved boot details | Exact first-frame present `blx` (`vtable[+0x2c]` on the `0xf04f48` object — 671 static `0x2c` sites, needs Phase-4 runtime trace); `GameDelegate drawView:` (`0xa88c`) first-frame branch; shutdown/input/audio callbacks |
| Havok | 571 `hk*` namespace symbols; compatibility version strings for `3.0.0`/`3.1.0`/`7.0.0` present; exact active version/boundary unresolved |
| Voxarch2 | Format 2 layout mapped: 128-byte header, two identical `36*count` directory copies, NUL name table, absolute-offset payloads tiling EOF; 13 archives / 13,086 entries / 2,110,225,824 bytes; 29 content classes (4,373 `.tga`, 5,353 `.mpc`, 1,564 `.bdae`); flag=1 stream codec still unknown |

---

## 5. Full Technical Plan

### 5.1 Architecture overview

```text
Player-owned local files (never in git / never redistributed)
  v1.6.1 IPA (thin ARMv7, cryptid=0)
        │
        ▼
Quarkstar Builder (Rust job engine + desktop UI)
  validate bundle/fingerprint/cryptid → unpack assets locally → deterministic lift
        │                                                    │
        │ generated C shards (local ignored build dir)       │ .g4 assets / unpacked bundle
        ▼                                                    ▼
bundled Clang/LLD toolchain ──► QuarkstarGame.exe (local only, linked with:)
        │
        ├── QsRuntime: Mach-O loader, GuestAddr32 4 GiB arena, ObjC runtime, SJLJ manager, import bridges
        ├── QsShims: Darwin/POSIX, GCD, Foundation/UIKit, GLES→ANGLE→D3D11, audio/video, offline services
        ├── QsAdaptations: PC policy hooks (A1–A12) keyed to binary fingerprint + guest VA
        └── QsHost: SDL window/input, audio device, config, saves, trace/crash reporting
```

**Runtime guest execution:** lifted functions `void qs_fn_<VA>(QsCpu*)`; guest registers/stack/memory carry all guest state. Direct branches/calls compile to C control flow; indirect calls go through a VA dispatch table; unresolved targets fall back to the reference interpreter and are logged. Host bridges read/write guest state explicitly.

### 5.2 Core invariants

- Guest addresses are always `uint32_t`/`GuestAddr32`; arithmetic wraps mod 2^32; host pointers never stored in guest structures.
- Generated code is compiled without fast-math, FMA contraction, or host exception dependence.
- Guest SJLJ exception semantics are handled by a dedicated manager, never by raw host C++ unwinding through lifted frames.
- Every external import is in `STUB_REGISTRY` with status (`implemented`, `partial`, `no-op`, `needs-real-impl`); silent fallbacks are forbidden.
- No game-derived data enters tracked files, tests, logs committed to git, or builder artifacts.

### 5.3 Milestones and effort

| Milestone | Evidence | Main phase |
|---|---|---|
| M0 | Git hygiene, leak scanner, Go/No-Go report | 0 |
| M1 | Original `main` entered with valid `argc/argv/envp` | 4 |
| M2 | 898 static initializers / `__mod_init_func` complete | 4 |
| M3 | ObjC bootstrap; launch/root view/engine init callback returns | 4–5 |
| M4 | First game asset file read through guest VFS | 4–5 |
| M5 | GLES context via ANGLE; original code renders and swaps first frame | 4–6 |
| M6 | Boot logos/splash display and transition | 6 |
| M7 | Main menu with audio/input/settings/pause | 5–6 |
| M8 | Free-roam playable: character, camera, vehicles, streaming | 6–7 |
| M9 | First mission start-to-finish + save/reload across restart | 7 |

**Rough effort (planning ranges, revise after Phase 1):** overall XL, roughly 45–80+ person-months for Path B; 10–18 months with a small experienced team. Added workstreams: Builder product 3–6 person-weeks, PC adaptation/input layer 3–6 weeks, bundled toolchain 2–4 weeks. These are estimates, not commitments.

---

### 5.4 Phase 0 — Hygiene, Legal Boundary & IPA Triage

**Status:** **Complete** (2026-12-18) — triage §4 captured read-only; git init + root `.gitignore`; `scripts/check_clean_room.py` + synthetic self-tests + pre-commit hook; `docs/PHASE0_REPORT.md`; local notes under ignored `local_inputs/triage/`.

**Remaining tasks**

1. Initialize git in the workspace (or confirm the chosen repo root).
2. Create `.gitignore` for `local_inputs/`, `local_run/`, `build/`, generated artifacts, Ghidra projects, compiler logs, and OS junk.
3. Implement `scripts/check_clean_room.py` with a tracked-file extension allowlist, binary/MIME sniffing, size cap, generated-file pattern rejection, and release/history scans. Wire into pre-commit and CI when CI exists.
4. Create local `local_inputs/triage/` only after ignore verification; store the full local Phase 0 report (sensitive details) there, and keep §4 as the commit-safe summary.
5. Record Gate M0 complete in this file.

**Verification**

```bash
git check-ignore -v local_inputs local_run build
python3 scripts/check_clean_room.py --staged
git status --short
```

**Exit criteria:** ignore rules verified; leak scanner passes and rejects an intentional synthetic violation; no game data tracked; report summary recorded.

---

### 5.5 Phase 1 — Reverse Engineering & Boundary Mapping

**Inputs:** Phase 0 triage; authorized local unencrypted slice; REA + Ghidra; local manifest directory under `local_inputs/manifests/` (gitignored).

**Tasks**

1. Import the slice into a local Ghidra project under `local_inputs/ghidra/`; record tool versions and analysis settings.
2. Export reproducible local manifests via original scripts under `ghidra/scripts/`:
   - segments, sections, entry point, functions, basic blocks, CFG stats;
   - imports/exports, synthetic stubs, relocations, indirect branches, jump tables, candidates for unresolved dispatch;
   - C++ RTTI/vtables, exception tables, SJLJ register call sites;
   - ObjC classes (208), metaclasses, categories (8), protocols (58), selectors, IMPs; verify against independent Mach-O parser counts.
3. Trace the boot-to-frame seam from `LC_MAIN` entry:
   `main → UIApplicationMain → app delegate → didFinishLaunching/root view → GL view/EAGLContext/CADisplayLink → engine init → tick → render → input → audio → pause/resume → shutdown`.
4. Freeze and classify **all 1,138 imports** by category: libc/Darwin, pthread/GCD, ObjC runtime, Foundation/CoreFoundation, UIKit/QuartzCore/CoreGraphics, GLES/EGL, audio/video, physics/engine internal, services (IAP/GameKit/ads/social/location), unknown. Mark each with owner/phase and whether reached on boot path.
5. Run the **instruction/hazard census**:
   - ARM vs Thumb mix; Thumb-2 IT blocks; PC-relative loads; switch tables; ARM/Thumb interworking;
   - VFP/NEON instruction families, FPSCR writes, denormal/FTZ behavior; `libm` calls;
   - atomics: `LDREX/STREX`, `LDREXD/STREXD`, `DMB/DSB/ISB`, LSE if absent;
   - `svc`, `mrs/msr`/system registers, barriers, unaligned behavior, `setjmp`/`longjmp`;
   - all SJLJ `__Unwind_SjLj_*` callers and `__cxa_throw`/`objc_exception_throw` flow; C++ exception-heavy ranges;
   - `__mod_init_func` (898) ordering and dependencies; TLS/TLV use;
   - `mprotect`/JIT/self-modifying code indicators.
6. Run the **middleware and feature usage census**:
   - Havok version evidence from RTTI/vtables/strings (local only); integration boundaries;
   - GLES version/profile, extensions queried, shader versions; texture compression formats actually referenced (PVRTC/ETC/etc.);
   - audio API usage (OpenAL vs AudioToolbox/AudioUnit/AVFoundation/MediaPlayer), codecs/streaming;
   - StoreKit product identifiers/gating (for A1), Game Center (A2), ads/analytics/social (A3), reachability/network (A4), GameController native use (A5), external links (A10);
   - `Voxarch2` archive index/structure and content-type census (inspection only; runtime relies on original game reader).
7. Create the initial adaptation hook candidates list with candidate VAs, confirming each only after trace/evidence.
8. Identify and record the **supported executable fingerprint(s)** (full executable SHA-256 + relevant code-section hashes).

**Deliverables:** local manifests/REA reports; commit-safe `docs/PHASE1_FINDINGS.md` (counts, facts, VAs only as needed, no strings/assets); seam diagram; import classification; hazard census; middleware/feature usage tables; updated §14 Unknowns; adaptation hook candidate list.

**Verification**

```bash
"$GHIDRA_HOME/support/analyzeHeadless" local_inputs/ghidra Quarkstar \
  -import "$LOCAL_BIN" -scriptPath ghidra/scripts \
  -postScript QsExportAll.java local_inputs/manifests
```

Cross-check Ghidra counts with the independent Mach-O parser; hand-verify representative call-graph edges and all boot-seam handoffs before trusting automation.

**Exit criteria:** every import classified; `main→first frame` seam traced with VAs; ARM/Thumb/VFP/NEON/SJLJ census complete; middleware and feature usage confirmed or explicitly unknown with probe; no unreviewed critical hazard; adaptation hook candidates recorded.

---

### 5.6 Phase 2 — ADRs and Decisive Spikes

**Tasks / ADRs to write**

- `ADR-0001`: Path B lifter architecture + interpreter fallback + expression of translation units.
- `ADR-0002`: Local AOT Builder: stack (Tauri candidate), job model, toolchain bundling (Clang/LLD + sysroot), license review, fingerprint registry.
- `ADR-0003`: ABI, guest memory, and exception model (AAPCS32 bridge, `objc_msgSend_stret`, struct returns/HFA, stack alignment; SJLJ manager; `libstdc++.6` shims).
- `ADR-0004`: Graphics/audio host stack (ANGLE→D3D11, SDL, audio backend, video decode) and texture transcode strategy.
- `ADR-0005`: PC Adaptation policy (IAP entitlement semantics, Game Center/ads/network, input architecture).
- `ADR-0006`: Testing oracles (reference interpreter, Unicorn, optional QEMU) and deterministic runtime controls.

**Spikes (time-box each; stop and re-plan if failed)**

1. **ABI probe:** compiler-generated A32 fixtures to verify fixed/variadic arguments, alignment, 64-bit splitting, struct returns, HFA, `objc_msgSend_stret`; build guest↔host bridge tests using `QsCpu` state.
2. **Lifter micro-spike:** lift a small representative set (arithmetic/flags, loads/stores, branches, indirect call, VFP/NEON sample) to C; compare bit-exact against interpreter and Unicorn.
3. **SJLJ spike:** synthetic ARMv7-ish guest control flow with `setjmp`/`__cxa_throw`-style register/resume/landing pad emulated in the guest-state runtime; prove unwind/restore behavior.
4. **Graphics spike:** ANGLE D3D11 window + GLES context + synthetic shaders + synthetic PVRTC texture decode/upload; render to FBO and default framebuffer.
5. **Builder toolchain spike:** bundled Clang/LLD compiles generated C shards + prebuilt runtime library into a standalone exe on a clean Windows VM with no dev tools; verify licenses.
6. **Audio/video spike:** selected host audio path, mix/stream/decode synthetic fixtures, A/V clock; decide video decoder dependency.

**Exit criteria:** all ADRs accepted with evidence; spikes pass or trigger explicit pivot; provisional decisions (D-007, D-008) become locked; ABI conformance tests committed under `tests/abi/`; unresolved unknowns have probes.

---

### 5.7 Phase 3 — Repository, Build System & Builder Tooling

**Tasks**

1. Create repository layout (§6), CMake + Ninja presets (Windows x64 primary; macOS/Linux dev), Cargo workspace for Rust tooling, strict FP flags, warnings policy.
2. Implement core CLI tools early: `qs-ipa` (inspect/validate/unpack locally), `qs-lift` (manifest/codegen), `qs-diff` (differential runner), `qs-run` (runtime launch/trace); all game-derived output goes to ignored build/data dirs.
3. Implement sharded codegen pipeline:
   `binary → function manifest → reachable lift units → C shards (~100–250 functions, tuned) → parallel compile → link precompiled runtime/shims/host → local exe`.
4. Implement traceability: VA annotations per generated function; build manifest mapping shard/host symbol → guest VA; crash symbolizer; structured log channels (`loader`, `imports`, `objc`, `fs`, `threads`, `gl`, `shader`, `audio`, `input`, `save`, `builder`).
5. Configure flags/config: data dir, trace channels, deterministic/test mode, GL debug, import fault injection, render capture.
6. Builder backend MVP (CLI-first): validation + fingerprint registry, local workspace layout, job state machine, event stream (stage/status/counts/logs), error taxonomy, cancel/resume/cache keys. GUI comes after Phase 2 stack ADR; no fake progress.
7. CI: build/test/lint, leak scan, synthetic end-to-end build fixture. Do not run proprietary inputs in CI.

**Verification**

```bash
cmake --preset dev-win-x64 && cmake --build --preset dev-win-x64
ctest --test-dir build/dev-win-x64 --output-on-failure
cargo test --workspace
python3 scripts/check_clean_room.py --staged
```

**Exit criteria:** clean clone builds; tests pass; manifest-driven codegen works on synthetic binaries; crash handler maps a demo PC back to a synthetic guest VA; builder CLI validates synthetic fixture, emits real progress events, and produces a local exe.

---

### 5.8 Phase 4 — Lifter, Loader & First-Boot Bring-Up

**Lifter / CPU model tasks**

1. Shared ISA semantics layer + reference interpreter (oracle/fallback); C emitter. Support only instruction families actually present, prioritized by reachable-opcode frequency; trap unsupported opcodes with guest VA + thread state.
2. Implement ARMv7-A + Thumb/Thumb-2 decode with correct PC pipeline offsets, IT blocks, conditional execution, ARM/Thumb interworking, unaligned accesses, barriers.
3. Explicit flag semantics (N/Z/C/V) without relying on host flags; helper functions first, fuse only when differential tests prove equivalence.
4. VFP/NEON lowering via portable intrinsics + exact scalar/saturating helpers; FPCR/FPSCR↔MXCSR mapping for rounding, FZ, DN; strict NaN handling; test vectors for every implemented family.
5. Atomics: guest exclusive monitor (reservation granule per guest thread/hart) for `LDREX/STREX` loops; C++ atomics for actual atomic memory; barriers mapped appropriately.
6. SJLJ exception manager: intercept `__Unwind_SjLj_Register/Resume/Unregister`, restore guest state to landing pads; ensure generated C frames do not use host exceptions; `longjmp`/`setjmp` guest shims consistent with manager.
7. Direct calls/branches in C; indirect branch dispatcher keyed by VA; interpreter fallback for uncovered/unresolved targets; call stack/guest frame bookkeeping for debugger/watchdog.

**Loader / runtime tasks**

1. Parse fat/thin Mach-O, map segments into 4 GiB guest arena (`__TEXT`, `__DATA`, etc.) with permissions; zero-fill/guest BSS equivalent; guest stack/heap allocators.
2. Apply rebase/bind fixups (formats per Phase 1); build import stub table; resolve data imports (ObjC class refs, selrefs, cfstrings, constants) correctly.
3. Register ObjC metadata: classes (208), metaclasses, categories, protocols, selectors, ivars; synthetic guest classes for host-implemented Foundation/UIKit; validate `+load`/class-init ordering.
4. Run `__mod_init_func` (898) in verified dyld order; support TLS/TLV and thread registration; then call guest entry.
5. Import bridge library: typed thunks for reached imports; fallback generic capture/stub that logs and traps for unknown signatures—never guesses.
6. Memory protection/VFS basics: guest `mmap`/`mprotect` guard behavior, guest null page guard, stack growth; no host pointers in guest data.

**Bring-up milestone ladder:** M1–M5 per §5.3. Recommended: boot M1–M3 under interpreter first to validate loader and shims, then switch on lifted functions and keep interpreter as fallback.

**Verification**

```bash
ctest --test-dir build/dev-win-x64 -R "loader|decode|flags|fp|neon|sjlj|atomic" --output-on-failure
qs-diff --suite tests/lift/semantics --oracle unicorn --fail-first-divergence
qs-diff --suite tests/lift/semantics --oracle interpreter --fail-first-divergence
qs-run --data-dir local_run/dev --milestone m5 --trace loader,imports,objc,gl
```

**Exit criteria:** M1–M5 pass; every instruction on M1–M5 traces covered; differential tests bit-exact for implemented families; loader passes synthetic Mach-O fixtures and loads the authorized slice; 898 initializers complete; first original-code GL frame swaps with no unexplained error; no critical unresolved import or exception path.

---

### 5.9 Phase 5 — OS, ObjC Runtime, C++ Runtime & Platform Shims

**Rule:** every import from the frozen Phase 1 list is tracked in `docs/STUB_REGISTRY.md` with category, severity/status (`implemented`, `partial`, `no-op`, `needs-real-impl`), behavior, test, and owner. Unimplemented reached imports trap and log.

| Layer | Scope | Requirements |
|---|---|---|
| Darwin / libc / POSIX / Mach | malloc/free, guest `mmap`/`mprotect`, file/stat/dir/descriptor calls, clocks, random, `sysctl` device profile, `pthread`/TLS, `setjmp`/`longjmp`, signals/environment | Guest memory stays inside 4 GiB arena; monotonic vs wall clock separated; pthread maps to host threads with per-thread `QsCpu`; unsupported syscalls log/trap |
| Virtual filesystem | Bundle, Documents, Library, Caches, tmp, preferences, save paths | Read-only bundle + writable per-profile data; **case-insensitive** guest resolution; reject traversal; Windows-safe encoding mapping; explicit collision diagnostics |
| libstdc++.6 / C++ runtime | `__cxa_*`, exception allocation, guards, `operator new/delete`, RTTI helpers, required libstdc++ symbols | Guest-ABI bridge implementations driven by frozen import list; no direct host C++ ABI crossing |
| SJLJ guest exceptions | `__Unwind_SjLj_Register/Resume/Unregister`, `__cxa_throw`, `objc_exception_throw/rethrow` | Restore guest registers/SP/PC to correct landing pad; support nested frames, rethrow, destructors/cleanups; stress tests |
| GCD / RunLoop | dispatch queues (serial/concurrent/main), timers, groups, semaphores, main run loop sources | Main queue pumped by host loop; real worker pool for parity; deterministic single-thread/serial mode for bring-up and tests; deadlock watchdog dumps guest state/lock graph |
| ObjC runtime | guest-resident classes/metaclasses, selectors, method caches, categories, protocols, ivars, associated objects, retain/release/autorelease, `objc_msgSend`, `objc_msgSendSuper2`, **`objc_msgSend_stret`**, blocks | Objects/classes live in guest memory; `+load`/initialize ordering verified; bridge methods lookup; block copy/release/invoke semantics |
| Foundation / CoreFoundation | NSString/CFString encodings, collections, NSData, NSBundle, NSFileManager, NSUserDefaults, NSNotificationCenter, NSTimer, NSThread, NSDate, NSLocale, NSError, plist, NSKeyedArchiver, JSON as used | Guest-visible layouts; UTF-8/UTF-16 correctness; plist/keyed archive roundtrip; CF/NS bridging only where imports require |
| UIKit / lifecycle | UIApplication, UIWindow, UIView, UIViewController, UIScreen, responder chain, UIEvent/UITouch, UIGestureRecognizer, CADisplayLink, orientation, text input, lifecycle notifications | Synthetic touches delivered through real guest responders; dynamic drawable bounds; pause/foreground at verified points; safe-area zero; native text entry overlay |
| Offline services | reachability, URL loading/sockets, GameKit, StoreKit, iAd/AdSupport, Accounts/Social/MessageUI/AddressBook/CoreLocation/CoreTelephony, push | Offline by default; async failure callbacks on correct queues; suppress dead prompts/store UI per adaptation matrix; never block main thread; exact errors verified from headers/traces |

**Verification**

```bash
ctest --test-dir build/dev-win-x64 -R "objc|foundation|fs|gcd|sjlj|libstdcxx|offline|blocks|plist" --output-on-failure
qs-run --data-dir local_run/dev --milestone m4 --trace imports,objc,fs,threads --watchdog-ms 15000
```

**Exit criteria:** no reached import is unimplemented without an approved stub; M3–M4 confirmed; ObjC class/category/block/`stret`/SJLJ synthetic tests pass; path-resolution tests pass across Windows/macOS/Linux; offline startup-path services fail fast without hangs; deadlock diagnostics work.

---

### 5.10 Phase 6 — Graphics, Audio, Video, Input, Saves & PC Adaptations

**Graphics**

1. Map EAGLContext/CAEAGLLayer/renderbuffers to ANGLE EGL/GLES; one current context per thread; shared contexts for loaders.
2. Validate required GLES version/extensions in Phase 2 spike; report a coherent capability/extension set (never advertise unsupported PVRTC without decode path).
3. Pass guest GLSL ES to ANGLE; preflight/log shader compile/link errors; synthetic shader corpus; failing real shaders logged locally only.
4. Texture layer driven by format census: software decode/transcode PVRTC/ETC1/ETC2/etc.; mipmaps, wrapping, alpha, NPOT rules; local cache.
5. State parity tests for FBO/RBO, packed depth-stencil, default framebuffer, viewport/scissor, depth range, culling/winding, blending, `glReadPixels` orientation, MSAA. Use RenderDoc captures locally for diagnosis.
6. Preserve v1.6.1 lighting/HDR aesthetic by default; no enhancements until Phase 8.

**Audio**

- Implement actual API surface found in Phase 1 (AudioToolbox/AudioUnit/AVFoundation/MediaPlayer/OpenAL as applicable) over one host mixer/device layer.
- Decode actual formats with synthetic fixtures; 3D listener/attenuation, streaming, voice limits, pause/ducking; output-clock timing; audio thread never blocks main.
- Acceptance: synthetic audio soak with no underruns; cutscene A/V drift ≤ one frame; sample-state correctness on pause/resume.

**Video**

- Identify actual playback API/codec; decode to GL texture with synchronized audio. Early bring-up may use an explicit logged skip stub; no hardcoded cutscene timings.

**Input and PC adaptations** (details §5.15)

- Host: SDL keyboard/mouse/gamepad, raw mouse, cursor capture/release, text input, focus loss, controller hot-plug.
- Guest: semantic gameplay input hook preferred; UI through real touch/responder synthesis; hide touch-control HUD in gameplay; menu/pointer mapping.
- Implement default bindings, sensitivity/deadzone/Y-invert config, and controller support. Verify GameController framework usage before choosing native shim vs synthetic.
- Apply A1–A12 policy hooks (`adaptations/`) keyed to fingerprint.

**Saves/persistence**

- Per-profile local data dirs; atomic temp+fsync+rename; rotating backups; restore/import/export/reset commands.
- Preserve opaque save formats byte-for-byte; implement only serialization APIs actually imported. Save data never tracked in repo.

**Builder integration**

- End-to-end builder pipeline works with the lifter: validation → unpack → lift → compile → link → launch. UI workstream per §5.14.

**Verification**

```bash
ctest --test-dir build/dev-win-x64 -R "texture|shader|audio|video|input|adaptation|save" --output-on-failure
qs-run --data-dir local_run/dev --milestone m8 --trace gl,shader,audio,input,save,adapt
```

**Exit criteria:** M6–M8 pass; all executed shaders compile without unexplained errors; executed formats decode; controls work on mouse/keyboard and gamepad; 10-minute audio soak clean; saves roundtrip across restarts; A1–A12 checks pass where implemented; builder generates and launches a playable local exe.

---

### 5.11 Phase 7 — Verification, Differential Debugging & QA

**Differential harness**

- Deterministic mode: virtual monotonic clock, fixed date, seeded RNG, scripted input, recorded import responses, optional serialized scheduling.
- Per-function corpus generated locally: compare lifted C vs reference interpreter (and Unicorn for pure cases) on registers, flags, memory writes, external calls. Report first divergent value/instruction/VA with source mapping.
- Guest crash report: guest PC/LR/SP, mapped function/VA, last N imports, thread states, lock graph; watchdog detects stalls/deadlocks in tests.

**Test layers**

- Unit: decoder, flags, integer/FP/NEON edge cases, atomics, SJLJ, synthetic Mach-O loader, path normalization, ObjC/`stret`, plists, texture/audio/video decode, shader fixtures.
- Integration: synthetic guest programs exercising OS/ObjC/Foundation/GL/audio/GCD/adaptation bridges.
- Differential: all implemented instruction families + representative real functions.
- Visual: local-only golden frames (title, menu, HUD, day/night, lighting, transparency, shadows, cutscenes); thresholds + human review. Never commit game captures.
- Performance baseline: p50/p95/p99 frame time, CPU/GPU utilization, allocation/handle growth; optimization only after parity.

**Gameplay matrix**

| ID | Scenario | Pass |
|---|---|---|
| B | Boot, splash, menus, settings, pause/resume, focus loss, resize | No hang/crash; transitions match |
| M | Tutorial + story missions across zones + repeatable activities | Missions complete; checkpoints/objectives fire |
| S | Fast traversal by car/boat/aircraft across map | No permanent missing chunks; no streaming deadlock |
| V | Vehicles, collisions, stunts, ragdolls | Physics stable; no systematic jitter/blow-up |
| C | Combat, aiming, weapons, wanted/police, traffic/pedestrian AI | No script/AI stalls; stable pacing |
| A | SFX concurrency, radio/music switching | No dropout/drift; pause/resume correct |
| P | Save, quit, restart, reload across slots/points | 10/10 intact; corrupt-save backup works |
| O | 2+ hour soak + scripted traversal + Alt-Tab/resize | No crash/deadlock/unbounded leak |
| X | Adaptation matrix A1–A12 + controls/remapping + offline | All checks pass; no dead prompts/store/network hangs |

**Commands**

```bash
qs-diff --suite tests/lift/semantics --corpus local_inputs/corpus --fail-first-divergence
qs-diff --oracle unicorn --corpus local_inputs/corpus/pure --fail-first-divergence
qs-run --replay local_inputs/replays/mission-01.qs --timeout 7200 --trace imports,threads,streaming,fs
ctest --test-dir build/dev-win-x64 --output-on-failure
```

**Exit criteria:** M9 passes; gameplay matrix passes; 2-hour soak clean; no open severity-1/2 parity bug; differential coverage complete for reached instruction families; saves verified; performance baseline recorded; adaptation matrix passes.

---

### 5.12 Phase 8 — Post-Parity Enhancements (Feature-Flagged Only)

All default-off and independently tested; full parity suite must pass with flags off.

- Internal resolution scale, anisotropic filtering, optional AA, crisp HUD/UI scaling.
- Widescreen/ultrawide: aspect-correct projection/FOV, HUD anchors, off-screen culling fixes; each fix flag-guarded.
- Unlocked frame rate **only after timestep audit**: if simulation/physics is fixed-step or tick-coupled, keep original cadence or design/verify a timestep decoupling first.
- Keybinding/controller remapping UI, borderless/windowed modes, graphics options UI.
- PC key-hint overlay replacing reliance on touch tutorial hints; never edit original textures.
- Local achievements/leaderboards (optional; Game Center replacement), if scoped later.
- Builder polish: first-class onboarding, reduced-motion theme, error recovery UX, import/export saves.

---

### 5.13 Phase 9 — Packaging, Documentation & Release Readiness

1. Windows x64 Builder installer/portable package containing only original runtime/tooling, toolchain, notices; no game assets, no lifted code, no prebuilt game exe.
2. Code-sign Builder exe/installer if certificates available; publish unsigned-dev instructions clearly. Locally generated game exe is unsigned and built on the player's machine.
3. `THIRD_PARTY_NOTICES.md`, SBOM, licenses (compiler, ANGLE, SDL, decoders, fonts), reproducible build instructions.
4. User docs: requirements (Windows 10/11 x64, disk, own unencrypted v1.6.1 IPA), builder flow, controls, saves/backups, troubleshooting, known limitations.
5. Developer docs: architecture, build, shims, adaptation hooks, testing, Ghidra workflow, clean-room rules.
6. Automated release checks: clean-clone build/test, leak scan over package and git history, artifact content audit.

**Verification**

```bash
cmake --preset release-win-x64 && cmake --build --preset release-win-x64
ctest --preset release-win-x64 --output-on-failure
cargo test --workspace --release
python3 scripts/check_clean_room.py --release dist/Quarkstar-Builder-win64.zip --history
```

**Exit criteria:** clean-clone build passes; clean Windows VM with no dev tools and offline installs Builder → selects own valid IPA → builds locally → launches → plays → saves; leak scan finds no game data/code in package or history; notices accurate.

---

### 5.14 Quarkstar Builder — Product Specification

**Purpose:** premium, seamless desktop app taking a player from own IPA to playable local exe, with truthful progress and recoverable failures.

**Stack (candidate ADR-0002):** Tauri (Rust backend + system WebView2) + React/TypeScript frontend, offline-only, bundled fonts, no telemetry.

| State | UX |
|---|---|
| Welcome | Original Quarkstar identity; large drop tray and Choose IPA button; drag anywhere; short "processed locally, never uploaded" note; no game logos/art shipped |
| Validating | Card showing file name/size; checks zip, bundle ID/version, thin ARMv7, `cryptid`, executable fingerprint, disk space |
| Unsupported input | Clear, actionable reason and next step; covers wrong game/version, FairPlay `cryptid=1`, unsupported arch, corrupt archive, unknown fingerprint |
| Ready to build | Text metadata, target install path, "Recommended PC setup" summary (no store, offline services, keyboard/mouse + controller, local saves); advanced options collapsed |
| Recompiling | Stage timeline with real progress, active stage explanation, elapsed/ETA only when meaningful, collapsible live log, minimize, cancel-safe, resume on restart |
| Ready | "Ready to play" primary Launch, Open folder, Rebuild/Repair, Remove; later launches show Play immediately |
| Manage | Instances by fingerprint, disk usage, builder/toolchain version, cache rebuild, save retention independent of game removal |

**Recompile stage contract (real progress only):** verify copy → unpack assets (bytes) → analyze + fingerprint (functions) → lift C shards (functions completed/total) → compile shards (jobs/total, worker count) → link/verify exe (indeterminate) → finish. **No fabricated percentages or fake ETA.** One active stage expands; completed/future states distinct.

**Error taxonomy:** unreadable/invalid archive; wrong bundle/version; encrypted executable; unsupported slice; unknown fingerprint; insufficient disk; lift failure at VA/opcode; compiler failure (shard + log); linker failure; antivirus/permission failure; missing/corrupt cached tool. Each shows title, cause, remedy, Copy diagnostics, Retry.

**Visual system:** original "Night Garage" theme — graphite/near-black, ivory text, signal amber accent, tail-light red errors, muted green success. Geist + Geist Mono bundled. Nested machined-shell/double-bezel panels, fine hairlines, fixed low-opacity grain, deep spacing, spring-like stage transitions (transform/opacity only), button-in-button arrow affordance. No game logos, icons, or extracted art. Respect OS reduced motion.

**Accessibility:** full keyboard operation, visible focus, AA contrast, ARIA live progress without spam, color not sole status, 125–200% scaling, usable at narrow window sizes.

**Backend contract**

- Fingerprint registry: supported builds keyed by executable SHA-256 + code-section hashes + adaptation/hook manifest. Unknown v1.6.1 builds rejected in normal mode.
- Inputs: user's own `cryptid == 0` thin ARMv7 v1.6.1 IPA only. No decryption.
- Local layout: `%LOCALAPPDATA%/Quarkstar/instances/<fingerprint>/` for extracted bundle/assets, generated C, objects, logs, local `QuarkstarGame.exe`; durable saves live separately (`.../saves/<profile>/`).
- Cache key: executable fingerprint + builder/lifter/toolchain version + shard hash; completed shard reuse; atomic resume state.
- Preflight disk check computed from IPA size and toolchain/output needs; fail before extraction.
- Security: Rust zip parsing (zip-slip/symlink/size-bomb defenses), argument-array subprocess calls (no shell interpolation), canonical output paths, no elevation, no network.
- Package contains no game data, generated code, or game exe.

**Verification criteria:** synthetic-IPA E2E covers all UI states; fault-injection covers every error class; keyboard/a11y/scale tests; clean Win10/11 VM offline no-dev-tools acceptance; cancel/resume; concurrent-open lock; non-ASCII path; unknown fingerprint rejection; builder package leak scan clean.

---

### 5.15 PC Adaptation Layer — Required Game/Platform Changes

**Mechanism:** `adaptations/` runtime hooks/overlays keyed to supported binary fingerprint + verified guest VA. Never patch original IPA files on disk. Hook only after static evidence/traces; each adaptation has ID, test, owner, and fallback. Gameplay, missions, AI, physics, and economy are preserved unless explicitly listed.

| ID | Area | Default PC behavior | Mechanism / evidence needed |
|---|---|---|---|
| A1 | In-app purchases | No store/payment UI. All non-consumable content shipped in 1.6.1 treated as owned. No fabricated consumable currency | StoreKit shim + skip/hide store flows; audit product IDs/gating from Phase 1/6 traces |
| A2 | Game Center / accounts | No sign-in prompts/overlays; local offline profile; leaderboards/achievements hidden or local later | GameKit shim + hooks for auth/UI presentation |
| A3 | Ads/analytics/social/permissions | No ad requests/banners/tracking; no contact/location/photo prompts; dead ad slots collapse cleanly | iAd/AdSupport/analytics no-ops; banner view zero size; permission shims |
| A4 | Dead online services | Immediate async offline failures; startup never blocks on network | Reachability false, URL/socket shims fail fast, examined offline-login bypass hook if required |
| A5 | Controls/HUD | Mouse+keyboard and controller; touch HUD controls hidden in gameplay while HUD stays; menus via pointer/touch | Prefer semantic input hook at engine input layer; touch injection fallback; trace HUD-visibility flags/state |
| A6 | Display/window/lifecycle | Landscape default, resizable + fullscreen/borderless, no safe-area insets, auto-pause on focus loss, suppress call/notification interruptions | UIKit/screen/orientation shims + host loop |
| A7 | Text input/localization | Native text-entry overlay with IME/paste; original language packs; bundled fallback font | UITextField/UIKeyboard shim, locale/font handling |
| A8 | Saves/profile | Per-profile PC dir, multiple slots, atomic writes, rotating backups, import/export/reset, no cloud | Guest VFS + atomic file shim; original save format preserved |
| A9 | Device identity/time | Stable synthetic device profile; real local time; no hardware IDs | sysctl/UIDevice shims; deterministic clock only in tests |
| A10 | External links/notifications | No push, no rate/review popups, no external app launches by default | UIApplication/NSURL shims + targeted hooks |
| A11 | Timing/physics | Preserve original simulation cadence; clean pause/resume; no unlocked FPS without timestep audit | Host scheduler matching original display-link/tick behavior |
| A12 | Touch tutorials/prompts | Tutorials completable with PC controls; optional unobtrusive key-hint overlay later | Input mapping first; overlay in Phase 8; no texture edits |

**A1 ordering:** inventory StoreKit call sites + product IDs/entitlement checks → disable purchase UI/payment callbacks → grant non-consumable ownership offline → do not mint premium consumable currency → hide or explicitly replace dead ad-reward entries.

**Default control scheme (provisional until actual action inventory is traced):**

| Action | Keyboard + mouse | Gamepad |
|---|---|---|
| Move / steer | `W A S D` | Left stick |
| Look / aim camera | Mouse | Right stick |
| Fire / attack | Left mouse | Right trigger |
| Aim / secondary | Right mouse | Left trigger |
| Sprint / boost | `Shift` | Left bumper or stick click |
| Jump / handbrake | `Space` | `A` / context `X` |
| Interact / enter-exit vehicle | `E` | `Y` |
| Reload / weapon cycle | `R` / `Q` or wheel | `X` / bumpers |
| Map / pause / back | `M` / `Esc` | Start / Back |
| Camera / horn / extra vehicle | `C` / `H` etc. | D-pad / face buttons |

Rules: gameplay captures cursor; `Esc` releases; click recaptures; menus use absolute cursor→touch; controller hot-plug; configurable sensitivity/Y-invert/deadzone; GameController framework used natively if Phase 1 confirms it is functional. Provisional bindings must be revalidated against every real action mapped in Phase 1/6.

**Explicit non-goals:** no balance retuning, mission edits, AI changes, physics rewrites, map changes, or blanket cheat modes unless required by a documented PC blocker.

---

## 6. Repository Layout & Toolchain

```text
Quarkstar/
├─ AGENTS.md                     # this file: plan + progress + agent protocol
├─ CMakeLists.txt, CMakePresets.json
├─ Cargo.toml                    # Rust workspace for tools/builder engine
├─ cmake/                        # strict-FP presets, platform toolchains, sanitizer helpers
├─ docs/
│  ├─ ADR/                       # ADR-0001 … written in Phase 2
│  ├─ PHASE1_FINDINGS.md         # commit-safe aggregate findings (no game dumps)
│  ├─ STUB_REGISTRY.md           # every external import + status/behavior/test/owner
│  └─ dev/                       # build, shim, lifter, Ghidra and harness guides
├─ ghidra/scripts/               # original export/analysis scripts (never projects/manifests)
├─ lifter/                       # ARMv7/Thumb decode, semantics, C emitter, reference interpreter
├─ runtime/                      # Mach-O loader, QsCpu, GuestAddr32 arena, dispatch, SJLJ manager, ObjC runtime, tracing
├─ shims/                        # darwin/, objc/, foundation/, uikit/, gfx/, audio/, video/, services/, cxx/
├─ adaptations/                  # A1–A12 policy hooks/overlays keyed by fingerprint + VA
├─ host/                         # main loop, SDL window/input, audio device, config, crash handler, saves
├─ builder/                      # Builder product: Rust job engine/CLI + desktop UI (stack per ADR-0002)
├─ tools/                        # Rust crates/binaries: qs-ipa, qs-lift, qs-diff, qs-run, validators, leak scanner helpers
├─ tests/
│  ├─ abi/ loader/ lift/ flags/ fp/ neon/ sjlj/ atomics/
│  ├─ objc/ foundation/ shims/ fs/ gcd/ adaptations/
│  ├─ gfx/ shader/ texture/ audio/ video/ input/ save/
│  ├─ builder/                   # synthetic-IPA fixtures + E2E/job/state tests
│  └─ fixtures/                  # hand-built synthetic binaries/assets only
├─ scripts/                      # check_clean_room.py, CI helpers, release audit
├─ local_inputs/                 # GITIGNORED: local IPA copy, extracted bundle, Ghidra DB, manifests, corpus
├─ local_run/                    # GITIGNORED: local game data dirs, profiles, logs, captures, golden frames
└─ build/                        # GITIGNORED: generated C shards, objects, binaries, compiler caches
```

**Toolchain baseline**

- **C/C++:** CMake + Ninja. Windows x64: MSVC or clang-cl; macOS/Linux developer builds: Clang. Strict FP flags in shared presets (`/fp:strict` or `-fno-fast-math -ffp-contract=off -fno-associative-math`); no per-file relaxation without ADR/evidence.
- **Generated code:** C11, compiled with flags that avoid host exception/FP assumptions. Generated output lives only under ignored build/data directories.
- **Rust:** stable toolchain + Cargo workspace; `cargo test`, `cargo clippy -- -D warnings`, `cargo fmt --check` for tools/builder engine.
- **Tests:** `ctest` for C/C++, `cargo test` for Rust; synthetic fixtures only in tracked tests; Unicorn/QEMU as optional dev/test oracles.
- **Player-side build:** Builder bundles a license-reviewed open-source compiler/linker/sysroot so no Visual Studio install is required. Candidate options in §7.4; lock in ADR-0002.
- **Local RE:** Ghidra projects/manifests under ignored `local_inputs/`; REA may be used to inspect binaries read-only in Phase 1; no tool database exported to git.

---

## 7. Decision Matrices

### 7.1 Execution Strategy (post-triage)

| Path | Trigger | Verdict |
|---|---|---|
| **B — static ARMv7/Thumb → C AOT** | Unencrypted thin ARMv7 slice (verified) | **SELECTED** (D-001); 32-bit guest memory, Thumb/IT, VFP/NEON, SJLJ, atomics are the main lift costs |
| A — ARM64 static lift | Needs `arm64` slice | **Not applicable** — slice is ARMv7 only |
| C — dynamic runtime/JIT with HLE | Would avoid local AOT compile; public runtime would consume player IPA | Rejected for distribution by user choice; may be used conceptually for testing only if needed, not as product architecture |
| D — selective native replacement | Isolated subsystem whose lifted contract is impractical and fully testable | ADR-only exception; never gameplay core by default |

### 7.2 Language Split

| Layer | Language | Rationale |
|---|---|---|
| Lifted guest code | C11 | Predictable ABI/compile, explicit VA mapping, simple helpers |
| Lifter/runtime/ObjC/shims/host/adaptations | C++20 + C where needed | RAII for host resources, dispatch/containers, direct C interop; guest ABI bridged explicitly |
| Builder engine/CLI, IPA inspector, manifests, diff runner, validators | Rust | Memory-safe parsing of untrusted archives, strong CLI/testing, concurrency |
| Assembly | Tiny reviewed ABI/FP helpers only where intrinsics/compiler cannot express guest semantics | Keep logic inspectable/testable |

No generated lifted code in Rust; no direct host C++ ABI across guest code.

### 7.3 Graphics Backend

| Backend | Fit | Risks | Verdict |
|---|---|---|---|
| **ANGLE → Direct3D 11** | EGL + GLES entry points + GLSL ES translation on Windows | PVRTC/ETC need software decode/transcode; extensions/shaders need probe; no version claims without spike | **Primary (provisional D-007)** |
| ANGLE → Vulkan / Metal / GL | Optional other backends or dev presets | Extra backend behavior to verify | Optional after M9 |
| Direct desktop OpenGL + custom GLES translation | Some Linux/dev setups | Requires own shader/API translation; weaker Windows driver consistency | Not primary |
| Custom D3D11/Vulkan GLES implementation | Full control | Duplicate effort, not justified | Reject |

### 7.4 Builder Compiler Bundling (for ADR-0002)

| Option | Pros | Risks / checks | Verdict |
|---|---|---|---|
| LLVM/Clang + LLD + MinGW-w64-compatible sysroot | Open-source, self-contained, no user dev tools | License notices; runtime/CRT licensing; reproducible/pinned build; spike on clean VM | **Leading candidate** |
| Zig-bundled `cc`/linker + libc | Single toolchain drop-in; permissive license | Verify Windows target/runtime, ABI compatibility with prebuilt runtime libs, pinning | **Alternative candidate** |
| Require user-installed Visual Studio Build Tools | Smaller package | Violates seamless every-player UX; install friction; licensing | Fallback/dev only |
| Server-side compilation | Could hide local toolchain | Would upload game-derived code; violates local/never-uploaded model | Reject |

### 7.5 Builder UI Stack

| Option | Fit | Risks | Verdict |
|---|---|---|---|
| **Tauri (Rust + WebView2 + React/TS)** | Premium custom UI, small shell, Rust backend shares job engine | WebView2 presence (Win10/11 generally available), platform-specific packaging, version/API verification needed | **Candidate** |
| Electron | Mature UI | Large footprint/RAM, extra Chromium updates | Not preferred |
| Native WinUI 3 / WPF | Native integration | Slower custom visual system iteration, extra language/stack | Alternative only if Tauri spike fails |

---

## 8. Prioritized Risk Register

| # | Risk | L | I | Detection | Mitigation |
|---|---|---|---|---|---|
| 1 | FairPlay-encrypted player input (`cryptid=1`) cannot be used | High (general players) | Critical | Builder validation result | Clear rejection + documentation; no decryption; current validated IPA is `cryptid=0` |
| 2 | 32-bit guest pointer/address-space bugs | High | Critical | ASLR-dependent failures, truncation, misaligned/corrupt state | `GuestAddr32` everywhere; 4 GiB arena; no host-pointer casts; ASLR fuzz tests |
| 3 | SJLJ exceptions break across lifted frames | High | Critical | first-divergence/trace, throw/catch tests fail, stuck landing pad | Dedicated SJLJ manager; synthetic stress tests; micro-spike before broad lifting |
| 4 | `libstdc++.6`/C++ ABI shim mismatch | High | Critical | crash in throw/new/RTTI/destructor paths | Frozen import list; guest-ABI bridge tests; don't link host C++ directly; differential probes |
| 5 | 898 static initializer ordering/dependency bug | Medium–High | High | M2 fails/hangs/crashes; init trace mismatch | Dyld-order implementation, per-init logging, bisect via interpreter, synthetic multi-init tests |
| 6 | VFP/NEON/FP/FTZ divergence destabilizes Havok/physics | High | Critical | differential FP bit mismatches, jitter/blow-ups | Strict FP flags, FPCR↔MXCSR mapping, scalar exact helpers, per-family vectors, soak tests |
| 7 | ObjC runtime / `msgSend_stret` / blocks / categories incorrect | High | High | ObjC synthetic tests fail; message dispatch crash | Guest-resident runtime, ABI probe, classlist/category load verification, trace dispatch |
| 8 | PVRTC/ETC/other mobile textures unsupported | High | High | GL errors, missing/black textures, format census | Software decode/transcode, cache, coherent extension reporting; format census first |
| 9 | GLES→ANGLE shader/state translation bugs (black screens, lighting) | High | High | shader log, GL errors, RenderDoc/state tests | Synthetic shader corpus, TS/GL debug, local capture workflow; preserve v1.6.1 look |
| 10 | Guest thread/GCD deadlocks or ordering races | Medium–High | High | watchdog stall, lock-graph cycle, non-reproducible state | Logged pthread/GCD wrappers, lock graph, deterministic mode, timeouts, minimal critical sections |
| 11 | Startup hangs on dead 2014 services / blocked IAP/Game Center gates | High | High | trace stops in reachability/URL/StoreKit/GameKit callbacks | Offline async shims, suppress dead prompts, A1–A4 hooks, fault injection |
| 12 | PC controls cannot complete touch-only UI/tutorial/HUD hiding | Medium | High | recorded input replay stalls; gameplay screenshot still shows touch overlay | Semantic input hook preferred; trace actual action inventory; touch fallback; adaptation tests |
| 13 | Builder toolchain/local compile/AV/unknown build issues | High | Medium–High | clean-VM acceptance fails, compile errors, Defender block, fingerprint mismatch | ADR-0002 + clean-VM spike; fingerprint registry; error taxonomy; actionable diagnostics; retry/cache |
| 14 | IP leakage into git/package/history | Medium | Critical | leak scanner, extension/MIME anomalies, history audit | Rule Zero, gitignore-first, staged/CI/history/release scans, no generated code tracked |
| 15 | Agent drift/speculative changes across subsystems | Medium | High | stale claims, repeated failures, untested edits | Vertical slices, evidence-first entries, scope review, escalation triggers (§1.4) |
| 16 | Lifted code too slow for playable frame rate | Medium | High | baseline histograms show CPU bound | Parity first; profile; post-parity ABI-specialized fast calls with differential proof |
| 17 | No original iOS device means parity baseline is indirect | High | Medium–High | cannot reproduce hardware reference screenshots | Dual-backend differential tests, known game math/assets, human review of PC behavior; flag limits |

---

## 9. Verification & Test Strategy

- **Gate order:** no phase advances until its exit criteria and commands are observed and logged here. No milestone is “done” based on inference.
- **TDD for tooling/runtime:** synthetic fixture tests first where possible. Real-binary checks are local integration/acceptance, never committed tests.
- **Differential layers:**
  1. Reference interpreter vs lifted C on generated local corpus; first divergent register/flag/store/call stops the test.
  2. Unicorn (pure instruction/function cases) as independent oracle; QEMU only where FP/SIMD accuracy is disputed.
  3. JIT-free runtime tests with deterministic clock, seeded RNG, scripted input, recorded import responses.
- **Runtime observability:** structured channels; guest crash dumps include guest PC/LR/SP, mapped VA/function, last imports, per-thread states, lock graph; watchdog timeout in tests.
- **Visual/perf tests:** local-only golden frames and RenderDoc captures; perf baseline histogram p50/p95/p99; leak/handle growth during soak.
- **Builder verification:** synthetic-IPA fixtures in CI for validation/pipeline/error taxonomy/state machine; UI tests against dev frontend; final acceptance on clean Windows VM offline with no dev tools using the local IPA.
- **Adaptation verification:** A1–A12 each have a check, plus input replay across on-foot/vehicle/menu; aspect ratios 16:9/16:10/21:9; focus loss/resize; offline startup; save/reload 10/10.
- **No proprietary data in CI:** any test needing the real IPA is local and flagged; CI only uses synthetic fixtures.

---

## 10. Release & Clean-Room Checklist

- [ ] `git ls-files` contains only original source/docs/tests/tooling; no game IP.
- [ ] `scripts/check_clean_room.py --staged` passes locally; CI gate passes.
- [ ] Release archive scan passes; expanded package has no `.g4`, Mach-O, generated C/objects, game exe, shaders, captures, Ghidra DBs, or full dumps.
- [ ] Git history scan passes (`--history`).
- [ ] Builder package is tested on clean Windows VM without dev tools; succeeds offline.
- [ ] Third-party notices/SBOM/licenses complete; compiler toolchain obligations verified.
- [ ] User docs state the unencrypted `cryptid=0` IPA requirement and no DRM decryption.
- [ ] Save backup/restore and uninstall behavior documented.
- [ ] Full parity suite passes with enhancement flags off.

---

## 11. Progress Log

> Newest entries at the bottom. Every agent appends an entry after meaningful work. Keep proprietary details out of this file.

### 2026-12-18 — Planning (Plan mode agent, OpenCode)

- **Scope:** Requirements discovery, architecture options, clean-room constraints, phase plan, builder/adaptation requirements.
- **Result:** User confirmed public-facing distribution goal, selected **Local AOT Builder**, provided a local unencrypted IPA, and offered REA/Ghidra. Architecture D-001…D-011 and full plan established.
- **Files changed:** None in workspace (planning only).
- **Evidence:** Conversation record; decisions and plan captured in §2/§5.

### 2026-12-18 — Phase 0 read-only IPA triage (Plan mode agent, OpenCode)

- **Scope:** Bundle/executable/Mach-O triage of the local IPA without extracting into the workspace.
- **Result:** Confirmed `com.gameloft.gangstar4` v1.6.1, thin 32-bit ARMv7, `cryptid == 0`, 208 ObjC classes, 8 categories, 58 protocols, 898 `__mod_init_func` entries, 1,138 imports, SJLJ exception model, `libstdc++.6`, 571 Havok-namespace symbols, 32 linked dylibs, 13 `Voxarch2` `.g4` archives (≈2.11 GB). Encryption hard gate passed; GO for Path B analysis.
- **Evidence:** In-memory Python `zipfile`/`struct`/`plistlib` parsing. Summary recorded in §4. No files modified; no Ghidra project created yet.
- **Next:** Initialize repository/hygiene, then Phase 1.

### 2026-12-18 — Workspace master document created (build mode agent, OpenCode)

- **Scope:** Create the persistent, multi-agent master plan and progress ledger in the workspace root.
- **Result:** Created `AGENTS.md` with Rule Zero, agent protocol, locked decisions, verified triage evidence, full Phase 0–9 plan, Builder/adaptation specifications, repo layout, matrices, risk register, test strategy, release checklist, progress/claims/next-actions/unknowns/handoff sections.
- **Verification:** File created at `/Volumes/MicroSD/Projects/Quarkstar/AGENTS.md`. Workspace was empty before creation; no game data was read into or written into the workspace during this task. No git repository or leak scanner exists yet.
- **Files changed:** `AGENTS.md` only.
- **Remaining:** NA-02 (leak scanner), NA-03 (Phase 0 report/M0), then Phase 1.

### 2026-12-18 — NA-01 repository hygiene initialization (build mode agent, OpenCode)

- **Scope / Next Action ID:** NA-01 — initialize git at workspace root and create root `.gitignore`.
- **Result:** Initialized local git repository on branch `main`; added `.gitignore` covering local/generated dirs (`local_inputs`, `local_run`, `build`, caches), game-derived inputs/RE artifacts (`*.ipa`, `*.g4`, `Payload`, `*.app`, `SC_Info`, Ghidra projects, captures), compiled binaries/objects, and OS/editor junk.
- **Evidence:** `git init -b main` succeeded; `git check-ignore -v local_inputs local_run build` matched `.gitignore:5-7`; representative game-derived sample paths under `local_inputs/`, `local_run/`, `build/`, `Payload/`, and `*.g4` matched ignore rules; intended tracked paths (`ghidra/scripts/`, `scripts/`, `docs/`) were not ignored. `git status --short` showed only `?? .gitignore` and `?? AGENTS.md`.
- **Verification observed:** `git check-ignore -v local_inputs local_run build` → `local_inputs`, `local_run`, `build` matched; `git status --short` → `.gitignore`, `AGENTS.md` only.
- **Files changed (tracked candidates):** `.gitignore`, `AGENTS.md`.
- **Local artifacts created (ignored):** `.git/` repository metadata only; no game data touched.
- **Clean-room check:** `.gitignore` rules verified with `git check-ignore -v`; leak scanner not yet implemented at that point (NA-02). No commit was created at that step because git `user.name`/`user.email` are not configured.
- **Blockers / unknowns:** none for NA-01.
- **Next agent should:** implement NA-02 (`scripts/check_clean_room.py` with staged/history/release scans and synthetic self-test), then NA-03.

### 2026-12-18 — NA-02/NA-03 clean-room scanner + Phase 0 closeout (build mode agent, OpenCode)

- **Scope / Next Action IDs:** NA-02 (leak scanner + self-tests + hook/docs) and NA-03 (Phase 0 report / M0).
- **Result:** Implemented `scripts/check_clean_room.py` supporting worktree, `--staged`, `--history`, `--release PATH` (directory or zip without extraction), `--max-bytes`; extension allowlist, prohibited path/suffix/generated-filename rules, size cap (1 MiB default), binary/magic sniffing (Mach-O, ELF, PE, ZIP, image/media/PDF/SQLite, `Voxarch2`, NUL/UTF-8/control checks), symlink/traversal rejection. Added 8 synthetic unit tests in `tests/test_clean_room.py`, tracked pre-commit hook `.githooks/pre-commit` (enabled with local `core.hooksPath=.githooks`), scanner docs `docs/dev/CLEAN_ROOM.md`, commit-safe `docs/PHASE0_REPORT.md`, and local-only ignored notes `local_inputs/triage/PHASE0_LOCAL_REPORT.md`.
- **Evidence:** `python3 -m unittest discover -s tests -v` → `Ran 8 tests ... OK` (clean pass; synthetic staged Mach-O binary rejected; generated path/oversize rejected; renamed ZIP/`Voxarch2` magic rejected; disallowed ext/path rejected; release dir/zip pass/fail; removed historical blob found; empty history passes). `python3 scripts/check_clean_room.py --staged` → `checked 7 file(s); 0 violation(s)`; `--history` → `checked 0 file(s); 0 violation(s)` before initial commit; worktree scan → `checked 7 file(s); 0 violation(s)`. `git status --short` lists only intended tracked files; `local_inputs/` was confirmed ignored before writing local notes.
- **Verification observed:** scanner tests and staged/history clean runs passed; Phase 0 exit criteria met; M0 marked Complete; Go decision recorded.
- **Files changed (tracked):** `.gitignore`, `.githooks/pre-commit`, `scripts/check_clean_room.py`, `tests/test_clean_room.py`, `docs/dev/CLEAN_ROOM.md`, `docs/PHASE0_REPORT.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** `local_inputs/triage/PHASE0_LOCAL_REPORT.md`.
- **Clean-room check:** `python3 scripts/check_clean_room.py --staged` passed; no game data/code/assets tracked.
- **Blockers / unknowns:** none for Phase 0.
- **Next agent should:** begin Phase 1 NA-04 (local ignored Ghidra/REA analysis environment, original export scripts under `ghidra/scripts/`, local manifests under `local_inputs/manifests/`).

### 2026-12-18 — Phase 1 manifests, import classification, hazard census & boot seam (build mode agent, OpenCode)

- **Scope / Next Action IDs:** NA-04 (analysis environment/manifests), NA-05 (boot seam partial), NA-06 (import classification + ObjC cross-check), NA-07 (hazard census); NA-08 feature/adaptation evidence partial.
- **Tooling substitution:** Ghidra unavailable on this host (no Java); used REA/Hopper integration for read-only procedure inspection plus original Python/`objdump` parsers under `scripts/`. No Ghidra database exists; Phase 1 facts cross-checked against independent Mach-O parsing and Hopper/REA.
- **Result:** Implemented `scripts/phase1_manifest.py` (Mach-O/dyld/ObjC/stub/function-start parser), `scripts/phase1_imports.py` (all 1,138 imports classified into 16 categories, 0 unknown), `scripts/phase1_hazards.py` (Thumb-only hazard census with ARM-range exclusion). Generated local ignored manifests under `local_inputs/manifests/` and local disassembly under `local_inputs/analysis/` (4,810,894 lines; not tracked). Fixed mixed ARM/Thumb census: 82 ARM-mode function starts in two clusters (`0x555d00..0x556c01`, `0xb51000..0xb52ef5`; 11,766 B; 12 unique procedures; 2,941 instruction VAs via Hopper). Reconciled 896 `__picsymbolstub4`: 800 external + 96 in-binary export PIC stubs; 338 imports without stubs. Captured boot-seam chain through `main` → delegate launch → engine init/vtable slots → `InitView:infos:` → `createMainWindow` → `startAnimation` (modes 0/1/2/default) → update thread loop `0xbf807c` → engine slot +0x28 `0x276f4`; `Prepare:`/`Present:` and GL view prepare/present mapped. Captured GL extension probes, Info.plist capabilities, audio/GLES/services/import call-site census.
- **Evidence:** `python3 scripts/phase1_manifest.py` → 48,585 function starts (48,503 Thumb + 82 ARM), 896 stubs, 1,214 pointer slots, 8,628 binds, 112,364 rebases, 208 classes/8 categories/58 protocols; executable SHA-256 `071dc23a…` and code-section fingerprint `d5df10ef…`. `phase1_imports.py` → 1,138 imports classified, 791 called, 124,022 call sites, 431 weak, 25/32 dylibs referenced. `phase1_hazards.py --arm-functions local_inputs/manifests/functions.json --text-end 0xcb8e78` → Thumb-only 4,766,070 instructions, 46,926 IT blocks, 257,935 SIMD/FP, 8,175 FP-control refs, 36,333 `ldrex`/36,333 `strex`, 74,078 `dmb`, 94 `bkpt`, 0 system/`svc`; 39,580 data-in-code bytes; 5,032 ARM lines / 3,933 raw ARM "instructions" excluded. Hopper ARM census → 2,941 VAs, 1,573 SIMD/FP, 7 indirect branches, 0 system/exclusives/barriers. Boot seam VAs and evidence in `docs/PHASE1_FINDINGS.md` §4. Local: `local_inputs/manifests/{macho_manifest,objc_manifest,imports_classified,import_call_sites,hazard_summary_thumb,arm_cluster_summary,functions}.json`, `local_inputs/analysis/text_disasm.txt`.
- **Verification observed:** `python3 -m unittest discover -s tests -v` → 16 tests OK (8 clean-room + 8 Phase 1 synthetic tests covering ARM-range exclusion, mnemonic normalization, import classifier, manifest parser/ULEB). `python3 scripts/phase1_hazards.py ...` wrote corrected summary; `git check-ignore -v local_inputs local_run build` verified ignored; scanner run at commit time.
- **Files changed (tracked):** `scripts/phase1_manifest.py`, `scripts/phase1_imports.py`, `scripts/phase1_hazards.py`, `tests/test_phase1_tools.py`, `docs/PHASE1_FINDINGS.md`, `docs/STUB_REGISTRY.md`, `AGENTS.md`.
- **Local artifacts created/extended (ignored):** `local_inputs/manifests/*` (incl. `hazard_summary_thumb.json`, `arm_cluster_summary.json`), `local_inputs/analysis/text_disasm.txt`, `local_inputs/extracted/` staging, `local_inputs/triage/PHASE0_LOCAL_REPORT.md`.
- **Clean-room check:** `python3 scripts/check_clean_room.py --staged` passed (see commit); no game code/assets/manifests/disassembly tracked.
- **Blockers / unknowns:** Phase 1 remaining items listed in §3.2 and `docs/PHASE1_FINDINGS.md` §6: runtime `mUpdateMode`, exact first-frame present call, `GameDelegate drawView:` branch, SJLJ landing pads, `Voxarch2` layout/content census, StoreKit/GameKit/iAd/network/AddressBook dynamic usage, shader/texture-format census, A1–A12 hook candidates.
- **Next agent should:** finish remaining Phase 1 measurements (§6 of findings), then start NA-09 Phase 2 ADRs/spikes; keep local manifests ignored.

### 2026-12-18 — Phase 1 Voxarch2 archive census (build mode agent, OpenCode)

- **Scope / Next Action ID:** NA-08 (asset/`Voxarch2` census), continuing Phase 1 after commit `e923a68`.
- **Result:** Implemented `scripts/phase1_g4_census.py` and parsed all 13 `.g4` archives read-only in memory from the local IPA (no extraction; 2,110,225,824 bytes; 13,086 entries; 29 content classes). Mapped format-2 layout: 128-byte header (magic `Voxarch2`, format 2, entry count, name-table bytes, fixed offsets/constants, duplicated 64-bit archive IDs), two identical `36*count`-byte directory copies (24-byte `<Q4I>` entry: hash, flag, stored size, original size, absolute offset; then 4-byte name offsets and 8-byte secondary IDs), NUL-terminated name table, and payload entries at absolute offsets that tile the payload region to EOF exactly (0 gaps/0 overlaps; 2 zero-length entries in `city_common.g4`). Flags split 6,265 `flag=0` (original_size=0) / 6,821 `flag=1` (dual sizes; codec unresolved). Content classes show 4,373 `tga`, 5,353 `mpc`, 1,564 `bdae`, 358 `bin`, 383 `glml`, 355 `wav`, 128 `hkt`, 112 `xml.bin`, 276 `text-key` and smaller classes; no `.pvr`/`.pkm`/`.ktx`/`.etc` archive filenames observed. Updated commit-safe findings, U-06/U-10, and ledger; local ignored aggregate at `local_inputs/manifests/g4_census.json`.
- **Evidence:** `python3 scripts/phase1_g4_census.py --ipa <local IPA> --out local_inputs/manifests/g4_census.json` → 13 archives, 13,086 entries, 2,110,225,824 bytes; all header/index/name/payload invariants passed for all 13. `python3 -m unittest discover -s tests -v` → `Ran 19 tests ... OK` (added 3 synthetic Voxarch2 parser tests: valid parse/content classes, `texts.g4` key handling, magic/index-copy/payload violations).
- **Verification observed:** sustained 19/19 synthetic tests; all 13 real archives validated structurally in-memory; derived `g4_census.json` under ignored `local_inputs/`.
- **Files changed (tracked):** `scripts/phase1_g4_census.py`, `tests/test_phase1_tools.py`, `docs/PHASE1_FINDINGS.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** `local_inputs/manifests/g4_census.json` (per-entry offsets/identifiers, never tracked).
- **Clean-room check:** `python3 scripts/check_clean_room.py --staged` to run before commit; payloads/names not committed.
- **Blockers / unknowns:** `flag=1` stream compression codec unidentified; inner `.bdae`/`.hkt`/`.mpc` payload layouts not yet inspected; shader/texture-format runtime census and dynamic service/input traces remain.
- **Next agent should:** continue Phase 1 with first-frame present call / `mUpdateMode` resolution, then SJLJ landing-pad mapping or GLES shader/texture runtime census (§6 of findings).

### 2026-12-18 — `mUpdateMode`/`startAnimation` decode + present-wrapper narrowing (build mode agent, OpenCode)

- **Scope / Next Action IDs:** NA-05 (boot-to-first-frame seam) — resolve `mUpdateMode` origin and the animation-mode switch; narrow the first-frame `present` call.
- **Result:** `mUpdateMode` is fixed at startup to **4**. Chain: `0x2a8bc` (engine init slot +0x14) writes `4` to `CreationSettings[0x18]` (`0x2a908`/`0x2a91c`) and calls `0xbd9404(engine, settings)`; `0xbd9404` copies `settings[0x24]→engine[0x28]`, `settings[0x28]→engine[0x34]`, calls `0xbdabac(engine[0x30c], settings)`; `0xbdabac` sends `[AppDelegate InitView:infos:]` with `arg1=settings`, `arg2=delegate+0x34` (inline `PlatformInfo`); `0xbf4b04` copies `settings[0x18]` into `mUpdateMode` (self+0x20). `startAnimation` `0xbf55c8` `tbb` switch (subs #1, cmp #3, bhi) maps modes 1..4: 1→`CADisplayLink displayLinkWithTarget:selector:` + `@selector(drawView:)`/`setFrameInterval:`/`addToRunLoop:forMode:`; 2→`NSTimer` repeating `drawView:`; 3→`NSThread detachNewThreadSelector:@selector(cocoaThread:)` (thread object self+0x28, vtable `0xeeae00`); 4→`NSTimer` one-shot `drawViewEventPump:`. Classrefs resolved via bind manifest: `0xec7a80=NSTimer`, `0xec7a84=NSRunLoop`, `0xec7d24=NSThread`, `0xec7d0c=AppDelegate`. Identified `[AppDelegate …]` wrappers: `0xbda418`=`Prepare:`, `0xbda3f8`=`GetFrameBufferAtScreenIndex:`, `0xbdd754`=`Present:` (tail-call; pointer `0xbdd755` stored in `__data` at `0xee62b4`). First-frame present narrowed to `0xbdd754`; exact call site still to trace from `0x276f4`/`0x27c88`/`0x2cf224`.
- **Evidence:** `objdump` text disassembly + `local_inputs/manifests/bindings.json` symbol lookups; VAs above.
- **Verification observed:** none re-run this step (docs/ledger update only); tests + clean-room scanner to run before commit.
- **Files changed (tracked):** `docs/PHASE1_FINDINGS.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** none (read-only in-memory probes).
- **Clean-room check:** pending before commit.
- **Blockers / unknowns:** exact first-frame present call site; `GameDelegate drawView:` `0xa88c` branch; input/audio/shutdown callbacks; SJLJ landing pads; `Voxarch2` `flag=1` codec; shader/texture census; dynamic service/input usage.
- **Next agent should:** trace the `0xee62b4` present-call site (who calls `0xbdd754`) to close first-frame present, then continue SJLJ/GLES/input probes.

### 2026-12-18 — First-frame `present` dispatch corrected & mapped (build mode agent, OpenCode)

- **Scope / Next Action ID:** NA-05 (boot-to-first-frame seam) — trace who calls the `Present:` thunk `0xbdd754`; correct the prior `0xee62b4` pointer note.
- **Result:** Corrected the earlier record and mapped the full `Present:` dispatch mechanism. (1) **VA correction** — the `Present:` thunk IMP pointer `0xbdd755` is at **VA `0xeea2b4`** (`__data`, file offset `0xee62b4`), *not* VA `0xee62b4` (which holds `0xac735d`, a slot of a different vtable); the prior note conflated VA↔file offset (0x4000 slide). (2) **Semantic correction** — `0xbdd754` is a C++ vtable thunk that forwards to the **class method `+[AppDelegate Present:]`** (IMP `0xbf4888`); the real present implementation is the instance method `-[AppDelegate Present:]` (`0xbf5c5c`). (3) **Mechanism** — `0xbdd754` sits at vtable slot `0xeea2b4` (offset `0x2c` of vtable `0xeea288`); the vtable belongs to a singleton allocated in `main` (`0xbd8e8a` → `0xbd8f00` → `operator new(0x250)` → base ctor `0xbdb518` [vtable `0xeea298`] → re-vtable `0xeea288`), stored at global `0xf04f48`, returned by getter `0xbd917c`. (4) `Present:` has **no direct `bl`/`blx` site** (only the vtable slot); `Prepare:` thunk `0xbda418` *is* called directly from the update loop `0xbf809e`. (5) The exact first-frame `blx` (`vtable[+0x2c]` on this object) is not statically decidable from the offset alone (671 static `0x2c` virtual-call sites; the object/sub-objects are passed interprocedurally) — deferred to the Phase-4 runtime trace (U-01).
- **Evidence:** read-only `objdump` disassembly + PIC (`movw`/`movt`+`add rX,pc`) reference reconstruction + `__DATA` byte dumps + ObjC metadata. Key decoded sites: `0xbdd754` = `objc_msgSend([0xec7d0c]=AppDelegate, [0xec682c]=@selector("Present:"))`; `0xbd8f86` stores vtable `0xeea288`; `0xbd8f92` stores obj at `0xf04f48`; `0xbd917c` = getter; `0xbf809e` = direct `Prepare:` call. AppDelegate instance/class `Present:` IMPs `0xbf5c5c`/`0xbf4888` (objc_manifest).
- **Verification observed:** PIC scanner validated against known sites (`0xbd8f82→0xeea280`, `0xbd8f90→0xf04f48`, `0xbdb540→0xeea290`, `0xbdd766→0xec682c`); `0xbdd755` byte pattern occurs exactly once (VA `0xeea2b4`); `0xbdd754` has 0 direct call sites; `Prepare:` thunk has 5 direct call sites.
- **Files changed (tracked):** `docs/PHASE1_FINDINGS.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** none (read-only in-memory probes of `local_inputs/analysis/text_disasm.txt` + `local_inputs/extracted/gangstar4`).
- **Clean-room check:** pending before commit (only docs/ledger changed; no game data/code written).
- **Blockers / unknowns:** exact first-frame present `blx` (needs runtime trace — U-01); `GameDelegate drawView:` `0xa88c` branch; shutdown/input/audio callbacks; SJLJ landing pads; `Voxarch2` `flag=1` codec.
- **Next agent should:** annotate `GameDelegate drawView:` (`0xa88c`) first-frame branch, or move to SJLJ landing-pad mapping / GLES shader census; the `Present:` `blx` site is a Phase-4 runtime-trace item.

### 2026-12-18 — Phase 1 closeout (build mode agent, OpenCode)

- **Scope / Next Action IDs:** NA-05/NA-07/NA-08 closeout — finish all remaining Phase 1 measurement items (§6 of findings).
- **Result:** **Phase 1 complete.** (1) `-[GameDelegate drawView:]` (`0xa88c`) annotated: 18-state machine on `m_mainLoopState`; render gate = `hasEnteredLink && b_enableRender` → `[super drawView:]` (3 sites); iPod music play/pause; `enterLink::` handoff (§4.5). (2) Dynamic-service census: `NSClassFromString` 46 sites → `ASIdentifierManager`(8, AdSupport), `MFMessageComposeViewController`(3)/`MFMailComposeViewController`(1, MessageUI), `MPMoviePlayerViewController`(1, video), `GKLocalPlayer`(1, GameKit), `CTCarrier`(2), `UIDevice`/`NSUUID`(2/2), `CADisplayLink`, `SnoopiServer`; StoreKit **linked-but-unused** (IAP via custom IGP layer); ad networks Flurry/Tapjoy/AdColony/Chartboost + Gaia/GLOT analytics (§5.1b). (3) Input surfaces: `GenericView` touch responders → engine, `AppDelegate keyPressed:`, `GameDelegate buttonEventGet:` `0x10e40`; social SDKs Facebook + Kakao + ASIHTTPRequest (§5.1c). (4) GLES census: GLSL ES shaders via 383 `.glml` assets; texture formats PVRTC v1+v2/ETC1/ATC/S3TC-DXT/paletted (§5.2). (5) Havok → 2012.1.x (build path `.../Gameloft/2012_1_Release/...`, hypothesis). (6) SJLJ `__gcc_except_tab` ~2,819 LSDA entries censused. (7) `Voxarch2` `flag=1` codec characterized (custom, not zlib/LZ4; not blocking — game's own reader). A1–A12 refined.
- **Evidence:** read-only `objdump` + PIC reconstruction + `__cstring`/`__cfstring`/`__gcc_except_tab` string/byte dumps + ObjC metadata + in-memory `.g4` payload probes (local IPA). VAs/selectors above; details in `docs/PHASE1_FINDINGS.md` §4.5/§5.1b/§5.1c/§5.2/§5.3/§6.
- **Verification observed:** `python3 -m unittest discover -s tests -v` → 19 OK (unchanged this slice); clean-room scanner 0 violations; `git status` shows only `AGENTS.md` + `docs/PHASE1_FINDINGS.md` modified.
- **Files changed (tracked):** `docs/PHASE1_FINDINGS.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** none (read-only in-memory probes of local IPA + `local_inputs/analysis/text_disasm.txt`).
- **Clean-room check:** `python3 scripts/check_clean_room.py` → 0 violations (run before commit).
- **Blockers / unknowns:** deferred (not Phase 1): exact first-frame present `blx` (Phase 4), SJLJ per-function landing-pad mapping + FP vectors (Phase 2 spikes), `Voxarch2` `flag=1` algorithm + inner payload layouts + GLES runtime reachability (Phase 6), input touch→action mapping (Phase 6).
- **Next agent should:** start **NA-09 (Phase 2)**: write ADR-0001…0006 and run the ABI/lifter/SJLJ/graphics/toolchain/audio-video spikes per §5.6.

### 2026-12-18 — Phase 2 slice 1: ADR-0003 + ABI probe (build mode agent, OpenCode)

- **Scope / Next Action ID:** NA-09 (Phase 2) — first vertical slice: Spike 1 (ABI probe) + ADR-0003.
- **Result:** Verified the guest calling convention empirically and wrote ADR-0003. The binary (ARMv7-A, Thumb-2, `armv7-apple-ios`) uses **AAPCS32 base standard + softfp**: `float`/`double` travel in core registers r0–r3 (or the stack), never in VFP/NEON registers, so the **HFA convention does not apply** (retires FP-in-VFP-registers complexity). Encoded the argument/result model in `tests/abi/aapcs32.py` and asserted it with 15 unit tests. Key verified rules: fundamental 64-bit values take an even register pair (r0:r1 / r2:r3) or 8-byte-aligned stack slot; composites **tight-pack** their members to 4-byte words with no internal padding or even-register alignment; composite results > 4 bytes return via hidden `sret` pointer in r0; fundamental 64-bit results return in r0:r1; `sret` shifts real args right (r0=result ptr, receiver→r1, selector→r2 for `objc_msgSend_stret`); stack 8-byte aligned; variadic saves r0–r3 to a register-save area. Documented guest-memory (D-005), SJLJ exception (D-006), and `libstdc++.6` shim models in the ADR.
- **Evidence:** cross-compiled synthetic fixtures with `clang --target=armv7-apple-ios` and disassembled (`tests/abi/check_compiler.py` PASS — reproduced softfp, even-register dword, dword-return-r0r1, composite-sret, composite-tight-pack). `combine64(int,long long,int)` → a@r0, b@r2:r3, c@stack; `{char,long long,char}` → c@r0, ll@r1:r2, d@r3; `{double}`/`{long long}` 8-byte composites → sret; AAPCS32 spec rules A.4/C.3/C.5/C.7 cross-referenced.
- **Verification observed:** `python3 -m unittest discover -s tests -v` → `Ran 34 tests ... OK` (19 existing + 15 new ABI); `python3 tests/abi/check_compiler.py` → PASS (5/5 facts); `python3 -m unittest tests.abi.test_aapcs32 -v` → 15/15 OK.
- **Files changed (tracked):** `tests/abi/__init__.py`, `tests/abi/aapcs32.py`, `tests/abi/test_aapcs32.py`, `tests/abi/fixtures/abi_probe.c`, `tests/abi/check_compiler.py`, `docs/ADR/ADR-0003-abi-guest-memory-exception-model.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** none (synthetic fixtures only; cross-compiled assembly written to a temp dir, not the workspace).
- **Clean-room check:** `python3 scripts/check_clean_room.py --staged` to run before commit; all added files are original source/docs/tests, no game data.
- **Blockers / unknowns:** residual risk recorded in ADR-0003 + §14: composite *tight-packing* matches modern clang but the AAPCS32 spec text phrases it as "store+LDM"; re-verify against the actual binary in Phase 5 for mixed-member structs (uniform-member structs like CGRect/CGPoint/CGSize are unaffected). Modern clang may differ from the 2013–2014 game compiler.
- **Next agent should:** continue NA-09 with **ADR-0001 (lifter architecture)** and/or **Spike 2 (lifter micro-spike)**, or Spike 3 (SJLJ) — the ABI model above is the input to lifter/bridge codegen.

### 2026-12-18 — Phase 2 slice 2: ADR-0001 + lifter micro-spike (build mode agent, OpenCode)

- **Scope / Next Action ID:** NA-09 (Phase 2) — second vertical slice: ADR-0001 (lifter architecture) + Spike 2 (lifter micro-spike).
- **Result:** Built a working decode→lift→C→oracle loop and wrote ADR-0001. New `lifter/` package: `thumb.py` (Thumb-1 assembler + decoder for a 16-instruction subset: movs/cmp_imm/adds/subs imm+reg, adcs/sbcs/cmp_reg, lsls/lsrs/asrs, ldr/str, b<c>, bx), `flags.py` (explicit 32-bit flag semantics: add32/sub32 with N/Z/C/V including signed overflow; sub = add(a,~b,cin)), `interpret.py` (reference interpreter/oracle), `emit_c.py` (C emitter producing `void qs_fn(QsCpu*)` with goto control flow and no host-flag dependence). The lifted C matches the interpreter bit-exactly on registers, flags, and a memory checksum.
- **Evidence:** `python3 -m unittest tests.lift.test_thumb -v` → 17 OK (encoder/decoder round-trips + flag edge cases + interpreter programs incl. 64-bit carry chain and conditional-branch loop); `python3 -m unittest tests.lift.test_lift_micro -v` → 6 OK (differential: interpreter vs compiled lifted C on arithmetic-flags/overflow, 64-bit ADC chain, subtract-borrow, load/store roundtrip, shift-carry, conditional loop). Full suite `python3 -m unittest discover -s tests` → 57 OK.
- **Verification observed:** 57/57 tests pass; `python3 scripts/check_clean_room.py` → worktree 28 file(s), 0 violation(s).
- **Files changed (tracked):** `lifter/__init__.py`, `lifter/thumb.py`, `lifter/flags.py`, `lifter/interpret.py`, `lifter/emit_c.py`, `tests/lift/__init__.py`, `tests/lift/test_thumb.py`, `tests/lift/test_lift_micro.py`, `docs/ADR/ADR-0001-lifter-architecture.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** none (generated C written to temp dirs during tests, not the workspace).
- **Clean-room check:** `python3 scripts/check_clean_room.py --staged` to run before commit; all files original source/tests/docs, no game data.
- **Blockers / unknowns:** subset does not yet cover VFP/NEON, atomics/LDREX-STREX, IT blocks, ARM-mode (non-Thumb) decode, or indirect dispatch — recorded as next lifter increments (ADR-0001 §6). These are Spike 2 continuation / Phase 4.
- **Next agent should:** continue NA-09 with **Spike 3 (SJLJ)** (synthetic setjmp/throw landing-pad emulation — de-risks risk #3) or **ADR-0006 (testing oracles)** which the interpreter/oracle work already feeds; then ADR-0002/0004/0005.

### 2026-12-18 — Phase 2 slice 3: Spike 3 (SJLJ exception model) (build mode agent, OpenCode)

- **Scope / Next Action ID:** NA-09 (Phase 2) — third vertical slice: Spike 3 (SJLJ).
- **Result:** Built a guest-state SJLJ exception model and proved unwind/restore behavior. New `runtime/sjlj.py`: `SjLjContext` (linked list node: prev, saved r4-r11+SP+LR, landing-pad map) + `SjLjManager` (`register`/`unregister` ↔ `__Unwind_SjLj_Register/_Unregister`, `setjmp`/`longjmp`, and `throw` ↔ `__cxa_throw`). `throw` walks the context list, restores the nearest matching context's callee-saved registers exactly, places the exception id in r0, and resumes at the landing pad; caller-saved r0-r3/r12 are not restored. This is the runtime side of ADR-0003 §8 (SJLJ).
- **Evidence:** `python3 -m unittest tests.sjlj.test_sjlj -v` → 8 OK (setjmp save/return-0, longjmp register restore + resume-at-LR + value-in-r0, caller-saved not restored, unwind-to-nearest pad, innermost-catch-wins, uncaught-raises, LIFO unregister, full nested main→foo→bar scenario). Full suite → 65 OK.
- **Verification observed:** `python3 -m unittest discover -s tests` → `Ran 65 tests ... OK`; `python3 scripts/check_clean_room.py` → worktree 33 file(s), 0 violation(s).
- **Files changed (tracked):** `runtime/__init__.py`, `runtime/sjlj.py`, `tests/sjlj/__init__.py`, `tests/sjlj/test_sjlj.py`, `AGENTS.md`.
- **Local artifacts created (ignored):** none.
- **Clean-room check:** `python3 scripts/check_clean_room.py --staged` to run before commit; original source/tests only.
- **Blockers / unknowns:** the spike models the unwind state machine on synthetic state; per-function LSDA landing-pad *mapping* (parsing `__gcc_except_tab` LSDA entries) and the exact `jmp_buf` layout are Phase 5 work (U-04). Remaining Phase 2 spikes 4–6 are environment-constrained (Spike 4 needs ANGLE/GPU; Spike 5 needs a clean Windows VM; Spike 6 needs an audio backend).
- **Next agent should:** write **ADR-0006 (testing oracles)** — now well-supported by the interpreter + differential harness — and the remaining ADR-0002/0004/0005. Spikes 4–6 should be scoped to what is testable on this host (e.g. a PVRTC software-decode sub-spike for Spike 4) or explicitly flagged as requiring a Windows VM/GPU.

### 2026-12-18 — Phase 2 slice 4: ADR-0002/0004/0005/0006 (build mode agent, OpenCode)

- **Scope / Next Action ID:** NA-09 (Phase 2) — fourth vertical slice: write the remaining four ADRs.
- **Result:** All six Phase 2 ADRs are now written. **Accepted (with evidence):** ADR-0001 (lifter architecture), ADR-0003 (ABI/guest-memory/exception), ADR-0005 (PC adaptation policy — policy decision, not spike-gated), ADR-0006 (testing oracles + deterministic controls, backed by the interpreter + differential harness). **Proposed (spike pending):** ADR-0002 (builder/toolchain; Spike 5 clean-VM pending → D-008 stays candidate), ADR-0004 (graphics/audio; Spike 4 ANGLE/GPU pending → D-007 stays provisional).
- **Evidence:** documents written under `docs/ADR/`; content drawn from §5/§7/§5.14/§5.15 and Phase 1 verified facts (U-06/U-07/U-08/U-11/U-12), no invented internals.
- **Verification observed:** `python3 -m unittest discover -s tests` → 65 OK (unchanged; no code in this slice); `python3 scripts/check_clean_room.py` → 0 violations.
- **Files changed (tracked):** `docs/ADR/ADR-0002-local-aot-builder.md`, `docs/ADR/ADR-0004-graphics-audio-host-stack.md`, `docs/ADR/ADR-0005-pc-adaptation-policy.md`, `docs/ADR/ADR-0006-testing-oracles.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** none.
- **Clean-room check:** `python3 scripts/check_clean_room.py --staged` to run before commit.
- **Blockers / unknowns:** Spikes 4–6 are environment-constrained: **Spike 4** needs ANGLE + D3D11 (Windows) or ANGLE+Metal/GL + GPU; **Spike 5** needs a clean Windows 10/11 VM with no dev tools; **Spike 6** needs a host audio backend. None are available on this macOS host. This is the remaining gate to *locking* D-007/D-008 per §5.6.
- **Next agent should:** either (a) run a host-independent PVRTC software-decode sub-spike (the testable core of Spike 4), or (b) obtain a clean Windows VM to run Spike 5. If neither resource is available, Phase 2 is at a hard environment boundary and the remaining spikes must be deferred to a Windows/GPU host.

### 2026-12-18 — Phase 2 slice 5: VFP/NEON lifter extension (Spike 2 continuation) (build mode agent, OpenCode)

- **Scope / Next Action ID:** NA-09 (Phase 2) — fifth vertical slice: extend the lifter to VFP scalar FP (the "VFP/NEON sample" in Spike 2's scope).
- **Result:** Added a VFP register file (128 bytes = 32 singles / 16 doubles) to `QsCpu` and implemented `vadd`/`vsub`/`vmul`/`vcmp` (single + double) across the full pipeline — assembler/decoder (`lifter/thumb.py`), reference interpreter (`lifter/interpret.py`), and C emitter (`lifter/emit_c.py`) — with explicit IEEE-754 semantics and FPSCR→NZCV flag mapping for `vcmp` (incl. NaN → unordered C=V=1). The Thumb-2 VFP encodings (and the scattered single-precision register-bit layout) were derived byte-exact from clang `armv7-apple-ios` output, not guessed.
- **Evidence:** `python3 -m unittest tests.lift.test_vfp -v` → 13 OK (14/14 encodings match clang bytes; decode round-trips; differential interpreter-vs-lifted-C on f32/f64 add/sub/mul rounding, signed zero, subnormal, inf/NaN, vcmp flags equal/less/unordered, and FP-flag→conditional-branch). Full suite → 78 OK.
- **Verification observed:** `python3 -m unittest discover -s tests` → `Ran 78 tests ... OK`; `python3 scripts/check_clean_room.py` → worktree 38 file(s), 0 violation(s).
- **Files changed (tracked):** `lifter/thumb.py`, `lifter/interpret.py`, `lifter/emit_c.py`, `tests/lift/test_vfp.py`, `docs/ADR/ADR-0001-lifter-architecture.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** none (generated C written to temp dirs during tests).
- **Clean-room check:** `python3 scripts/check_clean_room.py --staged` to run before commit; original source/tests only.
- **Blockers / unknowns:** `vmov`/`vcvt`, full FPSCR control (rounding mode/FTZ/denormal), and NEON *vector* ops remain (U-03); atomics/LDREX-STREX, IT blocks, ARM-mode decode, indirect dispatch remain. These are the next lifter increments (Phase 4).
- **Next agent should:** continue with the next lifter increment (ARM-mode decode / IT blocks / atomics) or Spike 4's host-independent PVRTC decode; spikes 4–6 remain environment-gated.

### 2026-12-19 — Phase 2 slice 6: Spike 5 builder toolchain on clean Windows VM (build mode agent, OpenCode)

- **Scope / Next Action ID:** NA-09 (Phase 2) — Spike 5 (builder toolchain clean-VM spike) + `tests/builder/spike5/` fixture; ADR-0002 accepted; D-008 locked.
- **Result:** Verified the bundled-toolchain approach on the available clean Windows 11 Pro VM (Arm64, 4 vCPU, 8 GB, build 10.0.26300) with **no developer tools** installed (`clang`, `gcc`, `cl`, `link`, `zig`, `cmake`, `ninja`, `git`, `python`, `cargo`, `rustc` absent; no Visual Studio/LLVM dirs; WebView2 Runtime 159.0.4402.72 present). Downloaded/validated `llvm-mingw-20261215-ucrt-x86_64.zip` (190,743,735 B, SHA-256 `3a8a99a5…`; Clang 23.1.8 target `x86_64-w64-windows-gnu`, `ld.lld`, `llvm-ar`, UCRT sysroot). Generated a synthetic lifted C shard with the repository lifter (never committed), prebuilt a synthetic runtime library `libqs_runtime.a` with the same toolchain, compiled `shard.c` + `driver.c` with `-O2 -ffp-contract=off -fno-fast-math`, linked `-static` into a 57,344-byte PE32+ x86-64 console exe importing only `KERNEL32.dll` + UCRT `api-ms-win-crt-*`; ran standalone from a separate directory with no toolchain, output matched the reference interpreter (`r1=10 r3=deadbeef flags=0110 w108=0000000a cksum=b7411371`). Repeated the compile/link/run with Windows firewall outbound default `Block` (network probe confirmed blocked): all rc=0, same output. Recorded licenses present (`LICENSE.TXT` LLVM Apache-2.0 w/ LLVM exception + legacy; third-party notices under `python/`, `busybox/`, `share/{gendef,widl,make}`); full SPDX/notice sweep + bundle trimming are packaging follow-ups. Added host-side fixture sources/test (`tests/builder/spike5/`, `tests/builder/test_spike5_fixture.py`).
- **Evidence:** Clean-VM SSH session (`qsvm`, Windows 11 Arm64); `clang --version` → Clang 23.1.8; compile/link/run outputs above; `llvm-objdump -p` DLL imports; clean-VM baseline checks; offline firewall script log `baseline net: 200` → `net with outbound block: blocked` → `compile shard rc=0`, `compile driver rc=0`, `link rc=0`, `run rc=0`, `restored outbound net: 200`. Host: `python3 -m unittest tests.builder.test_spike5_fixture -v` → OK; full suite 79 OK. Local-only toolchain zip/extracted tree under temp dir (not tracked).
- **Verification observed:** `python3 -m unittest discover -s tests` → `Ran 79 tests ... OK`; `python3 scripts/check_clean_room.py` → 0 violations (run before commit). Note: VM is Windows 11 **Arm64**; the x86-64 toolchain and x86-64 exe ran under Windows x64 emulation, so native x64 clean-VM revalidation stays a Phase 9 release gate.
- **Files changed (tracked):** `docs/ADR/ADR-0002-local-aot-builder.md`, `tests/builder/__init__.py`, `tests/builder/test_spike5_fixture.py`, `tests/builder/spike5/__init__.py`, `tests/builder/spike5/{qs_runtime.h,qs_runtime.c,driver.c,make_shard.py}`, `AGENTS.md`.
- **Local artifacts created (ignored):** Windows VM state/toolchain zip/extracted toolchain and synthetic generated C under temp; no game data touched.
- **Clean-room check:** `python3 scripts/check_clean_room.py --staged` to run before commit; all tracked files are original source/docs/tests, no generated lifted C committed.
- **Blockers / unknowns:** Spike 4 (ANGLE → D3D11 window/GLES context/synthetic shaders/PVRTC decode) and Spike 6 (host audio/video) remain pending; D-007 stays provisional. Full third-party notice audit and toolchain bundle trimming remain before Builder packaging (§5.13); native x64 VM revalidation is a release gate.
- **Next agent should:** continue Phase 2 with Spike 4 (start with ANGLE/D3D11 capability probe and host-independent PVRTC decode sub-spike) and Spike 6 (audio backend/format decode), or begin NA-10 Phase 3 scaffolding only once §5.6 exit criteria are met.

### 2026-12-19 — Phase 2 slice 7: Spike 4 ANGLE/D3D11 + PVRTC (build mode agent, OpenCode)

- **Scope / Next Action ID:** NA-09 (Phase 2) — Spike 4 (graphics/ANGLE/GPU/PVRTC) + host-independent PVRTC1 4bpp decode model; ADR-0004 accepted for graphics; D-007 locked.
- **Result:** Passed the synthetic ANGLE→D3D11 graphics spike on the clean Windows 11 Arm64 VM (x86-64 exe under x64 emulation). Used Qt5.15.2 wheel ANGLE DLLs (ANGLE 2.1.0, `libEGL.dll`/`libGLESv2.dll`/`d3dcompiler_47.dll`, local temp only) through `EGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE`: EGL 1.4, `GL_RENDERER=ANGLE (Microsoft Basic Render Driver Direct3D11 vs_5_0 ps_5_0)` (VM GPU is display-only DOD → D3D11 WARP), GLES 2.0, GLSL ES 1.00. Compiled/linked a synthetic GLSL ES shader, sampled a synthetic 2×2 RGBA texture into a 16×16 FBO and the pbuffer default framebuffer; all four expected corner pixels matched in both targets, `glGetError=0`. Extensions: `has_pvrtc=0`, `has_etc1=1` — confirms PVRTC software decode/transcode is required. Added `runtime/pvrtc.py` (PVRTC1 4bpp scalar decoder per Khronos Data Format 1.4 §24.2) + `tests/gfx/test_pvrtc.py` (7 synthetic tests; opaque/translucent color expansion, modulation weights/positions, punch-through alpha). On the VM a C port decoded synthetic 16×16 PVRTC standard and punch-through fixtures, uploaded decoded RGBA, rendered to FBO and default framebuffer; all 256 pixels matched in all four passes; `glGetError=0`. Win32 HWND creation succeeded but `eglCreateWindowSurface` returned `EGL_BAD_SURFACE` (0x300e) in this old ANGLE build/session (also interactive), so pbuffer default framebuffer was used; interactive HWND/swapchain revalidation remains Phase 6. Hardware GPU acceleration not exercised (WARP only); production ANGLE build/pin + license review remains.
- **Evidence:** VM SSH output: EGL/GLES strings above; FBO/default readback OK; PVRTC std/punch FBO/default all 256 pixels match; `RESULT=PASS`. Host: `python3 -m unittest tests.gfx.test_pvrtc -v` → 7 OK. Local spike C executable/DLLs/headers kept under temp dir only (not tracked).
- **Verification observed:** `python3 -m unittest discover -s tests` → 86 tests OK; `python3 scripts/check_clean_room.py` → 0 violations (run before commit).
- **Files changed (tracked):** `runtime/pvrtc.py`, `tests/gfx/__init__.py`, `tests/gfx/test_pvrtc.py`, `docs/ADR/ADR-0004-graphics-audio-host-stack.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** temp ANGLE DLLs/Khronos headers/spike C/executable on host + VM; no game data touched.
- **Clean-room check:** `python3 scripts/check_clean_room.py --staged` to run before commit; only original code/tests/docs tracked, no generated/third-party binaries.
- **Blockers / unknowns:** Spike 6 (audio path/mixer/decode + video decoder dependency + A/V clock) remains pending; hardware GPU + window swapchain and production ANGLE build/license audit remain Phase 6/9 follow-ups (U-06).
- **Next agent should:** run Spike 6 (audio/video) on the Windows VM (audio device present: High Definition Audio Device) to satisfy the last NA-09 gate, then move to NA-10 Phase 3 scaffolding.

### 2026-12-19 — Phase 2 slice 8: Spike 6 audio/video (build mode agent, OpenCode)

- **Scope / Next Action ID:** NA-09 (Phase 2) — Spike 6 (host audio path/mixer/decode + video decoder dependency + A/V clock); ADR-0004 completed; D-012 locked; Phase 2 closeout.
- **Result:** Passed Spike 6 on the clean Windows 11 Arm64 VM (x86-64 spike exes under emulation). **Audio:** miniaudio 0.11.26 (public domain/MIT-0) with WASAPI backend enumerated 1 playback / 1 capture device, default `Speakers (High Definition Audio Device)`; decoded synthetic tone440.wav (12,000 frames), tone660.wav (12,000 frames), tone440.mp3 (12,000 frames) to f32 stereo 48 kHz; equal-gain mix of the two WAVs produced checksum `e1c9f779` / RMS `0.044183`, matching an independent Python computation exactly; opened live device (`32-bit IEEE Floating Point`, stereo, 48 kHz) and streamed 24,960 frames in 52 callbacks with an audio-driven 30 fps clock reporting 13 frames due / next 14; `RESULT=PASS`. **Video/audio decode:** Media Foundation Source Reader (`CoInitializeEx`/`MFStartup`/`MFCreateSourceReaderFromURL` all S_OK) decoded synthetic `clip.mp4` (H.264 baseline 160×120@30 1 s + AAC 48 kHz mono) to RGB32 video (30 frames, 2,457,600 bytes, 81,920-byte padded buffers, checksum `8a4743a6`) and PCM16 audio (48 chunks, 98,304 bytes / 49,152 frames, checksum `e5eb3889`); `RESULT=PASS`. Added host-independent `runtime/avclock.py` + `tests/av/test_avclock.py` (8 tests: audio-driven frame clock at 30 fps & 30000/1001 fps, irregular callback sizes, float mix, s16 quantize/clamp). ADR-0004 updated to Accepted with full Spike 4 + Spike 6 evidence; D-012 added; Phase 2 marked complete. Dependencies/fixtures stayed local temp/VM paths only (no binaries/generated C tracked).
- **Evidence:** VM `audio_spike.exe` output (WASAPI/miniaudio decode/mix/stream lines above); VM `video_spike.exe` output (MF Source Reader HRESULTs + frame/audio counts/checksums); host `python3 -m unittest tests.av.test_avclock -v` → 8 OK; full suite 94 OK; clean-room scanner 0 violations.
- **Verification observed:** `python3 -m unittest discover -s tests` → `Ran 94 tests ... OK`; `python3 scripts/check_clean_room.py` → 0 violations (run before commit).
- **Files changed (tracked):** `runtime/avclock.py`, `tests/av/__init__.py`, `tests/av/test_avclock.py`, `docs/ADR/ADR-0004-graphics-audio-host-stack.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** temp miniaudio.h/ffmpeg fixtures/spike sources+executables on host & VM; no game data touched.
- **Clean-room check:** `python3 scripts/check_clean_room.py --staged` to run before commit; only original code/tests/docs tracked.
- **Blockers / unknowns:** none for Phase 2 exit criteria. Phase 6/9 follow-ups: production ANGLE pin/license review + HW GPU/window swapchain revalidation; miniaudio notice audit; exact game audio/video codecs (U-07/U-08); Media Foundation codec availability on clean target; native x64 VM revalidation (Spike 5 caveat).
- **Next agent should:** start **NA-10 (Phase 3 scaffolding)** per §5.7 — CMake/Cargo workspace, strict-FP presets, CLI skeletons (`qs-ipa`, `qs-lift`, `qs-diff`, `qs-run`), synthetic fixture pipeline, shard codegen, VA manifest/crash mapping, Builder backend MVP.

### 2026-12-19 — Phase 3 slice 1: CMake runtime core, CLI tools, Builder backend MVP + synthetic E2E (build mode agent)

- **Scope / Next Action ID:** NA-10 (Phase 3 scaffolding), slice 1; claim taken in §12 for `tools/`, `runtime/c/`, `tests/c/`, `tests/builder/`, `CMakeLists.txt`, `CMakePresets.json`, `AGENTS.md` and cleared at end of session.
- **Result:** Added the strict-FP CMake build (`CMakeLists.txt`, presets `dev-local`, `dev-win-x64`, `release-win-x64`) building the C runtime core (`runtime/c/qs_runtime.[ch]`: `QsCpu`, explicit flag helpers, bounds-checked 64 KiB guest arena, scalar VFP helpers) and VA-map crash symbolizer (`runtime/c/qs_crash.[ch]`, `qs-symbolize` CLI), with CTest `qs_runtime_tests` (`tests/c/test_runtime.c`). Added CLI tools `tools/qs_build.py` (Builder backend MVP CLI), `tools/qs_ipa.py` (inspect/validate), `tools/qs_lift.py` (manifest-driven codegen), `tools/qs_diff.py` (lifted exe vs reference interpreter), and explicit `tools/qs_run.py` skeleton. Added `tools/qs_builder/`: strict IPA validation (ZIP, bundle id/version, thin ARMv7, `cryptid == 0`, registered fingerprint, disk check), error taxonomy codes (`E_BAD_ARCHIVE`, `E_WRONG_BUNDLE`, `E_ENCRYPTED`, `E_UNSUPPORTED_SLICE`, `E_UNKNOWN_FINGERPRINT`, `E_INSUFFICIENT_DISK`, `E_LIFT_FAILURE`, `E_COMPILER_FAILURE`, `E_LINK_FAILURE`, `E_CANCELLED`), truth-only NDJSON events (rejects `percent`/`eta*` fields), synthetic Mach-O analysis via the Phase 1 parser (`LC_FUNCTION_STARTS` decode → function manifest), sharded codegen using the repo lifter (`void qs_fn_<VA>(QsCpu* cpu)`), generated dispatch/vector host, VA map, parallel shard compile with cache/resume, and cancel. Synthetic E2E (`tests/builder/fixture.py`, `tests/builder/test_builder_mvp.py`) builds a synthetic IPA/Mach-O with 4 Thumb functions (including scalar VFP), runs the full job to a local exe, and verifies its output matches the reference interpreter; the built exe also symbolizes a guest PC via the VA map; second run reuses all shard objects; cancel mid-lift reports `E_CANCELLED`; CLI tools pass end-to-end.
- **Evidence:** `cmake --preset dev-local && cmake --build --preset dev-local && ctest --preset dev-local` → build OK, `qs_runtime_tests` passed; `python3 -m unittest tests.builder.test_builder_mvp -v` → 12 OK; `python3 -m unittest discover -s tests` → 106 OK; `python3 scripts/check_clean_room.py` → 0 violations (after renaming tracked map fixture to `tests/c/sample_map.txt`).
- **Files changed (tracked):** `CMakeLists.txt`, `CMakePresets.json`, `runtime/c/{qs_runtime.h,qs_runtime.c,qs_crash.h,qs_crash.c,qs_symbolize_main.c}`, `tests/c/{test_runtime.c,sample_map.txt}`, `tools/__init__.py`, `tools/{qs_build.py,qs_ipa.py,qs_lift.py,qs_diff.py,qs_run.py}`, `tools/qs_builder/{__init__.py,errors.py,events.py,ipa.py,lift.py,diff.py,job.py}`, `tests/builder/{fixture.py,test_builder_mvp.py}`, `AGENTS.md`.
- **Local artifacts created (ignored):** `build/dev-local/`; test temp dirs under system temp; no game data touched.
- **Clean-room check:** `python3 scripts/check_clean_room.py` → checked 74 files, 0 violations; staged scan run before commit.
- **Blockers / unknowns:** Rust toolchain (`cargo`/`rustc`) and `ninja` are not installed on this Mac, so the Cargo workspace and Windows presets were not built here; no real game binary was used in this slice (synthetic fixture only); `qs-run` runtime launcher awaits Phase 4. See U-20.
- **Next agent should:** continue NA-10 with the Cargo workspace for Rust tooling, CI workflow, and a real-binary manifest smoke run in a local ignored workspace, or start Phase 4 loader/decoder work per §5.8.

---

## 12. Active Work / Claims

> Before starting, add a row. Clear it when done or abandoned. Do not edit files claimed by another active agent without coordination.

| Agent / session | Scope | Files claimed | Started | Status |
|---|---|---|---|---|
| — | — | — | — | — |

---

## 13. Next Actions

> Execute in order unless dependencies allow safe parallel work with disjoint files. When an action completes, log it in §11, update §3/§5/§14 as needed, and check it off or replace it with follow-up actions.

- [x] **NA-01 — Initialize repository hygiene (Phase 0).**
  - Initialize git at the workspace root (or confirm the chosen repo root); create `.gitignore`.
  - Ignore `local_inputs/`, `local_run/`, `build/`, OS junk, compiler caches, and generated/game-derived artifacts. Keep `ghidra/scripts/`, `scripts/`, `docs/`, source/test dirs tracked.
  - Acceptance: `git check-ignore -v local_inputs local_run build` reports matches; `git status --short` shows only intended files (`AGENTS.md` and new hygiene files).
  - **Completed 2026-12-18:** initialized branch `main`; `.gitignore` rules verified; see §11 entry.

- [x] **NA-02 — Implement clean-room leak scanner (Phase 0).**
  - Create `scripts/check_clean_room.py` supporting `--staged`, `--history`, and `--release PATH`; extension allowlist, binary/MIME sniff, size cap, generated-artifact patterns.
  - Add a self-test with a synthetic violation (no game data).
  - Acceptance: passes on clean tree; fails on synthetic copied binary/large generated file; documented usage in §6 or docs.
  - Note: git pre-commit hook/CI wiring follows once git exists.
  - **Completed 2026-12-18:** scanner + 8 synthetic tests + `.githooks/pre-commit` + docs; see §11 entry.

- [x] **NA-03 — Finalize Phase 0 / M0.**
  - After NA-01/NA-02 pass, create ignored `local_inputs/triage/` if needed; write commit-safe `docs/PHASE0_REPORT.md` summarizing §4 evidence and Go decision; record M0 complete in §3 and §11.
  - Acceptance: §3 M0 = Complete; no game data tracked.
  - **Completed 2026-12-18:** M0 = Complete; `docs/PHASE0_REPORT.md` written; local notes under ignored `local_inputs/triage/`; see §11 entry.

- [x] **NA-04 — Phase 1 analysis environment.**
  - Create local ignored analysis environment under `local_inputs/` (Ghidra unavailable on macOS host without Java → REA/Hopper + original Python/`objdump` scripts); import executable read-only from local staging; record tooling/settings.
  - Original export scripts tracked under `scripts/phase1_manifest.py`, `scripts/phase1_imports.py`, `scripts/phase1_hazards.py`; local manifests under `local_inputs/manifests/`.
  - Acceptance: analysis completes; ObjC class/category/protocol counts cross-check with §4 (208/8/58); no derived exports tracked.
  - **Completed 2026-12-18:** manifests generated, counts cross-checked, synthetic tests added; see §11 entry and `docs/PHASE1_FINDINGS.md`.

- [x] **NA-05 — Trace boot-to-first-frame seam.**
  - From `LC_MAIN entryoff 0xbd4fed`, identify `main`, `UIApplicationMain` target/delegate, launch/root view/controller, EAGL/display-link callbacks, engine init/update/render/input/audio/pause/shutdown callbacks.
  - Acceptance: commit-safe seam table in `docs/PHASE1_FINDINGS.md` with VAs and evidence; unknowns recorded in §14.
  - **Completed 2026-12-18:** seam mapped end-to-end; `mUpdateMode` = 4; `Present:` dispatch corrected (§4.4); `-[GameDelegate drawView:]` state machine annotated (§4.5); lifecycle/input/audio/shutdown callbacks captured. Remaining (deferred): exact first-frame present `blx` = Phase-4 runtime trace.

- [x] **NA-06 — Freeze and classify all imports + ObjC metadata (Phase 1).**
  - Produce local manifest for all 1,138 imports; classify per §5.5 task 4; list ObjC runtime imports (36 by libobjc ordinal; 30 called) and 208 classes/8 categories/58 protocols; note `objc_msgSend_stret`, `Super2`, block symbols.
  - Acceptance: import classification table complete; `docs/STUB_REGISTRY.md` seeded with categories/status for reached boot-path imports.
  - **Completed 2026-12-18:** all 1,138 classified (0 unknown); 16 boot-path stubs reconciled; `docs/STUB_REGISTRY.md` seeded. Per-symbol status implementation is a Phase-5 task.

- [x] **NA-07 — Hazard census (Phase 1).**
  - ARM vs Thumb mix; Thumb-2 IT; jump/switch tables; VFP/NEON/FPSCR; atomics/exclusives; `svc`/system regs; SJLJ call sites; `longjmp`; TLS/TLV; self-modifying/JIT checks.
  - Acceptance: §5.5 hazard list has counts, examples/VAs, and risk implications; critical unknowns escalated.
  - **Completed 2026-12-18:** Thumb-only + ARM-cluster census complete; SJLJ call-site counts + `__gcc_except_tab` ~2,819 LSDA entries censused; TLS/TLV confirmed absent. Per-function landing-pad mapping + FP test vectors are Phase-2 spikes.

- [x] **NA-08 — Feature / middleware / adaptation census + fingerprint (Phase 1).**
  - Confirm GLES version/extensions/shader versions/texture formats; audio/video API usage; StoreKit/GameKit/iAd/social/permissions/network/GameController usage; Havok version evidence; `Voxarch2` inspection; candidate hook VAs; executable SHA-256/code-section fingerprint(s).
  - Acceptance: tables in `docs/PHASE1_FINDINGS.md`; all U-items updated or resolved; A1–A12 candidate hooks listed with evidence status.
  - **Completed 2026-12-18:** fingerprint recorded; dynamic-service (`NSClassFromString`) census (§5.1b); input + social/network SDK surfaces (§5.1c); GLES shader/texture-format census (§5.2); Havok 2012.1.x evidence; `Voxarch2` `flag=1` codec characterized; A1–A12 refined. Remaining (deferred): `flag=1` exact algorithm + inner payload layouts + GLES runtime-format reachability = Phase 6.

- [x] **NA-09 — Phase 2 ADRs + spikes.**
  - Write ADR-0001…0006; run ABI, lifter micro, SJLJ, graphics/ANGLE/PVRTC, builder toolchain clean-VM, and audio/video spikes per §5.6.
  - Acceptance: ADRs accepted; D-007/D-008 locked or pivoted; tests for ABI and spikes exist; exit criteria of §5.6 observed.
  - **Completed 2026-12-19:** all six ADRs accepted (0001–0006); spikes 1–6 passed with synthetic tests under `tests/abi`, `tests/lift`, `tests/sjlj`, `tests/gfx`, `tests/builder`, `tests/av`; D-007/D-008/D-012 locked; 94 tests OK. Native x64 clean-VM revalidation remains a Phase 9 release gate.

- [ ] **NA-10 — Phase 3 scaffolding.**
  - Only after NA-09: create CMake/Cargo workspace, CLI skeletons, synthetic fixture pipeline, CI, shard codegen, VA manifest/crash mapping, Builder backend MVP per §5.7.
  - Acceptance: clean clone builds/tests; synthetic E2E passes; clean-room scan passes.
  - **Slice 1 completed 2026-12-19:** CMake build/presets + `runtime/c` core + crash symbolizer + CTest; `tools/` CLIs + `tools/qs_builder` Builder backend MVP (validation, events, manifest-driven shard codegen, VA map, parallel compile/cache/resume/cancel); synthetic E2E builds a local exe matching the interpreter and passes CLI checks. Remaining → NA-10b.

- [ ] **NA-10b — Phase 3 remainder.**
  - Cargo workspace for Rust Builder tooling; CI workflow (CMake + Python tests + clean-room scan); native x64/Windows validation of CMake presets + bundled-toolchain path; real-binary manifest smoke run in a local ignored workspace; `qs-run` launcher after Phase 4 loader; Tauri GUI later per §5.14.

---

## 14. Open Unknowns

> Every unknown needs a probe and an owner once work starts. Do not resolve by guessing. Mark `Resolved` with evidence reference when confirmed.

| ID | Unknown | Probe | Blocking |
|---|---|---|---|
| U-01 | **Partially resolved** — entry → delegate → engine init → view/GL setup → animation/update loop mapped (§4.4, `docs/PHASE1_FINDINGS.md` §4); `mUpdateMode` resolved = 4 (one-shot `drawViewEventPump:`; `startAnimation` mode switch 1..4 decoded); `Present:` dispatch mechanism mapped + VA corrected (§4.4: vtable `0xeea288` slot `0x2c` → thunk `0xbdd754` → `+[AppDelegate Present:]` `0xbf4888` → `-[AppDelegate Present:]` `0xbf5c5c`). Remaining: exact first-frame present `blx` (`vtable[+0x2c]`, 671 static sites), `GameDelegate drawView:` branch, shutdown/input/audio callbacks | Interpreter/runtime trace with shim logs to resolve the object identity at the `vtable[+0x2c]` dispatch | Phase 4–5 |
| U-02 | **Partially resolved** — 48,585 function starts: 48,503 Thumb + 82 ARM in 2 clusters (11,766 B, 12 unique procedures). A reference interpreter now exists (`lifter/interpret.py`) but covers only a Thumb-1 subset so far | Runtime coverage trace on interpreter to freeze executed instruction families | Lifter scope |
| U-03 | **Partially resolved** — 257,935 Thumb SIMD/FP instructions, 1,573 ARM; 8,175 FP-control refs; 36,333 LDREX/STREX; 74,078 DMB; 0 system/SVC. ABI-level FP convention **resolved** (ADR-0003: softfp, FP in core registers, no HFA). Scalar VFP arithmetic/compare lowering **proven** (Spike 2 continuation: `vadd/vsub/vmul/vcmp` single+double, IEEE-754 + NaN/±0/subnormal, FPSCR→NZCV). Remaining: FPSCR *control* (rounding mode/FTZ/denormal), `vmov`/`vcvt`, NEON vector ops | Synthetic FP vector probes + FPSCR-write xrefs (Phase 4) | FP/NEON lowering |
| U-04 | **Partially resolved** — SJLJ call sites 6,394/6,371/6,397; `__cxa_*` call counts recorded; `__gcc_except_tab` (~2,819 ARM-EABI-SJLJ LSDA entries) censused. Spike 3 proved the unwind/restore state machine (`runtime/sjlj.py`); remaining: per-function LSDA landing-pad *mapping* + exact `jmp_buf` layout | Parse `__gcc_except_tab` LSDA entries + synthetic SJLJ stress test | SJLJ manager/lifter |
| U-05 | **Partially resolved** — `libstdc++.6` 234 imports (175 called, 60,312 sites); exact reached-symbol set pending. ABI probe done; ADR-0003 pins the `__cxa_*`/SJLJ/`operator new`/RTTI shim model | Xrefs to each import; ABI probes (NA-09) | C++ shim layer |
| U-06 | **Partially resolved** — GLES 128 imports (120 called, 448 sites); 8 extension/capability probes identified; texture-format census done (PVRTC v1+v2/ETC1/ATC/S3TC-DXT/paletted); shader pipeline confirmed (GLSL ES via 383 `.glml`). Spike 4 passed on Windows VM with ANGLE→D3D11 WARP: GLES2/GLSL ES 1.00 shader + synthetic texture FBO/default readback; ANGLE exposed ETC1 but **not** PVRTC → software PVRTC1 4bpp decode model + VM decode/upload test passed. Remaining: runtime-format reachability + exact `glTexImage2D`/`glCompressedTexImage2D` codes, hardware GPU/window swapchain, `.glml` format | Phase 6 runtime census + GPU hardware validation | Graphics/Phase 6 |
| U-07 | **Resolved (static)** — AudioToolbox/AudioSession/AudioUnit 12/12 imports called (39 sites); MediaPlayer 10 imports/0 calls; AVFoundation & OpenAL unreferenced. Host audio path Spike 6 passed: miniaudio 0.11.26 WASAPI, WAV/MP3 decode+mix+stream on clean Windows VM. Exact game audio codecs remain a Phase 6 asset/trace question | Codec/stream format probe during Phase 6 | Audio shim scope |
| U-08 | **Resolved (API-level)** — Video = MediaPlayer `MPMoviePlayerViewController` (dynamic) + `MPMoviePlayerController`/notifications; music = `MPMusicPlayerController` (`iPodMusicPlayer` play/pause). No AVFoundation/OpenAL. Host decode Spike 6 passed: Media Foundation Source Reader decoded synthetic H.264/AAC MP4 to RGB32/PCM16; FFmpeg LGPL is documented fallback only if Phase 6 codec probe requires it. Exact game codecs/containers = Phase 6 | Codec probe Phase 6 | Video/cutscenes |
| U-09 | **Partially resolved** — 571 `hk*` symbols; compat banners `Havok-3.0.0`/`3.1.0` + build path `.../Gameloft/2012_1_Release/...` → **Havok 2012.1.x** (hypothesis); exact patch + runtime boundary unresolved | Local runtime/init trace + RTTI/vtable mapping | FP testing focus/risk |
| U-10 | **Partially resolved** — `Voxarch2` 13-archive census complete; `flag=1` codec **partially characterized** (custom, not zlib/LZ4; small entries `stored=original+1` 1-byte-tag, `texts.g4` 15-byte records). Not blocking (game's own reader decompresses). Inner `.bdae`/`.hkt`/`.mpc` layouts open | Runtime read trace (Phase 6); inspect inner containers read-only if needed | Asset census/texture-audio decode scope |
| U-11 | **Resolved (API-level)** — StoreKit linked-but-unused (4 class bindings, 0 static calls, 0 `SK*` strings); purchases via custom **IGP** layer + Gaia analytics | IGP-layer flow trace Phase 6 | A1 implementation |
| U-12 | **Partially resolved** — GameController still weak/0-call (only `@"GCController"` block string); CoreMotion `CMMotionManager` *used* (motion setup in `drawView:`). GameController not confirmed active | Input responder trace | Input architecture |
| U-13 | **Partially resolved** — bundle: `UIRequiredDeviceCapabilities [gamekit, gyroscope, armv7, opengles-2]`, MinimumOS 6.0, `UIApplicationExitsOnSuspend=YES`, portrait + landscape L/R; embedded code-signature entitlements not parsed | Parse code-signature entitlements read-only if needed | Startup device shims |
| U-14 | **Partially resolved** — no `mprotect`/`vm_protect` imports; 0 `svc`/`mrs`/`msr` in Thumb/ARM; `_dlopen` 1 and `_dlsym` 1 call sites pending xref check; `_syscall` 42 sites | Xref of `dlopen`/`dlsym` sites + loader memory-write audit | Loader/emulation |
| U-15 | **Resolved (current supported build)** — executable SHA-256 + code-section fingerprint recorded (§4.4); no other variants checked | Re-run manifest extractor if another IPA variant is supplied | Builder validation/hook safety |
| U-16 | **Partially resolved** — clean Windows 11 VM Spike 5 passed with pinned `llvm-mingw-20261215-ucrt-x86_64` (Clang 23.1.8 + `ld.lld` + UCRT sysroot): compiled a lifted synthetic C shard + prebuilt runtime library offline into a standalone x86-64 exe (imports only KERNEL32 + UCRT). Remaining: full third-party notice/SPDX audit and bundle trimming; VM was Arm64 running x64 via emulation (native x64 clean-VM re-check is Phase 9 release gate) | Release packaging audit (§5.13) + native x64 VM rerun | Builder packaging |
| U-17 | Actual guest memory layout/static initialization requirements and dyld init order | Ghidra `__mod_init_func` listing + xrefs; interpreter boot trace | M2 |
| U-18 | **Partially resolved** — Input surfaces mapped: touch `GenericView` (4 responders) → engine; keyboard `AppDelegate keyPressed:`; semantic `GameDelegate buttonEventGet:` `0x10e40`. Exact touch→action + multi-touch/gesture + tutorial flows need engine input-consumer trace (Phase 6) | Engine input-consumer trace on interpreter | A5/A12/input mapping |
| U-19 | **New** — composite *argument* marshalling: clang `armv7-apple-ios` tight-packs members (no even-register alignment for 64-bit members), while the AAPCS32 spec text phrases it as "store-to-memory + LDM". Agrees for uniform-member structs (`CGRect`/`CGPoint`/`CGSize`), differs for mixed 4/8-byte-member structs | Re-verify against the actual binary in Phase 5 for any import taking a mixed-member struct | Bridge codegen (Phase 4–5) |
| U-20 | **New** — Phase 3 tooling has not been built or run with `cargo`/`rustc`/`ninja` (absent on the Mac host); the Windows CMake presets (`dev-win-x64`, `release-win-x64`) and Rust builder workspace are unverified locally | Run CMake presets and Cargo workspace on the clean Windows VM once Rust/Ninja tooling is available | Windows build/CI |

---

## 15. Agent Handoff Template

Copy this into §11 when finishing a session:

```markdown
### YYYY-MM-DD — <short title> (<agent/session>)

- **Scope / Next Action ID:** <NA-xx / phase>
- **Result:** <what now works or what was learned; explicit if incomplete>
- **Evidence:** <commands, test names/results, VAs, local-only artifact paths; no proprietary content>
- **Verification observed:** <exact passing/failing output summary; do not claim unrun tests>
- **Files changed (tracked):** <paths>
- **Local artifacts created (ignored):** <paths/categories only>
- **Clean-room check:** <scanner command/result; state if scanner not yet available>
- **Blockers / unknowns:** <add to §14 or state none>
- **Next agent should:** <one concrete next step>
```

Also update, as applicable:

- §2 decision table (if a decision is added/changed)
- §3 current status/milestones
- §4 verified evidence (only confirmed facts)
- §12 Active Work (clear your claim)
- §13 Next Actions (check off/replace)
- §14 Unknowns (resolve/add)

---

## 16. Glossary

| Term | Meaning |
|---|---|
| **AOT** | Ahead-of-time compilation: lift ARMv7 to C, compile to x64 before the game runs |
| **A1–A12** | PC Adaptation Layer IDs (§5.15) |
| **Builder** | Player-facing desktop app that validates IPA, generates/locally compiles the game exe, and launches it |
| **Fingerprint** | Supported executable identity: SHA-256 of executable + code-section hashes; gates hook compatibility |
| **Guest** | The original ARMv7 iOS game code/data and its 32-bit address space |
| **HLE** | High-level emulation: host implementations of imported OS/framework APIs |
| **Host** | Native Windows x64 runtime, window/input/audio/save code around the guest |
| **M0–M9** | Project milestones in §3.4/§5.3 |
| **QsCpu** | Guest CPU state structure passed to lifted functions (`void qs_fn_<VA>(QsCpu*)`) |
| **SJLJ** | Set-jmp/long-jmp exception model used by this binary's libstdc++/ObjC runtime (`__Unwind_SjLj_*`) |
| **STUB_REGISTRY** | Living list of every imported symbol, its category, status, behavior, test, owner |
| **Voxarch2** | Format-2 `.g4` asset archive: 128-byte header, duplicated directory, name table, absolute-offset tiled payloads; inner `flag=1` codec unknown |
| **Rule Zero** | Non-negotiable clean-room/evidence rules in §0 |

<!-- END_OF_FILE -->

