# ADR-0002 — Local AOT Builder: Stack, Job Model & Toolchain Bundling

- **Status:** Accepted (Phase 2, NA-09 slice 6) — Spike 5 passed on a clean Windows 11 VM (see §Spike 5 evidence). **2026-12-27 working-tree state:** latest code commit `1b791fa` + docs commit (Actions run `52219437007` green), dev CTest 18/18, builder pytest 17 passed, clean-room 1065 files / 0 violations; U-29 is confirmed fixed on the real game (rebuilt soft-GLES `audp11` passed f262 and reached gameplay/HUD f500–f618 with no fault; real menu/new-game/Continue, real save writes/reloads and 3D cutscene observed); guest `std::string` `_M_destroy` leak fixed; both lifted exes rebuilt; real ANGLE→D3D11 `angle11` ran 206 frames status=0, while saved-data `angle13` faulted at f201 (U-30 open); tutorial/free-roam, save round-trip, hooks and M6–M9 remained open at that point; **2026-12-31 update:** Phase 6 exit criteria met (M6–M8 complete: character, camera, vehicle driving, world streaming in `live1`–`live4` and `live25`; save roundtrip across restarts observed); M9 (mission finish/checkpoint save) is a Phase 7 gate, Phase 7 not started
- **Date:** 2026-12-18; Spike 5 recorded 2026-12-19
- **Deciders:** build-mode agent (OpenCode)
- **Relates to:** D-002 (local AOT builder), D-008 (builder stack, now locked), U-16

## Context

The Builder turns the player's own compatible IPA into a local `QuarkstarGame.exe`
— offline, on the player's machine, never uploading game-derived data (D-002).
This ADR fixes the stack, job model, and bundled toolchain. The toolchain decision
was gated on Spike 5: a clean Windows VM with no dev tools, compiling a lifted
synthetic C shard plus a prebuilt runtime library into a standalone x64 exe
offline. That spike passed on 2026-12-19 (see §Verification), so the stack and
toolchain choices below are locked.

## Decision

### 1. Stack (locked, D-008)

Tauri (Rust backend + system WebView2) + React/TypeScript frontend, offline-only,
no telemetry, bundled fonts. Rationale: Rust backend shares the job engine with the
CLI tools; the clean Windows 11 VM had WebView2 Runtime 159.0.4402.72 present with
no developer tools installed. Electron rejected (footprint); native WinUI3/WPF is
the fallback if a Tauri spike fails later.

### 2. Job model (per §5.14)

Stages with real progress only: verify copy → unpack assets (bytes) → analyze +
fingerprint (functions) → lift C shards (functions done/total) → compile shards
(jobs/total, workers) → link/verify exe → finish. No fabricated percentages/ETA.
Cancel-safe; resume on restart via a cache key = executable fingerprint + builder/
lifter/toolchain version + shard hash.

### 3. Toolchain bundling (leading vs alternative)

| Option | Verdict |
|---|---|
| LLVM/Clang + LLD + MinGW-w64-compatible sysroot | **Selected** — pinned `llvm-mingw-20261215-ucrt-x86_64` (Clang 23.1.8, `ld.lld`, UCRT sysroot); compiled/linked/ran the Spike 5 fixture offline with no dev tools |
| Zig-bundled `cc`/linker + libc | Alternative — not needed; kept only as fallback if a future llvm-mingw bump fails |
| Require user-installed VS Build Tools | Fallback/dev only |
| Server-side compilation | Rejected (would upload game-derived code) |

The prebuilt runtime/shims/host libraries must be ABI-compatible with the bundled
toolchain's CRT, so the runtime and toolchain are version-locked together. The
bundle is pinned by version and SHA-256:
`llvm-mingw-20261215-ucrt-x86_64.zip` (190,743,735 bytes,
SHA-256 `3a8a99a53ba23f48e8f9c41214e3170a97aeb1b0b7d9dd2eb4e2c514669a2797`).

### 4. Security & local layout

