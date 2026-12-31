# ADR-0004 — Graphics & Audio Host Stack

- **Status:** Accepted (Phase 2, NA-09 slice 8) — **2026-12-28 state:** `glMapBuffer`/`glUnmapBuffer` writeback fixed (`225aa0d`/`1b791fa`), real ANGLE→D3D11 real-game `angle11` ran 206 frames status=0, no crash, 13,980 draws, 207/207 programs linked; software GLES renders menu/3D cutscene frames and reached real gameplay/HUD in `audp11` through f618 with no fault (U-29 fixed, `_M_destroy` leak fixed); saved-data ANGLE `angle13` faulted at f201 (U-30), while single lean ANGLE `angle15` (leak-fixed exe, `real_data_audp9` save) completed 900 frames (`ANGLE15_RC=0`, `status=0`, zero faults, 78,019 draws) and rendered the real 3D cutscene in FBO dumps (U-30 not reproduced); U-31 root cause fixed (`-[EAGLContext renderbufferStorage:fromDrawable:]` now gives the bound renderbuffer RGBA8 storage at drawable size; `fix1` FBO1 complete `0x8CD5`/kept, f3 byte-identical to old default f3); fixed-ANGLE `angle17` completed 900/900 frames (`ANGLE17_RC=0`, `status=0`, zero faults, 77,967 draws, 316 shaders, 210 programs/links, 1,785 presents) with real GPU boot warning (f3), cover art/Havok splash (f5–f20), gyro dialog (f65/f119), main menu (f150), highlighted CONTINUE (f152), 3D cutscene (f222/f264) into FBO1 (f3–f264) and continuous real GPU gameplay/HUD from f500 to f900 (3D cage scene, pause icon, tutorial prompt, joystick, subtitles; f520–f900 viewed); soft `soft15` completed 700/700 frames (`SOFT15_RC=0`) with stick touches at f540/f620 deflecting the joystick (HUD over a white world from ~f560); SDL2 2.32.10 real-DLL tests pass (111 checks) with a pointer/keyboard/gamepad -> guest-touch bridge (look-base and look-interrupt fixes), fixture focus/mouse-look/gamepad events and guest AudioUnit PCM capture into the host audio queue (`qs_audio_tests` 282 checks; real-game `aud2` 2-frame run: 11 callbacks, 44,100 frames pushed, 4096 rendered, `AUD2_RC=0`); an audio backlog drain (`qs_audio_device_pump_to` + `qs_host_sdl_pump`; `qs_phase6_tests` 723/0, dev CTest 18/18) fixed guest-ring drops at 1-second frames; real-game `sdl2` completed 780/780 frames (`SDL2_RC=0`, status=0, zero faults, 41 touches delivered) with real mouse clicks (NO/Options tabs/Continue), keyboard W/D and gamepad left-stick touches, mouse-look/right-stick look drags and tutorial prompt progress ("Use the Stick to walk" → "Use the Punch icon to Attack"), audio `pushed=34353900 dropped=263780` (zero drops while focused; drops only in the real focus-loss window f283–289); rebuilt exe (`REBUILD_REAL_SDL2_RC=0`, 19:04) pending a real-game rerun of the look fixes; pause/resume, action buttons, tutorial/free-roam, real audio device output and M6–M9 remained open at that point; **2026-12-31 update:** Phase 6 exit criteria met after `live1`–`live4`/`reload2`/`live25` ANGLE+SDL runs (M6–M8 complete; shaders compile `compile_fail=0`, textures decode, soak clean, saves roundtrip); audible real-device output in lifted runs not observed; M9 (mission finish/checkpoint save) is a Phase 7 gate — Spike 4 (graphics) and Spike 6
  (audio/video) passed on a clean Windows 11 VM (see evidence sections below)
- **Date:** 2026-12-18; Spike 4 recorded 2026-12-19; Spike 6 recorded 2026-12-19
- **Deciders:** build-mode agent (OpenCode)
- **Relates to:** D-007 (locked graphics), D-012 (locked audio/video), U-06, U-07, U-08

## Context

