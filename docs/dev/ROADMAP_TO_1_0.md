# Quarkstar 1.0 roadmap and implementation plan

> **Status:** Roadmap for Phase 7 through 1.0, recorded 2026-12-31. Phase 6 baseline: `2344a79246569a599d3a6647384052bdf29409aa`. `AGENTS.md` remains authoritative for rules, claims, and progress. This document governs the remaining sequence, scope, and release gates.
>
> **For agents:** Read `AGENTS.md`, especially Rule Zero, and the relevant ADRs before starting. Execute one numbered task at a time with the project's normal vertical-slice workflow. Use synthetic tests in the repository and keep all real-game artifacts local. Write file-level implementation details for each task once its inputs and interfaces are proven. Do not treat a proposed command, hook, or target as implemented.

**Goal:** Ship a complete offline Windows x64 PC edition of Gangstar Vegas v1.6.1. Players can install, build locally, play through the supported offline campaign, use desktop menus and controls, and save and return without seeing phone controls or monetization.

**Architecture:** Keep the ARMv7/Thumb-to-C11 lifter, guest ABI, local AOT Builder, C runtime, SDL, and ANGLE/D3D11. Keep a developer baseline that can check the original gameplay behavior independently of PC presentation. Build the PC input, menus, offline product rules, and settings as host features that use small, evidence-backed interfaces to the game. The Tauri Builder and the in-game PC menus are separate products.

**Tech stack:** C11, Python lifter and verification tools, SDL2, ANGLE/D3D11, Windows audio and media backends, and the planned Rust/Tauri/React Builder with the pinned local toolchain.[1][2][3]

**Spec:** See the product definition and locked decisions in [`AGENTS.md`](../../AGENTS.md) and the [PC adaptation policy](../ADR/ADR-0005-pc-adaptation-policy.md). The roadmap updates the D-009 scope without replacing the lifter, runtime, or Builder architecture.[1][4]

## Global constraints

- Support the specified Windows 10 and 11 x64 targets. Use native x64 hardware for gameplay and performance acceptance. Use clean virtual machines for install and recovery checks, not performance claims.
- Accept only the user's own authorized, already-unencrypted, fingerprint-supported ARMv7 v1.6.1 IPA. Build and extract locally. Never modify the IPA, bypass protection or entitlement checks, or ship game code, assets, captures, or generated outputs. Public tests use synthetic fixtures.[1][7]
- Keep mission scripts, world, AI, physics, and the ordinary earned economy intact. Confine changes to documented PC presentation, supported offline progression, and evidence-backed compatibility fixes. Each game integration point must have a verified fingerprint, evidence tag, test, and failure behavior. No guessed addresses, formats, or game states.[1][4]
- The keyboard and mouse path is mandatory. A physical gamepad is also tested for supported controller configurations. No player-facing touch prompts, virtual sticks, gesture-only steps, or phone-only screens on the supported path. Internal event translation is allowed if the player never sees or needs it.
- No real-money offers, ads, sign-in, analytics, premium currency flows, or online gates on supported offline routes. Use normally available local content and earned progression. Restricted or absent content is not a 1.0 promise.
- Keep the verified baseline and PC behavior independently testable. Developer diagnostics may expose the legacy interface; the public product starts in its PC configuration. Do not silently fall back to a mobile UI in a release build.

## Starting point and changes to the old plan

- Phase 6 closed in PR #2.[10] The Windows evidence covers real gameplay, vehicle handling, world streaming during the chase, and save reload. The first mission completion and its checkpoint after restart are still open. Long no-mission traversal, physical controller coverage, and audible real-device gameplay are separate checks.[1][6] The post-merge CI run passed.[11]
- `qs-run` is a scaffold.[8] `qs-diff` accepts `--manifest`, `--vectors`, and `--exe`, not the Phase 7 options shown in the old plan.[1][9] Start with the existing lifted-game runner and input files.[6] Turn the working setup into a reproducible command before growing a replay framework.
- Move **PC input, tutorial prompts, desktop menus, sane graphics options, and monetization removal** from optional or partial work into the 1.0 release gates. Keep ultrawide, advanced graphics effects, unusually high frame-rate modes, and optional extras separate from the required release scope.[1][4]
- Replace the old A1 phrase that any shipped non-consumable is treated as owned. Presence in a bundle does not establish availability. Keep content that is already usable offline; keep or relocate normal, authorized in-game unlocks. Hide paid offers. Do not fake ownership or acquire restricted content. Document the supported catalog and exclusions.[1][4]

