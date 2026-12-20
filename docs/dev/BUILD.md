# Build & Local CI

Quarkstar builds strict-FP C runtime code with CMake and the Rust tooling with
Cargo. All tests use synthetic fixtures only (Rule Zero, `AGENTS.md` §0).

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
`local_run/tmp/pump_u26fix.txt`, ignored harness saved a snapshot). A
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
- Full Python tests: `python3 -m unittest discover -s tests -q` → **421 tests, 0
  failures** (2026-12-20). CTest: **3/3** (`qs_runtime_tests`, `qs_loader_tests`,
  `qs_exec_tests`).
- Full local CI with project-local Rust:
  `RUSTUP_HOME=$PWD/local_run/rustup CARGO_HOME=$PWD/local_run/cargo PATH=$PWD/local_run/cargo/bin:$PATH python3 scripts/run_ci.py`
  → CMake/CTest (3/3), Rust fmt/clippy/tests (9), Python 421 tests, and clean-room
  scan all pass. Clean-room scan: 333 files / 0 violations.
- Phase 4 is complete (2026-12-20); the reference pump replay was still running at
  300M+ steps with GL 29/27/183/282 and no fault at handoff. Next (Phase 5):
  port the reached C++/libstdc++/Foundation/UIKit import shims into the C runtime
  and run the built lifted executable to `main`/initializers/first frame;
  continue ARM-mode NEON shift/two-register-misc/DSP decode as reached. See
  `AGENTS.md` §11 and §14.

## Windows presets and bundled toolchain

`CMakePresets.json` defines `dev-win-x64` and `release-win-x64` (Ninja) for
Windows hosts. The player-side compiler/linker/sysroot is the pinned
`llvm-mingw-20261215-ucrt-x86_64` toolchain from ADR-0002; building the presets
natively on Windows and the final clean-VM acceptance remain release gates
(see `AGENTS.md` §14 U-20 and §5.13).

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


## Phase 4 status (2026-12-20)

Phase 4 is complete on the reference runtime and C runtime infrastructure.
Verification commands: `cmake --build --preset dev-local && ctest --preset dev-local`
(3/3: `qs_runtime_tests`, `qs_loader_tests`, `qs_exec_tests`);
`python3 -m unittest discover -s tests -q` (421 tests OK);
`RUSTUP_HOME=$PWD/local_run/rustup CARGO_HOME=$PWD/local_run/cargo PATH=$PWD/local_run/cargo/bin:$PATH python3 scripts/run_ci.py` (exit 0);
`python3 scripts/check_clean_room.py --worktree --staged --history`
(333 files / 0 violations). Local ignored pump log `local_run/tmp/pump_final.txt`
shows GL 29 draws / 27 presents / 183 programs / 282 shaders (300M+ steps,
0 faults; background PID 99461 still running at handoff).
