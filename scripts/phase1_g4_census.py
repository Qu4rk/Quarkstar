#!/usr/bin/env python3
"""Phase 1 read-only `Voxarch2` (`.g4`) archive census (Quarkstar original tooling).

Reads an authorized local IPA in memory and parses the header/index layout of
each `*.g4` archive without extracting archives or payloads to disk. Output is
an aggregate, commit-safe JSON census (counts, byte totals, format/extension
classes); raw asset names and payload bytes are not emitted. Local outputs
belong under the gitignored `local_inputs/manifests/` directory.

Observed layout (format value 2):
  header            0x00..0x7f (32 little-endian u32 fields)
  directory copy 1  0x80             size count*36
  directory copy 2  0x80+count*36    identical to copy 1
  name table        after both copies NUL-terminated names, size h[5]
  payload region    after name table  absolute-offset entries tile to EOF

Each 36-byte directory copy contains:
  count * 24-byte entries: <Q4I hash, flag, stored_size, original_size, offset
  count * 4-byte name-table offsets
  count * 8-byte secondary identifiers

The flag=1 entries carry both stored and original sizes; flag=0 entries have
original_size=0. Payload offsets are absolute file offsets. The compression or
transport codec for flag=1 streams is not identified by this census.
"""

from __future__ import annotations

import argparse
import io
import json
import struct
import sys
import zipfile
from collections import Counter
from pathlib import Path
from typing import BinaryIO

MAGIC = b"Voxarch2"
FORMAT = 2
HEADER_SIZE = 0x80
HEADER_WORDS = 32
CONST_H11 = 0x1A7DAF1C
CONST_H12 = 0x12B9B0A1
ENTRY_SIZE = 24
DIR_ENTRY_STRIDE = 36
NAME_OFF_STRIDE = 4
SECONDARY_HASH_STRIDE = 8


class VoxarchError(ValueError):
    """Raised when a `.g4` archive violates the observed Voxarch2 layout."""


def _u32_array(data: bytes, off: int, count: int) -> tuple[int, ...]:
    return struct.unpack_from(f"<{count}I", data, off)


def _content_class(archive_name: str, asset_name: str) -> str:
    """Return an aggregate content class without exposing individual names.

    `texts.g4` entries are translation keys (dotted names such as
    `group.language`), so their trailing component is not a file extension.
    Other archives use the final suffix, preserving compound suffixes like
    `.xml.bin` as `xml.bin`.
    """
    base = archive_name.rsplit("/", 1)[-1].lower()
    if base == "texts.g4":
        return "text-key"
    lower = asset_name.lower()
    if lower.endswith(".xml.bin"):
        return "xml.bin"
    if "." not in lower:
        return "(none)"
    return lower.rsplit(".", 1)[-1]