## Proposed milestones

| Phase | Milestone | Acceptance outcome | Dependencies |
| --- | --- | --- | --- |
| 7 | M9: Repeatable campaign start | Finish the first mission, record the checkpoint, and restore its correct playable state in a new process. Establish the Windows measurement and QA baseline. | M6–M8 |
| 8A | M10: PC controls and screens | Complete the supported player loop on keyboard and mouse without touch UI. Settings, inventory, map, and other core menus behave like desktop interfaces. | M9; early UI prototypes can use fixtures |
| 8B | M11: Offline campaign beta | Play the full supported offline campaign without store, ad, account, or paid-progression interruptions. Catalog and save behavior are verified. | M9; coordinate shared menu changes with 8A |
| 8C | M12: Smooth PC presentation | Meet the approved performance target on named hardware. Ship real graphics settings that change rendering and persist. Timing and progression remain correct. | Measure in Phase 7; verify final performance with 8A/8B enabled |
| 9 | M13: Release candidate and 1.0 | Fresh-machine installation, local build, play, save, restart, repair, and update/rollback pass. Package audit shows zero game payload. | Start Builder work after 7.1; release on M10–M12 |

## Phase 7: Prove the baseline

### 7.1 Reproduce the latest Windows run

- [ ] On native Windows x64, build the merged baseline using the pinned Windows toolchain and the working recipe in `docs/dev/BUILD.md`. Save the source commit, GPU and driver, configuration, ANGLE/SDL versions, and evidence path for the run.
- [ ] Run one known-good Continue scenario. Record the expected screen, input confirmation, successful exit, and persisted profile. Keep the run and saves under ignored local paths. Distinguish a guest fault, frame cap, timeout, and successful scenario result.
- [ ] Put the working runner command and its expected outputs in `docs/dev/BUILD.md`. Keep developer overrides out of the default player launch. If the first runner needs code, extend the existing runner before replacing it. Treat `qs-run --replay` as proposed until it works.
- [ ] Add an SDL2-enabled synthetic test job to `.github/workflows/ci.yml`, or a clearly named required lane. Verify that the job fails if SDL is missing and the SDL assertions did not run. Keep the optional no-SDL developer build separate.

### 7.2 Close M9 with a mission result, not a save-size change

- [ ] Reproduce the existing car-tutorial and first-chase route on a copy of a known local save. Record the starting state and timebase. Use the existing input-file path for a repeatable route. Do not change the mission or fast-forward its state to make it pass.
- [ ] Retain evidence of mission completion, the resulting objective or checkpoint, clean exit, and save persistence. Start a fresh process and verify Continue restores the correct objective, HUD, and controls. Show what changed in player state, not just a written file or a successful exit code.
- [ ] Repeat on independent profile copies. Run a separate fresh-profile New Game through the same checkpoint to verify the result is not dependent on a developer save. If manual input and replay disagree, isolate the first repeatable divergence before expanding the verifier.

### 7.3 Capture the baseline and create the QA matrix

