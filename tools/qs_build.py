#!/usr/bin/env python3
"""qs-build: Quarkstar Builder backend MVP CLI (Phase 3 scaffold).

Runs verify -> analyze -> lift -> compile -> link on a local synthetic or real
input, writing all generated output to the local workspace (ignored).
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.qs_builder import ipa, lift  # noqa: E402
from tools.qs_builder.errors import BuildError  # noqa: E402
from tools.qs_builder.job import BuildJob  # noqa: E402


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Quarkstar local builder")
    parser.add_argument("ipa", help="local v1.6.1 IPA (cryptid == 0)")
    parser.add_argument("--workspace", default="local_run/builder")
    parser.add_argument("--registry", required=True, help="fingerprint registry JSON")
    parser.add_argument("--vectors", help="synthetic test vectors JSON")
    parser.add_argument("--shard-size", type=int, default=lift.DEFAULT_SHARD_SIZE)
    parser.add_argument("--cc", help="host C compiler")
    parser.add_argument(
        "--analyze-only",
        action="store_true",
        help="verify and analyze only; stop before lift/compile/link",
    )
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args(argv)

    try:
        registry = ipa.load_registry(Path(args.registry))
        job = BuildJob(
            Path(args.ipa),
            Path(args.workspace),
            registry,
            vectors_path=Path(args.vectors) if args.vectors else None,
            shard_size=args.shard_size,
            compiler=args.cc,
            analyze_only=args.analyze_only,
        )
        result = job.run()
    except (BuildError, OSError, ValueError) as exc:
        if isinstance(exc, BuildError):
            payload = exc.to_dict()
        else:
            payload = {"code": "E_IO", "title": "Tool error", "cause": str(exc), "remedy": ""}
        if args.json:
            print(json.dumps({"ok": False, "error": payload}, sort_keys=True))
        else:
            print(f"error {payload['code']}: {payload['title']}")
            print(f"  cause: {payload['cause']}")
            if payload.get("remedy"):
                print(f"  remedy: {payload['remedy']}")
            if payload.get("diagnostics"):
                print(f"  diagnostics: {payload['diagnostics']}")
        return 1

    if args.json:
        print(json.dumps({"ok": True, **result}, sort_keys=True))
    elif result.get("analyze_only"):
        print(f"analyzed: {result['functions']} function(s)")
        print(f"manifest: {result['manifest']}")
        print(f"events: {result['events']}")
    else:
        print(f"ready: {result['exe']}")
        print(f"events: {result['events']}")
        print(f"va_map: {result['va_map']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
