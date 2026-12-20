#!/usr/bin/env python3
"""Quarkstar clean-room leak scanner (Phase 0, NA-02).

Rejects game IP, extracted assets, compiled binaries, generated lift output,
and other disallowed artifacts in a repository tree, index, history, or
release archive/directory. See AGENTS.md §0 (Rule Zero) and §5.4.

Usage:
    python3 scripts/check_clean_room.py                 # working tree + untracked
    python3 scripts/check_clean_room.py --staged        # git index (pre-commit)
    python3 scripts/check_clean_room.py --history       # all reachable git blobs
    python3 scripts/check_clean_room.py --release PATH  # directory or zip archive
"""

from __future__ import annotations

import argparse
import os
import re
import stat
import subprocess
import sys
import zipfile
from dataclasses import dataclass
from pathlib import Path, PurePosixPath

DEFAULT_MAX_BYTES = 1024 * 1024  # 1 MiB cap for tracked/package files

# Narrow, reviewed exception for original Quarkstar brand/README raster assets.
# Only files under assets/readme/brand/ may be raster images; their magic must
# match the extension and they have a separate cap. See docs/dev/CLEAN_ROOM.md.
BRAND_ASSET_PREFIX = "assets/readme/brand/"
BRAND_RASTER_EXTENSIONS = frozenset({".png", ".jpg", ".jpeg", ".webp"})
BRAND_MAX_BYTES = 2 * 1024 * 1024

ALLOWED_EXTENSIONS = frozenset(
    {
        # Original source code
        ".c", ".h", ".cc", ".cpp", ".cxx", ".hpp", ".hh", ".hxx",
        ".m", ".mm",
        # Tooling / build / scripts
        ".rs", ".py", ".pyi", ".java", ".js", ".jsx", ".mjs", ".cjs",
        ".ts", ".tsx", ".css", ".html", ".htm", ".toml", ".cmake",
        ".sh", ".bash", ".zsh", ".fish", ".bat", ".cmd", ".ps1",
        # Original documentation / config / synthetic text fixtures
        ".md", ".txt", ".rst", ".adoc", ".tex",
        ".json", ".json5", ".yaml", ".yml", ".xml",
        ".ini", ".cfg", ".conf", ".sql", ".proto", ".lock", ".diff",
        ".patch", ".glsl", ".vert", ".frag", ".comp", ".wgsl",
        ".plist", ".svg",
    }
)

SPECIAL_BASENAMES = frozenset(
    {
        "license", "licence", "notice", "authors", "readme", "makefile",
        "dockerfile", ".gitignore", ".gitattributes", ".gitmodules",
        ".editorconfig", ".dockerignore", ".clang-format", ".clang-tidy",
        ".gitkeep", "pre-commit",
    }
)

# Directory names that must never appear in tracked/release paths.
PROHIBITED_DIR_NAMES = frozenset(
    {
        "local_inputs", "local_run", "build", "out", "dist", "target",
        "node_modules", "generated", "shards", "captures", "golden",
        "payload", "sc_info", ".git", ".svn", ".hg", "cmakefiles",
        "deriveddata", "__pycache__", ".cache", ".idea", ".vscode",
    }
)

# Directory segment shapes that indicate bundles/cache/project dumps.
PROHIBITED_SEGMENT_PATTERNS = (
    re.compile(r"^cmake-build-.*$", re.IGNORECASE),
    re.compile(r"\.rep$", re.IGNORECASE),
    re.compile(r"\.app$", re.IGNORECASE),
    re.compile(r"\.appex$", re.IGNORECASE),
    re.compile(r"\.xcodeproj$", re.IGNORECASE),
    re.compile(r"\.xcworkspace$", re.IGNORECASE),
    re.compile(r"\.dsym$", re.IGNORECASE),
    re.compile(r"\.ghidra$", re.IGNORECASE),
)

# File suffixes that are always disallowed, even if a matching extension
# might otherwise look textual.
PROHIBITED_SUFFIXES = frozenset(
    {
        ".g4", ".ipa", ".ipsw", ".apk", ".app", ".appex",
        ".gpr", ".gpr.lock", ".rep", ".gzf",
        ".dylib", ".so", ".dll", ".exe", ".o", ".obj", ".a", ".lib",
        ".pdb", ".idb", ".ilk", ".exp", ".class", ".jar", ".pyc", ".pyo",
        ".bin", ".dat", ".pak", ".pvr", ".ktx", ".ktx2", ".astc",
        ".gif", ".bmp", ".tga", ".tiff",
        ".wav", ".mp3", ".ogg", ".flac", ".aac", ".m4a", ".mp4", ".mov",
        ".avi", ".mkv", ".ttf", ".otf", ".woff", ".woff2",
        ".db", ".sqlite", ".sqlite3", ".log", ".gch", ".pch", ".pcm",
        ".dSYM", ".nib", ".storyboardc", ".car", ".swf", ".wasm",
        ".zip", ".tar", ".tgz", ".gz", ".7z", ".rar", ".bz2", ".xz",
        ".lz4", ".zst",
    }
)

