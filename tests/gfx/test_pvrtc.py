"""Synthetic tests for the PVRTC1 4bpp software decoder model (Spike 4)."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from runtime import pvrtc  # noqa: E402

RED_A = (15, 31, 0, 0)   # opaque red in 4555
BLUE_B = (15, 0, 0, 31)  # opaque blue in 4555

# 4x4 per-block modulation pattern (2 bits per pixel, offset x + 4*y).
MOD_PATTERN = [0, 1, 2, 3, 1, 0, 3, 2, 2, 3, 0, 1, 3, 2, 1, 0]


def mod32(pattern=MOD_PATTERN) -> int:
    return sum((v & 3) << (2 * i) for i, v in enumerate(pattern))


def make_tex(words: list[int], bx: int = 4, by: int = 4) -> bytes:
    flat = (words * ((bx * by + len(words) - 1) // len(words)))[: bx * by]
    return b"".join(w.to_bytes(8, "little") for w in flat)


class PvrtcWordTests(unittest.TestCase):
    def test_word_roundtrip(self) -> None:
        w = pvrtc.encode_word(RED_A, BLUE_B, mod32(), False)
        d = pvrtc.decode_word(w)
        self.assertEqual(d.color_a, RED_A)
        self.assertEqual(d.color_b, BLUE_B)
        self.assertEqual(d.modulation, mod32())
        self.assertFalse(d.punchthrough)

    def test_translucent_channel_expansion(self) -> None:
        a = (0b0100_1010_1100_0110, 0, 0, 0)  # placeholder channels unused
        # Translucent Color A: alpha 3 bits, R 4 bits, G 4 bits, B 3 bits.
        word = (0 << 63) | (0 << 48) | (0 << 47) | (0b101 << 44) | (0b0110 << 40) | (0b1001 << 36) | (0b110 << 33) | 0
        d = pvrtc.decode_word(word)
        self.assertEqual(d.color_a[0], 0b101 << 1)
        self.assertEqual(d.color_a[1], pvrtc._expand4_to_5(0b0110))
        self.assertEqual(d.color_a[2], pvrtc._expand4_to_5(0b1001))
        self.assertEqual(d.color_a[3], pvrtc._expand3_to_5(0b110))


class PvrtcDecodeTests(unittest.TestCase):
    def test_flat_red_modulation_zero(self) -> None:
        w = pvrtc.encode_word(RED_A, BLUE_B, mod32([0] * 16), False)
        img = pvrtc.decode_pvrtc1_4bpp(make_tex([w]), 16, 16)
        self.assertEqual(img, bytes([255, 0, 0, 255]) * 256)

    def test_flat_blue_modulation_three(self) -> None:
        w = pvrtc.encode_word(RED_A, BLUE_B, mod32([3] * 16), False)
        img = pvrtc.decode_pvrtc1_4bpp(make_tex([w]), 16, 16)
        self.assertEqual(img, bytes([0, 0, 255, 255]) * 256)

    def test_modulation_weights_and_positions(self) -> None:
        w = pvrtc.encode_word(RED_A, BLUE_B, mod32(), False)
        img = pvrtc.decode_pvrtc1_4bpp(make_tex([w]), 16, 16)
        expect = {
            0: (255, 0, 0),
            1: (159, 0, 95),
            2: (95, 0, 159),
            3: (0, 0, 255),
        }
        for y in range(16):
            for x in range(16):
                m = MOD_PATTERN[(x % 4) + 4 * (y % 4)]
                off = (y * 16 + x) * 4
                self.assertEqual(tuple(img[off : off + 3]), expect[m], f"pixel {x},{y}")
                self.assertEqual(img[off + 3], 255)

    def test_punchthrough_alpha_zero(self) -> None:
        w = pvrtc.encode_word(RED_A, BLUE_B, mod32([2] * 16), True)
        img = pvrtc.decode_pvrtc1_4bpp(make_tex([w]), 16, 16)
        self.assertEqual(img, bytes([127, 0, 127, 0]) * 256)

    def test_short_data_rejected(self) -> None:
        with self.assertRaises(ValueError):
            pvrtc.decode_pvrtc1_4bpp(b"\x00" * 8, 16, 16)


if __name__ == "__main__":
    unittest.main()
