#!/usr/bin/env python3
"""Run the CI checks locally (Phase 3, NA-10b).

Steps: CMake configure/build/CTest (host preset), Rust fmt/clippy/workspace
tests, Python unit tests, and the clean-room leak scan (worktree + index +
history). Uses synthetic fixtures only; no proprietary input is needed.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def host_preset() -> str:
    return "dev-win-x64" if os.name == "nt" else "dev-local"


def run(label: str, cmd: list[str]) -> int:
    print(f"== {label}: {' '.join(cmd)}", flush=True)
    proc = subprocess.run(cmd, cwd=ROOT, check=False)
    if proc.returncode != 0:
        print(f"FAIL {label} (exit {proc.returncode})", flush=True)
        return proc.returncode
    print(f"PASS {label}", flush=True)
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Run Quarkstar CI checks locally")
    parser.add_argument(
        "--skip-cmake", action="store_true", help="skip CMake build and CTest"
    )
    parser.add_argument(
        "--skip-rust", action="store_true", help="skip Rust fmt/clippy/test checks"
    )
    args = parser.parse_args(argv)

    if not args.skip_cmake:
        if shutil.which("cmake") is None:
            print("FAIL cmake: cmake not found", flush=True)
            return 1
        preset = host_preset()
        cmake_steps = [
            ("cmake configure", ["cmake", "--preset", preset]),
            ("cmake build", ["cmake", "--build", "--preset", preset]),
            ("ctest", ["ctest", "--preset", preset, "--output-on-failure"]),
        ]
        for label, cmd in cmake_steps:
            rc = run(label, cmd)
            if rc != 0:
                return rc

    if not args.skip_rust:
        if shutil.which("cargo") is None:
            print(
                "FAIL cargo: cargo not found (install Rust stable with rustfmt and clippy)",
                flush=True,
            )
            return 1
        rust_steps = [
            ("cargo fmt", ["cargo", "fmt", "--all", "--", "--check"]),
            (
                "cargo clippy",
                [
                    "cargo",
                    "clippy",
                    "--workspace",
                    "--all-targets",
                    "--",
                    "-D",
                    "warnings",
                ],
            ),
            ("cargo test", ["cargo", "test", "--workspace", "--locked"]),
        ]
        for label, cmd in rust_steps:
            rc = run(label, cmd)
            if rc != 0:
                return rc

    python_steps = [
        (
            "python tests",
            [sys.executable, "-m", "unittest", "discover", "-s", "tests", "-v"],
        ),
        (
            "clean-room scan",
            [
                sys.executable,
                "scripts/check_clean_room.py",
                "--worktree",
                "--staged",
                "--history",
            ],
        ),
    ]
    for label, cmd in python_steps:
        rc = run(label, cmd)
        if rc != 0:
            return rc
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
