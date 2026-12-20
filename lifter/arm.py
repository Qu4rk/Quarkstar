"""ARM-mode (A32) core integer, VFP and NEON assembler and decoder.

This slice covers the scalar ARM instructions observed in the two Phase 1
ARM clusters (plus the standard condition field on every instruction), the
VFP load/store-multiple family (``vpush``/``vpop``/``vldmia``/``vstmdb``, used at
the start of both ARM clusters), A32 parallel add/subtract and SEL, and A32
VFP data-processing / NEON load-store / NEON data-processing encodings
observed in the clusters. For the
latter, the lower 24 bits of the A32 encoding match the Thumb-2 encoding
(clang-verified), so the decoder maps the top byte and reuses
``thumb.decode32_word`` (A32 ``F2/F3/F4`` map to Thumb ``EF/FF/F9``; A32 VFP
data-processing keeps the condition in bits 31:28 and maps bits 27:24 = E to
Thumb ``EE``). Other VFP/NEON forms (single-register VFP loads/stores, ARM
media/DSP instructions) remain unsupported here and raise ValueError with the
encoding address.

A program is a list of items: an instruction is a tuple ``(name, ...)`` and a
label is ``("label", name)``. Branch targets are symbolic labels, resolved by
the two-pass assembler. Every ARM instruction is 4 bytes and the ARM PC value
seen by an instruction is ``addr + 8``.
"""

from __future__ import annotations

import struct

from . import thumb as _thumb

COND = {
    "eq": 0, "ne": 1, "cs": 2, "hs": 2, "cc": 3, "lo": 3,
    "mi": 4, "pl": 5, "vs": 6, "vc": 7, "hi": 8, "ls": 9,
    "ge": 10, "lt": 11, "gt": 12, "le": 13, "al": 14,
}

# ARM A32 data-processing opcode (bits 24:21) -> (interpreter mdop, S forced)
# where mdop is the shared data-processing operation used by interpret/emit_c:
# 0 AND, 1 BIC, 2 ORR (MOV alias), 3 ORN (MVN alias), 4 EOR,
# 8 ADD, 10 ADC, 11 SBC, 13 SUB, 14 RSB.
_ARM_DP_OPCODE = {
    0: 0,   # AND
    1: 4,   # EOR
    2: 13,  # SUB
    3: 14,  # RSB
    4: 8,   # ADD
    5: 10,  # ADC
    6: 11,  # SBC
    12: 2,  # ORR
    13: 2,  # MOV (Rn field ignored; alias sets rn=15)
    14: 1,  # BIC
    15: 3,  # MVN (alias sets rn=15)
}

_COND_REV = {
    0: "eq", 1: "ne", 2: "hs", 3: "lo", 4: "mi", 5: "pl",
    6: "vs", 7: "vc", 8: "hi", 9: "ls", 10: "ge", 11: "lt",
    12: "gt", 13: "le", 14: "al",
}

_SHIFT = {"lsl": 0, "lsr": 1, "asr": 2, "ror": 3}


def _reg(v: int, hi: int = 15) -> int:
    assert 0 <= v <= hi, f"register {v} out of range 0..{hi}"
    return v


def _ror32(v: int, r: int) -> int:
    v &= 0xFFFFFFFF
    r &= 31
    if r == 0:
        return v
    return ((v >> r) | (v << (32 - r))) & 0xFFFFFFFF


def _rol32(v: int, r: int) -> int:
    v &= 0xFFFFFFFF
    r &= 31
    if r == 0:
        return v
    return ((v << r) | (v >> (32 - r))) & 0xFFFFFFFF


def _sx(v: int, bits: int) -> int:
    sign = 1 << (bits - 1)
    v &= (1 << bits) - 1
    return (v ^ sign) - sign


def arm_expand_imm(imm12: int) -> tuple[int, int | None]:
    """Expand ARM 12-bit modified immediate; return (imm32, carry_out)."""
    rot = (imm12 >> 8) & 0xF
    imm8 = imm12 & 0xFF
    imm32 = _ror32(imm8, rot * 2)
    carry = None if rot == 0 else ((imm32 >> 31) & 1)
    return imm32, carry


