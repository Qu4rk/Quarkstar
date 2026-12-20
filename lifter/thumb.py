"""Thumb-1 (16-bit) assembler and decoder for the lifter micro-spike subset.

The subset covers the instruction families that exercise the hard parts of
lifting: arithmetic with flags (N/Z/C/V), carry/borrow chains (ADC/SBC),
shift-generated carry, memory load/store, and conditional/unconditional branches.

Supported instructions (assembler name → Thumb-1 encoding):

  movs     Rd, #imm8         00100 RRR IIIIIIII
  cmp_imm  Rn, #imm8         00101 RRR IIIIIIII
  adds_imm Rd, Rn, #imm3     0001110 iii rrr rdd
  subs_imm Rd, Rn, #imm3     0001111 iii rrr rdd
  adds_reg Rd, Rn, Rm        0001100 mmm rrr rdd
  subs_reg Rd, Rn, Rm        0001101 mmm rrr rdd
  adcs     Rd, Rm            010000 0101 mmm rdd
  sbcs     Rd, Rm            010000 0110 mmm rdd
  cmp_reg  Rn, Rm            010000 1010 mmm rnn
  lsls     Rd, Rm, #imm5     00000 iiiii mmm rrr
  lsrs     Rd, Rm, #imm5     00001 iiiii mmm rrr
  asrs     Rd, Rm, #imm5     00010 iiiii mmm rrr
  ldr      Rd, [Rn, #imm5*4] 01101 iiiii rrr rdd
  str      Rd, [Rn, #imm5*4] 01100 iiiii rrr rdd
  b        <cond> <label>    1101 cccc oooooooo   (PC-relative)
  bx       Rm                01000111 0 RRR 000

A program is a list of items: an instruction is a tuple ``(name, ...)`` and a
label is ``("label", name)``. Branch targets are symbolic labels, resolved by the
two-pass assembler.
"""

from __future__ import annotations

import struct

# Condition-code field for the `b` instruction.
COND = {
    "eq": 0, "ne": 1, "cs": 2, "hs": 2, "cc": 3, "lo": 3,
    "mi": 4, "pl": 5, "vs": 6, "vc": 7, "hi": 8, "ls": 9,
    "ge": 10, "lt": 11, "gt": 12, "le": 13, "al": 14,
}


def _reg(v: int, lo: int, hi: int) -> int:
    assert lo <= v <= hi, f"register {v} out of range {lo}..{hi}"
    return v


WIDE_IMM_BASE = {
    "strb_wide": 0xF880, "ldrb_wide": 0xF890,
    "strh_wide": 0xF8A0, "ldrh_wide": 0xF8B0,
    "str_wide": 0xF8C0, "ldr_wide": 0xF8D0,
    "ldrsb_wide": 0xF990, "ldrsh_wide": 0xF9B0,
}
WIDE_REG_BASE = {
    "strb_wide_reg": 0xF800, "ldrb_wide_reg": 0xF810,
    "strh_wide_reg": 0xF820, "ldrh_wide_reg": 0xF830,
    "str_wide_reg": 0xF840, "ldr_wide_reg": 0xF850,
    "ldrsb_wide_reg": 0xF910, "ldrsh_wide_reg": 0xF930,
}
WIDE_SUFFIXES = ("_pre", "_post", "_off8")

# Data-processing (modified immediate): assembler name -> (mdop, S, operand shape).
# mdop: 0 AND, 1 BIC, 2 ORR (MOV alias with Rn=15), 3 ORN (MVN alias),
# 4 EOR, 8 ADD, 10 ADC, 11 SBC, 13 SUB, 14 RSB.
DP_MOD_SPEC = {
    "and_w": (0, 0, "rr"), "ands_w": (0, 1, "rr"),
    "bic_w": (1, 0, "rr"), "bics_w": (1, 1, "rr"),
    "orr_w": (2, 0, "rr"), "orrs_w": (2, 1, "rr"),
    "orn_w": (3, 0, "rr"), "orns_w": (3, 1, "rr"),
    "eor_w": (4, 0, "rr"), "eors_w": (4, 1, "rr"),
    "add_w_imm": (8, 0, "rr"), "adds_w_imm": (8, 1, "rr"),
    "adc_w_imm": (10, 0, "rr"), "adcs_w_imm": (10, 1, "rr"),
    "sbc_w_imm": (11, 0, "rr"), "sbcs_w_imm": (11, 1, "rr"),
    "sub_w_imm": (13, 0, "rr"), "subs_w_imm": (13, 1, "rr"),
    "rsb_w_imm": (14, 0, "rr"), "rsbs_w_imm": (14, 1, "rr"),
    "mov_w_imm": (2, 0, "r"), "movs_w_imm": (2, 1, "r"),
    "mvn_w_imm": (3, 0, "r"), "mvns_w_imm": (3, 1, "r"),
    "cmp_w_imm": (13, 1, "cmp"), "cmn_w_imm": (8, 1, "cmp"),
    "tst_w_imm": (0, 1, "cmp"), "teq_w_imm": (4, 1, "cmp"),
}
DP_MOD_OPS = {0, 1, 2, 3, 4, 8, 10, 11, 13, 14}

# Pack halfword (PKHBT/PKHTB): (mdop=6, TB, shift kind).
PKH_SPEC = {"pkhbt": (0, "lsl"), "pkhtb": (1, "asr")}

# Data-processing (register / shifted register): assembler name -> (mdop, S).
DP_REG_SPEC = {
    "and_w_reg": (0, 0), "ands_w_reg": (0, 1),
    "bic_w_reg": (1, 0), "bics_w_reg": (1, 1),
    "orr_w_reg": (2, 0), "orrs_w_reg": (2, 1),
    "orn_w_reg": (3, 0), "orns_w_reg": (3, 1),
    "eor_w_reg": (4, 0), "eors_w_reg": (4, 1),
    "add_w_reg": (8, 0), "adds_w_reg": (8, 1),
    "adc_w_reg": (10, 0), "adcs_w_reg": (10, 1),
    "sbc_w_reg": (11, 0), "sbcs_w_reg": (11, 1),
    "sub_w_reg": (13, 0), "subs_w_reg": (13, 1),
    "rsb_w_reg": (14, 0), "rsbs_w_reg": (14, 1),
    "mov_w_reg": (2, 0), "movs_w_reg": (2, 1),
    "mvn_w_reg": (3, 0), "mvns_w_reg": (3, 1),
}
DOUBLE_MEM_SPEC = {
    "ldrd": (1, 0, 1), "ldrd_pre": (1, 1, 1), "ldrd_post": (0, 1, 1),
    "strd": (1, 0, 0), "strd_pre": (1, 1, 0), "strd_post": (0, 1, 0),
}
SHIFT_TYPES = {"lsl": 0, "lsr": 1, "asr": 2, "ror": 3}
# Register-controlled shifts (T2): lsl.w/lsls.w/lsr.w/lsrs.w/asr.w/asrs.w/ror.w/rors.w Rd,Rn,Rm.
SHIFT_REG_SPEC = {
    "lsl_w": (0, 0), "lsls_w": (0, 1),
    "lsr_w": (1, 0), "lsrs_w": (1, 1),
    "asr_w": (2, 0), "asrs_w": (2, 1),
    "ror_w": (3, 0), "rors_w": (3, 1),
}
# Thumb-2 extend-and-add / extend (FA0x/FA1x/FA2x/FA3x/FA4x/FA5x, hw2 bit7=1).
EXT_SPEC = {
    "sxtah": (0, True), "sxth": (0, False),
    "uxtah": (1, True), "uxth": (1, False),
    "sxtb16": (2, False), "uxtb16": (3, False),
    "sxtab": (4, True), "sxtb": (4, False),
    "uxtab": (5, True), "uxtb": (5, False),
}
# Thumb-2 byte/halfword reversal (FA9x, hw2 bits 7:4 = 8..11).
REV_SPEC = {"rev": 0, "rev16": 1, "rbit": 2, "revsh": 3}
# 16-bit (low-register) forms of the extend/reverse family.
EXT16_SPEC = {"sxth_16": 0xB200, "sxtb_16": 0xB240, "uxth_16": 0xB280, "uxtb_16": 0xB2C0}
REV16_SPEC = {"rev_16": 0xBA00, "rev16_16": 0xBA40, "revsh_16": 0xBAC0}
# NEON VLD1/VST1 (multiple single elements): L=1 load / 0 store.
NEON1_OPS = {"vld1_multi": 1, "vst1_multi": 0}
NEON_LANE_OPS = {"vld1_lane": 1, "vst1_lane": 0}
NEON_SHIFT_OPS = {"neon_vshl_i", "neon_vshr_s", "neon_vshr_u", "neon_vsra_s", "neon_vsra_u", "neon_vsli", "neon_vsri"}
NEON1_ITYPE = {1: 0b0111, 2: 0b1010, 3: 0b0110, 4: 0b0010}
NEON1_ITYPE_TO_COUNT = {v: k for k, v in NEON1_ITYPE.items()}
NEON1_SIZE_CODE = {8: 0, 16: 1, 32: 2, 64: 3}
NEON1_CODE_SIZE = {v: k for k, v in NEON1_SIZE_CODE.items()}


def _ror32(x: int, n: int) -> int:
    n &= 31
    x &= 0xFFFFFFFF
    if n == 0:
        return x
    return ((x >> n) | (x << (32 - n))) & 0xFFFFFFFF


def thumb_expand_imm(imm12: int) -> tuple[int, int | None]:
    """ThumbExpandImm_C: return (imm32, carry_out or None if C is unchanged)."""
    if (imm12 >> 10) == 0:
        imm8 = imm12 & 0xFF
        kind = (imm12 >> 8) & 3
        if kind == 0:
            val = imm8
        elif kind == 1:
            val = (imm8 << 16) | imm8
        elif kind == 2:
            val = (imm8 << 24) | (imm8 << 8)
        else:
            val = imm8 * 0x01010101
        return val & 0xFFFFFFFF, None
    unrot = 0x80 | (imm12 & 0x7F)
    rot = (imm12 >> 7) & 0x1F
    val = _ror32(unrot, rot)
    return val, (val >> 31) & 1


def encode_thumb_imm(imm32: int) -> int:
    """Find a 12-bit modified-immediate encoding for a 32-bit constant."""
    imm32 &= 0xFFFFFFFF
    for imm12 in range(4096):
        if thumb_expand_imm(imm12)[0] == imm32:
            return imm12
    raise ValueError(f"immediate {imm32:#x} is not encodable as a modified immediate")


def _is_32bit_op(op: str) -> bool:
    if op in ("movw", "movt", "bl", "blx_imm", "b_w", "b_uncond_w",
              "push_w", "pop_w", "addw", "subw", "tbb", "tbh",
              "pkhbt", "pkhtb", "clz", "neon_imm", "neon_vmovl",
              "neon_vneg_f32", "neon_vabs_f32", "neon_vneg_i", "neon_vabs_i",
              "neon_vqneg_i", "neon_vqabs_i",
              "ldm_w", "stm_w",
              "umull", "smull", "umlal", "smlal", "mul", "mla", "mls",
              "smmul", "smmulr", "smmla", "smmlar", "smmls", "smmlsr",
              "smulbb", "smulbt", "smultb", "smultt", "smulwb", "smulwt",
              "smlabb", "smlabt", "smlatb", "smlatt", "smlawb", "smlawt",
              "ubfx", "sbfx", "bfi", "bfc",
              "ldrex", "strex", "ldrexb", "strexb", "ldrexh", "strexh",
              "ldrexd", "strexd", "clrex", "dmb", "dsb", "isb"):
        return True
    if op in DP_MOD_SPEC or op in DP_REG_SPEC:
        return True
    if op in SHIFT_REG_SPEC or op in NEON1_OPS or op in NEON_LANE_OPS or op in NEON_SHIFT_OPS or op in DOUBLE_MEM_SPEC:
        return True
    if op in NEON_DP_OPS or op in NEON_TWO_MISC_OPS or op in NEON_PERM_OPS or op in NEON_SCALAR_MUL_OPS:
        return True
    if op in NEON_DIFFLEN_OPS or op in NEON_VEXT_OPS or op in NEON_VSHRN_OPS or op in NEON_REPLICATE_OPS:
        return True
    if op in NEON_STRUCT_OPS:
        return True
    if op in EXT_SPEC or op in REV_SPEC:
        return True
    if op in VFP_OPS or op in VFP_MOV_OPS or op in WIDE_IMM_BASE or op in WIDE_REG_BASE:
        return True
    for suffix in WIDE_SUFFIXES:
        if op.endswith(suffix):
            return (op[:-len(suffix)] + "_reg") in WIDE_REG_BASE
    return False


ALU_OPS = {
    "ands": 0b0000,
    "eors": 0b0001,
    "lsls_reg": 0b0010,
    "lsrs_reg": 0b0011,
    "asrs_reg": 0b0100,
    "adcs": 0b0101,
    "sbcs": 0b0110,
    "rors": 0b0111,
    "tst": 0b1000,
    "rsbs": 0b1001,
    "cmp_reg": 0b1010,
    "cmn": 0b1011,
    "orrs": 0b1100,
    "muls": 0b1101,
    "bics": 0b1110,
    "mvns": 0b1111,
}


def _encode_instr(item: tuple) -> int:
    op = item[0]
    if op == "movs":
        _, rd, imm8 = item
        return (0b00100 << 11) | (_reg(rd, 0, 7) << 8) | (imm8 & 0xFF)
    if op == "cmp_imm":
        _, rn, imm8 = item
        return (0b00101 << 11) | (_reg(rn, 0, 7) << 8) | (imm8 & 0xFF)
    if op in ("adds_imm8", "subs_imm8"):
        _, rd, imm8 = item
        base = 0x3000 if op == "adds_imm8" else 0x3800
        return base | (_reg(rd, 0, 7) << 8) | (imm8 & 0xFF)
    if op == "adds_imm":
        _, rd, rn, imm3 = item
        return (0b0001110 << 9) | ((imm3 & 7) << 6) | (_reg(rn, 0, 7) << 3) | _reg(rd, 0, 7)
    if op == "subs_imm":
        _, rd, rn, imm3 = item
        return (0b0001111 << 9) | ((imm3 & 7) << 6) | (_reg(rn, 0, 7) << 3) | _reg(rd, 0, 7)
    if op == "adds_reg":
        _, rd, rn, rm = item
        return (0b0001100 << 9) | (_reg(rm, 0, 7) << 6) | (_reg(rn, 0, 7) << 3) | _reg(rd, 0, 7)
    if op == "subs_reg":
        _, rd, rn, rm = item
        return (0b0001101 << 9) | (_reg(rm, 0, 7) << 6) | (_reg(rn, 0, 7) << 3) | _reg(rd, 0, 7)
    if op in ALU_OPS:
        _, rd, rm = item
        return (
            (0b010000 << 10)
            | (ALU_OPS[op] << 6)
            | (_reg(rm, 0, 7) << 3)
            | _reg(rd, 0, 7)
        )
    if op in ("lsls", "lsrs", "asrs"):
        _, rd, rm, imm5 = item
        base = {"lsls": 0b00000, "lsrs": 0b00001, "asrs": 0b00010}[op]
        return (base << 11) | ((imm5 & 31) << 6) | (_reg(rm, 0, 7) << 3) | _reg(rd, 0, 7)
    if op in ("ldr", "str"):
        _, rd, rn, imm5 = item
        base = 0b01101 if op == "ldr" else 0b01100
        return (base << 11) | ((imm5 & 31) << 6) | (_reg(rn, 0, 7) << 3) | _reg(rd, 0, 7)
    if op in ("add_hi", "cmp_hi", "mov_hi"):
        _, rd, rm = item
        opbits = {"add_hi": 0, "cmp_hi": 1, "mov_hi": 2}[op]
        return (
            0x4400
            | (opbits << 8)
            | (((_reg(rd, 0, 15) >> 3) & 1) << 7)
            | (((_reg(rm, 0, 15) >> 3) & 1) << 6)
            | ((rm & 7) << 3)
            | (rd & 7)
        )
    if op == "ldr_literal":
        _, rd, imm8 = item
        return 0x4800 | (_reg(rd, 0, 7) << 8) | (imm8 & 0xFF)
    if op in ("str_reg", "strb_reg", "ldr_reg", "ldrb_reg"):
        _, rd, rb, ro = item
        load = 1 if op in ("ldr_reg", "ldrb_reg") else 0
        byte = 1 if op in ("strb_reg", "ldrb_reg") else 0
        return (
            0x5000
            | (load << 11)
            | (byte << 10)
            | (_reg(ro, 0, 7) << 6)
            | (_reg(rb, 0, 7) << 3)
            | _reg(rd, 0, 7)
        )
    if op in ("strb_imm", "ldrb_imm"):
        _, rd, rb, imm5 = item
        base = 0x7800 if op == "ldrb_imm" else 0x7000
        return (
            base
            | ((imm5 & 31) << 6)
            | (_reg(rb, 0, 7) << 3)
            | _reg(rd, 0, 7)
        )
    if op in ("ldrsb_reg", "ldrsh_reg", "strh_reg", "ldrh_reg"):
        _, rd, rb, ro = item
        base = {"ldrsh_reg": 0x5E00, "ldrsb_reg": 0x5600,
                "ldrh_reg": 0x5A00, "strh_reg": 0x5200}[op]
        return base | (_reg(ro, 0, 7) << 6) | (_reg(rb, 0, 7) << 3) | _reg(rd, 0, 7)
    if op in ("strh_imm", "ldrh_imm"):
        _, rd, rb, imm5 = item
        base = 0x8800 if op == "ldrh_imm" else 0x8000
        return (
            base
            | ((imm5 & 31) << 6)
            | (_reg(rb, 0, 7) << 3)
            | _reg(rd, 0, 7)
        )
    if op in ("str_sp", "ldr_sp"):
        _, rd, imm8 = item
        base = 0x9800 if op == "ldr_sp" else 0x9000
        return base | (_reg(rd, 0, 7) << 8) | (imm8 & 0xFF)
    if op == "add_rd_sp":
        _, rd, imm8 = item
        return 0xA800 | (_reg(rd, 0, 7) << 8) | (imm8 & 0xFF)
    if op == "adr":
        _, rd, imm8 = item
        return 0xA000 | (_reg(rd, 0, 7) << 8) | (imm8 & 0xFF)
    if op in ("add_sp", "sub_sp"):
        _, imm7 = item
        return 0xB000 | ((0x80 if op == "sub_sp" else 0) | (imm7 & 0x7F))
    if op in ("push", "pop"):
        _, regs = item
        mask = 0
        for reg in regs:
            if 0 <= reg <= 7:
                mask |= 1 << reg
            elif op == "push" and reg == 14:
                mask |= 1 << 8
            elif op == "pop" and reg == 15:
                mask |= 1 << 8
            else:
                raise ValueError(f"bad register {reg} for {op}")
        return (0xB400 if op == "push" else 0xBC00) | mask
    if op in ("stmia", "ldmia"):
        _, rb, regs = item
        mask = 0
        for reg in regs:
            mask |= 1 << _reg(reg, 0, 7)
        base = 0xC800 if op == "ldmia" else 0xC000
        return base | (_reg(rb, 0, 7) << 8) | mask
    if op in EXT16_SPEC:
        _, rd, rm = item
        return EXT16_SPEC[op] | (_reg(rm, 0, 7) << 3) | _reg(rd, 0, 7)
    if op in REV16_SPEC:
        _, rd, rm = item
        return REV16_SPEC[op] | (_reg(rm, 0, 7) << 3) | _reg(rd, 0, 7)
    if op == "bx":
        _, rm = item
        return (0b010001110 << 7) | (_reg(rm, 0, 15) << 3)
    if op == "blx_reg":
        _, rm = item
        return 0x4780 | (_reg(rm, 0, 15) << 3)
    if op == "it":
        _, pattern, cond = item
        pattern = pattern.lower()
        assert 0 <= len(pattern) <= 3, f"bad IT pattern {pattern!r}"
        firstcond = COND[cond] & 0xF
        n = len(pattern) + 1
        mask = 1 << (4 - n)
        for idx, ch in enumerate(pattern):
            if ch == "t":
                cond_bit = firstcond & 1
            elif ch == "e":
                cond_bit = (firstcond & 1) ^ 1
            else:
                raise ValueError(f"bad IT pattern {pattern!r}")
            mask |= cond_bit << (3 - idx)
        return 0xBF00 | (firstcond << 4) | mask
    if op == "nop":
        return 0xBF00
    raise ValueError(f"unknown instruction {op!r}")


# VFP/NEON (32-bit Thumb-2) operations supported by the micro-spike. Encodings
# were derived from clang --target=armv7-apple-ios output (see the ADR/notes);
# single vs double register field positions differ (VFP splits the 5th register
# bit across the two halfwords).
VFP_OPS = {
    "vadd_f32", "vadd_f64", "vsub_f32", "vsub_f64",
    "vmul_f32", "vmul_f64", "vnmul_f32", "vnmul_f64",
    "vdiv_f32", "vdiv_f64", "vcmp_f32", "vcmp_f64",
    "vcmpz_f32", "vcmpz_f64",
    "vneg_f32", "vneg_f64", "vabs_f32", "vabs_f64",
    "vsqrt_f32", "vsqrt_f64",
    "vmov_f32", "vmov_f64", "vmov_f32_imm", "vmov_f64_imm",
    "vcvt_f64_f32", "vcvt_f32_f64",
    "vcvt_f32_s32", "vcvt_f32_u32", "vcvt_f64_s32", "vcvt_f64_u32",
    "vcvt_s32_f32", "vcvt_u32_f32", "vcvt_s32_f64", "vcvt_u32_f64",
}
VFP_MEM_OPS = {
    "vldr_f32", "vstr_f32", "vldr_f64", "vstr_f64",
    "vldmia", "vstmia", "vldmdb", "vstmdb",
}
VFP_MOV_OPS = {
    "vmov_s_r", "vmov_r_s",
    "vmrs", "vmsr",
    "vmov_d_lane_r", "vmov_r_d_lane",
    "vmov_d16_lane_r", "vmov_r_d16_lane",
    "vmov_d8_lane_r", "vmov_r_d8_lane",
    "vdup_core",
    "vmov_d_rr", "vmov_rr_d",
}


