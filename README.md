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
> **In development.** There is no playable release yet. Phase 6 host implementation is complete (~98% by rubric) and native Windows x64 ANGLE/WASAPI/Media Foundation tasks 1–3 are validated locally. The lifted real-game C build runs the real main menu with injected touch, dismisses the first-run gyro dialog, starts a new game, writes real save files, reloads saved data on a Continue run, plays the 3D intro cutscene, and reaches the second loading spinner under software GLES. The real ANGLE→D3D11 GPU path (`angle11`) ran 206 frames (`status=0`, no crash, 13,980 draws, 207/207 linked programs) after the GL buffer map/unmap writeback fix. The soft-GLES saved-data run currently faults at frame 262 on a zeroed `__ZSt4cout` host cell (U-29, open). Real gameplay/HUD, save round-trip across restart, evidence-backed hook VA activation and M6–M9 are still open; Phase 7 has not started. Dev CTest is 18/18, builder pytest 17 passed, clean-room 1051 files / 0 violations.

| Milestone | Observed result |
| :--- | :--- |
| Instruction decode | **4,694,959 Thumb/Thumb-2 instructions** and **2,941 aligned ARM words** decoded with zero failures |
| Reference boot | The original `main` and **898 / 898 static initializers** returned; the lifted real-game C executable boots with `status=0` and no fault, dismisses the first-run gyro dialog with injected touch, shows the real main menu, starts new-game and Continue flows, writes and reloads real save files, plays the 3D intro cutscene, and reaches a second loading spinner under software GLES. Soft-GLES saved-data run `audp10` faults at frame 262 on a zeroed `std::cout` host cell (U-29); real ANGLE→D3D11 run `angle11` completed **206 frames** (`status=0`, no crash) |
| Reference rendering | Real assets loaded and the Python reference GL loop reached **29 draws and 27 presents**; the lifted software-GLES build renders menu/3D cutscene frames (FBO dumps), and the real ANGLE→D3D11 GPU build (`angle11`) reports **13,980 draws, 397 presents, 207 programs linked** with GPU framebuffer readback; the GL map/unmap writeback fix removed the former f203 crash |
| C runtime and tooling | Latest local Windows check (2026-12-28): **18 / 18 dev CTest suites**, builder pytest **17 passed** (pinned clang on PATH), clean-room **1051 files / 0 violations**; earlier baseline recorded **425 Python tests** and **9 Rust tests** |

The earlier Windows test run covered Phase 5 on a Windows 11 Arm64 VM using x64 emulation. Current native state, open Phase 6 gates and VPS resume commands are in the [native x64 handoff](docs/dev/BUILD.md#windows-x86-laptop-handoff-primary-continuation) and the [engineering ledger](AGENTS.md). The last recorded green GitHub Actions run is [run 52219437007](https://github.com/Qu4rk/Quarkstar/actions/runs/52219437007) on the latest code commit `1b791fa` (a context docs commit follows on top; `225aa0d` + `1b791fa` fixed the GL buffer map/unmap writeback and added diagnostics; earlier `5f53431`/`01a89d8`/`4501d93` advanced real-game bring-up).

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