def encode_arm_imm(imm32: int) -> int:
    """Encode a 32-bit value as an ARM rotated 8-bit immediate (imm12)."""
    imm32 &= 0xFFFFFFFF
    for rot in range(16):
        v = _rol32(imm32, rot * 2) if rot else imm32
        if v <= 0xFF:
            return (rot << 8) | v
    raise ValueError(f"immediate {imm32:#x} is not encodable as an ARM immediate")


def _dp_fields(mnemonic: str) -> tuple[int, bool, bool] | None:
    # mnemonic -> (ARM opcode, S, uses_rn) ; special aliases handled by caller
    table = {
        "and_imm": (0, False), "ands_imm": (0, True),
        "eor_imm": (1, False), "eors_imm": (1, True),
        "sub_imm": (2, False), "subs_imm": (2, True),
        "rsb_imm": (3, False), "rsbs_imm": (3, True),
        "add_imm": (4, False), "adds_imm": (4, True),
        "adc_imm": (5, False), "adcs_imm": (5, True),
        "sbc_imm": (6, False), "sbcs_imm": (6, True),
        "orr_imm": (12, False), "orrs_imm": (12, True),
        "bic_imm": (14, False), "bics_imm": (14, True),
    }
    if mnemonic in table:
        op, s = table[mnemonic]
        return op, s, True
    return None


def _encode_dp_imm(mnemonic: str, rd: int, rn: int, imm: int) -> int:
    if mnemonic in ("mov_imm", "movs_imm", "mvn_imm", "mvns_imm"):
        op = 13 if mnemonic.startswith("mov") else 15
        s = mnemonic.endswith("s")
        imm12 = encode_arm_imm(imm)
        return (1 << 25) | (op << 21) | (int(s) << 20) | (rd << 12) | imm12
    if mnemonic in ("cmp_imm", "cmn_imm", "tst_imm", "teq_imm"):
        op = {"cmp_imm": 10, "cmn_imm": 11, "tst_imm": 8, "teq_imm": 9}[mnemonic]
        imm12 = encode_arm_imm(imm)
        return (1 << 25) | (op << 21) | (1 << 20) | (rn << 16) | imm12
    spec = _dp_fields(mnemonic)
    if spec is None:
        raise ValueError(f"unknown ARM immediate mnemonic {mnemonic!r}")
    op, s, _ = spec
    imm12 = encode_arm_imm(imm)
    return (1 << 25) | (op << 21) | (int(s) << 20) | (rn << 16) | (rd << 12) | imm12


def _encode_dp_reg(
    mnemonic: str,
    rd: int,
    rn: int,
    rm: int,
    shift_type: int = 0,
    shift_imm: int = 0,
) -> int:
    if mnemonic in ("mov_reg", "movs_reg", "mvn_reg", "mvns_reg"):
        op = 13 if mnemonic.startswith("mov") else 15
        s = mnemonic.endswith("s")
        rn_enc, rd_enc = 0, rd
    elif mnemonic in ("cmp_reg", "cmn_reg", "tst_reg", "teq_reg"):
        op = {"cmp_reg": 10, "cmn_reg": 11, "tst_reg": 8, "teq_reg": 9}[mnemonic]
        s = True
        rn_enc, rd_enc = rn, 0
    else:
        spec = _dp_fields(mnemonic.replace("_reg", "_imm"))
        if spec is None:
            raise ValueError(f"unknown ARM register mnemonic {mnemonic!r}")
        op, s, _ = spec
        rn_enc, rd_enc = rn, rd
    assert 0 <= shift_imm <= 31
    return (
        (op << 21)
        | (int(s) << 20)
        | (rn_enc << 16)
        | (rd_enc << 12)
        | (shift_imm << 7)
        | (shift_type << 5)
        | rm
    )


def _encode_mem(
    load: bool,
    rd: int,
    rn: int,
    imm: int = 0,
    rm: int | None = None,
    shift_type: int = 0,
    shift_imm: int = 0,
    pre: bool = True,
    wb: bool = False,
) -> int:
    assert 0 <= shift_imm <= 31
    p = 1 if pre else 0
    w = 1 if (pre and wb) else 0
    if rm is not None:
        i = 1
        u = 1
        offset12 = (shift_imm << 7) | (shift_type << 5) | rm
    else:
        i = 0
        u = 1 if imm >= 0 else 0
        offset12 = abs(imm)
        assert offset12 <= 0xFFF, f"ARM offset {imm} out of range"
    return (
        (1 << 26)
        | (i << 25)
        | (p << 24)
        | (u << 23)
        | (w << 21)
        | (int(load) << 20)
        | (rn << 16)
        | (rd << 12)
        | offset12
    )


