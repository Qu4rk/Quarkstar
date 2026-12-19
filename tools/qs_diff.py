#!/usr/bin/env python3
"""qs-diff: run a lifted local executable against the reference interpreter."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.qs_builder import diff  # noqa: E402


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Differential check of lifted output")
    parser.add_argument("--manifest", required=True)
    parser.add_argument("--vectors", required=True)
    parser.add_argument("--exe", required=True)
    args = parser.parse_args(argv)

    manifest = json.loads(Path(args.manifest).read_text(encoding="utf-8"))
    vectors = json.loads(Path(args.vectors).read_text(encoding="utf-8"))
    mismatches = diff.run_diff(manifest, vectors, Path(args.exe))
    if mismatches:
        print(json.dumps({"ok": False, "mismatches": mismatches}, indent=2))
        return 1
    print(json.dumps({"ok": True, "vectors": len(vectors)}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
