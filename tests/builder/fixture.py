"""Synthetic fixtures for the Phase 3 builder MVP tests.

Hand-built synthetic Mach-O / IPA / registry / vector fixtures only. No game
data or derived artifacts.
"""

from __future__ import annotations

import json
import plistlib
import struct
import zipfile
from pathlib import Path

from lifter import thumb
from tools.qs_builder import ipa

TEXT_VMADDR = 0x4000
CODE_OFFSET = 0x1000
CODE_VA = TEXT_VMADDR + CODE_OFFSET  # 0x5000

PROGRAMS: list[list] = [
    # 0: loop sum + load/store
    [
        ("movs", 0, 4),          # counter = 4
        ("movs", 1, 0),          # sum = 0
        ("ldr", 3, 2, 1),        # r3 = [r2 + 4] == 0xDEADBEEF
        ("label", "loop"),
        ("cmp_imm", 0, 0),
        ("b", "eq", "done"),
        ("adds_reg", 1, 1, 0),   # sum += counter
        ("subs_imm", 0, 0, 1),   # counter -= 1
        ("b", "al", "loop"),
        ("label", "done"),
        ("str", 1, 2, 2),        # [r2 + 8] = sum (10)
        ("bx", 14),
    ],
    # 1: arithmetic overflow flag
    [
        ("movs", 0, 0x7F),
        ("adds_imm", 1, 0, 1),   # r1 = 0x80, N=1
        ("bx", 14),
    ],
    # 2: shifts and carry
    [
        ("movs", 0, 0x80),
        ("lsls", 1, 0, 1),       # r1 = 0x100, C=0
        ("movs", 2, 0x80),
        ("lsrs", 3, 2, 1),       # r3 = 0x40
        ("bx", 14),
    ],
    # 3: scalar VFP arithmetic + compare
    [
        ("vadd_f32", 2, 0, 1),   # s2 = 1.5 + 2.25 = 3.75
        ("vsub_f32", 3, 0, 1),   # s3 = 1.5 - 2.25 = -0.75
        ("vmul_f32", 4, 0, 1),   # s4 = 1.5 * 2.25 = 3.375
        ("vcmp_f32", 2, 1),      # 3.75 > 2.25 -> C=1
        ("bx", 14),
    ],
]

VECTOR_TEMPLATES: list[dict] = [
    {"fn": 0, "regs": [[2, 0x100]], "mem_words": [[0x104, 0xDEADBEEF]]},
    {"fn": 1},
    {"fn": 2},
    {"fn": 3, "vfp_words": [[0, 0x3FC00000], [1, 0x40100000]]},  # 1.5f, 2.25f
]


def _uleb(value: int) -> bytes:
    out = bytearray()
    while True:
        b = value & 0x7F
        value >>= 7
        if value:
            out.append(b | 0x80)
        else:
            out.append(b)
            break
    return bytes(out)


def build_programs() -> tuple[list[bytes], list[int]]:
    encoded = [thumb.encode(prog) for prog in PROGRAMS]
    vas = []
    va = CODE_VA
    for blob in encoded:
        vas.append(va)
        va += len(blob)
    return encoded, vas


def build_vectors(encoded: list[bytes], vas: list[int]) -> list[dict]:
    vectors = []
    for template in VECTOR_TEMPLATES:
        vec = {k: v for k, v in template.items() if k != "fn"}
        vec["va"] = vas[template["fn"]]
        vectors.append(vec)
    return vectors


def build_macho(
    programs: list[bytes],
    *,
    cryptid: int = 0,
    cputype: int = 12,
    cpusubtype: int = 9,
    include_encryption: bool = True,
) -> bytes:
    code = b"".join(programs)
    starts = []
    va = CODE_VA
    for blob in programs:
        starts.append(va)
        va += len(blob)

    fs_data = bytearray()
    prev = TEXT_VMADDR
    for start in starts:
        fs_data += _uleb(start - prev)
        prev = start
    fs_data += _uleb(0)

    text_seg_size = CODE_OFFSET + ((len(code) + 3) & ~3)
    fs_off = text_seg_size
    seg_cmd = struct.pack(
        "<2I16s8I",
        0x1,
        124,
        b"__TEXT",
        TEXT_VMADDR,
        text_seg_size,
        0,
        text_seg_size,
        5,
        5,
        1,
        0,
    )
    sec_cmd = struct.pack(
        "<16s16s9I",
        b"__text",
        b"__TEXT",
        CODE_VA,
        len(code),
        CODE_OFFSET,
        2,
        0,
        0,
        0x80000400,
        0,
        0,
    )
    cmds = seg_cmd + sec_cmd
    main_cmd = struct.pack("<2I2Q", 0x80000028, 24, CODE_OFFSET, 0)
    fs_cmd = struct.pack("<4I", 0x26, 16, fs_off, len(fs_data))
    ncmds = 3  # segment + main + function_starts
    if include_encryption:
        enc_cmd = struct.pack("<5I", 0x21, 20, CODE_OFFSET, len(code), cryptid)
        cmds += enc_cmd
        ncmds += 1
    cmds += main_cmd + fs_cmd
    header = struct.pack("<7I", 0xFEEDFACE, cputype, cpusubtype, 2, ncmds, len(cmds), 0)
    out = bytearray(header + cmds)
    out += b"\x00" * (CODE_OFFSET - len(out))
    out += code
    out += b"\x00" * (fs_off - len(out))
    out += bytes(fs_data)
    return bytes(out)


def synthetic_fingerprint(programs: list[bytes]) -> str:
    code = b"".join(programs)
    macho = build_macho(programs)
    return ipa.compute_fingerprint(macho, code)


def build_ipa(
    path: Path,
    programs: list[bytes] | None = None,
    *,
    cryptid: int = 0,
    cputype: int = 12,
    cpusubtype: int = 9,
    bundle_id: str = "com.gameloft.gangstar4",
    version: str = "1.6.1",
) -> dict:
    if programs is None:
        programs, _vas = build_programs()
    macho = build_macho(programs, cryptid=cryptid, cputype=cputype, cpusubtype=cpusubtype)
    info = plistlib.dumps(
        {
            "CFBundleIdentifier": bundle_id,
            "CFBundleShortVersionString": version,
            "CFBundleVersion": version,
            "CFBundleExecutable": "gangstar4",
            "CFBundleName": "gangstar4",
        }
    )
    with zipfile.ZipFile(path, "w") as zf:
        zf.writestr("Payload/gangstar4.app/Info.plist", info)
        zf.writestr("Payload/gangstar4.app/gangstar4", macho)
    return {
        "macho": macho,
        "programs": programs,
        "fingerprint": ipa.compute_fingerprint(macho, b"".join(programs)),
    }


def write_registry(path: Path, fingerprints: list[str]) -> None:
    registry = {
        "format": "qs-fingerprint-registry/1",
        "builds": {
            fp: {"name": "synthetic-e2e", "supported": True} for fp in fingerprints
        },
    }
    path.write_text(json.dumps(registry, indent=2), encoding="utf-8")


def write_vectors(path: Path, vectors: list[dict]) -> None:
    path.write_text(json.dumps(vectors, indent=2), encoding="utf-8")