def _encode_block(load: bool, rn: int, regs: list[int], push: bool) -> int:
    mask = 0
    for reg in regs:
        _reg(reg)
        mask |= 1 << reg
    if not mask:
        raise ValueError("empty ARM register list")
    if push:
        # STMDB sp!, {regs}
        assert rn == 13
        return (1 << 27) | (1 << 24) | (0 << 23) | (0 << 22) | (1 << 21) | (0 << 20) | (rn << 16) | mask
    # LDMIA sp!, {regs}
    assert load and rn == 13
    return (1 << 27) | (0 << 24) | (1 << 23) | (0 << 22) | (1 << 21) | (1 << 20) | (rn << 16) | mask


def _encode_vfp_multiple(
    load: bool,
    rn: int,
    vd: int,
    size: int,
    count: int,
    wback: bool = True,
    db: bool = False,
) -> int:
    """Encode an A32 VFP VLDM/VSTM (VPUSH = VSTMDB sp!, VPOP = VLDMIA sp!)."""
    _reg(rn)
    if size not in (32, 64) or count < 1:
        raise ValueError(f"bad VFP multiple size/count: {size}/{count}")
    if size == 32:
        if not (0 <= vd <= 31 and vd + count <= 32):
            raise ValueError(f"bad VFP single register list s{vd}..x{count}")
        d_bit, vd4, imm8 = vd & 1, (vd >> 1) & 0xF, count
    else:
        if not (0 <= vd <= 31 and vd + count <= 32):
            raise ValueError(f"bad VFP double register list d{vd}..x{count}")
        d_bit, vd4, imm8 = (vd >> 4) & 1, vd & 0xF, count * 2
    if imm8 > 0xFF:
        raise ValueError("VFP register list too long")
    p_bit, u_bit = (1, 0) if db else (0, 1)
    return (
        0x0C000000
        | (p_bit << 24)
        | (u_bit << 23)
        | (d_bit << 22)
        | ((1 if wback else 0) << 21)
        | ((1 if load else 0) << 20)
        | (rn << 16)
        | (vd4 << 12)
        | 0x0A00
        | ((1 if size == 64 else 0) << 8)
        | imm8
    )


def _needs_4_len(item: tuple, n: int, name: str) -> None:
    if len(item) != n:
        raise ValueError(f"{name} expects {n - 1} argument(s): {item!r}")


