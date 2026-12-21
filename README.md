<p align="center">
  <img src="./assets/readme/brand/hero.webp" width="100%" alt="Quarkstar — clean-room ARMv7 to x64 recompilation. Your own Gangstar Vegas v1.6.1 IPA, lifted locally to C11 and built natively for Windows. Phase 4 complete; Phase 5 runtime complete; Phase 6 slices 1–5 complete on host (~98% by rubric; host implementation complete; native backends unverified): CTest 16/16; 4,694,959 Thumb instructions decoded with 0 failures, 898 of 898 static initializers returning, 29 draws / 27 presents observed in the reference GL loop, 924 C runtime shim imports registered (825/1,138 real names; remaining are data symbols and ObjC refs), software GLES/GLSL renderer, optional SDL2 host backend, Y4M video/MediaPlayer integration, GLES/audio state shims, and texture/shader/save/adaptation/input/mixer/media modules with synthetic tests.">
</p>

<p align="center">
  <strong>Clean-room native PC compatibility/recompilation for Gangstar Vegas v1.6.1</strong><br>
  Local-only Builder · Windows 10/11 x64 target · no game code or assets distributed
</p>

---

Quarkstar is a clean-room compatibility and recompilation project for **Gangstar Vegas v1.6.1** (`com.gameloft.gangstar4`, thin ARMv7 iOS). Players bring their own authorized, unencrypted (`cryptid == 0`) IPA. The local Builder validates it, lifts the guest ARMv7/Thumb code to C11, compiles it with a bundled open-source toolchain, and links a native Windows x64 runtime — all on the player's own PC. Nothing game-derived is uploaded, committed, or redistributed.

> **Project status — Phase 4 complete; Phase 5 runtime and shim scope complete on host; Phase 6 slices 1–5 complete on host (2026-12-21, ~98% by rubric; host-side implementation complete; native ANGLE/D3D11, WASAPI/miniaudio, Media Foundation, real game traces/hook VAs and M6–M8 remain unverified); Windows x64 presets passed CTest 10/10 on the Windows 11 Arm64 VM under x64 emulation — a pre-Phase-6/Phase-5 historical result, not native x86-64 and not the Phase 6 modules.** The reference runtime executes the original `main`, all 898 static initializers, real `.g4` asset loading, and a GL frame loop. The C runtime now contains the loader, 4 GiB guest arena, dyld fixups, SJLJ manager, heap, ObjC metadata/message bridge, dispatcher, initializer runner, C shim modules for every Phase 5 §5.9 layer (C++/libstdc++, VFS, Foundation/CF/UIKit, libc/Darwin/POSIX, GCD/OSAtomic, offline services/Security, ObjC blocks, and SJLJ/setjmp/longjmp imports), Phase 6 slice 1 GLES 2.0/EAGL (123 names) and AudioToolbox/AudioSession/AudioUnit (12 names) state shims, slice 2 texture transcode (`qs_texture`), shader preflight/link (`qs_shader`), save manager (`qs_save`), A1–A12 adaptations (`qs_adapt`), input (`qs_input`), mixer/A-V clock (`qs_mixer`) and MediaPlayer state machine (`qs_media`), slice 3 software GLES 2.0 rasterizer + GLSL ES subset interpreter (`qs_glsl`, `qs_softgles`), optional dynamically loaded SDL2 window/input/audio backend (`qs_host_sdl`), Y4M video decoder (`qs_video`) integrated with `qs_media`, WAV PCM8/24/32 + IMA ADPCM and resampling (`qs_mixer`); slice 4 adds an LRU decoded-texture cache (`qs_texture_cache`), optional ANGLE/EGL backend abstraction with dynamic libEGL pbuffer context (`qs_angle`), verified-fingerprint/evidence hook registry (`qs_hooks`, no preloaded VAs), media decoder backend vtable and RGB32/PCM16 conversions (`qs_media_backend`), queued audio-device abstraction (`qs_audio_device`), save↔VFS export/import, A5/A12 HUD state, and a unified `qs_host_frame` pump; slice 5 adds the ANGLE native-window surface path (`qs_angle_try_dynamic_window`/`qs_host_angle_try_dynamic_window`) and routes SDL2 queued audio through `qs_audio_device`; and a `qs_host` loop that binds them all (with UIKit responder/touch/timer support, queued GCD host pumping + deadlock diagnostics, a real GCD worker pool, NSRunLoop timer/source tracking, LSDA parse/classify + guest SJLJ unwind, mid-function lifted resume, and softfp math shims). **Phase 6 status (slices 1–5 complete on host, ~98% by rubric: graphics ~98%, audio ~98%, video ~95%, input/A1–A12 ~98%, saves ~98%, Builder/host integration ~98%; host implementation complete; native hardware backends, real game traces and real hook VAs remain unverified):** C runtime bridge registers 924 import names (825 of 1,138 real names); the remaining real names are data symbols and ObjC classes resolved by host binding. **Next:** real ANGLE→D3D11/HW GPU rendering on Windows hardware, WASAPI/miniaudio/MP3 audio, Media Foundation H.264/AAC decode, real save-format and evidence-backed hook activation, Windows runs of the slice 4–5 modules, and M6–M9 bring-up. The Phase 5 + Phase 6 tree is **committed and pushed** to `main` (HEAD `62651fd`; **GitHub Actions run `50771759885` green** after six Linux-portability fixes; the earlier green run `50629990850` was the Phase 4 tree `cdf5c49`). The earlier Windows VM CTest 10/10 pass was pre-Phase-6 (789 imports / 196 checks) under x64 emulation; **native x86-64 validation of the Phase 6 modules remains open**. Primary continuation moves to the Windows x86 laptop — exact git state, prerequisites, commands and ordered native tasks in `AGENTS.md` §11 "Windows x86 laptop handoff" and `docs/dev/BUILD.md` §"Windows x86 laptop handoff". There is no playable release yet.

