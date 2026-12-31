# ADR-0005 — PC Adaptation Policy

- **Status:** Accepted (Phase 2, NA-09 slice 4). **2026-12-28 state:** real menu/new-game/Continue interaction with injected touch, real save writes/reloads and cutscene rendering observed under software GLES (U-29 confirmed fixed; `audp11` passed f262 and reached gameplay/HUD through f618); real ANGLE→D3D11 `angle11` ran 206 frames status=0, while `angle13` faulted at f201 (U-30); leak-fixed ANGLE `angle15` completed 900 frames with no fault (U-30 not reproduced; visible ANGLE gameplay/HUD unverified under U-31); soft `soft13` flushed fresh saves at f205 and fresh-process `soft14` reloaded them, reached gameplay/HUD at f500–f503 and rewrote `profile0.gs4` (12,408 B); tutorial input/free-roam, PC controls, evidence-backed hook VA activation and M9 remained open at that point; **2026-12-31 update:** M6–M8 complete and Phase 6 exit criteria met (`live25` real-game run: controls for mouse/keyboard/gamepad path, pause/resume, save reload; M8 character/camera/vehicles/world streaming); A1–A12 checks pass where implemented and guest-VA hooks are not implemented; M9 mission finish/checkpoint save is a Phase 7 gate, Phase 7 not started
- **Date:** 2026-12-18
- **Deciders:** build-mode agent (OpenCode)
- **Relates to:** D-009, D-010 (fingerprint registry), A1–A12 (§5.15)

## Context

The [Quarkstar 1.0 roadmap](../dev/ROADMAP_TO_1_0.md) governs the work order and release acceptance. This ADR governs adaptation behavior. Dated updates below retain the observations from those runs.

The PC build must replace 2014-era mobile services and touch-only controls with
offline, PC-appropriate behavior — without changing gameplay, missions, AI,
physics, or economy (D-009, §5.15 non-goals). Phase 1 mapped the service and
input surfaces; this ADR fixes the adaptation policy and mechanism.

## Decision

### 1. Mechanism

Adaptations are runtime hooks/overlays in `adaptations/`, keyed to the supported
binary **fingerprint** (executable SHA-256 + code-section hashes, D-010). They
are applied to the loaded image in memory; the player's IPA is never modified on
disk. Each adaptation has an ID, a test, an owner, and a no-op fallback. A hook is
only written after static evidence or a runtime trace confirms its VA.

### 2. Policy matrix (from Phase 1 evidence)

| ID | Area | Policy |
|---|---|---|
| A1 | IAP | No paid offers, payment UI, or premium currency flows. Preserve authorized content already available offline and normal earned unlocks. An asset's presence in the IPA does not grant ownership. Omit restricted content rather than altering entitlements. |
| A2 | Game Center | No sign-in/overlays; local offline profile; leaderboards/achievements hidden or local. `GKLocalPlayer` is the only dynamic GameKit use (U-12). |
| A3 | Ads/analytics/social | No ad requests/tracking/prompts. Flurry/Tapjoy/AdColony/Chartboost + Gaia/GLOT are no-ops; banner views zero-size. Facebook/Kakao social SDKs neutralized. |
| A4 | Dead online services | Immediate async offline failures; startup never blocks on network. Reachability returns false; URL/socket shims fail fast. |
| A5 | Controls/HUD | Keyboard, mouse, and gamepad. Prefer verified semantic input, with internal translation only if needed. Ship desktop menus without player-facing touch controls. Keep gameplay HUD information. |
| A6 | Display/lifecycle | Landscape default, resizable + fullscreen/borderless, no safe-area insets, auto-pause on focus loss. |
| A7 | Text input | Native text-entry overlay with IME/paste; original language packs; bundled fallback font. |
| A8 | Saves | Per-profile PC dirs, atomic writes, rotating backups, import/export/reset; original save format preserved byte-for-byte. |
| A9 | Device identity/time | Stable synthetic device profile; real local time; no hardware IDs. |
| A10 | External links/notifications | No push, no rate/review popups, no external app launches by default. |
| A11 | Timing/physics | Preserve original cadence; clean pause/resume; no unlocked FPS without a timestep audit. |
| A12 | Tutorials | Supported tutorials use PC input and show the active bindings rather than touch instructions. Use original overlay assets. |

### 3. Input architecture (provisional)

- Host: SDL keyboard/mouse/gamepad, raw mouse, cursor capture/release, text input,
  focus loss, controller hot-plug.
- Guest: verify the semantic input path before relying on it. Internal event translation can bridge a tested action, but it must not require a player to interact with mobile UI.
- GameController framework is weak/0-call (only `@"GCController"` string, U-12) —
  do **not** build a native GC shim; use synthesized input.
- Provisional default bindings in §5.15 remain provisional until the Phase 6
  action inventory is traced.

## Consequences