def parse_archive(stream: BinaryIO, file_size: int, archive_name: str) -> dict:
    """Parse and validate one Voxarch2 archive from a seekable binary stream."""
    if file_size < HEADER_SIZE:
        raise VoxarchError("file too small for Voxarch2 header")
    stream.seek(0)
    header_bytes = stream.read(HEADER_SIZE)
    if len(header_bytes) != HEADER_SIZE:
        raise VoxarchError("truncated Voxarch2 header")
    if header_bytes[:8] != MAGIC:
        raise VoxarchError("bad Voxarch2 magic")
    h = struct.unpack(f"<{HEADER_WORDS}I", header_bytes)
    if h[2] != 0 or h[3] != FORMAT:
        raise VoxarchError(f"unsupported Voxarch2 format {h[3]}")

    count = h[4]
    name_table_size = h[5]
    copy1_off = h[6]
    copy2_off = h[7]
    name_offsets1_off = h[8]
    name_offsets2_off = h[9]
    name_table_off = h[10]
    copy1_hash_off = h[13]
    copy2_hash_off = h[14]

    dir_size = count * DIR_ENTRY_STRIDE
    expected = {
        "copy1_at_0x80": copy1_off == HEADER_SIZE,
        "copy2_after_copy1": copy2_off == HEADER_SIZE + dir_size,
        "name_offsets_copy1": name_offsets1_off == HEADER_SIZE + count * ENTRY_SIZE,
        "name_offsets_copy2": name_offsets2_off == copy2_off + count * ENTRY_SIZE,
        "name_table_after_copies": name_table_off == HEADER_SIZE + 2 * dir_size,
        "hash_array_copy1": copy1_hash_off
        == HEADER_SIZE + count * (ENTRY_SIZE + NAME_OFF_STRIDE),
        "hash_array_copy2": copy2_hash_off
        == copy2_off + count * (ENTRY_SIZE + NAME_OFF_STRIDE),
        "constant_h11_h12": h[11] == CONST_H11 and h[12] == CONST_H12,
        "reserved_h15_zero": h[15] == 0,
        "repeated_header_ids": h[16] == h[18]
        and h[17] == h[19]
        and h[20] == h[22]
        and h[21] == h[23],
    }
    if not all(expected.values()):
        failed = ", ".join(k for k, ok in expected.items() if not ok)
        raise VoxarchError(f"header invariant failure: {failed}")

    data_base = name_table_off + name_table_size
    if data_base > file_size:
        raise VoxarchError("name table extends past EOF")

    stream.seek(copy1_off)
    copy1 = stream.read(dir_size)
    stream.seek(copy2_off)
    copy2 = stream.read(dir_size)
    if len(copy1) != dir_size or len(copy2) != dir_size:
        raise VoxarchError("truncated directory copy")
    if copy1 != copy2:
        raise VoxarchError("directory copies differ")

    stream.seek(name_table_off)
    name_table = stream.read(name_table_size)
    if len(name_table) != name_table_size:
        raise VoxarchError("truncated name table")
    if name_table_size and name_table[-1] != 0:
        raise VoxarchError("name table is not NUL-terminated")

    name_offsets = _u32_array(copy1, count * ENTRY_SIZE, count)
    names: list[str] = []
    for off in name_offsets:
        if off >= len(name_table):
            raise VoxarchError("name offset outside name table")
        end = name_table.find(b"\x00", off)
        if end < 0:
            raise VoxarchError("unterminated name in name table")
        names.append(name_table[off:end].decode("utf-8", "replace"))

    entries: list[dict] = []
    secondary_ids = copy1[count * (ENTRY_SIZE + NAME_OFF_STRIDE) :]
    if len(secondary_ids) != count * SECONDARY_HASH_STRIDE:
        raise VoxarchError("bad secondary identifier array size")

    flag_counts: Counter[int] = Counter()
    content_counts: Counter[str] = Counter()
    ranges: list[tuple[int, int]] = []
    stored_total = 0
    original_total = 0
    zero_size_entries = 0

    for idx in range(count):
        ident, flag, stored_size, original_size, offset = struct.unpack_from(
            "<Q4I", copy1, idx * ENTRY_SIZE
        )
        flag_counts[flag] += 1
        if flag == 0 and original_size != 0:
            raise VoxarchError("flag=0 entry has nonzero original_size")
        if flag not in (0, 1):
            raise VoxarchError(f"unexpected entry flag {flag}")
        if offset < data_base or offset > file_size:
            raise VoxarchError("entry offset outside payload region")
        if offset + stored_size > file_size:
            raise VoxarchError("entry payload extends past EOF")
        if stored_size == 0:
            zero_size_entries += 1
        else:
            ranges.append((offset, stored_size))
        stored_total += stored_size
        original_total += original_size
        content_counts[_content_class(archive_name, names[idx])] += 1
        entries.append(
            {
                "identifier": ident,
                "flag": flag,
                "stored_size": stored_size,
                "original_size": original_size,
                "offset": offset,
            }
        )

    ranges.sort()
    tiling_ok = True
    cursor = data_base
    for off, size in ranges:
        if off != cursor:
            tiling_ok = False
            break
        cursor = off + size
    if cursor != file_size or stored_total != file_size - data_base:
        tiling_ok = False
    if not tiling_ok:
        raise VoxarchError("payload entries do not tile the payload region")

    duplicate_names = count - len(set(names))
    return {
        "archive": archive_name.rsplit("/", 1)[-1],
        "file_size": file_size,
        "entry_count": count,
        "name_table_size": name_table_size,
        "data_base": data_base,
        "flag_counts": {str(k): v for k, v in sorted(flag_counts.items())},
        "content_classes": dict(sorted(content_counts.items())),
        "stored_payload_bytes": stored_total,
        "original_payload_bytes": original_total,
        "zero_size_entries": zero_size_entries,
        "duplicate_name_count": duplicate_names,
        "header_constants": [f"0x{h[11]:08x}", f"0x{h[12]:08x}"],
        "header_repeated_ids": True,
        "index_copies_equal": True,
        "payload_tiling_exact": tiling_ok,
        "entries": entries,
    }


def census_ipa(ipa_path: Path) -> dict:
    """Parse every `*.g4` archive in an IPA ZIP read-only in memory."""
    archives: list[dict] = []
    with zipfile.ZipFile(ipa_path) as zf:
        infos = sorted(
            (i for i in zf.infolist() if i.filename.endswith(".g4")),
            key=lambda i: i.filename,
        )
        for info in infos:
            with zf.open(info) as stream:
                archives.append(parse_archive(stream, info.file_size, info.filename))

    total_entries = sum(a["entry_count"] for a in archives)
    total_bytes = sum(a["file_size"] for a in archives)
    flags: Counter[str] = Counter()
    classes: Counter[str] = Counter()
    for a in archives:
        flags.update(a["flag_counts"])
        classes.update(a["content_classes"])
    return {
        "archive_count": len(archives),
        "total_uncompressed_bytes": total_bytes,
        "total_entries": total_entries,
        "flag_totals": dict(sorted(flags.items())),
        "content_class_totals": dict(sorted(classes.items())),
        "archives": archives,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ipa", required=True, type=Path, help="Authorized local IPA")
    parser.add_argument(
        "--out",
        type=Path,
        help="Optional local ignored JSON output path (never commit derived output)",
    )
    args = parser.parse_args(argv)
    result = census_ipa(args.ipa)
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        print(
            f"g4 census: {result['archive_count']} archives, "
            f"{result['total_entries']} entries, "
            f"{result['total_uncompressed_bytes']} bytes -> {args.out}"
        )
        return 0
    # Stdout is commit-safe aggregate only (no raw asset names).
    summary = {k: v for k, v in result.items() if k != "archives"}
    summary["per_archive"] = [
        {
            "archive": a["archive"],
            "entry_count": a["entry_count"],
            "file_size": a["file_size"],
            "flag_counts": a["flag_counts"],
            "zero_size_entries": a["zero_size_entries"],
        }
        for a in result["archives"]
    ]
    print(json.dumps(summary, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
