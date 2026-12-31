# Build & Local CI

Quarkstar builds strict-FP C runtime code with CMake and the Rust tooling with
Cargo. All tests use synthetic fixtures only (Rule Zero, `AGENTS.md` §0).

For post-Phase 6 work, follow the [1.0 roadmap](ROADMAP_TO_1_0.md). Start with 7.1–7.2 on native Windows x64. Use this guide for build commands and dated run evidence, not for task ordering.

## Current Windows Phase 6 status (2026-12-31)

- Run `live25` (real ANGLE 480x320 + SDL 480x320, `builder_real_fix2`, 175,254,016 B, copy of the `a325` save, `QS_HOST_VFS_FLUSH=1`, `QS_TRACE_TOUCH=1`): 8918 frames, clean exit via `taskkill /PID <pid>` without `/F` (`QS_HOST_SDL_QUIT f=8918`, `QS_VFS_FLUSH st=0 exported=11 skipped=2`, `host status=0 returned=1`, `LIVE25_RC=0`); `profile0.gs4` 12,520 -> 12,536 B. Multi-touch slots, pause long-press resume at (17,15) (quick taps failed), MAIN MENU (380,291) -> YES (293,188) -> CONTINUE (55,221) save reload, car tutorial and the mission chase "BUSTING THROUGH / Vera" (11 RESTART attempts; warning/countdown/MISSION FAILED/RESTART viewed; best ~30 m; mission not completed). M6–M8 complete; Phase 6 exit criteria met after the 2026-12-31 exit-criteria review (M8: character, camera, vehicle driving and world streaming observed; `AGENTS.md` section 11 entries 2026-12-31); M9 (mission finish/checkpoint save) is a Phase 7 gate and is not started. Script `local_run/tmp/vis/run_live25.sh` (ignored); details `AGENTS.md` section 11 2026-12-31 and U-34.

- Optimized lifted exe `builder_real_fix2` (sorted dispatch fix in `qs_exec.c`): `live1` 800 frames, `live2` 1200, `live3` 1500, `live4` 1200, `reload2` 530 on real ANGLE->D3D11 + SDL; M6/M7 complete, M8 complete after the 2026-12-31 review (character/camera/actions, vehicles, world streaming), M9/Phase 7 not started.
- Audio soak: `live4` 1200 s simulated time with `QS_AUDIO_NULL_DRAIN=1`: 13,189 guest PCM callbacks, 52,875,900 frames pushed and rendered, 0 dropped. Real audio-device audible output was not checked in these runs.
- Not Phase 6 exit gates / not observed: mission finish/cutscene/checkpoint save (M9, Phase 7); physical gamepad hardware (gamepad input path exercised through `qs_input` gamepad state; no controller attached); audible real-device output in lifted runs (null-drain soak clean; native WASAPI shared playback validated separately); A1-A12 guest-VA hooks (not implemented; the 12 policy checks pass where implemented).
- Checks: dev CTest 18/18 (`BUILD_ALL_RC=0`, `CTEST_ALL_RC=0`), `qs_host_sdl_tests` 130/0, `qs_phase6_tests` 723/0, builder pytest 17 passed, clean-room 1065 files/0 violations. Full evidence and commands: `AGENTS.md` section 11 entry 2026-12-30 and ignored `local_run/tmp/vis/`.

## Prerequisites

- CMake 3.20+ and a C11 compiler (`cmake`, `clang`/`cc`; Windows: MSVC or clang-cl).
- Python 3.10+ (standard library only; no third-party packages).
- Rust stable with `rustfmt` and `clippy` (`cargo`, `rustc`).
- Windows x64 presets use Ninja and are gated to Windows hosts.

## Local CI runner

`scripts/run_ci.py` runs the same checks as `.github/workflows/ci.yml`:

```bash
python3 scripts/run_ci.py
```

It runs, in order:
1. host CMake preset configure/build and CTest (`dev-local` on macOS/Linux, `dev-win-x64` on Windows);
2. `cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets -- -D warnings`, and `cargo test --workspace --locked`;
3. `python3 -m unittest discover -s tests -v`;
4. `python3 scripts/check_clean_room.py --worktree --staged --history`.

Use `--skip-cmake` or `--skip-rust` for a partial local run. CI runs every step.

If a project-local Rust toolchain is installed under ignored `local_run/` (for
example `RUSTUP_HOME=local_run/rustup CARGO_HOME=local_run/cargo`), expose its
`bin` directory on `PATH` before calling the runner.

## Direct commands

```bash
# C runtime + crash symbolizer
cmake --preset dev-local
cmake --build --preset dev-local
ctest --preset dev-local --output-on-failure

# Rust workspace (tools/qs-builder-core, tools/qs-ipa)
cargo test --workspace --locked
cargo clippy --workspace --all-targets -- -D warnings
cargo fmt --all -- --check

# Python tooling and Builder MVP
python3 -m unittest discover -s tests -v
python3 tools/qs_ipa.py analyze <executable> --out local_run/manifest.json
python3 tools/qs_build.py <ipa> --registry <registry.json> --analyze-only
```

## Phase 4 Python reference runtime (local bring-up)

