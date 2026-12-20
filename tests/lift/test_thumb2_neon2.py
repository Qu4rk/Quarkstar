"""Thumb-2 extra NEON data-processing/permute/replicate tests.

Encodings verified with clang --target=armv7-apple-ios -mthumb -march=armv7-a
-mfpu=neon; differential tests compare interpreter and compiled lifted C.
"""

from __future__ import annotations

import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from lifter import emit_c, interpret, thumb  # noqa: E402

ARENA = 65536
CLANG = shutil.which("clang")

ENCODINGS = [
    (("neon_vmvn", 3, 4, 0), [0xFFB0, 0x3584]),
    (("neon_vmvn", 6, 8, 1), [0xFFB0, 0x65C8]),
    (("neon_vmvn", 1, 2, 0), [0xFFB0, 0x1582]),
    (("neon_vrev", 0, 0, 8, 16, 0), [0xFFB0, 0x0100]),
    (("neon_vrev", 1, 2, 8, 16, 0), [0xFFB0, 0x1102]),
    (("neon_vrev", 3, 4, 16, 32, 0), [0xFFB4, 0x3084]),
    (("neon_vrev", 21, 21, 32, 64, 0), [0xFFF8, 0x5025]),
    (("neon_vrev", 4, 6, 32, 64, 1), [0xFFB8, 0x4046]),
    (("neon_vrev", 0, 1, 8, 64, 0), [0xFFB0, 0x0001]),
    (("neon_vrev", 0, 1, 16, 64, 0), [0xFFB4, 0x0001]),
    (("neon_vrev", 0, 1, 8, 32, 0), [0xFFB0, 0x0081]),
    (("neon_vrsqrte", 3, 4, 0), [0xFFBB, 0x3584]),
    (("neon_vrecpe", 3, 4, 0), [0xFFBB, 0x3504]),
    (("neon_vrsqrte", 0, 0, 0), [0xFFBB, 0x0580]),
    (("neon_vrecpe", 0, 0, 0), [0xFFBB, 0x0500]),
    (("neon_vdup", 0, 1, 8, 0, 0), [0xFFB1, 0x0C01]),
    (("neon_vdup", 0, 1, 8, 7, 0), [0xFFBF, 0x0C01]),
    (("neon_vdup", 2, 3, 16, 0, 0), [0xFFB2, 0x2C03]),
    (("neon_vdup", 2, 3, 16, 3, 0), [0xFFBE, 0x2C03]),
    (("neon_vdup", 4, 5, 32, 0, 0), [0xFFB4, 0x4C05]),
    (("neon_vdup", 4, 5, 32, 1, 0), [0xFFBC, 0x4C05]),
    (("neon_vdup", 0, 1, 8, 3, 1), [0xFFB7, 0x0C41]),
    (("neon_vdup", 4, 3, 16, 3, 1), [0xFFBE, 0x4C43]),
    (("neon_vdup", 8, 5, 32, 1, 1), [0xFFBC, 0x8C45]),
    (("neon_vdup", 0, 17, 32, 0, 0), [0xFFB4, 0x0C21]),
    (("neon_vdup", 0, 20, 8, 5, 1), [0xFFBB, 0x0C64]),
    (("neon_vmovn", 0, 2, 16), [0xFFB2, 0x0202]),
    (("neon_vmovn", 0, 2, 32), [0xFFB6, 0x0202]),
    (("neon_vmovn", 0, 2, 64), [0xFFBA, 0x0202]),
    (("neon_vmovn", 16, 2, 16), [0xFFF2, 0x0202]),
    (("neon_vmovn", 16, 2, 32), [0xFFF6, 0x0202]),
    (("neon_vmovn", 16, 2, 64), [0xFFFA, 0x0202]),
    (("neon_vcmp0", 0, 1, "gt", 0), [0xFFB9, 0x0401]),
    (("neon_vcmp0", 0, 1, "lt", 0), [0xFFB9, 0x0601]),
    (("neon_vcmp0", 0, 1, "eq", 0), [0xFFB9, 0x0501]),
    (("neon_vcmp0", 0, 1, "ge", 0), [0xFFB9, 0x0481]),
    (("neon_vcmp0", 0, 1, "le", 0), [0xFFB9, 0x0581]),
    (("neon_vcmp0", 0, 2, "gt", 1), [0xFFB9, 0x0442]),
    (("neon_vcmp0", 0, 2, "eq", 1), [0xFFB9, 0x0542]),
    (("neon_vcmp0", 16, 31, "gt", 0), [0xFFF9, 0x042F]),
    (("neon_vtrn", 0, 1, 8, 0), [0xFFB2, 0x0081]),
    (("neon_vtrn", 0, 1, 16, 0), [0xFFB6, 0x0081]),
    (("neon_vtrn", 0, 1, 32, 0), [0xFFBA, 0x0081]),
    (("neon_vtrn", 0, 2, 8, 1), [0xFFB2, 0x00C2]),
    (("neon_vtrn", 16, 17, 16, 0), [0xFFF6, 0x00A1]),
    (("neon_vtrn", 2, 4, 32, 1), [0xFFBA, 0x20C4]),
    (("neon_vzip", 0, 1, 8, 0), [0xFFB2, 0x0181]),
    (("neon_vzip", 0, 1, 16, 0), [0xFFB6, 0x0181]),
    (("neon_vzip", 0, 2, 8, 1), [0xFFB2, 0x01C2]),
    (("neon_vzip", 2, 4, 16, 1), [0xFFB6, 0x21C4]),
    (("neon_vzip", 2, 16, 32, 1), [0xFFBA, 0x21E0]),
    (("neon_vuzp", 0, 1, 8, 0), [0xFFB2, 0x0101]),
    (("neon_vuzp", 0, 1, 16, 0), [0xFFB6, 0x0101]),
    (("neon_vuzp", 0, 2, 8, 1), [0xFFB2, 0x0142]),
    (("neon_vuzp", 2, 4, 16, 1), [0xFFB6, 0x2144]),
    (("neon_vtrn", 10, 22, 32, 0), [0xFFBA, 0xA0A6]),
    (("neon_vzip", 0, 2, 32, 1), [0xFFBA, 0x01C2]),
    (("neon_vuzp", 0, 2, 32, 1), [0xFFBA, 0x0142]),
    (("neon_vext", 16, 0, 8, 12, 1), [0xEFF0, 0x0C48]),
    (("neon_vext", 16, 16, 0, 8, 1), [0xEFF0, 0x08C0]),
    (("neon_vext", 0, 1, 2, 7, 0), [0xEFB1, 0x0702]),
    (("neon_vext", 1, 2, 3, 4, 0), [0xEFB2, 0x1403]),
    (("neon_vext", 16, 17, 18, 1, 0), [0xEFF1, 0x01A2]),
    (("neon_vext", 0, 2, 4, 0, 1), [0xEFB2, 0x0044]),
    (("neon_vext", 0, 2, 4, 8, 1), [0xEFB2, 0x0844]),
    (("neon_vext", 0, 16, 2, 1, 0), [0xEFB0, 0x0182]),
    (("neon_vext", 0, 16, 4, 1, 1), [0xEFB0, 0x01C4]),
    (("neon_vext", 0, 2, 16, 1, 1), [0xEFB2, 0x0160]),
    (("neon_vext", 0, 1, 16, 1, 0), [0xEFB1, 0x0120]),
    (("neon_vaddl", 0, 1, 2, 8, 1), [0xFF81, 0x0002]),
    (("neon_vaddl", 0, 1, 2, 8, 0), [0xEF81, 0x0002]),
    (("neon_vaddl", 0, 1, 2, 16, 1), [0xFF91, 0x0002]),
    (("neon_vaddl", 0, 1, 2, 16, 0), [0xEF91, 0x0002]),
    (("neon_vaddl", 0, 1, 2, 32, 1), [0xFFA1, 0x0002]),
    (("neon_vaddl", 0, 1, 2, 32, 0), [0xEFA1, 0x0002]),
    (("neon_vaddw", 0, 2, 2, 8, 1), [0xFF82, 0x0102]),
    (("neon_vaddw", 0, 2, 2, 8, 0), [0xEF82, 0x0102]),
    (("neon_vaddw", 0, 2, 2, 16, 1), [0xFF92, 0x0102]),
    (("neon_vaddw", 0, 2, 2, 16, 0), [0xEF92, 0x0102]),
    (("neon_vsubw", 0, 2, 2, 16, 0), [0xEF92, 0x0302]),
    (("neon_vaddl", 20, 16, 20, 8, 1), [0xFFC0, 0x40A4]),
    (("neon_vaddl", 6, 4, 5, 16, 0), [0xEF94, 0x6005]),
    (("neon_vaddw", 20, 22, 12, 8, 1), [0xFFC6, 0x418C]),
    (("neon_vaddw", 6, 8, 5, 16, 0), [0xEF98, 0x6105]),
    (("neon_vsubw", 6, 8, 5, 8, 1), [0xFF88, 0x6305]),
    (("neon_vsubl", 6, 4, 5, 8, 1), [0xFF84, 0x6205]),
    (("neon_vshrn", 0, 2, 16, 1), [0xEF8F, 0x0812]),
    (("neon_vshrn", 0, 2, 32, 1), [0xEF9F, 0x0812]),
    (("neon_vshrn", 0, 2, 64, 1), [0xEFBF, 0x0812]),
    (("neon_vshrn", 0, 2, 16, 8), [0xEF88, 0x0812]),
    (("neon_vshrn", 0, 2, 32, 16), [0xEF90, 0x0812]),
    (("neon_vshrn", 0, 2, 64, 32), [0xEFA0, 0x0812]),
    (("neon_vshrn", 16, 2, 16, 1), [0xEFCF, 0x0812]),
    (("neon_vshrn", 0, 18, 16, 8), [0xEF88, 0x0832]),
    (("neon_vmla_f32_scalar", 3, 4, 5, 0, 0), [0xEFA4, 0x3145]),
    (("neon_vmla_f32_scalar", 3, 4, 5, 1, 0), [0xEFA4, 0x3165]),
    (("neon_vmls_f32_scalar", 3, 4, 5, 1, 0), [0xEFA4, 0x3565]),
    (("neon_vmla_f32_scalar", 10, 2, 0, 0, 1), [0xFFA2, 0xA140]),
    (("neon_vmls_f32_scalar", 10, 2, 0, 1, 1), [0xFFA2, 0xA560]),
    (("neon_vmul_f32_scalar", 3, 4, 5, 0, 0), [0xEFA4, 0x3945]),
    (("neon_vmul_f32_scalar", 18, 18, 10, 0, 1), [0xFFE2, 0x29CA]),
    (("neon_vmla_f32_scalar", 16, 17, 5, 0, 0), [0xEFE1, 0x01C5]),
    (("neon_vmla_f32_scalar", 20, 22, 5, 0, 1), [0xFFE6, 0x41C5]),
    (("neon_vmul_f32_scalar", 20, 22, 5, 1, 1), [0xFFE6, 0x49E5]),
    (("neon_vmla_i", 3, 4, 5, 32, 0), [0xEF24, 0x3905]),
    (("neon_vmls_i", 3, 4, 5, 32, 0), [0xFF24, 0x3905]),
    (("neon_vmla_i", 3, 4, 5, 16, 0), [0xEF14, 0x3905]),
    (("neon_vmls_i", 3, 4, 5, 16, 0), [0xFF14, 0x3905]),
    (("neon_vmla_i", 16, 17, 18, 32, 0), [0xEF61, 0x09A2]),
    (("neon_vshl_reg", 0, 2, 1, 8, False, 0), [0xEF02, 0x0401]),
    (("neon_vshl_reg", 0, 2, 1, 16, False, 0), [0xEF12, 0x0401]),
    (("neon_vshl_reg", 0, 2, 1, 32, False, 0), [0xEF22, 0x0401]),
    (("neon_vshl_reg", 0, 2, 1, 64, False, 0), [0xEF32, 0x0401]),
    (("neon_vshl_reg", 0, 2, 1, 8, True, 0), [0xFF02, 0x0401]),
    (("neon_vshl_reg", 0, 2, 1, 32, True, 0), [0xFF22, 0x0401]),
    (("neon_vshl_reg", 4, 8, 6, 32, False, 1), [0xEF28, 0x4446]),
    (("neon_vshl_reg", 20, 20, 18, 64, True, 1), [0xFF74, 0x44E2]),
    (("neon_vtst", 0, 1, 2, 8, 0), [0xEF01, 0x0812]),
    (("neon_vtst", 0, 1, 2, 16, 0), [0xEF11, 0x0812]),
    (("neon_vtst", 0, 1, 2, 32, 0), [0xEF21, 0x0812]),
    (("neon_vtst", 0, 2, 4, 32, 1), [0xEF22, 0x0854]),
    (("neon_vcgt_i", 0, 1, 2, 8, False, 0), [0xEF01, 0x0302]),
    (("neon_vcgt_i", 0, 1, 2, 16, False, 0), [0xEF11, 0x0302]),
    (("neon_vcgt_i", 0, 1, 2, 32, False, 0), [0xEF21, 0x0302]),
    (("neon_vcgt_i", 0, 1, 2, 8, True, 0), [0xFF01, 0x0302]),
    (("neon_vcgt_i", 0, 2, 4, 32, True, 1), [0xFF22, 0x0344]),
    (("neon_vcge_i", 0, 1, 2, 32, False, 0), [0xEF21, 0x0312]),
    (("neon_vceq_i", 0, 1, 2, 8, 0), [0xFF01, 0x0812]),
    (("neon_vceq_i", 0, 1, 2, 16, 0), [0xFF11, 0x0812]),
    (("neon_vceq_i", 0, 1, 2, 32, 0), [0xFF21, 0x0812]),
    (("neon_vcgt_f32", 0, 1, 2, 0), [0xFF21, 0x0E02]),
    (("neon_vcge_f32", 0, 1, 2, 0), [0xFF01, 0x0E02]),
    (("neon_vceq_f32", 0, 1, 2, 0), [0xEF01, 0x0E02]),
    (("neon_vcgt_f32", 0, 2, 4, 1), [0xFF22, 0x0E44]),
    (("neon_vrecps_f32", 0, 1, 2, 0), [0xEF01, 0x0F12]),
    (("neon_vrecps_f32", 0, 2, 4, 1), [0xEF02, 0x0F54]),
    (("neon_vrsqrts_f32", 0, 1, 2, 0), [0xEF21, 0x0F12]),
    (("neon_vpadd_f32", 0, 1, 2), [0xFF01, 0x0D02]),
    (("neon_vpadd_f32", 16, 2, 3), [0xFF42, 0x0D03]),
    (("neon_vpadd_i", 0, 1, 2, 8), [0xEF01, 0x0B12]),
    (("neon_vpadd_i", 0, 1, 2, 16), [0xEF11, 0x0B12]),
    (("neon_vpadd_i", 0, 1, 2, 32), [0xEF21, 0x0B12]),
    (("neon_vpadd_i", 22, 22, 23, 32), [0xEF66, 0x6BB7]),
    (("neon_vpmax_f32", 20, 18, 18), [0xFF42, 0x4FA2]),
    (("neon_vpmin_f32", 22, 20, 20), [0xFF64, 0x6FA4]),
    (("neon_vpmax_f32", 0, 1, 2), [0xFF01, 0x0F02]),
    (("neon_vpmin_f32", 0, 1, 2), [0xFF21, 0x0F02]),
    (("neon_vpmax_i", 0, 1, 2, 8, False), [0xEF01, 0x0A02]),
    (("neon_vpmax_i", 0, 1, 2, 16, False), [0xEF11, 0x0A02]),
    (("neon_vpmax_i", 0, 1, 2, 32, False), [0xEF21, 0x0A02]),
    (("neon_vpmax_i", 0, 1, 2, 8, True), [0xFF01, 0x0A02]),
    (("neon_vpmin_i", 0, 1, 2, 32, True), [0xFF21, 0x0A12]),
    (("uxtb16", 3, 3, 1), [0xFA3F, 0xF393]),
    (("uxtb", 1, 2, 1), [0xFA5F, 0xF192]),
    (("sxtb16", 2, 2, 3), [0xFA2F, 0xF2B2]),
    (("sxth", 3, 4, 2), [0xFA0F, 0xF3A4]),
    (("vld1_replicate", 8, 0, 0), [0xF9A0, 0x0C0F]),
    (("vld1_replicate", 16, 0, 0), [0xF9A0, 0x0C4F]),
    (("vld1_replicate", 16, 0, 0, 15, 1), [0xF9A0, 0x0C5F]),
    (("vld1_replicate", 32, 0, 0), [0xF9A0, 0x0C8F]),
    (("vld1_replicate", 32, 0, 0, 15, 1), [0xF9A0, 0x0C9F]),
    (("vld1_replicate", 8, 16, 0), [0xF9E0, 0x0C0F]),
    (("vld1_replicate", 32, 0, 0, 13, 1), [0xF9A0, 0x0C9D]),
    (("vld1_replicate", 32, 0, 0, 3, 0), [0xF9A0, 0x0C83]),
    (("vld1_replicate", 32, 16, 2, 15, 0, 2), [0xF9E2, 0x0CAF]),
    (("vld1_replicate", 32, 16, 2, 15, 1, 2), [0xF9E2, 0x0CBF]),
    (("vld1_replicate", 32, 16, 2, 13, 1, 2), [0xF9E2, 0x0CBD]),
    (("vld1_replicate", 32, 16, 2, 3, 0, 2), [0xF9E2, 0x0CA3]),
    (("vld1_replicate", 8, 3, 7, 8, 0, 2), [0xF9A7, 0x3C28]),
    (("vld1_replicate", 16, 2, 5, 15, 0), [0xF9A5, 0x2C4F]),
    (("neon_vmul_i_scalar", 3, 4, 5, 0, 0, 16), [0xEF94, 0x3845]),
    (("neon_vmul_i_scalar", 3, 4, 5, 1, 0, 16), [0xEF94, 0x384D]),
    (("neon_vmul_i_scalar", 3, 4, 5, 2, 0, 16), [0xEF94, 0x3865]),
    (("neon_vmul_i_scalar", 3, 4, 5, 3, 0, 16), [0xEF94, 0x386D]),
    (("neon_vmul_i_scalar", 3, 4, 7, 3, 0, 16), [0xEF94, 0x386F]),
    (("neon_vmul_i_scalar", 3, 4, 5, 0, 0, 32), [0xEFA4, 0x3845]),
    (("neon_vmul_i_scalar", 3, 4, 5, 1, 0, 32), [0xEFA4, 0x3865]),
    (("neon_vmla_i_scalar", 3, 4, 5, 0, 0, 32), [0xEFA4, 0x3045]),
    (("neon_vmla_i_scalar", 3, 4, 5, 1, 0, 32), [0xEFA4, 0x3065]),
    (("neon_vmls_i_scalar", 3, 4, 5, 0, 0, 32), [0xEFA4, 0x3445]),
    (("neon_vmls_i_scalar", 3, 4, 5, 1, 0, 32), [0xEFA4, 0x3465]),
    (("neon_vmla_i_scalar", 3, 4, 7, 3, 0, 16), [0xEF94, 0x306F]),
    (("neon_vmul_i_scalar", 0, 2, 2, 1, 1, 32), [0xFFA2, 0x0862]),
    (("neon_vmul_i_scalar", 0, 2, 3, 1, 1, 16), [0xFF92, 0x084B]),
    (("neon_vcmp0_i", 0, 1, "eq", 8, 0), [0xFFB1, 0x0101]),
    (("neon_vcmp0_i", 0, 1, "eq", 16, 0), [0xFFB5, 0x0101]),
    (("neon_vcmp0_i", 0, 1, "eq", 32, 0), [0xFFB9, 0x0101]),
    (("neon_vcmp0_i", 0, 1, "ge", 8, 0), [0xFFB1, 0x0081]),
    (("neon_vcmp0_i", 0, 1, "gt", 8, 0), [0xFFB1, 0x0001]),
    (("neon_vcmp0_i", 0, 1, "le", 8, 0), [0xFFB1, 0x0181]),
    (("neon_vcmp0_i", 0, 1, "lt", 8, 0), [0xFFB1, 0x0201]),
    (("neon_vcmp0_i", 0, 2, "eq", 32, 1), [0xFFB9, 0x0142]),
    (("neon_vcmp0_i", 0, 2, "ge", 32, 1), [0xFFB9, 0x00C2]),
    (("neon_vcmp0_i", 0, 2, "gt", 32, 1), [0xFFB9, 0x0042]),
    (("neon_vcmp0_i", 0, 2, "le", 32, 1), [0xFFB9, 0x01C2]),
    (("neon_vcmp0_i", 0, 2, "lt", 32, 1), [0xFFB9, 0x0242]),
    (("neon_vcmp0_i", 30, 0, "eq", 16, 0), [0xFFF5, 0xE100]),
    (("neon_vcvt_s32_f32_fix", 18, 6, 15, 1), [0xEFF1, 0x2F56]),
    (("neon_vcvt_s32_f32_fix", 18, 6, 5, 1), [0xEFFB, 0x2F56]),
    (("neon_vcvt_u32_f32_fix", 18, 6, 5, 1), [0xFFFB, 0x2F56]),
    (("neon_vcvt_f32_s32_fix", 18, 6, 5, 1), [0xEFFB, 0x2E56]),
    (("neon_vcvt_f32_u32_fix", 18, 6, 5, 1), [0xFFFB, 0x2E56]),
    (("neon_vcvt_s32_f32_fix", 0, 1, 1, 0), [0xEFBF, 0x0F11]),
    (("neon_vcvt_s32_f32_fix", 0, 1, 32, 0), [0xEFA0, 0x0F11]),
    (("neon_vmull", 0, 0, 0, 8, 1), [0xFF80, 0x0C00]),
    (("neon_vmull", 0, 0, 0, 16, 1), [0xFF90, 0x0C00]),
    (("neon_vmull", 0, 0, 0, 32, 1), [0xFFA0, 0x0C00]),
    (("neon_vmull", 0, 0, 0, 16, 0), [0xEF90, 0x0C00]),
    (("neon_vmull", 14, 16, 5, 16, 1), [0xFF90, 0xEC85]),
    (("neon_vmull", 14, 0, 5, 16, 1), [0xFF90, 0xEC05]),
    (("neon_vmull", 14, 17, 5, 16, 1), [0xFF91, 0xEC85]),
    (("neon_vmull", 14, 5, 16, 16, 1), [0xFF95, 0xEC20]),
    (("neon_vmull", 14, 5, 17, 16, 1), [0xFF95, 0xEC21]),
    (("neon_vmull", 16, 5, 6, 16, 1), [0xFFD5, 0x0C06]),
    (("neon_vmlal", 14, 5, 6, 16, 1), [0xFF95, 0xE806]),
    (("neon_vmlsl", 14, 5, 6, 32, 0), [0xEFA5, 0xEA06]),
]


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def float_bytes(vals) -> bytes:
    out = bytearray()
    for v in vals:
        if isinstance(v, int):
            out += (v & 0xFFFFFFFF).to_bytes(4, "little")
        else:
            out += struct.pack("<f", v)
    while len(out) < 256:
        out += b"\x00\x00\x00\x00"
    return bytes(out[:256])