def _vfp_fields(vd: int, vn: int, vm: int, double: bool):
    """Split VFP scalar register numbers into encoding bitfields."""
    if double:
        return ((vd >> 4) & 1, vd & 0xF, (vn >> 4) & 1, vn & 0xF,
                (vm >> 4) & 1, vm & 0xF)
    return (vd & 1, (vd >> 1) & 0xF, vn & 1, (vn >> 1) & 0xF,
            vm & 1, (vm >> 1) & 0xF)


def _encode_vfp_mov(item: tuple) -> list[int]:
    op = item[0]
    if op in ("vmov_s_r", "vmov_r_s"):
        if op == "vmov_s_r":
            _, sn, rt = item
            to_core = 0
        else:
            _, rt, sn = item
            to_core = 1
        assert 0 <= sn <= 31 and 0 <= rt <= 15, "bad VMOV single register"
        hw1 = 0xEE00 | (to_core << 4) | ((sn >> 1) & 0xF)
        hw2 = (rt << 12) | 0x0A10 | ((sn & 1) << 7)
        return [hw1, hw2]
    if op in ("vmov_d_lane_r", "vmov_r_d_lane",
              "vmov_d16_lane_r", "vmov_r_d16_lane",
              "vmov_d8_lane_r", "vmov_r_d8_lane"):
        if op in ("vmov_d_lane_r", "vmov_r_d_lane"):
            width = 32
        elif op in ("vmov_d16_lane_r", "vmov_r_d16_lane"):
            width = 16
        else:
            width = 8
        if op.startswith("vmov_r"):
            _, rt, vd, idx = item
            to_core = 1
        else:
            _, vd, idx, rt = item
            to_core = 0
        lanes = 64 // width
        assert 0 <= vd <= 31 and 0 <= idx < lanes and 0 <= rt <= 15, "bad VMOV lane register"
        dbit = (vd >> 4) & 1
        hw1 = 0xEE00 | (to_core << 4) | (vd & 0xF)
        extra = 0
        if width == 8:
            hw1 |= 0x40 | (to_core << 7)
            hw1 |= ((idx >> 2) & 1) << 5
            extra = ((idx & 1) << 6) | (((idx >> 1) & 1) << 5)
        elif width == 16:
            if to_core:
                hw1 |= 0x80
            hw1 |= ((idx >> 1) & 1) << 5
            extra = ((idx & 1) << 6) | (1 << 5)
        else:
            hw1 |= (idx & 1) << 5
        hw2 = (rt << 12) | 0x0B10 | (dbit << 7) | extra
        return [hw1, hw2]
    if op == "vdup_core":
        _, vd, rt, bits, q = item
        assert 0 <= vd <= 31 and 0 <= rt <= 15, "bad VDUP core register"
        assert bits in (8, 16, 32) and q in (0, 1), "bad VDUP element size/Q"
        assert not (q and (vd & 1 or vd == 31)), "bad VDUP Q destination"
        dbit = (vd >> 4) & 1
        hw1 = 0xEE80 | (q << 5) | (0x40 if bits == 8 else 0) | (vd & 0xF)
        hw2 = (rt << 12) | 0x0B10 | (dbit << 7) | (0x20 if bits == 16 else 0)
        return [hw1, hw2]
    if op in ("vmrs", "vmsr"):
        _, rt = item
        assert 0 <= rt <= 15, "bad VMRS/VMSR register"
        return [0xEEF1 if op == "vmrs" else 0xEEE1, (rt << 12) | 0x0A10]
    if op in ("vmov_d_rr", "vmov_rr_d"):
        if op == "vmov_d_rr":
            _, vd, rt, rt2 = item
            to_core = 0
        else:
            _, rt, rt2, vd = item
            to_core = 1
        assert 0 <= vd <= 31 and 0 <= rt <= 15 and 0 <= rt2 <= 15, "bad VMOV two-register"
        hw1 = 0xEC40 | (to_core << 4) | rt2
        hw2 = (rt << 12) | 0x0B10 | (((vd >> 4) & 1) << 5) | (vd & 0xF)
        return [hw1, hw2]
    raise ValueError(f"unknown VFP move op {op!r}")
NEON_DP_OPS = {
    "neon_add_i", "neon_sub_i", "neon_mul_i",
    "neon_add_f32", "neon_sub_f32", "neon_mul_f32",
    "neon_and", "neon_orr", "neon_eor", "neon_bic", "neon_orn",
    "neon_vbsl", "neon_vbit", "neon_vbif",
    "neon_vmax_f32", "neon_vmin_f32",
    "neon_vshl_reg", "neon_vpadd_i", "neon_vpmax_i", "neon_vpmin_i",
    "neon_vpadd_f32", "neon_vpmax_f32", "neon_vpmin_f32",
    "neon_vrecps_f32", "neon_vrsqrts_f32",
    "neon_vcgt_f32", "neon_vcge_f32", "neon_vceq_f32",
    "neon_vcgt_i", "neon_vcge_i", "neon_vceq_i", "neon_vtst",
    "neon_vmla_i", "neon_vmls_i",
    "neon_vhadd_i", "neon_vhsub_i", "neon_vqadd_i", "neon_vqsub_i",
    "neon_vmax_i", "neon_vmin_i", "neon_vqdmulh", "neon_vqrdmulh",
}
NEON_TWO_MISC_OPS = {
    "neon_vmvn", "neon_vrev", "neon_vrecpe", "neon_vrsqrte",
    "neon_vdup", "neon_vmovn", "neon_vcmp0", "neon_vcmp0_i",
    "neon_vqmovn", "neon_vqmovn_u", "neon_vqmovun",
    "neon_vtbl", "neon_vtbx",
}
NEON_PERM_OPS = {"neon_vtrn", "neon_vzip", "neon_vuzp"}
NEON_SCALAR_MUL_OPS = {
    "neon_vmla_f32_scalar", "neon_vmls_f32_scalar", "neon_vmul_f32_scalar",
    "neon_vmla_i_scalar", "neon_vmls_i_scalar", "neon_vmul_i_scalar",
    "neon_vqdmulh_scalar", "neon_vqrdmulh_scalar",
    "neon_vmull_scalar", "neon_vmlal_scalar", "neon_vmlsl_scalar",
}
NEON_DIFFLEN_OPS = {
    "neon_vaddl", "neon_vsubl", "neon_vaddw", "neon_vsubw",
    "neon_vmull", "neon_vmlal", "neon_vmlsl",
    "neon_vaddhn", "neon_vraddhn", "neon_vsubhn", "neon_vrsubhn",
    "neon_vqdmlal", "neon_vqdmlsl", "neon_vqdmull",
}
NEON_VEXT_OPS = {"neon_vext"}
NEON_VSHRN_OPS = {
    "neon_vshrn", "neon_vrshrn", "neon_vqshrn", "neon_vqrshrn",
    "neon_vqshrn_u", "neon_vqrshrn_u", "neon_vqshrun", "neon_vqrshrun",
}
NEON_REPLICATE_OPS = {"vld1_replicate"}
NEON_STRUCT_OPS = {
    "vld2_multi", "vst2_multi", "vld3_multi", "vst3_multi",
    "vld4_multi", "vst4_multi",
}
# Structure load/store multiple: itype -> (streams, spacing, pairs).
NEON_STRUCT_ITYPE = {
    0: (4, 1, 1), 1: (4, 2, 1),
    3: (2, 2, 2),
    4: (3, 1, 1), 5: (3, 2, 1),
    8: (2, 1, 1), 9: (2, 2, 1),
}
NEON_CVT_OPS = {
    "neon_vcvt_s32_f32", "neon_vcvt_u32_f32",
    "neon_vcvt_f32_s32", "neon_vcvt_f32_u32",
    "neon_vcvt_s32_f32_fix", "neon_vcvt_u32_f32_fix",
    "neon_vcvt_f32_s32_fix", "neon_vcvt_f32_u32_fix",
}


def _encode_neon_imm(item: tuple) -> list[int]:
    """Encode NEON modified-immediate VMOV/VMVN/VORR/VBIC (T2).

    Tuple: ("neon_imm", vd, cmode, opbit, imm8, q).
    """
    _, vd, cmode, opbit, imm8, q = item
    assert 0 <= vd <= 31, f"bad NEON register d{vd}"
    assert 0 <= cmode <= 15 and opbit in (0, 1), "bad NEON immediate cmode/op"
    assert 0 <= imm8 <= 255, f"bad NEON imm8 {imm8}"
    assert q in (0, 1)
    if q:
        assert vd % 2 == 0, "Q register must be an even D register"
    if cmode == 15 and opbit == 1:
        raise ValueError("NEON cmode=15 op=1 is undefined")
    D, vd_low = (vd >> 4) & 1, vd & 0xF
    b12 = (imm8 >> 7) & 1
    lo3 = (imm8 >> 4) & 7
    imm4 = imm8 & 0xF
    hw1 = 0xEF80 | (b12 << 12) | (D << 6) | lo3
    hw2 = (vd_low << 12) | (cmode << 8) | (q << 6) | (opbit << 5) | 0x10 | imm4
    return [hw1, hw2]


def _encode_neon_cvt(item: tuple) -> list[int]:
    op = item[0]
    if op in ("neon_vcvt_s32_f32_fix", "neon_vcvt_u32_f32_fix",
              "neon_vcvt_f32_s32_fix", "neon_vcvt_f32_u32_fix"):
        _, vd, vm, fbits, q = item
        assert 1 <= fbits <= 32, f"bad NEON fixed-point fbits {fbits}"
        assert 0 <= vd <= 31 and 0 <= vm <= 31, "bad NEON register"
        assert q in (0, 1)
        if q:
            assert vd % 2 == 0 and vm % 2 == 0, "Q register must be an even D register"
        unsigned = 1 if "u32" in op else 0
        to_fixed = op in ("neon_vcvt_s32_f32_fix", "neon_vcvt_u32_f32_fix")
        op8 = 0xF if to_fixed else 0xE
        D, dlow = (vd >> 4) & 1, vd & 0xF
        M, mlow = (vm >> 4) & 1, vm & 0xF
        hw1 = 0xEF80 | (unsigned << 12) | (D << 6) | (64 - fbits)
        hw2 = (dlow << 12) | (op8 << 8) | (q << 6) | (M << 5) | 0x10 | mlow
        return [hw1, hw2]
    _, vd, vm, *rest = item
    q = rest[0] if rest else 0
    assert q in (0, 1)
    assert 0 <= vd <= 31 and 0 <= vm <= 31, "bad NEON register"
    if q:
        assert vd % 2 == 0 and vm % 2 == 0, "Q register must be an even D register"
    to_int = op in ("neon_vcvt_s32_f32", "neon_vcvt_u32_f32")
    unsigned = op in ("neon_vcvt_u32_f32", "neon_vcvt_f32_u32")
    mid = 7 if to_int else 6
    D, dlow = (vd >> 4) & 1, vd & 0xF
    M, mlow = (vm >> 4) & 1, vm & 0xF
    hw1 = 0xFFBB | (D << 6)
    hw2 = (dlow << 12) | (mid << 8) | ((1 if unsigned else 0) << 7) | (q << 6) | (M << 5) | mlow
    return [hw1, hw2]


def _encode_neon_vmovl(item: tuple) -> list[int]:
    _, vd, vm, bits, unsigned = item
    assert bits in (8, 16, 32), f"bad VMOVL input width {bits}"
    assert unsigned in (0, 1, False, True)
    assert 0 <= vd <= 30 and vd % 2 == 0, f"bad VMOVL Q destination d{vd}"
    assert 0 <= vm <= 31, f"bad VMOVL source d{vm}"
    size_bit = {32: 0x20, 16: 0x10, 8: 0x08}[bits]
    hw1 = 0xEF80 | ((1 if unsigned else 0) << 12) | (((vd >> 4) & 1) << 6) | size_bit
    hw2 = (
        ((vd & 0xF) << 12)
        | 0x0A00
        | 0x10
        | (((vm >> 4) & 1) << 5)
        | (vm & 0xF)
    )
    return [hw1, hw2]


def _encode_neon_negabs(item: tuple) -> list[int]:
    op, vd, vm, bits, q = item
    assert op in ("neon_vneg_f32", "neon_vabs_f32", "neon_vneg_i", "neon_vabs_i",
                  "neon_vqneg_i", "neon_vqabs_i")
    if op.endswith("f32"):
        assert bits == 32, "NEON float VABS/VNEG only has 32-bit lanes"
    else:
        assert bits in (8, 16, 32), f"bad NEON integer width {bits}"
    assert q in (0, 1)
    assert 0 <= vd <= 31 and 0 <= vm <= 31
    if q:
        assert vd % 2 == 0 and vm % 2 == 0, "Q register must be an even D register"
    size_code = {8: 0, 16: 1, 32: 2}[bits]
    is_float = op.endswith("f32")
    is_vq = op.startswith("neon_vq")
    neg = "neg" in op
    hw1 = (0xFF80 | (((vd >> 4) & 1) << 6) | 0x30 | (size_code << 2)
           | (0 if is_vq else 1))
    hw2 = (
        ((vd & 0xF) << 12)
        | ((7 if (is_float or is_vq) else 3) << 8)
        | ((1 if neg else 0) << 7)
        | (q << 6)
        | (((vm >> 4) & 1) << 5)
        | (vm & 0xF)
    )
    return [hw1, hw2]


def _encode_neon_shiftimm(item: tuple) -> list[int]:
    """Encode NEON shift-by-immediate (VSHL/VSHR/VSRA/VSLI/VSRI).

    Tuple: (op, vd, vn, q, width, imm).
    """
    op, vd, vn, q, width, imm = item
    assert width in (8, 16, 32, 64), f"bad NEON shift width {width}"
    assert 0 <= vd <= 31 and 0 <= vn <= 31, "bad NEON register"
    assert q in (0, 1)
    if q:
        assert vd % 2 == 0 and vn % 2 == 0, "Q register must be an even D register"
    if op in ("neon_vshl_i", "neon_vsli"):
        assert 0 <= imm < width, f"bad NEON left shift {imm} for width {width}"
        u = 0 if op == "neon_vshl_i" else 1
        op8 = 5
        imm6 = imm if width == 64 else width + imm
    elif op in ("neon_vshr_s", "neon_vshr_u"):
        assert 1 <= imm <= width, f"bad NEON right shift {imm} for width {width}"
        u = 1 if op == "neon_vshr_u" else 0
        op8 = 0
        imm6 = 64 - imm if width == 64 else 2 * width - imm
    elif op in ("neon_vsra_s", "neon_vsra_u"):
        assert 1 <= imm <= width, f"bad NEON accumulate shift {imm} for width {width}"
        u = 1 if op == "neon_vsra_u" else 0
        op8 = 1
        imm6 = 64 - imm if width == 64 else 2 * width - imm
    else:  # neon_vsri
        assert 1 <= imm < width, f"bad NEON insert shift {imm} for width {width}"
        u = 1
        op8 = 4
        imm6 = 64 - imm if width == 64 else 2 * width - imm
    assert 0 <= imm6 <= 63, f"NEON shift imm6 out of range: {imm6}"
    lbit = 1 if width == 64 else 0
    dbit = (vd >> 4) & 1
    mbit = (vn >> 4) & 1
    hw1 = 0xEF80 | (u << 12) | (dbit << 6) | imm6
    hw2 = (
        ((vd & 0xF) << 12)
        | (op8 << 8)
        | (lbit << 7)
        | (q << 6)
        | (mbit << 5)
        | 0x10
        | (vn & 0xF)
    )
    return [hw1, hw2]


def _encode_neon_dp(item: tuple) -> list[int]:
    op = item[0]
    if op in ("neon_vshl_reg", "neon_vpadd_i", "neon_vpmax_i", "neon_vpmin_i",
              "neon_vpadd_f32", "neon_vpmax_f32", "neon_vpmin_f32",
              "neon_vrecps_f32", "neon_vrsqrts_f32",
              "neon_vcgt_f32", "neon_vcge_f32", "neon_vceq_f32",
              "neon_vcgt_i", "neon_vcge_i", "neon_vceq_i", "neon_vtst",
              "neon_vmla_i", "neon_vmls_i"):
        return _encode_neon_dp_ext(item)
    if op in ("neon_vhadd_i", "neon_vhsub_i", "neon_vqadd_i", "neon_vqsub_i"):
        _, vd, vn, vm, bits, unsigned, q = item
        assert bits in (8, 16, 32, 64), f"bad NEON element width {bits}"
        if op in ("neon_vhadd_i", "neon_vhsub_i"):
            assert bits in (8, 16, 32), "NEON halving ops have no 64-bit form"
            size = {8: 0, 16: 1, 32: 2}[bits]
            mid, b4 = 0x0, 0
        else:
            size = {8: 0, 16: 1, 32: 2, 64: 3}[bits]
            mid, b4 = 0x0, 1
        if op in ("neon_vhsub_i", "neon_vqsub_i"):
            mid = 0x2
        u = 1 if unsigned else 0
    elif op in ("neon_vmax_i", "neon_vmin_i"):
        _, vd, vn, vm, bits, unsigned, q = item
        assert bits in (8, 16, 32), f"bad NEON element width {bits}"
        u = 1 if unsigned else 0
        size = {8: 0, 16: 1, 32: 2}[bits]
        mid = 0x6
        b4 = 0 if op == "neon_vmax_i" else 1
    elif op in ("neon_vqdmulh", "neon_vqrdmulh"):
        _, vd, vn, vm, bits, q = item
        assert bits in (16, 32), f"bad NEON element width {bits}"
        u = 1 if op == "neon_vqrdmulh" else 0
        size = {16: 1, 32: 2}[bits]
        mid, b4 = 0xB, 0
    elif op in ("neon_add_i", "neon_sub_i", "neon_mul_i"):
        _, vd, vn, vm, bits, *rest = item
        q = rest[0] if rest else 0
        assert bits in (8, 16, 32, 64), f"bad NEON element width {bits}"
        if op == "neon_mul_i":
            assert bits in (8, 16, 32), "NEON integer multiply has no 64-bit form"
            u, size, mid, b4 = 0, {8: 0, 16: 1, 32: 2}[bits], 0x9, 1
        elif op == "neon_sub_i":
            u, size, mid, b4 = 1, {8: 0, 16: 1, 32: 2, 64: 3}[bits], 0x8, 0
        else:
            u, size, mid, b4 = 0, {8: 0, 16: 1, 32: 2, 64: 3}[bits], 0x8, 0
    elif op in ("neon_add_f32", "neon_sub_f32", "neon_mul_f32"):
        _, vd, vn, vm, *rest = item
        q = rest[0] if rest else 0
        if op == "neon_add_f32":
            u, size, mid, b4 = 0, 0, 0xD, 0
        elif op == "neon_sub_f32":
            u, size, mid, b4 = 0, 2, 0xD, 0
        else:
            u, size, mid, b4 = 1, 0, 0xD, 1
    elif op in ("neon_vmax_f32", "neon_vmin_f32"):
        _, vd, vn, vm, *rest = item
        q = rest[0] if rest else 0
        u, mid, b4 = 0, 0xF, 0
        size = 2 if op == "neon_vmin_f32" else 0
    else:
        _, vd, vn, vm, *rest = item
        q = rest[0] if rest else 0
        u, size, mid, b4 = {
            "neon_and": (0, 0, 0x1, 1), "neon_orr": (0, 2, 0x1, 1),
            "neon_eor": (1, 0, 0x1, 1), "neon_bic": (0, 1, 0x1, 1),
            "neon_orn": (0, 3, 0x1, 1), "neon_vbsl": (1, 1, 0x1, 1),
            "neon_vbit": (1, 2, 0x1, 1), "neon_vbif": (1, 3, 0x1, 1),
        }[op]
    assert q in (0, 1)
    for name, reg in (("vd", vd), ("vn", vn), ("vm", vm)):
        assert 0 <= reg <= 31, f"bad NEON register {name}={reg}"
        if q:
            assert reg % 2 == 0, f"Q register {name} must be even D register (got d{reg})"
    D, dlow = (vd >> 4) & 1, vd & 0xF
    N, nlow = (vn >> 4) & 1, vn & 0xF
    M, mlow = (vm >> 4) & 1, vm & 0xF
    hw1 = 0xEF00 | (u << 12) | (D << 6) | (size << 4) | nlow
    hw2 = (dlow << 12) | (mid << 8) | (N << 7) | (q << 6) | (M << 5) | (b4 << 4) | mlow
    return [hw1, hw2]