The Python reference runtime under `runtime/` (loader, executor, and shims
`cxx.py`, `darwin.py`, `foundation.py`, `objc.py`, `uikit.py`, `gles.py`,
`audio.py`, `libc.py`, `libm.py`, `compiler_rt.py`) is separate from the CMake
and Cargo builds. Real-binary replay uses the local ignored harness
`local_run/tmp/replay_vfp.py` with snapshots under `local_run/tmp/` (never
tracked). Current state (2026-12-20): U-22/U-23/U-24/U-25/U-26 are resolved. U-24 was stale
pickled instruction-cache entries in old local snapshots, cleared by the ignored
`local_run/tmp/snap.py` helper. Guest `stringstream`/VTT/ios-state ABI handling,
`istream`/`getline` state updates, `basic_ios::clear`, and float/double
`std::istream::_M_extract` shims (`runtime/cxx.py`) make guest extraction loops
terminate (focused tests in `tests/loader/test_cxx_shims.py`). A clean replay
from `snap_vfx_ctor.pkl` returns from `main` at step 5,559,665 (`r0=0`) and enters
the pump. Resumed pump replays returned `drawViewEventPump:` callbacks 4–15
(callback 11 read `city_high.g4`). U-25 added guest allocator free/reuse, block
splitting, 64 MiB arena growth, libc `free`/`realloc` release, COW string rep
disposal, and in-place geometric `push_back`; U-26 cloned leaked string reps on
copy. The latest pump replay reached **GL 28 draws / 27 presents / 183 programs /
282 shaders** with real asset streaming and ended at its 500M-step callback
budget in `0xbf5b45` at pc `0x142156` with no fault or unimplemented import (16
fast LZ4 decompressions / 163,929 bytes, 0 fallbacks; log
`local_run/tmp/pump_u26fix.txt`, ignored harness saved a snapshot). The final
Phase 4 pump replay ended at its 500M-step per-call budget in `0xbf5b45` at pc
`0x406b76` with 0 real guest faults and **GL 29 draws / 27 presents / 183
programs / 282 shaders** (`local_run/tmp/pump_final.txt`, ignored). A
fresh-process `GuestExecutor` runs all **898 `__mod_init_func` static
initializers** in section order to return (1,417,771 total steps, 3.2 s, no
fault, no unimplemented import — M2 evidence observed on the reference runtime).
The C runtime loader adds dyld bind/rebase and initializer enumeration helpers
(`qs_find_stub_address`, `qs_find_export_value`, `qs_apply_bindings`,
`qs_apply_rebases`, `qs_initializer_entries` in `runtime/c/qs_loader.[ch]`, tested
by `qs_loader_tests`). New C runtime modules (`qs_sjlj.[ch]`, `qs_heap.[ch]`,
`qs_objc.[ch]`, `qs_exec.[ch]`) add the SJLJ manager, guest heap, ObjC metadata
registry, VA dispatch/import bridge/core Darwin imports, and initializer runner;
`QsCpu.fpscr` with `qs_fpscr_read`/`qs_fpscr_write` is in the interpreter, emitted
C, and C runtime, and lifted C memory helpers route through bound `QsGuestMemory`
with a fault hook (`qs_guest_bind_memory`; static arena when unbound). CTest now
has 3 suites (`qs_runtime_tests`, `qs_loader_tests`, `qs_exec_tests`). A real-binary
C probe (ignored `local_run/tmp/probe_c_runtime.c`) matches Phase 1 ObjC/dyld counts
(208 non-host classes, 8 categories, 58 protocols, 3,351 selrefs, 316 classrefs,
3,532 instance + 604 class methods; 30 sections, 8,628 binds, 896 stubs) and runs
all 898 real `__mod_init_func` entries via counted C dispatch. Static FPSCR
evidence: Thumb 8,175 `vmrs` (8,057 plain + conditional), 0 `vmsr`; ARM clusters
0 `vmrs`/`vmsr` — control bits stay reset on this binary. ARM parallel/SEL and NEON
halving/saturating/min-max/qdmulh/qneg/qabs families were added with explicit
`QsCpu.ge`/`q` state; the ARM-cluster NEON decode closure makes all
**2,941/2,941** aligned real ARM cluster words decode with 0 failures.

Current resume commands:

```bash
# check which snapshot the harness saved (line "PUMP FAULT SNAP SAVED" near the end)
tail -20 local_run/tmp/pump_u26fix.txt

# resume from the latest saved snapshot with a larger budget chunk
python3 local_run/tmp/replay_vfp.py local_run/tmp/snap_fault_pump.pkl 1000000000 \
  > local_run/tmp/pump_next.txt 2>&1

# resume from a mid-callback snapshot (check its timestamp first)
python3 local_run/tmp/replay_vfp.py local_run/tmp/snap_midcb.pkl 100000000 \
  > local_run/tmp/pump_next_mid.txt 2>&1

# full clean run from before the U-22 fault point (returns from main, then pump)
python3 local_run/tmp/replay_vfp.py local_run/tmp/snap_vfx_ctor.pkl 12000000 \
  > local_run/tmp/replay_next.txt 2>&1
```

Notes for the next session:
- Load older snapshots through the fixed `local_run/tmp/snap.py` helper: it drops
  the pickled instruction cache (`_icache`) so old wrong decoder entries cannot
  reappear. Snapshots also need `__ZTTSt*` binding cells refreshed with readable
  fake-vtable data after unpickling (the ignored `replay_vfp.py` does this; new
  executor setups already create valid VTT cells).
- `replay_vfp.py` and snapshots are local ignored artifacts and are not tracked.
- Historical baseline (2026-12-21): full Python tests `python3 -m unittest discover -s tests -q` → **425 tests, 0
  failures**; CTest: **16/16** (`qs_runtime_tests`, `qs_loader_tests`,
  `qs_exec_tests`, `qs_vfs_tests`, `qs_foundation_tests`, `qs_libc_tests`,
  `qs_gcd_tests`, `qs_services_tests`, `qs_import_surface_tests`, `qs_host_tests`,
  `qs_gles_tests`, `qs_audio_tests`, `qs_phase6_tests`, `qs_softgles_tests`,
  `qs_host_sdl_tests`, `qs_video_tests`).
- **Current verified state (2026-12-27 working tree on latest code commit `1b791fa` + docs commit; GitHub Actions run `52219437007` green for pushed commits):** dev Windows x64 CTest **18/18** (MSVC 14.52); builder pytest **17 passed** with pinned clang 23.1.8 on PATH; clean-room **1065 files / 0 violations**. U-29 is confirmed fixed on the real game: rebuilt soft-GLES `audp11` passed f262 and reached gameplay/HUD through f618 with no fault; the guest `std::string` `_M_destroy` leak was fixed; `QS_FAULT_DUMP_MEM` and `QS_HOST_VFS_FLUSH_EVERY` were added; both lifted exes rebuilt. Real ANGLE GPU saved-data `angle13` faulted at f201 (U-30); leak-fixed single lean `angle15` (with `real_data_audp9` save) passed f201, wrote fresh saves, and completed **900 frames** (`ANGLE15_RC=0`, `status=0`, zero faults, `gles_draws=78019`, `present_calls=1785`, `QS_VFS_FLUSH exported=11 skipped=2`; U-30 not reproduced). Soft-GLES `soft13` exited at f205 with fresh saves; fresh-process `soft14` reloaded `profile0.gs4` from the copied data dir, accepted Continue, rewrote the save (12,408 B) and reached gameplay/HUD f500–f503 (stopped during f504 at VM stop, no fault). ANGLE visible gameplay/HUD is unverified because default-frame screenshots stay frozen from f200 and FBO4 shows cage-scene content at f500+ while soft shows gameplay/HUD (U-31). Real ANGLE→D3D11 GPU path (`angle11`) completed **206 frames** with `status=0`, `gles_draws=13980`, `gles_shaders=312`, `gles_programs=207`, `gles_links=207`, `present_calls=397` after the `glMapBuffer`/`glUnmapBuffer` writeback fix. Full Python/Rust suites and release preset not re-run in this pass.
- **Earlier verified state (2026-12-23, superseded by the 2026-12-28 state above):**
  dev preset CTest **18/18** (re-run on the working tree after the diagnostic
  edits, 7.24 s); builder pytest **11 passed, 5 skipped** (not rerun in the
  latest pass); clean-room **960 files / 0 violations** after the 2026-12-23
  doc edits (908 before). The real lifted exe was rebuilt after the `qs_host_frame` time-delta
  fix; 72/180-frame runs reach startup state 32 at frame 65 with `status=0`, no
  fault, 72 draws / 72 presents, 183/183 programs linked, touch target
  `MainGLView`, and a 720-pixel line in FBO 1. SNS LOGIN is queued at frame 65
  but stays state 0 (INACTIVE) through frame 72; no GameKit callbacks follow.
  See "Windows x86 laptop handoff" below for exact evidence, commands and open
  M6–M9 gates. Release preset and full Python/Rust suites were not rerun in
  the latest pass.