- Rust zip parsing with zip-slip/symlink/size-bomb defenses; argument-array
  subprocess calls (no shell interpolation); canonical output paths; no elevation;
  no network.
- `%LOCALAPPDATA%/Quarkstar/instances/<fingerprint>/` for extracted bundle/assets/
  generated C/objects/logs/exe; durable saves separately under
  `.../saves/<profile>/`.
- Fingerprint registry gates which builds are supported (D-010).

## Spike 5 evidence (2026-12-19)

Environment: clean Windows 11 Pro 10.0.26300 VM (Arm64 `virt-10.0`, 4 vCPU,
8 GB RAM) with no developer tools installed (`clang`, `gcc`, `cl`, `link`, `zig`,
`cmake`, `ninja`, `git`, `python`, `cargo`, `rustc` all absent; no Visual Studio or
LLVM directories). WebView2 Runtime 159.0.4402.72 present. Synthetic fixture
sources live under `tests/builder/spike5/`; the lifted shard was generated locally
by the Quarkstar lifter from a synthetic Thumb program and never committed.

- Toolchain unzipped to the VM and invoked by absolute path (no PATH/registry
  setup): `x86_64-w64-mingw32-clang.exe` (Clang 23.1.8, target
  `x86_64-w64-windows-gnu`) + `llvm-ar.exe` + `ld.lld`.
- Prebuilt runtime: `qs_runtime.c` compiled to `qs_runtime.o` and archived as
  `libqs_runtime.a` with the bundled toolchain.
- Clean build: `-O2 -ffp-contract=off -fno-fast-math` compiled `shard.c` and
  `driver.c`, linked `shard.o driver.o libqs_runtime.a` with `-static` into
  `spike5_app.exe`. Observed output matched the reference interpreter:
  `r1=10 r3=deadbeef flags=0110 w108=0000000a cksum=b7411371`.
- Standalone check: PE32+ x86-64 console exe (57,344 bytes), imports only
  `KERNEL32.dll` and Windows UCRT `api-ms-win-crt-*` OS DLLs; ran from a separate
  directory with no toolchain present. SHA-256
  `828422b612a60c9d48a66c00322a58f0eb709463ae96525bddafe484665764a0`.
- Offline check: with the Windows firewall default outbound set to `Block`
  (network probe confirmed `blocked`; only sshd outbound allowed for control),
  compile/link/run all returned rc=0 and produced the same expected output.
- Licensing present in bundle: `LICENSE.TXT` (LLVM Apache-2.0 with LLVM Exception
  + legacy LLVM license) plus per-tool notices under `python/`, `busybox/`, and
  `share/{gendef,widl,make}`.

**Environment caveat:** the available clean VM is Windows 11 **Arm64**; the
selected x86-64 toolchain and generated x86-64 exe ran under Windows' x64
emulation (Prism). This validates packaging, self-containment, PE format, and
offline compile/link/run behavior, but not native x64 performance. Native x64
clean-VM acceptance remains a Phase 9 release gate.

## Consequences

- **Locked:** D-008 (Tauri stack) and the bundled toolchain choice (LLVM/Clang +
  LLD + MinGW-w64-compatible UCRT sysroot, version-locked with prebuilt runtime
  libraries).
- **Remaining packaging work:** trim the bundle (it currently carries all target
  architectures plus python/busybox; extracted size ~736 MB) and complete the full
  third-party notice/SPDX audit (LLVM, mingw-w64/compiler-rt/libc++ runtime, and
  bundled helper tools) before §5.13 release. License review for ANGLE, SDL, and
  decoders is still a hard prerequisite for packaging.
- Native x64 clean-VM revalidation is required at Phase 9.

## Verification

