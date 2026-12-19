#!/usr/bin/env python3
"""qs-run: runtime launcher skeleton (Phase 3 scaffold).

The full runtime launcher requires the Phase 4 loader and is intentionally not
implemented in this slice; it fails loudly instead of pretending to run.
"""

from __future__ import annotations

import argparse
import sys


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Quarkstar runtime launcher")
    parser.add_argument("--version", action="store_true")
    args, _unknown = parser.parse_known_args(argv)
    if args.version:
        print("qs-run phase3-scaffold")
        return 0
    print("qs-run: not implemented yet (needs the Phase 4 loader)", file=sys.stderr)
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