- Historical baseline (2026-12-21) full local CI with project-local Rust:
  `RUSTUP_HOME=$PWD/local_run/rustup CARGO_HOME=$PWD/local_run/cargo PATH=$PWD/local_run/cargo/bin:$PATH python3 scripts/run_ci.py`
  → CMake/CTest (16/16), Rust fmt/clippy/tests (9), Python 425 tests, and clean-room
  scan all pass. Clean-room scan: **652 files / 0 violations**.
- Historical baseline (2026-12-21): Phase 4 complete, Phase 5 slices 1–15 complete on host, and
  **Phase 6 slices 1–5 complete on host (committed/pushed later; current state is the 2026-12-22 handoff below)**:
  slice 1 `qs_gles.[ch]` (all 123 callable GLES 2.0/EAGL names, state/recording
  shim, format lists) and `qs_audio.[ch]` (all 12 AudioToolbox/AudioSession/
  AudioUnit names, render-callback recording); slice 2 `qs_texture.[ch]`,
  `qs_shader.[ch]`, `qs_save.[ch]`, `qs_adapt.[ch]`, `qs_input.[ch]`,
  `qs_mixer.[ch]`, `qs_media.[ch]` plus GLES compressed-upload/shader hooks, audio
  render hook and `qs_host` wiring, with synthetic suite `qs_phase6_tests`
  (**433 checks**); slice 3 `qs_glsl.[ch]` + `qs_softgles.[ch]`
  (GLSL ES subset interpreter + CPU GLES 2.0 rasterizer, `qs_softgles_tests`
  120 checks), `qs_host_sdl.[ch]` (optional dynamically loaded SDL2 window/
  input/audio backend, `qs_host_sdl_tests` 24 checks), `qs_video.[ch]` (Y4M
  decoder, `qs_video_tests` 84 checks) integrated with `qs_media`, and WAV
  PCM8/24/32 + IMA ADPCM + resample in `qs_mixer`; slice 4 adds
  `qs_texture_cache.[ch]` (LRU decoded-texture cache wired into compressed
  GLES uploads), `qs_angle.[ch]` (injectable backend + dynamic libEGL ES2
  pbuffer context, `QS_ANGLE_LIBRARY` override), `qs_hooks.[ch]`
  (verified-fingerprint/evidence hook registry, no preloaded game VAs),
  `qs_media_backend.[ch]` (RGB32/PCM16 conversion + decoder vtable),
  `qs_audio_device.[ch]` (queued PCM device pumped by the host frame),
  save↔VFS export/import, A5/A12 HUD state and unified `qs_host_frame`; slice 5
  adds the ANGLE native-window surface path (`qs_angle_try_dynamic_window`/
  `qs_host_angle_try_dynamic_window`) and routes SDL2 queued audio through
  `qs_audio_device` (`sdl_audio_backend`, `qs_host_sdl_audio_device_open`),
  with ANGLE window-path, save-restart, 10-minute audio soak and per-A1–A12
  tests (`qs_phase6_tests` **688 checks**, `qs_host_tests` **59 checks**,
  `qs_host_sdl_tests` **41 checks**).
  `qs_import_surface_tests` registers **924 names with 0 collisions**
  (**825/1,138 real import names, 72.5%**); remaining real names are data
  symbols and ObjC classes resolved by host binding. Next Phase 6 work:
  real ANGLE→D3D11/HW GPU on Windows hardware, WASAPI/miniaudio/MP3,
  Media Foundation H.264/AAC, real game save-format integration, evidence-backed
  hook VA activation, Windows runs of the slice 4–5 modules, lifted real-binary
  C boot to first frame and M6–M9 bring-up (2026-12-21 historical list; native
  tasks 1–3 were validated on 2026-12-21/22 and the lifted C boot reached 8
  frames with a 720-pixel software-GLES line on 2026-12-22 — see the current
  handoff below and `AGENTS.md` §13 NA-13 and §14).

## Windows presets and bundled toolchain

`CMakePresets.json` defines `dev-win-x64` and `release-win-x64` (Ninja) for
Windows hosts. The player-side compiler/linker/sysroot is the pinned
`llvm-mingw-20261215-ucrt-x86_64` toolchain from ADR-0002.

**Pre-Phase-6 / Phase-5 historical validation** (2026-12-21): the local UTM
Windows 11 VM (build 10.0.26300.9457, **ARM64 CPU**, x86-64 binaries under x64
emulation) using portable CMake 4.2.1, Ninja 1.13.1, and the pinned llvm-mingw
clang (target `x86_64-w64-windows-gnu`), **on the Phase 5 tree (789 imports /
196 checks) only — NOT the Phase 6 modules and NOT native x86-64**:

```bat
set CC=clang.exe
set CXX=clang++.exe
cmake --preset dev-win-x64 && cmake --build --preset dev-win-x64 && ctest --preset dev-win-x64 --output-on-failure
cmake --preset release-win-x64 && cmake --build --preset release-win-x64 && ctest --preset release-win-x64 --output-on-failure
```

Both presets built `coff-x86-64` / `PE32+` executables and passed CTest
**10/10** on the pre-Phase-6 tree; `qs_import_surface_tests.exe` printed `789
imports, 196 checks, 0 failure(s)` in both. The VM is Windows 11 ARM64, so the
x86-64 binaries ran under Windows x64 emulation; native x86-64 Windows 11
hardware and clean-VM acceptance remain Phase 9 release gates (see `AGENTS.md`
§14 U-20 and §5.13). Two Windows-only VFS issues were fixed: unused
`vfs_strcasecmp` under `_WIN32`, and host directory listing now uses
`_findfirst`/`_findnext`. At the time of that VM run, the Phase 6 modules
(CTest **16/16**, 924 imports / 227 checks) had **not** yet been built on
Windows; see the native x86-64 update below.

