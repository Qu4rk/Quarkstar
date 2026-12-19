"""Spike 5 fixture consistency test (host-side, synthetic only).

Generates the lifted C shard with the repository lifter, compiles it with the
synthetic runtime library + driver using the host C compiler, and checks that
the executable's output equals the reference interpreter's expected result.
The actual clean-Windows-VM toolchain spike is documented in ADR-0002.
"""

from __future__ import annotations

import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[1]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))
if str(HERE / "spike5") not in sys.path:
    sys.path.insert(0, str(HERE / "spike5"))

import make_shard  # noqa: E402

CLANG = shutil.which("clang")


@unittest.skipUnless(CLANG is not None, "clang not available")
class Spike5FixtureTests(unittest.TestCase):
    def test_shard_runtime_driver_matches_interpreter(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            work = Path(td)
            (work / "shard.c").write_text(make_shard.shard_source())
            for name in ("qs_runtime.h", "qs_runtime.c", "driver.c"):
                shutil.copy(HERE / "spike5" / name, work / name)
            exe = work / "spike5_app"
            subprocess.run(
                [
                    CLANG,
                    "-O2",
                    "-ffp-contract=off",
                    "-fno-fast-math",
                    str(work / "shard.c"),
                    str(work / "qs_runtime.c"),
                    str(work / "driver.c"),
                    "-o",
                    str(exe),
                ],
                check=True,
            )
            out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.strip()
        self.assertEqual(out, make_shard.expected_line())


if __name__ == "__main__":
    unittest.main()