- [ ] Use the existing `AGENTS.md` matrix as the index. Add named real scenarios for no-mission traversal, mission progression, each vehicle class that appears in supported play, combat, focus change, resizing, settings, persistence, and recovery. Mark each `synthetic`, `local real input`, or `not run`; a tested shim does not count as an observed game outcome.[1][5]
- [ ] Verify audible gameplay, cutscene audio/video sync, and pause/resume on a real Windows audio output. Verify movement, layout prompts, disconnect, and reconnect on a physical controller. The null-drain soak is a separate synthetic-clock result, not an audible-device or wall-clock pass.[6]
- [ ] Profile a warm on-foot route, a busy drive, and a separate cold streaming route at normal game time. Record render and simulation cadence separately. Save a baseline even if it misses the proposed 60 fps target. Start with `runtime/c/qs_host.c`, `qs_exec.c`, `qs_gles.c`, and `qs_angle.c` for instrumentation. Change code only after the profile identifies where the time goes.
- [ ] Maintain a small differential test set for the failing or high-risk instruction and ABI paths. Expand it when a reproducible issue needs it. Do not delay the PC interface on a full game-level replay engine.[5][9]

## Phase 8A: Replace the phone experience with a desktop one

### 8A.1 Make actions work without visible touch controls

- [ ] Inventory every required action by context: on foot, combat, on land or water or in air where supported, tutorial, and menus. For each, record default binding, remap, release/cancel, and the test scenario. Use `runtime/c/qs_input.[ch]` for mappings and `qs_host_sdl.c` for raw input, capture, focus, and device changes. Reuse the defaults in `AGENTS.md` only where they match observed actions.[1][4]
- [ ] Prefer a verified semantic action interface for movement, look, aim, driving, and other frequent actions. Keep internal touch translation only where needed to drive the guest. Test it across aspect ratios and menu transitions. No public setting or action may require clicking an on-screen phone button.
- [ ] Hide the virtual stick and touch action overlays without removing health, minimap, objective markers, subtitles, or other readable HUD information. Replace touch tutorial instructions with the actual bound key or controller glyph. Keep focus loss, Alt-Tab, pause, and device-unplug release behavior under regression tests in `tests/c/test_host_sdl.c`.
- [ ] On a fresh profile, complete the Phase 7 path with keyboard and mouse alone. Test hold/tap combinations, vehicle steering and action together, raw mouse sensitivity, invert Y, remapping conflicts, defaults restore, and a reconnect without stuck input. Repeat the supported path with a physical controller.

### 8A.2 Build menus around desktop tasks, not touch layouts

- [ ] Prototype Start/Continue, Pause, Settings, and Inventory together using original UI art and dummy data. Verify how tab order, focus, the cursor, Back, and confirmation dialogs work before adding more screens. Start with an in-game host overlay in the SDL/ANGLE window. A second game UI framework needs a measured reason to replace it. Keep Tauri in the Builder.
- [ ] Ship Start/Continue, Pause, display/audio/control settings, profile/save management, inventory/equipment, map and mission log, and vehicle/loadout screens where the supported game exposes them. Use responsive panels, keyboard focus rings, category lists, readable text, and mouse tooltips where useful. Do not scale up the phone panels and call them complete.
- [ ] Keep the guest authoritative for inventory, mission state, equipment, and ordinary progression. PC panels read verified state and request supported actions through narrow adapters. Test empty and full inventory, blocked actions, successful equip, persistent changes, and back navigation. Never mirror game state into a separate save file or guess an object layout.
- [ ] Test at 16:9 with Windows scale at 100%, 150%, and 200%. Cover keyboard-only focus, scrolling, click targets, controller navigation where supported, and non-US keyboard input. Verify every user-facing transition returns focus and capture to the correct place.

**Desktop layout direction:** Pause has a left navigation list (Resume, Map, Inventory, Settings, Quit) and a content panel. Inventory has categories, a navigable item list, and a details/action panel. The footer shows real key bindings. The interface must remain usable with only the keyboard; no gesture or long press is required.

## Phase 8B: Remove monetization and finish offline progression

### 8B.1 Audit and remove the purchase-facing flows

