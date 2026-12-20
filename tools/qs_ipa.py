#!/usr/bin/env python3
"""qs-ipa: inspect and validate a local IPA (no unpacking, no decryption)."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.qs_builder import ipa  # noqa: E402
from tools.qs_builder.errors import BuildError  # noqa: E402


def _analyze(exe_path: Path, out: Path | None) -> int:
    try:
        analysis = ipa.analyze_executable(exe_path)
        summary = ipa.inspect_executable(exe_path)
    except (BuildError, OSError, ValueError) as exc:
        if isinstance(exc, BuildError):
            print(json.dumps(exc.to_dict(), sort_keys=True))
        else:
            print(json.dumps({"code": "E_IO", "cause": str(exc)}))
        return 1
    summary.update(
        text_va=analysis["text_va"],
        text_size=analysis["text_size"],
        functions=len(analysis["functions"]),
    )
    if out is not None:
        manifest = {
            "format": "qs-manifest/1",
            "fingerprint": summary["fingerprint"],
            "text_va": analysis["text_va"],
            "functions": analysis["functions"],
        }
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(manifest, sort_keys=True), encoding="utf-8")
        summary["manifest"] = str(out)
    print(json.dumps(summary, indent=2, sort_keys=True))
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Inspect a local IPA")
    sub = parser.add_subparsers(dest="command", required=True)
    inspect = sub.add_parser("inspect", help="validate and print metadata")
    inspect.add_argument("ipa")
    inspect.add_argument("--registry", required=True)
    inspect.add_argument("--workspace", default="local_run/builder")
    analyze = sub.add_parser(
        "analyze",
        help="analyze a standalone executable into a function manifest",
    )
    analyze.add_argument("executable")
    analyze.add_argument(
        "--out",
        help="write the local manifest here (use an ignored path such as local_run/)",
    )
    args = parser.parse_args(argv)

    if args.command == "analyze":
        return _analyze(Path(args.executable), Path(args.out) if args.out else None)

    workspace = Path(args.workspace)
    workspace.mkdir(parents=True, exist_ok=True)
    try:
        registry = ipa.load_registry(Path(args.registry))
        info = ipa.validate_ipa(Path(args.ipa), registry, work_dir=workspace)
    except (BuildError, OSError, ValueError) as exc:
        if isinstance(exc, BuildError):
            print(json.dumps(exc.to_dict(), sort_keys=True))
        else:
            print(json.dumps({"code": "E_IO", "cause": str(exc)}))
        return 1
    info.pop("executable_bytes", None)
    print(json.dumps(info, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