The guest renders through OpenGL ES (128 GLES imports, 120 called) and produces
audio through AudioToolbox/AudioSession/AudioUnit (12/12 called), with video via
MediaPlayer (U-07/U-08). This ADR fixes the host-side stack. D-007 was gated on
Spike 4 (ANGLE → D3D11 + GLES context with synthetic shaders and a PVRTC decode
path); the audio/video backend was gated on Spike 6 (device/stream/decode, mixer,
A/V clock, video decoder dependency). Both spikes passed on 2026-12-19 (see
evidence sections below).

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
- Ship a pinned, license-reviewed ANGLE build (the spike used Qt 5.15.2 wheel
  ANGLE DLLs only as a local stand-in).

### 2. Window & input: SDL

Host window/input via SDL (keyboard/mouse/gamepad, cursor capture, text input,
focus-loss events). Details in ADR-0005 (input architecture).

### 3. Audio: miniaudio device/decode + custom float mixer (locked by Spike 6)

The guest uses AudioToolbox/AudioSession/AudioUnit (not OpenAL/AVFoundation — both
unreferenced). Implement that API surface over one host mixer/device layer:

- **Device + decode dependency:** miniaudio 0.11.26 (public domain / MIT-0), using
  the WASAPI shared-mode backend on Windows (WinMM/other backends available for
  dev hosts); internal float32 mix graph at 48 kHz stereo; built-in WAV/MP3/FLAC
  decoders cover synthetic fixtures. Game-specific audio codecs remain a Phase 6
  asset question (U-07); add a decoder fallback if the probe finds a format
  miniaudio does not cover.
- **Mixer:** float32 voice mixing with gain/pan/clamp (3D listener/attenuation,
  streaming, voice limits, pause/ducking added in Phase 6); audio render callback
  never blocks the main thread.
- **A/V clock:** audio playback frames are the master clock; video frame due
  index = `floor(audio_frames * fps_num / (sample_rate * fps_den))`; host model in
  `runtime/avclock.py`.

### 4. Video: Media Foundation Source Reader (locked by Spike 6)

Video is `MPMoviePlayerViewController`/`MPMoviePlayerController` (dynamic, U-08).
Decode to a GL texture with synchronized audio.

- **Video/audio decode dependency:** Windows Media Foundation Source Reader
  (OS-provided on Windows 10/11; no bundled codec DLLs/licenses) decoding the
  synthetic H.264/AAC MP4 fixture to RGB32 video and PCM16 audio. If the Phase 6
  codec probe finds a container/codec Media Foundation cannot decode, FFmpeg
  (LGPL build, dynamically linked) is the documented fallback; it was not needed
  for the spike.
- Early bring-up may use an explicit logged skip stub; no hardcoded cutscene
  timings. Resolve the RGB32 video stride/padding from `IMF2DBuffer` or the media
  type (the spike observed padded 81,920-byte buffers for a 160×120 frame).

## Spike 4 evidence (2026-12-19)

Environment: clean Windows 11 Pro 10.0.26300 VM (Arm64, 4 vCPU, 8 GB, no dev
tools), running the x86-64 test executable under Windows x64 emulation. ANGLE was
exercised via Qt 5.15.2 wheel `libEGL.dll` + `libGLESv2.dll` +
`d3dcompiler_47.dll` (ANGLE 2.1.0, Google Inc.) loaded by path in a local-only
temp directory.

- EGL platform `EGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE` initialized EGL 1.4
  (`OpenGL_ES`), GL_RENDERER
  `ANGLE (Microsoft Basic Render Driver Direct3D11 vs_5_0 ps_5_0)`,
  GL_VERSION `OpenGL ES 2.0 (ANGLE 2.1.0.57ea533f79a7)`, GLSL ES 1.00. The VM
  GPU (`Red Hat VirtIO GPU DOD`) is display-only, so ANGLE selected D3D11 WARP
  software rendering — the API path is validated, hardware GPU acceleration is not.
- Synthetic GLES2 shader (GLSL ES 1.00) compiled and linked; synthetic 2×2 RGBA
  texture sampled into a 16×16 FBO texture and into the pbuffer default
  framebuffer; `glReadPixels` matched all four expected corner colors in both
  targets; `glGetError` = 0.
- Format extensions: `GL_IMG_texture_compression_pvrtc` was **not** exposed
  (has_pvrtc=0), confirming software PVRTC decode/transcode is mandatory;
  `GL_OES_compressed_ETC1_RGB8_texture` was present (has_etc1=1).
