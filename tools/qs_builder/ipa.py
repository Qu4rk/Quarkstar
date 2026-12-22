"""IPA validation, fingerprinting, and synthetic-binary analysis helpers.

Validation is strict: only an authorized, already-unencrypted (cryptid == 0),
thin ARMv7 v1.6.1 IPA with a registered executable fingerprint is accepted
(AGENTS.md §0 Rule Zero, §2 D-010).
"""

from __future__ import annotations

import hashlib
import json
import plistlib
import shutil
import struct
import tempfile
import zipfile
from pathlib import Path

from scripts import phase1_manifest

from .errors import BuildError

BUNDLE_PREFIX = "Payload/gangstar4.app/"
INFO_PLIST = BUNDLE_PREFIX + "Info.plist"
EXECUTABLE = BUNDLE_PREFIX + "gangstar4"
SUPPORTED_BUNDLE_ID = "com.gameloft.gangstar4"
SUPPORTED_VERSION = "1.6.1"
CPU_TYPE_ARM = 12
CPU_SUBTYPE_ARMV7 = 9

DEFAULT_MIN_FREE_BYTES = 64 * 1024 * 1024
ANALYZER_VERSION = "qs-analyze-p3-2"


def compute_fingerprint(executable: bytes, code: bytes) -> str:
    """Stable fingerprint key: SHA-256 over executable + __text bytes."""
    h = hashlib.sha256()
    h.update(b"qs-fp/1\0")
    h.update(executable)
    h.update(b"\0text\0")
    h.update(code)
    return h.hexdigest()


def load_registry(path: Path) -> dict:
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    if data.get("format") != "qs-fingerprint-registry/1":
        raise ValueError("unsupported registry format")
    return data


def _parse_macho(executable: bytes) -> tuple[dict, bytes, str]:
    """Parse executable bytes with the Phase 1 Mach-O parser in a temp dir."""
    with tempfile.TemporaryDirectory(prefix="qs-ipa-") as td:
        path = Path(td) / "synthetic-exec"
        path.write_bytes(executable)
        try:
            macho = phase1_manifest.MachO(path)
        except ValueError as exc:
            raise BuildError("E_UNSUPPORTED_SLICE", diagnostics=str(exc)) from exc
        if macho.magic != phase1_manifest.MH_MAGIC:
            raise BuildError("E_UNSUPPORTED_SLICE", diagnostics="not a thin 32-bit Mach-O")
        if macho.cputype != CPU_TYPE_ARM or macho.cpusubtype != CPU_SUBTYPE_ARMV7:
            raise BuildError(
                "E_UNSUPPORTED_SLICE",
                diagnostics=f"cputype={macho.cputype} cpusubtype={macho.cpusubtype}",
            )
        parsed = macho.parse_load_commands()
        enc = parsed.get("encryption")
        if enc is None:
            raise BuildError("E_ENCRYPTED", diagnostics="missing LC_ENCRYPTION_INFO")
        if enc.get("cryptid") != 0:
            raise BuildError("E_ENCRYPTED", diagnostics=f"cryptid={enc.get('cryptid')}")
        sec = macho.section_by_name.get(("__TEXT", "__text"))
        if sec is None:
            raise BuildError("E_UNSUPPORTED_SLICE", diagnostics="missing __TEXT,__text")
        off = sec["fileoff"]
        size = sec["filesize"]
        code = macho.data[off : off + size]
        if len(code) != size:
            raise BuildError("E_UNSUPPORTED_SLICE", diagnostics="truncated __text")
        return parsed, code, compute_fingerprint(executable, code)


def validate_ipa(
    ipa_path: Path,
    registry: dict,
    *,
    work_dir: Path,
    free_bytes: int | None = None,
) -> dict:
    """Validate an IPA and return metadata (includes executable bytes)."""
    ipa_path = Path(ipa_path)
    if not ipa_path.is_file():
        raise BuildError("E_BAD_ARCHIVE", diagnostics="file not found")
    try:
        with zipfile.ZipFile(ipa_path) as zf:
            names = set(zf.namelist())
            if INFO_PLIST not in names or EXECUTABLE not in names:
                raise BuildError("E_WRONG_BUNDLE", diagnostics="missing app bundle files")
            info_raw = zf.read(INFO_PLIST)
            executable = zf.read(EXECUTABLE)
    except BuildError:
        raise
    except (zipfile.BadZipFile, OSError, KeyError) as exc:
        raise BuildError("E_BAD_ARCHIVE", diagnostics=str(exc)) from exc

    try:
        info = plistlib.loads(info_raw)
    except Exception as exc:  # plist parse errors vary by Python version
        raise BuildError("E_WRONG_BUNDLE", diagnostics=f"bad Info.plist: {exc}") from exc
    if info.get("CFBundleIdentifier") != SUPPORTED_BUNDLE_ID:
        raise BuildError(
            "E_WRONG_BUNDLE", diagnostics=f"bundle id {info.get('CFBundleIdentifier')!r}"
        )
    if info.get("CFBundleShortVersionString") != SUPPORTED_VERSION:
        raise BuildError(
            "E_WRONG_BUNDLE",
            diagnostics=f"version {info.get('CFBundleShortVersionString')!r}",
        )

    parsed, code, fingerprint = _parse_macho(executable)

    builds = registry.get("builds", {})
    entry = builds.get(fingerprint)
    if not entry or not entry.get("supported", False):
        raise BuildError(
            "E_UNKNOWN_FINGERPRINT", diagnostics=f"fingerprint={fingerprint}"
        )

    required = ipa_path.stat().st_size * 4 + DEFAULT_MIN_FREE_BYTES
    available = free_bytes if free_bytes is not None else shutil.disk_usage(work_dir).free
    if available < required:
        raise BuildError(
            "E_INSUFFICIENT_DISK",
            diagnostics=f"available={available} required={required}",
        )

    text = parsed  # parsed load commands for entry/debug
    entry_va = (text.get("entry") or {}).get("entry_va")
    return {
        "bundle_id": info["CFBundleIdentifier"],
        "version": info["CFBundleShortVersionString"],
        "build_name": entry.get("name", ""),
        "executable_sha256": hashlib.sha256(executable).hexdigest(),
        "code_sha256": hashlib.sha256(code).hexdigest(),
        "fingerprint": fingerprint,
        "entry_va": entry_va,
        "executable_bytes": executable,
    }