def _encode_neon_dp_ext(item: tuple) -> list[int]:
    """Encode extra three-same NEON data-processing forms."""
    op = item[0]
    def fields(vd, vn, vm, q=True):
        for name, reg in (("vd", vd), ("vn", vn), ("vm", vm)):
            assert 0 <= reg <= 31, f"bad NEON register {name}={reg}"
            if q:
                assert reg % 2 == 0, f"Q register {name} must be even D register (got d{reg})"
        return (vd >> 4) & 1, vd & 0xF, (vn >> 4) & 1, vn & 0xF, (vm >> 4) & 1, vm & 0xF
    if op == "neon_vshl_reg":
        _, vd, shift, data, bits, unsigned, q = item
        assert bits in (8, 16, 32, 64), f"bad NEON width {bits}"
        assert q in (0, 1)
        D, dlow, N, nlow, M, mlow = fields(vd, shift, data, q)
        u = 1 if unsigned else 0
        size = {8: 0, 16: 1, 32: 2, 64: 3}[bits]
        hw1 = 0xEF00 | (u << 12) | (D << 6) | (size << 4) | nlow
        hw2 = (dlow << 12) | (0x4 << 8) | (N << 7) | (q << 6) | (M << 5) | mlow
        return [hw1, hw2]
    if op == "neon_vpadd_i":
        _, vd, vn, vm, bits = item
        assert bits in (8, 16, 32), f"bad NEON pairwise width {bits}"
        D, dlow, N, nlow, M, mlow = fields(vd, vn, vm, False)
        size = {8: 0, 16: 1, 32: 2}[bits]
        hw1 = 0xEF00 | (D << 6) | (size << 4) | nlow
        hw2 = (dlow << 12) | (0xB << 8) | (N << 7) | (M << 5) | 0x10 | mlow
        return [hw1, hw2]
    if op in ("neon_vpmax_i", "neon_vpmin_i"):
        _, vd, vn, vm, bits, unsigned = item
        assert bits in (8, 16, 32), f"bad NEON pairwise width {bits}"
        D, dlow, N, nlow, M, mlow = fields(vd, vn, vm, False)
        size = {8: 0, 16: 1, 32: 2}[bits]
        u = 1 if unsigned else 0
        b4 = 0 if op == "neon_vpmax_i" else 1
        hw1 = 0xEF00 | (u << 12) | (D << 6) | (size << 4) | nlow
        hw2 = (dlow << 12) | (0xA << 8) | (N << 7) | (M << 5) | (b4 << 4) | mlow
        return [hw1, hw2]
    if op in ("neon_vpmax_f32", "neon_vpmin_f32"):
        _, vd, vn, vm = item
        D, dlow, N, nlow, M, mlow = fields(vd, vn, vm, False)
        size = 0 if op == "neon_vpmax_f32" else 2
        hw1 = 0xEF00 | (1 << 12) | (D << 6) | (size << 4) | nlow
        hw2 = (dlow << 12) | (0xF << 8) | (N << 7) | (M << 5) | mlow
        return [hw1, hw2]
    if op == "neon_vpadd_f32":
        _, vd, vn, vm = item
        D, dlow, N, nlow, M, mlow = fields(vd, vn, vm, False)
        hw1 = 0xEF00 | (1 << 12) | (D << 6) | nlow
        hw2 = (dlow << 12) | (0xD << 8) | (N << 7) | (M << 5) | mlow
        return [hw1, hw2]
    if op in ("neon_vrecps_f32", "neon_vrsqrts_f32"):
        _, vd, vn, vm, q = item
        assert q in (0, 1)
        D, dlow, N, nlow, M, mlow = fields(vd, vn, vm, q)
        size = 0 if op == "neon_vrecps_f32" else 2
        hw1 = 0xEF00 | (D << 6) | (size << 4) | nlow
        hw2 = (dlow << 12) | (0xF << 8) | (N << 7) | (q << 6) | (M << 5) | 0x10 | mlow
        return [hw1, hw2]
    if op in ("neon_vcgt_f32", "neon_vcge_f32", "neon_vceq_f32"):
        _, vd, vn, vm, q = item
        assert q in (0, 1)
        D, dlow, N, nlow, M, mlow = fields(vd, vn, vm, q)
        u, size = {
            "neon_vceq_f32": (0, 0), "neon_vcge_f32": (1, 0), "neon_vcgt_f32": (1, 2),
        }[op]
        hw1 = 0xEF00 | (u << 12) | (D << 6) | (size << 4) | nlow
        hw2 = (dlow << 12) | (0xE << 8) | (N << 7) | (q << 6) | (M << 5) | mlow
        return [hw1, hw2]
    if op in ("neon_vcgt_i", "neon_vcge_i"):
        _, vd, vn, vm, bits, unsigned, q = item
        assert bits in (8, 16, 32), f"bad NEON compare width {bits}"
        assert q in (0, 1)
        D, dlow, N, nlow, M, mlow = fields(vd, vn, vm, q)
        u = 1 if unsigned else 0
        size = {8: 0, 16: 1, 32: 2}[bits]
        b4 = 0 if op == "neon_vcgt_i" else 1
        hw1 = 0xEF00 | (u << 12) | (D << 6) | (size << 4) | nlow
        hw2 = (dlow << 12) | (0x3 << 8) | (N << 7) | (q << 6) | (M << 5) | (b4 << 4) | mlow
        return [hw1, hw2]
    if op in ("neon_vceq_i", "neon_vtst"):
        _, vd, vn, vm, bits, q = item
        assert bits in (8, 16, 32), f"bad NEON compare width {bits}"
        assert q in (0, 1)
        D, dlow, N, nlow, M, mlow = fields(vd, vn, vm, q)
        u = 1 if op == "neon_vceq_i" else 0
        size = {8: 0, 16: 1, 32: 2}[bits]
        hw1 = 0xEF00 | (u << 12) | (D << 6) | (size << 4) | nlow
        hw2 = (dlow << 12) | (0x8 << 8) | (N << 7) | (q << 6) | (M << 5) | 0x10 | mlow
        return [hw1, hw2]
    if op in ("neon_vmla_i", "neon_vmls_i"):
        _, vd, vn, vm, bits, q = item
        assert bits in (8, 16, 32), f"bad NEON multiply width {bits}"
        assert q in (0, 1)
        D, dlow, N, nlow, M, mlow = fields(vd, vn, vm, q)
        u = 0 if op == "neon_vmla_i" else 1
        size = {8: 0, 16: 1, 32: 2}[bits]
        hw1 = 0xEF00 | (u << 12) | (D << 6) | (size << 4) | nlow
        hw2 = (dlow << 12) | (0x9 << 8) | (N << 7) | (q << 6) | (M << 5) | mlow
        return [hw1, hw2]
    raise ValueError(f"unknown NEON DP ext op {op!r}")


def _encode_neon_two_misc(item: tuple) -> list[int]:
    op = item[0]
    if op == "neon_vmvn":
        _, vd, vm, q = item
        assert q in (0, 1)
        assert 0 <= vd <= 31 and 0 <= vm <= 31
        if q:
            assert vd % 2 == 0 and vm % 2 == 0
        D, dlow = (vd >> 4) & 1, vd & 0xF
        M, mlow = (vm >> 4) & 1, vm & 0xF
        hw1 = 0xFFB0 | (D << 6)
        hw2 = (dlow << 12) | (5 << 8) | (1 << 7) | (q << 6) | (M << 5) | mlow
        return [hw1, hw2]
    if op == "neon_vrev":
        _, vd, vm, elem, reverse, q = item
        assert elem in (8, 16, 32) and reverse in (16, 32, 64)
        assert q in (0, 1)
        assert 0 <= vd <= 31 and 0 <= vm <= 31
        if q:
            assert vd % 2 == 0 and vm % 2 == 0
        key, mid, bit7 = {
            (8, 16): (0x30, 1, 0),
            (8, 32): (0x30, 0, 1),
            (8, 64): (0x30, 0, 0),
            (16, 32): (0x34, 0, 1),
            (16, 64): (0x34, 0, 0),
            (32, 64): (0x38, 0, 0),
        }[(elem, reverse)]
        D, dlow = (vd >> 4) & 1, vd & 0xF
        M, mlow = (vm >> 4) & 1, vm & 0xF
        hw1 = 0xFF80 | (D << 6) | key
        hw2 = (dlow << 12) | (mid << 8) | (bit7 << 7) | (q << 6) | (M << 5) | mlow
        return [hw1, hw2]
    if op in ("neon_vrecpe", "neon_vrsqrte"):
        _, vd, vm, q = item
        assert q in (0, 1)
        assert 0 <= vd <= 31 and 0 <= vm <= 31
        if q:
            assert vd % 2 == 0 and vm % 2 == 0
        D, dlow = (vd >> 4) & 1, vd & 0xF
        M, mlow = (vm >> 4) & 1, vm & 0xF
        hw1 = 0xFF80 | (D << 6) | 0x3B
        hw2 = (dlow << 12) | (5 << 8) | ((1 if op == "neon_vrsqrte" else 0) << 7) | (q << 6) | (M << 5) | mlow
        return [hw1, hw2]
    if op == "neon_vdup":
        _, vd, vm, bits, index, q = item
        assert bits in (8, 16, 32), f"bad VDUP element size {bits}"
        assert 0 <= vd <= 31 and 0 <= vm <= 31 and q in (0, 1)
        if q:
            assert vd % 2 == 0
        size_code = {8: 0, 16: 1, 32: 2}[bits]
        assert 0 <= index < (8 >> size_code), f"bad VDUP lane {index} for {bits}-bit"
        nibble = (1 << size_code) | (index << (size_code + 1))
        D, dlow = (vd >> 4) & 1, vd & 0xF
        M, mlow = (vm >> 4) & 1, vm & 0xF
        hw1 = 0xFF80 | (D << 6) | 0x30 | nibble
        hw2 = (dlow << 12) | (0xC << 8) | (q << 6) | (M << 5) | mlow
        return [hw1, hw2]
    if op == "neon_vmovn":
        _, vd, vm, bits = item
        assert bits in (16, 32, 64), f"bad VMOVN width {bits}"
        assert 0 <= vd <= 31 and 0 <= vm <= 30 and vm % 2 == 0
        key = {16: 0x32, 32: 0x36, 64: 0x3A}[bits]
        D, dlow = (vd >> 4) & 1, vd & 0xF
        M, mlow = (vm >> 4) & 1, vm & 0xF
        hw1 = 0xFF80 | (D << 6) | key
        hw2 = (dlow << 12) | (2 << 8) | (M << 5) | mlow
        return [hw1, hw2]
    if op in ("neon_vqmovn", "neon_vqmovn_u", "neon_vqmovun"):
        _, vd, vm, bits = item
        assert bits in (16, 32, 64), f"bad VQMOVN width {bits}"
        assert 0 <= vd <= 31 and 0 <= vm <= 30 and vm % 2 == 0
        key = {16: 0x32, 32: 0x36, 64: 0x3A}[bits]
        bit7, bit6 = {
            "neon_vqmovn": (1, 0),
            "neon_vqmovn_u": (1, 1),
            "neon_vqmovun": (0, 1),
        }[op]
        D, dlow = (vd >> 4) & 1, vd & 0xF
        M, mlow = (vm >> 4) & 1, vm & 0xF
        hw1 = 0xFF80 | (D << 6) | key
        hw2 = (dlow << 12) | (2 << 8) | (bit7 << 7) | (bit6 << 6) | (M << 5) | mlow
        return [hw1, hw2]
    if op in ("neon_vtbl", "neon_vtbx"):
        _, vd, vn, vm, length = item
        assert 1 <= length <= 4, f"bad VTBL/VTBX table length {length}"
        assert 0 <= vd <= 31 and 0 <= vm <= 31
        assert 0 <= vn and vn + length <= 32, f"bad VTBL/VTBX table d{vn}+{length}"
        opbit = 1 if op == "neon_vtbx" else 0
        D, dlow = (vd >> 4) & 1, vd & 0xF
        N, nlow = (vn >> 4) & 1, vn & 0xF
        M, mlow = (vm >> 4) & 1, vm & 0xF
        hw1 = 0xFF80 | (D << 6) | 0x30 | nlow
        hw2 = ((dlow << 12) | ((length + 7) << 8) | (N << 7)
               | (opbit << 6) | (M << 5) | mlow)
        return [hw1, hw2]
    if op == "neon_vcmp0":
        _, vd, vm, pred, q = item
        assert pred in ("gt", "ge", "eq", "le", "lt")
        assert q in (0, 1)
        assert 0 <= vd <= 31 and 0 <= vm <= 31
        if q:
            assert vd % 2 == 0 and vm % 2 == 0
        mid, bit7 = {
            "gt": (4, 0), "ge": (4, 1), "eq": (5, 0), "le": (5, 1), "lt": (6, 0),
        }[pred]
        D, dlow = (vd >> 4) & 1, vd & 0xF
        M, mlow = (vm >> 4) & 1, vm & 0xF
        hw1 = 0xFF80 | (D << 6) | 0x39
        hw2 = (dlow << 12) | (mid << 8) | (bit7 << 7) | (q << 6) | (M << 5) | mlow
        return [hw1, hw2]
    if op == "neon_vcmp0_i":
        _, vd, vm, pred, bits, q = item
        assert pred in ("gt", "ge", "eq", "le", "lt")
        assert bits in (8, 16, 32), f"bad NEON compare-zero width {bits}"
        assert q in (0, 1)
        assert 0 <= vd <= 31 and 0 <= vm <= 31
        if q:
            assert vd % 2 == 0 and vm % 2 == 0
        size_code = {8: 0, 16: 1, 32: 2}[bits]
        key = 0x31 | (size_code << 2)
        mid, bit7 = {
            "gt": (0, 0), "ge": (0, 1), "eq": (1, 0), "le": (1, 1), "lt": (2, 0),
        }[pred]
        D, dlow = (vd >> 4) & 1, vd & 0xF
        M, mlow = (vm >> 4) & 1, vm & 0xF
        hw1 = 0xFF80 | (D << 6) | key
        hw2 = (dlow << 12) | (mid << 8) | (bit7 << 7) | (q << 6) | (M << 5) | mlow
        return [hw1, hw2]
    if op in NEON_PERM_OPS:
        _, vd, vm, bits, q = item
        assert bits in (8, 16, 32), f"bad NEON permute width {bits}"
        assert q in (0, 1)
        assert 0 <= vd <= 31 and 0 <= vm <= 31
        if q:
            assert vd % 2 == 0 and vm % 2 == 0
        key = {8: 0x32, 16: 0x36, 32: 0x3A}[bits]
        mid, bit7 = {"neon_vtrn": (0, 1), "neon_vzip": (1, 1), "neon_vuzp": (1, 0)}[op]
        D, dlow = (vd >> 4) & 1, vd & 0xF
        M, mlow = (vm >> 4) & 1, vm & 0xF
        hw1 = 0xFF80 | (D << 6) | key
        hw2 = (dlow << 12) | (mid << 8) | (bit7 << 7) | (q << 6) | (M << 5) | mlow
        return [hw1, hw2]
    raise ValueError(f"unknown NEON two-misc op {op!r}")


def _encode_neon_vext(item: tuple) -> list[int]:
    _, vd, vn, vm, byte_off, q = item
    assert q in (0, 1)
    assert 0 <= vd <= 31 and 0 <= vn <= 31 and 0 <= vm <= 31
    if q:
        assert vd % 2 == 0 and vn % 2 == 0 and vm % 2 == 0
    limit = 16 if q else 8
    assert 0 <= byte_off < limit, f"bad VEXT byte offset {byte_off}"
    D, dlow = (vd >> 4) & 1, vd & 0xF
    N, nlow = (vn >> 4) & 1, vn & 0xF
    M, mlow = (vm >> 4) & 1, vm & 0xF
    hw1 = 0xEFB0 | (D << 6) | nlow
    hw2 = (dlow << 12) | (byte_off << 8) | (N << 7) | (q << 6) | (M << 5) | mlow
    return [hw1, hw2]


def _encode_neon_diff(item: tuple) -> list[int]:
    op = item[0]
    if op in ("neon_vaddhn", "neon_vraddhn", "neon_vsubhn", "neon_vrsubhn"):
        _, vd, vn, vm, bits = item
        assert bits in (16, 32, 64), f"bad NEON addhn width {bits}"
        assert 0 <= vd <= 31
        assert 0 <= vn <= 30 and vn % 2 == 0
        assert 0 <= vm <= 30 and vm % 2 == 0
        size = {16: 0, 32: 1, 64: 2}[bits]
        rnd = 1 if op in ("neon_vraddhn", "neon_vrsubhn") else 0
        opcode = 4 if op in ("neon_vaddhn", "neon_vraddhn") else 6
        D, dlow = (vd >> 4) & 1, vd & 0xF
        N, nlow = (vn >> 4) & 1, vn & 0xF
        M, mlow = (vm >> 4) & 1, vm & 0xF
        hw1 = 0xEF80 | (rnd << 12) | (D << 6) | (size << 4) | nlow
        hw2 = (dlow << 12) | (opcode << 8) | (N << 7) | (M << 5) | mlow
        return [hw1, hw2]
    if op in ("neon_vqdmlal", "neon_vqdmlsl", "neon_vqdmull"):
        _, vd, vn, vm, bits = item
        assert bits in (16, 32), f"bad NEON qdml width {bits}"
        assert 0 <= vd <= 30 and vd % 2 == 0
        assert 0 <= vn <= 31 and 0 <= vm <= 31
        size = {16: 1, 32: 2}[bits]
        opcode = {"neon_vqdmlal": 9, "neon_vqdmlsl": 0xB, "neon_vqdmull": 0xD}[op]
        D, dlow = (vd >> 4) & 1, vd & 0xF
        N, nlow = (vn >> 4) & 1, vn & 0xF
        M, mlow = (vm >> 4) & 1, vm & 0xF
        hw1 = 0xEF80 | (D << 6) | (size << 4) | nlow
        hw2 = (dlow << 12) | (opcode << 8) | (N << 7) | (M << 5) | mlow
        return [hw1, hw2]
    op, vd, vn, vm, bits, unsigned = item
    assert op in NEON_DIFFLEN_OPS
    assert bits in (8, 16, 32), f"bad NEON diff length width {bits}"
    assert unsigned in (0, 1, False, True)
    assert 0 <= vd <= 30 and vd % 2 == 0, f"bad Q destination d{vd}"
    assert 0 <= vn <= 31 and 0 <= vm <= 31
    wide = op in ("neon_vaddw", "neon_vsubw")
    if wide:
        assert vn % 2 == 0, f"wide source Vn must be Q register (got d{vn})"
    D, dlow = (vd >> 4) & 1, vd & 0xF
    N, nlow = (vn >> 4) & 1, vn & 0xF
    M, mlow = (vm >> 4) & 1, vm & 0xF
    u = 1 if unsigned else 0
    size = {8: 0, 16: 1, 32: 2}[bits]
    opcode = {
        "neon_vaddl": 0, "neon_vaddw": 1, "neon_vsubl": 2, "neon_vsubw": 3,
        "neon_vmlal": 8, "neon_vmlsl": 0xA, "neon_vmull": 0xC,
    }[op]
    hw1 = 0xEF80 | (u << 12) | (D << 6) | (size << 4) | nlow
    hw2 = (dlow << 12) | (opcode << 8) | (N << 7) | (M << 5) | mlow
    return [hw1, hw2]


def _encode_neon_vshrn(item: tuple) -> list[int]:
    op, vd, vm, width, imm = item
    assert op in NEON_VSHRN_OPS, f"bad VSHRN op {op!r}"
    assert width in (16, 32, 64), f"bad VSHRN source width {width}"
    assert 1 <= imm <= width // 2, f"bad VSHRN shift {imm} for width {width}"
    assert 0 <= vd <= 31 and 0 <= vm <= 30 and vm % 2 == 0
    imm6 = width - imm
    opcode, u, r = {
        "neon_vshrn": (8, 0, 0), "neon_vrshrn": (8, 0, 1),
        "neon_vqshrun": (8, 1, 0), "neon_vqrshrun": (8, 1, 1),
        "neon_vqshrn": (9, 0, 0), "neon_vqrshrn": (9, 0, 1),
        "neon_vqshrn_u": (9, 1, 0), "neon_vqrshrn_u": (9, 1, 1),
    }[op]
    D, dlow = (vd >> 4) & 1, vd & 0xF
    M, mlow = (vm >> 4) & 1, vm & 0xF
    hw1 = 0xEF80 | (u << 12) | (D << 6) | imm6
    hw2 = (dlow << 12) | (opcode << 8) | (r << 6) | (M << 5) | 0x10 | mlow
    return [hw1, hw2]


def _encode_neon_scalar_mul(item: tuple) -> list[int]:
    op = item[0]
    assert op in NEON_SCALAR_MUL_OPS
    if op in ("neon_vmull_scalar", "neon_vmlal_scalar", "neon_vmlsl_scalar"):
        _, vd, vn, vm, lane, bits, unsigned = item
        assert bits in (16, 32), f"bad long scalar width {bits}"
        assert unsigned in (0, 1, False, True)
        assert 0 <= vd <= 30 and vd % 2 == 0, f"bad Q destination d{vd}"
        assert 0 <= vn <= 31
        size_code = {16: 1, 32: 2}[bits]
        if bits == 16:
            assert 0 <= vm <= 7 and 0 <= lane <= 3, f"bad 16-bit scalar d{vm}[{lane}]"
            low = 0x40 | (((lane >> 1) & 1) << 5) | ((lane & 1) << 3) | vm
        else:
            assert 0 <= vm <= 15 and lane in (0, 1), f"bad 32-bit scalar d{vm}[{lane}]"
            low = 0x40 | (lane << 5) | (vm & 0xF)
        mid = {"neon_vmlal_scalar": 2, "neon_vmlsl_scalar": 6, "neon_vmull_scalar": 0xA}[op]
        u = 1 if unsigned else 0
        D, dlow = (vd >> 4) & 1, vd & 0xF
        N, nlow = (vn >> 4) & 1, vn & 0xF
        hw1 = 0xEF80 | (u << 12) | (D << 6) | (size_code << 4) | nlow
        hw2 = (dlow << 12) | (mid << 8) | (N << 7) | low
        return [hw1, hw2]
    if op in ("neon_vmla_i_scalar", "neon_vmls_i_scalar", "neon_vmul_i_scalar",
              "neon_vqdmulh_scalar", "neon_vqrdmulh_scalar"):
        _, vd, vn, vm, lane, q, bits = item
        assert bits in (16, 32), f"bad scalar integer width {bits}"
        assert q in (0, 1)
        assert 0 <= vd <= 31 and 0 <= vn <= 31
        if q:
            assert vd % 2 == 0 and vn % 2 == 0
        mid = {"neon_vmla_i_scalar": 0, "neon_vmls_i_scalar": 4, "neon_vmul_i_scalar": 8,
               "neon_vqdmulh_scalar": 0xC, "neon_vqrdmulh_scalar": 0xD}[op]
        size_code = {16: 1, 32: 2}[bits]
        if bits == 16:
            assert 0 <= vm <= 7 and 0 <= lane <= 3
            low = 0x40 | (((lane >> 1) & 1) << 5) | ((lane & 1) << 3) | vm
        else:
            assert 0 <= vm <= 15 and lane in (0, 1), f"bad scalar lane {lane}"
            low = 0x40 | (lane << 5) | (vm & 0xF)
        D, dlow = (vd >> 4) & 1, vd & 0xF
        N, nlow = (vn >> 4) & 1, vn & 0xF
        hw1 = 0xEF80 | (q << 12) | (D << 6) | (size_code << 4) | nlow
        hw2 = (dlow << 12) | (mid << 8) | (N << 7) | low
        return [hw1, hw2]
    op, vd, vn, vm, lane, q = item
    assert q in (0, 1)
    assert 0 <= vd <= 31 and 0 <= vn <= 31 and 0 <= vm <= 15
    assert lane in (0, 1), f"bad scalar lane {lane}"
    if q:
        assert vd % 2 == 0 and vn % 2 == 0
    mid = {"neon_vmla_f32_scalar": 1, "neon_vmls_f32_scalar": 5, "neon_vmul_f32_scalar": 9}[op]
    D, dlow = (vd >> 4) & 1, vd & 0xF
    N, nlow = (vn >> 4) & 1, vn & 0xF
    hw1 = 0xEFA0 | (q << 12) | (D << 6) | nlow
    hw2 = (dlow << 12) | (mid << 8) | (N << 7) | 0x40 | (lane << 5) | (vm & 0xF)
    return [hw1, hw2]