- Software PVRTC1 4bpp decoder model added at `runtime/pvrtc.py` (Khronos Data
  Format 1.4 §24.2: 64-bit word layout, opaque/translucent color expansion, 4×4
  bilinear upscale in 5.4/4.4 fixed point, modulation weights and bit positions,
  punch-through alpha), with 7 synthetic tests in `tests/gfx/test_pvrtc.py`. On
  the VM, a C port decoded synthetic 16×16 PVRTC1 4bpp textures (standard
  modulation pattern across all 16 offsets and punch-through mode), uploaded
  decoded RGBA8888, rendered through ANGLE to both FBO and default framebuffer;
  all 256 pixels matched in all four passes; `glGetError` = 0.
- Window surface caveat: a Win32 HWND was created successfully, but
  `eglCreateWindowSurface` returned `EGL_BAD_SURFACE` (0x300e) in this old ANGLE
  build/session (also in the interactive user session). The pbuffer default
  framebuffer passed; interactive HWND/swapchain presentation must be
  re-validated with the shipped ANGLE build at Phase 6 first-window bring-up.

## Spike 6 evidence (2026-12-19)

Environment: same clean Windows 11 Arm64 VM, x86-64 spike executables under
Windows x64 emulation. Synthetic fixtures were generated locally with ffmpeg
(`tone440.wav`, `tone660.wav` 48 kHz stereo s16 0.25 s; `tone440.mp3` 128 kbps;
`clip.mp4` H.264 baseline 160×120@30fps 1 s + AAC 48 kHz mono); no game assets.
Dependencies (miniaudio.h, MP4/WAV/MP3 fixtures) and generated executables stayed
in local temp/VM paths, not tracked.

- **Audio (miniaudio 0.11.26, WASAPI):** context backend `WASAPI`,
  `playback_devices=1 capture_devices=1`, default playback device
  `Speakers (High Definition Audio Device)`. Decoded `tone440.wav` (12,000
  frames), `tone660.wav` (12,000 frames) and `tone440.mp3` (12,000 frames) to
  f32 stereo 48 kHz. Mixed both WAVs at 0.5 gain: 12,000 frames, FNV checksum
  `e1c9f779`, RMS `0.044183`, matching an independent Python computation
  exactly. Opened the live device (`32-bit IEEE Floating Point`, stereo, 48 kHz),
  started playback, rendered 24,960 frames in 52 callbacks; audio-driven 30 fps
  clock reported 13 frames due / next frame 14. `RESULT=PASS`. (Not acoustically
  monitored; stream open/start/callback frames prove the WASAPI path.)
- **Video/audio decode (Media Foundation Source Reader):** `CoInitializeEx`,
  `MFStartup`, `MFCreateSourceReaderFromURL` all `S_OK`. Visible output types:
  video RGB32 160×120 rate 30/1; audio PCM16 48 kHz mono. Decoded 30 video frames
  (2,457,600 bytes; 81,920-byte padded buffers), checksum `8a4743a6`; decoded 48
  audio chunks (98,304 bytes / 49,152 PCM frames for 1 s AAC), checksum
  `e5eb3889`. `RESULT=PASS`.
- **Host model:** `runtime/avclock.py` + `tests/av/test_avclock.py` cover the
  audio-driven video frame clock (integer 30 fps, 30000/1001 fps, irregular
  callback sizes), float mixing, and s16 quantization (8 tests).

## Consequences

- **Locked:** D-007 graphics architecture (ANGLE → D3D11, GLES via EGL, software
  PVRTC/ATC transcode) and D-012 audio/video backend (miniaudio 0.11.26 + WASAPI
  + float mixer + audio-driven clock; Media Foundation decode, FFmpeg LGPL
  fallback only if Phase 6 requires it). Texture-transcode cache strategy stays a
  Phase 6 implementation detail.
- **Open packaging/hardware follow-ups:** pin and license-review the ANGLE build;
  run window surface + hardware D3D11 validation on native x64/GPU hardware in
  Phase 6/9; audit miniaudio (MIT-0/public domain) notices; pin Media Foundation
  codec availability. The `.glml` shader format and exact audio/video codecs
  remain Phase 6 asset questions (U-06/U-07/U-08).