def _encode_one(item: tuple, addr: int, labels: dict[str, int]) -> int:
    name = item[0]
    if name == "push":
        _needs_4_len(item, 2, name)
        return _encode_block(False, 13, list(item[1]), push=True)
    if name == "pop":
        _needs_4_len(item, 2, name)
        return _encode_block(True, 13, list(item[1]), push=False)
    if name in ("vpush", "vpop"):
        if len(item) != 4:
            raise ValueError(f"{name} expects (first, size, count): {item!r}")
        _, vd, size, count = item
        return _encode_vfp_multiple(
            name == "vpop", 13, int(vd), int(size), int(count), wback=True,
            db=(name == "vpush"),
        )
    if name in ("vldmia", "vldmdb", "vstmia", "vstmdb"):
        if len(item) not in (5, 6):
            raise ValueError(f"{name} expects (rn, first, size, count[, wb]): {item!r}")
        _, rn, vd, size, count = item[:5]
        wback = bool(item[5]) if len(item) == 6 else True
        return _encode_vfp_multiple(
            name.startswith("vldm"), int(rn), int(vd), int(size), int(count),
            wback=wback, db=name.endswith("db"),
        )
    if name == "bx":
        _needs_4_len(item, 2, name)
        return 0x012FFF10 | _reg(item[1])
    if name == "b":
        _needs_4_len(item, 3, name)
        cond_name, label = item[1], item[2]
        if cond_name not in COND:
            raise ValueError(f"unknown condition {cond_name!r}")
        off = labels[label] - (addr + 8)
        if off % 4:
            raise ValueError("ARM branch target must be word-aligned")
        imm24 = (off >> 2) & 0xFFFFFF
        return (COND[cond_name] << 28) | 0x0A000000 | imm24
    if name == "b_uncond":
        _needs_4_len(item, 2, name)
        label = item[1]
        off = labels[label] - (addr + 8)
        if off % 4:
            raise ValueError("ARM branch target must be word-aligned")
        return (14 << 28) | 0x0A000000 | ((off >> 2) & 0xFFFFFF)

    # Data-processing immediate.
    if name in (
        "mov_imm", "movs_imm", "mvn_imm", "mvns_imm",
        "cmp_imm", "cmn_imm", "tst_imm", "teq_imm",
    ):
        if name in ("mov_imm", "movs_imm", "mvn_imm", "mvns_imm"):
            _needs_4_len(item, 3, name)
            rd, imm = _reg(item[1]), int(item[2])
            return _encode_dp_imm(name, rd, 0, imm)
        _needs_4_len(item, 3, name)
        rn, imm = _reg(item[1]), int(item[2])
        return _encode_dp_imm(name, 0, rn, imm)
    if _dp_fields(name) is not None and name.endswith("_imm"):
        _needs_4_len(item, 4, name)
        rd, rn, imm = _reg(item[1]), _reg(item[2]), int(item[3])
        return _encode_dp_imm(name, rd, rn, imm)

    # Data-processing register / shifted register.
    if name in ("mov_reg", "movs_reg", "mvn_reg", "mvns_reg"):
        if len(item) == 3:
            rd, rm = _reg(item[1]), _reg(item[2])
            return _encode_dp_reg(name, rd, 0, rm)
        if len(item) == 5:
            rd, rm, st, amt = _reg(item[1]), _reg(item[2]), item[3], int(item[4])
            if st not in _SHIFT:
                raise ValueError(f"unknown shift type {st!r}")
            return _encode_dp_reg(name, rd, 0, rm, _SHIFT[st], amt)
        raise ValueError(f"{name} expects 2 or 4 arguments: {item!r}")
    if name in ("cmp_reg", "cmn_reg", "tst_reg", "teq_reg"):
        if len(item) == 3:
            rn, rm = _reg(item[1]), _reg(item[2])
            return _encode_dp_reg(name, 0, rn, rm)
        if len(item) == 5:
            rn, rm, st, amt = _reg(item[1]), _reg(item[2]), item[3], int(item[4])
            if st not in _SHIFT:
                raise ValueError(f"unknown shift type {st!r}")
            return _encode_dp_reg(name, 0, rn, rm, _SHIFT[st], amt)
        raise ValueError(f"{name} expects 2 or 4 arguments: {item!r}")
    if name.endswith("_reg") and _dp_fields(name.replace("_reg", "_imm")) is not None:
        if len(item) == 4:
            rd, rn, rm = _reg(item[1]), _reg(item[2]), _reg(item[3])
            return _encode_dp_reg(name, rd, rn, rm)
        if len(item) == 6:
            rd, rn = _reg(item[1]), _reg(item[2])
            rm, st, amt = _reg(item[3]), item[4], int(item[5])
            if st not in _SHIFT:
                raise ValueError(f"unknown shift type {st!r}")
            return _encode_dp_reg(name, rd, rn, rm, _SHIFT[st], amt)
        raise ValueError(f"{name} expects 3 or 5 arguments: {item!r}")
    if name in ("lsl_imm", "lsr_imm", "asr_imm", "ror_imm"):
        _needs_4_len(item, 4, name)
        rd, rm, amt = _reg(item[1]), _reg(item[2]), int(item[3])
        return _encode_dp_reg("mov_reg", rd, 0, rm, _SHIFT[name[:3]], amt)

    # Single data transfer (LDR/STR word).
    if name in ("ldr_imm", "ldr_pre", "ldr_post", "str_imm", "str_pre", "str_post"):
        _needs_4_len(item, 4, name)
        load = name.startswith("ldr")
        rd, rn, imm = _reg(item[1]), _reg(item[2]), int(item[3])
        if name.endswith("_post"):
            return _encode_mem(load, rd, rn, imm=imm, pre=False, wb=True)
        if name.endswith("_pre"):
            return _encode_mem(load, rd, rn, imm=imm, pre=True, wb=True)
        return _encode_mem(load, rd, rn, imm=imm, pre=True, wb=False)
    if name in ("ldr_reg", "str_reg"):
        if len(item) not in (4, 6):
            raise ValueError(f"{name} expects 3 or 5 arguments: {item!r}")
        load = name.startswith("ldr")
        rd, rn = _reg(item[1]), _reg(item[2])
        if len(item) == 4:
            rm, st, amt = _reg(item[3]), "lsl", 0
        else:
            rm, st, amt = _reg(item[3]), item[4], int(item[5])
        if st not in _SHIFT:
            raise ValueError(f"unknown shift type {st!r}")
        return _encode_mem(load, rd, rn, rm=rm, shift_type=_SHIFT[st], shift_imm=amt)

    # UBFX.
    if name == "ubfx":
        _needs_4_len(item, 5, name)
        rd, rn, lsb, width = _reg(item[1]), _reg(item[2]), int(item[3]), int(item[4])
        assert 0 <= lsb <= 31 and 1 <= width <= 32 and lsb + width <= 32
        return 0x07E00050 | ((width - 1) << 16) | (rd << 12) | (lsb << 7) | rn

    # Parallel add/subtract (signed/unsigned plain/saturating/halving) and SEL.
    if name == "arm_parallel":
        if len(item) != 6:
            raise ValueError(f"{name} expects (rd, rn, rm, kind, shape): {item!r}")
        _, rd, rn, rm, kind, shape = item
        op1_map = {"s": 1, "q": 2, "sh": 3, "u": 5, "uq": 6, "uh": 7}
        op2_map = {"add16": 0, "asx": 1, "sax": 2, "sub16": 3, "add8": 4, "sub8": 7}
        if kind not in op1_map or shape not in op2_map:
            raise ValueError(f"unknown ARM parallel kind/shape {kind!r}/{shape!r}")
        op1, op2 = op1_map[kind], op2_map[shape]
        return (
            0x06000000
            | (op1 << 20)
            | (_reg(rn) << 16)
            | (_reg(rd) << 12)
            | 0x0F00
            | (op2 << 5)
            | 0x10
            | _reg(rm)
        )
    if name == "arm_sel":
        _needs_4_len(item, 4, name)
        rd, rn, rm = _reg(item[1]), _reg(item[2]), _reg(item[3])
        return 0x06000000 | (8 << 20) | (rn << 16) | (rd << 12) | 0x0FB0 | rm

    raise ValueError(f"unknown ARM instruction {name!r}")