- Adaptations are fingerprint-gated; an unknown build is rejected in normal mode
  (D-010), so hooks can never fire at the wrong addresses.
- Every adaptation is a named, testable unit; A1–A12 each have an acceptance check
  (§5.10/§9).
- No gameplay/balance changes are permitted by policy (non-goals).

## Verification

The acceptance checks are defined in §5.10 (input/adaptation/save) and the §9
adaptation matrix (replay across on-foot/vehicle/menu, aspect ratios, focus loss,
offline startup, save/reload 10/10). These run in Phase 6+.

## Phase 6 slice 2 update (2026-12-21)

- `runtime/c/qs_adapt.[ch]` implements the A1–A12 enable matrix (default on),
  key=value config load/save with unknown-key and line validation, policy queries
  (store/IAP, Game Center, ads/A3, offline network, controls/HUD hiding, resizable,
  local saves, device profile string), and 12 named acceptance checks; synthetic
  coverage is in `qs_phase6_tests`.
- `runtime/c/qs_input.[ch]` implements keyboard/mouse/gamepad bindings with
  deadzone, sensitivity/Y-invert, cursor capture, focus loss/gain and
  pointer→logical-size mapping. `runtime/c/qs_save.[ch]` implements per-slot save
  containers with temp+fsync+rename atomic writes, rotating backups, corrupt-primary
  recovery, export/import/delete/reset/list. Both are synthetic-tested; the SDL
  backend, touch-HUD hiding and fingerprint-gated hook activation remain open.

## Phase 6 slice 3 update (2026-12-21)

- `runtime/c/qs_host_sdl.[ch]` now maps SDL2 keyboard/mouse/window/gamepad events
  into `qs_input`, releases cursor capture on Esc, auto-pauses on focus loss when
  A6 `qs_adapt_auto_pause` is enabled, and applies `qs_adapt_adaptive_hud`; the
  policy layer is already wired into `qs_host` and checked by 12 acceptance
  checks in `qs_phase6_tests`.

## Phase 6 slice 5 update (2026-12-21)

- Per-A1–A12 acceptance-check matrix added in `qs_phase6_tests`: defaults pass
  all 12 checks; disabling each ID fails its own check (A5 off also fails A12
  because A12 requires the adaptive HUD; A7 is tied to native text entry and
  A9 to the synthetic device profile field). A5/A12 HUD state, cross-restart
  save read/backup restore, and a 10-minute simulated audio soak
  (28,800,000 frames, 18,000 due video frames) are covered by the same suite
  (688 checks total). Phase 6 host implementation complete (~98% rubric);
  real save-format/hook VA activation and M6–M9 remain open.

## Phase 6 slice 4 update (2026-12-21)

- `runtime/c/qs_adapt.[ch]` now tracks A5/A12 HUD state (`in_gameplay`,
  `touch_hud_hidden`, `key_hints_enabled`, `hud_updates`) with a `key_hints`
  config key and includes HUD state in the A5/A12 acceptance checks.
- `runtime/c/qs_hooks.[ch]` adds a fingerprint-gated, explicit-evidence hook
  registry: only the supported executable fingerprint and a verified,
  non-empty evidence tag can register a hook; no game VAs are preloaded and
  unknown fingerprints resolve nothing. Real hook VA activation still requires a
  verified trace/evidence record. `qs_save` now bridges export/import to the
  runtime VFS. Input/adaptation rubric ~96%, saves ~96% (game save-format
  integration pending).


## Real-game update (2026-12-22, HEAD `599737b`)

- Root view attachment (`runtime/c/qs_foundation.c`) puts `MainGLView` in the
  key window; a synthetic host touch at `(240,160)` delivered began/ended
  (`touches_delivered=2`, target `0x60224f48`) with no missing selector and no
  fault. Fast enumeration
  (`countByEnumeratingWithState:objects:count:`) is implemented.
- Real game menu/gameplay progression, real save writes/format and evidence-
  backed hook VA activation are still unobserved; A1–A12 acceptance remains
  synthetic/host-side coverage. Do not guess VAs or formats. Phase 6 is not
  complete; Phase 7 is blocked.
- **2026-12-23 update:** startup state machine (`0x3de2c4`) reaches state 32 at
  frame 65 in rebuilt-exe 72/180-frame runs after the host frame time-delta fix
  in `runtime/c/qs_host.c` (guest time follows `QS_HOST_FRAME_MS`; dev CTest
  18/18 on the working tree). The SNS LOGIN request queued by
  `ClientSNSInterface::login(CLIENT_SNS_GAME_CENTER)` at frame 65 stays state
  0 (INACTIVE) through frame 72, so GameKit authentication blocks/callbacks do
  not run; static decode points to the SNS update `0x6a4ca0` gate on the
  global helper at `0xED9358` (not yet runtime-confirmed). Current exe links
  183/183 programs (old 32/52 count stale); no real save writes or hook VA
  activation observed yet; env-gated diagnostics are uncommitted.