**Native Windows x86-64 validation (2026-12-21 baseline, HEAD `ee33b20`; current state is the 2026-12-22 handoff below):** on the
Windows 10/11 x64 laptop with MSVC 19.43.34808, Ninja 1.12.1, CMake 4.4.4,
Python 3.10.11, Rust 1.100.1 and pinned clang 23.1.8, the baseline built native
PE `0x8664` and passed CTest **16/16** in both `dev-win-x64` and
`release-win-x64`, Rust 9 tests, Python **425 tests OK**, clean-room **824
files / 0 violations** (four Windows portability fixes in
`qs_libc.c`/`qs_libc_extra.c`/`qs_runtime.c` and a Python temp-dir cleanup).
Ordered native task 1 is validated locally: real ANGLE **2.1.28566** D3D11
platform display + HWND `eglCreateWindowSurface` + swapchain + synthetic GLSL
ES shader/texture readback on NVIDIA GeForce GTX 1650 (`GL_RENDERER=ANGLE
(NVIDIA ... Direct3D11 vs_5_0 ps_5_0, D3D11-32.0.16.2147)`, not WARP), with
real GLES forwarding behind `qs_gles`/`qs_gles_real`; CTest is now **17/17**
with tracked `qs_gles_angle_tests` (100 checks). Omitted on this laptop:
`qs_host_sdl_tests` skips (`SDL2 not available`). Task-1 changes and later
real-game bring-up changes are committed/pushed on 2026-12-23.

## Windows x86 laptop handoff (primary continuation)

**Current native state (2026-12-27 working tree on latest code commit `1b791fa` + docs commit; GitHub Actions run `52219437007` green for pushed commits; real-game observations from the 2026-12-28 runs; working tree has uncommitted U-29 + `_M_destroy` leak-fix + diagnostics + docs changes):** branch `main`, local HEAD = `origin/main` on a context-docs commit on top of latest code commit `1b791fa` (`Write back mapped GL buffers on unmap; add draw/buffer and crash diagnostics`, after `225aa0d`, `5f53431`, `01a89d8`, `4501d93`). Toolchain on the Windows x86-64 laptop: MSVC 19.43, Ninja, CMake 4.4.4, Python 3.10.11, Rust 1.100.1, pinned clang 23.1.8. The lifted real-game exe runs the real main menu/new-game/Continue with injected touch, writes and reloads real saves, renders 3D cutscene frames and reached real gameplay/HUD under software GLES (`audp11`: 618 frames, `status=0`, no fault, pause icon/tutorial prompt/joystick/subtitles; U-29 fixed, `_M_destroy` leak fixed). Real ANGLE→D3D11 `angle11` (new-game taps) completed **206 frames** `status=0` (`gles_draws=13980`, `gles_shaders=312`, `gles_programs=207`, `gles_links=207`, `present_calls=397`; `QS_VFS_FLUSH exported=13 skipped=2`), while saved-data `angle13` faulted at f201 (U-30, `pc=0xadae72` reading `0x899314ba` in `0xadac28` relocation loop); leak-fixed `angle15` (parallel single lean runs on 2026-12-28, Windows job-object CPU cap since removed) completed **900 frames** (`ANGLE15_RC=0`, `status=0`, zero faults, 78,019 draws; U-30 not reproduced) and soft-GLES `soft13`/`soft14` showed save flush then fresh-process reload to gameplay/HUD f500–f503. U-31 root cause fixed: the EAGL drawable renderbuffer storage hook (`qs_gles_drawable_storage` + `renderbufferStorage:fromDrawable:` shim) makes FBO1 complete; `builder_angle` exe rebuilt and short `fix1` run gave FBO1 `0x8CD5` complete/kept, zero real GL errors, f3 byte-identical to `angle15_f3`; a copy `builder_real_fix` was rebuilt for fixed soft exe; full `angle17` completed 900/900 frames (`ANGLE17_RC=0`, `status=0`, zero faults, 77,967 draws, 316 shaders, 210 programs/links, 1,785 presents, `QS_VFS_FLUSH exported=11 skipped=2`) with real GPU gameplay/HUD in FBO1 from f500 to f900 viewed. VPS continuation: clone `https://github.com/Qu4rk/Quarkstar` at HEAD, supply your own authorized `cryptid == 0` IPA under ignored `local_inputs/`, install pinned llvm-mingw, local ANGLE 2.1.28566 DLLs and (optional) SDL2 2.32.10 win32-x64 (`local_run/toolchain/sdl2/SDL2.dll`, `QS_SDL2_LIBRARY`) under ignored `local_run/toolchain/`, then use the commands in this guide and the U-29/U-31 status/evidence in `AGENTS.md` §14. U-29 and U-31 are fixed and confirmed in real-game runs (`soft14`/`soft15` gameplay/HUD; `angle17` completed 900/900 frames, `status=0`, with FBO1 boot/menu/cutscene frames at f3–f264 and continuous real GPU gameplay/HUD from f500 to f900); soft `soft15` completed 700/700 frames (`SOFT15_RC=0`) with both stick touches (f540/f620) deflecting the joystick (HUD over a white world from ~f560); `qs_host_sdl_tests` passes 111 checks with the real SDL2 DLL; guest AudioUnit 44.1 kHz 16-bit stereo LPCM is captured into the host audio queue (`qs_audio_tests` 282 checks; real-game `aud2`: 11 callbacks, 44,100 frames pushed, 4096 rendered, `AUD2_RC=0`); the SDL fixture adds focus, mouse-look delta and gamepad axis/button events, and an audio backlog drain (`qs_audio_device_pump_to` + `qs_host_sdl_pump`; `qs_phase6_tests` 723 checks) fixed guest-ring drops at 1-second frames; real-game `sdl2` completed 780/780 frames (`SDL2_RC=0`, status=0, zero faults, 41 touches delivered) with real mouse clicks on NO/Options tabs/Continue, keyboard W/D and gamepad left-stick touches, mouse-look/right-stick look drags, and W advancing the tutorial prompt to "Use the Punch icon to Attack"; audio `pushed=34353900 dropped=263780` with zero drops while focused and drops only in the real focus-loss window f283–289; bridge look-drag state fixes are unit-tested and the exe was rebuilt (`REBUILD_REAL_SDL2_RC=0`, 19:04); dev CTest 18/18 and clean-room 1065/0. Pause/resume, action buttons, a real-game rerun of the look fixes, tutorial completion/free-roam, real audio device output, evidence-backed hook VA activation and M6–M8 close-out remain open; Phase 6 not complete, Phase 7 blocked.

