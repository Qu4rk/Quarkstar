# ADR-0005 — PC Adaptation Policy

- **Status:** Accepted (Phase 2, NA-09 slice 4)
- **Date:** 2026-12-18
- **Deciders:** build-mode agent (OpenCode)
- **Relates to:** D-009, D-010 (fingerprint registry), A1–A12 (§5.15)

## Context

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
| A1 | IAP | No store/payment UI; non-consumable content shipped in 1.6.1 treated as owned; no fabricated consumable currency. StoreKit is linked-but-unused; purchases go through the custom IGP layer (U-11) → disable that flow. |
| A2 | Game Center | No sign-in/overlays; local offline profile; leaderboards/achievements hidden or local. `GKLocalPlayer` is the only dynamic GameKit use (U-12). |
| A3 | Ads/analytics/social | No ad requests/tracking/prompts. Flurry/Tapjoy/AdColony/Chartboost + Gaia/GLOT are no-ops; banner views zero-size. Facebook/Kakao social SDKs neutralized. |
| A4 | Dead online services | Immediate async offline failures; startup never blocks on network. Reachability returns false; URL/socket shims fail fast. |
| A5 | Controls/HUD | Keyboard+mouse and gamepad; semantic input hook preferred at the engine layer; touch injection fallback; touch HUD hidden in gameplay, kept in menus. |
| A6 | Display/lifecycle | Landscape default, resizable + fullscreen/borderless, no safe-area insets, auto-pause on focus loss. |
| A7 | Text input | Native text-entry overlay with IME/paste; original language packs; bundled fallback font. |
| A8 | Saves | Per-profile PC dirs, atomic writes, rotating backups, import/export/reset; original save format preserved byte-for-byte. |
| A9 | Device identity/time | Stable synthetic device profile; real local time; no hardware IDs. |
| A10 | External links/notifications | No push, no rate/review popups, no external app launches by default. |
| A11 | Timing/physics | Preserve original cadence; clean pause/resume; no unlocked FPS without a timestep audit. |
| A12 | Touch tutorials | Tutorials completable with PC controls; key-hint overlay deferred to Phase 8 (no texture edits). |

### 3. Input architecture (provisional)

- Host: SDL keyboard/mouse/gamepad, raw mouse, cursor capture/release, text input,
  focus loss, controller hot-plug.
- Guest: prefer the semantic input path (`GameDelegate buttonEventGet:` `0x10e40`,
  Phase 1) over synthesizing `UITouch` events; menus use pointer→touch mapping.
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