PROHIBITED_FILENAME_PATTERNS = (
    re.compile(r"^qs_fn_[0-9a-fA-F]+\.(c|h)$"),
    re.compile(r"\.(gen|generated)\.(c|cc|cpp|h|hh|hpp)$", re.IGNORECASE),
    re.compile(r"^.*\.so\.\d+(\.\d+)*$", re.IGNORECASE),
)

# Magic bytes that identify binary/container formats even if renamed.
MAGIC_SIGNATURES = (
    (b"\xfe\xed\xfa\xce", "Mach-O 32-bit magic"),
    (b"\xce\xfa\xed\xfe", "Mach-O 32-bit little-endian magic"),
    (b"\xfe\xed\xfa\xcf", "Mach-O 64-bit magic"),
    (b"\xcf\xfa\xed\xfe", "Mach-O 64-bit little-endian magic"),
    (b"\xca\xfe\xba\xbe", "Mach-O fat / Java class magic"),
    (b"\xbe\xba\xfe\xca", "Mach-O fat magic"),
    (b"\x7fELF", "ELF executable magic"),
    (b"PK\x03\x04", "ZIP archive/container magic"),
    (b"PK\x05\x06", "ZIP archive/container magic"),
    (b"PK\x07\x08", "ZIP archive/container magic"),
    (b"\x89PNG\r\n\x1a\n", "PNG image magic"),
    (b"\xff\xd8\xff", "JPEG image magic"),
    (b"GIF87a", "GIF image magic"),
    (b"GIF89a", "GIF image magic"),
    (b"%PDF-", "PDF magic"),
    (b"SQLite format 3\x00", "SQLite database magic"),
    (b"\x1f\x8b", "gzip magic"),
    (b"BZh", "bzip2 magic"),
    (b"\xfd7zXZ\x00", "xz magic"),
    (b"7z\xbc\xaf\x27\x1c", "7zip magic"),
    (b"Rar!\x1a\x07", "RAR magic"),
    (b"!<arch>\n", "ar archive magic"),
    (b"OggS", "Ogg audio container magic"),
    (b"fLaC", "FLAC audio magic"),
    (b"ID3", "MP3 ID3 magic"),
    (b"RIFF", "RIFF media container magic"),
    (b"Voxarch2", "Voxarch2 game asset archive magic"),
    (b"MZ", "PE/DOS executable magic"),
)

CONTROL_CHARS_RE = re.compile(r"[\x00-\x08\x0b\x0c\x0e-\x1f\x7f]")


@dataclass(frozen=True)
class Violation:
    path: str
    rule: str
    detail: str


def is_brand_raster_path(path: str) -> bool:
    normalized = path.replace("\\", "/")
    return normalized.startswith(BRAND_ASSET_PREFIX) and PurePosixPath(normalized).suffix.lower() in BRAND_RASTER_EXTENSIONS


def _brand_magic_matches(ext: str, data: bytes) -> bool:
    if ext == ".png":
        return data.startswith(b"\x89PNG\r\n\x1a\n")
    if ext in (".jpg", ".jpeg"):
        return data.startswith(b"\xff\xd8\xff")
    if ext == ".webp":
        return len(data) >= 12 and data[:4] == b"RIFF" and data[8:12] == b"WEBP"
    return False