def _encode_neon_replicate(item: tuple) -> list[int]:
    _, bits, vd, rn, *rest = item
    assert bits in (8, 16, 32), f"bad VLD1 replicate element size {bits}"
    rm = rest[0] if len(rest) > 0 else 15
    align = rest[1] if len(rest) > 1 else 0
    count = rest[2] if len(rest) > 2 else 1
    assert count in (1, 2), f"bad VLD1 replicate register count {count}"
    assert 0 <= vd <= 31 and vd + count <= 32
    assert 0 <= rn <= 15 and 0 <= rm <= 15
    assert align in (0, 1)
    size_code = {8: 0, 16: 1, 32: 2}[bits]
    hw1 = 0xF980 | (((vd >> 4) & 1) << 6) | (1 << 5) | rn
    hw2 = ((vd & 0xF) << 12) | (0xC << 8) | (size_code << 6) | (align << 4) | (0x20 if count == 2 else 0) | rm
    return [hw1, hw2]


def _encode_vfp_mem(item: tuple) -> list[int]:
    op = item[0]
    if op in ("vldr_f32", "vstr_f32", "vldr_f64", "vstr_f64"):
        _, vd, rn, *rest = item
        imm = rest[0] if rest else 0
        elem = 8 if op.endswith("f64") else 4
        assert imm % 4 == 0 and -1020 <= imm <= 1020, f"VLDR/VSTR offset out of range: {imm}"
        assert 0 <= rn <= 15, f"bad base register {rn}"
        if elem == 8:
            assert 0 <= vd <= 31, f"bad double register {vd}"
            d_bit, vd4 = (vd >> 4) & 1, vd & 0xF
        else:
            assert 0 <= vd <= 31, f"bad single register {vd}"
            d_bit, vd4 = vd & 1, (vd >> 1) & 0xF
        load = 1 if op.startswith("vldr") else 0
        u = 1 if imm >= 0 else 0
        hw1 = 0xED00 | (u << 7) | (d_bit << 6) | (load << 4) | rn
        hw2 = (vd4 << 12) | 0x0A00 | ((1 if elem == 8 else 0) << 8) | (abs(imm) // 4)
        return [hw1, hw2]
    if op in ("vldmia", "vstmia", "vldmdb", "vstmdb"):
        _, rn, vd, size, count, *rest = item
        wb = rest[0] if rest else True
        assert size in (32, 64) and count >= 1, "bad VFP multiple size/count"
        assert 0 <= rn <= 15, f"bad base register {rn}"
        if size == 32:
            assert 0 <= vd <= 31 and vd + count <= 32, "bad single register list"
            d_bit, vd4, imm8 = vd & 1, (vd >> 1) & 0xF, count
        else:
            assert 0 <= vd <= 31 and vd + count <= 32, "bad double register list"
            d_bit, vd4, imm8 = (vd >> 4) & 1, vd & 0xF, count * 2
        load = 1 if op.startswith("vldm") else 0
        p_bit, u_bit = (1, 0) if op.endswith("db") else (0, 1)
        hw1 = (
            0xEC00 | (p_bit << 8) | (u_bit << 7) | (d_bit << 6)
            | ((1 if wb else 0) << 5) | (load << 4) | rn
        )
        hw2 = (vd4 << 12) | 0x0A00 | ((1 if size == 64 else 0) << 8) | imm8
        return [hw1, hw2]
    raise ValueError(f"unknown VFP memory op {op!r}")


def _encode_vfp(item: tuple) -> list:
    op = item[0]
    if op in ("vmov_f32_imm", "vmov_f64_imm"):
        _, vd, imm8 = item
        double = op == "vmov_f64_imm"
        assert 0 <= vd <= 31 and 0 <= imm8 <= 255, "bad VFP immediate move"
        D, vd4, _, _, _, _ = _vfp_fields(vd, 0, 0, double)
        hw1 = 0xEEB0 | (D << 6) | ((imm8 >> 4) & 0xF)
        hw2 = (vd4 << 12) | ((0xB if double else 0xA) << 8) | (imm8 & 0xF)
        return [hw1, hw2]
    if op in ("vmov_f32", "vmov_f64", "vneg_f32", "vneg_f64",
              "vabs_f32", "vabs_f64", "vsqrt_f32", "vsqrt_f64"):
        _, vd, vm = item
        double = op.endswith("f64")
        assert 0 <= vd <= 31 and 0 <= vm <= 31, "bad VFP unary/move register"
        D, vd4, _, _, M, vm4 = _vfp_fields(vd, 0, vm, double)
        name = op.split("_")[0]
        nib = {"vmov": 0, "vneg": 1, "vabs": 0, "vsqrt": 1}[name]
        b7 = 1 if name in ("vabs", "vsqrt") else 0
        hw1 = 0xEEB0 | (D << 6) | nib
        hw2 = ((vd4 << 12) | ((0xB if double else 0xA) << 8)
               | (b7 << 7) | (1 << 6) | (M << 5) | vm4)
        return [hw1, hw2]
    if op in ("vcmp_f32", "vcmp_f64"):
        _, vd, vm = item
        double = op.endswith("f64")
        assert 0 <= vd <= 31 and 0 <= vm <= 31, "bad VCMP register"
        D, vd4, _, _, M, vm4 = _vfp_fields(vd, 0, vm, double)
        hw1 = 0xEEB4 | (D << 6)
        hw2 = (vd4 << 12) | ((0xB if double else 0xA) << 8) | (1 << 6) | (M << 5) | vm4
        return [hw1, hw2]
    if op in ("vcmpz_f32", "vcmpz_f64"):
        _, vd = item
        double = op.endswith("f64")
        assert 0 <= vd <= 31, "bad VCMP zero register"
        D, vd4, _, _, _, _ = _vfp_fields(vd, 0, 0, double)
        hw1 = 0xEEB5 | (D << 6)
        hw2 = (vd4 << 12) | ((0xB if double else 0xA) << 8) | (1 << 6)
        return [hw1, hw2]
    if op in ("vcvt_f64_f32", "vcvt_f32_f64"):
        _, vd, vm = item
        assert 0 <= vd <= 31 and 0 <= vm <= 31, "bad VCVT register"
        if op == "vcvt_f64_f32":
            D, vd4, _, _, _, _ = _vfp_fields(vd, 0, 0, True)
            _, _, _, _, M, vm4 = _vfp_fields(0, 0, vm, False)
            hw2 = (vd4 << 12) | 0x0A00 | 0x80 | 0x40 | (M << 5) | vm4
        else:
            D, vd4, _, _, _, _ = _vfp_fields(vd, 0, 0, False)
            _, _, _, _, M, vm4 = _vfp_fields(0, 0, vm, True)
            hw2 = (vd4 << 12) | 0x0B00 | 0x80 | 0x40 | (M << 5) | vm4
        hw1 = 0xEEB7 | (D << 6)
        return [hw1, hw2]
    if op in ("vcvt_f32_s32", "vcvt_f32_u32", "vcvt_f64_s32", "vcvt_f64_u32"):
        _, vd, vm = item
        double = "_f64_" in op
        signed = "_s32" in op
        assert 0 <= vd <= 31 and 0 <= vm <= 31, "bad VCVT int->float register"
        D, vd4, _, _, _, _ = _vfp_fields(vd, 0, 0, double)
        _, _, _, _, M, vm4 = _vfp_fields(0, 0, vm, False)
        hw1 = 0xEEB8 | (D << 6)
        hw2 = ((vd4 << 12) | ((0xB if double else 0xA) << 8)
               | (0x80 if signed else 0) | 0x40 | (M << 5) | vm4)
        return [hw1, hw2]
    if op in ("vcvt_s32_f32", "vcvt_u32_f32", "vcvt_s32_f64", "vcvt_u32_f64"):
        _, vd, vm = item
        src_double = op.endswith("_f64")
        signed = op.startswith("vcvt_s32")
        assert 0 <= vd <= 31 and 0 <= vm <= 31, "bad VCVT float->int register"
        D, vd4, _, _, _, _ = _vfp_fields(vd, 0, 0, False)
        _, _, _, _, M, vm4 = _vfp_fields(0, 0, vm, src_double)
        hw1 = 0xEEB0 | (D << 6) | (0xD if signed else 0xC)
        hw2 = ((vd4 << 12) | ((0xB if src_double else 0xA) << 8)
               | 0x80 | 0x40 | (M << 5) | vm4)
        return [hw1, hw2]
    if op in ("vadd_f32", "vadd_f64", "vsub_f32", "vsub_f64",
              "vmul_f32", "vmul_f64", "vnmul_f32", "vnmul_f64",
              "vdiv_f32", "vdiv_f64"):
        _, vd, vn, vm = item
        double = op.endswith("f64")
        assert 0 <= vd <= 31 and 0 <= vn <= 31 and 0 <= vm <= 31, "bad VFP arithmetic register"
        D, vd4, N, vn4, M, vm4 = _vfp_fields(vd, vn, vm, double)
        base = op.rsplit("_", 1)[0]
        grp, opbit = {
            "vadd": (0x30, 0), "vsub": (0x30, 1),
            "vmul": (0x20, 0), "vnmul": (0x20, 1),
            "vdiv": (0x80, 0),
        }[base]
        hw1 = 0xEE00 | grp | (D << 6) | vn4
        hw2 = ((vd4 << 12) | ((0xB if double else 0xA) << 8)
               | (N << 7) | (opbit << 6) | (M << 5) | vm4)
        return [hw1, hw2]
    raise ValueError(f"unknown VFP op {op!r}")


def _encode_thumb2(item: tuple) -> list:
    op = item[0]
    if op in ("push_w", "pop_w"):
        _, regs = item
        mask = 0
        for reg in regs:
            mask |= 1 << _reg(reg, 0, 15)
        return [0xE92D if op == "push_w" else 0xE8BD, mask]
    if op in ("ubfx", "sbfx", "bfi", "bfc"):
        if op == "bfc":
            _, rd, lsb, width = item
            rn = 15
        else:
            _, rd, rn, lsb, width = item
        assert 0 <= lsb <= 31 and 1 <= width <= 32 and lsb + width <= 32, "bad bitfield range"
        field = (width - 1) if op in ("ubfx", "sbfx") else (lsb + width - 1)
        imm3 = (lsb >> 2) & 7
        imm2 = lsb & 3
        base = {"ubfx": 0xF3C0, "sbfx": 0xF340, "bfi": 0xF360, "bfc": 0xF360}[op]
        return [base | _reg(rn, 0, 15), (imm3 << 12) | (_reg(rd, 0, 15) << 8) | (imm2 << 6) | field]
    if op in ("mul", "mla", "mls"):
        if op == "mul":
            _, rd, rn, rm = item
            ra = 15
            opbit = 0
        else:
            _, rd, rn, rm, ra = item
            opbit = 1 if op == "mls" else 0
        hw1 = 0xFB00 | _reg(rn, 0, 15)
        hw2 = (_reg(ra, 0, 15) << 12) | (_reg(rd, 0, 15) << 8) | (opbit << 4) | _reg(rm, 0, 15)
        return [hw1, hw2]
    if op in ("smmul", "smmulr", "smmla", "smmlar", "smmls", "smmlsr"):
        if op in ("smmla", "smmlar", "smmls", "smmlsr"):
            _, rd, rn, rm, ra = item
        else:
            _, rd, rn, rm = item
            ra = 15
        sub = op.startswith("smmls")
        rnd = op.endswith("r")
        hw1 = (0xFB60 if sub else 0xFB50) | _reg(rn, 0, 15)
        hw2 = (
            (_reg(ra, 0, 15) << 12)
            | (_reg(rd, 0, 15) << 8)
            | ((1 if rnd else 0) << 4)
            | _reg(rm, 0, 15)
        )
        return [hw1, hw2]
    if op in ("smulbb", "smulbt", "smultb", "smultt", "smulwb", "smulwt",
              "smlabb", "smlabt", "smlatb", "smlatt", "smlawb", "smlawt"):
        if op.startswith("smla"):
            _, rd, rn, rm, ra = item
        else:
            _, rd, rn, rm = item
            ra = 15
        wbit = op.startswith("smulw") or op.startswith("smlaw")
        if wbit:
            sel = 1 if op.endswith("t") else 0
        else:
            sel = {"bb": 0, "bt": 1, "tb": 2, "tt": 3}[op[-2:]]
        hw1 = 0xFB10 | ((1 if wbit else 0) << 5) | _reg(rn, 0, 15)
        hw2 = (
            (_reg(ra, 0, 15) << 12)
            | (_reg(rd, 0, 15) << 8)
            | (sel << 4)
            | _reg(rm, 0, 15)
        )
        return [hw1, hw2]
    if op in ("umull", "smull", "umlal", "smlal"):
        _, rdlo, rdhi, rn, rm = item
        unsigned = op in ("umull", "umlal")
        accum = op in ("umlal", "smlal")
        hw1 = (0xFB80 | ((1 if unsigned else 0) << 5) | ((1 if accum else 0) << 6)
               | _reg(rn, 0, 15))
        hw2 = (_reg(rdlo, 0, 15) << 12) | (_reg(rdhi, 0, 15) << 8) | _reg(rm, 0, 15)
        return [hw1, hw2]
    if op in ("ldm_w", "stm_w"):
        _, rn, regs, wback, db = item
        mask = 0
        for reg in regs:
            mask |= 1 << _reg(reg, 0, 15)
        assert mask != 0, "empty register list"
        load = 1 if op == "ldm_w" else 0
        hw1 = (0xE800 | (0x100 if db else 0x80)
               | ((1 if wback else 0) << 5) | (load << 4)
               | _reg(rn, 0, 15))
        return [hw1, mask]
    if op in ("addw", "subw"):
        _, rd, rn, imm = item
        assert 0 <= imm <= 0xFFF, f"imm12 out of range: {imm}"
        i = (imm >> 11) & 1
        imm3 = (imm >> 8) & 7
        imm8 = imm & 0xFF
        hw1 = 0xF200 | (i << 10) | (0xA0 if op == "subw" else 0) | _reg(rn, 0, 15)
        hw2 = (imm3 << 12) | (_reg(rd, 0, 15) << 8) | imm8
        return [hw1, hw2]
    if op in ("tbb", "tbh"):
        _, rn, rm = item
        h = 1 if op == "tbh" else 0
        return [0xE8D0 | _reg(rn, 0, 15), 0xF000 | (h << 4) | _reg(rm, 0, 14)]
    if op in ("ldrex", "strex"):
        if op == "ldrex":
            _, rt, rn, *rest = item
            imm = rest[0] if rest else 0
            assert imm % 4 == 0 and 0 <= imm <= 1020, f"LDREX offset out of range: {imm}"
            return [
                0xE850 | _reg(rn, 0, 15),
                (_reg(rt, 0, 15) << 12) | 0xF00 | (imm // 4),
            ]
        _, rd, rt, rn, *rest = item
        imm = rest[0] if rest else 0
        assert imm % 4 == 0 and 0 <= imm <= 1020, f"STREX offset out of range: {imm}"
        return [
            0xE840 | _reg(rn, 0, 15),
            (_reg(rt, 0, 15) << 12) | (_reg(rd, 0, 15) << 8) | (imm // 4),
        ]
    if op in ("ldrexb", "ldrexh", "strexb", "strexh"):
        load = op.startswith("ldrex")
        sz = 4 if op.endswith("b") else 5
        if load:
            _, rt, rn = item
            rd = 15
        else:
            _, rd, rt, rn = item
        return [
            (0xE8D0 if load else 0xE8C0) | _reg(rn, 0, 15),
            (_reg(rt, 0, 15) << 12) | 0xF00 | (sz << 4) | _reg(rd, 0, 15),
        ]
    if op in ("ldrexd", "strexd"):
        load = op == "ldrexd"
        if load:
            _, rt, rt2, rn = item
            rd = 15
        else:
            _, rd, rt, rt2, rn = item
        assert _reg(rt, 0, 14) != _reg(rt2, 0, 14), "LDREXD/STREXD registers must differ"
        if not load:
            assert rd not in (rt, rt2), "STREXD status register must differ"
        return [
            (0xE8D0 if load else 0xE8C0) | _reg(rn, 0, 15),
            (_reg(rt, 0, 15) << 12) | (_reg(rt2, 0, 15) << 8) | (7 << 4) | _reg(rd, 0, 15),
        ]
    if op == "clrex":
        return [0xF3BF, 0x8F2F]
    if op in ("dmb", "dsb", "isb"):
        option = item[1] if len(item) > 1 else 0xF
        assert 0 <= option <= 15, f"barrier option out of range: {option}"
        code = {"dsb": 4, "dmb": 5, "isb": 6}[op]
        return [0xF3BF, 0x8F00 | (code << 4) | option]
    if op in DOUBLE_MEM_SPEC:
        p, w, l = DOUBLE_MEM_SPEC[op]
        _, rt, rt2, rn, imm = item
        assert rt != rt2, "LDRD/STRD registers must differ"
        assert imm % 4 == 0 and -1020 <= imm <= 1020, f"LDRD/STRD offset out of range: {imm}"
        u = 1 if imm >= 0 else 0
        hw1 = 0xE840 | (p << 8) | (u << 7) | (w << 5) | (l << 4) | _reg(rn, 0, 15)
        hw2 = (_reg(rt, 0, 14) << 12) | (_reg(rt2, 0, 14) << 8) | ((abs(imm) // 4) & 0xFF)
        return [hw1, hw2]
    if op in PKH_SPEC:
        tb, kind = PKH_SPEC[op]
        _, rd, rn, rm, *rest = item
        imm = rest[0] if rest else (32 if tb else 0)
        if tb:
            assert 1 <= imm <= 32, f"PKHTB shift must be 1..32: {imm}"
            raw_imm = 0 if imm == 32 else imm
        else:
            assert 0 <= imm <= 31, f"PKHBT shift must be 0..31: {imm}"
            raw_imm = imm
        hw1 = 0xEA00 | (6 << 5) | _reg(rn, 0, 15)
        hw2 = (
            (((raw_imm >> 2) & 7) << 12)
            | (_reg(rd, 0, 15) << 8)
            | ((raw_imm & 3) << 6)
            | (tb << 5)
            | _reg(rm, 0, 15)
        )
        return [hw1, hw2]
    if op in DP_REG_SPEC:
        mdop, s = DP_REG_SPEC[op]
        alias = op in ("mov_w_reg", "movs_w_reg", "mvn_w_reg", "mvns_w_reg")
        if alias:
            if len(item) == 5:
                _, rd, rm, st, amt = item
            else:
                _, rd, rm = item
                st, amt = 0, 0
            rn = 15
        else:
            if len(item) == 6:
                _, rd, rn, rm, st, amt = item
            else:
                _, rd, rn, rm = item
                st, amt = 0, 0
        if isinstance(st, str):
            st = SHIFT_TYPES[st]
        assert 0 <= st <= 3 and 0 <= amt <= 31, f"bad shift {st},{amt}"
        hw1 = 0xEA00 | (mdop << 5) | (s << 4) | _reg(rn, 0, 15)
        hw2 = (
            (((amt >> 2) & 7) << 12)
            | (_reg(rd, 0, 15) << 8)
            | ((amt & 3) << 6)
            | ((st & 3) << 4)
            | _reg(rm, 0, 15)
        )
        return [hw1, hw2]
    if op in DP_MOD_SPEC:
        mdop, s, shape = DP_MOD_SPEC[op]
        if shape == "rr":
            _, rd, rn, imm32 = item
        elif shape == "r":
            _, rd, imm32 = item
            rn = 15
        else:
            _, rn, imm32 = item
            rd = 15
        imm12 = encode_thumb_imm(imm32)
        i = (imm12 >> 11) & 1
        imm3 = (imm12 >> 8) & 7
        imm8 = imm12 & 0xFF
        hw1 = 0xF000 | (i << 10) | (mdop << 5) | (s << 4) | _reg(rn, 0, 15)
        hw2 = (imm3 << 12) | (_reg(rd, 0, 15) << 8) | imm8
        return [hw1, hw2]
    if op in ("movw", "movt"):
        _, rd, imm16 = item
        base = 0xF240 if op == "movw" else 0xF2C0
        hw1 = base | (((imm16 >> 11) & 1) << 10) | ((imm16 >> 12) & 0xF)
        hw2 = (((imm16 >> 8) & 7) << 12) | (_reg(rd, 0, 15) << 8) | (imm16 & 0xFF)
        return [hw1, hw2]
    if op in WIDE_IMM_BASE:
        _, rd, rn, imm = item
        assert 0 <= imm <= 0xFFF, f"wide offset out of range: {imm}"
        return [WIDE_IMM_BASE[op] | _reg(rn, 0, 15), (_reg(rd, 0, 15) << 12) | imm]
    if op in WIDE_REG_BASE:
        _, rd, rb, ro, shift = item
        hw1 = WIDE_REG_BASE[op] | _reg(rb, 0, 15)
        hw2 = (_reg(rd, 0, 15) << 12) | ((shift & 3) << 4) | _reg(ro, 0, 15)
        return [hw1, hw2]
    for suffix in WIDE_SUFFIXES:
        if op.endswith(suffix):
            baseop = op[:-len(suffix)] + "_reg"
            if baseop not in WIDE_REG_BASE:
                break
            _, rd, rn, imm = item
            assert -255 <= imm <= 255, f"T4 offset out of range: {imm}"
            p, w = {"_pre": (1, 1), "_post": (0, 1), "_off8": (1, 0)}[suffix]
            u = 1 if imm >= 0 else 0
            hw1 = WIDE_REG_BASE[baseop] | _reg(rn, 0, 15)
            hw2 = (
                (_reg(rd, 0, 15) << 12)
                | 0x800
                | (p << 10)
                | (u << 9)
                | (w << 8)
                | (abs(imm) & 0xFF)
            )
            return [hw1, hw2]
    if op in SHIFT_REG_SPEC:
        st, s = SHIFT_REG_SPEC[op]
        _, rd, rn, rm = item
        return [
            0xFA00 | (st << 5) | (s << 4) | _reg(rn, 0, 15),
            0xF000 | (_reg(rd, 0, 15) << 8) | _reg(rm, 0, 15),
        ]
    if op in EXT_SPEC:
        op1, has_rn = EXT_SPEC[op]
        if has_rn:
            _, rd, rn, rm, *rest = item
            rotate = rest[0] if rest else 0
        else:
            _, rd, rm, *rest = item
            rn = 15
            rotate = rest[0] if rest else 0
        assert 0 <= rotate <= 3, f"bad extend rotation {rotate}"
        return [
            0xFA00 | (op1 << 4) | _reg(rn, 0, 15),
            0xF000 | (_reg(rd, 0, 15) << 8) | 0x80 | (rotate << 4) | _reg(rm, 0, 14),
        ]
    if op == "clz":
        _, rd, rm = item
        rm_bits = _reg(rm, 0, 14)
        return [0xFAB0 | rm_bits, 0xF080 | (_reg(rd, 0, 15) << 8) | rm_bits]
    if op in REV_SPEC:
        _, rd, rm = item
        rm_bits = _reg(rm, 0, 14)
        return [
            0xFA90 | rm_bits,
            0xF080 | (_reg(rd, 0, 15) << 8) | (REV_SPEC[op] << 4) | rm_bits,
        ]
    if op in NEON_LANE_OPS:
        load = NEON_LANE_OPS[op]
        if len(item) == 6:
            _, size, vd, index, rn, rm = item
            align = 0
        elif len(item) == 7:
            _, size, vd, index, rn, rm, align = item
        else:
            _, size, vd, index, rn = item
            rm, align = 15, 0
        assert size in (8, 16, 32), f"bad NEON lane element size {size}"
        size_code = {8: 0, 16: 1, 32: 2}[size]
        assert 0 <= vd <= 31, f"bad NEON register d{vd}"
        assert 0 <= index < (1 << (3 - size_code)), f"bad NEON lane index {index}"
        shift = size_code + 1
        assert 0 <= align < (1 << shift), f"bad NEON lane alignment {align}"
        rn_bits = _reg(rn, 0, 15)
        dbit = (vd >> 4) & 1
        hw1 = 0xF980 | (dbit << 6) | (load << 5) | rn_bits
        nibble = (index << shift) | align
        hw2 = (((vd & 0xF) << 12) | (size_code << 10) | (nibble << 4)
               | _reg(rm, 0, 15))
        return [hw1, hw2]
    if op in NEON1_OPS:
        load = NEON1_OPS[op]
        if len(item) == 5:
            _, size, vd, count, rn = item
            rm, align = 15, 0
        elif len(item) == 6:
            _, size, vd, count, rn, rm = item
            align = 0
        else:
            _, size, vd, count, rn, rm, align = item
        assert size in NEON1_SIZE_CODE, f"bad NEON element size {size}"
        assert count in NEON1_ITYPE, f"bad NEON register count {count}"
        assert 0 <= vd <= 31 and vd + count <= 32, f"bad D register list {vd}+{count}"
        assert 0 <= align <= 3, f"bad NEON alignment {align}"
        assert not (align == 3 and count != 4), "align=256 requires four registers"
        assert not (align == 2 and count not in (2, 4)), "align=128 needs two or four registers"
        rn_bits = _reg(rn, 0, 15)
        assert rn_bits != 15, "NEON base register cannot be pc"
        dbit = (vd >> 4) & 1
        hw1 = 0xF900 | (dbit << 6) | (load << 5) | rn_bits
        hw2 = (
            ((vd & 0xF) << 12)
            | (NEON1_ITYPE[count] << 8)
            | (NEON1_SIZE_CODE[size] << 6)
            | ((align & 3) << 4)
            | _reg(rm, 0, 15)
        )
        return [hw1, hw2]
    return _encode_vfp(item)


def _encode_neon_struct(item: tuple) -> list[int]:
    """Encode NEON structure load/store multiple (VLD2/3/4, VST2/3/4).

    Tuple: (op, elem_size, vd, rn[, rm[, align[, spacing[, pairs]]]]).
    """
    op = item[0]
    assert op in NEON_STRUCT_OPS, f"bad structure op {op!r}"
    vals = list(item[1:]) + [15, 0, 1, 1]
    elem_size, vd, rn, rm, align, spacing, pairs = vals[:7]
    assert elem_size in (8, 16, 32), f"bad NEON structure element size {elem_size}"
    assert 0 <= vd <= 31, f"bad NEON structure destination d{vd}"
    load = op.startswith("vld")
    streams = int(op[3])
    if streams == 2:
        itype = {(2, 2): 3, (1, 1): 8, (2, 1): 9}.get((spacing, pairs))
    elif streams == 3:
        assert pairs == 1, "3-element structures have one pair"
        itype = {1: 4, 2: 5}.get(spacing)
    else:
        assert pairs == 1, "4-element structures have one pair"
        itype = {1: 0, 2: 1}.get(spacing)
    assert itype is not None, f"bad NEON structure spacing/pairs {spacing}/{pairs}"
    assert 0 <= align <= 3, f"bad NEON structure alignment {align}"
    if itype in (8, 9):
        assert align != 3, "align=256 not valid for this NEON structure form"
    if itype in (4, 5):
        assert align < 2, "align must be < 2 for this NEON structure form"
    max_reg = vd + (streams - 1) * spacing + (pairs - 1)
    assert max_reg <= 31, f"bad NEON structure register list d{vd} (max d{max_reg})"
    rn_bits = _reg(rn, 0, 15)
    assert rn_bits != 15, "NEON structure base register cannot be pc"
    size_code = NEON1_SIZE_CODE[elem_size]
    D, dlow = (vd >> 4) & 1, vd & 0xF
    hw1 = 0xF900 | (D << 6) | ((1 if load else 0) << 5) | rn_bits
    hw2 = ((dlow << 12) | (itype << 8) | (size_code << 6)
           | ((align & 3) << 4) | _reg(rm, 0, 15))
    return [hw1, hw2]


def _halfwords(item: tuple) -> list:
    """Return the halfwords for a non-label, non-branch instruction."""
    if item[0] in VFP_OPS:
        return _encode_vfp(item)
    if item[0] in VFP_MEM_OPS:
        return _encode_vfp_mem(item)
    if item[0] in VFP_MOV_OPS:
        return _encode_vfp_mov(item)
    if item[0] in NEON_DP_OPS:
        return _encode_neon_dp(item)
    if item[0] in NEON_TWO_MISC_OPS or item[0] in NEON_PERM_OPS:
        return _encode_neon_two_misc(item)
    if item[0] in NEON_VEXT_OPS:
        return _encode_neon_vext(item)
    if item[0] in NEON_DIFFLEN_OPS:
        return _encode_neon_diff(item)
    if item[0] in NEON_VSHRN_OPS:
        return _encode_neon_vshrn(item)
    if item[0] in NEON_SCALAR_MUL_OPS:
        return _encode_neon_scalar_mul(item)
    if item[0] in NEON_REPLICATE_OPS:
        return _encode_neon_replicate(item)
    if item[0] in NEON_STRUCT_OPS:
        return _encode_neon_struct(item)
    if item[0] in NEON_CVT_OPS:
        return _encode_neon_cvt(item)
    if item[0] in NEON_SHIFT_OPS:
        return _encode_neon_shiftimm(item)
    if item[0] == "neon_imm":
        return _encode_neon_imm(item)
    if item[0] == "neon_vmovl":
        return _encode_neon_vmovl(item)
    if item[0] in ("neon_vneg_f32", "neon_vabs_f32", "neon_vneg_i", "neon_vabs_i",
                   "neon_vqneg_i", "neon_vqabs_i"):
        return _encode_neon_negabs(item)
    if _is_32bit_op(item[0]):
        return _encode_thumb2(item)
    return [_encode_instr(item)]


def _branch32_halfwords(addr: int, target: int, kind: str, cond: int = 0) -> list:
    """Encode BL, B.W (unconditional T4), or B<cond>.W (T3)."""
    off = target - (addr + 4)
    assert off % 2 == 0, f"branch target not halfword aligned: {off}"
    if kind == "cond":
        assert -(1 << 20) <= off < (1 << 20), f"conditional wide branch out of range: {off}"
        s = (off >> 20) & 1
        j2 = (off >> 19) & 1
        j1 = (off >> 18) & 1
        imm6 = (off >> 12) & 0x3F
        imm11 = (off >> 1) & 0x7FF
        hw1 = 0xF000 | (s << 10) | ((cond & 0xF) << 6) | imm6
        hw2 = 0x8000 | (j1 << 13) | (j2 << 11) | imm11
        return [hw1, hw2]
    if kind == "blx":
        off = target - ((addr + 4) & ~3)
        assert off % 4 == 0, f"BLX target not word aligned: {off}"
        assert -(1 << 24) <= off < (1 << 24), f"BLX out of range: {off}"
        s = (off >> 24) & 1
        i1 = (off >> 23) & 1
        i2 = (off >> 22) & 1
        j1 = i1 ^ s ^ 1
        j2 = i2 ^ s ^ 1
        imm10 = (off >> 12) & 0x3FF
        imm10l = (off >> 2) & 0x3FF
        hw1 = 0xF000 | (s << 10) | imm10
        hw2 = 0xC000 | (j1 << 13) | (j2 << 11) | (imm10l << 1)
        return [hw1, hw2]
    assert -(1 << 24) <= off < (1 << 24), f"wide branch out of range: {off}"
    s = (off >> 24) & 1
    i1 = (off >> 23) & 1
    i2 = (off >> 22) & 1
    j1 = i1 ^ s ^ 1
    j2 = i2 ^ s ^ 1
    imm10 = (off >> 12) & 0x3FF
    imm11 = (off >> 1) & 0x7FF
    hw1 = 0xF000 | (s << 10) | imm10
    base = 0xD000 if kind == "bl" else 0x9000
    hw2 = base | (j1 << 13) | (j2 << 11) | imm11
    return [hw1, hw2]


def encode(program: list) -> bytes:
    """Assemble a program (list of instruction tuples and ("label", name) items)."""
    labels: dict[str, int] = {}
    addr = 0
    for item in program:
        if item[0] == "label":
            labels[item[1]] = addr
        else:
            addr += 4 if _is_32bit_op(item[0]) else 2

    out = bytearray()
    addr = 0
    for item in program:
        if item[0] == "label":
            continue
        if item[0] == "b":
            _, cond, label = item
            target = labels[label]
            off = (target - addr - 4) >> 1
            assert -128 <= off <= 127, f"branch out of range: {off}"
            hws = [(0b1101 << 12) | (COND[cond] << 8) | (off & 0xFF)]
        elif item[0] == "b_uncond":
            _, label = item
            target = labels[label]
            off = (target - addr - 4) >> 1
            assert -1024 <= off <= 1023, f"unconditional branch out of range: {off}"
            hws = [(0b11100 << 11) | (off & 0x7FF)]
        elif item[0] == "bl":
            hws = _branch32_halfwords(addr, labels[item[1]], "bl")
        elif item[0] in ("cbz", "cbnz"):
            _, rn, label = item
            target = labels[label]
            off = target - (addr + 4)
            assert off % 2 == 0 and 0 <= off <= 126, f"cbz/cbnz out of range: {off}"
            imm = off >> 1
            base = 0xB900 if item[0] == "cbnz" else 0xB100
            hws = [base | (((imm >> 5) & 1) << 9) | ((imm & 0x1F) << 3) | _reg(rn, 0, 7)]
        elif item[0] == "blx_imm":
            hws = _branch32_halfwords(addr, labels[item[1]], "blx")
        elif item[0] == "b_uncond_w":
            hws = _branch32_halfwords(addr, labels[item[1]], "b")
        elif item[0] == "b_w":
            _, cond, label = item
            hws = _branch32_halfwords(addr, labels[label], "cond", COND[cond])
        else:
            hws = _halfwords(item)
        for hw in hws:
            out += struct.pack("<H", hw)
            addr += 2
    return bytes(out)


# ---------------------------------------------------------------------------
# Decoder
# ---------------------------------------------------------------------------

def decode(data: bytes, base_addr: int = 0) -> list[dict]:
    """Decode halfwords into instruction dicts; addresses are `base_addr + off`.

    Branches carry absolute targets; PC-relative operands use the absolute
    instruction address.
    """
    instrs: list[dict] = []
    addr = base_addr
    pos = 0
    itstate = 0
    while pos + 2 <= len(data):
        hw1 = struct.unpack_from("<H", data, pos)[0]
        if (hw1 >> 11) >= 0b11101:  # 32-bit Thumb-2
            if pos + 4 > len(data):
                raise ValueError(f"truncated 32-bit instruction at {addr:#x}")
            hw2 = struct.unpack_from("<H", data, pos + 2)[0]
            if (hw1 >> 8) == 0xEE:
                d = _decode_vfp(hw1, hw2, addr)
            elif (
                (hw1 & 0xFFE0) == 0xEC40
                and (hw2 & 0x0F00) == 0x0B00
                and (hw2 & 0xD0) == 0x10
            ):
                d = _decode_vfp_mov_rr(hw1, hw2, addr)
            elif (hw1 & 0xFE00) == 0xEC00 and (hw2 & 0x0E00) == 0x0A00:
                d = _decode_vfp_mem(hw1, hw2, addr)
            elif (
                (hw1 & 0xFF00) == 0xFF00
                and (hw1 & 0xBF) == 0xBB
                and ((hw2 >> 8) & 0xF) in (6, 7)
                and (hw2 & 0x10) == 0
            ):
                d = _decode_neon_cvt(hw1, hw2, addr)
            elif (
                (hw1 & 0xEF00) == 0xEF00
                and (hw1 & 0xB8) == 0x80
                and (hw2 & 0x90) == 0x10
            ):
                d = _decode_neon_imm(hw1, hw2, addr)
            elif (
                (hw1 & 0xEF00) == 0xEF00
                and (hw1 & 0x80) == 0x80
                and (hw1 & 0x38) in (0x20, 0x10, 0x08)
                and (hw1 & 0x07) == 0
                and (hw2 & 0x0F00) == 0x0A00
                and (hw2 & 0xD0) == 0x10
            ):
                d = _decode_neon_vmovl(hw1, hw2, addr)
            elif (
                (hw1 & 0xEF00) == 0xEF00
                and (hw1 & 0xB0) == 0xB0
                and (hw1 & 0x03) in (0x00, 0x01)
                and ((hw1 >> 2) & 3) in (0, 1, 2)
                and (hw2 & 0x10) == 0
                and ((hw2 >> 8) & 0xF) in (0x3, 0x7)
            ):
                d = _decode_neon_negabs(hw1, hw2, addr)
            elif (hw1 & 0xFFB0) == 0xEFB0 and (hw2 & 0x10) == 0:
                d = _decode_neon_vext(hw1, hw2, addr)
            elif (
                (hw1 & 0xEF80) == 0xEF80
                and (hw1 & 0x30) in (0x10, 0x20)
                and (hw2 & 0x50) == 0x40
                and ((hw2 >> 8) & 0xF) in (0, 1, 2, 4, 5, 6, 8, 9, 0xA, 0xC, 0xD)
            ):
                d = _decode_neon_scalar_mul(hw1, hw2, addr)
            elif (
                (hw1 & 0xEF80) == 0xEF80
                and (hw1 & 0x30) != 0x30
                and (hw2 & 0x50) == 0
                and ((hw2 >> 8) & 0xF) in (0, 1, 2, 3, 4, 6, 8, 9, 0xA, 0xB, 0xC, 0xD)
            ):
                d = _decode_neon_diff(hw1, hw2, addr)
            elif (
                (hw1 & 0xEF80) == 0xEF80
                and (hw2 & 0x10) == 0x10
                and ((hw2 >> 8) & 0xF) in (8, 9)
                and (hw2 & 0x80) == 0
            ):
                d = _decode_neon_vshrn(hw1, hw2, addr)
            elif (hw1 & 0xFF80) == 0xFF80 and (hw2 & 0x10) == 0:
                d = _decode_neon_two_misc(hw1, hw2, addr)
            elif (hw1 & 0xEF80) == 0xEF80:
                d = _decode_neon_shiftimm(hw1, hw2, addr)
            elif (hw1 & 0xEF00) == 0xEF00:
                d = _decode_neon_dp(hw1, hw2, addr)
            else:
                d = _decode_thumb2(hw1, hw2, addr)
            d["size"] = 4
            pos += 4
        else:
            d = _decode_halfword(hw1, addr)
            d["size"] = 2
            pos += 2
        if d["op"] == "it":
            itstate = ((d["firstcond"] & 0xF) << 4) | (d["mask"] & 0xF)
        elif itstate:
            d["it_cond"] = (itstate >> 4) & 0xF
            next_it = (itstate & 0xE0) | ((itstate << 1) & 0x1F)
            if (next_it & 0x0F) == 0:
                d["it_last"] = True
                itstate = 0
            else:
                d["it_last"] = False
                itstate = next_it
        instrs.append(d)
        addr += d["size"]
    return instrs


def decode32_word(word: int, addr: int = 0) -> dict:
    """Decode one 32-bit Thumb-2 instruction word (first halfword in bits 31:16).

    This exposes the 32-bit decoder (VFP/NEON and Thumb-2 groups) so the ARM
    decoder can reuse it for encodings whose lower 24 bits match Thumb-2.
    """
    data = struct.pack("<HH", (word >> 16) & 0xFFFF, word & 0xFFFF)
    instrs = decode(data, addr)
    if len(instrs) != 1 or instrs[0].get("size") != 4:
        raise ValueError(f"not a 32-bit instruction word {word:#010x} at {addr:#x}")
    return instrs[0]


def _decode_wide_mem(hw1: int, hw2: int, addr: int) -> dict:
    rn = hw1 & 0xF
    base = hw1 & 0xFFF0
    reg_key = None
    for name, enc in WIDE_REG_BASE.items():
        if enc == base:
            reg_key = name
            break
    imm_key = None
    for name, enc in WIDE_IMM_BASE.items():
        if enc == base:
            imm_key = name
            break
    if reg_key is not None:
        if not (hw2 & 0x800):
            return {
                "op": reg_key,
                "rd": (hw2 >> 12) & 0xF,
                "rb": rn,
                "ro": hw2 & 0xF,
                "shift": (hw2 >> 4) & 3,
                "addr": addr,
            }
        rd = (hw2 >> 12) & 0xF
        p = (hw2 >> 10) & 1
        u = (hw2 >> 9) & 1
        w = (hw2 >> 8) & 1
        imm = hw2 & 0xFF
        if not u:
            imm = -imm
        post = not bool(p)
        return {
            "op": reg_key[: -len("_reg")],
            "rd": rd,
            "rn": rn,
            "imm": imm,
            "wb": bool(w) or post,
            "post": post,
            "addr": addr,
        }
    if imm_key is not None:
        imm = hw2 & 0xFFF
        if imm_key == "ldr_wide" and rn == 15:
            return {
                "op": "ldr_wide_literal",
                "rd": (hw2 >> 12) & 0xF,
                "target": (((addr + 4) & ~3) + imm) & 0xFFFFFFFF,
                "imm": imm,
                "addr": addr,
            }
        return {
            "op": imm_key,
            "rd": (hw2 >> 12) & 0xF,
            "rn": rn,
            "imm": imm,
            "wb": False,
            "post": False,
            "addr": addr,
        }
    raise ValueError(f"unsupported wide load/store {hw1:#06x} {hw2:#06x} at {addr:#x}")


def _decode_thumb2(hw1: int, hw2: int, addr: int) -> dict:
    """Decode supported 32-bit Thumb-2 non-VFP instructions."""
    if hw1 == 0xF3BF and (hw2 & 0xFF00) == 0x8F00:
        code = (hw2 >> 4) & 0xF
        option = hw2 & 0xF
        if code == 2 and option == 15:
            return {"op": "clrex", "addr": addr}
        if code in (4, 5, 6):
            return {
                "op": {4: "dsb", 5: "dmb", 6: "isb"}[code],
                "option": option,
                "addr": addr,
            }
        raise ValueError(f"unsupported barrier hint {hw1:#06x} {hw2:#06x} at {addr:#x}")
    if (hw1 & 0xFFFF) in (0xE92D, 0xE8BD):
        mask = hw2
        return {
            "op": "push_w" if hw1 == 0xE92D else "pop_w",
            "regs": [r for r in range(16) if (mask >> r) & 1],
            "addr": addr,
        }
    if (hw1 & 0xFFF0) in (0xF3C0, 0xF340, 0xF360) and (hw2 & 0x8020) == 0:
        base = hw1 & 0xFFF0
        rn = hw1 & 0xF
        if base == 0xF3C0:
            op = "ubfx"
        elif base == 0xF340:
            op = "sbfx"
        else:
            op = "bfc" if rn == 15 else "bfi"
        lsb = (((hw2 >> 12) & 7) << 2) | ((hw2 >> 6) & 3)
        field = hw2 & 0x1F
        width = field + 1 if op in ("ubfx", "sbfx") else field - lsb + 1
        if not (1 <= width <= 32 and lsb + width <= 32 and lsb <= 31):
            raise ValueError(f"invalid bitfield range at {addr:#x}")
        return {
            "op": op,
            "rd": (hw2 >> 8) & 0xF,
            "rn": rn,
            "lsb": lsb,
            "width": width,
            "addr": addr,
        }
    if (hw1 & 0xFFF0) == 0xFB00 and (hw2 & 0x00E0) == 0:
        ra = (hw2 >> 12) & 0xF
        opbit = (hw2 >> 4) & 1
        if ra == 15:
            if opbit:
                raise ValueError(f"invalid MLS encoding at {addr:#x}")
            op = "mul"
        else:
            op = "mls" if opbit else "mla"
        return {
            "op": op,
            "rd": (hw2 >> 8) & 0xF,
            "rn": hw1 & 0xF,
            "rm": hw2 & 0xF,
            "ra": ra,
            "addr": addr,
        }
    if (hw1 & 0xFFF0) in (0xFB50, 0xFB60) and (hw2 & 0x00E0) == 0:
        sub = (hw1 & 0xF0) == 0x60
        rnd = bool((hw2 >> 4) & 1)
        rd = (hw2 >> 8) & 0xF
        ra = (hw2 >> 12) & 0xF
        rn = hw1 & 0xF
        rm = hw2 & 0xF
        if ra == 15 and not sub:
            op = "smmulr" if rnd else "smmul"
        elif not sub:
            op = "smmlar" if rnd else "smmla"
        else:
            op = "smmlsr" if rnd else "smmls"
        return {"op": op, "rd": rd, "rn": rn, "rm": rm, "ra": ra, "addr": addr}
    if (hw1 & 0xFFD0) == 0xFB10 and (hw2 & 0x00C0) == 0:
        wbit = bool((hw1 >> 5) & 1)
        if wbit and (hw2 & 0x0020):
            raise ValueError(f"invalid SMULW encoding at {addr:#x}")
        sel = (hw2 >> 4) & 3
        if wbit:
            sel &= 1
        ra = (hw2 >> 12) & 0xF
        rd = (hw2 >> 8) & 0xF
        rn = hw1 & 0xF
        rm = hw2 & 0xF
        if wbit:
            tail = "t" if sel else "b"
            op = ("smlaw" if ra != 15 else "smulw") + tail
        else:
            tail = ("bb", "bt", "tb", "tt")[sel]
            op = ("smla" if ra != 15 else "smul") + tail
        return {"op": op, "rd": rd, "rn": rn, "rm": rm, "ra": ra, "addr": addr}
    if (hw1 & 0xFFF0) == 0xFAB0 and (hw2 & 0xF0F0) == 0xF080:
        rm = hw1 & 0xF
        if (hw2 & 0xF) != rm:
            raise ValueError(f"invalid CLZ encoding at {addr:#x}")
        return {"op": "clz", "rd": (hw2 >> 8) & 0xF, "rm": rm, "addr": addr}
    if (hw1 & 0xFF80) == 0xFB80 and (hw2 & 0x00F0) == 0:
        unsigned = bool((hw1 >> 5) & 1)
        accum = bool((hw1 >> 6) & 1)
        op = ("umlal" if unsigned else "smlal") if accum else ("umull" if unsigned else "smull")
        return {
            "op": op,
            "rdlo": (hw2 >> 12) & 0xF,
            "rdhi": (hw2 >> 8) & 0xF,
            "rn": hw1 & 0xF,
            "rm": hw2 & 0xF,
            "addr": addr,
        }
    if (
        (hw1 & 0xFE00) == 0xE800
        and ((hw1 >> 7) & 3) in (1, 2)
        and (hw1 & 0x40) == 0
    ):
        if hw2 == 0:
            raise ValueError(f"empty LDM/STM register list at {addr:#x}")
        return {
            "op": "ldm_w" if (hw1 >> 4) & 1 else "stm_w",
            "rn": hw1 & 0xF,
            "regs": [r for r in range(16) if (hw2 >> r) & 1],
            "wback": bool((hw1 >> 5) & 1),
            "db": ((hw1 >> 7) & 3) == 2,
            "addr": addr,
        }
    if (hw1 & 0xFBF0) in (0xF240, 0xF2C0) and (hw2 & 0x8000) == 0:
        imm16 = (
            ((hw1 & 0xF) << 12)
            | (((hw1 >> 10) & 1) << 11)
            | (((hw2 >> 12) & 7) << 8)
            | (hw2 & 0xFF)
        )
        return {
            "op": "movw" if (hw1 & 0xFBF0) == 0xF240 else "movt",
            "rd": (hw2 >> 8) & 0xF,
            "imm16": imm16,
            "addr": addr,
        }
    if (hw1 & 0xFF80) == 0xF980 and (hw1 & 0x10) == 0:
        size_code = (hw2 >> 10) & 3
        if size_code == 3:
            if (hw1 >> 5) & 1 == 0:
                raise ValueError(f"unsupported NEON replicate store at {addr:#x}")
            rep_size = (hw2 >> 6) & 3
            if rep_size == 3 or (hw2 & 0x300) != 0:
                raise ValueError(f"invalid NEON replicate encoding at {addr:#x}")
            count = 2 if (hw2 & 0x20) else 1
            rv = (((hw1 >> 6) & 1) << 4) | ((hw2 >> 12) & 0xF)
            if rv + count > 32:
                raise ValueError(f"invalid NEON replicate register list at {addr:#x}")
            rn = hw1 & 0xF
            rm = hw2 & 0xF
            return {
                "op": "vld1_replicate",
                "elem_size": 8 << rep_size,
                "vd": rv,
                "count": count,
                "rn": rn,
                "rm": rm,
                "align": (hw2 >> 4) & 1,
                "wback": rm != 15,
                "register_index": rm not in (13, 15),
                "addr": addr,
            }
        nibble = (hw2 >> 4) & 0xF
        shift = size_code + 1
        index = (nibble >> shift) & ((1 << (3 - size_code)) - 1)
        align = nibble & ((1 << shift) - 1)
        rm = hw2 & 0xF
        return {
            "op": "vld1_lane" if ((hw1 >> 5) & 1) else "vst1_lane",
            "elem_size": 8 << size_code,
            "vd": (((hw1 >> 6) & 1) << 4) | ((hw2 >> 12) & 0xF),
            "index": index,
            "rn": hw1 & 0xF,
            "rm": rm,
            "align": align,
            "wback": rm != 15,
            "register_index": rm not in (13, 15),
            "addr": addr,
        }
    if (hw1 & 0xFF90) == 0xF900 and (hw1 & 0x10) == 0:
        itype = (hw2 >> 8) & 0xF
        rm = hw2 & 0xF
        align = (hw2 >> 4) & 3
        size_code = (hw2 >> 6) & 3
        vd = (((hw1 >> 6) & 1) << 4) | ((hw2 >> 12) & 0xF)
        if itype in NEON1_ITYPE_TO_COUNT:
            return {
                "op": "vld1_multi" if ((hw1 >> 5) & 1) else "vst1_multi",
                "elem_size": NEON1_CODE_SIZE[size_code],
                "vd": vd,
                "count": NEON1_ITYPE_TO_COUNT[itype],
                "rn": hw1 & 0xF,
                "rm": rm,
                "align": align,
                "wback": rm != 15,
                "register_index": rm not in (13, 15),
                "addr": addr,
            }
        if itype not in NEON_STRUCT_ITYPE:
            raise ValueError(f"unsupported NEON load/store itype {itype:#x} at {addr:#x}")
        if size_code == 3:
            raise ValueError(f"invalid NEON structure element size at {addr:#x}")
        if itype in (8, 9) and align == 3:
            raise ValueError(f"invalid NEON structure alignment at {addr:#x}")
        if itype in (4, 5) and align >= 2:
            raise ValueError(f"invalid NEON structure alignment at {addr:#x}")
        streams, spacing, pairs = NEON_STRUCT_ITYPE[itype]
        max_reg = vd + (streams - 1) * spacing + (pairs - 1)
        if max_reg > 31:
            raise ValueError(f"invalid NEON structure register list at {addr:#x}")
        return {
            "op": ("vld" if (hw1 >> 5) & 1 else "vst") + str(streams) + "_multi",
            "elem_size": 8 << size_code,
            "vd": vd,
            "rn": hw1 & 0xF,
            "rm": rm,
            "align": align,
            "spacing": spacing,
            "pairs": pairs,
            "wback": rm != 15,
            "register_index": rm not in (13, 15),
            "addr": addr,
        }
    if (hw1 & 0xFFF0) == 0xE8D0 and (hw2 & 0xFFE0) == 0xF000:
        rm = hw2 & 0xF
        if rm == 15:
            raise ValueError(f"invalid TBB/TBH Rm=pc at {addr:#x}")
        return {
            "op": "tbh" if (hw2 >> 4) & 1 else "tbb",
            "rn": hw1 & 0xF,
            "rm": rm,
            "addr": addr,
        }
    if (hw1 & 0xFFF0) == 0xE850 and (hw2 & 0x0F00) == 0x0F00:
        return {
            "op": "ldrex",
            "rt": (hw2 >> 12) & 0xF,
            "rn": hw1 & 0xF,
            "imm": (hw2 & 0xFF) * 4,
            "addr": addr,
        }
    if (hw1 & 0xFFF0) == 0xE840:
        return {
            "op": "strex",
            "rd": (hw2 >> 8) & 0xF,
            "rt": (hw2 >> 12) & 0xF,
            "rn": hw1 & 0xF,
            "imm": (hw2 & 0xFF) * 4,
            "addr": addr,
        }
    if (hw1 & 0xFFF0) in (0xE8D0, 0xE8C0):
        load = (hw1 & 0xFFF0) == 0xE8D0
        sz = (hw2 >> 4) & 0xF
        rt = (hw2 >> 12) & 0xF
        mid = (hw2 >> 8) & 0xF
        low = hw2 & 0xF
        rn = hw1 & 0xF
        if sz in (4, 5):
            if mid != 0xF or (load and low != 0xF) or (not load and low == rt):
                raise ValueError(f"invalid exclusive byte/halfword form {hw1:#06x} {hw2:#06x} at {addr:#x}")
            name = ("ldrexb" if sz == 4 else "ldrexh") if load else ("strexb" if sz == 4 else "strexh")
            d = {"op": name, "rt": rt, "rn": rn, "addr": addr}
            if not load:
                d["rd"] = low
            return d
        if sz == 7:
            rt2 = mid
            if load:
                if low != 0xF:
                    raise ValueError(f"invalid LDREXD form {hw1:#06x} {hw2:#06x} at {addr:#x}")
                return {"op": "ldrexd", "rt": rt, "rt2": rt2, "rn": rn, "addr": addr}
            if low == 15 or low in (rt, rt2):
                raise ValueError(f"invalid STREXD form {hw1:#06x} {hw2:#06x} at {addr:#x}")
            return {"op": "strexd", "rd": low, "rt": rt, "rt2": rt2, "rn": rn, "addr": addr}
        raise ValueError(f"unsupported exclusive load/store form {hw1:#06x} {hw2:#06x} at {addr:#x}")
    if (hw1 & 0xFE40) == 0xE840:
        p = (hw1 >> 8) & 1
        u = (hw1 >> 7) & 1
        w = (hw1 >> 5) & 1
        l = (hw1 >> 4) & 1
        rn = hw1 & 0xF
        rt = (hw2 >> 12) & 0xF
        rt2 = (hw2 >> 8) & 0xF
        if rn == 15 or (p == 0 and w == 0):
            raise ValueError(f"unsupported LDRD/STRD form {hw1:#06x} {hw2:#06x} at {addr:#x}")
        if rt == 15 or rt2 == 15 or rt == rt2:
            raise ValueError(f"invalid LDRD/STRD registers {hw1:#06x} {hw2:#06x} at {addr:#x}")
        imm = (hw2 & 0xFF) * 4
        if not u:
            imm = -imm
        base = "ldrd" if l else "strd"
        if p and not w:
            op = base
        elif p and w:
            op = base + "_pre"
        else:
            op = base + "_post"
        return {"op": op, "rt": rt, "rt2": rt2, "rn": rn, "imm": imm, "addr": addr}
    if (hw1 >> 8) in (0xF8, 0xF9):
        return _decode_wide_mem(hw1, hw2, addr)
    if (
        (hw1 >> 11) == 0b11110
        and not (hw2 & 0x8000)
        and not (hw1 & 0x0200)
    ):
        imm12 = (
            (((hw1 >> 10) & 1) << 11)
            | (((hw2 >> 12) & 7) << 8)
            | (hw2 & 0xFF)
        )
        mdop = (hw1 >> 5) & 0xF
        if mdop not in DP_MOD_OPS:
            raise ValueError(f"unsupported modified-immediate op {mdop:#x} at {addr:#x}")
        imm32, carry = thumb_expand_imm(imm12)
        return {
            "op": "dp_imm",
            "mdop": mdop,
            "s": (hw1 >> 4) & 1,
            "rd": (hw2 >> 8) & 0xF,
            "rn": hw1 & 0xF,
            "imm32": imm32,
            "carry": carry,
            "addr": addr,
        }
    if (
        (hw1 >> 11) == 0b11110
        and (hw1 & 0x0200)
        and not (hw2 & 0x8000)
        and not (hw1 & 0x0100)
        and not (hw1 & 0x0040)
        and not (hw1 & 0x0010)
        and (hw1 & 0x00A0) in (0, 0x00A0)
    ):
        imm12 = (
            (((hw1 >> 10) & 1) << 11)
            | (((hw2 >> 12) & 7) << 8)
            | (hw2 & 0xFF)
        )
        return {
            "op": "subw" if (hw1 & 0x00A0) == 0x00A0 else "addw",
            "rd": (hw2 >> 8) & 0xF,
            "rn": hw1 & 0xF,
            "imm12": imm12,
            "addr": addr,
        }
    if (hw1 >> 11) == 0b11110 and (hw2 & 0x8000):
        if (hw2 & 0x4000) and (hw2 & 0x1000):
            kind = "bl"
        elif (hw2 & 0x4000) and not (hw2 & 0x1000):
            kind = "blx"
        elif not (hw2 & 0x4000) and (hw2 & 0x1000):
            kind = "b"
        elif not (hw2 & 0x4000) and not (hw2 & 0x1000):
            kind = "cond"
        else:
            raise ValueError(f"unsupported branch encoding {hw1:#06x} {hw2:#06x} at {addr:#x}")
        if kind == "cond":
            s = (hw1 >> 10) & 1
            cond = (hw1 >> 6) & 0xF
            imm6 = hw1 & 0x3F
            j1 = (hw2 >> 13) & 1
            j2 = (hw2 >> 11) & 1
            imm11 = hw2 & 0x7FF
            raw = (s << 20) | (j2 << 19) | (j1 << 18) | (imm6 << 12) | (imm11 << 1)
            if raw & (1 << 20):
                raw -= 1 << 21
            return {"op": "b", "cond": cond, "target": addr + 4 + raw, "addr": addr}
        if kind == "blx":
            s = (hw1 >> 10) & 1
            imm10 = hw1 & 0x3FF
            j1 = (hw2 >> 13) & 1
            j2 = (hw2 >> 11) & 1
            i1 = j1 ^ s ^ 1
            i2 = j2 ^ s ^ 1
            imm10l = (hw2 >> 1) & 0x3FF
            raw = (s << 24) | (i1 << 23) | (i2 << 22) | (imm10 << 12) | (imm10l << 2)
            if raw & (1 << 24):
                raw -= 1 << 25
            target = (((addr + 4) & ~3) + raw) & 0xFFFFFFFF
            return {"op": "blx_imm", "target": target, "addr": addr}
        s = (hw1 >> 10) & 1
        imm10 = hw1 & 0x3FF
        j1 = (hw2 >> 13) & 1
        j2 = (hw2 >> 11) & 1
        i1 = j1 ^ s ^ 1
        i2 = j2 ^ s ^ 1
        imm11 = hw2 & 0x7FF
        raw = (s << 24) | (i1 << 23) | (i2 << 22) | (imm10 << 12) | (imm11 << 1)
        if raw & (1 << 24):
            raw -= 1 << 25
        target = addr + 4 + raw
        if kind == "bl":
            return {"op": "bl", "target": target, "addr": addr}
        return {"op": "b_uncond", "target": target, "addr": addr}
    if (hw1 & 0xFE00) == 0xEA00:
        mdop = (hw1 >> 5) & 0xF
        if mdop == 6:
            if (hw1 >> 4) & 1 or (hw2 & 0x10):
                raise ValueError(f"invalid PKH encoding at {addr:#x}")
            imm = (((hw2 >> 12) & 7) << 2) | ((hw2 >> 6) & 3)
            tb = (hw2 >> 5) & 1
            return {
                "op": "pkhtb" if tb else "pkhbt",
                "rd": (hw2 >> 8) & 0xF,
                "rn": hw1 & 0xF,
                "rm": hw2 & 0xF,
                "imm": imm,
                "addr": addr,
            }
        if mdop not in DP_MOD_OPS:
            raise ValueError(f"unsupported register-DP op {mdop:#x} at {addr:#x}")
        st = (hw2 >> 4) & 3
        amt = (((hw2 >> 12) & 7) << 2) | ((hw2 >> 6) & 3)
        return {
            "op": "dp_reg",
            "mdop": mdop,
            "s": (hw1 >> 4) & 1,
            "rd": (hw2 >> 8) & 0xF,
            "rn": hw1 & 0xF,
            "rm": hw2 & 0xF,
            "shift_type": st,
            "shift_amount": amt,
            "addr": addr,
        }
    if (hw1 & 0xFF80) == 0xFA00 and (hw2 & 0xF0F0) == 0xF000:
        return {
            "op": "shift_reg",
            "shift_type": (hw1 >> 5) & 3,
            "s": (hw1 >> 4) & 1,
            "rn": hw1 & 0xF,
            "rd": (hw2 >> 8) & 0xF,
            "rm": hw2 & 0xF,
            "addr": addr,
        }
    if (hw1 & 0xFF80) == 0xFA00 and (hw2 & 0xF0C0) == 0xF080:
        op1 = (hw1 >> 4) & 7
        rn = hw1 & 0xF
        rm = hw2 & 0xF
        if rm == 15:
            raise ValueError(f"invalid extend Rm=pc at {addr:#x}")
        if op1 in (2, 3):
            if rn != 15:
                raise ValueError(f"invalid extend Rn!=pc for op {op1} at {addr:#x}")
            kind = "sxtb16" if op1 == 2 else "uxtb16"
        elif op1 in (0, 1, 4, 5):
            names = {
                0: ("sxth", "sxtah"),
                1: ("uxth", "uxtah"),
                4: ("sxtb", "sxtab"),
                5: ("uxtb", "uxtab"),
            }
            kind = names[op1][0 if rn == 15 else 1]
        else:
            raise ValueError(f"unsupported extend op {op1} at {addr:#x}")
        return {
            "op": "ext",
            "kind": kind,
            "rd": (hw2 >> 8) & 0xF,
            "rn": rn,
            "rm": rm,
            "rotate": (hw2 >> 4) & 3,
            "addr": addr,
        }
    if (hw1 & 0xFFF0) == 0xFA90:
        rm = hw1 & 0xF
        sub = (hw2 >> 4) & 0xF
        if (
            rm == 15
            or (hw2 & 0xF) != rm
            or (hw2 & 0xF000) != 0xF000
            or sub not in (8, 9, 10, 11)
        ):
            raise ValueError(f"invalid byte-reverse encoding {hw1:#06x} {hw2:#06x} at {addr:#x}")
        return {
            "op": "rev",
            "kind": ("rev", "rev16", "rbit", "revsh")[sub - 8],
            "rd": (hw2 >> 8) & 0xF,
            "rm": rm,
            "addr": addr,
        }
    raise ValueError(f"unsupported Thumb-2 halfword {hw1:#06x} {hw2:#06x} at {addr:#x}")


def _decode_vfp_mem(hw1: int, hw2: int, addr: int) -> dict:
    p = (hw1 >> 8) & 1
    u = (hw1 >> 7) & 1
    d = (hw1 >> 6) & 1
    w = (hw1 >> 5) & 1
    l = (hw1 >> 4) & 1
    rn = hw1 & 0xF
    sz = (hw2 >> 8) & 1
    imm8 = hw2 & 0xFF
    if p == 1 and w == 0:
        if sz == 0:
            vd = (((hw2 >> 12) & 0xF) << 1) | d
        else:
            vd = ((hw2 >> 12) & 0xF) | (d << 4)
        imm = imm8 * 4
        if not u:
            imm = -imm
        return {
            "op": ("vldr" if l else "vstr") + ("_f64" if sz else "_f32"),
            "vd": vd,
            "rn": rn,
            "imm": imm,
            "addr": addr,
        }
    if not ((p == 0 and u == 1) or (p == 1 and u == 0)):
        raise ValueError(f"unsupported VFP multiple mode {hw1:#06x} at {addr:#x}")
    if sz == 0:
        vd = (((hw2 >> 12) & 0xF) << 1) | d
        count = imm8
        elem = 4
        if count == 0 or vd + count > 32:
            raise ValueError(f"invalid VFP single register list {hw1:#06x} {hw2:#06x} at {addr:#x}")
    else:
        vd = ((hw2 >> 12) & 0xF) | (d << 4)
        if imm8 == 0 or imm8 % 2:
            raise ValueError(f"invalid VFP double register list {hw1:#06x} {hw2:#06x} at {addr:#x}")
        count = imm8 // 2
        elem = 8
        if vd + count > 32:
            raise ValueError(f"VFP double register d{vd}+ list overflow at {addr:#x}")
    return {
        "op": "vldm" if l else "vstm",
        "mode": "ia" if p == 0 else "db",
        "vd": vd,
        "rn": rn,
        "elem": elem,
        "count": count,
        "wback": bool(w),
        "addr": addr,
    }


def _decode_neon_imm(hw1: int, hw2: int, addr: int) -> dict:
    """Decode NEON modified-immediate VMOV/VMVN/VORR/VBIC."""
    d = (hw1 >> 6) & 1
    vd = (d << 4) | ((hw2 >> 12) & 0xF)
    cmode = (hw2 >> 8) & 0xF
    q = (hw2 >> 6) & 1
    opbit = (hw2 >> 5) & 1
    imm8 = (((hw1 >> 12) & 1) << 7) | ((hw1 & 7) << 4) | (hw2 & 0xF)
    if q and (vd & 1):
        raise ValueError(f"invalid NEON Q register at {addr:#x}")
    if cmode == 15 and opbit == 1:
        raise ValueError(f"undefined NEON immediate encoding at {addr:#x}")
    return {
        "op": "neon_imm", "vd": vd, "cmode": cmode, "opbit": opbit,
        "imm8": imm8, "q": q, "addr": addr,
    }


def _decode_neon_cvt(hw1: int, hw2: int, addr: int) -> dict:
    """Decode NEON single-precision float <-> 32-bit integer conversion."""
    d = (hw1 >> 6) & 1
    dlow = (hw2 >> 12) & 0xF
    mid = (hw2 >> 8) & 0xF
    unsigned = (hw2 >> 7) & 1
    q = (hw2 >> 6) & 1
    m = (hw2 >> 5) & 1
    mlow = hw2 & 0xF
    vd = (d << 4) | dlow
    vm = (m << 4) | mlow
    if q and ((vd & 1) or (vm & 1)):
        raise ValueError(f"invalid NEON Q register at {addr:#x}")
    if mid == 7:
        op = "neon_vcvt_u32_f32" if unsigned else "neon_vcvt_s32_f32"
    elif mid == 6:
        op = "neon_vcvt_f32_u32" if unsigned else "neon_vcvt_f32_s32"
    else:
        raise ValueError(f"unsupported NEON convert {hw1:#06x} {hw2:#06x} at {addr:#x}")
    return {"op": op, "vd": vd, "vm": vm, "q": q, "addr": addr}


def _decode_neon_vmovl(hw1: int, hw2: int, addr: int) -> dict:
    return {
        "op": "neon_vmovl",
        "vd": (((hw1 >> 6) & 1) << 4) | ((hw2 >> 12) & 0xF),
        "vm": (((hw2 >> 5) & 1) << 4) | (hw2 & 0xF),
        "bits": {0x20: 32, 0x10: 16, 0x08: 8}[hw1 & 0x38],
        "unsigned": bool((hw1 >> 12) & 1),
        "addr": addr,
    }


def _decode_neon_negabs(hw1: int, hw2: int, addr: int) -> dict:
    mid = (hw2 >> 8) & 0xF
    is_vq = (hw1 & 1) == 0
    is_float = mid == 0x7
    neg = bool((hw2 >> 7) & 1)
    if is_vq:
        if not is_float:
            raise ValueError(f"unsupported NEON saturating neg/abs at {addr:#x}")
        op = "neon_vqneg_i" if neg else "neon_vqabs_i"
        bits = 8 << ((hw1 >> 2) & 3)
    else:
        if mid not in (0x3, 0x7):
            raise ValueError(f"unsupported NEON neg/abs encoding at {addr:#x}")
        op = f"neon_{'vneg' if neg else 'vabs'}_{'f32' if is_float else 'i'}"
        bits = 32 if is_float else (8 << ((hw1 >> 2) & 3))
    vd = (((hw1 >> 6) & 1) << 4) | ((hw2 >> 12) & 0xF)
    vm = (((hw2 >> 5) & 1) << 4) | (hw2 & 0xF)
    q = (hw2 >> 6) & 1
    if q and ((vd & 1) or (vm & 1)):
        raise ValueError(f"invalid NEON Q register at {addr:#x}")
    return {
        "op": op,
        "vd": vd,
        "vm": vm,
        "bits": bits,
        "q": q,
        "addr": addr,
    }


def _decode_neon_shiftimm(hw1: int, hw2: int, addr: int) -> dict:
    """Decode NEON shift-by-immediate (VSHL/VSHR/VSRA/VSLI/VSRI)."""
    u = (hw1 >> 12) & 1
    d = (hw1 >> 6) & 1
    imm6 = hw1 & 0x3F
    dlow = (hw2 >> 12) & 0xF
    op8 = (hw2 >> 8) & 0xF
    lbit = (hw2 >> 7) & 1
    q = (hw2 >> 6) & 1
    m = (hw2 >> 5) & 1
    b4 = (hw2 >> 4) & 1
    mlow = hw2 & 0xF
    if b4 != 1:
        raise ValueError(f"unsupported NEON shift {hw1:#06x} {hw2:#06x} at {addr:#x}")
    vd = (d << 4) | dlow
    vn = (m << 4) | mlow
    if q and ((vd & 1) or (vn & 1)):
        raise ValueError(f"invalid NEON Q register at {addr:#x}")
    if op8 in (0xE, 0xF):
        if lbit or imm6 < 32:
            raise ValueError(f"invalid NEON fixed-point convert {hw1:#06x} {hw2:#06x} at {addr:#x}")
        fbits = 64 - imm6
        if op8 == 0xF:
            op = "neon_vcvt_u32_f32_fix" if u else "neon_vcvt_s32_f32_fix"
        else:
            op = "neon_vcvt_f32_u32_fix" if u else "neon_vcvt_f32_s32_fix"
        return {"op": op, "vd": vd, "vm": vn, "fbits": fbits, "q": q, "addr": addr}
    if lbit:
        width = 64
    elif imm6 >= 32:
        width = 32
    elif imm6 >= 16:
        width = 16
    elif imm6 >= 8:
        width = 8
    else:
        raise ValueError(f"unsupported NEON shift {hw1:#06x} {hw2:#06x} at {addr:#x}")
    if op8 == 5:
        op = "neon_vsli" if u else "neon_vshl_i"
    elif op8 == 4:
        if not u:
            raise ValueError(f"unsupported NEON shift {hw1:#06x} {hw2:#06x} at {addr:#x}")
        op = "neon_vsri"
    elif op8 == 1:
        op = "neon_vsra_u" if u else "neon_vsra_s"
    elif op8 == 0:
        op = "neon_vshr_u" if u else "neon_vshr_s"
    else:
        raise ValueError(f"unsupported NEON shift {hw1:#06x} {hw2:#06x} at {addr:#x}")
    if op in ("neon_vshl_i", "neon_vsli"):
        imm = imm6 if width == 64 else imm6 - width
        if not 0 <= imm < width:
            raise ValueError(f"invalid NEON shift amount {imm} at {addr:#x}")
    else:
        imm = 64 - imm6 if width == 64 else 2 * width - imm6
        if not 1 <= imm <= width:
            raise ValueError(f"invalid NEON shift amount {imm} at {addr:#x}")
    return {"op": op, "vd": vd, "vn": vn, "q": q,
            "width": width, "imm": imm, "addr": addr}


def _decode_neon_dp(hw1: int, hw2: int, addr: int) -> dict:
    """Decode a NEON data-processing (three same-length) instruction."""
    u = (hw1 >> 12) & 1
    d = (hw1 >> 6) & 1
    size = (hw1 >> 4) & 3
    nlow = hw1 & 0xF
    dlow = (hw2 >> 12) & 0xF
    mid = (hw2 >> 8) & 0xF
    n = (hw2 >> 7) & 1
    q = (hw2 >> 6) & 1
    m = (hw2 >> 5) & 1
    b4 = (hw2 >> 4) & 1
    mlow = hw2 & 0xF
    vd = (d << 4) | dlow
    vn = (n << 4) | nlow
    vm = (m << 4) | mlow
    if q and ((vd & 1) or (vn & 1) or (vm & 1)):
        raise ValueError(f"invalid NEON Q register at {addr:#x}")
    base = {"vd": vd, "vn": vn, "vm": vm, "q": q, "addr": addr}
    if mid == 0x0 and b4 == 0:
        if size not in (0, 1, 2):
            raise ValueError(f"invalid NEON halving add size at {addr:#x}")
        return {**base, "op": "neon_vhadd_i", "bits": 8 << size, "unsigned": bool(u)}
    if mid == 0x2 and b4 == 0:
        if size not in (0, 1, 2):
            raise ValueError(f"invalid NEON halving sub size at {addr:#x}")
        return {**base, "op": "neon_vhsub_i", "bits": 8 << size, "unsigned": bool(u)}
    if mid == 0x0 and b4 == 1:
        return {**base, "op": "neon_vqadd_i", "bits": 8 << size, "unsigned": bool(u)}
    if mid == 0x2 and b4 == 1:
        return {**base, "op": "neon_vqsub_i", "bits": 8 << size, "unsigned": bool(u)}
    if mid == 0x6:
        if size == 3:
            raise ValueError(f"invalid NEON min/max size at {addr:#x}")
        op = "neon_vmin_i" if b4 else "neon_vmax_i"
        return {**base, "op": op, "bits": 8 << size, "unsigned": bool(u)}
    if mid == 0xB and b4 == 0:
        if size not in (1, 2):
            raise ValueError(f"invalid NEON qdmulh size at {addr:#x}")
        op = "neon_vqrdmulh" if u else "neon_vqdmulh"
        return {**base, "op": op, "bits": 8 << size}
    if mid == 0x8 and b4 == 0:
        op = "neon_sub_i" if u else "neon_add_i"
        return {**base, "op": op, "bits": 8 << size}
    if mid == 0x8 and b4 == 1 and size in (0, 1, 2):
        op = "neon_vceq_i" if u else "neon_vtst"
        return {**base, "op": op, "bits": 8 << size}
    if mid == 0x9 and b4 == 0 and size in (0, 1, 2):
        op = "neon_vmls_i" if u else "neon_vmla_i"
        return {**base, "op": op, "bits": 8 << size}
    if mid == 0x9 and b4 == 1 and u == 0 and size in (0, 1, 2):
        return {**base, "op": "neon_mul_i", "bits": 8 << size}
    if mid == 0x3 and size in (0, 1, 2):
        op = "neon_vcge_i" if b4 else "neon_vcgt_i"
        return {**base, "op": op, "bits": 8 << size, "unsigned": bool(u)}
    if mid == 0x4 and b4 == 0:
        return {
            **base, "op": "neon_vshl_reg", "bits": 8 << size,
            "unsigned": bool(u), "vn": vn, "vm": vm,
        }
    if mid == 0xA and size in (0, 1, 2) and q == 0:
        op = "neon_vpmin_i" if b4 else "neon_vpmax_i"
        return {**base, "op": op, "bits": 8 << size, "unsigned": bool(u), "q": 0}
    if mid == 0xB and b4 == 1 and u == 0 and size in (0, 1, 2) and q == 0:
        return {**base, "op": "neon_vpadd_i", "bits": 8 << size, "q": 0}
    if mid == 0xD and b4 == 0 and u == 0:
        if size == 0:
            return {**base, "op": "neon_add_f32"}
        if size == 2:
            return {**base, "op": "neon_sub_f32"}
    if mid == 0xD and b4 == 0 and u == 1 and size == 0 and q == 0:
        return {**base, "op": "neon_vpadd_f32", "q": 0}
    if mid == 0xD and b4 == 1 and u == 1 and size == 0:
        return {**base, "op": "neon_mul_f32"}
    if mid == 0xE and b4 == 0:
        mapping = {(0, 0): "neon_vceq_f32", (1, 0): "neon_vcge_f32", (1, 2): "neon_vcgt_f32"}
        op = mapping.get((u, size))
        if op is not None:
            return {**base, "op": op}
    if mid == 0xF and b4 == 1 and u == 0:
        if size == 0:
            return {**base, "op": "neon_vrecps_f32"}
        if size == 2:
            return {**base, "op": "neon_vrsqrts_f32"}
    if mid == 0xF and b4 == 0 and (size & 1) == 0:
        if u == 0:
            op = "neon_vmin_f32" if (size & 2) else "neon_vmax_f32"
            return {**base, "op": op}
        if q == 0:
            op = "neon_vpmin_f32" if (size & 2) else "neon_vpmax_f32"
            return {**base, "op": op, "q": 0}
    bit_ops = {
        (0, 0): "neon_and", (0, 2): "neon_orr", (1, 0): "neon_eor",
        (0, 1): "neon_bic", (0, 3): "neon_orn",
        (1, 1): "neon_vbsl", (1, 2): "neon_vbit", (1, 3): "neon_vbif",
    }
    if mid == 0x1 and b4 == 1 and (u, size) in bit_ops:
        return {**base, "op": bit_ops[(u, size)]}
    raise ValueError(f"unsupported NEON data-processing {hw1:#06x} {hw2:#06x} at {addr:#x}")


def _decode_neon_two_misc(hw1: int, hw2: int, addr: int) -> dict:
    """Decode two-register misc/permute/duplicate NEON forms (hw1=FF8x)."""
    D = (hw1 >> 6) & 1
    key = hw1 & 0x3F
    dlow = (hw2 >> 12) & 0xF
    mid = (hw2 >> 8) & 0xF
    bit7 = (hw2 >> 7) & 1
    q = (hw2 >> 6) & 1
    M = (hw2 >> 5) & 1
    b4 = (hw2 >> 4) & 1
    mlow = hw2 & 0xF
    vd = (D << 4) | dlow
    vm = (M << 4) | mlow
    if b4 != 0:
        raise ValueError(f"unsupported NEON two-reg misc {hw1:#06x} {hw2:#06x} at {addr:#x}")
    if key in (0x30, 0x34, 0x38) and mid == 7:
        if q and ((vd & 1) or (vm & 1)):
            raise ValueError(f"invalid NEON Q register at {addr:#x}")
        return {
            "op": "neon_vqneg_i" if bit7 else "neon_vqabs_i",
            "vd": vd, "vm": vm, "bits": 8 << ((key >> 2) & 3),
            "q": q, "addr": addr,
        }
    if key == 0x30 and mid == 5 and bit7 == 1:
        if q and ((vd & 1) or (vm & 1)):
            raise ValueError(f"invalid NEON Q register at {addr:#x}")
        return {"op": "neon_vmvn", "vd": vd, "vm": vm, "q": q, "addr": addr}
    if key == 0x3B and mid == 5:
        if q and ((vd & 1) or (vm & 1)):
            raise ValueError(f"invalid NEON Q register at {addr:#x}")
        return {
            "op": "neon_vrsqrte" if bit7 else "neon_vrecpe",
            "vd": vd, "vm": vm, "q": q, "addr": addr,
        }
    rev_map = {
        (0x30, 1, 0): (8, 16), (0x30, 0, 1): (8, 32), (0x30, 0, 0): (8, 64),
        (0x34, 0, 1): (16, 32), (0x34, 0, 0): (16, 64), (0x38, 0, 0): (32, 64),
    }
    if (key, mid, bit7) in rev_map:
        if q and ((vd & 1) or (vm & 1)):
            raise ValueError(f"invalid NEON Q register at {addr:#x}")
        elem, reverse = rev_map[(key, mid, bit7)]
        return {
            "op": "neon_vrev", "vd": vd, "vm": vm, "elem": elem,
            "reverse": reverse, "q": q, "addr": addr,
        }
    if key in (0x32, 0x36, 0x3A):
        if mid == 2:
            # Narrowing move (source Q register vm must be even).
            if vm & 1:
                raise ValueError(f"invalid NEON narrowing Q source at {addr:#x}")
            if bit7 == 0 and q == 0:
                op = "neon_vmovn"
            elif bit7 == 0 and q == 1:
                op = "neon_vqmovun"
            elif bit7 == 1 and q == 0:
                op = "neon_vqmovn"
            else:
                op = "neon_vqmovn_u"
            return {
                "op": op, "vd": vd, "vm": vm,
                "bits": {0x32: 16, 0x36: 32, 0x3A: 64}[key], "addr": addr,
            }
        if mid in (0, 1):
            perm = {(0, 1): "neon_vtrn", (1, 1): "neon_vzip", (1, 0): "neon_vuzp"}.get((mid, bit7))
            if perm is None:
                raise ValueError(f"unsupported NEON permute {hw1:#06x} {hw2:#06x} at {addr:#x}")
            if q and ((vd & 1) or (vm & 1)):
                raise ValueError(f"invalid NEON Q register at {addr:#x}")
            return {
                "op": perm, "vd": vd, "vm": vm,
                "bits": {0x32: 8, 0x36: 16, 0x3A: 32}[key], "q": q, "addr": addr,
            }
    if key in (0x31, 0x35, 0x39) and mid in (0, 1, 2):
        preds_i = {(0, 0): "gt", (0, 1): "ge", (1, 0): "eq", (1, 1): "le", (2, 0): "lt"}
        pred = preds_i.get((mid, bit7))
        if pred is None:
            raise ValueError(f"unsupported NEON integer compare-with-zero {hw1:#06x} {hw2:#06x} at {addr:#x}")
        if q and ((vd & 1) or (vm & 1)):
            raise ValueError(f"invalid NEON Q register at {addr:#x}")
        return {
            "op": "neon_vcmp0_i", "vd": vd, "vm": vm, "pred": pred,
            "bits": {0x31: 8, 0x35: 16, 0x39: 32}[key], "q": q, "addr": addr,
        }
    if key == 0x39 and mid in (4, 5, 6):
        preds = {(4, 0): "gt", (4, 1): "ge", (5, 0): "eq", (5, 1): "le", (6, 0): "lt"}
        pred = preds.get((mid, bit7))
        if pred is None:
            raise ValueError(f"unsupported NEON compare-with-zero {hw1:#06x} {hw2:#06x} at {addr:#x}")
        if q and ((vd & 1) or (vm & 1)):
            raise ValueError(f"invalid NEON Q register at {addr:#x}")
        return {
            "op": "neon_vcmp0", "vd": vd, "vm": vm, "pred": pred,
            "q": q, "addr": addr,
        }
    if (key & 0x30) == 0x30 and mid in (8, 9, 10, 11):
        length = mid - 7
        vn = (bit7 << 4) | (key & 0xF)
        if vn + length > 32:
            raise ValueError(f"invalid NEON VTBL/VTBX table list at {addr:#x}")
        op = "neon_vtbx" if ((hw2 >> 6) & 1) else "neon_vtbl"
        return {
            "op": op, "vd": vd, "vn": vn, "vm": vm,
            "length": length, "addr": addr,
        }
    if (key & 0x30) == 0x30 and mid == 0xC and bit7 == 0:
        nibble = key & 0xF
        if nibble == 0:
            raise ValueError(f"unsupported NEON two-reg misc {hw1:#06x} {hw2:#06x} at {addr:#x}")
        size_code = (nibble & -nibble).bit_length() - 1
        if size_code > 2:
            raise ValueError(f"invalid VDUP size at {addr:#x}")
        index = nibble >> (size_code + 1)
        if index >= (8 >> size_code):
            raise ValueError(f"invalid VDUP lane at {addr:#x}")
        if q and (vd & 1):
            raise ValueError(f"invalid NEON Q register at {addr:#x}")
        return {
            "op": "neon_vdup", "vd": vd, "vm": vm,
            "bits": 8 << size_code, "index": index, "q": q, "addr": addr,
        }
    raise ValueError(f"unsupported NEON two-reg misc {hw1:#06x} {hw2:#06x} at {addr:#x}")


def _decode_neon_vext(hw1: int, hw2: int, addr: int) -> dict:
    D = (hw1 >> 6) & 1
    nlow = hw1 & 0xF
    dlow = (hw2 >> 12) & 0xF
    byte_off = (hw2 >> 8) & 0xF
    N = (hw2 >> 7) & 1
    q = (hw2 >> 6) & 1
    M = (hw2 >> 5) & 1
    mlow = hw2 & 0xF
    vd = (D << 4) | dlow
    vn = (N << 4) | nlow
    vm = (M << 4) | mlow
    if q and ((vd & 1) or (vn & 1) or (vm & 1)):
        raise ValueError(f"invalid NEON Q register at {addr:#x}")
    limit = 16 if q else 8
    if byte_off >= limit:
        raise ValueError(f"invalid VEXT byte offset {byte_off} at {addr:#x}")
    return {
        "op": "neon_vext", "vd": vd, "vn": vn, "vm": vm,
        "byte_off": byte_off, "q": q, "addr": addr,
    }


def _decode_neon_scalar_mul(hw1: int, hw2: int, addr: int) -> dict:
    q = (hw1 >> 12) & 1
    D = (hw1 >> 6) & 1
    dlow = (hw2 >> 12) & 0xF
    mid = (hw2 >> 8) & 0xF
    N = (hw2 >> 7) & 1
    mlow = hw2 & 0xF
    size = (hw1 >> 4) & 3
    vd = (D << 4) | dlow
    vn = (N << 4) | (hw1 & 0xF)
    if (hw2 & 0x40) == 0 or (hw2 & 0x10) != 0:
        raise ValueError(f"invalid NEON scalar multiply encoding at {addr:#x}")
    if mid in (2, 6, 0xA):
        # Long scalar multiply: bit12 is U; destination is a Q register.
        if vd & 1:
            raise ValueError(f"invalid NEON Q register at {addr:#x}")
        if size == 1:
            bits = 16
            lane = (((hw2 >> 5) & 1) << 1) | ((hw2 >> 3) & 1)
            vm = mlow & 7
        elif size == 2:
            bits = 32
            lane = (hw2 >> 5) & 1
            vm = mlow
        else:
            raise ValueError(f"unsupported NEON long scalar multiply size at {addr:#x}")
        op = {2: "neon_vmlal_scalar", 6: "neon_vmlsl_scalar", 0xA: "neon_vmull_scalar"}[mid]
        return {
            "op": op, "vd": vd, "vn": vn, "vm": vm, "lane": lane,
            "bits": bits, "unsigned": bool(q), "addr": addr,
        }
    if q and ((vd & 1) or (vn & 1)):
        raise ValueError(f"invalid NEON Q register at {addr:#x}")
    if mid in (0, 4, 8, 0xC, 0xD):
        if size == 1:
            bits = 16
            lane = (((hw2 >> 5) & 1) << 1) | ((hw2 >> 3) & 1)
            vm = mlow & 7
        elif size == 2:
            bits = 32
            lane = (hw2 >> 5) & 1
            vm = mlow
        else:
            raise ValueError(f"unsupported NEON integer scalar multiply {hw1:#06x} {hw2:#06x} at {addr:#x}")
        op = {0: "neon_vmla_i_scalar", 4: "neon_vmls_i_scalar", 8: "neon_vmul_i_scalar",
              0xC: "neon_vqdmulh_scalar", 0xD: "neon_vqrdmulh_scalar"}[mid]
        return {
            "op": op, "vd": vd, "vn": vn, "vm": vm, "lane": lane,
            "bits": bits, "q": q, "addr": addr,
        }
    lane = (hw2 >> 5) & 1
    vm = mlow
    op = {1: "neon_vmla_f32_scalar", 5: "neon_vmls_f32_scalar", 9: "neon_vmul_f32_scalar"}.get(mid)
    if op is None:
        raise ValueError(f"unsupported NEON scalar multiply {hw1:#06x} {hw2:#06x} at {addr:#x}")
    return {
        "op": op, "vd": vd, "vn": vn, "vm": vm, "lane": lane,
        "q": q, "addr": addr,
    }


def _decode_neon_diff(hw1: int, hw2: int, addr: int) -> dict:
    unsigned = (hw1 >> 12) & 1
    D = (hw1 >> 6) & 1
    size = (hw1 >> 4) & 3
    nlow = hw1 & 0xF
    dlow = (hw2 >> 12) & 0xF
    opcode = (hw2 >> 8) & 0xF
    N = (hw2 >> 7) & 1
    M = (hw2 >> 5) & 1
    mlow = hw2 & 0xF
    vd = (D << 4) | dlow
    vn = (N << 4) | nlow
    vm = (M << 4) | mlow
    if opcode in (4, 6):
        if size > 2:
            raise ValueError(f"invalid NEON add-narrow width at {addr:#x}")
        if (vn & 1) or (vm & 1):
            raise ValueError(f"invalid NEON add-narrow Q source at {addr:#x}")
        rnd = bool(unsigned)
        op = ("neon_vraddhn" if rnd else "neon_vaddhn") if opcode == 4 else ("neon_vrsubhn" if rnd else "neon_vsubhn")
        return {
            "op": op, "vd": vd, "vn": vn, "vm": vm,
            "bits": 16 << size, "addr": addr,
        }
    if opcode in (9, 0xB, 0xD):
        if unsigned:
            raise ValueError(f"invalid NEON qdml unsigned form at {addr:#x}")
        if size not in (1, 2):
            raise ValueError(f"invalid NEON qdml width at {addr:#x}")
        if vd & 1:
            raise ValueError(f"invalid NEON Q destination at {addr:#x}")
        op = {9: "neon_vqdmlal", 0xB: "neon_vqdmlsl", 0xD: "neon_vqdmull"}[opcode]
        return {
            "op": op, "vd": vd, "vn": vn, "vm": vm,
            "bits": 8 << size, "addr": addr,
        }
    ops = {0: "neon_vaddl", 1: "neon_vaddw", 2: "neon_vsubl", 3: "neon_vsubw",
           8: "neon_vmlal", 0xA: "neon_vmlsl", 0xC: "neon_vmull"}
    if size > 2 or opcode not in ops:
        raise ValueError(f"invalid NEON diff-length encoding at {addr:#x}")
    if vd & 1:
        raise ValueError(f"invalid NEON Q destination at {addr:#x}")
    if opcode in (1, 3) and (vn & 1):
        raise ValueError(f"invalid NEON Q source at {addr:#x}")
    op = ops[opcode]
    return {
        "op": op, "vd": vd, "vn": vn, "vm": vm, "bits": 8 << size,
        "unsigned": bool(unsigned), "addr": addr,
    }


def _decode_neon_vshrn(hw1: int, hw2: int, addr: int) -> dict:
    D = (hw1 >> 6) & 1
    imm6 = hw1 & 0x3F
    u = (hw1 >> 12) & 1
    dlow = (hw2 >> 12) & 0xF
    opcode = (hw2 >> 8) & 0xF
    r = (hw2 >> 6) & 1
    M = (hw2 >> 5) & 1
    mlow = hw2 & 0xF
    vd = (D << 4) | dlow
    vm = (M << 4) | mlow
    if vm & 1:
        raise ValueError(f"invalid NEON VSHRN Q source at {addr:#x}")
    if imm6 >= 32:
        width, imm = 64, 64 - imm6
    elif imm6 >= 16:
        width, imm = 32, 32 - imm6
    elif imm6 >= 8:
        width, imm = 16, 16 - imm6
    else:
        raise ValueError(f"invalid NEON VSHRN shift at {addr:#x}")
    if not (1 <= imm <= width // 2):
        raise ValueError(f"invalid NEON VSHRN shift {imm} at {addr:#x}")
    op = {
        (8, 0, 0): "neon_vshrn", (8, 0, 1): "neon_vrshrn",
        (8, 1, 0): "neon_vqshrun", (8, 1, 1): "neon_vqrshrun",
        (9, 0, 0): "neon_vqshrn", (9, 0, 1): "neon_vqrshrn",
        (9, 1, 0): "neon_vqshrn_u", (9, 1, 1): "neon_vqrshrn_u",
    }.get((opcode, u, r))
    if op is None:
        raise ValueError(f"unsupported NEON shift-narrow encoding at {addr:#x}")
    return {
        "op": op, "vd": vd, "vm": vm,
        "width": width, "imm": imm, "addr": addr,
    }


def _decode_vfp_mov_rr(hw1: int, hw2: int, addr: int) -> dict:
    """Decode VMOV dN, Rt, Rt2 / VMOV Rt, Rt2, dN."""
    to_core = (hw1 >> 4) & 1
    rt2 = hw1 & 0xF
    rt = (hw2 >> 12) & 0xF
    vd = (((hw2 >> 5) & 1) << 4) | (hw2 & 0xF)
    return {"op": "vmov_rr_d" if to_core else "vmov_d_rr",
            "vd": vd, "rt": rt, "rt2": rt2, "addr": addr}


def _decode_vfp_misc(hw1: int, hw2: int, addr: int) -> dict:
    """Decode the VFP register/immediate/compare/conversion misc group."""
    D = (hw1 >> 6) & 1
    vd_s = (((hw2 >> 12) & 0xF) << 1) | D
    vd_d = ((hw2 >> 12) & 0xF) | (D << 4)
    vm_s = ((hw2 & 0xF) << 1) | ((hw2 >> 5) & 1)
    vm_d = (hw2 & 0xF) | (((hw2 >> 5) & 1) << 4)
    nib = hw1 & 0xF
    if (hw2 & 0xF0) == 0:
        imm8 = (nib << 4) | (hw2 & 0xF)
        double = bool((hw2 >> 8) & 1)
        sign = (imm8 >> 7) & 1
        exp6 = (imm8 >> 6) & 1
        if not double:
            exp = ((1 - exp6) << 7) | ((0x1F if exp6 else 0) << 2) | ((imm8 >> 4) & 3)
            bits = (sign << 31) | (exp << 23) | ((imm8 & 0xF) << 19)
            return {"op": "vmov_f32_imm", "vd": vd_s, "imm8": imm8,
                    "bits": bits & 0xFFFFFFFF, "addr": addr}
        exp = ((1 - exp6) << 10) | ((0xFF if exp6 else 0) << 2) | ((imm8 >> 4) & 3)
        bits = (sign << 63) | (exp << 52) | ((imm8 & 0xF) << 48)
        return {"op": "vmov_f64_imm", "vd": vd_d, "imm8": imm8,
                "bits": bits & 0xFFFFFFFFFFFFFFFF, "addr": addr}
    if ((hw2 >> 6) & 1) == 0:
        raise ValueError(f"unsupported VFP misc encoding {hw1:#06x} {hw2:#06x} at {addr:#x}")
    sz = (hw2 >> 8) & 1
    b7 = (hw2 >> 7) & 1
    if nib == 0:
        if b7 == 0:
            if sz:
                return {"op": "vmov_f64", "vd": vd_d, "vm": vm_d, "addr": addr}
            return {"op": "vmov_f32", "vd": vd_s, "vm": vm_s, "addr": addr}
        if sz:
            return {"op": "vabs_f64", "vd": vd_d, "vm": vm_d, "addr": addr}
        return {"op": "vabs_f32", "vd": vd_s, "vm": vm_s, "addr": addr}
    if nib == 1:
        if b7 == 0:
            if sz:
                return {"op": "vneg_f64", "vd": vd_d, "vm": vm_d, "addr": addr}
            return {"op": "vneg_f32", "vd": vd_s, "vm": vm_s, "addr": addr}
        if sz:
            return {"op": "vsqrt_f64", "vd": vd_d, "vm": vm_d, "addr": addr}
        return {"op": "vsqrt_f32", "vd": vd_s, "vm": vm_s, "addr": addr}
    if nib == 4:
        if sz:
            return {"op": "vcmp_f64", "vd": vd_d, "vm": vm_d, "addr": addr}
        return {"op": "vcmp_f32", "vd": vd_s, "vm": vm_s, "addr": addr}
    if nib == 5:
        if sz:
            return {"op": "vcmpz_f64", "vd": vd_d, "addr": addr}
        return {"op": "vcmpz_f32", "vd": vd_s, "addr": addr}
    if nib == 7:
        if sz == 0:
            return {"op": "vcvt_f64_f32", "vd": vd_d, "vm": vm_s, "addr": addr}
        return {"op": "vcvt_f32_f64", "vd": vd_s, "vm": vm_d, "addr": addr}
    if nib == 8:
        if sz:
            op = "vcvt_f64_s32" if b7 else "vcvt_f64_u32"
            return {"op": op, "vd": vd_d, "vm": vm_s, "addr": addr}
        op = "vcvt_f32_s32" if b7 else "vcvt_f32_u32"
        return {"op": op, "vd": vd_s, "vm": vm_s, "addr": addr}
    if nib in (0xC, 0xD):
        signed = nib == 0xD
        if sz:
            op = "vcvt_s32_f64" if signed else "vcvt_u32_f64"
            return {"op": op, "vd": vd_s, "vm": vm_d, "addr": addr}
        op = "vcvt_s32_f32" if signed else "vcvt_u32_f32"
        return {"op": op, "vd": vd_s, "vm": vm_s, "addr": addr}
    raise ValueError(f"unsupported VFP misc encoding {hw1:#06x} {hw2:#06x} at {addr:#x}")


def _decode_vfp(hw1: int, hw2: int, addr: int) -> dict:
    """Decode a 32-bit VFP scalar/transfer instruction."""
    if (hw1 & 0xFFE0) == 0xEEE0 and (hw2 & 0x0FFF) == 0x0A10:
        return {
            "op": "vmrs" if (hw1 >> 4) & 1 else "vmsr",
            "rt": (hw2 >> 12) & 0xF,
            "addr": addr,
        }
    if (hw2 & 0x10) and (hw2 & 0x0F) == 0 and (hw2 & 0x0E00) == 0x0A00:
        rt = (hw2 >> 12) & 0xF
        if (hw2 & 0x100) == 0:
            # VMOV between core register and single-precision register.
            if hw1 & 0x60:
                raise ValueError(f"invalid VMOV single encoding at {addr:#x}")
            sn = ((hw1 & 0xF) << 1) | ((hw2 >> 7) & 1)
            op = "vmov_r_s" if (hw1 >> 4) & 1 else "vmov_s_r"
            return {"op": op, "sn": sn, "rt": rt, "addr": addr}
        to_core = (hw1 >> 4) & 1
        vd = (((hw2 >> 7) & 1) << 4) | (hw1 & 0xF)
        if to_core == 0 and (hw1 & 0x80):
            # VDUP (core register to D/Q vector).
            if hw1 & 0x40:
                bits = 8
            elif hw2 & 0x20:
                bits = 16
            else:
                bits = 32
            q = (hw1 >> 5) & 1
            if q and (vd & 1 or vd == 31):
                raise ValueError(f"invalid VDUP Q destination at {addr:#x}")
            return {"op": "vdup_core", "vd": vd, "rt": rt,
                    "bits": bits, "q": q, "addr": addr}
        # VMOV between core register and a lane of a D register (8/16/32-bit).
        if hw1 & 0x40:
            width = 8
        elif hw2 & 0x20:
            width = 16
        else:
            width = 32
        if width == 32:
            idx = (hw1 >> 5) & 1
        elif width == 16:
            idx = (((hw1 >> 5) & 1) << 1) | ((hw2 >> 6) & 1)
        else:
            idx = (((hw1 >> 5) & 1) << 2) | (((hw2 >> 5) & 1) << 1) | ((hw2 >> 6) & 1)
        if to_core:
            op = {32: "vmov_r_d_lane", 16: "vmov_r_d16_lane",
                  8: "vmov_r_d8_lane"}[width]
        else:
            op = {32: "vmov_d_lane_r", 16: "vmov_d16_lane_r",
                  8: "vmov_d8_lane_r"}[width]
        return {"op": op, "vd": vd, "index": idx, "rt": rt, "addr": addr}

    lo = hw1 & 0xFF
    grp = (((lo >> 7) & 1) << 2) | (((lo >> 5) & 1) << 1) | ((lo >> 4) & 1)
    if grp == 7:
        return _decode_vfp_misc(hw1, hw2, addr)
    if grp not in (2, 3, 4):
        raise ValueError(f"unsupported VFP op encoding {hw1:#06x} {hw2:#06x} at {addr:#x}")
    sz = (hw2 >> 8) & 1  # 0 = single, 1 = double
    D = (hw1 >> 6) & 1
    if sz == 0:
        vd = (((hw2 >> 12) & 0xF) << 1) | D
        vn = ((hw1 & 0xF) << 1) | ((hw2 >> 7) & 1)
        vm = ((hw2 & 0xF) << 1) | ((hw2 >> 5) & 1)
    else:
        vd = ((hw2 >> 12) & 0xF) | (D << 4)
        vn = (hw1 & 0xF) | (((hw2 >> 7) & 1) << 4)
        vm = (hw2 & 0xF) | (((hw2 >> 5) & 1) << 4)
    if grp == 2:
        op = "vnmul" if (hw2 >> 6) & 1 else "vmul"
    elif grp == 3:
        op = "vsub" if (hw2 >> 6) & 1 else "vadd"
    else:
        if (hw2 >> 6) & 1:
            raise ValueError(f"unsupported VFP div encoding {hw1:#06x} {hw2:#06x} at {addr:#x}")
        op = "vdiv"
    name = f"{op}_{'f64' if sz else 'f32'}"
    return {"op": name, "vd": vd, "vn": vn, "vm": vm, "addr": addr}


ALU_DECODE = {bits: name for name, bits in ALU_OPS.items() if name != "cmp_reg"}


def _decode_halfword(hw: int, addr: int) -> dict:
    rd_low = hw & 0x7              # bits [2:0]
    rn_low = (hw >> 3) & 0x7       # bits [5:3]
    rm_high = (hw >> 6) & 0x7      # bits [8:6]
    imm3 = (hw >> 6) & 0x7
    imm5 = (hw >> 6) & 0x1F
    imm7 = hw & 0x7F
    imm8 = hw & 0xFF
    reg_high = (hw >> 8) & 0x7     # bits [10:8]

    if (hw >> 11) == 0b00100:
        return {"op": "movs", "rd": reg_high, "imm8": imm8, "addr": addr}
    if (hw >> 11) == 0b00101:
        return {"op": "cmp_imm", "rn": reg_high, "imm8": imm8, "addr": addr}
    if (hw >> 11) == 0b00110:
        return {"op": "adds_imm8", "rd": reg_high, "imm8": imm8, "addr": addr}
    if (hw >> 11) == 0b00111:
        return {"op": "subs_imm8", "rd": reg_high, "imm8": imm8, "addr": addr}
    if (hw >> 9) == 0b0001110:
        return {"op": "adds_imm", "rd": rd_low, "rn": rn_low, "imm3": imm3, "addr": addr}
    if (hw >> 9) == 0b0001111:
        return {"op": "subs_imm", "rd": rd_low, "rn": rn_low, "imm3": imm3, "addr": addr}
    if (hw >> 9) == 0b0001100:
        return {"op": "adds_reg", "rd": rd_low, "rn": rn_low, "rm": rm_high, "addr": addr}
    if (hw >> 9) == 0b0001101:
        return {"op": "subs_reg", "rd": rd_low, "rn": rn_low, "rm": rm_high, "addr": addr}
    if (hw >> 10) == 0b010000:
        sub = (hw >> 6) & 0xF
        if sub == 0b1010:
            return {"op": "cmp_reg", "rn": rd_low, "rm": rn_low, "addr": addr}
        if sub in ALU_DECODE:
            return {
                "op": ALU_DECODE[sub],
                "rd": rd_low,
                "rm": rn_low,
                "addr": addr,
            }
        raise ValueError(f"unsupported 010000 sub-op {sub:#x} at {addr:#x}")
    if (hw >> 11) == 0b00000:
        return {"op": "lsls", "rd": rd_low, "rm": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 11) == 0b00001:
        return {"op": "lsrs", "rd": rd_low, "rm": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 11) == 0b00010:
        return {"op": "asrs", "rd": rd_low, "rm": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 11) == 0b01101:
        return {"op": "ldr", "rd": rd_low, "rn": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 11) == 0b01100:
        return {"op": "str", "rd": rd_low, "rn": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 10) == 0b010001:
        op = (hw >> 8) & 0x3
        h1 = (hw >> 7) & 1
        h2 = (hw >> 6) & 1
        rm = (h2 << 3) | ((hw >> 3) & 0x7)
        rd = (h1 << 3) | (hw & 0x7)
        if op == 0:
            return {"op": "add_hi", "rd": rd, "rm": rm, "addr": addr}
        if op == 1:
            return {"op": "cmp_hi", "rd": rd, "rm": rm, "addr": addr}
        if op == 2:
            return {"op": "mov_hi", "rd": rd, "rm": rm, "addr": addr}
        if op == 3 and h1 == 0 and (hw & 0x7) == 0:
            return {"op": "bx", "rm": rm, "addr": addr}
        if op == 3 and h1 == 1 and (hw & 0x7) == 0:
            return {"op": "blx_reg", "rm": rm, "addr": addr}
        raise ValueError(f"unsupported format-5 halfword {hw:#06x} at {addr:#x}")
    if (hw >> 11) == 0b01001:
        return {"op": "ldr_literal", "rd": reg_high, "imm8": imm8, "addr": addr}
    if (hw >> 12) == 0b0101:
        if (hw >> 9) & 1:
            top9 = hw >> 9
            if top9 == 0b0101011:
                return {"op": "ldrsb_reg", "rd": rd_low, "rb": rn_low, "ro": rm_high, "addr": addr}
            if top9 == 0b0101111:
                return {"op": "ldrsh_reg", "rd": rd_low, "rb": rn_low, "ro": rm_high, "addr": addr}
            if top9 == 0b0101001:
                return {"op": "strh_reg", "rd": rd_low, "rb": rn_low, "ro": rm_high, "addr": addr}
            if top9 == 0b0101101:
                return {"op": "ldrh_reg", "rd": rd_low, "rb": rn_low, "ro": rm_high, "addr": addr}
            raise ValueError(f"unsupported format-8 halfword {hw:#06x} at {addr:#x}")
        load = (hw >> 11) & 1
        byte = (hw >> 10) & 1
        ro = (hw >> 6) & 0x7
        rb = (hw >> 3) & 0x7
        name = {0: "str_reg", 1: "strb_reg", 2: "ldr_reg", 3: "ldrb_reg"}[
            (load << 1) | byte
        ]
        return {"op": name, "rd": rd_low, "rb": rb, "ro": ro, "addr": addr}
    if (hw >> 11) == 0b01110:
        return {"op": "strb_imm", "rd": rd_low, "rb": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 11) == 0b01111:
        return {"op": "ldrb_imm", "rd": rd_low, "rb": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 11) == 0b10000:
        return {"op": "strh_imm", "rd": rd_low, "rb": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 11) == 0b10001:
        return {"op": "ldrh_imm", "rd": rd_low, "rb": rn_low, "imm5": imm5, "addr": addr}
    if (hw >> 12) == 0b1001:
        load = (hw >> 11) & 1
        return {
            "op": "ldr_sp" if load else "str_sp",
            "rd": reg_high,
            "imm8": imm8,
            "addr": addr,
        }
    if (hw >> 12) == 0b1010:
        if (hw >> 11) & 1:
            return {"op": "add_rd_sp", "rd": reg_high, "imm8": imm8, "addr": addr}
        return {"op": "adr", "rd": reg_high, "imm8": imm8, "addr": addr}
    if (hw >> 12) == 0b1011:
        if (hw & 0xFF00) == 0xB200:
            return {
                "op": "ext",
                "kind": ("sxth", "sxtb", "uxth", "uxtb")[(hw >> 6) & 3],
                "rd": hw & 7,
                "rn": 15,
                "rm": (hw >> 3) & 7,
                "addr": addr,
            }
        if (hw & 0xFF00) == 0xBE00:
            return {"op": "bkpt", "imm8": hw & 0xFF, "addr": addr}
        if (hw & 0xFF00) == 0xBA00:
            code = (hw >> 6) & 3
            if code == 2:
                raise ValueError(f"unsupported format-12 halfword {hw:#06x} at {addr:#x}")
            return {
                "op": "rev",
                "kind": ("rev", "rev16", "rbit", "revsh")[code] if code < 2 else "revsh",
                "rd": hw & 7,
                "rm": (hw >> 3) & 7,
                "addr": addr,
            }
        if (hw >> 8) == 0xBF:
            if (hw & 0xF) == 0:
                return {"op": "nop", "addr": addr}
            return {
                "op": "it",
                "firstcond": (hw >> 4) & 0xF,
                "mask": hw & 0xF,
                "addr": addr,
            }
        if (hw >> 8) == 0b10110000:
            return {"op": "add_sp" if (hw >> 7) & 1 == 0 else "sub_sp", "imm7": imm7, "addr": addr}
        if (hw >> 9) == 0b1011010 or (hw >> 9) == 0b1011110:
            push = (hw >> 9) == 0b1011010
            mask = hw & 0xFF
            regs = [r for r in range(8) if (mask >> r) & 1]
            if (hw >> 8) & 1:
                regs.append(14 if push else 15)
            return {"op": "push" if push else "pop", "regs": regs, "addr": addr}
        if (hw & 0xF500) == 0xB100:
            op = "cbnz" if (hw >> 11) & 1 else "cbz"
            imm = (((hw >> 9) & 1) << 5) | ((hw >> 3) & 0x1F)
            return {
                "op": op,
                "rn": hw & 7,
                "target": addr + 4 + (imm << 1),
                "addr": addr,
            }
        raise ValueError(f"unsupported format-12 halfword {hw:#06x} at {addr:#x}")
    if (hw >> 12) == 0b1100:
        load = (hw >> 11) & 1
        rb = (hw >> 8) & 0x7
        mask = hw & 0xFF
        regs = [r for r in range(8) if (mask >> r) & 1]
        return {
            "op": "ldmia" if load else "stmia",
            "rb": rb,
            "regs": regs,
            "addr": addr,
        }
    if (hw >> 12) == 0b1101:
        cond = (hw >> 8) & 0xF
        off = hw & 0xFF
        if off & 0x80:
            off -= 0x100
        target = addr + 4 + (off << 1)
        return {"op": "b", "cond": cond, "target": target, "addr": addr}
    if (hw >> 11) == 0b11100:
        off = hw & 0x7FF
        if off & 0x400:
            off -= 0x800
        target = addr + 4 + (off << 1)
        return {"op": "b_uncond", "target": target, "addr": addr}
    raise ValueError(f"unsupported halfword {hw:#06x} at {addr:#x}")