## What is verified today

| Area | Evidence |
| --- | --- |
| Thumb / Thumb-2 decode | **4,694,959 / 4,694,959** local instruction lines decoded — 0 failures |
| ARM cluster decode | **2,941 / 2,941** aligned ARM words decoded — 0 failures |
| Static initializers | All **898 / 898** `__mod_init_func` entries return in section order under the reference executor; the counted C dispatch runner hits 898 / 898 |
| Reference runtime | Original `main` returns cleanly; real Voxarch2 `.g4` archives open; guest LZ4 decompresses asset data; GL loop reaches **29 draws / 27 presents / 183 programs / 282 shaders** with **0 real guest faults** (last pump replay ended at its 500M-step per-call budget) |
| C runtime | Sparse page-backed 4 GiB guest arena, thin/fat ARMv7 Mach-O loader, dyld bind/rebase fixups, SJLJ context manager, reusing/growing guest heap, ObjC metadata parser + `msgSend` bridge, VA dispatcher, initializer runner, Phase 5 shim modules, Phase 6 slices 1–5 GLES/audio state shims, software GLES/GLSL renderer, SDL2 host backend, Y4M video, texture/texture-cache/shader/save/adaptation/hook/input/mixer/video/media/audio-device/ANGLE modules (incl. native-window surface path) and unified host frame, registering **924 imports** with 0 collisions (**825 / 1,138** real import names, 72.5%) and a `qs_host` loop binding every layer (real-binary `qs_host_init` probe: 30 sections, 896 stubs, 1,138 imports, 343 ObjC classes, `_objc_getClass("AppDelegate")` → `0xeca924`); Builder lifted-shard host-loop E2E test passes |
| CI | **425** Python tests · **9** Rust tests · CTest **16 / 16** on macOS (runtime, loader, exec, VFS, Foundation, libc, GCD, services, import-surface integration, host loop, GLES, audio, Phase 6, software GLES/GLSL, SDL host, video/WAV) · clean-room scan **0 violations** |