- [ ] Follow D-009/A1 and ADR-0005. Use the existing A1–A12 matrix in `runtime/c/qs_adapt.[ch]` and extend its test evidence, not just its config flags. Audit every reachable title, pause, inventory, reward, and any local shop entry for purchase prompts, premium balances, ads, timers tied to mobile offers, and account/network dependencies.[1][4]
- [ ] Remove offers and dead menu destinations. Remove ad/reward and payment prompts from the offline interface. Return an explicit unsupported/offline outcome at legitimate service interfaces where needed; preserve callback completion so the UI cannot hang. Verify the supported path with the network blocked and with monitoring for attempted outbound game requests.
- [ ] Make normally available local content discoverable in the PC inventory, garage, and progression screens. Keep ordinary unlock conditions and earned rewards. Replace a paid-only panel with no entry, or an appropriate normal local activity already allowed by the game. Do not add a transaction simulator, fake receipts, fabricate premium currency, or bypass entitlement checks. If a critical route depends on a restricted item, record the blocker and resolve supported scope with the maintainer instead of altering protection or silently changing a mission.
- [ ] Check every catalog category and progression gate against the supported build locally. Assign each entry a disposition: available, normal progression, removed offer, or unsupported. Keep game-derived lists and captures out of the repository; publish only the original policy, aggregate coverage, and honest limitations.

### 8B.2 Verify the supported campaign and save lifecycle

- [ ] Complete the supported offline campaign from New Game to the ending on the default PC configuration. Maintain a mission checklist with an observed pass, checkpoint, and reload evidence for each progression gate. Cover representative side activities, failure/retry, and no-mission traversal separately. Do not use import of a completed save as campaign evidence.
- [ ] Pass 10/10 real save/restart/reload trials at different supported progression points. Verify correct restored objectives, inventory, and controls. Exercise save slots, clean quit, corrupted primary with valid backup, profile isolation, and an interrupted write using disposable data. Preserve the original save format and keep backed-up data outside regenerated instance files.[1]
- [ ] Run the complete A1–A12 acceptance matrix on the supported build, including no touch prompts, no unresolved paid dead ends, no visible ads, local-only profile behavior, and no required online session. Synthetic checks and real evidence must both pass where the feature is present.

## Phase 8C: Make performance and graphics settings measurable

### 8C.1 Lock reference hardware and budget

- [ ] Name the exact Windows x64 machine used for ANGLE hardware testing, its CPU, RAM, SSD, GPU, driver, refresh rate, and power mode. The previously tested GTX 1650 machine is the starting reference, not an advertised minimum. Add a second configuration before publishing minimum or recommended specs.[1][6]
- [ ] Proposed release target to verify after the Phase 7 baseline: default **Standard** preset at 1920×1080 output on a 60 Hz display. In each steady-play test window, require at least 58 distinct rendered gameplay frames per second on average, p95 frame interval ≤20 ms, and p99 ≤34 ms. Measure real hardware presentation at normal game time, not WARP, fixed-step debug runs, or a null-render loop. Record simulation cadence, dropped frames, and hitch count. Re-presenting an old image does not count as a rendered gameplay frame.
- [ ] Measure on-foot combat, dense driving, and streaming separately. Record load/transition times outside the active gameplay windows and still report them. Use the same route/profile and setup; for a claimed optimization, alternate comparable before/after runs at least five times per side. Record frame-time spread, limiter, errors, visual regressions, audio dropouts, and memory/handle growth. If the proposed target is unattainable, present the evidence and get an explicit target or baseline change; do not silently relax the release gate.

### 8C.2 Optimize the measured limiter and ship graphics settings

