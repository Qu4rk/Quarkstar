# ADR-0002 — Local AOT Builder: Stack, Job Model & Toolchain Bundling

- **Status:** Proposed (Phase 2, NA-09 slice 4) — Spike 5 (clean Windows VM) pending
- **Date:** 2026-12-18
- **Deciders:** build-mode agent (OpenCode)
- **Relates to:** D-002 (local AOT builder), D-008 (builder stack candidate), U-16

## Context

The Builder turns the player's own compatible IPA into a local `QuarkstarGame.exe`
— offline, on the player's machine, never uploading game-derived data (D-002).
This ADR fixes the stack, job model, and bundled toolchain. The toolchain decision
cannot be fully *locked* until Spike 5 runs on a clean Windows VM with no dev
tools; until then D-008 stays a candidate and the leading options are recorded.

## Decision

### 1. Stack (candidate, D-008)

Tauri (Rust backend + system WebView2) + React/TypeScript frontend, offline-only,
no telemetry, bundled fonts. Rationale: Rust backend shares the job engine with the
CLI tools; WebView2 is present on Windows 10/11. Electron rejected (footprint);
native WinUI3/WPF is the fallback if the Tauri spike fails.

### 2. Job model (per §5.14)

Stages with real progress only: verify copy → unpack assets (bytes) → analyze +
fingerprint (functions) → lift C shards (functions done/total) → compile shards
(jobs/total, workers) → link/verify exe → finish. No fabricated percentages/ETA.
Cancel-safe; resume on restart via a cache key = executable fingerprint + builder/
lifter/toolchain version + shard hash.

### 3. Toolchain bundling (leading vs alternative)

| Option | Verdict |
|---|---|
| LLVM/Clang + LLD + MinGW-w64-compatible sysroot | **Leading candidate** — open source, self-contained, no user dev tools; license notices + pinned reproducible build required |
| Zig-bundled `cc`/linker + libc | Alternative — single drop-in, permissive; verify Windows ABI compatibility with the prebuilt runtime libs |
| Require user-installed VS Build Tools | Fallback/dev only |
| Server-side compilation | Rejected (would upload game-derived code) |

The prebuilt runtime/shims/host libraries must be ABI-compatible with the bundled
toolchain's CRT, so the runtime and toolchain are version-locked together.

### 4. Security & local layout

- Rust zip parsing with zip-slip/symlink/size-bomb defenses; argument-array
  subprocess calls (no shell interpolation); canonical output paths; no elevation;
  no network.
- `%LOCALAPPDATA%/Quarkstar/instances/<fingerprint>/` for extracted bundle/assets/
  generated C/objects/logs/exe; durable saves separately under
  `.../saves/<profile>/`.
- Fingerprint registry gates which builds are supported (D-010).

## Consequences

- **Not yet locked:** D-008 and the toolchain choice stay provisional until Spike 5
  proves a clean-VM (no dev tools) compile→link→launch of a synthetic shard.
- License review (LLVM/LLD, sysroot, ANGLE, SDL, decoders) is a hard prerequisite
  for packaging (§5.13).

## Verification

Spike 5 (blocked on this macOS host — needs a clean Windows 10/11 VM) must show:
bundled toolchain compiles generated C shards + prebuilt runtime into a standalone
exe offline, with no dev tools installed.
