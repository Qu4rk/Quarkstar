"""Synthetic self-tests for scripts/check_clean_room.py (Rule Zero / NA-02).

Uses only hand-built synthetic files in temporary directories. No game data.
"""

from __future__ import annotations

import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
SCANNER = REPO_ROOT / "scripts" / "check_clean_room.py"


def run_scanner(cwd: Path, *args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(SCANNER), *args],
        cwd=cwd,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )


def git(cwd: Path, *args: str) -> None:
    subprocess.run(
        [
            "git",
            "-c",
            "user.name=Synthetic Test",
            "-c",
            "user.email=test@example.invalid",
            *args,
        ],
        cwd=cwd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
    )


class CleanRoomScannerTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory(prefix="qs-cleanroom-test-")
        self.root = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def init_repo(self) -> None:
        git(self.root, "init", "-q", "-b", "main")

    # -- clean path ----------------------------------------------------
    def test_clean_worktree_passes(self) -> None:
        self.init_repo()
        (self.root / "src").mkdir()
        (self.root / "src" / "hello.py").write_text("print('synthetic')\n", encoding="utf-8")
        (self.root / "NOTES.md").write_text("# Synthetic notes\n", encoding="utf-8")
        (self.root / "LICENSE").write_text("Synthetic license text\n", encoding="utf-8")
        proc = run_scanner(self.root)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("0 violation(s)", proc.stdout)

    # -- staged binary / generated content ----------------------------
    def test_staged_binary_fails(self) -> None:
        self.init_repo()
        binary = self.root / "notes.txt"
        binary.write_bytes(b"\xfe\xed\xfa\xce" + b"\x00" * 32)  # synthetic Mach-O-like magic
        git(self.root, "add", "notes.txt")
        # Working tree content is irrelevant; staged index blob must be checked.
        binary.write_text("clean working tree text\n", encoding="utf-8")
        proc = run_scanner(self.root, "--staged")
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn("notes.txt", proc.stdout)
        self.assertIn("binary-sniff", proc.stdout)

    def test_staged_large_and_generated_paths_fail(self) -> None:
        self.init_repo()
        (self.root / "build").mkdir()
        (self.root / "build" / "gen.c").write_text("int synthetic(void) { return 0; }\n", encoding="utf-8")
        (self.root / "big.txt").write_text("A" * 300 + "\n", encoding="utf-8")
        git(self.root, "add", "build/gen.c", "big.txt")
        proc = run_scanner(self.root, "--staged", "--max-bytes", "128")
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn("build/gen.c", proc.stdout)
        self.assertIn("generated-path", proc.stdout)
        self.assertIn("big.txt", proc.stdout)
        self.assertIn("size-cap", proc.stdout)

    def test_renamed_binary_magic_in_allowed_extension_fails(self) -> None:
        self.init_repo()
        (self.root / "renamed.md").write_bytes(b"PK\x03\x04" + b"synthetic zip bytes")
        (self.root / "archive.txt").write_bytes(b"Voxarch2" + b"\x00\x00\x00\x02")
        proc = run_scanner(self.root)
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn("renamed.md", proc.stdout)
        self.assertIn("ZIP archive/container magic", proc.stdout)
        self.assertIn("archive.txt", proc.stdout)
        self.assertIn("Voxarch2 game asset archive magic", proc.stdout)

    def test_disallowed_extension_and_game_path_fail(self) -> None:
        self.init_repo()
        (self.root / "fake.g4").write_text("synthetic\n", encoding="utf-8")
        (self.root / "Payload").mkdir()
        (self.root / "Payload" / "app.txt").write_text("synthetic\n", encoding="utf-8")
        proc = run_scanner(self.root)
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn("fake.g4", proc.stdout)
        self.assertIn("Payload/app.txt", proc.stdout)

    # -- release directory / archive -----------------------------------
    def test_release_directory_and_zip(self) -> None:
        rel_dir = self.root / "release-dir"
        (rel_dir / "docs").mkdir(parents=True)
        (rel_dir / "docs" / "readme.md").write_text("# Synthetic release\n", encoding="utf-8")
        proc = run_scanner(self.root, "--release", str(rel_dir))
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

        clean_zip = self.root / "clean.zip"
        with zipfile.ZipFile(clean_zip, "w") as zf:
            zf.writestr("docs/readme.md", "# Synthetic release\n")
        proc = run_scanner(self.root, "--release", str(clean_zip))
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

        bad_zip = self.root / "bad.zip"
        with zipfile.ZipFile(bad_zip, "w") as zf:
            zf.writestr("docs/readme.md", "# Synthetic release\n")
            zf.writestr("renamed.txt", b"\x7fELF" + b"\x00" * 16)
        proc = run_scanner(self.root, "--release", str(bad_zip))
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn("renamed.txt", proc.stdout)
        self.assertIn("ELF executable magic", proc.stdout)

    # -- history -------------------------------------------------------
    def test_history_detects_removed_prohibited_path(self) -> None:
        self.init_repo()
        (self.root / "docs").mkdir()
        (self.root / "docs" / "clean.md").write_text("# clean\n", encoding="utf-8")
        git(self.root, "add", "docs/clean.md")
        git(self.root, "commit", "-q", "-m", "clean commit")
        (self.root / "Payload").mkdir()
        (self.root / "Payload" / "leak.txt").write_text("synthetic leaked path\n", encoding="utf-8")
        git(self.root, "add", "Payload/leak.txt")
        git(self.root, "commit", "-q", "-m", "synthetic violation commit")
        (self.root / "Payload" / "leak.txt").unlink()
        git(self.root, "add", "-u")
        git(self.root, "commit", "-q", "-m", "remove violation")
        # Current tree is clean.
        proc = run_scanner(self.root)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        # History must still flag the reachable forbidden blob path.
        proc = run_scanner(self.root, "--history")
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn("Payload/leak.txt", proc.stdout)
        self.assertIn("generated-path", proc.stdout)

    def test_history_empty_repo_passes(self) -> None:
        self.init_repo()
        proc = run_scanner(self.root, "--history")
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("0 violation(s)", proc.stdout)


if __name__ == "__main__":
    unittest.main()
