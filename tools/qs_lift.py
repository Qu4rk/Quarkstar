#!/usr/bin/env python3
"""qs-lift: manifest-driven C shard codegen (local-only output)."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.qs_builder import lift  # noqa: E402


def generate(manifest: dict, out_dir: Path, vectors: list[dict], shard_size: int) -> dict:
    out_dir.mkdir(parents=True, exist_ok=True)
    functions = manifest["functions"]
    shards = lift.plan_shards(functions, shard_size)
    shard_of = {fn["va"]: name for name, fns in shards for fn in fns}
    files = []
    for name, fns in shards:
        path = out_dir / f"{name}.c"
        path.write_text(lift.shard_source(name, fns), encoding="utf-8")
        files.append(str(path))
    dispatch = out_dir / "qs_dispatch.c"
    dispatch.write_text(lift.driver_source(functions, shard_of, vectors), encoding="utf-8")
    va_map = out_dir / "va_map.tsv"
    va_map.write_text(lift.va_map_source(functions, shard_of), encoding="utf-8")
    return {
        "shards": len(shards),
        "functions": len(functions),
        "files": files,
        "dispatch": str(dispatch),
        "va_map": str(va_map),
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Lift a function manifest into C shards")
    parser.add_argument("--manifest", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--vectors")
    parser.add_argument("--shard-size", type=int, default=lift.DEFAULT_SHARD_SIZE)
    args = parser.parse_args(argv)

    manifest = json.loads(Path(args.manifest).read_text(encoding="utf-8"))
    vectors = (
        json.loads(Path(args.vectors).read_text(encoding="utf-8"))
        if args.vectors
        else []
    )
    summary = generate(manifest, Path(args.out), vectors, args.shard_size)
    print(json.dumps(summary, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