## Verification

- `python3 -m unittest tests.gfx.test_pvrtc -v` → 7 synthetic PVRTC1 4bpp tests OK.
- `python3 -m unittest tests.av.test_avclock -v` → 8 clock/mixer tests OK.
- Spike 4 VM run (2026-12-19): EGL/GLES context, synthetic shader, 2×2 texture
  FBO+default readback, and decoded PVRTC standard+punch-through FBO+default
  readback all PASS (`RESULT=PASS`, `glGetError=0x0`).
- Spike 6 VM run (2026-12-19): miniaudio WASAPI decode/mix/playback `RESULT=PASS`;
  Media Foundation H.264/AAC decode `RESULT=PASS`.

## Native Windows tasks 1–3 update (2026-12-21)

- **Task 1 (graphics):** real ANGLE 2.1.28566 → Direct3D 11 on NVIDIA GTX 1650
  via native HWND `eglCreateWindowSurface`/swapchain and GPU GLSL ES shader,
  texture, VBO and readback, with `qs_gles_real.[ch]` forwarding behind
  `qs_gles` (`qs_gles_angle_tests` 100 checks).
- **Tasks 2–3 (audio/video, implementation note on D-012):** miniaudio 0.11.26
  was not vendored because its single header exceeds the project's 1 MiB
  single-file clean-room cap. The Windows implementation calls the OS WASAPI
  shared-mode COM API directly (`runtime/c/qs_wasapi.[ch]`: dedicated render
  thread, 2-second PCM ring, `AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
  SRC_DEFAULT_QUALITY`, `wasapi-shared`, live pause/resume with 0 underruns)
  and uses Media Foundation Source Reader for MP4 H.264/AAC and MP3 decode
  (`runtime/c/qs_media_win.[ch]`: RGB32→RGBA8888, PCM f32, rewind, embedded
  `QsMediaBackend`; `qs_mp3_decode`). Both are the locked Windows backends in
  this ADR; per project-owner direction ("do what you think is best for the
  project"), the direct WASAPI/Media Foundation wording replaces the miniaudio
  dependency while keeping the same backend behavior. Synthetic `qs_media_win_tests` pass 143 checks; CTest
  **18/18** in both native Windows x86-64 presets; full CI passes (Rust 9,
  Python 425, clean-room 832 files / 0 violations). Real game codecs/containers
  and tasks 4–6/M6–M9 remained unverified at the 2026-12-21 baseline (no
  authorized IPA was present then; the local authorized IPA was validated on
  2026-12-22 — see `Real-game update (2026-12-22, HEAD 599737b)` at the end).

## Phase 6 slice 5 update (2026-12-21)

- `runtime/c/qs_angle.[ch]`/`qs_host.[ch]`: `qs_angle_try_dynamic_window` and
  `qs_host_angle_try_dynamic_window` pass a non-NULL native window handle to
  `eglCreateWindowSurface` (`angle-egl-window`) and keep the pbuffer path for
  NULL (`angle-egl-pbuffer`); missing library/symbol or EGL failure returns
  `QS_ERR_NOT_FOUND`/`QS_ERR_UNSUPPORTED`, clears `window_surface` and keeps
  the software GLES fallback usable. Window-argument/fallback/custom-backend
  checks are in `qs_phase6_tests` (688 checks).
- `runtime/c/qs_host_sdl.[ch]`: SDL2 queued audio now runs through
  `qs_audio_device` (`sdl_audio_backend` open/close/set_paused/queued_bytes/
  queue, `qs_host_sdl_audio_device_open`, `qs_host_sdl_pump` refills via
  `qs_audio_device_pump`, focus loss/gain pauses/unpauses the device);
  `qs_host_sdl_tests` passes 41 checks under SDL dummy drivers.
- Verification: CTest **16/16** (`qs_phase6_tests` 688, `qs_host_tests` 59,
  `qs_host_sdl_tests` 41 checks), Python 425 tests OK, `scripts/run_ci.py`
  exit 0, clean-room **652 files / 0 violations**. Phase 6 host implementation
  complete, rubric weighted ~98%; real ANGLE→D3D11/HW GPU,
  WASAPI/miniaudio/MP3, Media Foundation H.264/AAC, real game traces and M6–M9
  remain unverified.

## Phase 6 slice 4 update (2026-12-21)

- `runtime/c/qs_texture_cache.[ch]` adds a bounded LRU decoded-RGBA cache keyed
  by GL format, dimensions and source hash, integrated into compressed GLES
  uploads with hit/miss/store/eviction counters.
- `runtime/c/qs_angle.[ch]` adds an optional ANGLE/EGL backend abstraction:
  injectable `QsAngleBackend` vtable plus dynamic libEGL loading (`QS_ANGLE_LIBRARY`
  override) creating an ES2 RGB8888+16-bit-depth pbuffer context with software
  fallback; wired into `QsHost` and the optional SDL present path. `qs_hooks.[ch]`
  adds a verified-fingerprint + explicit-evidence hook registry with no preloaded
  game VAs.
- `runtime/c/qs_media_backend.[ch]` adds RGB32→RGBA8888 and PCM16→f32 conversion
  helpers and a `QsMediaBackend` open/close/decode_frame vtable wired into
  `qs_media` tick (Y4M remains the default). `qs_audio_device.[ch]` adds a queued
  PCM device abstraction pumped by `qs_host_frame` with pause/failure counters;
  `qs_save` adds VFS export/import; `qs_adapt` adds A5/A12 HUD/key-hint state.
- Verification: CTest **16/16** (`qs_phase6_tests` 605 checks, `qs_host_tests` 58
  checks), Python 425 tests OK, `scripts/run_ci.py` exit 0, clean-room **652
  files / 0 violations**. Phase 6 rubric weighted ~95% (graphics ~95%, audio ~94%,
  video ~94%, input/A1–A12 ~96%, saves ~96%, Builder/host ~95%); real
  ANGLE→D3D11/HW GPU, WASAPI/miniaudio/MP3, Media Foundation H.264/AAC and real
  game traces remain unverified.

## Phase 6 slice 3 update (2026-12-21)

- `runtime/c/qs_glsl.[ch]` implements a GLSL ES 1.00 subset parser/evaluator
  (attributes, uniforms, varyings, void functions, constructors, vector math,
  swizzles, control flow, texture2D, built-in math) and `qs_softgles.[ch]` a
  CPU GLES 2.0 rasterizer (clear/scissor/viewport, depth, blend, cull,
  triangles/strips/fans, client/VBO attributes, 16/8-bit indices, FBO/RBO sync,
  readpixels, bilinear texture sampling, present counter). It is opt-in via
  `QsGles.soft`; `qs_softgles_tests` runs 14 tests / 120 checks. The real ANGLE →
  D3D11/HW GPU backend remains the Windows production path.
- `runtime/c/qs_host_sdl.[ch]` adds an optional dynamically loaded SDL2 window,
  input and queued audio backend (`QS_SDL2_LIBRARY` override; no build-time SDL
  dependency) that presents the software framebuffer, maps keyboard/mouse/
  window/gamepad events into `qs_input`, releases capture on Esc and auto-pauses
  on focus loss when A6 is enabled. `qs_host_sdl_tests` passes 24 checks under
  SDL dummy drivers.
- `runtime/c/qs_video.[ch]` decodes Y4M (4:2:0/4:2:2/4:4:4/mono) to RGBA8888 and
  integrates with `qs_media`; `qs_mixer` adds WAV PCM8/24/32 + IMA ADPCM decode
  and linear resampling. `qs_video_tests` passes 84 checks. Media Foundation
  H.264/AAC and MP3 remain the Windows production decode paths.
- Verification: CTest **16/16**, Python 425 tests OK, clean-room 642 files /
  0 violations. Phase 6 rubric weighted ~74% (graphics ~80%, audio ~80%, video
  ~65%, input/A1–A12 ~80%, saves ~75%, Builder/host ~68%).

## Phase 6 slices 1–2 update (2026-12-21)

- Slice 2 adds the headless working core for each backend boundary: `qs_texture.[ch]` software transcode for PVRTC1 4bpp RGB/RGBA, ETC1, ATC RGB/RGBA and DXT1/3/5 (hooked into GLES compressed upload; ATC RGBA palette decode is a provisional model under U-06), `qs_shader.[ch]` GLSL ES preflight/link/info-log, `qs_mixer.[ch]` float stereo mixer (voices, loop, pause, 3D pan/attenuation, WAV PCM decode, s16 quantization) with an audio-driven A/V clock attached to `qs_audio` render, and `qs_media.[ch]` a MediaPlayer-style load/play/pause/stop/tick/loop/sink state machine (provisional decode skip under U-08). Synthetic `qs_phase6_tests` passes 433 checks; CTest 13/13, clean-room 631 files / 0 violations. Phase 6 rubric: graphics ~40%, audio ~55%, video ~30%.
- Still open for later slices: real ANGLE→D3D11 EGL/GLES device, HWND/swapchain and shader execution; miniaudio/WASAPI device output and MP3; Media Foundation H.264/AAC decode; transcode cache policy.

## Phase 6 slice 1 update (2026-12-21)

- The C runtime now registers the complete callable GLES 2.0/EAGL import surface
  (`runtime/c/qs_gles.[ch]`, 123 names) and AudioToolbox/AudioSession/AudioUnit
  surface (`runtime/c/qs_audio.[ch]`, 12 names) on the `qs_host` import bridge,
  with synthetic suites `qs_gles_tests` (691 checks) and `qs_audio_tests`
  (206 checks). `qs_import_surface_tests` reports 924 imports, 227 checks, 0
  failures; registered coverage is 825/1,138 real names (72.5%).
- These are state/recording shims (capability strings, object tables, counters,
  observed/compressed format lists, session/unit state, render-callback
  recording). The ANGLE→D3D11 backend, WASAPI/miniaudio mixer, PVRTC/ATC
  transcode cache, Media Foundation video path and HWND/swapchain validation
  remain the next Phase 6 slices.


## Real-game update (2026-12-22, HEAD `599737b`)

- Lifted real-game software-GLES path now copies client-side guest indices and
  renders `GL_POINTS`/`GL_LINES`/`GL_LINE_STRIP`/`GL_LINE_LOOP`; the real
  game's line-loop draws with `type=0x1403` and `bound_elem=0` write 720
  visible pixels (`0xcc4d80` diagonal line) into bound FBO 1 instead of a black
  frame. 8-frame run at `QS_HOST_FRAME_MS=500`: draws 10, shaders 64, programs
  52, present_calls 5, frame_presents 8, frame_callbacks 23; FBO 1 still
  `nonzero=720`; current exe links **183/183** observed programs (`link_fail=0`;
  the old 32/52 failure count came from an older 2026-12-22 log).
- `qs_foundation.c` attaches the root view to the key window and adds
  `NSArray -countByEnumeratingWithState:objects:count:`; touch reaches
  `MainGLView` (`0x60224f48`, `touches_delivered=2`, `foundation_missing=0`).
- An env-gated experimental real ANGLE hidden-window path attached but faulted
  in the guest during startup (`addr=0x10 pc=0x00a32f00`; `addr=0x2e504664
  pc=0x00acbd9c` when real extensions were masked) and was reverted. SDL2 is
  absent locally. Real game logo/menu/gameplay frames and M6–M9 remain open.
- Latest local verification: dev CTest 18/18 on the working tree, builder
  pytest 11 passed / 5 skipped, clean-room 960 files / 0 violations after the
  2026-12-23 doc edits (908 before). Do not guess GL formats, saves, or hook VAs.
- **2026-12-23 update:** `QS_FRAME_DIAG` shows startup state at `0xeecf80`
  climbs to 31; state 31 waits ~3 s on guest `_time()` (`0x3ddf54`); camera
  eye stays zero and view matrix is identity-like (`viewnz=4`) with follow
  object bail flag `+0x174=1`. Host `qs_host_frame` time-delta bug fixed so
  guest time advances with `QS_HOST_FRAME_MS`; the real lifted exe was rebuilt
  and 72-frame runs now reach state 32 at frame 65 (`gles_draws=72`, 72
  presents, 183/183 programs/links), with the screenshot still showing only
  the 720-pixel line in FBO 1. SNS tracing shows the LOGIN request queued at
  frame 65 stays INACTIVE through frame 72 with no GameKit callbacks (static
  decode points to the SNS update gate on global helper `0xED9358`; not yet
  confirmed at runtime), so the game does not progress to the main menu yet.