def inspect_executable(exec_path: Path) -> dict:
    """Validate a standalone executable's headers and return identity metadata."""
    try:
        executable = Path(exec_path).read_bytes()
    except OSError as exc:
        raise BuildError("E_BAD_ARCHIVE", diagnostics=str(exc)) from exc
    parsed, code, fingerprint = _parse_macho(executable)
    return {
        "executable_sha256": hashlib.sha256(executable).hexdigest(),
        "code_sha256": hashlib.sha256(code).hexdigest(),
        "fingerprint": fingerprint,
        "entry_va": (parsed.get("entry") or {}).get("entry_va"),
    }


def decode_function_starts(raw: bytes, dataoff: int, datasize: int, base_va: int) -> list[int]:
    """Decode LC_FUNCTION_STARTS ULEB128 deltas relative to base_va."""
    out: list[int] = []
    cur = base_va
    p = dataoff
    end = min(len(raw), dataoff + datasize)
    while p < end:
        value = 0
        shift = 0
        while p < end:
            b = raw[p]
            p += 1
            value |= (b & 0x7F) << shift
            if not (b & 0x80):
                break
            shift += 7
        if value == 0:
            break
        cur += value
        out.append(cur)
    return out


def _data_in_code_entries(macho, parsed: dict) -> list[tuple[int, int]]:
    """Return (VA, length) inline data ranges from LC_DATA_IN_CODE, if any."""
    info = parsed.get("data_in_code")
    if not info or not info.get("datasize"):
        return []
    off = info["dataoff"]
    end = min(len(macho.data), off + info["datasize"])
    if off < 0 or off >= end:
        return []
    text_seg = next((s for s in macho.segments if s["name"] == "__TEXT"), None)
    if text_seg is None:
        return []
    entries: list[tuple[int, int]] = []
    for pos in range(off, end - 7, 8):
        rel, length, _kind = struct.unpack_from("<IHH", macho.data, pos)
        if length <= 0:
            continue
        va = text_seg["vmaddr"] + rel - text_seg["fileoff"]
        entries.append((va, length))
    return entries


def analyze_executable(exec_path: Path) -> dict:
    """Extract the function manifest (VA, size, code bytes) from a Mach-O."""
    try:
        macho = phase1_manifest.MachO(Path(exec_path))
    except ValueError as exc:
        raise BuildError("E_UNSUPPORTED_SLICE", diagnostics=str(exc)) from exc
    parsed = macho.parse_load_commands()
    sec = macho.section_by_name.get(("__TEXT", "__text"))
    if sec is None:
        raise BuildError("E_UNSUPPORTED_SLICE", diagnostics="missing __TEXT,__text")
    text_off = sec["fileoff"]
    text_size = sec["filesize"]
    text_va = sec["addr"]
    text = macho.data[text_off : text_off + text_size]

    fs = parsed.get("function_starts")
    raw_starts: list[int] = []
    if fs:
        raw_starts = decode_function_starts(
            macho.data,
            fs["dataoff"],
            fs["datasize"],
            base_va=_text_seg_va(macho),
        )
    # LC_FUNCTION_STARTS sets bit 0 on Thumb entries. Synthetic fixtures may
    # encode all entries without that bit; only interpret even entries as ARM
    # when the table actually uses the Thumb marker.
    has_thumb_bit = any(start & 1 for start in raw_starts)
    starts: list[int] = []
    isas: list[str] = []
    for raw in raw_starts:
        if has_thumb_bit:
            starts.append(raw & ~1)
            isas.append("thumb" if raw & 1 else "arm")
        else:
            starts.append(raw)
            isas.append("thumb")
    data_ranges = sorted(_data_in_code_entries(macho, parsed))
    functions = []
    for i, va in enumerate(starts):
        end_va = starts[i + 1] if i + 1 < len(starts) else text_va + text_size
        size = end_va - va
        rel = va - text_va
        if rel < 0 or rel + size > len(text) or size <= 0:
            raise BuildError(
                "E_LIFT_FAILURE",
                diagnostics=f"function VA 0x{va:x} outside __text",
            )
        fn = {
            "va": va,
            "size": size,
            "code_hex": bytes(text[rel : rel + size]).hex(),
            "isa": isas[i],
        }
        if isas[i] == "thumb":
            ranges = [
                [rva - va, min(length, end_va - rva)]
                for rva, length in data_ranges
                if va <= rva < end_va
            ]
            if ranges:
                fn["data_ranges"] = ranges
        functions.append(fn)
    return {
        "text_va": text_va,
        "text_size": text_size,
        "functions": functions,
    }


def _text_seg_va(macho) -> int:
    for seg in macho.segments:
        if seg["name"] == "__TEXT":
            return seg["vmaddr"]
    return 0