class Scanner:
    def __init__(self, max_bytes: int = DEFAULT_MAX_BYTES) -> None:
        if max_bytes <= 0:
            raise ValueError("max_bytes must be positive")
        self.max_bytes = max_bytes
        self.checked = 0
        self.violations: list[Violation] = []

    def max_bytes_for(self, path: str) -> int:
        return BRAND_MAX_BYTES if is_brand_raster_path(path) else self.max_bytes

    def fail(self, path: str, rule: str, detail: str) -> None:
        self.violations.append(Violation(path, rule, detail))

    # ---- path policy -------------------------------------------------
    def check_path(self, path: str) -> bool:
        """Return True when path passes path policy."""
        ok = True
        normalized = path.replace("\\", "/")
        if not normalized:
            self.fail(path, "path", "empty path")
            return False
        if normalized.startswith("/") or re.match(r"^[A-Za-z]:/", normalized):
            self.fail(path, "path", "absolute path is not allowed")
            ok = False
        parts = [p for p in PurePosixPath(normalized).parts if p not in ("", ".")]
        if any(p == ".." for p in parts):
            self.fail(path, "path", "parent traversal is not allowed")
            ok = False

        for segment in parts:
            seg_lower = segment.lower()
            if seg_lower in PROHIBITED_DIR_NAMES:
                self.fail(path, "generated-path", f"prohibited path segment '{segment}'")
                ok = False
            if any(rx.search(segment) for rx in PROHIBITED_SEGMENT_PATTERNS):
                self.fail(path, "generated-path", f"prohibited bundle/cache segment '{segment}'")
                ok = False

        if parts:
            name = parts[-1]
            name_lower = name.lower()
            brand_raster = is_brand_raster_path(normalized)
            ext = PurePosixPath(name).suffix.lower()
            for suffix in PROHIBITED_SUFFIXES:
                if name_lower.endswith(suffix.lower()):
                    self.fail(path, "prohibited-type", f"prohibited suffix '{suffix}'")
                    ok = False
                    break
            if any(rx.search(name) for rx in PROHIBITED_FILENAME_PATTERNS):
                self.fail(path, "generated-filename", "generated lift/object filename pattern")
                ok = False

            if ok:
                if not ext:
                    if name_lower not in SPECIAL_BASENAMES:
                        self.fail(path, "extension", "extensionless file not in allowlist")
                        ok = False
                elif ext in BRAND_RASTER_EXTENSIONS and not brand_raster:
                    self.fail(path, "prohibited-type", f"raster image '{ext}' is only allowed under {BRAND_ASSET_PREFIX}")
                    ok = False
                elif ext not in ALLOWED_EXTENSIONS and not brand_raster:
                    self.fail(path, "extension", f"extension '{ext}' not in allowlist")
                    ok = False
        return ok

    # ---- content policy ----------------------------------------------
    def check_bytes(self, path: str, data: bytes) -> None:
        limit = self.max_bytes_for(path)
        if len(data) > limit:
            self.fail(path, "size-cap", f"{len(data)} bytes exceeds {limit}")
            return

        if is_brand_raster_path(path):
            ext = PurePosixPath(path).suffix.lower()
            if not _brand_magic_matches(ext, data):
                self.fail(path, "brand-magic", f"content does not match brand raster extension '{ext}'")
            return

        for magic, label in MAGIC_SIGNATURES:
            if data.startswith(magic):
                self.fail(path, "binary-sniff", f"{label} detected")
                return
        if len(data) >= 8 and data[4:8] == b"ftyp":
            self.fail(path, "binary-sniff", "MP4/ISO BMFF container magic detected")
            return
        if b"\x00" in data:
            self.fail(path, "binary-sniff", "NUL byte detected in text file")
            return
        try:
            text = data.decode("utf-8-sig")
        except UnicodeDecodeError as exc:
            self.fail(path, "binary-sniff", f"not valid UTF-8 ({exc.reason})")
            return
        if CONTROL_CHARS_RE.search(text):
            self.fail(path, "binary-sniff", "non-text control character detected")
            return

    def scan_file_on_disk(self, path: Path, rel_path: str) -> None:
        self.checked += 1
        try:
            st = os.lstat(path)
        except OSError as exc:
            self.fail(rel_path, "io", f"cannot stat: {exc.strerror}")
            return
        if stat.S_ISLNK(st.st_mode):
            self.fail(rel_path, "symlink", "symlink is not allowed")
            return
        if not stat.S_ISREG(st.st_mode):
            self.fail(rel_path, "type", "not a regular file")
            return
        if st.st_size > self.max_bytes_for(rel_path):
            self.fail(rel_path, "size-cap", f"{st.st_size} bytes exceeds {self.max_bytes_for(rel_path)}")
            return
        try:
            data = path.read_bytes()
        except OSError as exc:
            self.fail(rel_path, "io", f"cannot read: {exc.strerror}")
            return
        self.check_bytes(rel_path, data)

    def scan_path_and_file(self, path: Path, rel_path: str) -> None:
        if not self.check_path(rel_path):
            return
        self.scan_file_on_disk(path, rel_path)


# ---- git helpers ------------------------------------------------------

def git(root: Path, *args: str, input_bytes: bytes | None = None) -> subprocess.CompletedProcess[bytes]:
    return subprocess.run(
        ["git", *args],
        cwd=root,
        input=input_bytes,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )


def find_repo_root(cwd: Path) -> Path:
    proc = git(cwd, "rev-parse", "--show-toplevel")
    if proc.returncode != 0:
        msg = proc.stderr.decode("utf-8", "replace").strip()
        raise RuntimeError(f"not a git repository: {msg}")
    return Path(proc.stdout.decode("utf-8", "surrogateescape").strip())


def scan_worktree(scanner: Scanner, root: Path) -> None:
    proc = git(root, "ls-files", "--cached", "--others", "--exclude-standard", "-z")
    if proc.returncode != 0:
        raise RuntimeError(proc.stderr.decode("utf-8", "replace").strip())
    seen: set[str] = set()
    for raw in proc.stdout.split(b"\0"):
        if not raw:
            continue
        rel = os.fsdecode(raw)
        if rel in seen:
            continue
        seen.add(rel)
        full = root / rel
        if not os.path.lexists(full):
            continue
        scanner.scan_path_and_file(full, rel)


def scan_staged(scanner: Scanner, root: Path) -> None:
    proc = git(root, "ls-files", "--stage", "-z")
    if proc.returncode != 0:
        raise RuntimeError(proc.stderr.decode("utf-8", "replace").strip())
    seen: set[tuple[str, str]] = set()
    for raw in proc.stdout.split(b"\0"):
        if not raw:
            continue
        try:
            meta_b, path_b = raw.split(b"\t", 1)
        except ValueError:
            continue
        meta = meta_b.decode("ascii", "replace").split()
        if len(meta) < 3:
            continue
        mode, sha, stage = meta[0], meta[1], meta[2]
        del stage
        rel = os.fsdecode(path_b)
        if (sha, rel) in seen:
            continue
        seen.add((sha, rel))
        if mode == "120000":
            scanner.fail(rel, "symlink", "staged symlink is not allowed")
            continue
        if mode == "160000":
            scanner.fail(rel, "submodule", "gitlink/submodule is not allowed")
            continue
        if not scanner.check_path(rel):
            continue
        size_proc = git(root, "cat-file", "-s", sha)
        if size_proc.returncode != 0:
            scanner.fail(rel, "io", "cannot read staged blob size")
            continue
        try:
            size = int(size_proc.stdout.strip())
        except ValueError:
            scanner.fail(rel, "io", "invalid staged blob size")
            continue
        if size > scanner.max_bytes_for(rel):
            scanner.fail(rel, "size-cap", f"{size} bytes exceeds {scanner.max_bytes_for(rel)}")
            continue
        blob_proc = git(root, "cat-file", "blob", sha)
        if blob_proc.returncode != 0:
            scanner.fail(rel, "io", "cannot read staged blob")
            continue
        scanner.checked += 1
        scanner.check_bytes(rel, blob_proc.stdout)


def scan_history(scanner: Scanner, root: Path) -> None:
    proc = git(root, "-c", "core.quotePath=false", "rev-list", "--objects", "--all")
    if proc.returncode != 0:
        stderr = proc.stderr.decode("utf-8", "replace").lower()
        if "does not have any commits" in stderr or "unknown revision" in stderr:
            return
        raise RuntimeError(proc.stderr.decode("utf-8", "replace").strip())

    entries: list[tuple[str, str]] = []
    for line in proc.stdout.decode("utf-8", "surrogateescape").splitlines():
        if not line.strip():
            continue
        parts = line.split(" ", 1)
        if len(parts) != 2:
            continue  # e.g. commit/tree object without a path
        sha, rel = parts[0].strip(), parts[1]
        entries.append((sha, rel))

    if not entries:
        return

    unique_shas = list(dict.fromkeys(sha for sha, _ in entries))
    batch = git(
        root,
        "cat-file",
        "--batch-check=%(objectname) %(objecttype) %(objectsize)",
        input_bytes=("\n".join(unique_shas) + "\n").encode("ascii"),
    )
    if batch.returncode != 0:
        raise RuntimeError(batch.stderr.decode("utf-8", "replace").strip())
    object_info: dict[str, tuple[str, int]] = {}
    for line in batch.stdout.decode("ascii", "replace").splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in ("blob",):
            object_info[parts[0]] = (parts[1], int(parts[2]))

    seen_blobs: set[tuple[str, str]] = set()
    for sha, rel in entries:
        info = object_info.get(sha)
        if info is None:
            continue  # commit, tree, or non-blob
        if (sha, rel) in seen_blobs:
            continue
        seen_blobs.add((sha, rel))
        if not scanner.check_path(rel):
            continue
        size = info[1]
        if size > scanner.max_bytes_for(rel):
            scanner.fail(rel, "size-cap", f"{size} bytes exceeds {scanner.max_bytes_for(rel)}")
            continue
        blob_proc = git(root, "cat-file", "blob", sha)
        if blob_proc.returncode != 0:
            scanner.fail(rel, "io", "cannot read historical blob")
            continue
        scanner.checked += 1
        scanner.check_bytes(rel, blob_proc.stdout)


