"""Software PVRTC1 4bpp decoder model (Phase 2 Spike 4 sub-spike).

Implements the Khronos Data Format Specification PVRTC1 4bpp reconstruction
(Khronos DataFormat 1.4 §24.2) for original synthetic texture fixtures. This is
a scalar reference model for the texture transcode path; no game assets are
embedded or read here.
"""

from __future__ import annotations

from dataclasses import dataclass

MOD_WEIGHTS_STANDARD = (0, 3, 5, 8)
MOD_WEIGHTS_PUNCHTHROUGH = (0, 4, 4, 8)


@dataclass(frozen=True)
class Pvrtc1Word:
    """Decoded fields of one PVRTC1 4bpp 64-bit word."""

    color_a: tuple[int, int, int, int]  # expanded 5-bit RGB / 4-bit alpha
    color_b: tuple[int, int, int, int]
    modulation: int  # 32 bits, 2 bits per pixel (offset 0..3 x 0..3)
    punchthrough: bool


def _expand4_to_5(v: int) -> int:
    return (v << 1) | (v >> 3)


def _expand3_to_5(v: int) -> int:
    return (v << 2) | (v >> 1)


def decode_word(word: int) -> Pvrtc1Word:
    if not 0 <= word < (1 << 64):
        raise ValueError("word must be 64-bit")
    # Color A: bits 47..32. Color B: bits 63..48.
    seg_a = (word >> 32) & 0xFFFF
    seg_b = (word >> 48) & 0xFFFF
    m_flag = (word >> 32) & 1

    op_a = (seg_a >> 15) & 1
    if op_a:
        a_a = 15
        r_a = (seg_a >> 10) & 0x1F
        g_a = (seg_a >> 5) & 0x1F
        b_a = _expand4_to_5((seg_a >> 1) & 0xF)
    else:
        a_a = ((seg_a >> 12) & 0x7) << 1
        r_a = _expand4_to_5((seg_a >> 8) & 0xF)
        g_a = _expand4_to_5((seg_a >> 4) & 0xF)
        b_a = _expand3_to_5((seg_a >> 1) & 0x7)

    op_b = (seg_b >> 15) & 1
    if op_b:
        a_b = 15
        r_b = (seg_b >> 10) & 0x1F
        g_b = (seg_b >> 5) & 0x1F
        b_b = seg_b & 0x1F
    else:
        a_b = ((seg_b >> 12) & 0x7) << 1
        r_b = _expand4_to_5((seg_b >> 8) & 0xF)
        g_b = _expand4_to_5((seg_b >> 4) & 0xF)
        b_b = _expand4_to_5(seg_b & 0xF)

    return Pvrtc1Word(
        color_a=(a_a, r_a, g_a, b_a),
        color_b=(a_b, r_b, g_b, b_b),
        modulation=word & 0xFFFFFFFF,
        punchthrough=bool(m_flag),
    )


def encode_word(
    color_a: tuple[int, int, int, int],
    color_b: tuple[int, int, int, int],
    modulation: int,
    punchthrough: bool = False,
    *,
    a_opaque: bool = True,
    b_opaque: bool = True,
) -> int:
    """Encode a synthetic PVRTC1 4bpp word (for fixtures; 4555 channel values)."""
    def seg_a() -> int:
        a, r, g, b = color_a
        if a_opaque:
            return (1 << 15) | ((r & 0x1F) << 10) | ((g & 0x1F) << 5) | (((b >> 1) & 0xF) << 1)
        return (((a >> 1) & 0x7) << 12) | (((r >> 1) & 0xF) << 8) | (((g >> 1) & 0xF) << 4) | (((b >> 2) & 0x7) << 1)

    def seg_b() -> int:
        a, r, g, b = color_b
        if b_opaque:
            return (1 << 15) | ((r & 0x1F) << 10) | ((g & 0x1F) << 5) | (b & 0x1F)
        return ((a >> 1) & 0x7) << 12 | ((r >> 1) & 0xF) << 8 | ((g >> 1) & 0xF) << 4 | ((b >> 1) & 0xF)

    m_flag = 1 if punchthrough else 0
    return ((seg_b() & 0xFFFF) << 48) | (((seg_a() & 0xFFFE) | m_flag) << 32) | (modulation & 0xFFFFFFFF)


def _unpack_pixels(data: bytes, width: int, height: int) -> tuple[int, int, list[int]]:
    if width <= 0 or height <= 0:
        raise ValueError("width and height must be positive")
    blocks_x = (width + 3) // 4
    blocks_y = (height + 3) // 4
    need = blocks_x * blocks_y * 8
    if len(data) < need:
        raise ValueError(f"PVRTC1 4bpp data too short: need {need} bytes, got {len(data)}")
    return blocks_x, blocks_y, [int.from_bytes(data[i * 8 : i * 8 + 8], "little") for i in range(blocks_x * blocks_y)]


def decode_pvrtc1_4bpp(data: bytes, width: int, height: int) -> bytes:
    """Decode PVRTC1 4bpp bytes to RGBA8888 (row-major, y=0 first)."""
    blocks_x, blocks_y, words = _unpack_pixels(data, width, height)
    decoded = [decode_word(w) for w in words]
    out = bytearray(width * height * 4)

    def block_color(bx: int, by: int, color_b: bool) -> tuple[int, int, int, int]:
        w = decoded[(by % blocks_y) * blocks_x + (bx % blocks_x)]
        return w.color_b if color_b else w.color_a

    def scaled_channel(raw: int, alpha: bool) -> int:
        if alpha:
            return raw + (raw >> 4)
        return (raw >> 1) + (raw >> 6)

    for y in range(height):
        ylow = (y - 2) // 4
        yr = (y - 2) - 4 * ylow
        for x in range(width):
            xlow = (x - 2) // 4
            xr = (x - 2) - 4 * xlow
            weights = (
                (4 - xr) * (4 - yr),
                xr * (4 - yr),
                (4 - xr) * yr,
                xr * yr,
            )
            # 2x2 neighborhood of low-resolution samples.
            idxs = ((xlow, ylow), (xlow + 1, ylow), (xlow, ylow + 1), (xlow + 1, ylow + 1))
            a_cols = [block_color(bx, by, False) for bx, by in idxs]
            b_cols = [block_color(bx, by, True) for bx, by in idxs]

            mod_word = decoded[(y // 4) * blocks_x + (x // 4)]
            mod_bits = (mod_word.modulation >> (2 * ((y % 4) * 4 + (x % 4)))) & 0x3
            if mod_word.punchthrough:
                weight = MOD_WEIGHTS_PUNCHTHROUGH[mod_bits]
                punch = mod_bits == 2
            else:
                weight = MOD_WEIGHTS_STANDARD[mod_bits]
                punch = False

            rgba = []
            for ch in (1, 2, 3, 0):  # R, G, B, A; tuple order is (A, R, G, B)
                alpha = ch == 0
                raw_a = sum(a_cols[i][ch] * weights[i] for i in range(4))
                raw_b = sum(b_cols[i][ch] * weights[i] for i in range(4))
                val_a = scaled_channel(raw_a, alpha)
                val_b = scaled_channel(raw_b, alpha)
                val = ((val_a * (8 - weight)) + (val_b * weight)) // 8
                rgba.append(val)
            if punch:
                rgba[3] = 0
            off = (y * width + x) * 4
            out[off : off + 4] = bytes(rgba)
    return bytes(out)