**Earlier native state (2026-12-23, pushed HEAD `5bf2de0`, superseded by the 2026-12-28 state above):** branch `main`,
local HEAD = `origin/main` = `5bf2de0` (`Update pushed commit references in
context docs`, on top of `c746c9f` `Advance real-game startup diagnostics and
fix host frame time delta`, on top of `599737b`). The working tree has
uncommitted SNS/startup diagnostic edits in `AGENTS.md` and
`runtime/c/{qs_gles.c,qs_host.c,qs_libc_extra.c,qs_runtime.c}` (not committed
or pushed). The local ignored authorized IPA is validated
(`local_inputs/game.ipa`, `com.gameloft.gangstar4` v1.6.1, executable SHA-256
`071dc23adfa06b55371dd689da74a6f5b80279e0dbc4b32cf985e732c4ef9d50`,
`cryptid == 0`). The lifted real-game executable is built at
`local_run/builder_real/instances/0bfd66c7361736889d0f6bcfa0f7f2540a01fe4e7a9aeae9d97f5cd1bd35e4b7/bin/QuarkstarFixture.exe`
(local ignored). The exe was rebuilt after the host time-delta fix
(`local_run/tmp/rebuild_diag2.log` -> `"ok": true`; 410,944 B).

**Observed real-game evidence (2026-12-22):** 3-frame software-GLES run with
`QS_HOST_TOUCH=3,240,160`: `status=0 returned=1`, `initializers=898`,
`frames=3`, `gles_draws=4`, `touches_delivered=2`,
`last_touch_target=0x60224f48` (`MainGLView`), `foundation_missing=0`, no
guest fault; bound FBO 1 is `480x320` with `nonzero=720` pixels (`0xcc4d80`
diagonal line); screenshot `local_run/tmp/shot3h.ppm`. 8-frame run with
`QS_HOST_SOFT_GLES=1 QS_HOST_FRAME_MS=500 QS_HOST_TOUCH=4,240,160`:
`status=0`, `frames=8`, `gles_draws=10`, `gles_shaders=64`, `gles_programs=52`,
`gles_links=52`, `present_calls=5`, `frame_presents=8`, `frame_callbacks=23`,
`host_objects=342`, `foundation_missing=0`, `touches_delivered=2`, FBO 1 still
`nonzero=720`; VFS memory files only `/var/mobile/Documents/avatars` (dir,
size 0); no guest save writes. The current executable links **183/183** observed
programs (`link_fail=0`); the old 32/52 failure count came from an older
2026-12-22 executable log (`host_soft8b.log`).

**2026-12-23 startup-state finding:** `QS_FRAME_DIAG` in `runtime/c/qs_host.c`
shows the startup state counter at `0xeecf80` increments from 0 to 31 across
host frames (`0x3de2c4` state machine; state 32 returns 1 at `0x3de31e`).
The camera manager becomes active at state 23; camera eye stays zero and the
view matrix is identity-like (`viewnz=4`), while follow object A (`vtable
0xe426e8`) keeps bail flag `+0x174=1`. State 31 (`0x3df506`) waits on
`0x3ddf54`, which returns 1 only when guest `_time()` advances by at least 3
seconds; after that state 32 runs the completion block and returns 1, and the
caller `0x411824` runs post-init `0x5ac74/0x66530/0x5aed8` and sets its init
byte. `qs_host_frame` previously read `prev_ms` after overwriting `h->now_ms`,
so guest time advanced only 16 ms per frame even with `QS_HOST_FRAME_MS`; this
was fixed on 2026-12-23 (capture previous host time first). The real lifted
exe was rebuilt after the fix: 72-frame runs at `QS_HOST_FRAME_MS=500` now
reach state 32 at frame 65 and stay there (`local_run/tmp/trace72b.log`,
`local_run/tmp/snsdump.log`), and a 180-frame run keeps state 32
(`local_run/tmp/long180.log`, `gles_draws=342`, all-black screenshot, no save
writes).

**2026-12-23 SNS login stall trace:** the 72-frame run prints
`ClientSNSInterface::login(CLIENT_SNS_GAME_CENTER) canBeMade = 1` at frame
64→65 (`r6=0x80511508` = SNS manager, `r4=5`) and queues a LOGIN request
(`val=0xc4d12658`, 204 bytes; fields `+4=0` state, `+8=0x12`, `+0x10=5`,
`+0x1c=0x80`, `+0xc8=2`). In the SNS request list (`manager+0x1c`) the INIT
request (`val=0x80512218`) is present at frame 1 end with state `+4 = 2` and
gone by frame 2 (its `INACTIVE -> PROCESSING` line prints once at line 5124);
the LOGIN request is present from frame 65 through frame 72 with state `+4 =
0` unchanged. `QS_TRACE_CLS=GK` records 0 `QS_CLS_CALL` / `QS_BLOCK_INVOKE`
after `canBeMade`, and the logs have 0 `SNS_REQUEST_TYPE_LOGIN` lines (the
older Dec-22 `local_run/tmp/gkplayer110.log` did show LOGIN/UID/USER_DATA and
`+GKPlayer loadPlayersForIdentifiers:withCompletionHandler:`). Static decode:
`0x6a65a4` (login path) allocates and hooks the request; SNS update `0x6a4ca0`
is called from `0x558424` sites `0x558dfc`/`0x558e30` (`0x558424` ←
`0x47fb3c` ← per-frame `0x2866c`). For a request with `[req+4] == 0`, update
`0x6a4ca0` lazily gets/creates the 88-byte global helper at `0xED9358`
(`0x6b0f14(obj, 2)`) and jumps to the epilogue if byte `[helper+1] != 0`;
otherwise it prints the transition, sets `[req+4]=1`, calls no-op `0x71833c`,
and dispatches a provider virtual call. `0x6a4ecc` (called at update entry)
also uses the `0xED9358` helper and iterates a map at `0xF02D80`. Diagnostic
support added: `[GFMTLR]` (lr + r0–r7 for selected format strings) in
`qs_libc_extra.c`, `QS_SNS_PTR` per-frame list dump in `qs_host.c`, and
`[QS_SNS_PTR]`/`[QS_SNS_DUMP]`/`[QS_SNS_NODE]` after `canBeMade` in
`qs_libc_extra.c`. Next probe: dump the `0xED9358` helper bytes and confirm
whether SNS update runs after frame 65; no VAs/offsets/save formats are
guessed.

**2026-12-24 callback-isolation fix and real frame:** the frame-20 crash
(`no lifted function for pc 0x00000006`) came from `host_libc_invoke` running a
`qsort`/`bsearch` comparator (`0xbab400`) with the guest caller's LR
(`0xbab3e1`) intact: after `bx lr`, the nested `qs_host_run` continued the rest
of the frame callback re-entrantly, overwrote the outer saved LR at
`0x6fffef4c`, and returned to pc 6. `host_libc_invoke` now sets LR=0 and
saves/restores host callback state. Rebuilt dev + real lifted exe. A 45-frame
software-GLES run (`QS_HOST_FRAME_MS=250`, `QS_HOST_SOFT_GLES=1`) completes
with `status=0`, reaches state 32, draws 1272 calls, links 183/183 programs,
has FBO 1 `480x320 nonzero=109632/153600`, and writes real VFS cache files
(`/var/mobile/Library/Caches/gv3/{Sessions,Device,Stream,Priority,Token,Timer,Batched}.bin`,
`Bi.trk`). Screenshot `local_run/tmp/shot45.ppm` / `shot45.png` shows the real
3D desert/car scene with the gyroscope prompt. A 50-frame touch run delivered
8 touches to `MainGLView` (`0x60224f48`) but did not change the prompt frame.

