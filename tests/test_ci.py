"""Static checks for the Phase 3 CI workflow and local CI runner (NA-10b)."""

from __future__ import annotations

import json
import subprocess
import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
WORKFLOW = REPO_ROOT / ".github" / "workflows" / "ci.yml"
RUNNER = REPO_ROOT / "scripts" / "run_ci.py"


class CiWorkflowTests(unittest.TestCase):
    def test_workflow_invokes_local_runner_with_history(self) -> None:
        text = WORKFLOW.read_text(encoding="utf-8")
        self.assertIn("on:", text)
        self.assertIn("pull_request:", text)
        self.assertIn("fetch-depth: 0", text)
        self.assertIn("dtolnay/rust-toolchain@stable", text)
        self.assertIn("python3 scripts/run_ci.py", text)
        self.assertNotIn("local_inputs", text)

    def test_local_runner_covers_required_checks(self) -> None:
        text = RUNNER.read_text(encoding="utf-8")
        for needle in (
            "scripts/check_clean_room.py",
            "--worktree",
            "--staged",
            "--history",
            '"unittest"',
            '"discover"',
            '"ctest"',
            '"cargo"',
            '"clippy"',
            '"--locked"',
        ):
            self.assertIn(needle, text)
        self.assertTrue((REPO_ROOT / "scripts" / "check_clean_room.py").is_file())

    def test_local_runner_help(self) -> None:
        proc = subprocess.run(
            [sys.executable, str(RUNNER), "--help"],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("--skip-cmake", proc.stdout)
        self.assertIn("--skip-rust", proc.stdout)

    def test_cmake_presets_define_host_and_windows_presets(self) -> None:
        presets = json.loads((REPO_ROOT / "CMakePresets.json").read_text(encoding="utf-8"))
        configure = {p["name"]: p for p in presets["configurePresets"]}
        self.assertEqual(
            set(configure), {"dev-local", "dev-win-x64", "release-win-x64"}
        )
        for name in ("dev-win-x64", "release-win-x64"):
            self.assertEqual(configure[name]["generator"], "Ninja")
            self.assertEqual(configure[name]["condition"]["rhs"], "Windows")
        for section in ("buildPresets", "testPresets"):
            names = set()
            for preset in presets[section]:
                self.assertIn(preset["configurePreset"], configure)
                names.add(preset["name"])
            self.assertTrue({"dev-local", "dev-win-x64"}.issubset(names))
        test_names = {p["name"] for p in presets["testPresets"]}
        self.assertIn("release-win-x64", test_names)


if __name__ == "__main__":
    unittest.main()
