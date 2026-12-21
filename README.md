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
> **In development.** There is no playable release yet. Phase 6 host implementation is complete. Native Windows x64 graphics, audio, and video validation and the first frame from the lifted C build are still ahead.

| Milestone | Observed result |
| :--- | :--- |
| Instruction decode | **4,694,959 Thumb/Thumb-2 instructions** and **2,941 aligned ARM words** decoded with zero failures |
| Reference boot | The original `main` and **898 / 898 static initializers** returned |
| Reference rendering | Real assets loaded and the GL loop reached **29 draws and 27 presents** |
| C runtime and tooling | **16 / 16 CTest suites**, **425 Python tests**, and **9 Rust tests** passed in the Phase 6 host baseline |

The earlier Windows test run covered Phase 5 on a Windows 11 Arm64 VM using x64 emulation. Follow the [native x64 validation handoff](docs/dev/BUILD.md#windows-x86-laptop-handoff-primary-continuation) or view the [passing Phase 6 GitHub Actions run](https://github.com/Qu4rk/Quarkstar/actions/runs/50771759885).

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