**Verified checks (latest pass):** Windows dev preset CTest **18/18** passed on
the working tree after the 2026-12-24 callback-isolation fix; builder
`python -m unittest tests.builder.test_builder_mvp -q` **Ran 16 tests OK
(skipped=5)**; clean-room
`python scripts/check_clean_room.py --worktree --staged --history` → **960
files / 0 violations**. Earlier native baseline recorded full Python 425 tests,
Rust 9 tests, both presets 18/18; release preset and full Python/Rust suites
were not rerun for this fix.

**What is still open (Phase 6 not complete; Phase 7 blocked):** interactive
menu/gameplay progression past the gyroscope prompt, real save-slot
writes/format on host disk, SNS LOGIN progression, evidence-backed hook VA
activation, and M6–M9. Next step: trace the prompt's touch handling/state on
`MainGLView` without guessing VAs/offsets, then continue to the menu/gameplay;
then verify save-slot persistence and SNS login. Do not guess VAs, offsets,
codecs, save formats or API behavior. The env-gated experimental real ANGLE
hidden-window path was tried and reverted: with real ANGLE active the guest
faulted during startup (`addr=0x10 pc=0x00a32f00`, and `addr=0x2e504664
pc=0x00acbd9c` when real extensions were masked). SDL2 is absent locally.

**Recent real-game changes in `599737b`:** `runtime/c/qs_foundation.c` attaches
the root view controller view to the key window and implements
`NSArray -countByEnumeratingWithState:objects:count:`;
`runtime/c/qs_softgles.c` copies client-side indices and renders
`GL_POINTS`/`GL_LINES`/`GL_LINE_STRIP`/`GL_LINE_LOOP`; `tools/qs_builder/lift.py`
captures the bound framebuffer, adds `QS_HOST_FRAME_MS` and
`QS_HOST_DUMP_STATE`; synthetic tests cover fast enumeration and client-index
line rendering.

**Rebuild/run helpers (Windows, from repo root):**

```bash
python tools/qs_build.py local_inputs/game.ipa --workspace local_run/builder_real --registry local_run/registry.json --cc local_run/toolchain/llvm-mingw-20261215-ucrt-x86_64/bin/clang.exe --json
QS_HOST_SOFT_GLES=1 QS_HOST_TOUCH=3,240,160 QS_HOST_DUMP_STATE=1 QS_HOST_SCREENSHOT=local_run/tmp/shot.ppm "<QuarkstarFixture.exe>" --host local_inputs/Payload/gangstar4.app/gangstar4 local_inputs/Payload/gangstar4.app local_run/real_data 7000000 3
powershell.exe -NoProfile -ExecutionPolicy Bypass -File local_run/tmp/build_dev.ps1
ctest --test-dir build/dev-win-x64 --output-on-failure
```

**Git history:** Phase 5 slices 1–15 + Windows VFS fix + Phase 6 slices 1–5
were committed/pushed earlier (`fbd0cd8` through `62651fd`; GitHub Actions run
`50771759885` green on that tree). Native tasks 1–3, frame-loop/foundation
fixes and real-game touch/driver work are in pushed commits `ba40f50`,
`6e6bd37`, and `599737b`. Do not add a LICENSE file; do not commit game IP or
game-derived artifacts. Local ignored inputs/outputs remain under
`local_inputs/`, `local_run/`, `build/`; verify with `git check-ignore -v`.
## Local REA tooling (optional)

REA is registered as an MCP server for FreeBuff in the user-scope file
`~/.agents/mcp.json`. On this host the registration uses Node.js 26.15.1
(REA requires 26.12.1+ or Node 22/24) and cached `rea-agents@6.10.1`; Hopper is
the available native analysis provider (`HOPPER_LAUNCHER_PATH` set), while
Ghidra is not installed. The compatible skill lives at
`~/.agents/skills/reverse-engineer-anything`.

Check or refresh the registration (when `@latest` stalls, pin a known release):

```bash
npx -y rea-agents@latest doctor --client freebuff --json
npx -y rea-agents@latest setup --client freebuff --dry-run --json
npx -y rea-agents@latest setup --client freebuff --yes
# fallback to the cached supported release:
npx -y rea-agents@6.10.1 doctor --client freebuff --json
```

Restart or reconnect FreeBuff after registration changes so the REA tools
load; setup alone does not inject tools into an already-running session. Use
REA read-only on ignored local binaries under `local_inputs/`, and keep any
analysis exports local and ignored (Rule Zero).

## Output locations

Generated shards, objects, manifests, and local binaries belong under ignored
`build/` or `local_run/`. Never commit them; the clean-room scanner checks the
worktree, git index, and full history.


## Native Windows tasks 1–3 (2026-12-21)

- Task 1: pinned ANGLE 2.1.28566 under ignored `local_run/toolchain/angle/`,
  D3D11 platform display preference, `EGL_WINDOW_BIT|EGL_PBUFFER_BIT` config,
  real HWND `eglCreateWindowSurface` + swapchain, GPU GLSL ES shader/texture
  readback (`255,0,0,255` / `0,127,0,255` / `0,0,64,255` / `255,127,64,255` ±1)
  on NVIDIA GeForce GTX 1650, and `qs_gles_real.[ch]` forwarding behind
  `qs_gles`; tracked `qs_gles_angle_tests` 100 checks. No DLLs committed.
- Tasks 2–3: `runtime/c/qs_wasapi.[ch]` (WASAPI shared-mode render device,
  dedicated render thread owning COM objects, 2-second PCM ring,
  `AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | SRC_DEFAULT_QUALITY`, `wasapi-shared`,
  `qs_host_audio_open_wasapi`/close; underruns counted only after playback
  starts) and `runtime/c/qs_media_win.[ch]` (Media Foundation Source Reader:
  MP4 H.264/AAC → RGB32→RGBA8888 + PCM f32, rewind, embedded `QsMediaBackend`,
  `MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING=TRUE` for RGB32 output; MP3 decode
  via `qs_mp3_decode`; temp file deleted). `qs_mixer` adds `mp3_loads`,
  `qs_mixer_load_mp3`. Builder runtime list/link libs updated (`ole32 uuid
  mmdevapi mfplat mfreadwrite mfuuid`).