All committed tests use synthetic fixtures only. Real-binary checks run locally against the player's own ignored inputs.

## How it works

<p align="center">
  <img src="./assets/readme/architecture.svg" width="100%" alt="Quarkstar pipeline: 01 Verify your unencrypted thin ARMv7 IPA and fingerprint; 02 lift code locally to C11 shards and unpack assets locally; 03 compile shards and link the runtime into a local QuarkstarGame.exe; 04 run on Windows x64 with a 4 GiB guest arena, ObjC, SJLJ, GLES, and PC adaptations. Rule Zero: no game code, assets, or lifted output is ever committed or uploaded.">
</p>

1. **Verify** — checks the archive, bundle ID/version, thin ARMv7 slice, `cryptid == 0`, and executable fingerprint. Unknown builds and FairPlay-encrypted inputs are rejected, never decrypted or bypassed.
2. **Unpack & analyze** — reads Voxarch2 `.g4` assets and builds the function/import manifest locally under an ignored workspace.
3. **Lift & build** — emits Thumb/Thumb-2/ARM semantics as portable C11 shards using an explicit `QsCpu` and `GuestAddr32` model, compiles shards in parallel with cache/resume, and links the original runtime and shims into `QuarkstarGame.exe`.
4. **Run** — the generated executable stays on the player's machine. The planned host stack is ANGLE → Direct3D 11, miniaudio + Media Foundation, SDL input, and the A1–A12 PC adaptation policy (see [ADR-0004](docs/ADR/ADR-0004-graphics-audio-host-stack.md) and [ADR-0005](docs/ADR/ADR-0005-pc-adaptation-policy.md)).

## Run the checks

```bash
git clone https://github.com/Qu4rk/Quarkstar.git
cd Quarkstar

python3 -m unittest discover -s tests -q
python3 scripts/run_ci.py
```

`scripts/run_ci.py` mirrors GitHub Actions: CMake configure/build + CTest, Rust `fmt` / `clippy` / `test`, the full Python suite, and the clean-room scan over worktree, index, and history.

**Prerequisites:** CMake 3.20+, a C11 compiler, Python 3.10+ (standard library only), and Rust stable with `rustfmt` and `clippy`. See [docs/dev/BUILD.md](docs/dev/BUILD.md) for local and Windows presets.

## Clean-room by design

Quarkstar follows **Rule Zero**:

- Tracked files contain only original source, tests, documentation, and synthetic fixtures.
- `scripts/check_clean_room.py` rejects game inputs (IPA, Mach-O, `.g4`, `Voxarch2` archives), compiled binaries, generated lift output, logs, captures, and game assets across the worktree, staged index, git history, and release artifacts.
- The IPA, extracted bundle, real manifests, replay snapshots, and generated C stay under ignored `local_inputs/`, `local_run/`, and `build/`.
- Raster visuals are limited to a narrowly scoped, reviewed brand-asset directory (`assets/readme/brand/`) containing original Quarkstar project art and its README renders — not game assets. See [docs/dev/CLEAN_ROOM.md](docs/dev/CLEAN_ROOM.md).
- No DRM circumvention: only an authorized, already-unencrypted `cryptid == 0` input is supported.

## Status & roadmap