**Current update (2026-12-22):** see `Real-game update (2026-12-22, HEAD
599737b)` at the end of this file for the lifted real-game boot, touch and
software-GLES evidence; the paragraph below is the 2026-12-21 baseline.
`python3 -m unittest tests.builder.test_spike5_fixture -v` — host-side synthetic
fixture consistency test (generated shard + runtime + driver vs interpreter).
The clean-VM Spike 5 run is recorded in §Spike 5 evidence above (observed
2026-12-19); at that slice `python3 -m unittest discover -s tests` → 79 tests OK
(2026-12-21 baseline: 425 Python tests, 0 failures; Phase 4 complete; Phase 5 complete on host (slices 1–15); Phase 6 slices 1–5 complete on host (2026-12-21, ~98% by rubric; host implementation complete; native hardware backends, real game traces and real hook VAs unverified; 924 registered imports / 825 of 1,138 real names; CTest 16/16 including `qs_phase6_tests` 688, `qs_host_tests` 59, `qs_softgles_tests` 120, `qs_host_sdl_tests` 41, `qs_video_tests` 84 checks; slice 3 adds software GLES/GLSL, optional SDL2 host backend, Y4M video + `qs_media`, WAV IMA/PCM8/24/32 + resample; slice 4 adds texture cache, ANGLE/EGL backend abstraction, media/audio-device abstractions, verified hook registry, HUD state, save↔VFS bridge and unified host frame; slice 5 adds the ANGLE native-window surface path and SDL2 audio through `qs_audio_device`; new Phase 6 modules not yet run on Windows); Windows `dev-win-x64` and `release-win-x64` presets built and passed CTest 10/10 on the Windows 11 Arm64 VM under x64 emulation — **pre-Phase-6/Phase-5 historical result (789 imports / 196 checks), not native x86-64 and not the Phase 6 modules**; clean-room 652 files / 0 violations; Builder lifted-shard host-loop E2E passing; see `AGENTS.md` §3.2 and §11). **Primary continuation is the Windows x86 laptop:** the 2026-12-21 baseline had local HEAD `62651fd` (Phase 5 + Phase 6 tree committed/pushed and green on GitHub Actions run `50771759885`); current pushed HEAD is **`599737b`** — see `Real-game update (2026-12-22, HEAD 599737b)` at the end of this file. Prerequisites, clone/CI/preset commands and ordered native tasks are in `AGENTS.md` §11 "Windows x86 laptop handoff" and `docs/dev/BUILD.md` §"Windows x86 laptop handoff".


## Real-game update (2026-12-22, HEAD `599737b`)

- Native Windows x86-64 tasks 1–3 are validated locally; the lifted Builder exe
  at `local_run/builder_real/instances/0bfd66c7361736889d0f6bcfa0f7f2540a01fe4e7a9aeae9d97f5cd1bd35e4b7/bin/QuarkstarFixture.exe`
  runs 3 and 8 frames with `status=0`, no guest fault, touch delivered to
  `MainGLView`, and a 720-pixel line in FBO 1 via software GLES. `lift.py`
  screenshots capture the bound framebuffer and supports `QS_HOST_FRAME_MS` and
  `QS_HOST_DUMP_STATE`.
- Latest local checks (2026-12-23): dev CTest 18/18 on the working tree,
  builder pytest 11 passed / 5 skipped, clean-room 960 files / 0 violations
  after the 2026-12-23 doc edits (908 before). Current exe links 183/183 programs (old 32/52
  count stale); startup state machine at `0x3de2c4` reaches state 32 at frame
  65 in 72/180-frame runs after the host time-delta fix and the real exe
  rebuild (`status=0`, no fault, 72 draws / 72 presents). SNS LOGIN request
  (queued at frame 65 by `ClientSNSInterface::login`) stays state 0/INACTIVE
  through frame 72 with no GameKit callbacks; static decode points to the
  `[helper+1]` gate in SNS update `0x6a4ca0` on the global helper at
  `0xED9358` (not yet confirmed at runtime). Env-gated SNS/startup diagnostics
  in `runtime/c` are uncommitted with this working tree. Real game
  menu/gameplay, saves, hook VA activation and M6–M9 remain open; no game data
  is tracked.
