"""Quarkstar Builder backend MVP: job state machine (Phase 3 scaffold).

Pipeline: verify -> analyze -> lift -> compile -> link.
Emits truthful NDJSON events, reports actionable errors, reuses completed shards
via cache keys, and supports cancellation.
"""

from __future__ import annotations

import concurrent.futures
import hashlib
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

from . import ipa, lift
from .errors import BuildError
from .events import EventStream

REPO_ROOT = Path(__file__).resolve().parents[2]
RUNTIME_SOURCES = [
    REPO_ROOT / "runtime" / "c" / "qs_runtime.c",
    REPO_ROOT / "runtime" / "c" / "qs_runtime_neon.c",
    REPO_ROOT / "runtime" / "c" / "qs_crash.c",
    REPO_ROOT / "runtime" / "c" / "qs_loader.c",
    REPO_ROOT / "runtime" / "c" / "qs_sjlj.c",
    REPO_ROOT / "runtime" / "c" / "qs_heap.c",
    REPO_ROOT / "runtime" / "c" / "qs_objc.c",
    REPO_ROOT / "runtime" / "c" / "qs_objc_bridge.c",
    REPO_ROOT / "runtime" / "c" / "qs_cxx.c",
    REPO_ROOT / "runtime" / "c" / "qs_vfs.c",
    REPO_ROOT / "runtime" / "c" / "qs_foundation.c",
    REPO_ROOT / "runtime" / "c" / "qs_libc.c",
    REPO_ROOT / "runtime" / "c" / "qs_libc_extra.c",
    REPO_ROOT / "runtime" / "c" / "qs_platform_extra.c",
    REPO_ROOT / "runtime" / "c" / "qs_threads.c",
    REPO_ROOT / "runtime" / "c" / "qs_gcd.c",
    REPO_ROOT / "runtime" / "c" / "qs_services.c",
    REPO_ROOT / "runtime" / "c" / "qs_gles.c",
    REPO_ROOT / "runtime" / "c" / "qs_gles_real.c",
    REPO_ROOT / "runtime" / "c" / "qs_texture_cache.c",
    REPO_ROOT / "runtime" / "c" / "qs_angle.c",
    REPO_ROOT / "runtime" / "c" / "qs_hooks.c",
    REPO_ROOT / "runtime" / "c" / "qs_glsl.c",
    REPO_ROOT / "runtime" / "c" / "qs_softgles.c",
    REPO_ROOT / "runtime" / "c" / "qs_audio.c",
    REPO_ROOT / "runtime" / "c" / "qs_audio_device.c",
    REPO_ROOT / "runtime" / "c" / "qs_wasapi.c",
    REPO_ROOT / "runtime" / "c" / "qs_texture.c",
    REPO_ROOT / "runtime" / "c" / "qs_shader.c",
    REPO_ROOT / "runtime" / "c" / "qs_save.c",
    REPO_ROOT / "runtime" / "c" / "qs_adapt.c",
    REPO_ROOT / "runtime" / "c" / "qs_input.c",
    REPO_ROOT / "runtime" / "c" / "qs_mixer.c",
    REPO_ROOT / "runtime" / "c" / "qs_video.c",
    REPO_ROOT / "runtime" / "c" / "qs_media.c",
    REPO_ROOT / "runtime" / "c" / "qs_media_backend.c",
    REPO_ROOT / "runtime" / "c" / "qs_media_win.c",
    REPO_ROOT / "runtime" / "c" / "qs_exec.c",
    REPO_ROOT / "runtime" / "c" / "qs_host.c",
    REPO_ROOT / "runtime" / "c" / "qs_host_sdl.c",
]
RUNTIME_HEADERS = [
    REPO_ROOT / "runtime" / "c" / "qs_runtime.h",
    REPO_ROOT / "runtime" / "c" / "qs_crash.h",
    REPO_ROOT / "runtime" / "c" / "qs_loader.h",
    REPO_ROOT / "runtime" / "c" / "qs_sjlj.h",
    REPO_ROOT / "runtime" / "c" / "qs_heap.h",
    REPO_ROOT / "runtime" / "c" / "qs_objc.h",
    REPO_ROOT / "runtime" / "c" / "qs_objc_bridge.h",
    REPO_ROOT / "runtime" / "c" / "qs_cxx.h",
    REPO_ROOT / "runtime" / "c" / "qs_vfs.h",
    REPO_ROOT / "runtime" / "c" / "qs_foundation.h",
    REPO_ROOT / "runtime" / "c" / "qs_libc.h",
    REPO_ROOT / "runtime" / "c" / "qs_platform_extra.h",
    REPO_ROOT / "runtime" / "c" / "qs_threads.h",
    REPO_ROOT / "runtime" / "c" / "qs_gcd.h",
    REPO_ROOT / "runtime" / "c" / "qs_services.h",
    REPO_ROOT / "runtime" / "c" / "qs_gles.h",
    REPO_ROOT / "runtime" / "c" / "qs_gles_real.h",
    REPO_ROOT / "runtime" / "c" / "qs_texture_cache.h",
    REPO_ROOT / "runtime" / "c" / "qs_angle.h",
    REPO_ROOT / "runtime" / "c" / "qs_hooks.h",
    REPO_ROOT / "runtime" / "c" / "qs_glsl.h",
    REPO_ROOT / "runtime" / "c" / "qs_softgles.h",
    REPO_ROOT / "runtime" / "c" / "qs_audio.h",
    REPO_ROOT / "runtime" / "c" / "qs_audio_device.h",
    REPO_ROOT / "runtime" / "c" / "qs_wasapi.h",
    REPO_ROOT / "runtime" / "c" / "qs_texture.h",
    REPO_ROOT / "runtime" / "c" / "qs_shader.h",
    REPO_ROOT / "runtime" / "c" / "qs_save.h",
    REPO_ROOT / "runtime" / "c" / "qs_adapt.h",
    REPO_ROOT / "runtime" / "c" / "qs_input.h",
    REPO_ROOT / "runtime" / "c" / "qs_mixer.h",
    REPO_ROOT / "runtime" / "c" / "qs_video.h",
    REPO_ROOT / "runtime" / "c" / "qs_media.h",
    REPO_ROOT / "runtime" / "c" / "qs_media_backend.h",
    REPO_ROOT / "runtime" / "c" / "qs_media_win.h",
    REPO_ROOT / "runtime" / "c" / "qs_exec.h",
    REPO_ROOT / "runtime" / "c" / "qs_host.h",
    REPO_ROOT / "runtime" / "c" / "qs_host_sdl.h",
]
CFLAGS = [
    "-std=c11",
    "-O2",
    "-ffp-contract=off",
    "-fno-fast-math",
    "-Wall",
    "-Wextra",
    "-Werror",
    "-Wno-unused-label",
    "-pthread",
]
RUNTIME_CFLAGS = [
    "-std=c11",
    "-O2",
    "-ffp-contract=off",
    "-fno-fast-math",
    "-Wall",
    "-Wextra",
    "-Wpedantic",
    "-Werror",
    "-pthread",
]
INCLUDE_FLAG = "-I" + str(REPO_ROOT / "runtime" / "c")
EXE_NAME = "QuarkstarFixture.exe" if os.name == "nt" else "QuarkstarFixture"
LARGE_SHARD_SOURCE_BYTES = 1024 * 1024


