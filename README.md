<p align="center">
  <img src="./assets/readme/brand/hero.webp" width="100%" alt="Quarkstar — clean-room recompilation for Gangstar Vegas v1.6.1">
</p>

**Quarkstar is a clean-room project to bring the iOS release of Gangstar Vegas v1.6.1 to Windows 10 and 11 on x64.** The Builder is designed to turn your own compatible IPA into a native Windows executable on your PC. All compilation and asset extraction happen locally.

<p align="center">
  <a href="#progress"><strong>Progress</strong></a> &nbsp;·&nbsp;
  <a href="#how-it-works">How it works</a> &nbsp;·&nbsp;
  <a href="#run-the-checks">Checks</a> &nbsp;·&nbsp;
  <a href="#project-docs">Docs</a>
</p>

## Progress

> [!NOTE]
> **In development.** There is no playable release yet. Phase 6 host implementation is complete (~98% by rubric) and native Windows x64 ANGLE/WASAPI/Media Foundation tasks 1–3 are validated locally. The lifted real-game C build boots 8 frames with no fault, delivers touch to its GL view, and writes a 720-pixel line into its render target. Diagnostic work found that startup waits about 3 s in state 31 on guest `_time()`; a host frame time-delta bug was fixed so guest time advances with `QS_HOST_FRAME_MS` (dev CTest 18/18 after the fix; the real lifted exe rebuild after the fix and state-32 post-init run are still pending). Current exe links 183/183 programs; the earlier 32/52 failure count was stale. Real game logos/menu/gameplay, real saves, hook activation and M6–M9 are still open; Phase 7 has not started.

| Milestone | Observed result |
| :--- | :--- |
| Instruction decode | **4,694,959 Thumb/Thumb-2 instructions** and **2,941 aligned ARM words** decoded with zero failures |
| Reference boot | The original `main` and **898 / 898 static initializers** returned; the lifted real-game C executable boots **8 frames** with `status=0` and no guest fault |
| Reference rendering | Real assets loaded and the Python reference GL loop reached **29 draws and 27 presents**; the lifted software-GLES run writes **720 pixels** (a line draw) into bound FBO 1 and touch reaches `MainGLView` |
| C runtime and tooling | Latest local Windows check: **18 / 18 dev CTest suites**, builder Python **11 passed / 5 skipped**, clean-room **908 files / 0 violations**; earlier baseline recorded **425 Python tests** and **9 Rust tests** |

The earlier Windows test run covered Phase 5 on a Windows 11 Arm64 VM using x64 emulation. Current native state, open Phase 6 gates and resume commands are in the [native x64 handoff](docs/dev/BUILD.md#windows-x86-laptop-handoff-primary-continuation) and the [engineering ledger](AGENTS.md). The last recorded green GitHub Actions run is [run 50771759885](https://github.com/Qu4rk/Quarkstar/actions/runs/50771759885) on an earlier tree; commit `c746c9f` (2026-12-23 follow-up on top of `599737b`) is the latest pushed code commit.

## How it works

<p align="center">
  <img src="./assets/readme/architecture.svg" width="100%" alt="The Builder verifies your IPA, lifts the ARM code to C11, and compiles the native Windows executable locally.">
</p>

1. **Verify and unpack.** The Builder checks the bundle ID, version, thin ARMv7 executable, and fingerprint, then extracts assets locally from the IPA.
2. **Lift to C11.** The lifter translates ARMv7 and Thumb code into C11. An original runtime provides the guest memory model and the platform services the lifted code calls.
3. **Build for Windows.** The toolchain compiles the C11 shards and links them with the runtime to produce a local `QuarkstarGame.exe`. The planned PC host uses SDL for input, ANGLE with Direct3D 11 for graphics, and native Windows audio and media backends.

### Clean-room rules

Use your own authorized, unencrypted v1.6.1 IPA with a supported executable fingerprint. The Builder requires `cryptid == 0` and rejects encrypted or unknown builds. Quarkstar distributes zero game code or game assets. Tests use synthetic fixtures, and real input, extracted assets, and generated builds stay in ignored local directories.

## Run the checks

You’ll need Git, Python 3.10+, CMake 3.20+, a C11 compiler, and stable Rust with `rustfmt` and `clippy`. The [build guide](docs/dev/BUILD.md#prerequisites) lists platform-specific requirements.

```bash
git clone https://github.com/Qu4rk/Quarkstar.git
cd Quarkstar
python3 scripts/run_ci.py
```

The CI runner builds the C runtime, runs the C, Python, and Rust tests, and scans for game-derived files. These checks use synthetic fixtures and run without an IPA.

## Project docs

- [Engineering ledger](AGENTS.md) records milestones, evidence, and outstanding work.
- [Architecture decisions](docs/ADR/) cover the lifter, Builder, runtime, and PC adaptations.
- [Phase 1 findings](docs/PHASE1_FINDINGS.md) and the [stub registry](docs/STUB_REGISTRY.md) document the compatibility surface.
- [Clean-room policy](docs/dev/CLEAN_ROOM.md) explains how inputs, generated outputs, and release packages are kept separate.

*Quarkstar is an independent project. It is not affiliated with or endorsed by Gameloft.*
