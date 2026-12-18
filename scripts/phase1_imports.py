#!/usr/bin/env python3
"""Classify Phase 1 Mach-O imports into runtime/shim ownership categories.

Reads the local ignored manifests (`macho_manifest.json` and `imports.json`)
produced by `scripts/phase1_manifest.py`, writes a local-only classified
manifest, and prints aggregate counts only. Tracked repository content never
includes the symbol list or game-derived data.
"""

from __future__ import annotations

import argparse
import json
from collections import Counter
from pathlib import Path

FOUNDATION_ORDINALS = {23, 32}
UIKIT_ORDINALS = {15, 16, 18}
AUDIO_VIDEO_ORDINALS = {7, 17, 19, 20}
SERVICES_ORDINALS = {1, 5, 6, 10, 13, 21, 22, 24, 25}
NETWORK_ORDINALS = {11, 12, 27, 29}
INPUT_ORDINALS = {2, 26}
FILE_TYPES_ORDINALS = {28}


def classify(name: str, ordinal: int) -> tuple[str, str]:
    """Return (category, subcategory) for one undefined external symbol."""
    if ordinal == 3:
        if name.startswith(("__Unwind_SjLj_", "_Block_", "__Block_", "__NSConcrete")):
            return (
                ("sjlj_exceptions", "sjlj")
                if name.startswith("__Unwind_SjLj_")
                else ("darwin_blocks", "blocks")
            )
        if name.startswith(("_dispatch_", "__dispatch_")):
            return "gcd", "libdispatch"
        if name.startswith("_pthread_"):
            return "pthread", "libsystem_pthread"
        if name.startswith(("_OSAtomic", "_OSMemoryBarrier")):
            return "atomics_barriers", "libsystem_platform"
        if name.startswith(("__dyld_", "dyld_stub_binder")):
            return "darwin_libc", "dyld"
        return "darwin_libc", "libsystem_c_m_bsd_mach"
    if ordinal == 30:
        return "objc_runtime", "libobjc"
    if ordinal == 31:
        if name.startswith(("___cxa_", "___gxx_", "___cxa")):
            return "cpp_runtime", "cxxabi_exceptions"
        return "cpp_runtime", "libstdcxx"
    if ordinal == 8:
        return "gles", "opengles"
    if ordinal in FOUNDATION_ORDINALS:
        if ordinal == 23:
            return "foundation_corefoundation", "foundation"
        return "foundation_corefoundation", "corefoundation"
    if ordinal in UIKIT_ORDINALS:
        return {
            15: ("uikit_quartzcore_coregraphics", "uikit"),
            16: ("uikit_quartzcore_coregraphics", "quartzcore"),
            18: ("uikit_quartzcore_coregraphics", "coregraphics"),
        }[ordinal]
    if ordinal in AUDIO_VIDEO_ORDINALS:
        return {
            7: ("audio_video", "avfoundation"),
            17: ("audio_video", "mediaplayer"),
            19: ("audio_video", "openal"),
            20: ("audio_video", "audiotoolbox_audiounit"),
        }[ordinal]
    if ordinal in SERVICES_ORDINALS:
        return {
            1: ("services_offline", "iad"),
            5: ("services_offline", "accounts"),
            6: ("services_offline", "adsupport"),
            10: ("services_offline", "messageui"),
            13: ("services_offline", "social"),
            21: ("services_offline", "addressbook"),
            22: ("services_offline", "addressbookui"),
            24: ("services_offline", "gamekit"),
            25: ("services_offline", "storekit"),
        }[ordinal]
    if ordinal in NETWORK_ORDINALS:
        return {
            11: ("network_device", "coretelephony"),
            12: ("network_device", "systemconfiguration"),
            27: ("network_device", "security"),
            29: ("network_device", "cfnetwork"),
        }[ordinal]
    if ordinal in INPUT_ORDINALS:
        return {
            2: ("input_motion", "gamecontroller"),
            26: ("input_motion", "coremotion"),
        }[ordinal]
    if ordinal in FILE_TYPES_ORDINALS:
        return "file_types", "mobilecoreservices"
    return "unknown", f"ordinal_{ordinal}"


def build(manifest_path: Path) -> dict:
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    imports_path = manifest_path.with_name("imports.json")
    imports = json.loads(imports_path.read_text(encoding="utf-8"))
    dylibs = {i: d["name"] for i, d in enumerate(manifest["dylibs"], 1)}
    out = []
    for imp in imports:
        ordinal = imp["library_ordinal"]
        category, subcategory = classify(imp["name"], ordinal)
        out.append(
            {
                "name": imp["name"],
                "library_ordinal": ordinal,
                "dylib": dylibs.get(ordinal),
                "weak_import": imp["weak_import"],
                "category": category,
                "subcategory": subcategory,
            }
        )
    by_category = Counter(r["category"] for r in out)
    by_subcategory = Counter(f"{r['category']}/{r['subcategory']}" for r in out)
    weak_by_category = Counter(r["category"] for r in out if r["weak_import"])
    unknown = [r for r in out if r["category"] == "unknown"]
    summary = {
        "import_count": len(out),
        "classified_count": len(out) - len(unknown),
        "unknown_count": len(unknown),
        "dylib_count": len(dylibs),
        "referenced_dylib_count": len({r["library_ordinal"] for r in out}),
        "unreferenced_dylibs": [
            dylibs[i] for i in sorted(dylibs) if i not in {r["library_ordinal"] for r in out}
        ],
        "weak_import_count": sum(1 for r in out if r["weak_import"]),
        "by_category": dict(sorted(by_category.items())),
        "weak_by_category": dict(sorted(weak_by_category.items())),
        "by_subcategory": dict(sorted(by_subcategory.items())),
    }
    return {"summary": summary, "imports": out}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--manifest",
        default="local_inputs/manifests/macho_manifest.json",
        help="local macho manifest path (ignored local_inputs only)",
    )
    parser.add_argument(
        "--out",
        default="local_inputs/manifests/imports_classified.json",
        help="local classified output path (ignored local_inputs only)",
    )
    args = parser.parse_args()
    manifest_path = Path(args.manifest).resolve()
    result = build(manifest_path)
    out_path = Path(args.out).resolve()
    out_path.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(result["summary"], indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
