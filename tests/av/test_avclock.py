"""Synthetic tests for the audio-driven A/V clock and float mixer model."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from runtime import avclock  # noqa: E402


class AvClockTests(unittest.TestCase):
    def test_30fps_48k_positions(self) -> None:
        f = avclock.video_frame_for_audio_frames
        self.assertEqual(f(0, 48000, 30), 0)
        self.assertEqual(f(1599, 48000, 30), 0)
        self.assertEqual(f(1600, 48000, 30), 1)
        self.assertEqual(f(48000, 48000, 30), 30)
        self.assertEqual(f(48000 * 60, 48000, 30), 1800)

    def test_ntsc_fractional_fps(self) -> None:
        f = avclock.video_frame_for_audio_frames
        # 30000/1001 fps: one frame is 1001/30000 s = 1.668... audio frames at 48k.
        self.assertEqual(f(1601, 48000, 30000, 1001), 0)
        self.assertEqual(f(1602, 48000, 30000, 1001), 1)
        self.assertEqual(f(1603, 48000, 30000, 1001), 1)
        self.assertEqual(f(48000 * 10, 48000, 30000, 1001), 299)

    def test_irregular_callback_sizes_monotonic(self) -> None:
        f = avclock.video_frame_for_audio_frames
        buffers = [480, 512, 513, 128, 1024, 333, 517, 777]
        pos = 0
        prev = f(0, 48000, 30)
        for n in buffers:
            pos += n
            due = f(pos, 48000, 30)
            self.assertGreaterEqual(due, prev)
            # advancing less than one 30fps frame (1600 samples) never jumps > 1
            self.assertLessEqual(due - prev, 1)
            prev = due
        self.assertEqual(prev, f(sum(buffers), 48000, 30))

    def test_due_count(self) -> None:
        self.assertEqual(avclock.due_video_frames(0, 48000, 30), 1)
        self.assertEqual(avclock.due_video_frames(4800, 48000, 30), 4)

    def test_invalid_arguments(self) -> None:
        with self.assertRaises(ValueError):
            avclock.video_frame_for_audio_frames(-1, 48000, 30)
        with self.assertRaises(ValueError):
            avclock.video_frame_for_audio_frames(0, 0, 30)


class MixerTests(unittest.TestCase):
    def test_mix_half_and_half(self) -> None:
        out = avclock.mix_f32([[1.0, -1.0, 0.5, 0.0], [0.0, 0.0, 0.5, 1.0]], [0.5, 0.5])
        self.assertEqual(out, [0.5, -0.5, 0.5, 0.5])

    def test_quantize_and_clamp(self) -> None:
        q = avclock.quantize_s16
        self.assertEqual(q(0.0), 0)
        self.assertEqual(q(1.0), 32767)
        self.assertEqual(q(2.0), 32767)
        self.assertEqual(q(-2.0), -32767)
        self.assertEqual(q(0.5), 16383)

    def test_mix_length_and_gain_validation(self) -> None:
        with self.assertRaises(ValueError):
            avclock.mix_f32([[0.0, 0.0], [0.0]], [0.5, 0.5])
        with self.assertRaises(ValueError):
            avclock.mix_f32([[0.0]], [])


if __name__ == "__main__":
    unittest.main()