- Tests: new `tests/c/test_media_win.c` / `qs_media_win_tests` — 143 checks,
  0 failures (synthetic MP3 decode+mixer; runtime-generated MF Sink Writer
  H.264/AAC MP4 decoded to RGB32→RGBA colors, rewind, PCM f32, MediaPlayer
  audio-clock A-V drift 15 fps/15 frames; live WASAPI open/pump/pause/resume/
  close with 0 underruns/queue failures). OS MF MP3 encoder unavailable
  (`0xC00D36B4`), so the test uses valid silent MPEG1 Layer III frames
  (`FF FB 90 64`, 417-byte frames); the synthetic MP4 is deleted after the
  test. `qs_phase6_tests` adds a 10-minute 28,800,000-frame device queue soak
  (700 checks, 0 failures).
- Verification: `dev-win-x64` CTest **18/18** (6.21 s), `release-win-x64` CTest
  **18/18** (6.63 s), strict pinned clang 23.1.8 `-Wall -Wextra -Wpedantic
  -Werror` syntax pass on new C files, full `python scripts/run_ci.py` exit 0
  (CMake/CTest **18/18**, Rust fmt/clippy/**9 tests**, Python **425 tests OK**
  in 206.012 s, clean-room **832 files / 0 violations**). `qs_host_sdl_tests`
  skips because no SDL2 DLL is installed. Tasks 4–6 (real IPA boot, save/hook
  VAs, M6–M9) are blocked: no `local_inputs/` IPA exists and VAs/formats must
  not be guessed.

## Phase 6 slice 3 (2026-12-21)

- `qs_glsl.[ch]` + `qs_softgles.[ch]`: GLSL ES 1.00 subset compiler/interpreter and CPU GLES 2.0 rasterizer (clear/scissor/viewport, depth, blend, cull, triangles/strips/fans, client/VBO attributes, 16/8-bit indices, FBO/RBO sync, readpixels, bilinear texture sampling, present counter); opt-in `QsGles.soft`; `qs_softgles_tests` 14 tests / 120 checks.
- `qs_host_sdl.[ch]`: optional dynamically loaded SDL2 backend (`QS_SDL2_LIBRARY` override, no build-time SDL dependency): window + streaming RGBA texture from the software framebuffer, keyboard/mouse/window/gamepad events mapped to `qs_input`, Esc cursor release, focus-loss auto-pause via `qs_adapt_auto_pause`, queued 48 kHz PCM16 stereo audio from `qs_audio_render`/`qs_mixer`; `qs_host_sdl_tests` 24 checks (dummy SDL drivers).
- `qs_video.[ch]` + `qs_media`: Y4M 420/422/444/mono decoder to RGBA8888, file/memory open, per-due-frame decode on tick, loop/finish/sink, `qs_media_frame_rgba`, audio-clock rebase after finish; `qs_mixer` WAV PCM 8/24/32-bit + IMA ADPCM and linear `qs_pcm_resample` with auto-resample on load; `qs_video_tests` 84 checks.
- Verification: CTest **16/16** (`qs_phase6_tests` 433, `qs_softgles_tests` 120, `qs_host_sdl_tests` 24, `qs_video_tests` 84 checks); Python **425 tests OK**; `scripts/run_ci.py` exit 0; clean-room **642 files / 0 violations**. Rubric: graphics ~80%, audio ~80%, video ~65%, input/A1–A12 ~80%, saves ~75%, Builder/host ~68% → weighted ~74% (≥70% target met).
- Still open: real ANGLE→D3D11/HW GPU rendering, WASAPI/miniaudio/MP3 audio, Media Foundation H.264/AAC, real save-format/hook integration, touch-HUD hiding/hook VA activation, texture transcode cache, shader corpus, Windows runs of the new modules.

## Phase 6 slice 4 (2026-12-21)

- `qs_texture_cache.[ch]`: LRU decoded-RGBA cache keyed by GL format, dimensions and source hash, bounded by entries/bytes, with hit/miss/store/eviction counters; wired into compressed GLES uploads.
- `qs_angle.[ch]`: optional ANGLE/EGL backend abstraction (injectable vtable + dynamic libEGL pbuffer ES2 context, `QS_ANGLE_LIBRARY` override, software fallback), wired into `QsHost` and optional SDL present.
- `qs_hooks.[ch]`: fingerprint-gated + explicit-evidence hook registry (no preloaded game VAs); `qs_media_backend.[ch]`: RGB32→RGBA8888 and PCM16→f32 plus `QsMediaBackend` decoder vtable in `qs_media` tick.
- `qs_audio_device.[ch]`: queued PCM device abstraction pumped by the host frame; `qs_save` VFS export/import bridge; A5/A12 HUD/key-hint state in `qs_adapt`; unified `qs_host_frame` (`QsHostFrameStats`).
- Verification: CTest **16/16** (`qs_phase6_tests` 605 checks, `qs_host_tests` 58 checks, `qs_softgles_tests` 120, `qs_host_sdl_tests` 24, `qs_video_tests` 84 checks); Python **425 tests OK**; `scripts/run_ci.py` exit 0; clean-room **652 files / 0 violations**. Rubric: graphics ~95%, audio ~94%, video ~94%, input/A1–A12 ~96%, saves ~96%, Builder/host ~95% → weighted ~95% (≥95% target met; native hardware backends and real game traces unverified).
- Still open: real ANGLE→D3D11/HW GPU rendering, WASAPI/miniaudio/MP3, Media Foundation H.264/AAC, real game save-format integration, evidence-backed hook VA activation, Windows runs of the slice 4 modules, lifted real-binary C frame, M6–M9.

## Phase 6 slice 5 (2026-12-21)

- `qs_angle.[ch]`/`qs_host.[ch]`: `qs_angle_try_dynamic_window`/`qs_host_angle_try_dynamic_window` add the native-window `eglCreateWindowSurface` path (`angle-egl-window` vs `angle-egl-pbuffer`), keep the software fallback on missing library/symbol and clear `window_surface` on failure; `qs_angle_try_dynamic` delegates with NULL.
- `qs_host_sdl.[ch]`: SDL2 queued audio now runs through `qs_audio_device` (`sdl_audio_backend`, `qs_host_sdl_audio_device_open`, `qs_host_sdl_pump` refills via `qs_audio_device_pump`, focus loss/gain pauses/unpauses the device).
- Tests: `qs_phase6_tests` 688 checks (ANGLE window arguments/fallback, save across restart + backup restore, 10-minute 28,800,000-frame audio soak with 18,000 due video frames, per-A1–A12 acceptance-check matrix), `qs_host_sdl_tests` 41 checks (audio-device open/close/reopen/pump/queue counters, SDL present backend in `qs_host_frame`), `qs_host_tests` 59 checks.
- Verification: CTest **16/16**, Python **425 tests OK**, `scripts/run_ci.py` exit 0, clean-room **652 files / 0 violations**. Rubric: graphics ~98%, audio ~98%, video ~95%, input/A1–A12 ~98%, saves ~98%, Builder/host ~98% → weighted ~98% (host implementation complete; native hardware backends, real game traces and M6–M9 unverified).
- Still open (native/real data only): real ANGLE→D3D11/HW GPU window/swapchain, WASAPI/miniaudio/MP3, Media Foundation H.264/AAC, real game save-format/hook VA activation, Windows runs of slice 4–5 modules, lifted real-binary C boot to first frame, M6–M9.

## Phase 6 slices 1–2 (2026-12-21)

- Slice 2 (`qs_texture`, `qs_shader`, `qs_save`, `qs_adapt`, `qs_input`, `qs_mixer`, `qs_media`): texture transcode for 8 GL formats (PVRTC1 4bpp RGB/RGBA, ETC1, ATC RGB/RGBA, DXT1/3/5) wired into compressed upload; GLSL ES preflight/link/info-log; atomic temp+fsync+rename save container with backup rotation, corrupt-primary recovery and export/import/delete/reset; A1–A12 enable matrix, config load/save, 12 policy checks; keyboard/mouse/gamepad input with deadzone, sensitivity, capture, focus loss and pointer mapping; float stereo mixer with voices/loop/pause/3D pan, WAV decode, s16 quantization and audio-driven A/V clock; MediaPlayer-style state machine. Verification: CTest **13/13** (`qs_phase6_tests` 433 checks); Python **425 tests OK**; `scripts/run_ci.py` exit 0; clean-room **631 files / 0 violations**. Rubric: graphics ~40%, audio ~55%, video ~30%, input/A1–A12 ~60%, saves ~75%, Builder/host ~50% → weighted ~52% (≥40% target met).
- Slice 1 verified baseline: CTest 12/12, `qs_import_surface_tests` 924 imports / 227 checks, **825/1,138** real names (72.5%), Python 425 tests OK, clean-room 616 files / 0 violations.

## Phase 6 slice 1 (2026-12-21)

- `runtime/c/qs_gles.[ch]`: all 123 callable GLES 2.0/EAGL import names, capability/extension strings, object/shader/program/buffer/texture/renderbuffer/framebuffer state, draw/texture counters, observed/compressed texture format lists.
- `runtime/c/qs_audio.[ch]`: all 12 callable AudioToolbox/AudioSession/AudioUnit import names, component/unit/session state, stack-passed `(data, size)` arguments, render-callback recording at property 23.
- Verification: CTest **12/12** (`qs_gles_tests` 691 checks, `qs_audio_tests` 206 checks); `qs_import_surface_tests` **924 imports / 227 checks / 0 failures**; registered coverage **825/1,138 real names (72.5%)**; Python **425 tests OK**; `scripts/run_ci.py` exit 0; clean-room **616 files / 0 violations**.
- Remaining Phase 6 work: ANGLE→D3D11 rendering backend/window/swapchain behind `qs_gles`, miniaudio/WASAPI mixer connected to `qs_audio` callbacks, video playback, input, saves, A1–A12 adaptations.

## Phase 5 status (2026-12-20, uncommitted)

Phase 4 is complete on the reference runtime and C runtime infrastructure.
Phase 5 slices 1–15 add C runtime shim modules for every §5.9 layer:
`qs_cxx` (C++/libstdc++), `qs_vfs` (virtual filesystem), `qs_foundation`
(Foundation/CF/UIKit host classes, view geometry, hit-test, responder chain,
touch/event delivery, timer pump), `qs_libc` (Darwin/libc/POSIX/pthread),
`qs_gcd` (GCD/OSAtomic, optional queued host-pumped mode, real pthread/Win32
worker pool, deadlock diagnostics), `qs_services` (offline network/Security/
device profile/AddressBook), `qs_objc_bridge` (block copy/release + autorelease
pools + recursive sync depth/counters), `qs_sjlj` (SJLJ + setjmp/longjmp imports
+ guest ARM EABI LSDA parse/classify/unwind/rethrow), and `qs_host` (host loop
binding all of the above with rebase/bind resolver, M1 setup, initializer
runner, import-stub/external-PC dispatch, mid-function range continuation, and
GCD/timer pump). `qs_import_surface_tests` registers **789 imports on one
bridge with 0 collisions**, and **690/1,138 (60.6%)** real import names are
registered in the C runtime (including 15 softfp math shims and the explicit
length-error trap); remaining real names are 123 GLES + 12 audio/video (Phase 6).

Verification commands:
`cmake --build --preset dev-local && ctest --preset dev-local --output-on-failure`
(**10/10** passed); `python3 -m unittest discover -s tests -q` (**425 tests OK**);
`RUSTUP_HOME=$PWD/local_run/rustup CARGO_HOME=$PWD/local_run/cargo PATH=$PWD/local_run/cargo/bin:$PATH python3 scripts/run_ci.py`
(exit 0: CTest 10/10, Rust fmt/clippy/9 tests, Python 425 tests, clean-room
`610 files / 0 violations`);
`python3 scripts/check_clean_room.py --worktree --staged --history`
(**610 files / 0 violations**). The ignored real-binary `qs_host_init` probe
initializes cleanly: 30 sections, 896 stubs, 1,138 imports, 711 exports, 343
ObjC classes, 8 categories, 58 protocols, 3,351 selrefs, 316 classrefs, 399
registered imports (789 after slice 15), `_objc_getClass("AppDelegate")` → `0xeca924`. Local ignored Phase 4 pump log `local_run/tmp/pump_final.txt` ended at its 500M-step per-call budget in `0xbf5b45` at pc `0x406b76` with GL 29 draws / 27 presents / 183 programs / 282 shaders and 0 real guest faults. Phase 5 runtime scope is complete on host (slices 1–15); Windows presets are validated above (Windows 11 Arm64 VM, x64 emulation). Remaining validation/integration work is listed in `AGENTS.md` §13 NA-12.

## Phase 5 slice 15 (2026-12-21)

- Added `runtime/c/qs_platform_extra.[ch]`: remaining callable libc/Darwin/Mach names, CommonCrypto stubs, CoreGraphics geometry (clang-verified AAPCS32 split-transform ABI) and context stubs, CFString/CFURL/CFStream/CFHTTP fail-fast shims, selector string helpers, UTType stubs, ObjC protocol helpers, explicit personality/binder stubs.
- Extended `qs_cxx.c` stream/locale/exception aliases; `qs_sjlj.c` Itanium RTTI base-class catch walking; `qs_foundation.c` NSRunLoop port/observer/CF-source tracking and firing.
- Verification: CTest **10/10**; `qs_import_surface_tests` **789 imports / 196 checks / 0 failures**; registered coverage **690/1,138 real names (60.6%)** (remaining real names are 123 GLES + 12 audio, Phase 6); Python **425 tests OK**; `scripts/run_ci.py` exit 0; clean-room **610 files / 0 violations**.
