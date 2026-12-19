"""Audio-driven A/V clock and float mix model (Phase 2 Spike 6).

Small host-independent reference model for the two pieces the audio spike
validates on Windows: mixing float streams and deriving video frame deadlines
from the audio playback position (audio is the master clock).
"""

from __future__ import annotations


def video_frame_for_audio_frames(
    audio_frames: int, sample_rate: int, fps_num: int, fps_den: int = 1
) -> int:
    """Return the index of the video frame due at audio position `audio_frames`."""
    if sample_rate <= 0 or fps_num <= 0 or fps_den <= 0:
        raise ValueError("sample_rate/fps must be positive")
    if audio_frames < 0:
        raise ValueError("audio_frames must be non-negative")
    return (audio_frames * fps_num) // (sample_rate * fps_den)


def due_video_frames(
    audio_frames: int, sample_rate: int, fps_num: int, fps_den: int = 1
) -> int:
    """Return how many video frames are due (frame index + 1) at this audio position."""
    return video_frame_for_audio_frames(audio_frames, sample_rate, fps_num, fps_den) + 1


def mix_f32(streams: list[list[float]], gains: list[float]) -> list[float]:
    """Equal-length float stream mixer (linear sum, no clipping yet)."""
    if not streams:
        raise ValueError("at least one stream required")
    if len(streams) != len(gains):
        raise ValueError("one gain per stream required")
    length = len(streams[0])
    if any(len(s) != length for s in streams):
        raise ValueError("all streams must have equal length")
    return [sum(g * s[i] for g, s in zip(gains, streams)) for i in range(length)]


def quantize_s16(sample: float) -> int:
    """Quantize a float sample to signed 16-bit with clamp and truncation."""
    if sample > 1.0:
        sample = 1.0
    elif sample < -1.0:
        sample = -1.0
    return int(sample * 32767.0)