def encode(program: list) -> bytes:
    labels: dict[str, int] = {}
    addr = 0
    for item in program:
        if item[0] == "label":
            labels[item[1]] = addr
        else:
            addr += 4
    out = bytearray()
    addr = 0
    for item in program:
        if item[0] == "label":
            continue
        word = _encode_one(item, addr, labels)
        if item[0] not in ("b", "b_uncond"):
            word |= 14 << 28  # AL condition for non-branch instructions
        out += struct.pack("<I", word & 0xFFFFFFFF)
        addr += 4
    return bytes(out)


def _decode_one(word: int, addr: int) -> dict:
    cc = (word >> 28) & 0xF
    base = {"addr": addr, "size": 4}
    if cc == 0xF:
        # A32 NEON (unconditional): F2/F3/F4 top bytes map to Thumb EF/FF/F9;
        # the lower 24 bits are identical (clang-verified).
        thumb_top = {0xF2: 0xEF, 0xF3: 0xFF, 0xF4: 0xF9}.get(word >> 24)
        if thumb_top is not None:
            tw = (thumb_top << 24) | (word & 0x00FFFFFF)
            dec = _thumb.decode32_word(tw, addr)
            dec["cc"] = 0xE
            return dec
        raise ValueError(
            f"unsupported ARM unconditional/NEON instruction 0x{word:08x} at 0x{addr:08x}"
        )
    # A32 VFP data-processing / move / compare / convert: bits 27:24 = E,
    # condition in bits 31:28; lower 24 bits match the Thumb-2 encoding.
    if (word & 0x0F000000) == 0x0E000000:
        tw = 0xEE000000 | (word & 0x00FFFFFF)
        dec = _thumb.decode32_word(tw, addr)
        dec["cc"] = cc
        return dec
    if (word & 0x0FFFFFF0) == 0x012FFF10:
        return {**base, "op": "bx", "rm": word & 0xF, "cc": cc}

    if (word & 0x0E000E00) == 0x0C000A00:
        p = (word >> 24) & 1
        u = (word >> 23) & 1
        d = (word >> 22) & 1
        w = (word >> 21) & 1
        l = (word >> 20) & 1
        rn = (word >> 16) & 0xF
        vd4 = (word >> 12) & 0xF
        sz = (word >> 8) & 1
        imm8 = word & 0xFF
        if p == 1 and w == 0:
            raise ValueError(
                f"unsupported ARM VFP single load/store 0x{word:08x} at 0x{addr:08x}"
            )
        if not ((p == 0 and u == 1) or (p == 1 and u == 0)):
            raise ValueError(
                f"unsupported ARM VFP multiple mode 0x{word:08x} at 0x{addr:08x}"
            )
        if sz == 0:
            vd = (vd4 << 1) | d
            count = imm8
            if count == 0 or vd + count > 32:
                raise ValueError(
                    f"invalid ARM VFP single register list 0x{word:08x} at 0x{addr:08x}"
                )
            elem = 4
        else:
            if imm8 == 0 or imm8 % 2:
                raise ValueError(
                    f"invalid ARM VFP double register list 0x{word:08x} at 0x{addr:08x}"
                )
            vd = (d << 4) | vd4
            count = imm8 // 2
            if vd + count > 32:
                raise ValueError(
                    f"invalid ARM VFP double register list 0x{word:08x} at 0x{addr:08x}"
                )
            elem = 8
        return {
            **base,
            "op": "vldm" if l else "vstm",
            "mode": "ia" if p == 0 else "db",
            "vd": vd,
            "rn": rn,
            "elem": elem,
            "count": count,
            "wback": bool(w),
            "cc": cc,
        }

    if (word & 0x0E000000) == 0x0A000000:
        if word & 0x01000000:
            raise ValueError(
                f"unsupported ARM BL instruction 0x{word:08x} at 0x{addr:08x}"
            )
        imm24 = _sx(word & 0xFFFFFF, 24)
        target = (addr + 8 + (imm24 << 2)) & 0xFFFFFFFF
        return {**base, "op": "b", "cond": cc, "target": target}

    if (word & 0x0FE00070) == 0x07E00050:
        rd = (word >> 12) & 0xF
        rn = word & 0xF
        lsb = (word >> 7) & 0x1F
        width = ((word >> 16) & 0x1F) + 1
        if lsb + width > 32:
            raise ValueError(
                f"invalid ARM UBFX encoding 0x{word:08x} at 0x{addr:08x}"
            )
        return {**base, "op": "ubfx", "rd": rd, "rn": rn, "lsb": lsb,
                "width": width, "cc": cc}

    if (word & 0x0E000000) == 0x08000000:
        p = (word >> 24) & 1
        u = (word >> 23) & 1
        s = (word >> 22) & 1
        w = (word >> 21) & 1
        l = (word >> 20) & 1
        rn = (word >> 16) & 0xF
        reglist = word & 0xFFFF
        regs = [b for b in range(16) if reglist & (1 << b)]
        if s == 0 and w == 1 and rn == 13 and regs:
            if l == 0 and p == 1 and u == 0:
                return {**base, "op": "push", "regs": regs, "cc": cc}
            if l == 1 and p == 0 and u == 1:
                return {**base, "op": "pop", "regs": regs, "cc": cc}
        raise ValueError(
            f"unsupported ARM block data transfer 0x{word:08x} at 0x{addr:08x}"
        )

    if (
        (word & 0x0F000000) == 0x06000000
        and (word & 0xF00) == 0xF00
        and (word & 0x10)
    ):
        op1 = (word >> 20) & 0xF
        op2 = (word >> 5) & 7
        rn = (word >> 16) & 0xF
        rd = (word >> 12) & 0xF
        rm = word & 0xF
        if op1 == 8 and op2 == 5:
            return {**base, "op": "arm_sel", "rd": rd, "rn": rn, "rm": rm,
                    "cc": cc}
        kind_map = {1: "s", 2: "q", 3: "sh", 5: "u", 6: "uq", 7: "uh"}
        shape_map = {0: "add16", 1: "asx", 2: "sax", 3: "sub16", 4: "add8",
                     7: "sub8"}
        if op1 in kind_map and op2 in shape_map:
            return {
                **base, "op": "arm_parallel", "rd": rd, "rn": rn, "rm": rm,
                "kind": kind_map[op1], "shape": shape_map[op2], "cc": cc,
            }
        raise ValueError(
            f"unsupported ARM parallel encoding 0x{word:08x} at 0x{addr:08x}"
        )

    if (word & 0x0C000000) == 0x04000000:
        i = (word >> 25) & 1
        p = (word >> 24) & 1
        u = (word >> 23) & 1
        b = (word >> 22) & 1
        w = (word >> 21) & 1
        l = (word >> 20) & 1
        if b:
            raise ValueError(
                f"unsupported ARM byte transfer 0x{word:08x} at 0x{addr:08x}"
            )
        if not p and w:
            raise ValueError(
                f"unsupported ARM unprivileged transfer 0x{word:08x} at 0x{addr:08x}"
            )
        rn = (word >> 16) & 0xF
        rd = (word >> 12) & 0xF
        if i:
            if word & 0x10:
                raise ValueError(
                    f"unsupported ARM media/single transfer 0x{word:08x} at 0x{addr:08x}"
                )
            rm = word & 0xF
            shift_type = (word >> 5) & 3
            shift_amount = (word >> 7) & 0x1F
            imm = 0
            negate = (u == 0)
        else:
            rm = None
            shift_type = 0
            shift_amount = 0
            off = word & 0xFFF
            imm = off if u else -off
            negate = False
        return {
            **base,
            "op": "arm_ldr" if l else "arm_str",
            "rd": rd,
            "rn": rn,
            "imm": imm,
            "rm": rm,
            "shift_type": shift_type,
            "shift_amount": shift_amount,
            "negate": negate,
            "post": (p == 0),
            "wb": (p == 0 or w == 1),
            "cc": cc,
        }

    if (word & 0x0E000000) == 0x02000000:
        opcode = (word >> 21) & 0xF
        s = (word >> 20) & 1
        rn = (word >> 16) & 0xF
        rd = (word >> 12) & 0xF
        imm12 = word & 0xFFF
        imm32, carry = arm_expand_imm(imm12)
        if opcode in (8, 9, 10, 11):
            if s == 0:
                raise ValueError(
                    f"unsupported ARM immediate data-processing 0x{word:08x} at 0x{addr:08x}"
                )
            mdop = {8: 0, 9: 4, 10: 13, 11: 8}[opcode]
            rd = 15
        elif opcode in _ARM_DP_OPCODE:
            mdop = _ARM_DP_OPCODE[opcode]
            if opcode in (13, 15):
                rn = 15
        else:
            raise ValueError(
                f"unsupported ARM data-processing opcode {opcode} at 0x{addr:08x}"
            )
        return {
            **base, "op": "dp_imm", "mdop": mdop, "s": bool(s),
            "rd": rd, "rn": rn, "imm32": imm32, "carry": carry, "cc": cc,
        }

    if (word & 0x0E000000) == 0x00000000 and (word & 0x10) == 0:
        opcode = (word >> 21) & 0xF
        s = (word >> 20) & 1
        rn = (word >> 16) & 0xF
        rd = (word >> 12) & 0xF
        shift_amount = (word >> 7) & 0x1F
        shift_type = (word >> 5) & 3
        rm = word & 0xF
        if opcode in (8, 9, 10, 11):
            if s == 0:
                raise ValueError(
                    f"unsupported ARM register data-processing 0x{word:08x} at 0x{addr:08x}"
                )
            mdop = {8: 0, 9: 4, 10: 13, 11: 8}[opcode]
            rd = 15
        elif opcode in _ARM_DP_OPCODE:
            mdop = _ARM_DP_OPCODE[opcode]
            if opcode in (13, 15):
                rn = 15
        else:
            raise ValueError(
                f"unsupported ARM register data-processing opcode {opcode} at 0x{addr:08x}"
            )
        return {
            **base, "op": "dp_reg", "mdop": mdop, "s": bool(s),
            "rd": rd, "rn": rn, "rm": rm, "shift_type": shift_type,
            "shift_amount": shift_amount, "cc": cc,
        }

    raise ValueError(
        f"unsupported ARM instruction 0x{word:08x} at 0x{addr:08x}"
    )


def decode(data: bytes, base_addr: int = 0) -> list[dict]:
    if len(data) % 4:
        raise ValueError("ARM code must be a multiple of 4 bytes")
    out: list[dict] = []
    for pos in range(0, len(data), 4):
        word = struct.unpack_from("<I", data, pos)[0]
        addr = (base_addr + pos) & 0xFFFFFFFF
        out.append(_decode_one(word, addr))
    return out