def scan_zip_release(scanner: Scanner, archive: Path) -> None:
    try:
        with zipfile.ZipFile(archive) as zf:
            for info in zf.infolist():
                if info.is_dir():
                    continue
                rel = info.filename.replace("\\", "/")
                mode = (info.external_attr >> 16) & 0o170000
                if mode == stat.S_IFLNK:
                    scanner.checked += 1
                    scanner.fail(rel, "symlink", "symlink in archive is not allowed")
                    continue
                if not scanner.check_path(rel):
                    continue
                if info.file_size > scanner.max_bytes_for(rel):
                    scanner.fail(rel, "size-cap", f"{info.file_size} bytes exceeds {scanner.max_bytes_for(rel)}")
                    continue
                with zf.open(info) as member:
                    data = member.read(scanner.max_bytes_for(rel) + 1)
                scanner.checked += 1
                scanner.check_bytes(rel, data)
    except zipfile.BadZipFile as exc:
        raise RuntimeError(f"invalid zip archive: {exc}") from exc


def scan_release(scanner: Scanner, path: Path) -> None:
    if path.is_dir():
        for dirpath, dirnames, filenames in os.walk(path, followlinks=False):
            dirnames.sort()
            filenames.sort()
            base = Path(dirpath)
            for name in list(dirnames):
                full = base / name
                if full.is_symlink():
                    rel = full.relative_to(path).as_posix()
                    scanner.checked += 1
                    scanner.fail(rel, "symlink", "symlink directory is not allowed")
                    dirnames.remove(name)
            for name in filenames:
                full = base / name
                rel = full.relative_to(path).as_posix()
                scanner.scan_path_and_file(full, rel)
    elif path.is_file():
        if zipfile.is_zipfile(path):
            scan_zip_release(scanner, path)
        else:
            scanner.scan_path_and_file(path, path.name)
    else:
        raise RuntimeError(f"release path not found: {path}")


def run_git_modes(root: Path, scanner: Scanner, names: list[str]) -> None:
    for label in names:
        if label == "worktree":
            scan_worktree(scanner, root)
        elif label == "staged":
            scan_staged(scanner, root)
        elif label == "history":
            scan_history(scanner, root)
        else:
            raise ValueError(label)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Quarkstar clean-room leak scanner")
    parser.add_argument("--staged", action="store_true", help="scan git index blobs")
    parser.add_argument("--history", action="store_true", help="scan all reachable git blobs")
    parser.add_argument("--release", metavar="PATH", help="scan a release directory or zip archive")
    parser.add_argument("--worktree", action="store_true", help="scan tracked and untracked working-tree files")
    parser.add_argument("--max-bytes", type=int, default=DEFAULT_MAX_BYTES, help="per-file size cap")
    args = parser.parse_args(argv)

    scanner = Scanner(max_bytes=args.max_bytes)
    repo_root: Path | None = None
    modes_used: list[str] = []
    try:
        if args.worktree or args.staged or args.history or not args.release:
            repo_root = find_repo_root(Path.cwd())
        selected_git_modes: list[str] = []
        if args.worktree:
            selected_git_modes.append("worktree")
        if args.staged:
            selected_git_modes.append("staged")
        if args.history:
            selected_git_modes.append("history")
        if not args.worktree and not args.staged and not args.history and not args.release:
            selected_git_modes.append("worktree")
        if selected_git_modes and repo_root is not None:
            run_git_modes(repo_root, scanner, selected_git_modes)
            modes_used.extend(selected_git_modes)
        if args.release:
            scan_release(scanner, Path(args.release).resolve())
            modes_used.append("release")
    except (RuntimeError, ValueError) as exc:
        print(f"check_clean_room: ERROR: {exc}", file=sys.stderr)
        return 2

    label = "+".join(modes_used)
    print(
        f"check_clean_room: {label}: checked {scanner.checked} file(s); "
        f"{len(scanner.violations)} violation(s)"
    )
    for violation in scanner.violations:
        print(f"  FAIL {violation.path}: [{violation.rule}] {violation.detail}")
    return 1 if scanner.violations else 0


if __name__ == "__main__":
    sys.exit(main())
