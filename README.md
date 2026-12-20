<p align="center">
  <img src="./assets/readme/brand/hero.webp" width="100%" alt="Quarkstar — clean-room ARMv7 to x64 recompilation. Your own Gangstar Vegas v1.6.1 IPA, lifted locally to C11 and built natively for Windows. Phase 4 complete: 4,694,959 Thumb instructions decoded with 0 failures, 898 of 898 static initializers returning, and 29 draws / 27 presents observed in the reference GL loop.">
</p>

<p align="center">
  <strong>Clean-room native PC compatibility/recompilation for Gangstar Vegas v1.6.1</strong><br>
  Local-only Builder · Windows 10/11 x64 target · no game code or assets distributed
</p>

---

Quarkstar is a clean-room compatibility and recompilation project for **Gangstar Vegas v1.6.1** (`com.gameloft.gangstar4`, thin ARMv7 iOS). Players bring their own authorized, unencrypted (`cryptid == 0`) IPA. The local Builder validates it, lifts the guest ARMv7/Thumb code to C11, compiles it with a bundled open-source toolchain, and links a native Windows x64 runtime — all on the player's own PC. Nothing game-derived is uploaded, committed, or redistributed.

> **Project status — Phase 4 complete.** The reference runtime executes the original `main`, all 898 static initializers, real `.g4` asset loading, and a GL frame loop. The C runtime now contains the loader, 4 GiB guest arena, dyld fixups, SJLJ manager, heap, ObjC metadata/message bridge, dispatcher, and initializer runner. **Phase 5 is next:** port the remaining C++/libstdc++/Foundation/UIKit import surface into the C runtime and bring up the lifted executable. There is no playable release yet.

## What is verified today

| Area | Evidence |
| --- | --- |
| Thumb / Thumb-2 decode | **4,694,959 / 4,694,959** local instruction lines decoded — 0 failures |
| ARM cluster decode | **2,941 / 2,941** aligned ARM words decoded — 0 failures |
| Static initializers | All **898 / 898** `__mod_init_func` entries return in section order under the reference executor; the counted C dispatch runner hits 898 / 898 |
| Reference runtime | Original `main` returns cleanly; real Voxarch2 `.g4` archives open; guest LZ4 decompresses asset data; GL loop reaches **29 draws / 27 presents / 183 programs / 282 shaders** with **0 real guest faults** (last pump replay ended at its 500M-step per-call budget) |
| C runtime | Sparse page-backed 4 GiB guest arena, thin/fat ARMv7 Mach-O loader, dyld bind/rebase fixups, SJLJ context manager, reusing/growing guest heap, ObjC metadata parser + `msgSend` bridge, VA dispatcher, initializer runner |
| CI | **423** Python tests · **9** Rust tests · CTest **3 / 3** (`qs_runtime_tests`, `qs_loader_tests`, `qs_exec_tests`) · clean-room scan **0 violations** |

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
| 5 — Runtime & platform shims | Next | Full reached C++/libstdc++/Foundation/UIKit surface in the C runtime; lifted real-binary bring-up |
| 6 — Graphics, audio, input, saves | Planned | ANGLE → D3D11, texture transcode, miniaudio/Media Foundation, SDL input, A1–A12 adaptations |
| 7–9 — Verification, enhancements, packaging | Planned | Differential corpus, parity matrix, soak, post-parity options, signed Windows Builder package |

## Documentation

- [AGENTS.md](AGENTS.md) — master plan, locked decisions, verified evidence, and living progress ledger
- [Architecture Decision Records](docs/ADR/) — lifter architecture, AOT Builder, ABI/guest memory/exceptions, graphics/audio, PC adaptation, testing oracles
- [Phase 1 findings](docs/PHASE1_FINDINGS.md) — boot seam, import classification, middleware/feature census
- [Stub registry](docs/STUB_REGISTRY.md) — import categories, ownership, and implementation status
- [Build & local CI](docs/dev/BUILD.md) — prerequisites, presets, command reference
- [Clean-room scanner](docs/dev/CLEAN_ROOM.md) — policy, brand-asset exception, and usage

<p align="center">
  <sub>Quarkstar is an independent clean-room project. It is not affiliated with or endorsed by Gameloft.</sub>
</p>
