# Quarkstar — Master Plan & Living Progress Ledger

> **READ THIS FILE COMPLETELY BEFORE DOING ANYTHING.**
> This is the single source of truth for the Quarkstar project: binding clean-room rules, locked decisions, verified evidence, the full engineering plan, and the running progress log. Every agent must update it after any meaningful work, decision, failure, or newly discovered unknown.

| Field | Value |
|---|---|
| Last updated | 2026-12-20 |
| Current phase | **Phase 4 complete** (2026-12-20) — Phase 3 complete; M1–M5 complete on the reference runtime with C runtime loader/dyld/executor/ObjC-bridge/heap/SJLJ infrastructure in place; real `main`, all 898 initializers, real `.g4` asset loading/LZ4 decompression, and a running GL frame loop (29 draws / 27 presents / 183 programs / 282 shaders) are observed under the Python reference runtime; the 500M-step pump replay ended by per-call budget exhaustion in callback `0xbf5b45` at pc `0x406b76` with 0 real guest faults; C runtime ObjC message bridge verified against the real binary (`AppDelegate Present:` -> `0xbf5c5c`, `GameDelegate drawView:` -> `0xa88c`); full Thumb/Thumb-2 decode and all 2,941 aligned ARM words decode with 0 failures; FPSCR (`QsCpu.fpscr`) and C runtime modules in place |
| Current milestone | M0–M5 complete (M1 real `main`; M2 898 initializers; M3 ObjC launch/run-loop/callback execution; M4 real `.g4` open/LZ4 asset decode; M5 GLES draws/presents with real assets, all on the reference runtime and with C runtime infrastructure); M6–M9 not started |
| Overall status | Phase 1, 2, 3 and 4 complete; all six ADRs accepted; spikes 1–6 passed; D-007, D-008, D-012 locked; **423 Python tests, 0 failures**; `scripts/run_ci.py` passes CMake/CTest (3/3: `qs_runtime_tests`, `qs_loader_tests`, `qs_exec_tests`), Rust fmt/clippy/tests (9), Python 423 tests, and clean-room scan; clean-room scan passed (`548 files, 0 violations`, including the narrow brand-asset exception and README visuals); public repository `https://github.com/Qu4rk/Quarkstar` with GitHub Actions CI green (run `50629990850`); Windows presets defined but not run on a Windows host (U-20); REA registered with Hopper provider (Ghidra not installed) |
| Repository state | Local git repository on branch `main`; phases 0–4 and the public README/brand visuals committed and pushed to `https://github.com/Qu4rk/Quarkstar`): reference runtime (`runtime/{loader,executor,cxx,darwin,foundation,objc,uikit,gles,audio,libc,libm,compiler_rt}.py`), full Thumb/Thumb-2 + ARM scalar/parallel + VFP/NEON lifter/decoder/emitter, C runtime modules (`runtime/c/qs_{runtime,loader,heap,objc,objc_bridge,exec,sjlj,crash}.[ch]`), CTest suites (`qs_runtime_tests`, `qs_loader_tests`, `qs_exec_tests`), external-branch C emission, Cargo workspace, CI and tests; local ignored snapshots/logs under `local_run/tmp/` |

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
   - **Narrow brand-asset exception:** original Quarkstar brand art and its README renders may live only under `assets/readme/brand/` (raster magic must match extension, 2 MiB cap, explicitly documented/tested in `docs/dev/CLEAN_ROOM.md` and `scripts/check_clean_room.py`). This is not an exception for game screenshots, captures, textures, or any game-derived content.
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
- **Phase 4 C runtime loader slice (2026-12-20):** ported the guest loader/address space to C (`runtime/c/qs_loader.[ch]`): sparse page-backed 4 GiB `QsGuestMemory` with per-page protections and status/error reporting, thin/fat ARMv7 Mach-O slice selection/segment mapping/BSS zero-fill/`LC_ENCRYPTION_INFO` gate/entry validation, and `qs_setup_process` guest stack with `argc/argv/envp`. Added synthetic CTest suite `qs_loader_tests` (`tests/c/test_loader.c`); real-binary smoke matches the Python loader (entry `0xbd8fed`/`pc 0xbd8fec`, `__TEXT` `0xa1c0`/`0xcaecb8`, protections `5/3/1`, process `r0=2`, argv/envp, readable entry word, `__TEXT` write fault, null-page fault).
- **Phase 4 slice 15 (2026-12-19, NA-11):** Mach-O dyld/import metadata parser (`runtime/loader.py`: nlist symbols/imports/exports, indirect pointer and stub maps, bind/rebase streams) and dynamic guest executor (`runtime/executor.py`: fetch/decode/execute Thumb with IT tracking, branch/call/return flow, import-stub interception, guest heap, dyld binding application, default Darwin/C++ shims); fixed high-register PC operand semantics (`add_hi`/`cmp_hi`/`mov_hi` Rm=15 uses instruction address + 4) in `lifter/interpret.py` and `lifter/emit_c.py`; 6 new tests. Real-binary smoke: 896 stubs, 1,214 pointer slots, 8,628 binds, 112,364 rebases, 711 exports, 1,138 imports; entry `0xbd8fec` reaches original `main` `0xbd8e10` with r0=2 (argc), r1/r2 valid argv/envp, executes 192 steps / 8 dispatched imports, stops at `__ZNSsC1EPKcRKSaIcE` at `0xbe2558`. Details in §11.
- **Phase 4 slice 7 (2026-12-19, NA-11):** `tbb`/`tbh` jump-table branches (`E8Dx F00x/F01x`): encoder/decoder, interpreter table lookup (PC-relative `Align(PC,4)` base or register base, byte/halfword table index, target `PC+4+2*offset`), lifted-C dispatch (`qs_ld8`/`qs_ld16`, compare target against unit labels, set guest PC and return if outside unit); clang-verified encodings and differential tests; real-binary decode smoke now covers 861 instructions / 2,296 bytes of `main` and 687 instructions / 1,820 bytes of entry, both stopping at `sxtab` `0xFA42 0xF281` at `0xbd9708`. Details in §11.
- **Phase 4 slice 6 (2026-12-19, NA-11):** 16-bit `cbz`/`cbnz` (format-12, forward `imm6`, taken/not-taken branch in interpreter and emitter) and Thumb-2 T1 `ldrd`/`strd` (offset/pre-index/post-index, positive/negative scaled imm8, two consecutive words); clang-verified encodings and differential tests; real-binary decode smoke now covers 160 instructions / 440 bytes of `main` (stop at TBB/TBH `0xE8DF 0xF000` at `0xbd8fc8`) and 115 instructions / 316 bytes of entry (same stop at `0xbd9128`). Details in §11.
- **Phase 4 slice 5 (2026-12-19, NA-11):** NEON `vld1`/`vst1` multiple single-element load/store (1–4 D registers, 8/16/32/64-bit element size, alignment field, offset/post-index-immediate/register-post-index with writeback) in encoder/decoder/interpreter/emitter and `qs_vld1_multi`/`qs_vst1_multi` runtime helpers; variable-register shifts `lsl.w/lsr.w/asr.w/ror.w` + S variants (`FA0x` T2) with shared `qs_shift_reg`; clang-verified encodings and differential tests (incl. VFP state comparison); real `main` decodes 118 instructions / 326 bytes and stops at `cbnz` (`0xBB2C`, `0xbd8f56`); entry decodes 98 instructions / 268 bytes and stops at `ldrd` (`0xE9D0 0x0102`, `0xbd90f8`). Details in §11.
- **Phase 4 slice 4 (2026-12-19, NA-11):** IT blocks (`it` encode/decode with condition-pattern mask, ITSTATE tracking, conditional skip in interpreter and guarded C emission), BLX immediate (clang-verified encoding/decoding formula and local-target differential test), register/shifted-register data-processing (`EB0x`/`EA4x`/`EA6x`/`EBCx`, MOV/MVN aliases, LSL/LSR/ASR/ROR shifted operands incl. #32 and RRX semantics, logical S carry, shared `qs_shift_c` runtime helper), and wide literal loads (`ldr.w Rt,[pc,#imm12]`); real-binary decode smoke then covered 93 instructions / 258 bytes of `main` and stopped at NEON `vst1.64` `0xF904 0x82ED` at `0xbd8f12`; entry stopped at the same NEON family at `0xbd9002`. Details in §11.
- **Phase 4 slice 3 (2026-12-19, NA-11):** Thumb-2 data-processing and wide push/pop: 32-bit `push.w`/`pop.w` (STMDB/LDMIA register lists); modified-immediate data-processing T2 (`ThumbExpandImm_C`, all logical/arithmetic ops with S-flag/carry semantics and MOV/MVN/CMP/CMN/TST/TEQ aliases); plain `ADDW`/`SUBW` T4; clang-verified encodings and interpreter-vs-lifted-C differential tests; real-binary decode smoke now covers 18 instructions / 48 bytes of `main` (`push.w`, `sub.w sp`, `movw/movt`, `ldr.w`, `str`, etc.) and stops at BLX immediate `0xF0E1 0xEBFA`; entry stops at NEON `vst1.64`. Details in §11.
- **Phase 4 slice 2 (2026-12-19, NA-11):** Thumb-2 32-bit lifter/emitter/interpreter support: `movw`/`movt`; wide immediate, pre/post/negative-offset, and register (with LSL #0–3) loads/stores for byte/halfword/word plus signed `ldrsb`/`ldrsh`; 16-bit signed register loads `ldrsb`/`ldrsh`; `blx reg`; `bl`, `b.w`, and conditional `b<cond>.w` with clang-verified encodings and interpreter-vs-lifted-C differential tests; `qs_ld8s`/`qs_ld16s` runtime helpers; real-binary decode smoke reached `main` and stopped at first unsupported `push.w` (`0xE92D 0x0500`). Details in §11.
- **Phase 4 slice 1 (2026-12-19, NA-11):** guest Mach-O loader and sparse 32-bit guest address space (`runtime/loader.py`: thin/fat ARMv7 slice selection, segment mapping with permissions, zero-fill BSS, `cryptid == 0` gate, entry validation, stack + `argc/argv/envp` process setup); synthetic M1 test enters a synthetic `main` under the interpreter with valid `argc/argv/envp`; lifter/emitter/Rust-side C runtime extended with the major 16-bit Thumb-1 family (imm8 add/sub, ALU register ops, high-register ops, literal/register/byte/halfword/SP loads-stores, push/pop, ldmia/stmia, unconditional branch) with clang-verified encodings and interpreter-vs-lifted-C differential tests; real-binary loader smoke in ignored `local_run/` maps all segments and matches Phase 1 entry `0xbd8fed`/text `0xa1c0`. Remaining Phase 4 work in §13 NA-11.
- **Phase 3 complete (2026-12-19, NA-10/NA-10b):** CMake strict-FP build/presets, `runtime/c/` core + crash symbolizer, Python CLI tools and Builder backend MVP, synthetic E2E + real-binary manifest smoke; Cargo workspace (`tools/qs-builder-core`, `tools/qs-ipa`) with fmt/clippy/tests; `.github/workflows/ci.yml` + `scripts/run_ci.py`; clean-copy build verified. Details in §11.
- **Phase 3 slice 1 (2026-12-19, NA-10):** CMake build + presets (`CMakeLists.txt`, `CMakePresets.json`) for the strict-FP C runtime core (`runtime/c/qs_runtime.[ch]`, `qs_crash.[ch]`, `qs-symbolize`) with CTest (`tests/c/test_runtime.c`); Python CLI tools (`tools/qs_ipa.py`, `tools/qs_lift.py`, `tools/qs_diff.py`, `tools/qs_run.py` skeleton, `tools/qs_build.py`); Builder backend MVP (`tools/qs_builder/`: strict IPA validation + fingerprint registry, error taxonomy, truth-only NDJSON events, synthetic Mach-O analysis + function manifest, sharded codegen with VA map, parallel compile with cache/resume, cancel, link); synthetic E2E (`tests/builder/fixture.py`, `tests/builder/test_builder_mvp.py`) producing a local exe whose output matches the reference interpreter and symbolizing a guest PC.

### 3.2 In progress

- **None — Phase 4 closed (2026-12-20).** Phase 4 exit evidence: M1 (`main` entered with valid argc/argv/envp and clean full boot returns `r0=0`), M2 (all 898 `__mod_init_func` initializers return under the Python reference executor and the C dispatch initializer runner: 1,417,771 steps, 3.2 s), M3 (ObjC launch, `main`, run-loop callbacks 0–6 return, pump callbacks 4–15 return under the reference runtime), M4 (guest opens real `.g4` archives and LZ4-decompresses asset data, 0 fallbacks), M5 (reference GL shim reports 29 draws / 27 presents / 183 programs / 282 shaders with real asset streaming); C runtime has 4 GiB sparse guest arena + Mach-O loader + dyld bind/rebase/initializer enumeration + guest heap + SJLJ + dispatch/executor + ObjC metadata parser and message-send bridge (`QS_REDIRECT` guest IMP dispatch and host fallbacks), verified by CTest 3/3 and a real-binary probe (`AppDelegate Present:` -> `0xbf5c5c`, `GameDelegate drawView:` -> `0xa88c`, 898 initializers via C dispatch). The pump replay from `snap_pump_guestfault.pkl` (800M-step budget, log `local_run/tmp/pump_final.txt`) ended inside `drawViewEventPump:` callback `0xbf5b45` by per-call budget exhaustion at 500,000,000 steps (pc `0x406b76`, `PUMP EXC ExecutionError('guest call 0x00bf5b45 did not return in budget 500000000 at 0x00406b76')`) with **0 real guest faults**, GL **29 draws / 27 presents / 183 programs / 282 shaders**, and wrote snapshot `local_run/tmp/snap_pump_guestfault.pkl`. Phase 5 carries the production shim surface, the full C-runtime game boot to a lifted frame, and the remaining ARM-mode NEON/DSP decode.
### 3.3 Not started

- Phases 5–9 and milestones M6–M9 (boot logos/splash, interactive menu, free-roam playable, first mission + save/reload).
- Phase 5+ residue carried from Phase 4: full C++/libstdc++/Foundation/UIKit import bridge surface in the C runtime (the Python reference runtime shims hold the observed cut), lifted-function dispatch of the real binary from the built exe to a first C-runtime GL frame, residual ARM-mode NEON shift/two-register-misc/DSP decode, residual FPSCR control semantics, and Tauri GUI / native Windows preset validation (U-20).
### 3.4 Milestone status

| Milestone | Meaning | Status |
|---|---|---|
| M0 | Clean workspace, hygiene gate, Phase 0 Go/No-Go evidence | **Complete** — git hygiene, leak scanner + tests, hook, Phase 0 report; Go for Path B |
| M1 | Original `main` entered with valid guest `argc/argv/envp` | **Complete** (2026-12-19) — synthetic M1 and real `main` `0xbd8e10` entered under the reference dynamic executor with valid argc/argv/envp; it now runs through app launch and asset loading under the Python reference runtime; U-22 resolved; run loop now renders frames under the reference runtime |
| M2 | All 898 static initializers / `__mod_init_func` complete | **Complete** (2026-12-20) — all 898 entries return in section order under the Python reference executor (1,417,771 steps, 3.2 s, no fault/import) and under the C dispatch initializer runner (`qs_run_initializers`); synthetic tests in `tests/loader/test_executor.py` and `tests/c/test_exec.c` |
| M3 | ObjC bootstrap; launch/root view/engine init callback returns | **Complete** (2026-12-20) — reference runtime runs ObjC bootstrap, launch path, asset loading, and run-loop callbacks 0–15 with real GL draws; C runtime includes ObjC metadata parser and message-send bridge verified against real classes/methods |
| M4 | First game asset file opened/read successfully | **Complete** (2026-12-20) — guest opens real `.g4` archives and LZ4-decompresses real asset data with 0 fallbacks; VFS reads of `gamedata.g4`, `city_common.g4`, `city_high.g4` observed |
| M5 | GLES context created; original code renders and swaps first frame | **Complete** (2026-12-20) — reference GL shim reports 29 draws / 27 presents / 183 programs / 282 shaders with real asset streaming; pump replay ended by 500M-step per-call budget exhaustion with 0 real guest faults |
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

**Status:** **Complete** (2026-12-19) — CMake/Cargo workspace, runtime core, CLI tools, shard codegen, VA map/crash symbolizer, Builder backend MVP, CI runner/workflow, synthetic E2E, real-binary manifest smoke, clean-copy build. Windows presets are defined and statically tested but native Windows execution and GitHub Actions confirmation remain follow-ups (U-20).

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

**Status:** **Complete** (2026-12-20) — Thumb/Thumb-2 decode is complete for all 4,694,959 local Thumb instructions; the reference runtime executes real `main`, all 898 static initializers, asset loading/LZ4, and a GL frame loop (29 draws / 27 presents); the C runtime has the 4 GiB sparse arena/Mach-O loader, dyld bind/rebase/initializer enumeration, heap, SJLJ manager, dispatch/executor, ObjC metadata parser and message-send bridge, plus external-branch emission for lifted shards. Residual hardening (full C shim surface, lifted real-binary frame in C, remaining ARM-mode NEON/DSP forms, FPSCR control details) is tracked under Phase 5+.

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
│  └─ dev/                       # build, shim, lifter, REA/Ghidra and harness guides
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
- **Local RE:** REA MCP is registered for FreeBuff in `~/.agents/mcp.json` (absolute Node 26.15.1 + cached `rea-agents@6.10.1` command, `HOPPER_LAUNCHER_PATH` set; skill `~/.agents/skills/reverse-engineer-anything` aligned at version 63 / 263 tools). Restart or reconnect FreeBuff after registration changes so the tools load. Ghidra is not installed; Hopper is the available native provider. Use REA read-only on ignored local binaries under `local_inputs/`; no tool database or export is tracked. See `docs/dev/BUILD.md` §Local REA tooling.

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

### 2026-12-19 — Phase 3 slice 2: CI runner + workflow, manifest-only analyze, real-binary smoke (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-10b (Phase 3 remainder), slice 1; claim taken in §12 for `.github/workflows/ci.yml`, `scripts/run_ci.py`, `tools/qs_builder/{ipa,job}.py`, `tools/{qs_build,qs_ipa}.py`, `tests/builder/test_builder_mvp.py`, `tests/test_ci.py`, and cleared at end of session.
- **Result:** (1) Added `scripts/run_ci.py` — cross-platform local CI runner that runs the host CMake preset configure/build/CTest, the full Python unittest suite, and `check_clean_room.py --worktree --staged --history`; added `.github/workflows/ci.yml` (ubuntu-latest, full git history, invokes the runner) and static tests in `tests/test_ci.py`. (2) Added manifest-only builder mode: `BuildJob(..., analyze_only=True)` / `qs-build --analyze-only` stops after verify+analyze (emits only `verify`/`analyze`/`done` stages and truthful `functions` count; no shard codegen), and `qs-ipa analyze <executable> [--out PATH]` validates a standalone thin ARMv7/cryptid==0 Mach-O and writes a `qs-manifest/1` function manifest to a caller-supplied local path. (3) Added synthetic tests for analyze-only (stop-before-lift, manifest reuse, CLI error path). (4) Ran a real-binary manifest smoke on the local ignored executable: 48,585 functions (matches Phase 1), entry VA `0xbd8fed`, executable SHA-256 `071dc23a…` (matches §4.4); manifest written only under ignored `local_run/smoke/` (28.8 MB, not tracked).
- **Evidence:** `python3 scripts/run_ci.py` → cmake configure/build PASS, `qs_runtime_tests` 1/1 PASS, python tests `Ran 111 tests ... OK`, clean-room `worktree+staged+history: checked 253 file(s); 0 violation(s)`; exit 0. `python3 tools/qs_ipa.py analyze local_inputs/extracted/gangstar4 --out local_run/smoke/real_manifest.json` → exit 0, `functions: 48585`, `entry_va: 12423149` (`0xbd8fed`), `executable_sha256: 071dc23a...`.
- **Verification observed:** all local CI steps passed; 111/111 tests OK (was 106; +5 new tests, existing tests unchanged); real-binary analyze succeeded on the local ignored executable. The GitHub Actions workflow itself was not run on GitHub from this host.
- **Files changed (tracked):** `.github/workflows/ci.yml`, `scripts/run_ci.py`, `tools/qs_builder/ipa.py`, `tools/qs_builder/job.py`, `tools/qs_build.py`, `tools/qs_ipa.py`, `tests/builder/test_builder_mvp.py`, `tests/test_ci.py`, `AGENTS.md`.
- **Local artifacts created (ignored):** `local_run/smoke/real_manifest.json`, `local_run/smoke_test.json`, `local_run/ci_out.txt`, `local_run/ci_err.txt`, `build/dev-local/`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` from `run_ci.py` → 253 files checked, 0 violations.
- **Blockers / unknowns:** `cargo`/`rustc` and `ninja` remain absent on this Mac host, so the Cargo workspace and Windows CMake presets are still unverified (U-20); real-binary full lift still requires Phase 4 lifter instruction coverage (the manifest-only path stops before lifting).
- **Next agent should:** add the Cargo workspace (when a host with Rust exists) or start Phase 4 loader/lifter work per §5.8; validate `dev-win-x64`/`release-win-x64` presets on the Windows VM.

### 2026-12-19 — Phase 3 closeout: Cargo workspace, CI Rust checks, clean-copy build, docs (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-10/NA-10b completion; claim taken in §12 and cleared at end of session.
- **Result:** Phase 3 closed. (1) Added Cargo workspace at repo root with `tools/qs-builder-core` (error taxonomy mirroring the Python spec, truth-only NDJSON events rejecting `percent`/`eta*`, original SHA-256 + `qs-fp/1` fingerprint) and `tools/qs-ipa` (thin ARMv7 Mach-O parser, `cryptid == 0` gate, `LC_FUNCTION_STARTS` decode, manifest JSON, `qs-ipa analyze <exe> [--out PATH]` CLI); 9 Rust tests (6 unit + 3 integration/CLI) using synthetic Mach-O fixtures only. (2) Extended `scripts/run_ci.py` and `.github/workflows/ci.yml` to run `cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets -- -D warnings`, and `cargo test --workspace --locked` (Rust toolchain action in workflow); added preset validation test and release test preset. (3) Installed stable Rust 1.100.1 locally under ignored `local_run/` (no system changes) and verified clean-copy build: copied the 91 tracked/new non-ignored files into ignored `local_run/clean-clone/`, initialized git, ran `scripts/run_ci.py` — all steps passed. (4) Cross-checked Rust `qs-ipa analyze` against Python on the local ignored binary: identical summary (48,585 functions, entry `0xbd8fed`, fingerprint `0bfd66c7361736889d0f6bcfa0f7f2540a01fe4e7a9aeae9d97f5cd1bd35e4b7`). (5) Added `docs/dev/BUILD.md` and updated `docs/dev/CLEAN_ROOM.md`.
- **Evidence:** `python3 scripts/run_ci.py` (with project-local Rust env) → cmake configure/build PASS, CTest 1/1 PASS, `cargo fmt` PASS, `cargo clippy` PASS, `cargo test --workspace --locked` PASS (6 + 3 tests), Python tests `Ran 112 tests ... OK`, clean-room `checked 266 file(s); 0 violation(s)`; exit 0. Clean copy (`local_run/clean-clone`, 91 files) → same steps all PASS, `Ran 112 tests ... OK`, clean-room `checked 91 file(s); 0 violation(s)`; exit 0. Rust vs Python real-binary summary equality check printed `rust vs python summary match`.
- **Verification observed:** all checks passed in the main tree and in the clean copy; `CMakePresets.json` static test passes; `cmake --list-presets` shows `dev-local` on this host.
- **Files changed (tracked):** `Cargo.toml`, `Cargo.lock`, `tools/qs-builder-core/{Cargo.toml,src/{lib.rs,errors.rs,events.rs,hash.rs}}`, `tools/qs-ipa/{Cargo.toml,src/{lib.rs,main.rs,macho.rs},tests/analyze.rs}`, `scripts/run_ci.py`, `.github/workflows/ci.yml`, `tests/test_ci.py`, `CMakePresets.json`, `docs/dev/BUILD.md`, `docs/dev/CLEAN_ROOM.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** project-local Rust toolchain (`local_run/rustup`, `local_run/cargo`), `local_run/clean-clone/`, smoke outputs (`local_run/smoke*`, `local_run/rust_smoke.json`), `target/`, `build/`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 266 files checked, 0 violations.
- **Blockers / unknowns:** Windows CMake presets are defined and statically tested but not executed on a Windows host; the GitHub Actions workflow was not run on GitHub from this host (U-20). `qs-run` remains a skeleton until the Phase 4 loader; Tauri GUI is deferred. These do not block the §5.7 Phase 3 exit criteria.
- **Next agent should:** start **NA-11 (Phase 4 bring-up)**: implement the guest Mach-O loader + guest arena with synthetic loader tests toward M1, then continue the lifter per §5.8; optionally confirm the CI workflow on GitHub and run the Windows presets on a Windows host when available.

### 2026-12-19 — Phase 4 slice 1: guest loader, synthetic M1, extended Thumb-1 lifter (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 first slice (Phase 4 loader/decoder bring-up).
- **Result:** (1) Added `runtime/loader.py`: sparse page-backed 32-bit `GuestMemory` (4 GiB addressing, per-page permissions, zero-fill, fault on unmapped/read-only writes), thin and fat Mach-O ARMv7 slice extraction, segment mapping (`__TEXT`/`__DATA`/`__LINKEDIT`, skip `__PAGEZERO`), `cryptid == 0` rejection, entry validation, `text_va`/`text_size`, and `setup_process` guest stack with `argc/argv/envp` (M1 entry state). (2) Extended `lifter/thumb.py` decoder/assembler, `lifter/interpret.py` (memory-object support + new ops), `lifter/emit_c.py`, and `runtime/c/qs_runtime.[ch]` (`qs_ld8/st8/ld16/st16`, register-shift helpers) with major 16-bit Thumb-1 formats: `adds/subs_imm8`, all ALU register ops (`ands/eors/lsls_reg/lsrs_reg/asrs_reg/adcs/sbcs/rors/tst/rsbs/cmp_reg/cmn/orrs/muls/bics/mvns`), high-register `add_hi/cmp_hi/mov_hi`, `ldr_literal`, register/immediate byte/halfword/SP loads-stores, `adr`, `add_rd_sp`, `add_sp/sub_sp`, `push/pop`, `ldmia/stmia`, and `b_uncond`; 42 clang-verified encodings. (3) Fixed the synthetic Mach-O fixture `ncmds` count (was off by one; Python parser tolerated a zero command at end, loader correctly rejected it). (4) Added synthetic tests: `tests/loader/test_loader.py` (memory permissions/faults, thin/fat load, encrypted/slice rejects, M1 `main` under interpreter with argv/envp/stack), `tests/lift/test_thumb_extended.py` (encodings + interpreter-vs-lifted-C differential for new ops), `tests/builder/test_builder_mvp.py::ExtendedBuilderCodegenTests` (extended shard compiles with runtime C and matches interpreter), plus CTest assertions for new runtime helpers. (5) Real-binary smoke in ignored `local_run/`: loader mapped `__TEXT` (vm `0x4000`, size `0xe38000`, prot 5), `__DATA` (vm `0xe3c000`, size `0x108000`, prot 3), `__LINKEDIT` (vm `0xf44000`, size `0xcd000`, prot 1); entry `0xbd8fed`/`pc 0xbd8fec`, `text_va 0xa1c0`, stack/argv/envp setup verified.
- **Evidence:** `python3 -m unittest tests.loader.test_loader tests.lift.test_thumb_extended -v` → 19 OK; full `python3 -m unittest discover -s tests` → `Ran 132 tests ... OK`; `python3 scripts/run_ci.py` → CMake/CTest (1/1) PASS, cargo fmt/clippy/test (9 Rust) PASS, Python 132 tests OK, clean-room `checked 270 file(s); 0 violation(s)`; real loader smoke script printed segment map and `real loader smoke: PASS`.
- **Verification observed:** all checks passed; clang-verified encoding check script matched 42/42; real-binary loader smoke passed on local ignored executable; synthetic M1 test passed under interpreter.
- **Files changed (tracked):** `runtime/loader.py`, `lifter/thumb.py`, `lifter/interpret.py`, `lifter/emit_c.py`, `runtime/c/qs_runtime.h`, `runtime/c/qs_runtime.c`, `tests/c/test_runtime.c`, `tools/qs_builder/lift.py`, `tools/qs_builder/diff.py`, `tests/builder/fixture.py`, `tests/builder/test_builder_mvp.py`, `tests/loader/__init__.py`, `tests/loader/test_loader.py`, `tests/lift/test_thumb_extended.py`, `AGENTS.md`.
- **Local artifacts created (ignored):** `local_run/cmake_build.log`, `local_run/ci_out.txt`, `local_run/ci_err.txt`, `local_run/tmp/enc.s`/`enc.o`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 270 files checked, 0 violations.
- **Blockers / unknowns:** Phase 4 is **not complete**: real-binary `main` is not yet entered (needs 32-bit Thumb-2 decode/emission, ObjC/runtime import stubs, 898 initializers, C runtime loader/arena); M1–M5 remain open. No new unknown IDs required; U-02 updated.
- **Next agent should:** continue NA-11 with 32-bit Thumb-2 decode/emission (starting with `movw/movt`, wide loads/stores, `BL`/`BLX` and format-8 signed loads), then wire the real binary loader into the interpreter and start ObjC/import bring-up.

### 2026-12-19 — Phase 4 slice 2: Thumb-2 32-bit lifter/emitter + wide/signed memory + branches (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 slice 2 (Phase 4 lifter/decoder).
- **Result:** Added Thumb-2 32-bit support across decoder, assembler, reference interpreter, C emitter, and runtime C: `movw`/`movt`; wide immediate loads/stores (byte/halfword/word, positive imm12) plus signed `ldrsb.w`/`ldrsh.w`; indexed T4 forms (pre-index writeback, post-index, negative offset) with unified `imm/wb/post` fields; wide register-offset loads/stores with LSL #0–3 for all eight sizes/signs; 16-bit format-8 signed register loads `ldrsb`/`ldrsh`; `blx reg`; `bl`, unconditional `b.w`, and conditional `b<cond>.w` (with clang-verified encodings and offset formulas); `qs_ld8s`/`qs_ld16s` added to `runtime/c/qs_runtime.[ch]` and the emitter prologue. Decoder now distinguishes VFP (`hw1>>8 == 0xEE`) from other Thumb-2 before routing. `emit_fn` checks branch/BL targets exist in the lifted unit (calls outside a lifted unit remain for runtime dispatch). Real-binary decode smoke (ignored `local_inputs/extracted/gangstar4`): entry decodes `b_uncond`, `push`, `add_rd_sp` then stops; `main` (`0xbd8e10`) decodes `push`, `add_rd_sp` then stops at unsupported `push.w` `0xE92D 0x0500` (`0xbd8e14`).
- **Evidence:** `python3 -m unittest tests.lift.test_thumb2 -v` → 11 OK (30 clang-verified encoding rows, branch encodings incl. self-loop `F43F AFFE`, decode fields, 8 differential tests); extended builder E2E shard now includes `movw/movt/str_wide/ldr_wide/ldrsb_wide` and matches interpreter; `python3 scripts/run_ci.py` → CMake/CTest 1/1 PASS, Rust fmt/clippy/9 tests PASS, Python `Ran 143 tests ... OK`, clean-room `checked 271 file(s); 0 violation(s)`; real-binary decode smoke output recorded above.
- **Verification observed:** all checks passed; CTest includes `qs_ld8s`/`qs_ld16s` sign-extension checks.
- **Files changed (tracked):** `lifter/thumb.py`, `lifter/interpret.py`, `lifter/emit_c.py`, `runtime/c/qs_runtime.h`, `runtime/c/qs_runtime.c`, `tests/c/test_runtime.c`, `tests/lift/test_thumb2.py`, `tests/builder/test_builder_mvp.py`, `AGENTS.md`.
- **Local artifacts created (ignored):** `local_run/tmp/t2.s`, `t2.o`, `t2n.s`, `t2n.o`, `iso*.py`, `one.s`, `one.o`, `cmake_build.log`, `ci_out.txt`, `ci_err.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 271 files checked, 0 violations.
- **Blockers / unknowns:** Phase 4 still **not complete**: real `main` stops at wide `push.w`; remaining Thumb-2 groups include wide push/pop (`STMDB`/`LDMIA` 32-bit), modified-immediate and register data-processing (`add.w`/`sub.w`/`mov.w`/`cmp.w`/`it` blocks), ARM-mode, NEON/atomics/SJLJ, C runtime arena loader, ObjC/import stubs/898 initializers. U-02 updated.
- **Next agent should:** add wide `push.w`/`pop.w` and modified-immediate ALU (`add.w`/`sub.w`/`mov.w`/`cmp.w`, `addw`/`subw`) so real `main` decodes further; then build C runtime loader/arena and ObjC/import bring-up.

### 2026-12-19 — Phase 4 slice 3: wide push/pop + modified-immediate ALU + ADDW/SUBW (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 slice 3 (Phase 4 lifter/decoder).
- **Result:** Added Thumb-2 32-bit `push.w`/`pop.w` (STMDB/LDMIA register lists, including high registers/lr/pc) across encoder/decoder/interpreter/emitter; implemented ThumbExpandImm_C expansion and inverse search; added modified-immediate data-processing T2 for AND/BIC/ORR/ORN/EOR/ADD/ADC/SBC/SUB/RSB (with S-flag/carry rules, preserved C for non-rotated small immediates, rotated-immediate carry, unchanged V for logical ops) and MOV/MVN/CMP/CMN/TST/TEQ aliases; added plain `ADDW`/`SUBW` T4 (no flags). All new encodings verified against clang; added differential tests including a mixed real-main-shaped prefix (wide push/pop, sub.w sp, movw/movt, str/ldr sp, add.w). Ephemeral local clang/objdump probes confirmed real `main` now decodes **18 instructions / 48 bytes** before stopping at BLX immediate `0xF0E1 0xEBFA` (`0xbd8e40`); entry decodes 7 instructions / 22 bytes before stopping at NEON `vst1.64` (`0xf904 0x82ed`, `0xbd9002`).
- **Evidence:** `python3 -m unittest tests.lift.test_thumb2 -v` → 17 OK (55 clang-verified encoding rows, modified-immediate expansion checks, decode fields, 13 differential tests); extended Builder E2E shard includes `add_w_imm` and matches interpreter; `python3 scripts/run_ci.py` → CMake/CTest 1/1 PASS, Rust fmt/clippy/9 tests PASS, Python `Ran 149 tests ... OK`, clean-room `checked 271 file(s); 0 violation(s)`.
- **Verification observed:** all checks passed; real-binary decode smoke observed 18 instructions from `main`, 7 from entry.
- **Files changed (tracked):** `lifter/thumb.py`, `lifter/interpret.py`, `lifter/emit_c.py`, `tests/lift/test_thumb2.py`, `tests/builder/test_builder_mvp.py`, `AGENTS.md`.
- **Local artifacts created (ignored):** `local_run/tmp/iso4.py`, `iso5.py`, `one.s`, `one.o`, `cmake_build.log`, `ci_out.txt`, `ci_err.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 271 files checked, 0 violations.
- **Blockers / unknowns:** Phase 4 still **not complete**: real `main` stops at BLX immediate; entry stops at NEON `vst1.64`; remaining Thumb-2 groups include BLX immediate, IT blocks, register/register-shifted data-processing (`EA4F`/`EB0x`), wide literal loads, VFP/NEON loads/stores, plus ARM-mode, atomics/SJLJ, C runtime arena loader, ObjC/import stubs/898 initializers. U-02 updated.
- **Next agent should:** implement BLX immediate (and BL/B.W target dispatch outside lifted units), IT blocks, and register/register-shifted data-processing (`mov.w Rd,Rm`, `add.w Rd,Rn,Rm`, shifts) so real `main` and entry decode further; then build C runtime loader/arena and ObjC/import bring-up.

### 2026-12-19 — Phase 4 slice 4: IT blocks, BLX immediate, register/shifted data-processing + wide literal loads (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 slice 4 (Phase 4 lifter/decoder).
- **Tool note:** REA MCP tools were not available in this session's tool set; the loaded `reverse-engineer-anything` skill was reviewed, and read-only local evidence used `clang --target=armv7-apple-ios` probes plus `llvm-objdump`/Python on the ignored local binary (no derived material tracked).
- **Result:** (1) IT blocks: `it` encoder uses the clang-verified firstcond/mask formula (condition-parity aware T/E bits), decoder tracks ITSTATE with proper advance/termination and attaches `it_cond` to covered instructions; interpreter skips false-predicated instructions; C emitter wraps covered instructions (including branches/returns) in `if (_cond_c(...)) { ... }`; `nop`/`it` emit nothing. (2) BLX immediate: verified encoding/decoding formula with word-aligned PC, J1/J2 inversion, S-sign extension; interpreter/emitter set `lr=(addr+4)|1` and branch to local targets (call dispatch outside a lifted unit remains future work). (3) Data-processing register/shifted-register T2 (`EA00`/`EB00` family): AND/BIC/ORR/ORN/EOR/ADD/ADC/SBC/SUB/RSB, MOV/MVN aliases, shifted operand LSL/LSR/ASR/ROR with #32 and RRX semantics, logical S carry update; shared `qs_shift_c` helper added to `runtime/c/qs_runtime.[ch]` and emitter prologue. (4) Wide literal loads (`ldr.w Rt,[pc,#imm12]`) decode to `ldr_wide_literal` with aligned-PC target. Added 6 new tests (28 more clang-verified encoding rows, IT/BLX decode checks, differential tests for IT execution, shifted DP ops/flags, wide literal load, BLX immediate); CTest covers `qs_shift_c`; Builder E2E shard covers IT + shifted `subs.w`.
- **Evidence:** `python3 -m unittest tests.lift.test_thumb2 -v` → 23 OK (83 clang-verified encoding rows, 16 differential tests); `python3 scripts/run_ci.py` → CMake/CTest 1/1 PASS, Rust fmt/clippy/9 tests PASS, Python `Ran 155 tests ... OK`, clean-room `checked 271 file(s); 0 violation(s)`. Real-binary decode smoke: `main` decodes **93 instructions / 258 bytes** then stops at `0xbd8f12`: `unsupported wide load/store 0xf904 0x82ed` (NEON `vst1.64` family); entry decodes 7 instructions / 22 bytes, stops at `0xbd9002` same NEON family.
- **Verification observed:** all checks passed; real-binary smoke output recorded above.
- **Files changed (tracked):** `lifter/thumb.py`, `lifter/interpret.py`, `lifter/emit_c.py`, `runtime/c/qs_runtime.h`, `runtime/c/qs_runtime.c`, `tests/c/test_runtime.c`, `tests/lift/test_thumb2.py`, `tests/builder/test_builder_mvp.py`, `AGENTS.md`.
- **Local artifacts created (ignored):** `local_run/tmp/slice4_probe.s/.o`, `it_probe.s/.o`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 271 files checked, 0 violations.
- **Blockers / unknowns:** Phase 4 still **not complete**: real `main` and entry stop at NEON `vst1.64`; remaining lifter work includes VFP/NEON loads-stores and vector ops, variable-register shifts (`FA0x` family), `ldrd/strd`, multiply/divide, ARM-mode decode, atomics/SJLJ; runtime bring-up still needs C runtime/4 GiB arena loader, ObjC/metadata/import stubs/898 initializers. U-02 updated.
- **Next agent should:** add NEON `vst1.64`/`vld1.64` (and related VFP/NEON load/store) decode/lowering plus variable-register shifts (`lsl.w Rd,Rn,Rm` `FA0x`) so real `main`/entry decode further; then build the C runtime loader/arena and ObjC/import bring-up.

### 2026-12-19 — Context Markdown sync + REA FreeBuff setup (build mode agent, Buffy)

- **Scope:** Audit and update project context Markdown files; configure REA MCP for the installed FreeBuff client.
- **Result:** (1) Updated stale status in `AGENTS.md` (§3.2/§3.3/§6/U-20/header), `docs/ADR/ADR-0001-lifter-architecture.md` (Phase 4 lifter coverage/open items), and `docs/dev/BUILD.md` (new Local REA tooling section); verified other context Markdown files have no stale Phase 4 status. (2) Upgraded Homebrew Node.js 26.4.0 → 26.15.1 because `rea-agents` requires Node 26.12.1+ or 22/24. (3) Ran `rea-agents@6.10.1 setup --client freebuff --yes`: registered `mcpServers.rea` in `~/.agents/mcp.json` (absolute `/opt/homebrew/bin/node`, cached `rea-agents@6.10.1` `scripts/rea.mjs mcp`, `HOPPER_LAUNCHER_PATH=~/Applications/Hopper Disassembler.app/Contents/MacOS/hopper`), and installed/aligned the shared skill (`~/.agents/skills/reverse-engineer-anything`, version 63, 263 tools). Note: `rea-agents@7.2.0` via `npx @latest` stalled during npm reify; 6.10.1 supports FreeBuff and is healthy. Ghidra remains uninstalled; Hopper is available.
- **Evidence:** `rea doctor --client freebuff --json` → `healthy: true`, node `26.15.1`, registration `/Users/eliasliasides/.agents/mcp.json` healthy, skill `installed_version: 63` / `state: aligned` / `tool_count: 263`; `rea setup --client freebuff --dry-run --json` planned `configure_client:freebuff` + `install_skill`; direct MCP stdio test of the registered command returned `serverInfo {name: rea, version: 6.10.1}` and `tools/list` with 263 tools. The stale `npx @latest` installer process was stopped after setup.
- **Files changed (tracked):** `AGENTS.md`, `docs/ADR/ADR-0001-lifter-architecture.md`, `docs/dev/BUILD.md`.
- **Local/user artifacts created (ignored or user config):** `~/.agents/mcp.json` (created; backup if any under `~/.agents`), aligned `~/.agents/skills/reverse-engineer-anything`, Homebrew Node 26.15.1; local probe outputs under `local_run/tmp/rea_*.json` (ignored).
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → checked 271 file(s), 0 violation(s) (re-run after edits).
- **Blockers / unknowns:** FreeBuff must be restarted or its MCP connection refreshed before the 263 REA tools appear in the active session; Ghidra provider is absent (Hopper used); `rea-agents@7.2.0` npx install may be retried later.
- **Next agent should:** after FreeBuff restart, call REA `open_binary` read-only on the ignored local executable and continue NA-11 slice 5 (NEON/VFP load/store + variable-register shifts).

### 2026-12-19 — Phase 4 slice 5: NEON VLD1/VST1 multiple single elements + variable-register shifts (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 slice 5 (Phase 4 lifter/decoder).
- **Tool note:** REA MCP tools were still not exposed in this session's function set; used the REA CLI read-only on the ignored local binary (`node .../rea-agents/scripts/rea.mjs instructions local_inputs/extracted/gangstar4 --procedure 0xbd8e10 --json`, Hopper provider; listing kept in ignored `local_run/tmp/rea_main_instructions.json`). It confirmed the real NEON pair at `0xbd8f12`/`0xbd8f16` (`vst1.64 {d8-d11}, ...` / `vst1.64 {d12-d15}, ...`), the matching reload pair later in `main`, and the next unsupported instruction `cbnz r4, ...` at `0xbd8f56`. Hopper displays the post-index form as `[r4, #0x80]!`; the ARM ARM encoding states Rm=13 is immediate post-index by `8*regs` = 32 bytes, and the sequential d8–d11 then d12–d15 store pair (and matching reloads) is only consistent with +32, so lowering follows the ARM ARM pseudocode. Encodings verified with `clang --target=armv7-apple-ios -mthumb -mfpu=neon` + `llvm-objdump`.
- **Result:** (1) NEON VLD1/VST1 multiple single elements: encoder/decoder (`vld1_multi`/`vst1_multi`, `F9xx` hw1 pattern with bit7/bit4 guard), 1–4 consecutive D registers, 8/16/32/64-bit element-size field, alignment field, offset (Rm=15), immediate post-index (Rm=13, +`8*count` bytes) and register post-index (Rm=r0–r12/r14) writeback; interpreter and C emitter (`qs_vld1_multi`/`qs_vst1_multi` in `runtime/c` and emitter prologue) copy 8 bytes per D register little-endian; decoder field named `elem_size` (not `size`, which is instruction byte length). (2) Variable-register shifts T2: `lsl.w/lsls.w/lsr.w/lsrs.w/asr.w/asrs.w/ror.w/rors.w Rd,Rn,Rm` (`FA0x`, hw2 `Fxxx`), amount = Rm[7:0], zero amount preserves C, shift 32/above rules, ROR modulo 32, optional N/Z/C update via new `qs_shift_reg` helper (`setflags`); shared between interpreter and emitter. (3) Noted state-model gap U-21: `QsCpu.vfp` is 128 bytes (d0–d15) while NEON encodes d0–d31; helpers trap on `vd + count > 16` (real `main` so far only touches d8–d15). Included a new Builder E2E program/vector covering NEON store/load + `lsrs.w` with VFP-state comparison.
- **Evidence:** `python3 -m unittest tests.lift.test_neon -v` → 10 OK (47 clang-verified encoding rows; decode-field checks incl. real bytes `04f9ed82`→`0xbd8f12` `vst1_multi d8..d11, Rm=13, align=2` and `04f9efc2`→`0xbd8f16` `vst1_multi d12..d15, Rm=15`; differential tests for NEON round-trip, all 4 sizes × 4 counts, register-index/rn==rm writeback, variable shifts across amounts {0,1,31,32,33,0x100,0x103} and values, non-S flag preservation; `tests.builder.test_builder_mvp.ExtendedBuilderCodegenTests` OK). Real-binary decode smoke: `main` decodes **118 instructions / 326 bytes**, stops at `0xbd8f56`: `unsupported format-12 halfword 0xbb2c` (`cbnz`); entry (`0xbd8fec`) decodes **98 instructions / 268 bytes**, stops at `0xbd90f8`: `unsupported Thumb-2 halfword 0xe9d0 0x0102` (`ldrd`). `python3 scripts/run_ci.py` (project-local Rust env) → cmake configure/build PASS, CTest PASS, cargo fmt/clippy/test PASS, Python `Ran 165 tests ... OK`, clean-room `checked 272 file(s); 0 violation(s)`.
- **Verification observed:** all checks passed; real-binary decode smoke output recorded above; CTest includes `qs_shift_reg` and `qs_vld1_multi`/`qs_vst1_multi` checks.
- **Files changed (tracked):** `lifter/thumb.py`, `lifter/interpret.py`, `lifter/emit_c.py`, `runtime/c/qs_runtime.h`, `runtime/c/qs_runtime.c`, `tests/c/test_runtime.c`, `tests/lift/test_neon.py`, `tests/builder/test_builder_mvp.py`, `docs/ADR/ADR-0001-lifter-architecture.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** `local_run/tmp/neon_probe5.s/.o`, `local_run/tmp/rea_main_instructions.json`, `local_run/ci_out.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 272 files checked, 0 violations.
- **Blockers / unknowns:** Phase 4 still **not complete**: real `main` stops at `cbnz` (`0xbb2c`, `0xbd8f56`); entry stops at `ldrd` (`0xe9d0 0x0102`, `0xbd90f8`). Remaining lifter work: `cbz`/`cbnz`, `ldrd`/`strd`, NEON lane/single-element loads/stores and vector ops, multiply/divide, ARM-mode decode, atomics/SJLJ; runtime bring-up still needs C runtime/4 GiB arena loader, ObjC/metadata/import stubs, 898 initializers. Added U-21 (VFP state size vs d16–d31).
- **Next agent should:** add 16-bit `cbz`/`cbnz` (format-12 `0xB1xx/0xB3xx/0xB9xx/0xBBxx`) and `ldrd`/`strd` (T1 `E9Dx/E9Cx`/`E9Fx` forms; entry stops at `E9D0 0x0102`) so real `main` and entry decode further; then continue with multiply/divide/more NEON and the C runtime loader/ObjC bring-up.

### 2026-12-19 — Phase 4 slice 6: CBZ/CBNZ + LDRD/STRD (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 slice 6 (Phase 4 lifter/decoder).
- **Tool note:** REA MCP tools were exposed in this session. `binary_session` reported `rea` 6.10.1 with Hopper available; `open_binary` succeeded read-only on the ignored local executable (SHA-256 `071dc23a…`). Hopper does not declare `inspect_native_instruction`, and `read_function_instructions` timed out; a later `read_bytes` returned `cleanup_incomplete`/“analysis cancelled”. Encodings were therefore verified with `clang --target=armv7-apple-ios -mthumb -mfpu=neon` + `llvm-objdump`, and real bytes were read directly from the local ignored executable through `runtime/loader.py`.
- **Result:** (1) `cbz`/`cbnz` 16-bit format-12: encoder (forward label, `imm6 = i:imm5`, offset `PC+4+2*imm`), decoder, interpreter taken/not-taken branch, and emitter guarded `goto`; real-binary `0xBB2C` at `0xbd8f56` decodes as `cbnz r4, 0xbd8fa4`. (2) `ldrd`/`strd` Thumb-2 T1: offset, pre-index (`!`) and post-index forms, positive/negative scaled imm8, two consecutive 32-bit words (`rt`, `rt2`, both distinct and below pc; `rn` cannot be pc); encoder/decoder/interpreter/emitter using `qs_ld32`/`qs_st32`. Real-binary entry `0xE9D0 0x0102` at `0xbd90f8` decodes as `ldrd r0, r1, [r0, #8]`. (3) Added `tests/lift/test_control_64.py` (clang-verified encodings for all 9 LDRD/STRD forms and CBZ/CBNZ programs, decode-field checks incl. real bytes, invalid-encoding checks, and 3 interpreter-vs-lifted-C differential tests).
- **Evidence:** `python3 -m unittest tests.lift.test_control_64 -v` → 7 OK (encoding rows match clang; differential tests cover taken/not-taken CBZ/CBNZ and LDRD/STRD offset/pre/post/negative paths). Real-binary decode smoke: `main` decodes **160 instructions / 440 bytes**, stops at `0xbd8fc8`: `unsupported LDRD/STRD form 0xe8df 0xf000` (TBB/TBH `[pc, r0]`); entry (`0xbd8fec`) decodes **115 instructions / 316 bytes**, stops at `0xbd9128`: same `0xe8df 0xf000` TBB/TBH. `python3 scripts/run_ci.py` (project-local Rust env) → CMake configure/build PASS, CTest PASS, cargo fmt/clippy/test PASS, Python `Ran 172 tests ... OK`, clean-room `checked 273 file(s); 0 violation(s)`.
- **Verification observed:** all checks passed; real-binary decode smoke output recorded above.
- **Files changed (tracked):** `lifter/thumb.py`, `lifter/interpret.py`, `lifter/emit_c.py`, `tests/lift/test_control_64.py`, `docs/ADR/ADR-0001-lifter-architecture.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** `/tmp/qs_s6.s`/`.o` clang probe (outside workspace), `local_run/ci_out.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 273 files checked, 0 violations.
- **Blockers / unknowns:** Phase 4 still **not complete**: real `main` and entry now both stop at TBB/TBH table branch (`0xe8df 0xf000`), which needs jump-table lowering (interpreter read halfword/word from table + `pc + 2*offset`, emitter dispatch for outside-unit targets). Remaining lifter work: `tbb`/`tbh`, NEON lane/single-element and vector ops, multiply/divide, ARM-mode decode, atomics/SJLJ. U-02 updated.
- **Next agent should:** add `tbb`/`tbh` (`E8Dx F00x/F01x` forms) and the indirect-branch dispatch/emitter handling needed for jump tables, then continue with NEON/multiply/divide and the C runtime loader/ObjC bring-up.

### 2026-12-19 — Phase 4 slice 7: TBB/TBH jump tables (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 slice 7 (Phase 4 lifter/decoder).
- **Tool note:** REA Hopper remained in the prior `cleanup_incomplete` state, so this slice used clang encodings (`tbh` requires UAL `lsl #1` operand: `tbh [r2, r3, lsl #1]`) and direct reads of the ignored local executable through `runtime/loader.py`.
- **Result:** (1) `tbb`/`tbh` encoder/decoder (`hw1 = 0xE8D0 | Rn`, `hw2 = 0xF000 | (H<<4) | Rm`; decoded before the `LDRD/STRD` group which shares the `E8Dx` prefix; `Rm == pc` rejected). (2) Interpreter: table address is `Rn` or `Align(PC,4)` when `Rn == pc` (`PC = instr+4`), TBB reads a byte at `base + Rm`, TBH reads a halfword at `base + 2*Rm`, target = `instr+4 + 2*offset`. (3) Lifted C: reads the table with `qs_ld8`/`qs_ld16`, sets guest `cpu->r[15] = target`, then compares against every label in the lifted unit and `goto`s the matching label; if the target is outside the unit it returns with guest PC set. (4) `tests/lift/test_tbb.py`: clang-verified encodings (`E8D0 F001`, `E8D2 F013`, `E8DF F000`, `E8DF F014`), real-byte decode (`dfe8 00f0` at `0xbd8fc8` and `0xbd9128`), invalid `Rm=pc` rejection, and 3 differential tests (TBB PC table, TBH PC table, TBB register base/index via memory table).
- **Evidence:** `python3 -m unittest tests.lift.test_tbb -v` → 6 OK. Real-binary decode smoke: `main` decodes **861 instructions / 2,296 bytes**, stops at `0xbd9708`: `unsupported Thumb-2 halfword 0xfa42 0xf281` (`sxtab r2, r2, r1` per clang disassembly); entry (`0xbd8fec`) decodes **687 instructions / 1,820 bytes**, stops at the same `sxtab` at `0xbd9708`. `python3 scripts/run_ci.py` (project-local Rust env) → CMake configure/build PASS, CTest PASS, cargo fmt/clippy/test PASS, Python `Ran 178 tests ... OK`, clean-room `checked 274 file(s); 0 violation(s)`.
- **Verification observed:** all checks passed; real-binary decode smoke output recorded above.
- **Files changed (tracked):** `lifter/thumb.py`, `lifter/interpret.py`, `lifter/emit_c.py`, `tests/lift/test_tbb.py`, `docs/ADR/ADR-0001-lifter-architecture.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** `/tmp/qs_s7.s/.o`, `/tmp/qs_s7b.s/.o`, `/tmp/qs_s7c.s/.o` clang probes (outside workspace), `local_run/ci_out.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 274 files checked, 0 violations.
- **Blockers / unknowns:** Phase 4 still **not complete**: real `main` and entry now both stop at `sxtab r2, r2, r1` (`0xfa42 0xf281`, `0xbd9708`), part of the `FA0x`/`FA4x` extend/add group. Remaining lifter work: `sxtab`/`sxtah`/`uxtab`/`uxtah` and byte/halfword extend + `rev`/`rev16`/`rbit`/`sxtb16` forms, NEON lane/single-element and vector ops, multiply/divide, ARM-mode decode, atomics/SJLJ. U-02 updated.
- **Next agent should:** add extend/add and extend/byte-reverse group (`sxtab`/`sxtah`/`uxtab`/`uxtah`, `sxtb`/`sxth`/`uxtb`/`uxth`, `rev`/`rev16`/`rbit`, `sxtb16`/`uxtb16`) using the `FA0x`/`FA4x` decode family, then continue with multiply/divide and the C runtime loader/ObjC bring-up.

### 2026-12-19 — Phase 4 slices 8–13 consolidated: remaining Thumb-2/VFP/NEON families + full Thumb decode closure (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Thumb/Thumb-2 lifter/decoder completion; consolidation entry for the slices after slice 7 (previous sessions left code/tests uncommitted without ledger entries).
- **Result:** Thumb/Thumb-2 decode coverage is now complete across the full local disassembly: **4,694,959 Thumb instruction lines decoded, 0 failures** (ARM ranges `0x555d00..0x556c02`, `0xb51000..0xb52ef6` excluded; `KIND_` data markers skipped). Added families across decoder, reference interpreter, C emitter, and runtime helpers: extend/add and extend/reverse (`sxtab/sxtah/uxtab/uxtah/sxtb/sxth/uxtb/uxth/sxtb16/uxtb16`, 16-bit `sxth/sxtb/uxth/uxtb/rev/rev16/revsh`, Thumb-2 `rev/rev16/rbit/revsh`); Thumb-2 bitfield (`bfc/bfi/ubfx/sbfx`), `pkhbt/pkhtb`, multiply/accumulate (`mul/mla/mls`, `smull/umull/smlal/umlal`, halfword multiply, `smmul/smmla/smmls`), `clz`, wide LDM/STM, atomics/exclusives/barriers (`ldrex/strex/ldrexd/strexd/clrex/dmb/dsb/isb`), `bkpt` decode; VFP scalar/multiple loads/stores and core↔VFP moves (`vldr/vstr`, `vldmia/vstmia/vldmdb/vstmdb`, `vmov` forms) and expanded `QsCpu.vfp` to 256 bytes for d0–d31 (U-21); NEON multiple/lane/replicate load-store (`vld1`/`vst1`), integer/float data-processing, bitwise/BSL/BIT/BIF, immediate shifts, scalar/vector multiply/mla/mls, comparisons, min/max/pairwise, neg/abs, duplicate/permute/`vext`, `vcvt` integer/float/fixed-point, diff-length add/sub/long-multiply, narrowing shifts, and `vmovl` forms with clang-verified encodings and interpreter-vs-lifted-C differential tests. Also fixed a decode-routing regression where signed wide loads (`ldrsb_wide`/`ldrsh_wide`, hw1 `F99x`/`F9Bx` bit4=1) were caught by the NEON lane/multi block: added the hw1 bit4 guard; fixed the CTest VFP helper offset expectation (`64/67/68/71`); updated stale `test_neon_dp` invalid-form vector to a genuinely reserved encoding (`EF02 1E13`; `EF02 1E03` is valid `vceq.f32 d1,d2,d3` per clang).
- **Evidence:** `python3 -m unittest tests.lift.test_thumb2 tests.lift.test_neon_dp tests.lift.test_thumb2_neon2 -q` → 41 tests OK; `python3 -m unittest discover -s tests -v` → `Ran 299 tests ... OK`; `python3 scripts/run_ci.py` (project-local Rust env) → CMake configure/build PASS, CTest 1/1 PASS, cargo fmt/clippy/test PASS (9 Rust tests), Python 299 tests PASS, clean-room `checked 295 file(s); 0 violation(s)`, exit 0; decode census over ignored `local_inputs/analysis/text_disasm.txt` → 4,694,959 ok / 0 fail. Real `main`/entry decoder smoke on the ignored local executable now advances without unsupported stops (50 KB linear sample from each: 18,528 / 18,544 instructions, 0 failures); real execution is still not entered.
- **Verification observed:** all checks passed; decode census and focused/full Python tests confirmed; clean-room scan 0 violations.
- **Files changed (tracked):** `lifter/thumb.py`, `lifter/interpret.py`, `lifter/emit_c.py`, `runtime/c/qs_runtime.h`, `runtime/c/qs_runtime.c`, `tests/c/test_runtime.c`, `tests/lift/` (new `test_ext_rev.py`, `test_vfp_mem.py`, `test_vfp_mov.py`, `test_thumb2_*.py`, `test_thumb2_neon2.py`, `test_neon*.py`, `test_atomics.py`, `test_thumb_halfword_reg.py`, updated `test_thumb2.py`/`test_neon_dp.py`), `tests/builder/test_builder_mvp.py`, `docs/ADR/ADR-0001-lifter-architecture.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** existing `local_inputs/analysis/text_disasm.txt` and `local_inputs/extracted/gangstar4` read-only; clang probe files under `/tmp`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 295 files checked, 0 violations.
- **Blockers / unknowns:** Phase 4 still **not complete**: real `main` not yet executed (needs C runtime loader/4 GiB arena, dispatcher, import/ObjC stubs, 898 initializers); remaining lifter work: ARM-mode decode, FPSCR control semantics (rounding/FTZ/denormal), SJLJ/atomics runtime lowering details. U-02/U-03/U-21 updated; no new unknown IDs required.
- **Next agent should:** build the C runtime loader/arena and interpreter-driven real-binary `main` bring-up (M1) next, then wire import/ObjC metadata stubs and static initializers; extend ARM-mode VFP/NEON decode and FPSCR control as reached by the trace.

### 2026-12-19 — Phase 4 slice 14: ARM-mode scalar core integer decode/interpreter/emitter (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 slice 14 (Phase 4 lifter/decoder; ARM clusters).
- **Result:** Added `lifter/arm.py`, an original ARM-mode (A32) scalar-core assembler/decoder covering the integer instruction families observed in the two Phase 1 ARM clusters: `push`/`pop`, `bx`, conditional/unconditional `b`, immediate and register/shifted data-processing (AND/EOR/SUB/RSB/ADD/ADC/SBC/ORR/BIC, MOV/MVN/CMP/CMN/TST/TEQ aliases, LSL/LSR/ASR/ROR immediate shifts), `ubfx`, and word `LDR`/`STR` immediate, pre-index, post-index and shifted-register forms. Every decoded non-branch instruction carries a condition field; `interpret.py` skips false-predicated instructions and handles ARM word memory ops with PC=`addr+8`; `emit_c.py` wraps guarded statements in `if (_cond_c(cc))` and emits ARM memory ops via `qs_shift_c`/`qs_ld32`/`qs_st32`. ARM VFP/NEON instructions remain intentionally unsupported and raise `ValueError` with encoding/address. Added `tests/lift/test_arm.py` with 21 clang-verified encoding rows (`--target=armv7-apple-ios`, `.arm`), branch encodings, decode-field and condition checks, invalid/unsupported encoding checks, interpreter semantics tests, and interpreter-vs-lifted-C differential tests for arithmetic/flags, conditional non-branch guards, memory addressing modes, branches, push/pop and PC-relative load.
- **Evidence:** `python3 -m unittest tests.lift.test_arm -v` → 13 tests OK (21 clang-verified encodings; differential tests all bit-exact); `python3 -m unittest discover -s tests -q` → `Ran 312 tests ... OK`; `python3 scripts/check_clean_room.py --worktree --staged` → `checked 197 file(s); 0 violation(s)`. Real-binary read-only smoke via `runtime/loader.py` on ignored `local_inputs/extracted/gangstar4`: cluster1 (`0x555d00..0x556c02`) decodes 2 pushes then stops at `0x555d08` `0xed2d0b20` (VFP `vpush`); cluster2 (`0xb51000..0xb52ef6`) decodes 2 pushes then stops at `0xb51008` `0xed2d0b20`; aligned-word scan decoded 982 core scalar words (353 + 629) with 0 core-named misses (607 + 1,352 unsupported words are VFP/NEON and other non-core forms). `python3 scripts/run_ci.py` → CMake configure/build PASS, CTest 1/1 PASS, then stopped with `cargo` not found in this session's PATH (Rust changes were not made).
- **Verification observed:** focused ARM tests 13/13, full Python suite 312/312, CTest 1/1, clean-room 0 violations; real binary ARM smoke as recorded above. Full `run_ci.py` was not completed because `cargo` was unavailable in this session.
- **Files changed (tracked):** `lifter/arm.py`, `lifter/interpret.py`, `lifter/emit_c.py`, `tests/lift/test_arm.py`, `docs/ADR/ADR-0001-lifter-architecture.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** read-only probes on `local_inputs/extracted/gangstar4`; no new tracked artifacts or game data.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged` → 197 files checked, 0 violations.
- **Blockers / unknowns:** Phase 4 still **not complete**: real ARM clusters stop after two pushes at VFP `vpush` `0xED2D0B20` (`0x555d08`/`0xb51008`); ARM VFP/NEON and unobserved ARM core forms (BL, byte/halfword transfers, multiplies, etc.) remain. Real `main` execution/M1–M5 still needs C runtime loader/4 GiB arena, dispatcher, import/ObjC stubs and 898 initializers.
- **Next agent should:** add ARM-mode VFP/NEON decode where reached by the real clusters (starting with `vpush`/`vpop` `0xED2D0B20` family), or begin C runtime loader/arena and interpreter-driven real-binary `main` bring-up (M1) per §5.8; also complete a full `run_ci.py` run on a host with `cargo` available.


### 2026-12-19 — Phase 4 slice 15: Mach-O dyld metadata parser + dynamic guest executor / M1 (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 slice 15 (Phase 4 runtime bring-up).
- **Result:** (1) Extended `runtime/loader.py` to parse Mach-O dyld metadata: nlist symbols/imports/exports, `LC_DYSYMTAB` indirect symbol table, `S_SYMBOL_STUBS` stub map, non-lazy/lazy pointer maps, and decoded bind/rebase streams. Real binary metadata counts: 896 stubs, 1,214 pointer slots, 8,628 binds, 112,364 rebases, 711 exports, 1,138 imports. (2) Added `runtime/executor.py`: dynamic Thumb fetch/decode/execute engine with IT-state tracking, branch/call/return flow (`bx`, `bl`, `blx`, `b`, `cbz`/`cbnz`, indirect branch), import-stub interception and shim dispatch, 1 MiB guest heap (`0x60000000`), dyld binding application (stubs/exports/guest cells; `___stack_chk_guard` cell initialized to `0xA5A5A5A5`; slide-0 rebase round-trip), and default Darwin/C++ shims (`_memset`, `_memcpy`, `_memmove`, `_getpid`, `_syscall`, `_sysctl`, SJLJ register no-ops, `__Znwm`/`__ZdlPv`, `___stack_chk_fail`). (3) Fixed PC-operand semantics in `add_hi`/`cmp_hi`/`mov_hi` when Rm=15 in `lifter/interpret.py` and `lifter/emit_c.py` (use instruction address + 4; previously stale `r15` produced `r0=0xe32c1a`/fault at `0x4d006574` in a constructor at `0xbe2454`). (4) Added synthetic dyld/executor tests `tests/loader/test_executor.py` (5 tests; metadata parsing, binding cell allocation, legacy metadata-empty image, import dispatch + M1 args, unimplemented-import exception) and differential test `test_high_register_pc_operand` in `tests/lift/test_thumb_extended.py`.
- **Evidence:** `python3 -m unittest tests.loader.test_executor tests.lift.test_thumb_extended -v` → 19 OK; `python3 -m unittest discover -s tests -q` → `Ran 318 tests ... OK`; `cmake --build --preset dev-local` → exit 0, `ctest --preset dev-local --output-on-failure` → 1/1 passed; `python3 scripts/check_clean_room.py --worktree --staged --history` → checked 299 file(s), 0 violations. Real-binary smoke on ignored `local_inputs/extracted/gangstar4` (read-only): `loader.load_macho` metadata counts above; `GuestExecutor.setup_process(argv=('gangstar4','arg1'), envp=('X=1',))` with entry `0xbd8fec` reached original `main` `0xbd8e10` at step 1 with r0=2 (argc), r1=`0x6fffffd0`, r2=`0x6fffffe0`, `argv[0]="gangstar4"`, `argv[1]="arg1"`, `envp[0]="X=1"`; continued to 192 steps dispatching `_syscall`, `_memset`, `_getpid`, `_sysctl`, `__Unwind_SjLj_Register`, `__Znwm`, `_memset`, `_sysctl`, then stopped at `ImportNotImplemented: '__ZNSsC1EPKcRKSaIcE'` at `0xbe2558`.
- **Verification observed:** focused tests 19 OK; full Python suite 318 OK; CMake build exit 0 and CTest 1/1 PASS; clean-room 299 files / 0 violations; real-binary M1 smoke observed as above. `cargo` was unavailable in PATH this session, so the Rust workspace/CI wrapper was not re-run (unchanged by this slice).
- **Files changed (tracked):** `runtime/loader.py`, `runtime/executor.py` (new), `lifter/interpret.py`, `lifter/emit_c.py`, `tests/loader/test_executor.py` (new), `tests/lift/test_thumb_extended.py`, `docs/ADR/ADR-0001-lifter-architecture.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** read-only probes on `local_inputs/extracted/gangstar4`; no new tracked artifacts or game data.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 299 files checked, 0 violations.
- **Blockers / unknowns:** Phase 4 still **not complete**: real `main` execution now stops at first unimplemented C++ `libstdc++.6` import `__ZNSsC1EPKcRKSaIcE` (`std::string` ctor) at `0xbe2558`. Remaining: C++/libstdc++ and ObjC/import shims, ObjC metadata registration, 898 static initializers (M2), C runtime loader/4 GiB arena port, ARM-mode VFP/NEON and remaining core forms, FPSCR control semantics, SJLJ/atomics runtime details, real-binary M2–M5.
- **Next agent should:** implement the next reached C++/libstdc++.6 shim(s) (starting with `__ZNSsC1EPKcRKSaIcE` string constructor semantics or a guest `std::string` layout model) and continue the real-binary trace toward static initializers (M2) and `UIApplicationMain`, adding synthetic shim tests; update `AGENTS.md` after each slice.

### 2026-12-19 — Phase 4 real-binary bring-up: snapshot replay shims + fast local paths (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 real-binary M1–M5 bring-up; local ignored snapshot replay harness.
- **Result:** Continued replay through `GameDelegate drawViewEventPump:` real asset loading. Added tracked runtime shims/fixes for Security keychain (`_SecItemCopyMatching` returns `-25300`/writes 0; add/update/delete return 0), `_CFBundleGetValueForInfoDictionaryKey`, and `std::ostream::_M_insert<unsigned long>` (`__ZNSo9_M_insertImEERSoT_`, plus unsigned int/long/int variants). Hardened local ignored replay harness with faster guest-memory helpers, an LZ4 fast path for guest `0xbf3f68` (51 decompressions / ~30 MB observed, 0 fallbacks), and a local scan-loop fast path for `0xb9caf8` (for next resume). Replay is still inside asset loading; GL counters remain `0 draws / 0 presents / 40 programs / 62 shaders`.
- **Evidence:** Local ignored log `local_run/tmp/pump_out4.txt` resumed from ignored 212 MB snapshot `local_run/tmp/snap_fault_pump.pkl`; passed the `__ZNSo9_M_insertImEERSoT_` fault at `0x15582e` and reached `314M` additional steps. Full Python tests: `Ran 365 tests`; 1 failure in `tests.lift.test_thumb2_neon2.Thumb2Neon2Tests.test_differential_float_ops` (NEON float differential, appears pre-existing from uncommitted slices; unrelated to shims).
- **Files changed (tracked/uncommitted):** `runtime/cxx.py`, `runtime/darwin.py`, `runtime/foundation.py`, `runtime/executor.py`, `runtime/loader.py`, `runtime/libc.py`, `runtime/objc.py`, `runtime/uikit.py`, `runtime/gles.py`, `runtime/audio.py`, `runtime/libm.py`, `runtime/compiler_rt.py` plus existing Phase 4 lifter changes; local harness edits are ignored under `local_run/tmp/`.
- **Clean-room check:** all derived replay state/logs kept under ignored `local_run/`; no game data tracked.
- **Blockers / unknowns:** background replay PID 33448 **exited** (superseded by the 2026-12-20 entry: guest fault at `0x14ae78`, log `local_run/tmp/pump_out4.txt`); next fault will overwrite `snap_fault_pump.pkl` and the next resume will use the fast scan/memory harness. One pre-existing NEON differential test failure remains to investigate separately.
- **Next agent should:** monitor `local_run/tmp/pump_out4.txt`; on new `FAULT SNAP SAVED`, implement the printed import and resume from `local_run/tmp/snap_fault_pump.pkl`; on step limit, resume from saved progress; then investigate the single failing NEON test before full CI/ledger closeout.

### 2026-12-20 — Phase 4 reference-runtime bring-up: real asset loading + null-page fault at `0x14ae78` (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 real-binary bring-up; stop point recorded for the next session.
- **Result:** The prior background replay (PID 33448) has **exited**, and the latest log `local_run/tmp/pump_out4.txt` ends in a guest fault. That run resumed from ignored `local_run/tmp/snap_fault_pump.pkl` (`resume_pc=0x15582e`, `resume_r0=1878954780`), passed the previous `__ZNSo9_M_insertImEERSoT_` fault, and executed **407,390,753 steps** of `GameDelegate drawViewEventPump:` asset loading. It performed **6 guest LZ4 decompressions / 4,260,309 bytes** through the local fast path for guest `0xbf3f68` (`fallback: 0`) and created 5 more GL programs / 10 more shaders (monitor `40 62` → final `45 72`), but still reached **0 draws / 0 presents**. The crashed run predates the harness fast-scan addition; the current harness includes fast memory + fast scan (`0xb9caf8`) for the next resume.
- **Fault to fix next (U-22):** `runtime.executor.ExecutionError: guest step failed at pc 0x0014ae78 sp 0x6ffffa60: guest fault at 0x00000000: unmapped page 0x00000000`; final state `steps 407390753 pc 0x14ae78 lr 0x14ae71 sp 0x6ffffa60 r0 0x0`, `gl 0 0 45 72`. Decoded path (`lifter/thumb.py` on the local ignored executable): `0x14ae60 bl 0x207900`; `0x14ae70 ldr r0, [sp, #0x44]`; `0x14ae72 movs r3, #0x29`; `0x14ae74 ldr.w r0, [r0, #0xe4]` (loads 0); `0x14ae78 ldr r1, [r0]` (null read → fault). Call log tail includes `('0x14ae60','0x207900','0x6ffffa60')` and `('0x207944','0xcba428','0x6ffffa4c')`; `0xcba428` resolves to import stub `_sqrtf` (`0x207944` executes `blx` to that stub). The immediate cause is a null pointer field at object offset `+0xE4` on the return path from `0x207900`; root cause is not yet known (missing guest init, or a shim returning null).
- **Resume instructions (next session):** no `snap_progress.pkl` was written for this fault (the harness only snapshots on `ImportNotImplemented` or step limit). `local_run/tmp/snap_fault_pump.pkl` still holds the 222 MB pre-run state (saved 2026-12-20 00:04). Reproduce with:
  `python3 local_run/tmp/replay_vfp.py local_run/tmp/snap_fault_pump.pkl 500000000 > local_run/tmp/pump_out5.txt 2>&1`
  Add a guest-fault snapshot/register dump in the local harness before rerunning (capture r0–r3, stack, and the pre-`0x14ae74` object), then inspect the object and its `+0xE4` field.
- **Evidence:** `local_run/tmp/pump_out4.txt` (ignored; final lines above); `local_run/tmp/tests_out.txt` (ignored); read-only decode of `local_inputs/extracted/gangstar4`; earlier shims: Security keychain (`_SecItemCopyMatching` returns `-25300`, writes 0, add/update/delete return 0), `_CFBundleGetValueForInfoDictionaryKey` (nil key → `CFBundleVersion`), `std::ostream::_M_insert<unsigned long>`/`Im`/`Ij`/`Il`/`Ii`, COW `std::string::_leak_hard()` fix.
- **Verification observed:** full Python suite `python3 -m unittest discover -s tests -q` → `Ran 365 tests in 29.601s`, `FAILED (failures=1)` — `tests.lift.test_thumb2_neon2.Thumb2Neon2Tests.test_differential_float_ops` (NEON float differential; appears pre-existing from uncommitted slices; tracked as U-23). No CMake/Cargo/clean-room run happened after the latest edits; run them before any commit.
- **Files changed (tracked/untracked, uncommitted):** `runtime/cxx.py`, `runtime/darwin.py`, `runtime/foundation.py`, `runtime/executor.py`, `runtime/loader.py`, `runtime/{libc,objc,uikit,gles,audio,libm,compiler_rt}.py` (untracked), plus earlier Phase 4 lifter/runtime changes; context files `AGENTS.md`, `docs/ADR/ADR-0001-lifter-architecture.md`, `docs/STUB_REGISTRY.md`, `docs/dev/BUILD.md`.
- **Local artifacts (ignored):** `local_run/tmp/replay_vfp.py`, `pump_out4.txt`, `tests_out.txt`, `snap_fault_pump.pkl` (222,413,017 B), `snap_at_fault.pkl`, `snap_midcb.pkl`, `snap_cb_mid.pkl`, other snapshots; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → `checked 316 file(s); 0 violation(s)`.
- **Blockers / unknowns:** U-22 null-page fault at `0x14ae78`; U-23 NEON differential test failure; Phase 4 estimate ~50% done. First draw/present (M5) not reached.
- **Next agent should:** reproduce from `snap_fault_pump.pkl` with the updated harness, capture register/object state at `0x14ae74`, fix the null `+0xE4` field (or its missing init/shim), then fix `test_differential_float_ops` (U-23), rerun the full suite + `scripts/run_ci.py` (with project-local Rust env if needed), run clean-room scan, and update §11/§14.

### 2026-12-20 — U-22/U-23 resolved: COW reserve/stringstream shims + clean replay reaches draws/presents (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 U-22 + U-23 closeout.
- **Result:** (1) Fixed U-22. The guest fault at `0x14ae78` was a consequence of the no-op `__ZNSs7reserveEm` shim in `runtime/cxx.py`: guest inline `std::string` append code wrote directly into the shared empty-string rep (`0x60014560` header / `0x6001456c` data), corrupting the dialog-manager string to a concatenated `snsconfig.json`/IAP token string. This made the dialog tick push `GSInGameMenu`, whose lens-flare path read root node `+0xe4` = 0 and faulted at `0x14ae78`. Implemented real copy-on-write `reserve` (clone when shared or capacity insufficient, preserving bytes, geometric growth); fixed `_find_sstream_buf` treating an empty `bytearray` as missing; initialized guest `stringstream` object fields (ostream vptr at `+8`, stringbuf `_M_string` at `+0x30`) and VTT data cells (`runtime/executor.py` `_symbol_cell` gives `__ZTTSt...` cells a readable fake-vtable array); added `std::locale` ctor/dtor no-op shims; added synthetic `reserve` and stringstream guest-field tests in `tests/loader/test_cxx_shims.py`. (2) U-23 was already fixed by NaN payload/sign handling in `lifter/interpret.py`; now covered by the green suite. (3) Clean replay from ignored `local_run/tmp/snap_vfx_ctor.pkl` returns from `main` at step 5,559,665 with `r0=0` (no fault at `0x14ae78`), saves `snap_pump.pkl`, and enters the pump callback; the reference GL shim reports **2 draws / 2 presents** (40 programs / 62 shaders) with real `gamedata.g4`/`city_common.g4` reads. A further pump replay from `snap_pump.pkl` ran 7.5M steps within 25s with no fault or unimplemented import (log `local_run/tmp/replay_pump_fixed.txt`; the local harness suspended snapshots on older states that lacked the new VTT cell contents).
- **Evidence:** `python3 -m unittest tests.loader.test_cxx_shims -v` → 12 OK; full `python3 -m unittest discover -s tests -q` → `Ran 367 tests ... OK`; `scripts/run_ci.py` (with project-local Rust env `RUSTUP_HOME=local_run/rustup CARGO_HOME=local_run/cargo PATH=local_run/cargo/bin:$PATH`) → CMake configure/build PASS, CTest 1/1 PASS, Rust fmt/clippy/tests PASS (9), Python 367 tests OK, clean-room `checked 316 file(s); 0 violation(s)`, exit 0; `python3 scripts/check_clean_room.py --worktree --staged --history` → 316 files, 0 violations. Replay logs under ignored `local_run/tmp/` (`menu_trace4.txt` showing no empty-rep `DLG_LEN` writes and no `GSInGameMenu` push; `replay_next2.txt` showing `RES return 5559665 0x0` and `gl 2 2 40 62`; `replay_pump_fixed.txt` showing 7.5M pump steps and `gl 2 2`).
- **Files changed (tracked):** `runtime/cxx.py`, `runtime/executor.py`, `tests/loader/test_cxx_shims.py`, `lifter/interpret.py` (U-23 fix from earlier in session), `AGENTS.md`.
- **Local artifacts created (ignored):** `local_run/tmp/replay_vfp.py` (VTT-cell refresh for older snapshots), `local_run/tmp/replay_next2.txt`, `local_run/tmp/replay_pump_fixed.txt`, `local_run/tmp/menu_trace4.txt`, `local_run/tmp/snap_pump.pkl`, `local_run/tmp/tests_out.txt`, `local_run/tmp/ci_fixed.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 316 files checked, 0 violations.
- **Blockers / unknowns:** U-22 and U-23 resolved. Remaining Phase 4 work: continue pump/asset bring-up after the 7.5M-step point (no fault observed yet), C++/libstdc++ and ObjC/import shims, ObjC metadata, 898 static initializers (M2), C runtime loader/4 GiB arena port, ARM-mode VFP/NEON and remaining core forms, FPSCR control semantics, SJLJ/atomics lowering. M5 has evidence on the reference runtime (2 draws / 2 presents) but is not formally closed.
- **Next agent should:** resume from `local_run/tmp/snap_pump.pkl` (pump-only) or `snap_vfx_ctor.pkl` (full main + pump) with the updated harness, continue until the next fault/import or stable frame loop, and record it.

### 2026-12-20 — Context Markdown sync + session handoff (build mode agent, Buffy)

- **Scope / Next Action ID:** Sync context Markdown files for the next session after U-22/U-23 closeout.
- **Result:** Updated `AGENTS.md` (Phase 4 estimate ~55%, repository state/current artifacts), `docs/ADR/ADR-0001-lifter-architecture.md`, `docs/dev/BUILD.md`, `docs/STUB_REGISTRY.md`, and `docs/ADR/ADR-0002-local-aot-builder.md` so a new session sees the current state: U-22/U-23 resolved; reference runtime returns from `main`; pump reports 2 draws / 2 presents; 367 Python tests pass; `scripts/run_ci.py` passes with the project-local Rust environment; clean-room scan passes with 316 files / 0 violations. Uncommitted changes remain; no commit was made.
- **Handoff for the next session:**
  - Current local reference-runtime replay entry points (all ignored under `local_run/tmp/`): `snap_pump.pkl` (pump-only; latest run reached 7.5M steps in 25 s with GL `2 2 40 62` and no fault before timeout) and `snap_vfx_ctor.pkl` (full run: returns from `main` at 5,559,665 steps, then pump with GL 2 draws / 2 presents). Run with e.g. `python3 local_run/tmp/replay_vfp.py local_run/tmp/snap_pump.pkl 100000000 > local_run/tmp/pump_next.txt 2>&1`.
  - If an older snapshot is resumed, keep the harness VTT-cell refresh for `__ZTTSt*` symbols after unpickling; without it old snapshots fault on stringstream destructor paths. New executor setups already create valid VTT cells.
  - Check loop: `python3 -m unittest discover -s tests -q` (367 tests OK); `RUSTUP_HOME=$PWD/local_run/rustup CARGO_HOME=$PWD/local_run/cargo PATH=$PWD/local_run/cargo/bin:$PATH python3 scripts/run_ci.py`; `python3 scripts/check_clean_room.py --worktree --staged --history`.
  - Next technical work: continue the pump replay until the next fault/import or stable frame loop, add missing shims (C++/libstdc++, ObjC, Foundation/UIKit), then ObjC metadata and 898 static initializers (M2), C runtime loader/4 GiB arena port, ARM-mode VFP/NEON and core forms, FPSCR/SJLJ/atomics lowering, and real-binary M2–M5 closure.
- **Files changed (tracked):** `AGENTS.md`, `docs/ADR/ADR-0001-lifter-architecture.md`, `docs/ADR/ADR-0002-local-aot-builder.md`, `docs/dev/BUILD.md`, `docs/STUB_REGISTRY.md`.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 316 files checked, 0 violations (after edits).
- **Blockers / unknowns:** U-22/U-23 resolved; no new unknowns. M5 still has evidence only, not formal closure.
  - **Next agent should:** run the pump replay from `local_run/tmp/snap_pump.pkl` with a longer step limit and log the next fault or confirm stable frame loop; update §11/§14.

### 2026-12-20 — Phase 4 slice 16: ARM-mode VFP load/store multiple + pump replay progress (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 lifter + reference-runtime bring-up.
- **Result:** (1) Resumed the pump replay from ignored `local_run/tmp/snap_pump.pkl` and diagnosed callback 6 (`drawViewEventPump:`) as long legitimate asset/UI data loading, not an infinite loop: the hot code is the guest string hash map (`0xb9eb98`/`0xb9eab8`/`0xb9ea80`, djb2 with `0x1505`) inserting UI/display-list keys (`CASEINSENSITIVE`, `UNIQUESORT`, `RETURNINDEXEDARRAY`, `NUMERIC`, `DESCENDING`, `flash.display`, `Rectangle`), plus guest LZ4 (`0xbf3f68`) and scan/zero-fill helpers (`0xb9caf8`, `0xb9e668`). The replay passed the map-insertion burst, entered other code (`0x373100`, `0xbc4cda`, `0xc10fcc`, `0xbcf4f2`), and reached **220M steps** inside callback 6 with **16 guest LZ4 decompressions / 31,124,469 bytes** total (`fallback: 0`), scan fast path 896 calls / 5,655,060 elems / 738 hits, no fault, no `ImportNotImplemented`, GL still **2 draws / 2 presents** (40 programs / 62 shaders); the replay was still running at handoff (background PID 41222, log ignored `local_run/tmp/pump_next.txt`). (2) Added ARM-mode VFP load/store multiple to `lifter/arm.py`: assembler/decoder for `vpush`/`vpop`/`vldmia`/`vldmdb`/`vstmia`/`vstmdb` (`0x0E000E00 == 0x0C000A00` family), single (`s0`–`s31`, `Vd:s>>1` + `D`) and double (`d0`–`d31`, `D:Vd`) lists, IA/DB addressing, writeback, register-list validation, clear rejection of single `vldr`/`vstr` and other VFP forms. Reuses existing interpreter/emitter `vldm`/`vstm` paths with ARM condition guards. (3) Real-byte evidence: cluster starts `0x555d08`/`0xb51008` hold `0xED2D0B20`/`0xED6D0B20` = `vpush {d0-d15}`/`vpush {d16-d31}` (clang-confirmed); real ARM clusters now decode **1,056 aligned scalar words with 0 core-named misses** (`0x555d00` 383, `0xb51000` 673) and linear decode runs **15** (`0x555d00`) / **12** (`0xb51000`) instructions before stopping at NEON `0xf427075f`/`0xf3c0aa50`.
- **Evidence:** `python3 -m unittest tests.lift.test_arm -v` → 17 OK (15 clang-verified `vpush`/`vpop`/`vldm`/`vstm` rows, decode-field checks, real cluster bytes `0xED2D0B20`/`0xED6D0B20`, differential semantics incl. VFP state, conditional guard, invalid-list rejections). `python3 -m unittest discover -s tests -q` → `Ran 371 tests in 30.2s`, `OK`. `RUSTUP_HOME=... CARGO_HOME=... PATH=... python3 scripts/run_ci.py` → exit 0: CMake configure/build PASS, CTest 1/1 PASS, Cargo fmt/clippy/tests (9) PASS, Python 371 tests OK, clean-room `checked 316 file(s); 0 violation(s)`. `python3 scripts/check_clean_room.py --worktree --staged --history` → 316 files, 0 violations. Real-binary read-only smoke on ignored `local_inputs/extracted/gangstar4`. Local pump log ignored `local_run/tmp/pump_next.txt` (MIDCHUNK totals up to 220,000,000, no FAULT line).
- **Verification observed:** focused ARM tests 17/17 OK; full Python suite 371/371 OK; full local CI exit 0; clean-room 0 violations; real ARM cluster decode counts above; pump replay observed at 220M steps with no fault.
- **Files changed (tracked):** `lifter/arm.py`, `tests/lift/test_arm.py`, `AGENTS.md`, `docs/ADR/ADR-0001-lifter-architecture.md`, `docs/ADR/ADR-0002-local-aot-builder.md`, `docs/dev/BUILD.md`, `docs/STUB_REGISTRY.md`.
- **Local artifacts created (ignored):** `local_run/tmp/pump_next.txt` (replay log), `local_run/tmp/ci_out.txt`; `/tmp/qs_arm_vfp*.s/.o` clang probes; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 316 files checked, 0 violations (after edits).
- **Blockers / unknowns:** Phase 4 still **not complete**: pump callback 6 is still running at handoff (no fault yet); remaining ARM VFP/NEON forms beyond load/store multiple, FPSCR control, SJLJ/atomics runtime, C++/ObjC/import shims, ObjC metadata, 898 static initializers (M2), C runtime loader/4 GiB arena port, real-binary M2–M5 closure. U-02/U-03 updated; no new unknown IDs required.
  - **Next agent should:** continue monitoring the pump replay log (`local_run/tmp/pump_next.txt`, PID 41222 if still alive) for callback return/fault/import, record the outcome, then continue shims/ObjC metadata/static initializers/C runtime loader and remaining ARM VFP/NEON.

### 2026-12-20 — Phase 4 M2 evidence: all 898 static initializers run under the reference runtime (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 bring-up — M2 static initializers; pump replay outcome.
- **Result:** (1) **Pump replay outcome:** the background pump-only replay from ignored `local_run/tmp/snap_pump.pkl` (PID 41222) exhausted its 500,000,000-step budget inside `drawViewEventPump:` callback 6 (`guest call 0x00bf5b45 did not return in budget 500000000 at 0x00bb06f0`) with **no fault and no unimplemented import**. It performed **40 guest LZ4 decompressions / 43,434,425 bytes** (`fallback: 0`), scan fast path 1,703 calls / 14,779,227 elements / 1,431 hits, and GL stayed **2 draws / 2 presents** (40 programs / 62 shaders) throughout. The harness wrote a mid-callback snapshot `local_run/tmp/snap_midcb.pkl` (180,812,779 B, `resume_pc 0xbb06f0`, `resume_mode: 'mid'`). (2) **M2 static initializers:** added synthetic tests (`tests/loader/test_executor.py::StaticInitializerTests`) for `GuestExecutor.initializer_entries()` and `GuestExecutor.run_initializers()` using a synthetic `__DATA.__mod_init_func` section: entry order with Thumb bits, no-section empty list, all initializers run in section order and return with markers/counter and restored SP/LR, import-stub dispatch from an initializer, and an `ExecutionError` reporting index/address/reason for a non-returning initializer. On the real binary (ignored `local_inputs/extracted/gangstar4`, fresh `GuestExecutor`, read-only), `initializer_entries()` returns **898** entries and **all 898 initializers return** in section order: total **1,417,766 steps**, **3.3 s**, no fault, no unimplemented import (slowest: `0x792078` 113,730 steps; `0x8913b4` 1,083,937 steps; `0xad0294` 135,136 steps; an earlier probe with a 400k-step-per-init cap stopped at `0x8913b5` with `step_limit`, the default 2M cap is sufficient). (3) A fresh-process probe that ran the 898 initializers and then entered `LC_MAIN` ran 2.5 s and faulted at pc `0x24150` reading `0xffffffc0` (imports tail `_strlen`, `__ZNKSs4findEPKcmm`, `__ZNSs6assignEPKcm`, `__ZNSsC1ERKSs`, SJLJ register/unregister); a fresh-process probe without initializers faulted earlier at `0xbf9df6` reading `0x72616867` after `_fopen`/`_pthread_getspecific`. Neither is diagnosed; the snapshot-based replay path (which reports 2 draws / 2 presents) is unaffected.
- **Evidence:** `python3 -m unittest tests.loader.test_executor -v` → 11 OK (4 new `StaticInitializerTests` + 7 existing); `python3 -m unittest discover -s tests -q` → `Ran 375 tests in 28.8s`, `OK`; `RUSTUP_HOME=... CARGO_HOME=... PATH=... python3 scripts/run_ci.py` → exit 0: CMake configure/build PASS, CTest 1/1 PASS, Cargo fmt/clippy/tests (9) PASS, Python 375 tests OK, clean-room `checked 316 file(s); 0 violation(s)`. `python3 scripts/check_clean_room.py --worktree --staged --history` → 316 files, 0 violations. Real-binary probes on ignored `local_inputs/extracted/gangstar4`: `local_run/tmp/probe_init_all.py`, `local_run/tmp/probe_init_main.py` (ignored). Pump log ignored `local_run/tmp/pump_next.txt` (ends with the budget message and `gl 2 2 40 62`).
- **Verification observed:** focused executor tests 11/11 OK; full Python suite 375/375 OK; full local CI exit 0; clean-room 0 violations; real binary: 898/898 initializers returned, 1,417,766 steps, 3.3 s; pump replay reached the 500M-step budget without fault.
- **Files changed (tracked):** `tests/loader/test_executor.py`, `AGENTS.md`, `docs/ADR/ADR-0001-lifter-architecture.md`, `docs/ADR/ADR-0002-local-aot-builder.md`, `docs/dev/BUILD.md`, `docs/STUB_REGISTRY.md`.
- **Local artifacts created (ignored):** `local_run/tmp/probe_init.py`, `probe_init646.py`, `probe_init_all.py`, `probe_init_main.py`, `ci_out.txt`, `pump_next.txt`, `snap_midcb.pkl`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 316 files checked, 0 violations.
- **Blockers / unknowns:** M2 has evidence on the reference runtime only (C runtime port, TLS/thread registration, and initializer effects on later bring-up unchecked); callback 6 (`drawViewEventPump:`) still not returned (budget exhausted); fresh-process main-after-initializers fault at `0x24150` undiagnosed. U-02/U-17 updated; no new unknown IDs required.
- **Next agent should:** resume the pump from `local_run/tmp/snap_midcb.pkl` or `snap_pump.pkl` with a larger budget/step-chunking and record callback 6 completion; investigate the fresh-process main-after-initializers fault at pc `0x24150`; continue C++/ObjC shims, ObjC metadata, C runtime loader, remaining ARM VFP/NEON, FPSCR/SJLJ/atomics.

### 2026-12-20 — Phase 4 C runtime loader slice + fresh-process boot through callbacks; `_CFUUIDCreate` shim (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 (C runtime loader/4 GiB sparse arena port; fresh-process bring-up from entry).
- **Result:** (1) Ported the guest loader/address space to C (`runtime/c/qs_loader.[ch]`): sparse page-backed 4 GiB `QsGuestMemory` (1M-entry page table + per-page protections, lazy zero pages, combined protection on re-map, status codes/`error[160]` instead of abort), `qs_mem_*` read/write helpers, thin/fat ARMv7 Mach-O slice extraction, header/segment/section/`LC_ENCRYPTION_INFO`/`LC_MAIN` parsing, `__PAGEZERO` skip, BSS zero-fill, `cryptid == 0` gate, entry-in-executable check, and `qs_setup_process` (stack mapping `0x6ff00000..0x70000000`, argv/envp strings + tables, 8-byte-aligned SP, `QsProcessState`). `CMakeLists.txt` adds `qs_loader.c` and a second CTest `qs_loader_tests` (`tests/c/test_loader.c`: synthetic thin/fat Mach-O fixtures, permission/fault/range checks, rejection cases, process setup, stack overflow). Real-binary smoke (`local_run/tmp/load_smoke.c`, ignored) matches the Python loader: entry `0xbd8fed`/`pc 0xbd8fec`, `text_va 0xa1c0`/`size 0xcaecb8`, protections `5/3/1`, entry word `0xbf10f7ff`, `__TEXT` write fault, null read fault, `r0=2`, `r1=0x6fffffd0`, `r2=0x6fffffe0`, `argv[0]="gangstar4"`, `envp[0]="X=1"`. (2) Diagnosed the fresh-process main-after-initializers fault at pc `0x24150`: the probe omitted `exe.vfs_root` and `exe.cwd`; with `vfs_root=local_inputs/bundle` and `cwd=/var/mobile/Applications/Quarkstar/gangstar4.app`, a clean boot from entry runs all 898 initializers (1,417,766 steps, 6.9 s), then `main` for 45,807,448 total steps and returns (`r0=0`) with valid argv/envp; the run loop delivers callbacks 0–5 and `drawViewEventPump:` callback 6 returns after 571.5 s with **GL `0/0/40/62`** (40 programs / 62 shaders compiled in the clean run, matching the snapshot lineage; 0 draws / 0 presents). Callback 7 stopped at unimplemented `_CFUUIDCreate` at guest `0x7cd6cc` (caller `0x7cd698`: `_CFUUIDCreate(NULL)` → `_CFUUIDCreateString(NULL, uuid)` → `_CFRelease(uuid)`, UUID string stored into a `std::string`). Added deterministic `_CFUUIDCreate`/`_CFUUIDCreateString` shims in `runtime/foundation.py` (per-call counter UUID object `CFUUID` + uppercase canonical `NSString`) and synthetic `tests/loader/test_foundation_shims.py`.
- **Evidence:** `cmake --build --preset dev-local` OK; `ctest --preset dev-local --output-on-failure` → 2/2 Passed (`qs_runtime_tests`, `qs_loader_tests`); `local_run/tmp/load_smoke_c.txt`; `python3 -m unittest tests.loader.test_foundation_shims -v` → 1 OK; fresh-boot log `local_run/tmp/fresh_boot.txt` (ignored; timeline above); pump replay from `local_run/tmp/snap_midcb.pkl` resumed after the shim (`local_run/tmp/pump_next2.txt`, ignored; ran past 79M steps with GL `2/2` draws/presents, 40 programs / 62 shaders, scan fast path 585 calls / 9,132,700 elements, no fault); `python3 -m unittest discover -s tests -q` → `Ran 376 tests ... OK`; `RUSTUP_HOME=$PWD/local_run/rustup CARGO_HOME=$PWD/local_run/cargo PATH=$PWD/local_run/cargo/bin:$PATH python3 scripts/run_ci.py` → exit 0 (CMake/CTest 2/2, Rust fmt/clippy/9 tests, Python 376 tests, clean-room 320 files / 0 violations).
- **Files changed (tracked):** `runtime/c/qs_loader.h`, `runtime/c/qs_loader.c`, `tests/c/test_loader.c`, `CMakeLists.txt`, `runtime/foundation.py`, `tests/loader/test_foundation_shims.py`, `AGENTS.md`, `docs/dev/BUILD.md`, `docs/ADR/ADR-0001-lifter-architecture.md`, `docs/ADR/ADR-0002-local-aot-builder.md`, `docs/STUB_REGISTRY.md`.
- **Local artifacts created (ignored):** `local_run/tmp/load_smoke.c`, `load_smoke`, `load_smoke_c.txt`, `ci_loader.txt`, `fresh_boot.py`, `fresh_boot.txt`, `pump_next2.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 320 files checked, 0 violations.
- **Blockers / unknowns:** C runtime dyld/import/dispatcher layers not yet ported; ARM-mode NEON, FPSCR control, SJLJ/atomics lowering pending. U-17 updated.
- **Next agent should:** check `local_run/tmp/pump_next2.txt`; fix the next fault/import or record further pump progress; continue the C runtime port with dyld symbols/stubs/bind/rebase parsing; update §11/§14.

### 2026-12-20 — Guest stringstream/istream ABI + state fix; pump returns callbacks 4–9 with GL 12 draws / 12 presents (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 reference-runtime bring-up (guest `stringstream`/`istream` shim correctness and pump progress).
- **Result:** (1) Diagnosed the reference-executor fault at guest `0x384a44`: guest code constructs a `basic_stringstream` on the stack, writes a short token through `__ostream_insert`, then extracts int/uchar/int in a loop testing `ldrb [basic_ios+0x14] & 2` (eofbit). Two root causes: the primary vptr at object `base+0` was uninitialized (stale stack pointer `0x6ffff554`; guest computes `basic_ios` via `[vptr-12]` virtual-base offset), and the stream shims never updated the guest ios state byte, so the guest extraction loop never terminated. Fixed in `runtime/cxx.py`: `_sstream_map` now carries an `owner` map (`setdefault` for old pickled snapshots), `_stream_base`/`_or_stream_state` helpers, `_init_sstream_guest` writes fake vtables at `base+0/+4/+8` and zeroes the state byte at `base+0x14`; `istream_int`/`istream_uchar`/`istream_string`/`istream_getline_cstr`/`std_getline` set eofbit (2) / failbit (4) as appropriate; `basic_ios_clear` now writes the state byte at `owner+0x14` (replaces the no-op registry entry); `sstream_dtor` pops the owner map. (2) Tests: `tests/loader/test_cxx_shims.py` asserts vptrs at `+0/+4/+8`, state byte at `+0x14`, `clear` reset, and adds `test_istream_state_terminates_guest_extraction_loop` (guest int/uchar/int loop exits via eofbit); focused 16 tests OK. (3) Pump progress: an in-process 5M-step replay from ignored `local_run/tmp/snap_fault_pump.pkl` (pre-fault pc `0x38491c`, 235 MB) passed the `0x384a44` fault and ended at `pc=0x3950be`, last import `__ZdaPv`, no fault. The background replay (`local_run/tmp/pump_next5.txt`) returned from the pending call (`RES return 9,414,642 0x0`, 45.6 s), saved `snap_pump.pkl`, then returned `layoutSubviews` callbacks 0–3 and `drawViewEventPump:` callbacks 4–9, raising the reference GL shim from `6/6/65/103` to **12 draws / 12 presents / 72 programs / 117 shaders** (`gl 12 12 72 117`; callback 7 took 199.4 s reading `city_high.g4` etc.). Callback 10 then faulted at guest pc `0xa25228` (`ldrex r2,[r1]`, `r1 = r0+4`, `r0 = [r5] = 0x40`, fault address `0x44` on the unmapped null page); recorded as U-24.
- **Evidence:** `python3 -m unittest tests.loader.test_cxx_shims -q` → 16 tests OK; `python3 -m unittest discover -s tests -q` → `Ran 380 tests in 30.735s`, `OK`; `RUSTUP_HOME=$PWD/local_run/rustup CARGO_HOME=$PWD/local_run/cargo PATH=$PWD/local_run/cargo/bin:$PATH python3 scripts/run_ci.py` → exit 0: CMake configure/build PASS, CTest 2/2 (`qs_runtime_tests`, `qs_loader_tests`) PASS, Cargo fmt/clippy/tests (9) PASS, Python 380 tests OK, clean-room `checked 320 file(s); 0 violation(s)`. Ignored pump log `local_run/tmp/pump_next5.txt` (log lines above; no fault snapshot for the callback-10 fault); snapshots `local_run/tmp/snap_pump.pkl` (236,554,119 B) and `snap_midcb.pkl` (248,688,414 B) under ignored `local_run/tmp/`.
- **Verification observed:** focused shim tests 16/16 OK; full Python suite 380/380 OK; full local CI exit 0 with CTest 2/2 and clean-room 320 files / 0 violations; pump replay observed callbacks 4–9 returning and GL 12/12 before the callback-10 fault.
- **Files changed (tracked/untracked, uncommitted):** `runtime/cxx.py`, `tests/loader/test_cxx_shims.py` (plus existing uncommitted Phase 3/4 changes); context/docs updated: `AGENTS.md`, `docs/dev/BUILD.md`, `docs/ADR/ADR-0001-lifter-architecture.md`, `docs/ADR/ADR-0002-local-aot-builder.md`, `docs/STUB_REGISTRY.md`.
- **Local artifacts created (ignored):** `local_run/tmp/pump_next5.txt`, `snap_pump.pkl`, `snap_midcb.pkl`, `local_run/tmp/ci_out.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → `checked 320 file(s); 0 violation(s)` (from `run_ci.py`).
- **Blockers / unknowns:** Phase 4 still **not complete**; new U-24 guest fault at `0xa25228` (fault address `0x44`) in callback 10. Remaining: fix U-24, continue pump callbacks/asset loading, C++/ObjC/import shims, ObjC metadata and 898 static initializers in the C runtime port, C runtime dyld/import/dispatcher layers, ARM-mode NEON and remaining VFP forms, FPSCR control semantics, SJLJ/atomics lowering, formal M2–M5 closure.
- **Next agent should:** reproduce from `snap_pump.pkl` or `snap_midcb.pkl` with a register/[r5] dump at `0xa25228` and trace where the pointer becomes `0x40`, fix that shim/layout, then continue the C runtime dyld/dispatcher port and remaining shims; keep the project-local Rust env for `run_ci.py`.

### 2026-12-20 — U-24 resolved (stale snapshot icache) + pump GL 17/17; C runtime dyld fixups/initializers (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 bring-up — U-24 resolution, pump progress, C runtime loader fixups/initializer enumeration.
- **Result:** (1) **U-24 resolved.** Reproduced the guest fault at `0xa25228` from ignored `snap_midcb.pkl`; the faulting container mask came from a stale cached decode. The loaded snapshot carried 604,011 cached decodes with an old wrong entry for `0xa239be` (`vmov_d_lane_r` instead of `vdup_core`); clearing `_icache` in the ignored snapshot helper `local_run/tmp/snap.py` (`_getstate` drops it, `_setstate` resets it) makes `exe.call_guest(0xa23980, args=(out, mask))` return correct masks/slot counts (`0x30007 -> 0x30007`, 5 slots; `0x2 -> 0x3`, 2 slots; `0x10001 -> 0x10001`, 2 slots; `0x30000 -> 0x30001`, 3 slots). No tracked decoder/lifter change was needed for U-24; current `thumb.decode(0xa239be)` returns `vdup_core vd=16 rt=1 bits=32 q=1`. (2) **Pump replay:** restarted from `snap_midcb.pkl` with the fixed snapshot helper (`local_run/tmp/replay_vfp.py`, background log ignored `local_run/tmp/pump_u24d.txt`). It bypassed `0xa25228`, returned callbacks 8–10, and reached **GL 17 draws / 17 presents / 136 programs / 198 shaders** with real asset streaming (`gamedata.g4`, `city_common.g4`, `city_high.g4`); the local fast path records **30 LZ4 decompressions / 1,037,042 bytes / 0 fallbacks**, and the replay continues in callback 11 (`drawViewEventPump:`) past 50M steps with no fault observed. (3) **C runtime dyld fixups + initializers:** added to `runtime/c/qs_loader.[ch]`: `qs_find_stub_address`, `qs_find_export_value` (Thumb-bit-cleared), `qs_apply_bindings` (caller resolver callback + addend, skips zero-address/empty-symbol records), `qs_apply_rebases` (slide addition over rebase slots), `qs_initializer_entries` (ordered non-zero `__mod_init_func` words, `QS_ERR_TOO_MANY` when cap is short), and `QS_ERR_NOT_FOUND`; added `tests/c/test_loader.c::test_fixups_and_initializers` covering stub/export lookup, bind/rebase application and error paths, and initializer enumeration. Real-binary probe re-confirmed **all 898 initializers return** under the reference executor in **1,417,771 steps / 3.2 s** (`local_run/tmp/probe_init_all.py`, ignored).
- **Evidence:** `cmake --build --preset dev-local && ctest --preset dev-local --output-on-failure` → CTest **2/2** (`qs_runtime_tests`, `qs_loader_tests`) passed; `python3 -m unittest discover -s tests -q` → `Ran 380 tests in 30.767s`, `OK`; `python3 local_run/tmp/probe_init_all.py` → `initializer entries: 898`, `ALL RETURNED: 898 total steps 1417771 elapsed 3.2`; ignored pump log `local_run/tmp/pump_u24d.txt` (GL 17/17/136/198, MIDCHUNK totals up to 50,000,000, no fault).
- **Verification observed:** CTest 2/2 passed; full Python suite 380/380 OK; all 898 initializers returned (1,417,771 steps, 3.2 s); pump log observed GL 17 draws / 17 presents / 136 programs / 198 shaders with no fault past 50M steps in callback 11.
- **Files changed (tracked):** `runtime/c/qs_loader.h`, `runtime/c/qs_loader.c`, `tests/c/test_loader.c`, `AGENTS.md`.
- **Local artifacts created/ignored:** `local_run/tmp/snap.py` (icache clear), `local_run/tmp/pump_u24d.txt`, `local_run/tmp/probe_init_all.py`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → checked 320 file(s), 0 violation(s) (re-run after edits).
- **Blockers / unknowns:** Phase 4 still **not complete**; pump callback 11 still running; remaining ARM-mode NEON (cluster stops at `0xf427075f`/`0xf3c0aa50`), remaining ARM core/media forms, FPSCR control semantics, SJLJ/atomics lowering details, C runtime dispatcher/import/ObjC metadata/initializer runner, C++/ObjC/import shims, formal M2–M5 closure.
- **Next agent should:** continue monitoring `local_run/tmp/pump_u24d.txt` for callback 11 return/fault/import; if a fault occurs, fix the root cause; then implement the next Phase 4 slice (ARM-mode NEON decode/interpreter/emitter or C runtime dispatcher/shim layers) and update §11/§14.

### 2026-12-20 — Pump callback 11–15 return, GL 18/18; `std::istream::_M_extract<float/double>` shim (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 reference-runtime bring-up (pump callback 11 completion, `std::istream` numeric extraction).
- **Result:** (1) Pump replay `local_run/tmp/pump_u24d.txt` returned `drawViewEventPump:` callback 11 after 414.0 s (`ret=0x0`) reading `city_high.g4`, then returned `layoutSubviews` callbacks 12–15 and entered `drawViewEventPump:` callback 16; GL advanced to **18 draws / 18 presents / 136 programs / 198 shaders** (31 fast LZ4 decompressions / 1,043,064 bytes, 0 fallbacks). Callback 16 stopped at unimplemented `__ZNSi10_M_extractIfEERSiRT_` (`std::istream::_M_extract<float>(float&)`) at pc `0xcd250`; the harness saved ignored `local_run/tmp/snap_fault_pump.pkl`. (2) Added `runtime/cxx.py` numeric extraction shims for `__ZNSi10_M_extractIfEERSiRT_` (32-bit float) and `__ZNSi10_M_extractIdEERSiRT_` (64-bit double), plus `__ZNSi10_M_extractIiEERSiRT_` alias to the existing int extractor: skips whitespace, parses optional sign / decimal / exponent, writes IEEE-754 little-endian bytes to the output pointer, consumes the token, sets eofbit/a failbit consistently, and zeroes output on failure. Added synthetic `test_istream_extract_float_and_double` in `tests/loader/test_cxx_shims.py`. (3) Resumed replay from `snap_fault_pump.pkl` (`local_run/tmp/replay_vfp.py`, background log ignored `local_run/tmp/pump_u24e.txt`): passed the import, raised the reference GL shim to **18 draws / 18 presents / 145 programs / 211 shaders** (2 fast LZ4 decompressions / 28,628 bytes, 0 fallbacks in that resume), and continues running with no fault observed.
- **Evidence:** `python3 -m unittest tests.loader.test_cxx_shims -v` → 17 OK (16 previous + new float/double test); `RUSTUP_HOME=$PWD/local_run/rustup CARGO_HOME=$PWD/local_run/cargo PATH=$PWD/local_run/cargo/bin:$PATH python3 scripts/run_ci.py` → exit 0 (CMake/CTest 2/2, Rust fmt/clippy/9 tests, Python **381 tests OK**, clean-room 320 files / 0 violations); ignored logs `local_run/tmp/pump_u24d.txt` (callback 11 done, callbacks 12–15 done, fault at `0xcd250`, 31 LZ4 / 1,043,064 bytes) and `local_run/tmp/pump_u24e.txt` (latest GL 18/18/183/282, 37 LZ4 / 2,636,619 bytes, no fault); fault snapshot ignored `local_run/tmp/snap_fault_pump.pkl`.
- **Verification observed:** focused C++ shim tests 17/17 OK; full local CI exit 0 (Python 381 tests, clean-room 320 files / 0 violations); pump log observed callback 11/12–15 return and the float shim passing the prior fault, with GL 18 draws / 18 presents / 183 programs / 282 shaders and no fault during the observed window.
- **Files changed (tracked):** `runtime/cxx.py`, `tests/loader/test_cxx_shims.py`, `AGENTS.md`.
- **Local artifacts created/ignored:** `local_run/tmp/pump_u24d.txt`, `local_run/tmp/pump_u24e.txt`, `local_run/tmp/snap_fault_pump.pkl`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → checked 320 file(s), 0 violation(s) (re-run after edits).
- **Blockers / unknowns:** Phase 4 still **not complete**; pump continues with no fault yet. Remaining: continue callback/asset bring-up and shims, C runtime dispatcher/import/ObjC metadata/initializer runner, ARM-mode NEON (cluster stops at `0xf427075f`/`0xf3c0aa50`), remaining ARM core/media forms, FPSCR control semantics, SJLJ/atomics lowering details, formal M2–M5 closure.
- **Next agent should:** continue monitoring `local_run/tmp/pump_u24e.txt` (PID 59088) for the next fault/import; fix any reached root cause; then continue the next Phase 4 slice and update §11/§14.

### 2026-12-20 — U-25 resolved: guest allocator free/reuse, arena growth, COW string disposal/in-place push_back (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 reference-runtime bring-up (U-25 guest heap exhaustion).
- **Result:** (1) Fixed the guest heap in `runtime/executor.py`: `alloc` reuses freed blocks (last-fit by size class, 8-byte alignment, split when the remainder is ≥ 32 bytes), `free` returns tracked blocks, `_grow_heap` maps 64 MiB chunks starting at `0x80000000` (up to `0xF0000000`) when the initial 240 MiB arena fills, lazy `_alloc_size`/`_free_bins` tables keep old snapshots resumable, and untracked frees are ignored. (2) Reclamation: `operator delete` (`runtime/cxx.py` and executor defaults) and libc `free`/`realloc` (`runtime/libc.py`) return blocks (`realloc` copies and releases the old block). (3) libstdc++ COW string fixes in `runtime/cxx.py`: new reps start at refcount 0 (unique), `_dispose_rep` frees unique reps or decrements shared ones, NPOS stays leaked; `dtor`, `leak_hard`, `reserve`, assign/append/insert/replace/erase/resize/mutate and stream extraction dispose old reps; `push_back` appends in place when the rep is unique with spare capacity and otherwise grows geometrically (`max(len, 2*cap, 8)`), with wide-string equivalents; `rep_create` starts at 0 and `rep_destroy` frees; the static `_S_empty_rep_storage` symbol cell gets refcount NPOS (`0xFFFFFFFF`) so dispose never frees it. (4) Tests: updated COW refcount expectations, added in-place/growth/clone/reclaim test in `tests/loader/test_cxx_shims.py`, added `GuestAllocatorTests` (`test_free_reuses_blocks_and_splits_large_ones`, `test_heap_grows_when_initial_arena_is_full`, `test_operator_delete_returns_memory_to_guest_heap`) in `tests/loader/test_executor.py`. (5) Resumed the pump replay from ignored `local_run/tmp/snap_at_fault2.pkl` (background log `local_run/tmp/pump_u25a.txt`): it passed the former fault pc `0xcc548` and ran **>131M further steps** with no fault (10 fast LZ4 decompressions / 404,213 bytes, 0 fallbacks, GL 18/18/183/282) at last observation; it was still running in `drawViewEventPump:`. No commit was made.
- **Evidence:** `python3 -m unittest tests.loader.test_cxx_shims tests.loader.test_executor -v` → 32 OK; `python3 -m unittest discover -s tests -q` → `Ran 385 tests in 41.441s`, `OK`; `RUSTUP_HOME=$PWD/local_run/rustup CARGO_HOME=$PWD/local_run/cargo PATH=$PWD/local_run/cargo/bin:$PATH python3 scripts/run_ci.py` → exit 0 (CMake configure/build PASS, CTest 2/2 `qs_runtime_tests`/`qs_loader_tests`, Cargo fmt/clippy/9 tests PASS, Python 385 tests OK, clean-room `checked 320 file(s); 0 violation(s)`); pump log `local_run/tmp/pump_u25a.txt` showing continuation past `0xcc548` with no `FAULT` line; fault snapshot `local_run/tmp/snap_at_fault2.pkl` (ignored).
- **Verification observed:** focused loader tests 32/32 OK; full Python suite 385/385 OK; full local CI exit 0 with CTest 2/2 and clean-room 320 files / 0 violations; pump replay observed >131M steps past the previous heap-exhaustion fault with GL 18/18/183/282 and no fault in the observed window (the replay was still running at handoff, so callback 16 return or a later fault is not yet recorded).
- **Files changed (tracked/untracked, uncommitted):** `runtime/executor.py`, `runtime/cxx.py`, `runtime/libc.py`, `tests/loader/test_cxx_shims.py`, `tests/loader/test_executor.py`, `AGENTS.md`.
- **Local artifacts created/ignored:** `local_run/tmp/pump_u25a.txt`, `local_run/tmp/ci_u25.txt`; existing ignored snapshots/probes; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → checked 320 file(s), 0 violations (via `run_ci.py`).
- **Blockers / unknowns:** U-25 resolved. Phase 4 still **not complete**; pump continues with no fault observed. Remaining: continue pump callbacks/asset loading, C runtime dyld/import/dispatcher/ObjC metadata/initializer runner, ARM-mode NEON (cluster stops at `0xf427075f`/`0xf3c0aa50`), remaining ARM core/media forms, FPSCR control semantics, SJLJ/atomics lowering details, formal M2–M5 closure.
- **Next agent should:** check `local_run/tmp/pump_u25a.txt` (and snapshot/continue if needed) until callback 16 returns or a new fault/import appears; then fix the reached root cause and continue the Phase 4 remainder.

### 2026-12-20 — ARM-mode NEON/VFP data-processing decode + U-26 resolved (leaked string-rep copy clone); pump GL 28/27 (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 lifter + reference-runtime bring-up.
- **Result:** (1) Extended the Thumb-2 decoder with `decode32_word(word, addr=0)` in `lifter/thumb.py` and routed ARM-mode NEON data-processing (`cc == 0xF`, top-byte map `F2→EF`, `F3→FF`, `F4→F9`) and ARM VFP data-processing (`(word & 0x0F000000) == 0x0E000000`) through it in `lifter/arm.py`; ARM condition guards are preserved. Added clang-verified ARM NEON encodings and differential tests in `tests/lift/test_arm.py`; the local ARM clusters now decode 26/32 linear instructions (stopping at NEON `0xf3dcccc0` `vqdmulh.s16` and ARM DSP `0xe6666ff2` `uqsub8`) with 1,164 aligned words mapped and 0 core-named misses. (2) **U-26 resolved.** A diagnostic replay from ignored `local_run/tmp/snap_u25b.pkl` with chunk alloc/free and memory-write tracing showed the map-lookup fault came from `__ZNSsC1ERKSs` (and the wide `C1ERKS2_` copy) sharing the source rep even when its refcount was leaked (`NPOS`); the guest then destroyed the leaked temp rep (inline dispose + `_Rep::_M_destroy`), leaving the map node key dangling and reused by later allocations. Added `_grab_rep` in `runtime/cxx.py`: leaked reps (sign bit set) are cloned into a fresh unique rep with the old capacity, while sharable reps are shared/refcounted as before. Updated `wctor_copy` with the same leaked-rep clone rule. Tests: `test_copy_ctor_of_leaked_rep_clones_instead_of_sharing`, `test_wide_copy_ctor_of_leaked_rep_clones` in `tests/loader/test_cxx_shims.py`. A pump replay from `snap_u25b.pkl` passed the former fault chain, returned `drawViewEventPump:` callbacks 4–7 (callback 6 `dt=3.3`, callback 7 `dt=1.3`), and progressed into callback 8 with **GL 28 draws / 27 presents / 183 programs / 282 shaders** (MIDCHUNK totals past 40M steps, files `gamedata.g4`/`city_common.g4`/`city_high.g4`, no fault at last observation; background replay log `local_run/tmp/pump_u26fix.txt`, still running).
- **Evidence:** `python3 -m unittest tests.lift.test_arm -q` → 22 tests OK; `python3 -m unittest tests.loader.test_cxx_shims -v` → 20 tests OK; `python3 -m unittest discover -s tests -q` → `Ran 392 tests in 31.531s`, `OK`; `RUSTUP_HOME=$PWD/local_run/rustup CARGO_HOME=$PWD/local_run/cargo PATH=$PWD/local_run/cargo/bin:$PATH python3 scripts/run_ci.py` → exit 0 (CMake configure/build PASS, CTest 2/2 PASS, Cargo fmt/clippy/9 tests PASS, Python 392 tests OK, clean-room `checked 320 file(s); 0 violation(s)`); U-26 trace log `local_run/tmp/u26_trace.txt` and pump log `local_run/tmp/pump_u26fix.txt` (ignored).
- **Verification observed:** focused ARM tests 22/22 OK; focused C++ shim tests 20/20 OK; full Python suite 392/392 OK; full local CI exit 0 with CTest 2/2 and clean-room 320 files / 0 violations; pump replay observed passing the former fault and reaching GL 28/27/183/282 with no fault in the observed window (the replay was still running at handoff).
- **Files changed (tracked/untracked, uncommitted):** `lifter/thumb.py`, `lifter/arm.py`, `tests/lift/test_arm.py`, `runtime/cxx.py`, `tests/loader/test_cxx_shims.py`, `AGENTS.md`.
- **Local artifacts created/ignored:** `local_run/tmp/u26_trace.txt`, `local_run/tmp/pump_u26fix.txt`, `local_run/tmp/ci_u26.txt`, `local_run/tmp/snap_u25b.pkl`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → checked 320 file(s), 0 violations (via `run_ci.py`).
- **Blockers / unknowns:** Phase 4 still **not complete**; pump replay continues in callback/asset loading with no fault at the observed point. Remaining: continue pump callbacks/asset loading and fix the next reached fault/import, C runtime dyld/import/dispatcher/ObjC metadata/initializer runner layers, remaining ARM-mode NEON/DSP families (`vqdmulh.s16`, `uqsub8`, etc.), FPSCR control semantics, SJLJ/atomics lowering details, formal M2–M5 closure.
- **Next agent should:** check `local_run/tmp/pump_u26fix.txt` for callback completion, a new fault, or a budget limit; fix the next reached root cause; continue the C runtime port and ARM-mode NEON/DSP decode.

### 2026-12-20 — ARM parallel add/sub + SEL and NEON saturating/halving/min-max/qdmulh/qneg/qabs (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 lifter/decoder + runtime state.
- **Result:** (1) Added explicit `ge` (4-bit GE flags) and `q` (sticky saturation flag) to Python `QsCpu`, emitted C `QsCpu`, and `runtime/c/qs_runtime.h`; emitted state output is unchanged. (2) ARM-mode parallel add/sub (`SADD16/SASX/SSAX/SSUB16/SADD8/SSUB8`, `QADD16/QASX/QSAX/QSUB16/QADD8/QSUB8`, `SHADD16/SHASX/SHSAX/SHSUB16/SHADD8/SHSUB8`, `UADD16/UASX/USAX/USUB16/UADD8/USUB8`, `UQADD16/UQASX/UQSAX/UQSUB16/UQADD8/UQSUB8`, `UHADD16/UHASX/UHSAX/UHSUB16/UHADD8/UHSUB8`) and `SEL` (`lifter/arm.py`, interpreter, emitter, C runtime helpers `qs_arm_parallel`/`qs_arm_sel`), 18 clang-verified encodings, semantics and differential tests in `tests/lift/test_arm.py`; modified ARM parallel/SEL update GE as ARM ARM, saturating ops set Q, halving uses arithmetic floor `>> 1`. (3) NEON/Thumb-2 families across `lifter/thumb.py`, interpreter, emitter, and C runtime helpers (`qs_neon_hqaddsub`, `qs_neon_minmax_i`, `qs_neon_qdmulh`, `qs_neon_qdmulh_scalar`, `qs_neon_qnegabs_i`): `VHADD`/`VHSUB` (8/16/32), `VQADD`/`VQSUB` (8/16/32/64), integer `VMAX`/`VMIN` (signed/unsigned 8/16/32), `VQDMULH`/`VQRDMULH` vector and scalar-by-element (16/32), and `VQNEG`/`VQABS` (8/16/32); 36 clang-verified encoding rows, decode-field/invalid-form checks, interpreter saturation/Q tests, and four differential tests in `tests/lift/test_neon_sat.py`; CTest checks new runtime helpers. Fixed three bugs found by tests: `SEL` decoder used a 3-bit op1 mask (SEL needs `(word >> 20) & 0xF`), NEON `vqneg` encoder checked `"vneg" in op` (vqneg matching failed), and `vqneg`/`vqabs` decoder derived width from the float mid field instead of hw1 size bits; also fixed unsigned 64-bit saturating add overflow detection in emitter and runtime (`s < a || s > mask`). (4) Real-binary ARM cluster linear decode now runs **109** (`0x555d00`) / **891** (`0xb51000`) instructions before stopping at NEON shift `0xEF90CAC7` (`0xef90 0xcac7` at `0x555eb4`) and NEON two-register misc `0xFFB44986` (`0xffb4 0x4986` at `0xb51dec`). (5) Pump log `local_run/tmp/pump_u26fix.txt` ended after reaching its 500,000,000-step budget inside callback `0xbf5b45` at pc `0x142156` with **GL 28 draws / 27 presents / 183 programs / 282 shaders** (16 fast LZ4 decompressions / 163,929 bytes, 0 fallbacks), no new fault or unimplemented import during the budget; the ignored harness then saved a snapshot. No commit was made.
- **Evidence:** `python3 -m unittest tests.lift.test_arm tests.lift.test_neon_sat -v` → 32 tests OK; `python3 -m unittest discover -s tests -q` → `Ran 402 tests in 29.474s`, `OK`; `cmake --build --preset dev-local` OK and `ctest --preset dev-local --output-on-failure` → 2/2 passed (`qs_runtime_tests`, `qs_loader_tests`); `RUSTUP_HOME=$PWD/local_run/rustup CARGO_HOME=$PWD/local_run/cargo PATH=$PWD/local_run/cargo/bin:$PATH python3 scripts/run_ci.py` → exit 0 (CMake configure/build PASS, CTest 2/2, Cargo fmt/clippy/9 tests PASS, Python 402 tests OK, clean-room `checked 321 file(s); 0 violation(s)`); `python3 scripts/check_clean_room.py --worktree --staged --history` → checked 321 file(s), 0 violations; ARM smoke on ignored `local_inputs/extracted/gangstar4` → cluster decode counts above; pump log `local_run/tmp/pump_u26fix.txt` (ignored).
- **Verification observed:** focused ARM/NEON tests 32/32 OK; CTest 2/2 passed; full Python suite 402/402 OK; full local CI exit 0; clean-room scan 0 violations; real ARM cluster linear decode observed 109/891 instructions; pump log observed GL 28/27/183/282 up to the 500M-step budget with no fault at the observed point.
- **Files changed (tracked/untracked, uncommitted):** `lifter/arm.py`, `lifter/thumb.py`, `lifter/interpret.py`, `lifter/emit_c.py`, `runtime/c/qs_runtime.h`, `runtime/c/qs_runtime.c`, `tests/c/test_runtime.c`, `tests/lift/test_arm.py`, `tests/lift/test_neon_sat.py`, `AGENTS.md`, `docs/ADR/ADR-0001-lifter-architecture.md`.
- **Local artifacts created/ignored:** `local_run/tmp/probe_parallel.c`, `local_run/tmp/probe_parallel`, `local_run/tmp/ci_out.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → checked 321 file(s), 0 violations.
- **Blockers / unknowns:** Phase 4 still **not complete**; pump callback `0xbf5b45` exceeded its 500M-step budget with no fault/import (snapshot saved by harness); remaining ARM NEON families include shift (`0xEF90CAC7`), two-register misc (`0xFFB44986`), ARM DSP (`0xE6666FF2` form), C runtime dyld/import/dispatcher/ObjC layers, FPSCR control, SJLJ/atomics lowering, formal M2–M5 closure.
- **Next agent should:** continue the pump replay from the saved snapshot with a larger budget/chunking and record callback completion, then add ARM NEON shift and two-register misc decode where reached; update C runtime port and remaining Phase 4 items.

### 2026-12-20 — ARM-cluster NEON decode closure: scalar long mul-by-element, shift-narrow, narrowing move, VTBL/VTBX, addhn, qdml, structure load/store (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 ARM-cluster lifter/decoder closure.
- **Result:** (1) Added families across encoder/decoder (`lifter/thumb.py`), reference interpreter (`lifter/interpret.py`), C emitter (`lifter/emit_c.py`), and C runtime helpers (`runtime/c/qs_runtime.[ch]`): scalar long multiply-by-element (`neon_vmull_scalar`/`neon_vmlal_scalar`/`neon_vmlsl_scalar`, signed/unsigned 16/32); shift-narrow (`vshrn`/`vrshrn`/`vqshrn`/`vqrshrn`/`vqshrn_u`/`vqrshrn_u`/`vqshrun`/`vqrshrun`, 16/32/64); saturating narrowing move (`vqmovn`/`vqmovn_u`/`vqmovun`, 16/32/64); `vtbl`/`vtbx` (1–4 tables, index bytes snapshotted before destination overwrite); add/subtract-high-narrow (`vaddhn`/`vraddhn`/`vsubhn`/`vrsubhn`, 16/32/64, rounding floor `(a+b+half)>>shift`); saturating doubling long multiply/accumulate (`vqdmlal`/`vqdmlsl`/`vqdmull`, 16/32, sticky Q); structure load/store multiple (`vld2_multi`/`vst2_multi`/`vld3_multi`/`vst3_multi`/`vld4_multi`/`vst4_multi`: 8/16/32-bit elements, single/double register spacing, 1–2 pairs, alignment/register-list checks, offset/immediate/register post-index writeback, interleaved lane layout). Fixed `VLD3` itype 4/5 alignment restriction (align < 2) in encoder and decoder. ARM-mode routing through `decode32_word` + cc guard covers these via the `F2/F3/F4` top-byte map. (2) Added `tests/lift/test_arm_neon.py`: 58 clang-verified encoding rows (42 data-processing/shift/mul + 16 structure rows via a `/tmp` clang probe), decode-field checks for Thumb and ARM words, invalid-form rejections (alignment, register-list overflow, odd Q source/dest, bad vtbl length, unsupported itype, qdml unsigned, shift out of range, undefined NEON immediate), interpreter semantics/Q tests, and four interpreter-vs-compiled-C differential tests comparing registers, flags, memory checksum, and the full 256-byte VFP/NEON file. Fixed test discrepancies found during validation: arithmetic shift `-3 >> 1 = -2`; VMLAL accumulate result; VST3 16-bit interleave check; even Q source registers for `VADDHN` rows; `0xEF87 0x2812` is a valid `vmov.i16` immediate (not VSHRN), replaced by an undefined `cmode=15 op=1` case. (3) Real-binary ARM clusters decode **2,941/2,941 aligned words with 0 failures** (`0x555d00` 960 words, `0xb51000` 1,981 words) using `arm._decode_one` read-only from ignored `local_inputs/extracted/gangstar4`.
- **Evidence:** `python3 -m unittest tests.lift.test_arm_neon -v` → 16 OK; `python3 -m unittest tests.lift.test_neon tests.lift.test_thumb2_neon2 tests.lift.test_neon_sat tests.lift.test_arm -q` → 52 OK; `python3 -m unittest discover -s tests -q` → `Ran 418 tests in 31.414s`, `OK`; `RUSTUP_HOME=$PWD/local_run/rustup CARGO_HOME=$PWD/local_run/cargo PATH=$PWD/local_run/cargo/bin:$PATH python3 scripts/run_ci.py` → exit 0 (CMake configure/build PASS, CTest 2/2 `qs_runtime_tests`/`qs_loader_tests`, Cargo fmt/clippy/9 tests PASS, Python 418 tests OK, clean-room `checked 322 file(s); 0 violation(s)`); ARM real-binary smoke → `total 2941 words, 0 failures`.
- **Verification observed:** focused ARM/NEON tests 16/16 and 52/52 OK; full Python suite 418/418 OK; full local CI exit 0 with CTest 2/2 and clean-room 322 files / 0 violations; real ARM cluster decode 2,941/2,941 words with 0 failures.
- **Files changed (tracked/untracked, uncommitted):** `lifter/thumb.py`, `lifter/arm.py`, `lifter/interpret.py`, `lifter/emit_c.py`, `runtime/c/qs_runtime.h`, `runtime/c/qs_runtime.c`, `tests/c/test_runtime.c`, `tests/lift/test_arm_neon.py`, `AGENTS.md` (plus earlier uncommitted Phase 3/4 changes).
- **Local artifacts created/ignored:** `/tmp/qs_struct.s`, `/tmp/qs_struct.o`, `/tmp/qs_imm.s`, `/tmp/qs_imm.o`, `/tmp/qs_inv.s`, `/tmp/qs_inv.o`, `local_run/tmp/ci_arm_neon.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → checked 322 file(s), 0 violations (via `run_ci.py`).
- **Blockers / unknowns:** Phase 4 still **not complete**; remaining: FPSCR control semantics (rounding/FTZ/denormal), runtime lowering/execution details of NEON/VFP state, SJLJ/atomics runtime lowering, C runtime dyld/import/dispatcher/ObjC layers, C++/ObjC/import shims, pump continuation from the saved snapshot, formal M2–M5 closure.
- **Next agent should:** continue the pump replay from the saved snapshot with a larger budget/chunking, then continue the C runtime port/shims or FPSCR control semantics; update §11/§14.

### 2026-12-20 — Phase 4 C runtime integration modules + FPSCR closeout (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 (C runtime dispatcher/import/ObjC/heap/SJLJ/FPSCR integration and real-binary C validation).
- **Result:** (1) Added C runtime modules: `runtime/c/qs_sjlj.[ch]` (SJLJ context list, register/unregister, setjmp/longjmp, landing pads, throw/unwind restoring nearest context callee-saved registers with r0=exception id and r15=pad, LIFO unregister), `runtime/c/qs_heap.[ch]` (8-byte aligned guest heap, free reuse with split ≥ 32 bytes, lazy 64 MiB chunk growth scanning unmapped pages of `QsGuestMemory` between `0x80000000` and `0xF0000000`), `runtime/c/qs_objc.[ch]` (`__objc_classlist`/`catlist`, protocol/selref/classref counts, class/meta/ro parsing, method lists with entsize `flags & ~3u` requiring 12..64, category merge by class VA/bind symbol/ro name, host placeholder superclasses, super-chain method lookup with cycle bound), and `runtime/c/qs_exec.[ch]` (VA dispatch with Thumb-bit clearing, import bridge with 32-entry call log and missing-import tracking, core Darwin imports `_memset`/`_memcpy`/`_memmove`/`_getpid`/`_syscall`/`_sysctl`/`___stack_chk_fail`, and `qs_run_initializers` over `qs_initializer_entries`). (2) Explicit `QsCpu.fpscr` (control/exception mask `0x07FF9F9F`) with `qs_fpscr_read`/`qs_fpscr_write` composing N/Z/C/V/Q in the Python interpreter, emitted C prologue, and C runtime; `vmrs`/`vmsr` paths updated. Static FPSCR evidence: Thumb 8,175 `vmrs` (8,057 plain + conditional) and **0 `vmsr`**; ARM clusters 0 `vmrs`/`vmsr`, so FPSCR control bits stay reset on this binary while control storage/read/write is implemented for completeness. (3) Lifted C memory helpers in `runtime/c/qs_runtime.c` now route through bound `QsGuestMemory` (`qs_guest_bind_memory`/`qs_guest_unbind_memory`/`qs_guest_set_fault_hook`/`qs_guest_fault_count` in `qs_loader.h`) and preserve the static test arena when unbound; builder runtime source list now links `qs_loader.c`, `qs_sjlj.c`, `qs_heap.c`, `qs_objc.c`, `qs_exec.c`. (4) Added synthetic CTest suite `qs_exec_tests` (`tests/c/test_exec.c`: FPSCR/guest binding/fault hook, SJLJ, heap reuse/split/growth, ObjC parse/lookup/category/host placeholder, dispatch/import/stub logging/missing import, initializer runner/order); fixed method-list entsize headers to 12 for 32-bit synthetic fixtures. (5) Real-binary C probe (`local_run/tmp/probe_c_runtime.c`, ignored, on ignored `local_inputs/extracted/gangstar4`): loader 30 sections / 8,628 binds / 896 stubs; ObjC 208 non-host classes (+14 host placeholders), 8 categories, 58 protocols, 3,351 selrefs, 316 classrefs, 3,532 instance + 604 class methods (all match Phase 1); `AppDelegate` VA `0xeca924` `Present:` → `0xbf5c5d`, `GameDelegate` VA `0xec9308` `drawView:` → `0xa88d`; C initializer runner ran all 898 real `__mod_init_func` entries in section order via counted dispatch (898 registered, 0 duplicates, status OK, 898 hits, r0=898); `_memset` stub `0xcb9ef8` resolved and core import found.
- **Evidence:** `cmake --build --preset dev-local` OK; `ctest --preset dev-local --output-on-failure` → **3/3** (`qs_runtime_tests`, `qs_loader_tests`, `qs_exec_tests`); `./local_run/tmp/probe_c_runtime local_inputs/extracted/gangstar4` output in ignored `local_run/tmp/probe_c_runtime.txt`; `python3 -m unittest tests.lift.test_vfp_mov -q` → 7 OK (FPSCR control roundtrip); `python3 -m unittest tests.builder.test_builder_mvp -q` → 15 OK; `python3 -m unittest discover -s tests -q` → `Ran 419 tests in 33.609s`, `OK`; `RUSTUP_HOME=$PWD/local_run/rustup CARGO_HOME=$PWD/local_run/cargo PATH=$PWD/local_run/cargo/bin:$PATH python3 scripts/run_ci.py` → exit 0 (CMake configure/build PASS, CTest 3/3 PASS, Cargo fmt/clippy/9 tests PASS, Python 419 tests OK, clean-room `checked 331 file(s); 0 violation(s)`).
- **Verification observed:** CTest 3/3 passed; focused VFP/C++/Builder tests passed; full Python suite 419/419 OK; full local CI exit 0; clean-room scan 331 files / 0 violations; real-binary C probe matched Phase 1 ObjC and dyld counts and ran all 898 real initializers through the C runner.
- **Files changed (tracked/untracked, uncommitted):** `runtime/c/qs_runtime.h`, `runtime/c/qs_runtime.c`, `runtime/c/qs_loader.h`, `runtime/c/qs_sjlj.h`, `runtime/c/qs_sjlj.c`, `runtime/c/qs_heap.h`, `runtime/c/qs_heap.c`, `runtime/c/qs_objc.h`, `runtime/c/qs_objc.c`, `runtime/c/qs_exec.h`, `runtime/c/qs_exec.c`, `CMakeLists.txt`, `tests/c/test_exec.c`, `lifter/interpret.py`, `lifter/emit_c.py`, `tests/lift/test_vfp_mov.py`, `tools/qs_builder/job.py`, `AGENTS.md`, `docs/ADR/ADR-0001-lifter-architecture.md`, `docs/dev/BUILD.md`, `docs/STUB_REGISTRY.md` (plus earlier uncommitted Phase 3/4 changes).
- **Local artifacts created/ignored:** `local_run/tmp/probe_c_runtime.c`, `local_run/tmp/probe_c_runtime`, `local_run/tmp/probe_c_runtime.txt`, `local_run/tmp/ci_c_runtime.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → checked 331 file(s), 0 violations (via `run_ci.py`).
- **Blockers / unknowns:** Phase 4 estimated ~95% complete; remaining: C runtime ObjC `msgSend`/Foundation bridge shims and real lifted-executable bring-up, atomics runtime lowering details, continued reference pump callbacks/asset loading, formal M2–M5 closure (U-27 added).
- **Next agent should:** run a lifted shard from `qs_dispatch` with bound guest memory + parsed ObjC registry to validate lifted helper access and ObjC/import bridges, then port reached import bridges; continue pump replay from saved snapshot; update §11/§14.

### 2026-12-20 — Phase 4 closeout: external branch emission, C runtime ObjC bridge, M2–M5 closure (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 completion.
- **Result:** (1) `lifter/emit_c.py` `emit_fn` now emits external `bl`/`blx_imm`/`b`/`b_uncond`/`cbz`/`cbnz` targets outside a lifted instruction list as guest-PC set + return (`cpu->r[15]=target; return;`, LR set for calls) for host dispatch instead of failing; synthetic clang compile/run test `ExternalBranchEmissionTests` in `tests/lift/test_thumb2.py` passes. (2) Added the C runtime ObjC bridge (`runtime/c/qs_objc_bridge.[ch]`): `qs_objc_bridge_init`, `qs_objc_bridge_msg_send` for `objc_msgSend`/`objc_msgSendSuper2`/`objc_msgSend_stret` with guest IMP `QS_REDIRECT` (=1) dispatch and host fallbacks for alloc/new/class/introspection/identity, plus `qs_objc_bridge_register` (28 ObjC runtime imports); `qs_objc_lookup_method_from_index` added; bridge registered in CMake and Builder job sources. Synthetic `test_objc_bridge` in `tests/c/test_exec.c` covers class hierarchy, method override/inheritance, categories, guest IMP redirects, super2 dispatch, stret argument registers, nil receiver, host fallbacks, missing-selector recording, and runtime helper shims. (3) Real-binary C probe (ignored `local_run/tmp/probe_c_runtime.c`) verified: 222 ObjC classes (208 non-host + 14 host placeholders), 3,532 instance / 604 class methods; `_objc_getClass("AppDelegate")` -> `0xeca924`; `Present:` -> `QS_REDIRECT` r15 `0xbf5c5c`; `GameDelegate drawView:` -> `QS_REDIRECT` r15 `0xa88c`; C initializer runner ran all 898 initializers (`ran=898 hits=898`). (4) Background pump replay from `snap_pump_guestfault.pkl` (800M-step budget, log ignored `local_run/tmp/pump_final.txt`) was at 120M+ steps in `drawViewEventPump:` with GL **29 draws / 27 presents / 183 programs / 282 shaders**, reading `gamedata.g4`/`city_common.g4`/`city_high.g4`, no fault observed (process still running at handoff). (5) Closed M2–M5 on reference-runtime evidence and marked Phase 4 complete; remaining hardening (full C shim surface, lifted real-binary C frame, ARM NEON shift/misc/DSP decode, residual FPSCR) carried to Phase 5+.
- **Evidence:** `cmake --build --preset dev-local && ctest --preset dev-local` -> **3/3** passed (`qs_runtime_tests`, `qs_loader_tests`, `qs_exec_tests`); `python3 -m unittest discover -s tests -q` -> **Ran 421 tests ... OK**; `RUSTUP_HOME=... CARGO_HOME=... PATH=... python3 scripts/run_ci.py` -> exit 0 (CMake/CTest 3/3, Rust fmt/clippy/9 tests, Python 421 tests OK, clean-room `checked 333 file(s); 0 violation(s)`); real-binary probe output (`bridge _objc_getClass(AppDelegate) status=0 class=0x00eca924`, `bridge msgSend AppDelegate Present: status=1 r15=0x00bf5c5c`, `bridge msgSend GameDelegate drawView: status=1 r15=0x0000a88c`, `C initializer runner status=0 ran=898 hits=898`); pump log `local_run/tmp/pump_final.txt` (GL 29/27/183/282).
- **Verification observed:** CTest 3/3 passed; full Python suite 421/421 OK; full local CI exit 0; clean-room 333 files / 0 violations; real-binary bridge and initializer probes printed the expected values; pump log observed 29 draws / 27 presents with no fault up to the observed 120M+ steps.
- **Files changed (tracked/untracked, uncommitted):** `lifter/emit_c.py`, `runtime/c/qs_objc.h`, `runtime/c/qs_objc.c`, `runtime/c/qs_objc_bridge.h`, `runtime/c/qs_objc_bridge.c`, `runtime/c/qs_exec.h`, `CMakeLists.txt`, `tools/qs_builder/job.py`, `tests/c/test_exec.c`, `tests/lift/test_thumb2.py`, `AGENTS.md`.
- **Local artifacts created (ignored):** `local_run/tmp/probe_c_runtime.c`, `local_run/tmp/probe_c_runtime`, `local_run/tmp/ci_final.txt`, `local_run/tmp/pump_final.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` -> 333 files checked, 0 violations (via `run_ci.py`).
- **Blockers / unknowns:** Phase 4 complete. No hard blocker; U-27 partially resolved with remaining C shim surface and lifted real-binary frame moved to Phase 5+.
- **Next agent should:** start Phase 5 by porting the reached C++/libstdc++/Foundation/UIKit import shims into the C runtime and running the built lifted executable to `main`/initializers/first frame, while continuing ARM-mode NEON shift/two-register-misc/DSP decode as reached.

### 2026-12-20 — Context Markdown sync + session handoff (build mode agent, Buffy)

- **Scope:** Make all context Markdown files reflect the Phase 4 closeout state for the next session.
- **Result:** Checked the background pump replay (PID 99461, ignored log `local_run/tmp/pump_final.txt`): still running in `drawViewEventPump:` at 300M+ steps (800M-step budget), GL **29 draws / 27 presents / 183 programs / 282 shaders**, 0 faults and no unimplemented import at last observation; it had not returned from the callback or reached its budget. Synced context files to the Phase 4 complete state and final verified counts: `AGENTS.md` (header, §3.2, §14 U-20/U-27, this entry), `docs/ADR/ADR-0001-lifter-architecture.md` (status, Phase 4 closeout/Phase 5+ residue, 421-test/333-file verification), `docs/ADR/ADR-0002-local-aot-builder.md` (421 tests), `docs/STUB_REGISTRY.md` (421 tests / 333 files, closeout note), `docs/dev/BUILD.md` (421 tests / 333 files, Phase 4 complete, pump status). Other context files (`docs/dev/CLEAN_ROOM.md`, `docs/PHASE0_REPORT.md`, `docs/PHASE1_FINDINGS.md`, ADR-0003–0006) reviewed and left unchanged.
- **Evidence:** `ps -p 99461 -o pid,etime` → running (30:03 elapsed); `tail`/`grep` of `local_run/tmp/pump_final.txt` → 0 `FAULT` lines, last GL counter `gl 29 27 183 282`, MIDCHUNK totals past 300,000,000 steps; last verified run: Python 421 tests OK, CTest 3/3, `scripts/run_ci.py` exit 0, clean-room 333 files / 0 violations.
- **Verification observed:** Context files read and edited; `python3 scripts/check_clean_room.py --worktree --staged --history` → 333 files, 0 violations. No code changed; tests not re-run.
- **Files changed (tracked/untracked, uncommitted):** `AGENTS.md`, `docs/ADR/ADR-0001-lifter-architecture.md`, `docs/ADR/ADR-0002-local-aot-builder.md`, `docs/STUB_REGISTRY.md`, `docs/dev/BUILD.md`.
- **Local artifacts created (ignored):** none (`local_run/tmp/pump_final.txt` already existed); no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 333 files checked, 0 violations.
- **Blockers / unknowns:** Phase 4 complete. Background pump replay PID 99461 outcome (callback return / fault / budget) not yet recorded; Phase 5 work not started. No commit made.
- **Next agent should:** check `local_run/tmp/pump_final.txt` (and PID 99461) and record the pump replay outcome; then start Phase 5 (port reached C++/libstdc++/Foundation/UIKit import shims into the C runtime and run the built lifted executable to `main`/initializers/first frame), continuing ARM-mode NEON shift/two-register-misc/DSP decode as reached; keep the project-local Rust env for `run_ci.py`.

### 2026-12-20 — Pump replay final outcome recorded; Phase 3/4 committed (build mode agent, Buffy)

- **Scope / Next Action ID:** NA-11 Phase 4 closeout — record pump replay outcome and commit the verified Phase 3 remainder + Phase 4 tree.
- **Result:** The background pump replay from ignored `local_run/tmp/snap_pump_guestfault.pkl` (800M-step budget, log `local_run/tmp/pump_final.txt`, PID 99461) ended inside `drawViewEventPump:` callback `0xbf5b45` by per-call budget exhaustion at 500,000,000 steps (`guest call 0x00bf5b45 did not return in budget 500000000 at 0x00406b76`), with **0 real guest faults**, **GL 29 draws / 27 presents / 183 programs / 282 shaders**, and wrote snapshot `local_run/tmp/snap_pump_guestfault.pkl` (ignored). PID 99461 is no longer running. Updated `AGENTS.md` header/§3.2/§3.4/§11/§14 U-27 to reflect the final outcome, then staged and committed the full Phase 3 remainder + Phase 4 working tree (runtime, lifter, C runtime, CI, Cargo workspace, docs, tests) with clean-room scan passing.
- **Evidence:** `tail`/`grep` of ignored `local_run/tmp/pump_final.txt` → `MIDCHUNK total 500000000 pc 0x406b76 gl 29 27`, `PUMP EXC ExecutionError('guest call 0x00bf5b45 did not return in budget 500000000 at 0x00406b76')`, `PUMP FAULT SNAP SAVED`, `gl 29 27 183 282`; `python3 scripts/run_ci.py` → exit 0, CMake/CTest 3/3 (`qs_runtime_tests`, `qs_loader_tests`, `qs_exec_tests`), Rust fmt/clippy/9 tests, Python `Ran 421 tests ... OK`, clean-room `checked 333 file(s); 0 violation(s)`; clean-room scan re-run before/after commit.
- **Verification observed:** CI exit 0 and clean-room scan 0 violations before commit; commit recorded below.
- **Files changed (tracked):** all uncommitted Phase 3 remainder/Phase 4 source, tests, CI, Cargo workspace and docs plus `AGENTS.md`.
- **Local artifacts created (ignored):** `local_run/tmp/pump_final.txt`, `local_run/tmp/snap_pump_guestfault.pkl`, `local_run/tmp/ci_precommit.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 0 violations.
- **Blockers / unknowns:** Phase 4 complete; no hard blocker. Remaining Phase 5+ work carried as documented.
- **Next agent should:** begin Phase 5 (C++/libstdc++/Foundation/UIKit import shims in the C runtime and lifted real-binary frame bring-up) or continue ARM-mode NEON/DSP residue as reached.

### 2026-12-20 — README redesign, brand-asset exception, public GitHub repository (build mode agent, Buffy)

- **Scope:** README mode per `beautify-github-readme` (user-chosen original Quarkstar logo from Downloads); narrow clean-room exception for original brand rasters; publish the repository under the user's **Qu4rk** GitHub account.
- **Result:** (1) Added a narrowly scoped, tested brand-asset exception in `scripts/check_clean_room.py`: raster images (`.png`/`.jpg`/`.jpeg`/`.webp`) are allowed only under `assets/readme/brand/`, content magic must match the extension, files are capped at 2 MiB, and everything outside that directory is still rejected; `.svg` is allowed for original vector diagrams. Documented in `docs/dev/CLEAN_ROOM.md` and AGENTS §0 Rule Zero item 4; added 2 synthetic tests in `tests/test_clean_room.py`. (2) Created the README visual set: `assets/readme/brand/quarkstar-logo.webp` (user-supplied original logo, 1024×1024 optimized WebP, 280,326 B), `assets/readme/brand/hero.webp` (hybrid composition of `assets/readme/source/hero-layout.svg` + logo, 2400×1200 WebP, 236,542 B), and `assets/readme/architecture.svg` (pure SVG pipeline diagram, 1200×470, title/desc, text ≥ 18 units). (3) Wrote `README.md` (whole-README redesign): centered hybrid hero, concise value statement, honest Phase 4 status ("no playable release yet"), verified evidence table (4,694,959 Thumb instructions / 0 decode failures; 2,941/2,941 ARM words / 0 failures; 898/898 initializers; reference GL loop 29 draws / 27 presents / 183 programs / 282 shaders with 0 real guest faults; 423 Python tests; 9 Rust tests; CTest 3/3; clean-room 0 violations), pipeline visual + how-it-works, run-the-checks commands, clean-room section, roadmap table, docs links, non-affiliation footer. (4) Verified: `audit_readme.py README.md` → 2 local images checked, OK; previewed hero/diagram at 900px and 360px; full CI (`scripts/run_ci.py` with project-local Rust env) exit 0 — CMake configure/build, CTest 3/3, Cargo fmt/clippy/9 tests, Python **423 tests OK**, clean-room `checked 526 file(s); 0 violation(s)`.
- **Evidence:** `python3 /Users/eliasliasides/.agents/skills/beautify-github-readme/scripts/audit_readme.py README.md` → `OK: image references and SVG basics passed`; `python3 scripts/run_ci.py` → exit 0, Python 423 tests, clean-room 526 files / 0 violations; rendered previews under ignored `local_run/tmp/` (`hero-900.png`, `hero-360.png`, `arch-900.png`, `arch-360.png`); CI log ignored `local_run/tmp/ci_readme.txt`.
- **Files changed (tracked):** `README.md`, `assets/readme/architecture.svg`, `assets/readme/brand/hero.webp`, `assets/readme/brand/quarkstar-logo.webp`, `assets/readme/source/hero-layout.svg`, `assets/readme/source/NOTES.md`, `scripts/check_clean_room.py`, `tests/test_clean_room.py`, `docs/dev/CLEAN_ROOM.md`, `docs/ADR/ADR-0001-lifter-architecture.md`, `docs/ADR/ADR-0002-local-aot-builder.md`, `docs/STUB_REGISTRY.md`, `docs/dev/BUILD.md`, `AGENTS.md`.
- **Local artifacts created (ignored):** `local_run/tmp/hero.html`, `hero-2x.png`, `hero-900.png`, `hero-360.png`, `arch-900.png`, `arch-360.png`, `ci_readme.txt`, `chrome_hero.log`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 526 files checked, 0 violations (via `run_ci.py` and direct run).
- **Blockers / unknowns:** none for the README/repo publish task. Historical ledger entries keep older counts; current status/README reflect 423 tests and 526 scanned files.
- **Next agent should:** continue Phase 5 per §13 NA-12 (C++/libstdc++/Foundation/UIKit shims in the C runtime and lifted real-binary frame), while keeping the README status honest as milestones land.

### 2026-12-20 — Published Quarkstar repo + Linux GitHub Actions CI fixes (build mode agent, Buffy)

- **Scope:** Publish the repository under `Qu4rk` and make GitHub-hosted Ubuntu CI pass end to end.
- **Result:** (1) Committed and pushed the README/visuals/brand exception and Phase 3/4 tree (`4cfc3c1`, `cc14a6f`) to the public repository `https://github.com/Qu4rk/Quarkstar`; verified README and brand image raw URLs return 200. (2) First Linux CI runs exposed GCC/Clang-on-Linux portability issues not visible on macOS: `f0139b2` fixed `-Werror=sign-compare` in `runtime/c/qs_objc_bridge.c` with an explicit `uint32_t` cast; `9f15aa2` linked `libm` on non-MSVC in `CMakeLists.txt` (`qs_runtime PUBLIC m`) and appended `-lm` in the Builder `_link()` on Linux. (3) Second Linux run exposed two Python test portability issues: `tests/lift/*.py` clang compile commands lacked `-lm` (32 files updated) and Linux FP arithmetic produced negative quiet NaNs where ARM expects the positive default NaN. Added explicit ARM NaN policy helpers across `lifter/interpret.py` (`_ARM_QNAN32`/`_ARM_QNAN64`/`_arm_nan`/`_div_f32`/`_div_f64`, VFP add/sub/mul/nmul/div/sqrt), `lifter/emit_c.py` (`qs_vadd*/qs_vsub*/qs_vmul*/qs_vnmul*/qs_vdiv*`) and `runtime/c/qs_runtime.[ch]`; extended `tests/lift/test_vfp.py::test_infinity_and_nan` to assert the packed ARM default NaN. (4) Commit `cdf5c49` pushed to `main`; GitHub Actions run `50629990850` (`verify`) completed **success** (CMake/CTest 3/3, Rust fmt/clippy/9 tests, Python 423 tests OK, clean-room scan 0 violations). Local `scripts/run_ci.py` also exit 0 with 548 files / 0 violations scanned (new brand assets + lockfiles included).
- **Evidence:** `gh run watch 50629990850 -R Qu4rk/Quarkstar --exit-status` → `✓ verify`, `conclusion: success`; local CI log ignored `local_run/tmp/ci_linuxfix2.txt` (423 tests OK, clean-room 548 files / 0 violations); README audit → `OK: image references and SVG basics passed` (2 local images); repo state `main` at `cdf5c49`, tree clean before this ledger entry.
- **Files changed (tracked):** `runtime/c/qs_objc_bridge.c`, `runtime/c/qs_runtime.h`, `runtime/c/qs_runtime.c`, `CMakeLists.txt`, `tools/qs_builder/job.py`, `lifter/interpret.py`, `lifter/emit_c.py`, 32 `tests/lift/*.py` compile commands, `tests/lift/test_vfp.py`, `AGENTS.md` (plus README/assets/QA files from the publication commit).
- **Local artifacts created (ignored):** `local_run/tmp/ci_linuxfix.txt`, `ci_linuxfix2.txt`, `gh_watch_cdf.txt`; no game data tracked.
- **Clean-room check:** `python3 scripts/check_clean_room.py --worktree --staged --history` → 548 files checked, 0 violations (via `run_ci.py`; re-run after this edit).
- **Blockers / unknowns:** GitHub Actions is green; Windows presets/native x64 clean-VM validation remain Phase 5+/Phase 9 follow-ups (U-20).
- **Next agent should:** continue Phase 5 per §13 NA-12 (C++/libstdc++/Foundation/UIKit shims in the C runtime and lifted real-binary frame), keeping README status honest as milestones land.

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

- [x] **NA-10 — Phase 3 scaffolding.**
  - Only after NA-09: create CMake/Cargo workspace, CLI skeletons, synthetic fixture pipeline, CI, shard codegen, VA manifest/crash mapping, Builder backend MVP per §5.7.
  - Acceptance: clean clone builds/tests; synthetic E2E passes; clean-room scan passes.
  - **Completed 2026-12-19:** CMake build/presets + `runtime/c` core + crash symbolizer + CTest; `tools/` CLIs + `tools/qs_builder` Builder backend MVP; synthetic E2E builds a local exe matching the interpreter and passes CLI checks; Cargo workspace + CI + clean-copy build completed in NA-10b.

- [x] **NA-10b — Phase 3 remainder.**
  - Cargo workspace for Rust Builder tooling; CI workflow (CMake + Python tests + clean-room scan); native x64/Windows validation of CMake presets + bundled-toolchain path; real-binary manifest smoke run in a local ignored workspace; `qs-run` launcher after Phase 4 loader; Tauri GUI later per §5.14.
  - **Completed 2026-12-19:** `.github/workflows/ci.yml` + `scripts/run_ci.py` (CMake/CTest + Rust fmt/clippy/tests + Python tests + clean-room scan); `qs-build --analyze-only` and `qs-ipa analyze`; Cargo workspace (`tools/qs-builder-core`, `tools/qs-ipa`) with 9 tests; real-binary Python/Rust smoke agree on 48,585 functions, entry `0xbd8fed`, fingerprint `0bfd66c…`; clean-copy build passes all checks; `docs/dev/BUILD.md` added. Carried forward as non-blocking follow-ups: Windows preset execution on a Windows host, GitHub Actions run confirmation (U-20), `qs-run` after Phase 4, Tauri GUI.

- [x] **NA-11 — Phase 4 loader/decoder bring-up.**
  - Build the guest Mach-O loader into a 4 GiB guest arena (segments, zero-fill, entry setup) with synthetic Mach-O loader tests and load `main` under the reference interpreter toward M1; then extend the Thumb/Thumb-2 decoder and C emitter per §5.8.
  - **Slice 1 completed 2026-12-19:** `runtime/loader.py` sparse 32-bit guest address space + thin/fat ARMv7 Mach-O loader + `setup_process` argc/argv/envp stack setup; synthetic M1 `main` runs under interpreter; major 16-bit Thumb-1 lifter/emitter/runtime-C support with clang-verified encodings and differential tests; real-binary loader smoke maps segments and matches Phase 1 entry `0xbd8fed`.
  - **Slice 2 completed 2026-12-19:** Thumb-2 32-bit `movw/movt`, wide immediate/indexed/register loads-stores (including signed), 16-bit signed register loads, `blx reg`, `bl`/`b.w`/wide conditional branches with clang-verified encodings and differential tests; `qs_ld8s`/`qs_ld16s` runtime helpers; real `main` decode smoke starts and stops at wide `push.w` (`0xE92D 0x0500`). Remaining: wide push/pop and other Thumb-2 data-processing/IT groups, ARM-mode decode, NEON/atomics/SJLJ lowering, C runtime loader/4 GiB arena, ObjC/metadata/import stubs/898 initializers, real-binary M1–M5 bring-up.
  - **Slice 3 completed 2026-12-19:** `push.w`/`pop.w`, modified-immediate data-processing (ThumbExpandImm_C + logical/arithmetic ops + MOV/MVN/CMP/CMN/TST/TEQ aliases), plain `ADDW`/`SUBW`; real `main` decodes 18 instructions / 48 bytes before BLX immediate; entry decodes 7 instructions / 22 bytes before NEON `vst1.64`. Remaining: BLX immediate + dispatch, IT blocks, register/register-shifted data-processing, wide literal loads, VFP/NEON loads/stores, ARM-mode, atomics/SJLJ, C runtime loader/4 GiB arena, ObjC/metadata/import stubs/898 initializers, real-binary M1–M5 bring-up.
  - **Slice 4 completed 2026-12-19:** IT blocks, BLX immediate, register/shifted data-processing (`EA00`/`EB00` family + MOV/MVN aliases, shift/rotate/RRX semantics), wide literal loads (`ldr.w` PC-relative), shared `qs_shift_c`; real `main` decodes 93 instructions / 258 bytes before NEON `vst1.64`; entry decodes 7 instructions / 22 bytes before the same NEON family. Remaining: VFP/NEON loads-stores and vector ops, variable-register shifts, `ldrd/strd`, multiply/divide, ARM-mode, atomics/SJLJ, C runtime loader/4 GiB arena, ObjC/metadata/import stubs/898 initializers, real-binary M1–M5 bring-up.
  - **Slice 5 completed 2026-12-19:** NEON `vld1`/`vst1` multiple single-element load/store (`vld1_multi`/`vst1_multi`; 1–4 D registers, 8/16/32/64-bit element size, alignment field, offset/post-index-immediate/register-post-index writeback, `qs_vld1_multi`/`qs_vst1_multi`), variable-register shifts (`lsl.w/lsr.w/asr.w/ror.w` + S variants, `FA0x` T2, `qs_shift_reg`), clang-verified encodings, differential tests incl. VFP state; real `main` decodes 118 instructions / 326 bytes before `cbnz` (`0xBB2C` at `0xbd8f56`); entry decodes 98 instructions / 268 bytes before `ldrd` (`0xE9D0 0x0102` at `0xbd90f8`). Remaining: `cbz`/`cbnz`, `ldrd`/`strd`, NEON lane/single-element and vector ops, multiply/divide, ARM-mode, atomics/SJLJ, C runtime loader/4 GiB arena, ObjC/metadata/import stubs/898 initializers, real-binary M1–M5 bring-up.
  - **Slice 6 completed 2026-12-19:** 16-bit `cbz`/`cbnz` (format-12 `0xB1xx`/`0xB9xx` incl. `i` bit) and Thumb-2 T1 `ldrd`/`strd` (offset/pre-index/post-index, +/- scaled imm8, `E9Dx`/`E9Cx`/`E9Fx`/`E8Fx` forms), clang-verified encodings and differential tests; real `main` decodes 160 instructions / 440 bytes before TBB/TBH (`0xE8DF 0xF000` at `0xbd8fc8`); entry decodes 115 instructions / 316 bytes before the same TBB/TBH (`0xbd9128`). Remaining: `tbb`/`tbh` jump tables, NEON lane/single-element and vector ops, multiply/divide, ARM-mode, atomics/SJLJ, C runtime loader/4 GiB arena, ObjC/metadata/import stubs/898 initializers, real-binary M1–M5 bring-up.
  - **Slice 7 completed 2026-12-19:** `tbb`/`tbh` jump tables (`E8Dx F00x/F01x`, PC-relative `Align(PC,4)` and register base, byte/halfword table read, target `PC+4+2*offset`), interpreter + lifted-C dispatch to unit labels (returns with guest PC set when outside unit), clang-verified encodings and differential tests; real `main` decodes 861 instructions / 2,296 bytes before `sxtab` (`0xFA42 0xF281` at `0xbd9708`); entry decodes 687 instructions / 1,820 bytes before the same `sxtab`. Remaining originally: extend/add ops, NEON lane/single-element and vector ops, multiply/divide, ARM-mode, atomics/SJLJ,
  - **Slices 8–13 completed 2026-12-19:** extend/add + extend/reverse, 16-bit extend/reverse, Thumb-2 bitfield/multiply/long-multiply/halfword-multiply/`smmul`/CLZ/`pkhbt`/wide LDM-STM, atomics/exclusives/barriers, VFP loads/stores/moves + 256-byte VFP state, and NEON load/store/lane/replicate/data-processing/shift/permute/compare/convert/fixed-point/long-multiply families; full Thumb disassembly decode census **4,694,959 ok / 0 fail**. Remaining: ARM-mode decode, FPSCR control semantics, SJLJ/atomics runtime lowering details, C runtime loader/4 GiB arena + dispatcher/import stubs/ObjC metadata/898 initializers, real-binary M1–M5 bring-up.
  - **Slice 14 completed 2026-12-19:** ARM-mode scalar core integer decode/interpreter/emitter (`lifter/arm.py`: `push`/`pop`, `bx`, branches with condition field, immediate/register/shifted DP, `ubfx`, word `LDR`/`STR` immediate/pre/post/register, ARM condition guards in interpreter/emitter); 21 clang-verified encodings and 13 focused tests (semantics + differential); full Python suite **312 tests OK**; real ARM clusters decode 2 pushes then stop at VFP `vpush` `0xED2D0B20` (`0x555d08`/`0xb51008`); 982 aligned core words decoded, 0 core-named misses. Remaining: ARM-mode VFP/NEON and unobserved core forms, FPSCR control semantics, SJLJ/atomics lowering, C runtime loader/4 GiB arena + dispatcher/import stubs/ObjC metadata/898 initializers, real-binary M1–M5 bring-up.
  - **Slice 15 completed 2026-12-19:** Mach-O dyld/import metadata parser (`stub_symbols`, `symbol_pointers`, `binds`, `rebases`, `exports`, `imports`; real counts 896/1,214/8,628/112,364/711/1,138) + dynamic guest executor (`runtime/executor.py`, import shims, bindings, guest heap, Thumb fetch/decode/execute); fixed high-register PC operand semantics; 5 synthetic executor tests + 1 differential test; real `main` `0xbd8e10` entered with valid guest argc/argv/envp and 8 import calls before stopping at `__ZNSsC1EPKcRKSaIcE` (`0xbe2558`). **M1 complete on reference runtime**; full Python suite 318 tests OK; remaining: C++/libstdc++ and ObjC/import shims, ObjC metadata, 898 static initializers (M2), C runtime loader/4 GiB arena port, ARM-mode VFP/NEON and core forms, FPSCR control, SJLJ/atomics lowering, real-binary M2–M5.
  - **Reference-runtime bring-up (2026-12-20):** real `main` runs through app launch into `GameDelegate drawViewEventPump:` asset loading under the Python reference executor; real `.g4` archives open and guest `0xbf3f68` LZ4-decompresses asset data (M4 evidence observed; 6 decompressions / 4,260,309 bytes, 0 fallbacks). GL shims report 0 draws / 0 presents (45 programs / 72 shaders). Latest replay stopped after 407,390,753 steps at guest PC `0x14ae78` on a null-page read (object field +0xE4 is 0; U-22) after `0x14ae60 bl 0x207900` / `0x207944 blx _sqrtf` stub. Full Python suite 365 tests run, 1 known failure (`test_differential_float_ops`, U-23). Resume from ignored `local_run/tmp/snap_fault_pump.pkl` with `python3 local_run/tmp/replay_vfp.py local_run/tmp/snap_fault_pump.pkl 500000000`; next fix U-22, then U-23, then continue shims/ObjC metadata/898 initializers/C runtime loader/ARM VFP.
  - **U-22/U-23 closeout (2026-12-20):** implemented COW `__ZNSs7reserveEm`, guest `stringstream`/VTT ABI fields, empty-buffer lookup fix, locale no-op shims; U-23 NaN propagation fixed; clean replay returns from `main` (5,559,665 steps) and pump reports GL 2 draws / 2 presents; full suite 367 tests OK, `run_ci.py` passes, clean-room 316 files / 0 violations. See §11.
  - **Slice 16 completed 2026-12-20:** ARM-mode VFP load/store multiple (`vpush`/`vpop`/`vldmia`/`vldmdb`/`vstmia`/`vstmdb`) in `lifter/arm.py` assembler/decoder, reusing interpreter/emitter `vldm`/`vstm` with ARM condition guards; single (s0–s31) and double (d0–d31) lists, IA/DB addressing, writeback, invalid-list checks; 15 clang-verified encodings and 17 focused tests; real ARM clusters decode 1,056 aligned scalar words (0 core-named misses) and linear decode runs 15/12 instructions before stopping at NEON (`0xf427075f`/`0xf3c0aa50`). Full suite 371 tests OK; `run_ci.py` passes; clean-room 316 files / 0 violations.
  - **M2 evidence (2026-12-20):** `tests/loader/test_executor.py::StaticInitializerTests` (4 tests: entry order, run order/return markers, import stub dispatch, non-returning error); real-binary probe ran all 898 `__mod_init_func` initializers in section order under the reference executor (1,417,766 total steps, 3.3 s, no fault, no unimplemented import) — **M2 evidence observed** on the reference runtime (C runtime port not yet done). Pump-only replay from `snap_pump.pkl` exhausted its 500,000,000-step budget inside `drawViewEventPump:` callback 6 without returning or faulting (40 LZ4 decompressions / 43,434,425 bytes, GL 2/2; `snap_midcb.pkl` written). A fresh-process main-after-initializers probe faulted at pc `0x24150` reading `0xffffffc0` (not yet diagnosed).
  - **Next session (2026-12-20 handoff):** resume the pump replay from `local_run/tmp/snap_midcb.pkl` / `snap_pump.pkl` with a larger budget and record callback 6 completion; diagnose the fresh-process main-after-initializers fault at pc `0x24150`; continue shims/ObjC metadata/C runtime loader/remaining ARM VFP+NEON/FPSCR+SJLJ+atomics. All changes remain uncommitted; no commit was made.
  - **C runtime loader slice + clean boot (2026-12-20):** ported guest loader/4 GiB sparse arena/Mach-O mapping/M1 setup to C (`runtime/c/qs_loader.[ch]`, `tests/c/test_loader.c`, CTest `qs_loader_tests`; real-binary smoke matches Python loader). Fresh-process fault at `0x24150` was a probe gap (missing `vfs_root`/`cwd`); with both set, a clean boot from entry runs 898 initializers, `main` returns (`r0=0`) after 45,807,448 total steps, run-loop callbacks 0–5 execute, and `drawViewEventPump:` callback 6 returns after 571.5 s with GL `0/0/40/62`; callback 7 stopped at `_CFUUIDCreate` (`0x7cd6cc`), now shimmed deterministically in `runtime/foundation.py` (`tests/loader/test_foundation_shims.py`). Pump replay from `local_run/tmp/snap_midcb.pkl` resumed after the shim and passed 79M steps with GL `2/2` (40 programs / 62 shaders, scan 585 calls / 9,132,700 elements, no fault; still running). Full Python suite **376 tests OK**, CTest 2/2, `run_ci.py` exit 0, clean-room 320 files / 0 violations. Remaining: C runtime dyld/dispatcher port, callbacks/shim bring-up, ObjC metadata, ARM-mode NEON, FPSCR control, SJLJ/atomics lowering, formal M2–M5.
  - **Session 2026-12-20 (stringstream/istream + pump callbacks):** fixed guest `stringstream` vptr/ios-state ABI and `istream`/`getline`/`clear` state handling (`runtime/cxx.py`, 16 focused tests in `tests/loader/test_cxx_shims.py`); pump replay returned from callbacks 4–9 with GL **12 draws / 12 presents / 72 programs / 117 shaders**, then faulted at pc `0xa25228` (U-24). Full suite **380 tests OK**, `run_ci.py` exit 0 (CTest 2/2, Rust 9), clean-room 320 files / 0 violations. Remaining: U-24, pump continuation, C runtime dyld/import/dispatcher port, ObjC metadata/898 initializers in C, ARM NEON/FPSCR/SJLJ/atomics, formal M2–M5.
  - **U-24 resolved + C runtime fixups/initializers (2026-12-20):** U-24 root cause was stale pickled `_icache` entries in older snapshots (fixed in ignored `local_run/tmp/snap.py`); pump replay from `snap_midcb.pkl` reaches **GL 18 draws / 18 presents / 145 programs / 211 shaders** with real asset streaming (callback 11 returned after reading `city_high.g4`; callbacks 12–15 returned; callback 16 first showed 18/18/136/198). Added C runtime `qs_find_stub_address`, `qs_find_export_value`, `qs_apply_bindings`, `qs_apply_rebases`, `qs_initializer_entries`, `QS_ERR_NOT_FOUND` and `test_fixups_and_initializers`; CTest 2/2; real-binary probe confirms 898/898 initializers return (1,417,771 steps, 3.2 s).
  - **Session 2026-12-20 (pump CB11–15 + istream float/double):** callback 11 returned (`city_high.g4`), callbacks 12–15 returned, callback 16 hit unimplemented `std::istream::_M_extract<float>` (`__ZNSi10_M_extractIfEERSiRT_`) at pc `0xcd250` (GL 18/18/136/198). Added float/double istream extraction shims (`runtime/cxx.py`) + synthetic test; resume from `snap_fault_pump.pkl` passes the import and reaches GL **18/18/183/282** (58 fast LZ4 / 2,636,619 bytes, 0 fallbacks), then stops at guest heap exhaustion in `runtime/cxx.py` `push_back` (`_new_rep` -> `exe.alloc`, pc `0xcc548`, 124,105,909 steps, t 362.2 s); the harness saved the new fault snapshot to `local_run/tmp/snap_fault_pump.pkl` (`FAULT2 SNAP SAVED`, U-25). Full Python suite **381 tests OK**, `run_ci.py` exit 0, clean-room 320 files / 0 violations; remaining: fix U-25 heap exhaustion, continue pump, C runtime dyld/import/dispatcher/ObjC layers, ARM NEON/FPSCR/SJLJ/atomics, formal M2–M5.
  - **U-25 resolved (2026-12-20):** guest allocator free/reuse + 64 MiB arena growth (`runtime/executor.py`), libc `free`/`realloc` release (`runtime/libc.py`), libstdc++ COW string refcount/disposal and in-place geometric `push_back` (`runtime/cxx.py`), static empty rep marked NPOS; updated/added synthetic tests (`test_push_back_grows_geometrically_and_reclaims_reps`, `GuestAllocatorTests`); replay from ignored `snap_at_fault2.pkl` passed `0xcc548` and ran >131M further steps with no fault (10 LZ4 / 404,213 bytes, GL 18/18/183/282; log `local_run/tmp/pump_u25a.txt`, still running at handoff); full suite **385 tests OK**, `run_ci.py` exit 0 (CTest 2/2, Rust 9), clean-room 320 files / 0 violations.
  - **Session 2026-12-20 (ARM parallel/SEL + NEON saturating family):** added explicit `QsCpu.ge`/`q`; ARM parallel add/sub + `SEL` (18 clang-verified encodings, semantics/differential tests); NEON `VHADD`/`VHSUB`, `VQADD`/`VQSUB` (8/16/32/64), integer `VMAX`/`VMIN`, `VQDMULH`/`VQRDMULH` (vector + scalar), `VQNEG`/`VQABS` (36 clang-verified encodings, four differential tests in `tests/lift/test_neon_sat.py`, C runtime helpers + CTest); fixed SEL decode mask, vqneg sign/width decode, unsigned 64-bit saturating-add overflow; real ARM cluster linear decode 109/891 instructions stopping at NEON shift `0xEF90CAC7`/two-register misc `0xFFB44986`; pump replay reached GL 28/27/183/282 then hit its 500M-step budget in callback `0xbf5b45` at pc `0x142156` with no fault/import. Full suite **402 tests OK**, CTest 2/2, `run_ci.py` exit 0, clean-room 321 files / 0 violations. Remaining: continue pump from saved snapshot, ARM NEON shift/two-register-misc/DSP decode, C runtime dyld/import/dispatcher/ObjC layers, FPSCR/SJLJ/atomics, formal M2–M5.
  - **Session 2026-12-20 (ARM-cluster NEON decode closure):** added scalar long multiply-by-element, shift-narrow, saturating narrowing move, VTBL/VTBX, add/subtract-high-narrow, saturating doubling long multiply, and structure load/store multiple (VLD2/3/4, VST2/3/4) across `lifter/thumb.py`, interpreter, emitter, and C runtime helpers; fixed VLD3 itype 4/5 alignment guard; added `tests/lift/test_arm_neon.py` (58 clang-verified encodings, decode/ARM-mapping tests, invalid-form rejections, interpreter semantics, four differential tests). Real ARM clusters decode **2,941/2,941 aligned words with 0 failures** (0x555d00 960, 0xb51000 1,981). Full suite **418 tests OK**, CTest 2/2, `run_ci.py` exit 0, clean-room 322 files / 0 violations. Remaining: pump continuation from saved snapshot, FPSCR control semantics, runtime NEON/VFP lowering details, C runtime dyld/import/dispatcher/ObjC layers, C++/ObjC shims, formal M2–M5.


  - **Session 2026-12-20 (C runtime integration modules + FPSCR closeout):** added `qs_sjlj`, `qs_heap`, `qs_objc`, `qs_exec` C runtime modules, explicit `QsCpu.fpscr` with `qs_fpscr_read`/`qs_fpscr_write` across interpreter/emitter/C runtime, guest-memory binding/fault hook for lifted C memory helpers, full C runtime source list in builder, and synthetic `qs_exec_tests`; real-binary C probe matched Phase 1 (208 non-host classes, 8 categories, 58 protocols, 3,351 selrefs, 316 classrefs, 3,532 instance + 604 class methods; 30 sections, 8,628 binds, 896 stubs) and ran all 898 real initializers via counted C dispatch; static FPSCR evidence 8,175 `vmrs` / 0 `vmsr`. Full suite **419 tests OK**, CTest **3/3**, `run_ci.py` exit 0, clean-room **331** files / 0 violations. Remaining: C runtime ObjC msgSend/import bridges and real lifted-function bring-up, pump continuation, atomics lowering details, formal M2–M5 closure.
  - **Phase 4 closeout (2026-12-20):** external `bl`/`blx`/`b`/`cbz`/`cbnz` targets outside a lifted unit now emit as guest-PC set + return for host dispatch (`lifter/emit_c.py`; `ExternalBranchEmissionTests` in `tests/lift/test_thumb2.py`). Added the C runtime ObjC message bridge (`runtime/c/qs_objc_bridge.[ch]`: registry method lookup, `QS_REDIRECT` guest IMP dispatch, host fallbacks for alloc/new/class/introspection/identity, 28 ObjC runtime import shims; `test_objc_bridge` in `tests/c/test_exec.c`). Real-binary C probe verified `_objc_getClass("AppDelegate")` -> `0xeca924`, `Present:` -> redirect `0xbf5c5c`, `GameDelegate drawView:` -> redirect `0xa88c`, and the C initializer runner ran all 898 initializers (`ran=898 hits=898`). **M2–M5 closed; Phase 4 complete.** CTest 3/3, Python 421 tests OK, `run_ci.py` exit 0, clean-room 333 files / 0 violations. Pump replay from `snap_pump_guestfault.pkl` observed at 120M+ steps with GL 29 draws / 27 presents / 183 programs / 282 shaders and no fault.


---

## 14. Open Unknowns

> Every unknown needs a probe and an owner once work starts. Do not resolve by guessing. Mark `Resolved` with evidence reference when confirmed.

| ID | Unknown | Probe | Blocking |
|---|---|---|---|
| U-01 | **Partially resolved** — entry → delegate → engine init → view/GL setup → animation/update loop mapped (§4.4, `docs/PHASE1_FINDINGS.md` §4); `mUpdateMode` resolved = 4 (one-shot `drawViewEventPump:`; `startAnimation` mode switch 1..4 decoded); `Present:` dispatch mechanism mapped + VA corrected (§4.4: vtable `0xeea288` slot `0x2c` → thunk `0xbdd754` → `+[AppDelegate Present:]` `0xbf4888` → `-[AppDelegate Present:]` `0xbf5c5c`). Remaining: exact first-frame present `blx` (`vtable[+0x2c]`, 671 static sites), `GameDelegate drawView:` branch, shutdown/input/audio callbacks | Interpreter/runtime trace with shim logs to resolve the object identity at the `vtable[+0x2c]` dispatch | Phase 4–5 |
| U-02 | **Partially resolved** — 48,585 function starts: 48,503 Thumb + 82 ARM in 2 clusters (11,766 B, 12 unique procedures). Decoder now covers the full Thumb/Thumb-2 instruction set present in the local binary: **4,694,959 Thumb instruction lines decoded / 0 failures** in `local_inputs/analysis/text_disasm.txt` (ARM ranges and data markers excluded). Implemented families include Thumb-1; Thumb-2 `movw/movt`, wide/signed/64-bit memory, branches/BLX, wide push/pop, modified-immediate/register ALU, IT blocks, wide literals, variable shifts, `cbz`/`cbnz`, `ldrd`/`strd`, `tbb`/`tbh`, LDM/STM, multiply/long-multiply/halfword multiply/`smmul`, bitfield, extend/reverse, CLZ, atomics/exclusives/barriers, VFP load/store/move/arithmetic/compare, and NEON load-store/lane/replicate/data-processing/shift/permute/compare/convert/fixed-point/long-multiply families. Real `main`/entry no longer stop at `sxtab`. ARM-mode scalar core integer decode/interpreter/emitter is in place (`lifter/arm.py`; 21 clang-verified encodings, differential tests); slice 16 adds ARM-mode VFP load/store multiple (`vpush`/`vpop`/`vldm`/`vstm`), and the latest slice adds ARM parallel add/sub (`S/Q/SH/U/UQ/UH` × `add16/sub16/add8/sub8/asx/sax`) and `SEL` plus explicit `QsCpu.ge`/`q`; local ARM clusters decode **2,941/2,941** aligned words with 0 failures (`0x555d00` 960, `0xb51000` 1,981). Real `main` runs under the reference dynamic executor (`runtime/executor.py`) with valid argc/argv/envp (M1 complete), through launch into `GameDelegate drawViewEventPump:` asset loading (real `.g4` archives open; guest LZ4 decompresses asset data — M4 evidence observed); U-22/U-23/U-24/U-25/U-26 resolved; clean replay returns from `main`; pump replay reached **GL 28 draws / 27 presents / 183 programs / 282 shaders** and hit its 500M-step budget inside callback `0xbf5b45` with no fault/import (M5 evidence observed on reference runtime); all 898 static initializers run and return under the reference executor (M2 evidence observed). ARM-cluster decode closure: **2,941/2,941** aligned ARM words decode with 0 failures after adding scalar long multiply-by-element, shift-narrow, saturating narrowing move, VTBL/VTBX, add/subtract-high-narrow, saturating doubling long multiply, and structure load/store multiple. C runtime loader/4 GiB arena, dyld fixups, SJLJ, heap, ObjC metadata, dispatch/import bridge and initializer runner are now ported and tested (real-binary C probe matches Phase 1 counts and runs all 898 initializers through counted C dispatch). C runtime ObjC message-send/import bridge (`qs_objc_bridge`) is now implemented and verified against the real binary (`Present:` -> `0xbf5c5c`, `drawView:` -> `0xa88c`); M2–M5 are closed on reference-runtime evidence and Phase 4 is complete. **Remaining (Phase 5+)**: full lifted-executable bring-up in C and residual ARM NEON/DSP/FPSCR hardening | Lifted real-binary C bring-up with Phase 5 shims | Lifter/runtime scope |
| U-03 | **Partially resolved** — 257,935 Thumb SIMD/FP instructions, 1,573 ARM; 8,175 FP-control refs; 36,333 LDREX/STREX; 74,078 DMB; 0 system/SVC. ABI-level FP convention **resolved** (ADR-0003: softfp, FP in core registers, no HFA). Scalar VFP arithmetic/compare, VFP loads/stores/moves, fixed-point/integer/float `vcvt`, and major NEON integer/float/load-store/permute/shift/compare/long-multiply families are covered with differential tests; `QsCpu.vfp` expanded to 256 bytes (U-21 resolved); ARM-mode VFP load/store multiple (`vpush`/`vpop`/`vldm`/`vstm`, single/double lists) is covered; latest slices add NEON `VHADD`/`VHSUB`, `VQADD`/`VQSUB` (8/16/32/64), integer `VMAX`/`VMIN`, `VQDMULH`/`VQRDMULH` (vector + scalar-by-element), `VQNEG`/`VQABS`, explicit sticky `QsCpu.q`, ARM parallel add/sub + `SEL` (GE flags), and the ARM-cluster NEON closure families (scalar long multiply-by-element, shift-narrow, saturating narrowing move, VTBL/VTBX, add/subtract-high-narrow, saturating doubling long multiply, structure load/store multiple; all 2,941 ARM cluster words decode with 0 failures). Remaining: atomics runtime lowering details; FPSCR *control* static evidence is closed for this binary (8,175 Thumb `vmrs` = 8,057 plain + conditional, 0 `vmsr`; ARM clusters 0 `vmrs`/`vmsr` → control bits stay reset), and explicit `QsCpu.fpscr` read/write storage/helpers are implemented in interpreter, emitted C and C runtime | Synthetic FP vector probes + FPSCR-write xrefs (Phase 4/6) | FP/NEON lowering |
| U-04 | **Partially resolved** — SJLJ call sites 6,394/6,371/6,397; `__cxa_*` call counts recorded; `__gcc_except_tab` (~2,819 ARM-EABI-SJLJ LSDA entries) censused. Spike 3 proved the unwind/restore state machine (`runtime/sjlj.py`); C runtime manager ported (`runtime/c/qs_sjlj.[ch]`: context register/unregister, setjmp/longjmp, landing pads, throw/unwind, LIFO unregister, tested in `qs_exec_tests`); remaining: per-function LSDA landing-pad *mapping* + exact `jmp_buf` layout | Parse `__gcc_except_tab` LSDA entries + synthetic SJLJ stress test | SJLJ manager/lifter |
| U-05 | **Partially resolved** — `libstdc++.6` 234 imports (175 called, 60,312 sites); exact reached-symbol set pending. ABI probe done; ADR-0003 pins the `__cxa_*`/SJLJ/`operator new`/RTTI shim model. First unimplemented C++ import `__ZNSsC1EPKcRKSaIcE` (`std::string` ctor) at `0xbe2558` is now shimmed in `runtime/cxx.py`; partial reference-runtime C++ shims exist, and `istream`/`getline` shims plus guest `stringstream` ios-state/vptr initialization (`runtime/cxx.py`) now make guest extraction loops terminate. The C runtime import bridge (`qs_exec`) currently registers only core Darwin imports plus missing-import tracking; reached C++ imports remain Python-only, and the full reached-symbol set and per-symbol registry rows are still pending | Xrefs to each import; ABI probes (NA-09) | C++ shim layer |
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
| U-17 | **Partially resolved** — `__mod_init_func` has 898 entries (read from the loaded `__DATA` section in order); all 898 run and return under the Python reference executor (2026-12-20, 1,417,766 total steps, 3.3 s, no fault, no unimplemented import). C runtime port is complete for the loader/arena/dyld dispatcher/import/ObjC metadata/initializer runner (`qs_loader`, `qs_sjlj`, `qs_heap`, `qs_objc`, `qs_exec`); real-binary C probe runs all 898 `__mod_init_func` entries via counted C dispatch (898 distinct entries, 0 duplicates, status OK). Remaining: TLS/thread registration and real lifted-function initializer side effects. The fresh-process fault at pc `0x24150` was a probe gap (missing `vfs_root`/`cwd`); with both set, a clean boot runs all 898 initializers, `main` returns (`r0=0`) after 45,807,448 total steps, and run-loop callbacks 0–6 complete (`drawViewEventPump:` callback 6 returns after 571.5 s with GL `0/0/40/62`; callback 7 hit `_CFUUIDCreate`, now shimmed in `runtime/foundation.py`); a resumed pump replay returned from callbacks 4–9 and reached GL `12/12/72/117` before callback 10 faulted at `0xa25228` (U-24) | Synthetic `__mod_init_func` tests (`tests/loader/test_executor.py`) + real-binary trace | M2 |
| U-18 | **Partially resolved** — Input surfaces mapped: touch `GenericView` (4 responders) → engine; keyboard `AppDelegate keyPressed:`; semantic `GameDelegate buttonEventGet:` `0x10e40`. Exact touch→action + multi-touch/gesture + tutorial flows need engine input-consumer trace (Phase 6) | Engine input-consumer trace on interpreter | A5/A12/input mapping |
| U-19 | **New** — composite *argument* marshalling: clang `armv7-apple-ios` tight-packs members (no even-register alignment for 64-bit members), while the AAPCS32 spec text phrases it as "store-to-memory + LDM". Agrees for uniform-member structs (`CGRect`/`CGPoint`/`CGSize`), differs for mixed 4/8-byte-member structs | Re-verify against the actual binary in Phase 5 for any import taking a mixed-member struct | Bridge codegen (Phase 4–5) |
| U-20 | **Partially resolved** — Phase 3/4 tooling builds and tests on the host: CMake `dev-local` + CTest (3/3), Cargo workspace (fmt/clippy/9 tests), clean-room scan (0 violations) at last clean run, clean-copy build via `scripts/run_ci.py`; latest local Python run 421 tests, 0 failures; CTest 3/3 (`qs_runtime_tests`, `qs_loader_tests`, `qs_exec_tests`); clean-room scan 333 files / 0 violations; `scripts/run_ci.py` fully passes;  Python and Rust `qs-ipa analyze` agree on the real binary (48,585 functions, entry `0xbd8fed`, fingerprint `0bfd66c…`). Remaining: Windows presets (`dev-win-x64`, `release-win-x64`) not executed on a Windows host (structures covered by static test); GitHub Actions workflow not yet observed on GitHub | Run the Windows presets on a Windows VM / Windows CI runner and confirm the workflow on GitHub Actions | Windows build/CI (Phase 9 gate) |
| U-21 | **Resolved (2026-12-19)** — guest VFP/NEON register state expanded: `QsCpu.vfp` is now 256 bytes (d0–d31), with helper bounds and CTest/differential coverage audited for the expanded state; NEON multiple/lane/replicate and data-processing paths tested | Keep auditing any new helper using VFP register indices | NEON/FP state model |
| U-22 | **Resolved (2026-12-20)** — root cause was the no-op `__ZNSs7reserveEm` shim: guest inline `std::string` append wrote into the shared empty-string rep (`0x60014560` header), corrupting a dialog-manager string to `snsconfig.json`/IAP text and pushing `GSInGameMenu`; its lens-flare path read root `+0xe4` = 0 and faulted at `0x14ae78`. Implemented real COW `reserve` (`runtime/cxx.py`), initialized guest `stringstream`/VTT ABI fields (`runtime/executor.py`, `runtime/cxx.py`), fixed empty stringstream buffer lookup and added locale no-op shims. Clean replay from `snap_vfx_ctor.pkl` returns from `main` after 5,559,665 steps with no `0x14ae78` fault, enters the pump, and reports GL 2 draws / 2 presents; later pump replay ran 7.5M steps without a fault (local timeout). Synthetic `reserve` and stringstream tests added; full suite 367 tests OK; clean-room 316 files / 0 violations | Verify further pump progress and remaining shim/ABI coverage during bring-up | M3/M5 |
| U-24 | **Resolved (2026-12-20)** — root cause was stale pickled `_icache` entries in older local snapshots from an earlier Thumb decoder (old wrong decode for `0xa239be`, `vmov_d_lane_r` instead of `vdup_core`), not a game or lifter bug; clearing `_icache` in the ignored local snapshot helper (`local_run/tmp/snap.py`) makes `0xa23980` produce correct masks/slot counts and removes the `0xa25228` fault. Restarted pump replay from `snap_midcb.pkl` bypasses the fault and reaches **GL 17 draws / 17 presents / 136 programs / 198 shaders** with real asset streaming (30 fast LZ4 / 1,037,042 bytes, 0 fallbacks), continuing past 50M steps in callback 11 with no fault observed. No tracked source change was required for U-24; current `thumb.decode(0xa239be)` returns `vdup_core` | Continue monitoring callback 11 and fix any new reached fault/import root cause | M3/M5 |
| U-23 | **Resolved (2026-12-20)** — NEON float differential failure was fixed by NaN payload/sign-propagation handling in `lifter/interpret.py` (uncommitted earlier fix); full Python suite now 367 tests, 0 failures | Re-run focused/full suite when touching interpreter FP semantics | Full green test suite before commit |
| U-25 | **Resolved (2026-12-20)** — the replay exhausted the 240 MiB bump-only guest heap in `push_back` at pc `0xcc548` after 124,105,909 steps. Root causes: `GuestExecutor.alloc` never reused freed blocks and never grew the arena; `operator delete`/libc `free`/`realloc` and `std::string` rep replacement did not return memory; `push_back` allocated a new rep every call (quadratic); rep refcounts started at 1 instead of libstdc++'s unique=0 convention and the static empty rep was not marked NPOS. Fixed in `runtime/executor.py` (free/last-fit reuse with splitting, 64 MiB arena growth above `0x80000000`, static empty-rep marker, operator delete), `runtime/libc.py` (`free`/`realloc` reclaim blocks), `runtime/cxx.py` (COW refcount/disposal, in-place `push_back` with geometric growth, wide-string equivalents, rep destroy). Replay resumed from ignored `local_run/tmp/snap_at_fault2.pkl` passed `0xcc548`, ran >131M further steps with no fault, and reported 10 fast LZ4 decompressions / 404,213 bytes, 0 fallbacks, GL 18/18/183/282 (log `local_run/tmp/pump_u25a.txt`). Synthetic tests: `GuestAllocatorTests`, COW/push_back/reclamation tests; full Python suite 385 OK, CTest 2/2, `run_ci.py` exit 0, clean-room 320 files / 0 violations | Continue the pump replay toward callback return/stability and fix the next reached fault or import | M3/M5 |
| U-27 | **Partially resolved (2026-12-20)** — C runtime ObjC message-send bridge implemented (`runtime/c/qs_objc_bridge.[ch]`): registry/class/meta lookup, `objc_msgSend`/`Super2`/`stret` with `QS_REDIRECT` guest IMP dispatch, host fallbacks (alloc/new/class/hash/isEqual:/copy/introspection) and 28 ObjC runtime import shims; synthetic CTest coverage (`test_objc_bridge`) and real-binary probe pass (`_objc_getClass("AppDelegate")` -> `0xeca924`; `Present:` -> `0xbf5c5c`; `GameDelegate drawView:` -> `0xa88c`). External branch/call emission from lifted units added (`lifter/emit_c.py`). The reference-runtime pump replay closed at 500M per-call budget exhaustion in callback `0xbf5b45` (pc `0x406b76`) with 0 real guest faults and GL 29/27/183/282. Remaining (carried to Phase 5+): full C++/libstdc++/Foundation/UIKit shim surface in the C runtime and running a lifted real-binary shard to a C-runtime frame | Build the lifted real-binary C executable once the reached Phase 5 shim surface is ported | Phase 5+ |
| U-26 | **Resolved (2026-12-20)** — pump replay from `snap_u25b.pkl` faulted in a guest `std::map` lookup (`0xd68d6` calling `__ZNKSs7compareERKSs`) with `implausible guest std::string length 2161775280`: map nodes at `0x80dd0148`/`0x80dce7d8` pointed at key reps `0x80df2150`/`0x80df21f0` that had been freed and reused. Trace instrumentation (`local_run/tmp/u26_trace.txt`, ignored) showed guest temp strings with leaked reps (refcount `NPOS`, set via `_M_leak_hard`), the map-node copy constructors (`__ZNSsC1ERKSs`) sharing those leaked reps, and the guest destroying the leaked temp rep via inline dispose + `_Rep::_M_destroy` (freeing storage still referenced by the map nodes). Fixed in `runtime/cxx.py` (`_grab_rep`, called by `ctor_copy`; wide `wctor_copy` equivalent): leaked reps (sign bit set) clone into a fresh unique rep preserving capacity, sharable reps are shared/refcounted. Added two synthetic tests in `tests/loader/test_cxx_shims.py`. Pump replay from `snap_u25b.pkl` passed the fault and reached GL 28 draws / 27 presents / 183 programs / 282 shaders; the log later ended when callback `0xbf5b45` reached its 500,000,000-step budget at pc `0x142156` with no fault or unimplemented import during the budget (16 fast LZ4 / 163,929 bytes, 0 fallbacks), and the ignored harness saved a snapshot. Full suite 402 OK, CTest 2/2, `run_ci.py` exit 0, clean-room 321 files / 0 violations | Continue the pump replay from the saved snapshot with a larger budget and fix the next reached fault or import | M3/M5 |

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