| Phase | State | Focus |
| --- | --- | --- |
| 0 — Hygiene & triage | Complete | Clean-room gate, scanner, IPA/Mach-O triage |
| 1 — Reverse engineering | Complete | Boot seam, 1,138 imports classified, hazard census, Voxarch2 census, A1–A12 hook candidates |
| 2 — ADRs & decisive spikes | Complete | ADR-0001…0006 accepted; ABI, lifter, SJLJ, ANGLE/PVRTC, toolchain, audio/video spikes passed |
| 3 — Build & Builder tooling | Complete | CMake/Cargo workspace, CLI tools, Builder backend MVP, synthetic E2E, CI |
| 4 — Lifter, loader & bring-up | Complete | Full Thumb/Thumb-2/ARM-cluster decode, reference runtime M1–M5 evidence, C runtime loader/ObjC/SJLJ/heap/dispatch/initializer layers |
| 5 — Runtime & platform shims | Complete on host (2026-12-21) | C shim modules for all §5.9 layers (789 registered imports; 690/1,138 real names at Phase 5 close; Phase 6 slice 1 adds the 135 GLES/audio names for 924 total / 825 of 1,138 real names) + `qs_host` loop, UIKit responder/touch/timers, queued GCD host pump/deadlock diagnostics, real GCD worker pool, NSRunLoop port/source tracking, Itanium RTTI catch base-class walking, LSDA/SJLJ unwind, mid-function lifted resume, softfp math, CG/CF/CFNetwork/CommonCrypto stubs, Builder lifted-shard host E2E; Windows presets passed CTest 10/10 on the Windows 11 Arm64 VM under x64 emulation (pre-Phase-6/Phase-5 historical, not native x86-64 and not the Phase 6 modules); native x86-64 hardware validation remains open (GitHub Actions green on the pushed tree, run `50771759885`) — see `AGENTS.md` §11 Windows x86 laptop handoff |
| 6 — Graphics, audio, input, saves | Complete on host (slices 1–5, ~98% by rubric; host implementation complete; native backends unverified) | GLES 2.0/EAGL (123 names) and AudioToolbox/AudioSession/AudioUnit (12 names) state shims; texture transcode (PVRTC1/ETC1/ATC/DXT) + LRU texture cache; shader preflight/link/corpus; save manager (atomic temp+fsync+rename, rotation, backups, VFS export/import); A1–A12 adaptation policy/config/checks + A5/A12 HUD/key-hint state + verified-fingerprint hook registry; PC input bindings/capture/focus; float mixer/WAV (PCM8/16/24/32/float/IMA ADPCM)/resample/A-V clock + queued audio-device abstraction; MediaPlayer + Y4M video + decoder backend vtable and RGB32/PCM16 conversion; software GLES 2.0 rasterizer + GLSL ES subset interpreter; optional SDL2 window/input/audio backend; optional ANGLE/EGL backend abstraction with dynamic libEGL pbuffer context and native-window surface path; SDL2 queued audio routed through `qs_audio_device`; unified `qs_host_frame` pump; CTest 16/16 (`qs_phase6_tests` 688, `qs_host_tests` 59, `qs_softgles_tests` 120, `qs_host_sdl_tests` 41, `qs_video_tests` 84 checks); next: native ANGLE → D3D11/HW GPU, WASAPI/miniaudio/MP3, Media Foundation H.264/AAC, real save/hook activation, lifted real-binary C frame, M6–M9 bring-up |
| 7–9 — Verification, enhancements, packaging | Planned | Differential corpus, parity matrix, soak, post-parity options, signed Windows Builder package |

## Documentation

- [AGENTS.md](AGENTS.md) — master plan, locked decisions, verified evidence, and living progress ledger
- [Architecture Decision Records](docs/ADR/) — lifter architecture, AOT Builder, ABI/guest memory/exceptions, graphics/audio, PC adaptation, testing oracles
- [Phase 1 findings](docs/PHASE1_FINDINGS.md) — boot seam, import classification, middleware/feature census
- [Stub registry](docs/STUB_REGISTRY.md) — import categories, ownership, and implementation status
- [Build & local CI](docs/dev/BUILD.md) — prerequisites, presets, command reference, and the Windows x86 laptop handoff (exact clone/CI/preset commands and ordered native tasks)
- [Windows x86 handoff](AGENTS.md) — §11 entry with exact git state, prerequisites, expected baseline (CTest 16/16, Python 425, Rust 9, clean-room 652/0) and Rule Zero local paths
- [Clean-room scanner](docs/dev/CLEAN_ROOM.md) — policy, brand-asset exception, and usage

<p align="center">
  <sub>Quarkstar is an independent clean-room project. It is not affiliated with or endorsed by Gameloft.</sub>
</p>