- [ ] Profile release builds first. Optimize the measured bottleneck: lifted CPU dispatch, GPU work/submission, shader setup, asset streaming/cache, or present synchronization. Use a before/after regression route. Keep guest instruction and FP behavior intact. Replace a major backend only if the measured blocker cannot be addressed within the current one.
- [ ] Preserve verified simulation cadence. First improve frame pacing, avoid stalls, and decouple presentation only where evidence shows it is safe. Test driving physics, timers, animation, input, missions, pause/resume, and audio/video sync at every supported frame-cap mode. Do not offer unsafe FPS modes or meet a 60 fps claim with duplicate frames.
- [ ] Ship resolution, windowed/borderless/fullscreen modes, VSync, safe frame-cap choices, Low/Standard/High presets, and render scale where the renderer proves it works. Confirm that render scale changes internal render targets while menus stay sharp. Each visible setting must affect its stated behavior and survive restart. Display changes need Apply/Keep/Revert with recovery after an invalid mode or a failed launch.
- [ ] Use extra GPU headroom for a higher internal render scale and better filtering or antialiasing when supported and measured. Keep the original visual style as the default. Treat ultrawide, new effects, and high-refresh modes as separate work unless verified and needed for the stated release target.

## Phase 9: Ship and verify the player workflow

### Builder experience: a desktop converter, not a web upload

Treat the Quarkstar Builder app as a required part of 1.0. Players download the Windows x64 app from Quarkstar's GitHub Releases. They drag in or choose their own authorized, supported v1.6.1 IPA. The Builder validates it and recompiles it on their PC, then offers **Play**. The IPA is never uploaded. GitHub distributes the Builder and redistributable tools, not the game, converted executable, or player data.[1][2][7]

- [ ] Prototype the full flow before choosing the visual style: **Choose IPA → Validate → Ready to build → Recompile → Ready to play**. Include the unsupported-input, canceled, and retry states. The original Night Garage concept is a reference, not a design lock. Review the prototype with the owner before production UI work.[1]
- [ ] Give the current build stage a name, explanation, and animated transition. Drive progress from real events: bytes unpacked, functions lifted, and compile jobs completed. Show an indeterminate state for linking or other work without a reliable total. Never fake a percentage or ETA. Keep progress readable with reduced motion and navigable by keyboard.[1][2]

### 9.1 Build the offline Windows product

- [ ] Start a clean-machine CLI package check after 7.1. Preserve the existing Python Builder as the reference flow. Complete the production Builder with the locked Rust/Tauri/React design. Choose one production build job interface at the tested boundary instead of maintaining two independent build pipelines.[1][2]
- [ ] Ship source selection, input validation, disk preflight, truthful stage progress, cancel/resume, local launch, repair/rebuild, and safe removal. Data, logs, and builds stay local. Saves and settings survive rebuild, repair, upgrade, and optional game removal unless the player explicitly chooses to delete them.
- [ ] On clean, offline Windows 10 and 11 x64 VMs without development tools, verify install and launch, validation failure messages, non-ASCII paths, low disk, cancel/resume, concurrent launch lock, and cold rebuild. Verify offline WebView2 availability or approved packaging path. Use only a synthetic fixture in public automation; test the authorized real-input round trip on local test machines.

### 9.2 Qualify and release 1.0

- [ ] Run the release preset, public synthetic suites, the real campaign matrix, and the performance routes against the same pinned candidate. Run a 2-hour **wall-clock** soak on native hardware with normal timing and real audio, streaming traversal, focus changes, pause/resume, and settings changes. Verify no crash, stall, recurring dropout, or unbounded resource growth. Recheck save reload after the soak.[1]
- [ ] Pass the fresh-player sequence with the actual GitHub release-candidate download: obtain the Builder package, install offline, select an already-owned authorized supported IPA, build, launch, set graphics and controls, play, save, quit, and Continue. Verify rollback or repair on a disposable profile without losing existing save data.
- [ ] Audit the shipped file list and dependency licenses. Include third-party notices, a software bill of materials, build provenance, signatures or clear unsigned-development instructions, and supported-hardware notes. Scan the release package and repository history for game content. No gameplay captures or extracted audio, textures, or video in packages or test fixtures.[1][7]
- [ ] Do not label a build 1.0 until M9–M13 pass on the release candidate, both platform installs pass, the complete supported offline campaign is verified, and no severity-1 or severity-2 blocker remains. Prepare a tagged artifact and notes that distinguish supported play, unsupported content, and deferred optional features.