@unittest.skipUnless(CLANG is not None, "clang not available")
class Thumb2Neon2Tests(unittest.TestCase):
    def interpreter_state(self, prog, regs, mem_words, vfp_bytes):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        cpu = interpret.QsCpu()
        for k, v in regs.items():
            cpu.r[k] = v & 0xFFFFFFFF
        cpu.vfp[:] = vfp_bytes
        memory = bytearray(ARENA)
        for addr, val in mem_words.items():
            memory[addr : addr + 4] = (val & 0xFFFFFFFF).to_bytes(4, "little")
        interpret.run(cpu, memory, instrs)
        return tuple(cpu.r), fnv32(bytes(memory)), bytes(cpu.vfp)

    def compiled_state(self, prog, regs, mem_words, vfp_bytes):
        data = thumb.encode(prog)
        instrs = thumb.decode(data)
        csrc = emit_c.emit_c_program(instrs, regs, (0, 0, 0, 0), mem_words, ARENA,
                                     vfp_bytes=vfp_bytes)
        with tempfile.TemporaryDirectory() as td:
            cpath = Path(td) / "lifted.c"
            epath = Path(td) / "lifted"
            cpath.write_text(csrc)
            subprocess.run(
                [CLANG, "-O2", "-ffp-contract=off", "-w", str(cpath), "-o", str(epath), "-lm"],
                check=True,
            )
            out = subprocess.run([str(epath)], check=True, capture_output=True, text=True).stdout
        lines = out.strip().splitlines()
        regs_out = tuple(int(x, 16) for x in lines[0].split())
        cksum = int(lines[2], 16)
        vfp_out = b"".join(int(x, 16).to_bytes(4, "little") for x in lines[3].split())
        return regs_out, cksum, vfp_out

    def check(self, prog, regs=None, mem_words=None, vfp_bytes=None):
        regs = regs or {}
        mem_words = mem_words or {}
        if vfp_bytes is None:
            vfp_bytes = bytes((i * 37 + 11) & 0xFF for i in range(256))
        er, ec, ev = self.interpreter_state(prog, regs, mem_words, vfp_bytes)
        gr, gc, gv = self.compiled_state(prog, regs, mem_words, vfp_bytes)
        self.assertEqual(gr, er)
        self.assertEqual(gc, ec)
        self.assertEqual(gv, ev)

    def test_encodings_match_clang(self) -> None:
        for item, hws in ENCODINGS:
            data = thumb.encode([item])
            got = list(struct.unpack(f"<{len(data) // 2}H", data))
            self.assertEqual(got, hws, f"{item}")

    def test_bkpt_decode(self) -> None:
        d = thumb.decode(bytes.fromhex("00be"))[0]
        self.assertEqual((d["op"], d["imm8"]), ("bkpt", 0))
        d = thumb.decode(bytes.fromhex("ffbe"))[0]
        self.assertEqual((d["op"], d["imm8"]), ("bkpt", 255))

    def test_decode_fields(self) -> None:
        d = thumb.decode(thumb.encode([("neon_vext", 16, 0, 8, 12, 1)]))[0]
        self.assertEqual((d["op"], d["vd"], d["vn"], d["vm"], d["byte_off"], d["q"]),
                         ("neon_vext", 16, 0, 8, 12, 1))
        d = thumb.decode(thumb.encode([("vld1_replicate", 32, 0, 0, 3, 0)]))[0]
        self.assertEqual((d["op"], d["elem_size"], d["vd"], d["rn"], d["rm"], d["wback"],
                          d["register_index"]),
                         ("vld1_replicate", 32, 0, 0, 3, True, True))
        d = thumb.decode(thumb.encode([("uxtb16", 3, 3, 1)]))[0]
        self.assertEqual((d["op"], d["kind"], d["rd"], d["rn"], d["rm"], d["rotate"]),
                         ("ext", "uxtb16", 3, 15, 3, 1))
        d = thumb.decode(thumb.encode([("vld1_replicate", 32, 16, 2, 15, 1, 2)]))[0]
        self.assertEqual((d["op"], d["elem_size"], d["vd"], d["count"], d["rn"], d["rm"],
                          d["align"], d["wback"], d["register_index"]),
                         ("vld1_replicate", 32, 16, 2, 2, 15, 1, False, False))
        d = thumb.decode(thumb.encode([("neon_vmla_i_scalar", 3, 4, 7, 3, 0, 16)]))[0]
        self.assertEqual((d["op"], d["vd"], d["vn"], d["vm"], d["lane"], d["bits"], d["q"]),
                         ("neon_vmla_i_scalar", 3, 4, 7, 3, 16, 0))
        d = thumb.decode(thumb.encode([("neon_vcvt_u32_f32_fix", 18, 6, 5, 1)]))[0]
        self.assertEqual((d["op"], d["vd"], d["vm"], d["fbits"], d["q"]),
                         ("neon_vcvt_u32_f32_fix", 18, 6, 5, 1))

    def test_differential_cvt_fixed(self) -> None:
        vals = [
            0.0, 0.5, -0.5, 1.0, -1.0, 123.9, -123.9, 255.99, -255.99,
            32767.9, -32768.5, 1.0e6, -1.0e6, 1.0e9, -1.0e9, 0x7F7FFFFF,
            -0x7F7FFFFF, 2147483648.0, -2147483648.0, 4294967296.0,
            0x3F800000, 0xBF800000, 0x00000001, 0x7FC00000,
        ]
        vfp = float_bytes(vals)
        prog = [
            ("neon_vcvt_s32_f32_fix", 0, 2, 8, 0),
            ("neon_vcvt_u32_f32_fix", 2, 2, 8, 0),
            ("neon_vcvt_f32_s32_fix", 4, 0, 8, 0),
            ("neon_vcvt_f32_u32_fix", 6, 2, 8, 0),
            ("neon_vcvt_s32_f32_fix", 8, 4, 15, 1),
            ("neon_vcvt_u32_f32_fix", 12, 4, 1, 1),
            ("neon_vcvt_f32_s32_fix", 16, 8, 15, 1),
            ("neon_vcvt_f32_u32_fix", 20, 12, 31, 1),
            ("bx", 14),
        ]
        self.check(prog, {14: 0}, {}, vfp)

    def test_differential_long_mul(self) -> None:
        vfp = bytes((i * 53 + 7) & 0xFF for i in range(256))
        prog = [
            ("neon_vmull", 0, 2, 4, 8, 1),
            ("neon_vmull", 2, 4, 6, 16, 0),
            ("neon_vmull", 4, 6, 8, 32, 1),
            ("neon_vmlal", 8, 10, 12, 16, 0),
            ("neon_vmlsl", 10, 12, 14, 32, 1),
            ("neon_vmull", 12, 12, 14, 8, 0),
            ("neon_vmlal", 14, 14, 0, 16, 1),
            ("bx", 14),
        ]
        self.check(prog, {14: 0}, {}, vfp)

    def test_invalid_forms(self) -> None:
        with self.assertRaises(ValueError):
            thumb.decode(struct.pack("<2H", 0xEFB0, 0x0802))  # VEXT byte offset 8 for D
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vdup", 0, 1, 8, 8, 0)])
        with self.assertRaises(AssertionError):
            thumb.encode([("neon_vshrn", 0, 2, 16, 0)])

    def test_differential_int_misc(self) -> None:
        regs = {14: 0}
        prog = [
            ("neon_vmvn", 3, 4, 0),
            ("neon_vrev", 5, 6, 8, 16, 0),
            ("neon_vrev", 7, 8, 8, 32, 0),
            ("neon_vrev", 9, 10, 8, 64, 0),
            ("neon_vrev", 11, 12, 16, 32, 0),
            ("neon_vrev", 13, 14, 32, 64, 0),
            ("neon_vdup", 0, 15, 8, 3, 1),
            ("neon_vdup", 4, 15, 16, 1, 1),
            ("neon_vdup", 8, 15, 32, 1, 1),
            ("neon_vmovn", 16, 2, 16),
            ("neon_vmovn", 17, 4, 32),
            ("neon_vmovn", 18, 6, 64),
            ("neon_vtrn", 0, 2, 8, 1),
            ("neon_vzip", 4, 6, 16, 1),
            ("neon_vuzp", 8, 10, 32, 1),
            ("neon_vtrn", 20, 22, 32, 0),
            ("neon_vzip", 24, 26, 8, 0),
            ("neon_vuzp", 28, 30, 16, 0),
            ("neon_vext", 0, 2, 4, 5, 1),
            ("neon_vext", 16, 18, 20, 3, 0),
            ("neon_vaddl", 0, 1, 2, 8, 1),
            ("neon_vaddl", 2, 3, 4, 16, 0),
            ("neon_vsubl", 4, 5, 6, 32, 1),
            ("neon_vaddw", 6, 8, 5, 8, 1),
            ("neon_vsubw", 8, 10, 7, 16, 0),
            ("neon_vshrn", 11, 12, 16, 1),
            ("neon_vshrn", 13, 14, 32, 16),
            ("neon_vshrn", 15, 16, 64, 32),
            ("neon_vmla_i", 0, 2, 4, 32, 1),
            ("neon_vmls_i", 0, 2, 4, 16, 1),
            ("neon_vmla_i", 8, 10, 12, 8, 0),
            ("neon_vmls_i", 14, 2, 4, 32, 0),
            ("neon_vshl_reg", 0, 2, 4, 8, False, 0),
            ("neon_vshl_reg", 2, 4, 6, 16, True, 0),
            ("neon_vshl_reg", 4, 6, 8, 32, False, 1),
            ("neon_vshl_reg", 8, 10, 12, 64, True, 1),
            ("neon_vtst", 0, 2, 4, 32, 1),
            ("neon_vceq_i", 4, 6, 8, 16, 1),
            ("neon_vcgt_i", 8, 10, 12, 32, True, 0),
            ("neon_vcge_i", 14, 2, 4, 8, False, 0),
            ("neon_vpadd_i", 0, 2, 4, 16),
            ("neon_vpmax_i", 2, 4, 6, 8, False),
            ("neon_vpmin_i", 4, 6, 8, 32, True),
            ("neon_vcmp0_i", 0, 2, "eq", 8, 0),
            ("neon_vcmp0_i", 2, 4, "gt", 16, 0),
            ("neon_vcmp0_i", 4, 6, "ge", 32, 1),
            ("neon_vcmp0_i", 8, 10, "le", 16, 1),
            ("neon_vcmp0_i", 12, 14, "lt", 8, 1),
            ("neon_vmla_i_scalar", 18, 2, 4, 0, 0, 16),
            ("neon_vmls_i_scalar", 20, 4, 5, 3, 1, 16),
            ("neon_vmul_i_scalar", 24, 6, 8, 1, 1, 32),
            ("neon_vmla_i_scalar", 28, 10, 2, 0, 0, 32),
            ("bx", 14),
        ]
        self.check(prog, regs)

    def test_differential_float_ops(self) -> None:
        vals = [
            0x00000000, 0x80000000, 0x3F800000, 0xBF800000,
            0x40000000, 0x3F000000, 0xC0000000, 0x40400000,
            0x7F800000, 0xFF800000, 0x7FC00000, 0x3EAAAAAB,
            0x00000001, 0x80000001, 0x7F7FFFFF, 0x00800000,
            0xBF000000, 0x41200000, 0x3DCCCCCD, 0x3E800000,
            0x7FA00000, 0x00000000, 0x3F800000, 0xBF800000,
        ] * 6
        vfp = float_bytes(vals[:64])
        regs = {14: 0}
        prog = [
            ("neon_vrecpe", 0, 2, 0),
            ("neon_vrsqrte", 2, 4, 0),
            ("neon_vrecpe", 4, 6, 1),
            ("neon_vrsqrte", 8, 10, 1),
            ("neon_vcmp0", 0, 2, "gt", 0),
            ("neon_vcmp0", 2, 4, "ge", 1),
            ("neon_vcmp0", 4, 6, "eq", 0),
            ("neon_vcmp0", 6, 8, "le", 1),
            ("neon_vcmp0", 8, 10, "lt", 0),
            ("neon_vcgt_f32", 12, 2, 4, 0),
            ("neon_vcge_f32", 14, 6, 8, 1),
            ("neon_vceq_f32", 16, 10, 12, 0),
            ("neon_vrecps_f32", 18, 2, 4, 0),
            ("neon_vrsqrts_f32", 20, 6, 8, 1),
            ("neon_vpadd_f32", 22, 2, 4),
            ("neon_vpmax_f32", 24, 6, 8),
            ("neon_vpmin_f32", 26, 10, 12),
            ("neon_vmla_f32_scalar", 28, 30, 3, 0, 0),
            ("neon_vmls_f32_scalar", 30, 2, 3, 1, 0),
            ("neon_vmul_f32_scalar", 0, 4, 5, 0, 1),
            ("neon_vmla_f32_scalar", 2, 6, 7, 1, 1),
            ("bx", 14),
        ]
        self.check(prog, regs, {}, vfp)

    def test_differential_replicate(self) -> None:
        regs = {0: 0x100, 1: 0x140, 2: 0x180, 3: 2, 4: 0x40, 14: 0}
        mem = {0x100: 0x44332211, 0x140: 0x88776655, 0x180: 0xCCBBAA99}
        prog = [
            ("vld1_replicate", 8, 0, 0),
            ("vld1_replicate", 16, 2, 0, 15, 1),
            ("vld1_replicate", 32, 4, 0, 1, 0),
            ("vld1_replicate", 32, 6, 1, 2, 0),
            ("vld1_replicate", 16, 8, 2, 13, 1),
            ("vld1_replicate", 8, 3, 0, 15, 0, 2),
            ("vld1_replicate", 16, 10, 1, 2, 0, 2),
            ("vld1_replicate", 32, 12, 1, 4, 0, 2),
            ("bx", 14),
        ]
        self.check(prog, regs, mem)

    def test_differential_ext_rotate(self) -> None:
        regs = {0: 0x12345678, 1: 0xAABBCCDD, 2: 0x89ABCDEF, 3: 0x76543210, 14: 0}
        prog = [
            ("uxtb16", 4, 0, 1),
            ("uxtb", 5, 1, 1),
            ("sxtb16", 6, 2, 3),
            ("sxth", 7, 3, 2),
            ("sxtab", 8, 4, 5, 1),
            ("bx", 14),
        ]
        self.check(prog, regs)


if __name__ == "__main__":
    unittest.main()
