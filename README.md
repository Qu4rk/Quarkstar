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
> **In development (updated 2026-12-31).** Phase 6 host implementation is complete (~98% by rubric); native Windows x64 ANGLE->D3D11, WASAPI and Media Foundation tasks 1-3 are validated locally. The optimized lifted real-game C build (`builder_real_fix2`, 175,254,016 B) runs real ANGLE->D3D11 GPU frames through boot, menu, 3D cutscene and gameplay: mouse settings screens, keyboard/mouse/gamepad movement, look and punch, Esc/Start pause menu and mouse-click resume, a 1200 s simulated-time audio soak with zero dropped frames, and in run `live25` (8918 frames, clean exit `LIVE25_RC=0`, 11 VFS files exported, save `profile0.gs4` 12,520 -> 12,536 B) multi-touch slots, pause long-press resume, MAIN MENU -> CONTINUE save reload, the car tutorial and the mission chase "BUSTING THROUGH / Vera" (11 RESTART attempts; best ~30 m from the target; mission not completed). Runs `live1` (800 frames), `live2` (1200), `live3` (1500), `live4` (1200), `reload2` (530, reload of `live4` saves) and `live25` form the current evidence set; completed runs exited `status=0` with zero faults, `compile_fail=0` and all textures decoded. Milestones M0-M8 are complete (M8: 2026-12-31 exit-criteria review — character, camera, vehicle driving and world streaming observed in `live1`-`live4` and `live25`); **Phase 6 exit criteria are met** (shaders compile with `compile_fail=0`, executed textures decode, mouse/keyboard/gamepad control path, 10-minute audio soak clean, saves roundtrip across restarts, A1-A12 checks where implemented, builder builds and launches the playable exe). **M9** (mission start-to-finish + mission checkpoint save) is a Phase 7 gate and is in progress: save reload, mission start, failure and restart loops are observed; mission finish and post-mission checkpoint save are not. Phase 7 is not started. Not Phase 6 exit gates: audible real-device output in lifted runs (the soak used the null-drain sink; native WASAPI shared playback was validated separately), physical gamepad hardware (gamepad input path exercised through host gamepad state), and A1-A12 guest-VA hooks (not implemented). Earlier evidence: software-GLES gameplay/HUD, saved-data reload, `angle17` 900-frame fixed-ANGLE run, U-29/U-30/U-31 fixes and real save writes. The Phase 6 changes are committed locally (2026-12-31, on top of `origin/main` `e7998db`); the push to GitHub was rejected with a 403 permission error for the stored account `GenQu4rk`, so the commit is not yet on `origin/main`.

| Milestone | Observed result |
| :--- | :--- |
| Instruction decode | **4,694,959 Thumb/Thumb-2 instructions** and **2,941 aligned ARM words** decoded with zero failures |
| Reference boot | The original `main` and **898 / 898 static initializers** returned; the lifted real-game C executable boots with `status=0` and no fault, dismisses the first-run gyro dialog with injected touch, shows the real main menu, starts new-game and Continue flows, writes and reloads real save files, plays the 3D intro cutscene, and reaches a second loading spinner under software GLES. Soft-GLES saved-data run `audp11` passed frame 262 and reached real gameplay/HUD through frame 618 with no fault (U-29 fixed); fresh-process `soft14` reloaded the `soft13` saves and reached gameplay/HUD at frames 500–503; real ANGLE→D3D11 runs: `angle11` 206 frames (`status=0`), `angle13` faulted at frame 201 (U-30), and leak-fixed `angle15` completed **900 frames** (`status=0`, zero faults, 78,019 draws; U-30 not reproduced), U-31 root cause fixed (EAGL drawable renderbuffer storage; `fix1` FBO1 complete/kept, f3 identical to old default readback); fixed-ANGLE `angle17` completed **900 frames** (`status=0`, zero faults, 77,967 draws, 210/210 linked programs) with real GPU gameplay/HUD in FBO1 from f500 to f900; soft `soft15` completed 700 frames (`SOFT15_RC=0`) with joystick deflection at f540/f620; SDL `sdl2` completed **780 frames** (`SDL2_RC=0`, status=0, zero faults, 41 touches delivered) with real mouse clicks (NO/Options tabs/Continue), keyboard W/D and gamepad left-stick touches, mouse-look/right-stick look drags and tutorial prompt progress ("Use the Stick to walk" → "Use the Punch icon to Attack") |
| Reference rendering | Real assets loaded and the Python reference GL loop reached **29 draws and 27 presents**; the lifted software-GLES build renders the menu, 3D cutscene and gameplay/HUD (software world overexposed to white from ~f560), and the real ANGLE→D3D11 GPU build reports **13,980 draws, 397 presents, 207 programs linked** in `angle11` and **77,967 draws, 1,785 presents, 210/210 linked programs** with visible real GPU gameplay/HUD (480x320 FBO1, f500–f900) in `angle17`; the GL map/unmap writeback fix removed the former f203 crash |
| C runtime and tooling | Latest local Windows check (2026-12-29): **18 / 18 dev CTest suites** (with real SDL2 DLL; `qs_phase6_tests` 723 checks, `qs_audio_tests` 282, `qs_host_sdl_tests` 111, `qs_host_tests` 97), builder pytest **17 passed** (pinned clang on PATH), clean-room **1065 files / 0 violations** (worktree+staged+history scan); earlier baseline recorded **425 Python tests** and **9 Rust tests** |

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

- [Quarkstar 1.0 roadmap](docs/dev/ROADMAP_TO_1_0.md) defines remaining work and release gates.
- [Engineering ledger](AGENTS.md) records milestones, evidence, and outstanding work.
- [Architecture decisions](docs/ADR/) cover the lifter, Builder, runtime, and PC adaptations.
- [Phase 1 findings](docs/PHASE1_FINDINGS.md) and the [stub registry](docs/STUB_REGISTRY.md) document the compatibility surface.
- [Clean-room policy](docs/dev/CLEAN_ROOM.md) explains how inputs, generated outputs, and release packages are kept separate.

*Quarkstar is an independent project. It is not affiliated with or endorsed by Gameloft.*