## Review focus

| Risk that can fool a passing run | Required evidence |
| --- | --- |
| A file is written but Continue restores the wrong checkpoint | Phase 7.2 and 8B.2: confirm mission/objective and HUD after a new process, on a clean local profile. |
| Host state says a key was handled but the guest still has a held control | Phase 8A.1: hold actions across pause, focus loss, and controller unplug; assert releases and verify the next gameplay action. |
| A hidden mobile button still blocks a route or a screen still needs touch | Phase 8A.2 and 8B.2: run the complete supported route with PC controls and blocked networking, including negative cases and back navigation. |
| The application reports 60 fps while repeating work or using an accelerated clock | Phase 8C.1: track real presentation, unique gameplay render cadence, simulation time, and activity counters on the measured route. |
| A reinstall passes on a developer system but fails for players or damages saves | Phase 9.1 and 9.2: offline no-dev-tools install, cancellation, repair, and restart on fresh VMs with verified separate profile backups. |

## Scheduling and handoff

- Start with one agent on 7.1 and 7.2. The first deliverable is a repeatable first-mission completion and cold restart into the correct checkpoint, with exact Windows commands. Keep changes small and avoid a second agent editing the host loop at the same time.
- In parallel, build only low-coupling artifacts: a synthetic desktop-menu prototype, a read-only offline route inventory, and a clean-VM Builder install spike. Start production PC adaptation after the first mission baseline. Start performance measurement early; optimize against the baseline and repeat against the final PC interface.
- Use separate slices for input, menus, offline policy, and performance. A slice ends with an observed real-game outcome plus a synthetic regression test when possible. CI, native Windows checks, and reported real-game runs are separate evidence categories. Do not advance a milestone on a percentage estimate.
- Use the [Windows build guide](BUILD.md) for commands and `AGENTS.md` for claims and new evidence. Keep roadmap edits separate from compatibility fixes. Revisit a provisional performance target or an unverified UI decision with the owner before treating it as final.

## Sources

[1] https://github.com/Qu4rk/Quarkstar/blob/2344a79246569a599d3a6647384052bdf29409aa/AGENTS.md — Engineering ledger and original product spec
[2] https://github.com/Qu4rk/Quarkstar/blob/2344a79246569a599d3a6647384052bdf29409aa/docs/ADR/ADR-0002-local-aot-builder.md — Local AOT Builder ADR
[3] https://github.com/Qu4rk/Quarkstar/blob/2344a79246569a599d3a6647384052bdf29409aa/docs/ADR/ADR-0004-graphics-audio-host-stack.md — Graphics and audio host ADR
[4] https://github.com/Qu4rk/Quarkstar/blob/2344a79246569a599d3a6647384052bdf29409aa/docs/ADR/ADR-0005-pc-adaptation-policy.md — PC adaptation ADR
[5] https://github.com/Qu4rk/Quarkstar/blob/2344a79246569a599d3a6647384052bdf29409aa/docs/ADR/ADR-0006-testing-oracles.md — Verification ADR
[6] https://github.com/Qu4rk/Quarkstar/blob/2344a79246569a599d3a6647384052bdf29409aa/docs/dev/BUILD.md — Windows build and Phase 6 evidence
[7] https://github.com/Qu4rk/Quarkstar/blob/2344a79246569a599d3a6647384052bdf29409aa/docs/dev/CLEAN_ROOM.md — Clean-room policy
[8] https://github.com/Qu4rk/Quarkstar/blob/2344a79246569a599d3a6647384052bdf29409aa/tools/qs_run.py — Launcher scaffold
[9] https://github.com/Qu4rk/Quarkstar/blob/2344a79246569a599d3a6647384052bdf29409aa/tools/qs_diff.py — Existing differential command
[10] https://github.com/Qu4rk/Quarkstar/pull/2 — Phase 6 closeout and re-review
[11] https://github.com/Qu4rk/Quarkstar/actions/runs/53010428479 — Merged baseline CI