def compile_flags_for_source(source: str) -> list[str]:
    """Use -O2 for ordinary shards and -O0 for very large generated shards.

    Huge lifted functions make the optimizer superlinear; -O0 keeps the
    strict-FP lowering and the cache key deterministic while compiling in
    seconds instead of many minutes.
    """
    flags = list(CFLAGS)
    if len(source.encode("utf-8")) >= LARGE_SHARD_SOURCE_BYTES:
        flags[flags.index("-O2")] = "-O0"
    return flags


def find_compiler(explicit: str | None = None) -> str | None:
    if explicit:
        return explicit
    env = os.environ.get("QS_CC")
    if env:
        return env
    for name in ("clang", "cc", "gcc"):
        found = shutil.which(name)
        if found:
            return found
    return None


class BuildJob:
    def __init__(
        self,
        ipa_path: Path,
        workspace: Path,
        registry: dict,
        *,
        vectors_path: Path | None = None,
        shard_size: int = lift.DEFAULT_SHARD_SIZE,
        compiler: str | None = None,
        cancel=None,
        max_workers: int | None = None,
        free_bytes: int | None = None,
        analyze_only: bool = False,
    ) -> None:
        self.ipa_path = Path(ipa_path)
        self.workspace = Path(workspace)
        self.registry = registry
        self.vectors_path = Path(vectors_path) if vectors_path else None
        self.shard_size = shard_size
        self.compiler = find_compiler(compiler)
        self.cancel = cancel or (lambda: False)
        self.max_workers = max_workers or min(4, os.cpu_count() or 1)
        self.free_bytes = free_bytes
        self.analyze_only = analyze_only
        self.events: EventStream | None = None
        self.stage = "init"
        self.instance_dir: Path | None = None
        self.info: dict = {}
        self.manifest: dict = {}
        self.vectors: list[dict] = []
        self.state: dict = {}
        self.result: dict = {}

    # ---- plumbing -----------------------------------------------------
    def _check_cancel(self) -> None:
        if self.cancel():
            raise BuildError("E_CANCELLED")

    def _begin(self, stage: str) -> None:
        self.stage = stage
        self._check_cancel()
        self.events.emit(stage, "stage.start")

    def _run_cmd(self, args: list[str], code: str) -> subprocess.CompletedProcess:
        proc = subprocess.run(
            args, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False
        )
        if proc.returncode != 0:
            raise BuildError(
                code,
                diagnostics=f"cmd: {' '.join(args)}\n{(proc.stderr or proc.stdout)[-2000:]}",
            )
        return proc

    def _save_state(self) -> None:
        path = self.instance_dir / "state.json"
        path.write_text(json.dumps(self.state, indent=2, sort_keys=True), encoding="utf-8")

    def _load_state(self) -> dict:
        path = self.instance_dir / "state.json"
        if path.is_file():
            try:
                return json.loads(path.read_text(encoding="utf-8"))
            except json.JSONDecodeError:
                pass
        return {}

    # ---- stages -------------------------------------------------------
    def run(self) -> dict:
        self.workspace.mkdir(parents=True, exist_ok=True)
        self.events = EventStream(self.workspace / "logs" / "build.ndjson")
        try:
            self._verify()
            self._analyze()
            if self.analyze_only:
                self.result = {
                    "fingerprint": self.info["fingerprint"],
                    "instance_dir": str(self.instance_dir),
                    "manifest": str(self.instance_dir / "manifest.json"),
                    "functions": len(self.manifest["functions"]),
                    "text_va": self.manifest["text_va"],
                    "events": str(self.events.path),
                    "analyze_only": True,
                }
                self.events.emit(
                    "done",
                    "job.done",
                    fingerprint=self.info["fingerprint"],
                    functions=len(self.manifest["functions"]),
                    analyze_only=True,
                )
                return self.result
            self._lift()
            self._compile()
            self._link()
            self.events.emit(
                "done",
                "job.done",
                exe=self.result["exe"],
                fingerprint=self.info["fingerprint"],
            )
            return self.result
        except BuildError as exc:
            self.events.emit(
                self.stage,
                "job.error",
                code=exc.code,
                title=exc.title,
                cause=exc.cause,
                remedy=exc.remedy,
            )
            raise
        finally:
            self.events.close()

    def _verify(self) -> None:
        self._begin("verify")
        self._check_cancel()
        self.info = ipa.validate_ipa(
            self.ipa_path,
            self.registry,
            work_dir=self.workspace,
            free_bytes=self.free_bytes,
        )
        self.instance_dir = self.workspace / "instances" / self.info["fingerprint"]
        for sub in ("original", "code", "obj", "bin", "logs"):
            (self.instance_dir / sub).mkdir(parents=True, exist_ok=True)
        self.state = self._load_state()
        self._check_cancel()
        self.events.emit(
            "verify",
            "stage.done",
            fingerprint=self.info["fingerprint"],
            executable_sha256=self.info["executable_sha256"],
            bundle_id=self.info["bundle_id"],
            version=self.info["version"],
        )

    def _analyze(self) -> None:
        self._begin("analyze")
        manifest_path = self.instance_dir / "manifest.json"
        reused = (
            manifest_path.is_file()
            and self.state.get("executable_sha256") == self.info["executable_sha256"]
            and self.state.get("analyzer_version") == ipa.ANALYZER_VERSION
        )
        if reused:
            self.manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        else:
            exe_path = self.instance_dir / "original" / "gangstar4.bin"
            exe_path.write_bytes(self.info.pop("executable_bytes"))
            self._check_cancel()
            try:
                analysis = ipa.analyze_executable(exe_path)
            except BuildError:
                raise
            except Exception as exc:
                raise BuildError("E_LIFT_FAILURE", diagnostics=str(exc)) from exc
            self.manifest = {
                "format": "qs-manifest/1",
                "fingerprint": self.info["fingerprint"],
                "text_va": analysis["text_va"],
                "functions": analysis["functions"],
            }
            manifest_path.write_text(
                json.dumps(self.manifest, sort_keys=True), encoding="utf-8"
            )
            self.state = {
                "fingerprint": self.info["fingerprint"],
                "executable_sha256": self.info["executable_sha256"],
                "analyzer_version": ipa.ANALYZER_VERSION,
                "shards": {},
                "complete": False,
            }
            self._save_state()
        self.info.pop("executable_bytes", None)
        self.events.emit(
            "analyze",
            "stage.done",
            functions=len(self.manifest["functions"]),
            reused=reused,
        )

    def _lift(self) -> None:
        self._begin("lift")
        if self.vectors_path is not None:
            self.vectors = json.loads(self.vectors_path.read_text(encoding="utf-8"))
        functions = self.manifest["functions"]
        shards = lift.plan_shards(functions, self.shard_size)
        shard_of = {fn["va"]: name for name, fns in shards for fn in fns}
        code_dir = self.instance_dir / "code"
        interface = self._shard_interface_key()
        completed = 0
        total = len(functions)
        self.shard_entries = []
        for name, fns in shards:
            src = lift.shard_source(name, fns)
            src_path = code_dir / f"{name}.c"
            if not src_path.is_file() or src_path.read_text(encoding="utf-8") != src:
                src_path.write_text(src, encoding="utf-8")
            flags = compile_flags_for_source(src)
            key = lift.shard_cache_key(self.info["fingerprint"], src, flags,
                                       interface)
            self.shard_entries.append((name, src_path, key, flags))
            for fn in fns:
                self._check_cancel()
                completed += 1
                self.events.emit(
                    "lift",
                    "stage.progress",
                    functions_completed=completed,
                    functions_total=total,
                    shard=name,
                    va=f"0x{fn['va']:08x}",
                )
        driver = lift.driver_source(functions, shard_of, self.vectors)
        driver_path = code_dir / "qs_dispatch.c"
        if not driver_path.is_file() or driver_path.read_text(encoding="utf-8") != driver:
            driver_path.write_text(driver, encoding="utf-8")
        driver_flags = compile_flags_for_source(driver)
        driver_key = lift.shard_cache_key(self.info["fingerprint"], driver,
                                          driver_flags,
                                          self._interface_key())
        self.shard_entries.append(("qs_dispatch", driver_path, driver_key, driver_flags))
        va_map = lift.va_map_source(functions, shard_of)
        (self.instance_dir / "code" / "va_map.tsv").write_text(va_map, encoding="utf-8")
        self.va_map_path = self.instance_dir / "code" / "va_map.tsv"
        self.events.emit(
            "lift",
            "stage.done",
            shards=len(shards),
            functions=total,
        )

    def _shard_interface_key(self) -> str:
        h = hashlib.sha256()
        h.update(lift.LIFTER_VERSION.encode("ascii") + b"\0")
        # Lifted shards only include qs_runtime.h (and standard headers).
        h.update((REPO_ROOT / "runtime" / "c" / "qs_runtime.h").read_bytes())
        return h.hexdigest()[:16]

    def _interface_key(self) -> str:
        h = hashlib.sha256()
        h.update(lift.LIFTER_VERSION.encode("ascii") + b"\0")
        for path in RUNTIME_HEADERS:
            h.update(path.read_bytes())
        return h.hexdigest()[:16]

    def _runtime_key(self) -> str:
        h = hashlib.sha256()
        h.update(lift.LIFTER_VERSION.encode("ascii") + b"\0")
        h.update(" ".join(RUNTIME_CFLAGS).encode("utf-8") + b"\0")
        for path in RUNTIME_SOURCES + RUNTIME_HEADERS:
            h.update(path.read_bytes())
        return h.hexdigest()[:16]

    def _runtime_obj_key(self, src: Path) -> str:
        h = hashlib.sha256()
        h.update(" ".join(RUNTIME_CFLAGS).encode("utf-8") + b"\0")
        h.update((self.compiler or "").encode("utf-8") + b"\0")
        for header in RUNTIME_HEADERS:
            h.update(header.read_bytes())
        h.update(src.read_bytes())
        return h.hexdigest()[:16]

    def _compile_runtime(self) -> list[str]:
        obj_dir = self.instance_dir / "obj"
        lib_path = obj_dir / "libqs_runtime.a"
        key = self._runtime_key()
        if self.state.get("runtime_key") == key and lib_path.is_file():
            return [str(lib_path)]
        if self.compiler is None:
            raise BuildError("E_COMPILER_FAILURE", diagnostics="no C compiler found")
        objs = []
        compiled_any = False
        obj_keys = self.state.setdefault("runtime_objs", {})
        for src in RUNTIME_SOURCES:
            obj = obj_dir / (src.stem + ".o")
            okey = self._runtime_obj_key(src)
            if obj_keys.get(src.stem) == okey and obj.is_file():
                objs.append(str(obj))
                continue
            self._check_cancel()
            self._run_cmd(
                [self.compiler, *RUNTIME_CFLAGS, INCLUDE_FLAG, "-c", str(src), "-o", str(obj)],
                "E_COMPILER_FAILURE",
            )
            objs.append(str(obj))
            obj_keys[src.stem] = okey
            compiled_any = True
            self._save_state()
        ar = shutil.which("ar")
        if ar is None and self.compiler is not None:
            cc_dir = Path(self.compiler).resolve().parent
            for candidate in ("llvm-ar.exe", "llvm-ar", "ar.exe", "ar"):
                if (cc_dir / candidate).is_file():
                    ar = str(cc_dir / candidate)
                    break
        if ar is not None and (not lib_path.is_file() or compiled_any):
            if lib_path.exists():
                lib_path.unlink()
            self._run_cmd([ar, "rcs", str(lib_path), *objs], "E_COMPILER_FAILURE")
        self.state["runtime_key"] = key
        self._save_state()
        return [str(lib_path)] if ar is not None and lib_path.is_file() else objs

    def _compile_one(self, name: str, src_path: Path, key: str,
                     flags: list[str]) -> tuple[str, bool]:
        obj = self.instance_dir / "obj" / f"{name}.o"
        prev = self.state.get("shards", {}).get(name, {})
        if prev.get("key") == key and obj.is_file():
            return str(obj), True
        self._check_cancel()
        if self.compiler is None:
            raise BuildError("E_COMPILER_FAILURE", diagnostics="no C compiler found")
        try:
            self._run_cmd(
                [self.compiler, *flags, INCLUDE_FLAG, "-c", str(src_path), "-o", str(obj)],
                "E_COMPILER_FAILURE",
            )
        except BuildError as exc:
            raise BuildError(
                "E_COMPILER_FAILURE", diagnostics=f"shard={name}\n{exc.diagnostics}"
            ) from exc
        return str(obj), False

    def _compile(self) -> None:
        self._begin("compile")
        runtime_inputs = self._compile_runtime()
        jobs = list(self.shard_entries)
        total = len(jobs)
        completed = 0
        compiled = 0
        reused = 0
        objects: dict[str, str] = {}
        keys = {name: key for name, _, key, _ in jobs}
        pool = concurrent.futures.ThreadPoolExecutor(max_workers=self.max_workers)
        futures = {
            pool.submit(self._compile_one, name, path, key, flags): name
            for name, path, key, flags in jobs
        }
        try:
            for fut in concurrent.futures.as_completed(futures):
                self._check_cancel()
                name = futures[fut]
                obj, cache_hit = fut.result()
                objects[name] = obj
                completed += 1
                if cache_hit:
                    reused += 1
                else:
                    compiled += 1
                    self.state.setdefault("shards", {})[name] = {
                        "key": keys[name],
                        "object": str(Path(obj).relative_to(self.instance_dir)),
                    }
                self.events.emit(
                    "compile",
                    "stage.progress",
                    jobs_completed=completed,
                    jobs_total=total,
                    shard=name,
                    cache_hit=cache_hit,
                    workers=self.max_workers,
                )
                self._save_state()
        except BaseException:
            for fut in futures:
                fut.cancel()
            pool.shutdown(wait=False, cancel_futures=True)
            raise
        else:
            pool.shutdown(wait=True)
        self._save_state()
        self.compile_objects = [objects[name] for name, _, _, _ in jobs]
        self.runtime_inputs = runtime_inputs
        self.events.emit(
            "compile",
            "stage.done",
            jobs=total,
            compiled=compiled,
            reused=reused,
            workers=self.max_workers,
        )

    def _link(self) -> None:
        self._begin("link")
        if self.compiler is None:
            raise BuildError("E_LINK_FAILURE", diagnostics="no C compiler found")
        exe = self.instance_dir / "bin" / EXE_NAME
        self._check_cancel()
        link_cmd = [self.compiler, *self.compile_objects, *self.runtime_inputs, "-o", str(exe)]
        if not sys.platform.startswith("win"):
            link_cmd.append("-pthread")
        if sys.platform.startswith("linux"):
            link_cmd.append("-lm")
        if sys.platform.startswith("win"):
            link_cmd.extend(
                ["-lole32", "-luuid", "-lmmdevapi", "-lmfplat", "-lmfreadwrite", "-lmfuuid"]
            )
            # Windows command lines are capped at 32 KiB; a real IPA produces
            # hundreds of objects. Use a response file with forward-slash paths
            # so clang does not treat backslashes as response-file escapes.
            rsp = self.instance_dir / "obj" / "link.rsp"
            lines = []
            for arg in link_cmd[1:]:
                text = arg.replace("\\", "/")
                if any(ch.isspace() for ch in text):
                    text = '"' + text.replace('"', '\\"') + '"'
                lines.append(text)
            rsp.write_text("\n".join(lines) + "\n", encoding="utf-8")
            link_cmd = [self.compiler, "@" + rsp.as_posix()]
        self._run_cmd(link_cmd, "E_LINK_FAILURE")
        self.state["exe"] = str(exe.relative_to(self.instance_dir))
        self.state["complete"] = True
        self._save_state()
        self.result = {
            "fingerprint": self.info["fingerprint"],
            "instance_dir": str(self.instance_dir),
            "exe": str(exe),
            "va_map": str(self.va_map_path),
            "events": str(self.events.path),
            "exe_bytes": exe.stat().st_size,
        }
        self.events.emit(
            "link",
            "stage.done",
            exe=str(exe.relative_to(self.instance_dir)),
            bytes=exe.stat().st_size,
        )
