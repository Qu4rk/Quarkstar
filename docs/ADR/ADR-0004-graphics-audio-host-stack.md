# ADR-0004 — Graphics & Audio Host Stack

- **Status:** Accepted for graphics (Phase 2, NA-09 slice 7) — Spike 4 passed on a clean Windows 11 VM (see §Spike 4 evidence); audio/video host backend still pending Spike 6
- **Date:** 2026-12-18; Spike 4 recorded 2026-12-19
- **Deciders:** build-mode agent (OpenCode)
- **Relates to:** D-007 (provisional graphics), U-06, U-07, U-08

## Context

The guest renders through OpenGL ES (128 GLES imports, 120 called) and produces
audio through AudioToolbox/AudioSession/AudioUnit (12/12 called), with video via
MediaPlayer (U-07/U-08). This ADR fixes the host-side stack. D-007 was gated on
Spike 4 (ANGLE → D3D11 + GLES context with synthetic shaders and a PVRTC decode
path); that spike passed on 2026-12-19 (see §Spike 4 evidence), so the graphics
architecture is locked. The audio/video backend details remain gated on Spike 6.

## Decision

### 1. Graphics: ANGLE → Direct3D 11 (primary, locked by Spike 4)

- Map `EAGLContext`/`CAEAGLLayer`/renderbuffers to ANGLE EGL/GLES; one current
  context per thread; shared contexts for loaders.
- GLSL ES shaders pass through ANGLE. The game's shaders come from 383 `.glml`
  assets (Phase 1); preflight compile/link and log failures locally.
- **Texture formats** (Phase 1 census): PVRTC v1+v2, ETC1, ATC, S3TC-DXT, paletted.
  PVRTC/ATC are not supported by desktop GL/D3D → software decode/transcode to an
  uploadable format, cached locally. Never advertise PVRTC in the extension string
  without a decode path.
- State parity: FBO/RBO, packed depth-stencil, default framebuffer, viewport/
  scissor, depth range, culling/winding, blending, `glReadPixels` orientation, MSAA.

### 2. Window & input: SDL

Host window/input via SDL (keyboard/mouse/gamepad, cursor capture, text input,
focus-loss events). Details in ADR-0005 (input architecture).

### 3. Audio: host mixer over AudioToolbox/AudioUnit surface

The guest uses AudioToolbox/AudioSession/AudioUnit (not OpenAL/AVFoundation — both
unreferenced). Implement that API surface over one host mixer/device layer;
decode the game's audio formats with synthetic fixtures; 3D listener/attenuation,
streaming, voice limits, pause/ducking; audio thread never blocks main.

### 4. Video: MediaPlayer playback

Video is `MPMoviePlayerViewController`/`MPMoviePlayerController` (dynamic,
U-08). Decode to a GL texture with synchronized audio. Early bring-up may use an
explicit logged skip stub; no hardcoded cutscene timings.

## Consequences

- **Not yet locked:** D-007 (ANGLE→D3D11) and the exact texture-transcode strategy
  stay provisional until Spike 4 (ANGLE window + GLES context + synthetic shaders +
  PVRTC decode) passes on the target hardware.
- The `.glml` shader format and the exact audio codecs remain runtime/asset
  questions (U-06/U-07), to be answered in Phase 6 with the game's own reader.

## Verification

Spike 4 (blocked on this macOS host — needs ANGLE + D3D11 on Windows, or ANGLE +
Metal/GL): synthetic GLES context + shader + PVRTC texture decode/upload to FBO and
default framebuffer. A software PVRTC decode sub-spike is testable host-independent
and is a candidate for the next Phase 2 increment.
