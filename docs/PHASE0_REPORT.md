# Phase 0 Report — Hygiene, Clean-Room Boundary & IPA Triage

**Date:** 2026-12-18
**Milestone:** M0
**Decision:** **GO for Path B analysis** (local AOT clean-room recompilation)

> Commit-safe summary. This report contains only aggregate counts and metadata
> already recorded in `AGENTS.md` §4; it contains no game assets, code dumps,
> strings, or extracted binaries. The detailed local-only notes remain under
> the gitignored `local_inputs/triage/` directory.

## 1. Scope and Method

Phase 0 established the repository clean-room boundary and performed
read-only triage of the user's authorized local v1.6.1 IPA. Triage used
in-memory Python (`zipfile`, `struct`, `plistlib`) against the IPA archive and
its main Mach-O executable. No files were extracted into tracked paths.

## 2. Verified Triage Summary

| Item | Verified value |
|---|---|
| IPA SHA-256 | `165a1266fe65406fc0aca18d0a07d0937029bc0caaa51185e8c1fc9a4bf08e9a` |
| IPA size | `1,363,168,226` bytes |
| Bundle ID / version | `com.gameloft.gangstar4`, version/build `1.6.1` |
| Minimum OS / linked SDK | iOS `6.0` / SDK 8.0 |
| Device family | `[1, 2]` (iPhone/iPad) |
| Orientation | Portrait, LandscapeLeft, LandscapeRight |
| Main executable | `Payload/gangstar4.app/gangstar4`, `16,467,696` bytes |
| Binary format | Thin 32-bit Mach-O, `cputype 12` ARM, `cpusubtype 9` ARMv7 |
| FairPlay | `LC_ENCRYPTION_INFO` present; `cryptid = 0` (unencrypted) |
| Entry point | `LC_MAIN entryoff = 0xbd4fed`; `__TEXT` vmaddr `0x4000` |
| Segments | `__PAGEZERO`, `__TEXT` (`0xe38000`), `__DATA` (`0x108000`), `__LINKEDIT` (`0xcd000`) |
| Linked dylibs | 32 total (27 frameworks + 5 libraries), including `libstdc++.6` |
| Symbol table | 1,850 symbols: 1,138 undefined imports, 711 defined exports, 1 local |
| ObjC metadata | 208 classes, 2 non-lazy classes, 8 categories, 58 protocols |
| ObjC runtime imports | 28 total; includes `objc_msgSend`, `objc_msgSendSuper2`, `objc_msgSend_stret` |
| Static initializers | `__mod_init_func` = `0xe08` bytes = 898 entries |
| C++ exception model | SJLJ (`__gcc_except_tab` `0x3a390`; 9 exception imports) |
| Physics middleware | Havok embedded (571 `hk*` namespace symbols; version unknown) |
| Graphics imports | 123 `gl*` undefined imports; exact GLES version/extensions unknown |
| Threading imports | 32 `pthread*`, 8 `dispatch*` |
| Assets | 13 `.g4` archives totaling ≈2.11 GB, all starting with `Voxarch2` format 2 |
| Extension plugin | `PlugIns/TodayExtension.appex` present but out of scope |

## 3. Phase 0 Hygiene Deliverables

| Task | Result |
|---|---|
| Git repository | Initialized at workspace root on branch `main` |
| Root `.gitignore` | Ignores `local_inputs`, `local_run`, `build`, generated/caches, game/RE formats, binaries, OS/editor junk |
| Leak scanner | `scripts/check_clean_room.py` supports working tree, `--staged`, `--history`, `--release PATH`, size cap, path/extension policy, binary magic sniffing |
| Scanner self-tests | `tests/test_clean_room.py` — 8 synthetic tests (clean pass; staged binary; generated/large; renamed magic; disallowed ext/path; release dir/zip; history removed blob; empty history) |
| Pre-commit hook | `.githooks/pre-commit` runs `--staged`; enable with `git config core.hooksPath .githooks` |
| Scanner docs | `docs/dev/CLEAN_ROOM.md` |
| Local triage notes | Stored only in gitignored `local_inputs/triage/` |

## 4. Gate Results

- **Encryption hard gate:** PASS — `cryptid == 0`; no decryption/bypass implemented or needed.
- **Supported architecture:** thin ARMv7 slice verified; no arm64 path.
- **Clean-room gate:** tracked tree contains only original docs, scripts, and synthetic tests; no game data/code/assets.
- **Open risks entering Phase 1:** SJLJ exception lifting across generated frames; `libstdc++.6` ABI surface; 898 static initializer ordering; Havok FP/FTZ parity; 32-bit guest addressing; 1,138-import shim surface; no physical iOS reference device.

## 5. Decision

**GO** — proceed to Phase 1 reverse engineering and boundary mapping (NA-04 onward) with Path B, using ignored local Ghidra/REA artifacts and commit-safe findings in `docs/PHASE1_FINDINGS.md`.
