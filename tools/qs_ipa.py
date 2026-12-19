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


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Inspect a local IPA")
    sub = parser.add_subparsers(dest="command", required=True)
    inspect = sub.add_parser("inspect", help="validate and print metadata")
    inspect.add_argument("ipa")
    inspect.add_argument("--registry", required=True)
    inspect.add_argument("--workspace", default="local_run/builder")
    args = parser.parse_args(argv)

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
