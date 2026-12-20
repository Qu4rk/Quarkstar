# Clean-Room Leak Scanner

`scripts/check_clean_room.py` enforces Rule Zero (see `AGENTS.md` §0) over the
repository and release artifacts. It checks paths, extension allowlists,
per-file size caps (default 1 MiB), binary/magic signatures, UTF-8/control
characters, symlinks, and generated/game-derived filename patterns. It never
prints file contents.

## Usage

```bash
# Scan all tracked and untracked (non-ignored) working-tree files
python3 scripts/check_clean_room.py

# Scan git index contents (pre-commit gate)
python3 scripts/check_clean_room.py --staged

# Scan every reachable blob in git history (including removed files)
python3 scripts/check_clean_room.py --history

# Scan an expanded release directory or release zip without extracting it
python3 scripts/check_clean_room.py --release dist/Quarkstar-Builder-win64.zip

# Optional per-file cap override (bytes), useful for synthetic self-tests
python3 scripts/check_clean_room.py --max-bytes 1048576
```

Exit codes: `0` = clean, `1` = one or more violations, `2` = usage/repository
error. Each violation prints `FAIL <path>: [<rule>] <detail>`.

## Pre-commit hook

The tracked hook at `.githooks/pre-commit` runs `--staged`. Enable it once per
clone:

```bash
git config core.hooksPath .githooks
```

The tracked GitHub Actions workflow (`.github/workflows/ci.yml`) runs
`scripts/run_ci.py`, which calls the scanner with `--worktree --staged
--history` (Phase 3).

## Synthetic self-tests

The tests build only hand-made synthetic fixtures in temporary directories:

```bash
python3 -m unittest discover -s tests -v
```

Covered cases include clean files passing, a synthetic Mach-O-like staged
binary failing, oversized and generated-path files failing, renamed binary
magic inside allowed extensions failing, clean/bad release zips, and a
removed prohibited blob still found by `--history`.

## Rules (summary)

- **Prohibited paths:** local/generated dirs (`local_inputs`, `local_run`,
  `build`, `out`, `dist`, `target`, `generated`, `shards`, `captures`,
  `golden`, `Payload`, `SC_Info`, caches) and bundle/project shapes
  (`*.app`, `*.appex`, `*.rep`, Ghidra `.gpr`, Xcode/CMake caches).
- **Prohibited types:** game archives and inputs (`*.g4`, `*.ipa`), compiled
  binaries/objects, archives, images/audio/video, databases, logs, generated
  lift names (`qs_fn_<hex>.c`).
- **Extension allowlist:** original source, tooling, docs, config, synthetic
  text fixture extensions, and `.svg` vector diagrams, plus a small
  extensionless basename allowlist (`LICENSE`, `Makefile`, `.gitignore`,
  `.githooks/pre-commit`).
- **Brand-asset exception:** raster images (`.png`, `.jpg`, `.jpeg`, `.webp`)
  are allowed only under `assets/readme/brand/` for original Quarkstar brand
  art and its README renders. Content magic must match the extension, files
  are capped at 2 MiB, and anything outside that directory is still rejected.
  No game screenshots, captures, textures, or extracted assets belong there.
- **Binary sniffing:** Mach-O/fat, ELF, PE, ZIP, images, PDF, SQLite, media
  containers, `Voxarch2` game archive magic, NUL bytes, invalid UTF-8, and
  control characters are rejected even if the extension looks textual.
- **Third-party binaries:** the Phase 0 scanner intentionally rejects all
  binaries. When the Builder bundles toolchain binaries in a later phase, an
  explicit reviewed manifest/allowlist must be added rather than weakening
  these defaults.
