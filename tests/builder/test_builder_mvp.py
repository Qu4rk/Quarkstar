"""Synthetic tests for the Phase 3 Builder backend MVP (NA-10 slice).

All inputs are hand-built synthetic fixtures in temporary directories. The
compile/link steps use the host C compiler; tests self-skip when none exists.
"""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tests.builder import fixture  # noqa: E402
from tools.qs_builder import diff, ipa, job as job_mod, lift  # noqa: E402
from tools.qs_builder.errors import BuildError  # noqa: E402
from tools.qs_builder.events import EventStream  # noqa: E402

HOST_CC = job_mod.find_compiler()


class BuilderValidationTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory(prefix="qs-builder-val-")
        self.root = Path(self._tmp.name)
        self.programs, self.vas = fixture.build_programs()
        self.valid_ipa = self.root / "valid.ipa"
        info = fixture.build_ipa(self.valid_ipa, self.programs)
        self.fingerprint = info["fingerprint"]

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def registry(self) -> dict:
        return {
            "format": "qs-fingerprint-registry/1",
            "builds": {self.fingerprint: {"name": "synthetic-e2e", "supported": True}},
        }

    def validate(self, path: Path, registry: dict | None = None, **kw) -> dict:
        return ipa.validate_ipa(
            path,
            registry or self.registry(),
            work_dir=self.root,
            free_bytes=kw.pop("free_bytes", None),
        )

    def test_valid_synthetic_ipa_passes(self) -> None:
        info = self.validate(self.valid_ipa)
        self.assertEqual(info["bundle_id"], "com.gameloft.gangstar4")
        self.assertEqual(info["version"], "1.6.1")
        self.assertEqual(info["fingerprint"], self.fingerprint)
        self.assertEqual(info["entry_va"], fixture.CODE_VA)
        self.assertEqual(len(info["executable_bytes"]), len(fixture.build_macho(self.programs)))

    def test_rejects_encrypted_executable(self) -> None:
        path = self.root / "encrypted.ipa"
        fixture.build_ipa(path, self.programs, cryptid=1)
        with self.assertRaises(BuildError) as ctx:
            self.validate(path)
        self.assertEqual(ctx.exception.code, "E_ENCRYPTED")

    def test_rejects_bad_archive(self) -> None:
        path = self.root / "not-a-zip.ipa"
        path.write_bytes(b"this is not a zip archive")
        with self.assertRaises(BuildError) as ctx:
            self.validate(path)
        self.assertEqual(ctx.exception.code, "E_BAD_ARCHIVE")

    def test_rejects_wrong_bundle_id_and_version(self) -> None:
        bad_id = self.root / "bad-id.ipa"
        fixture.build_ipa(bad_id, self.programs, bundle_id="com.example.other")
        with self.assertRaises(BuildError) as ctx:
            self.validate(bad_id)
        self.assertEqual(ctx.exception.code, "E_WRONG_BUNDLE")
        bad_ver = self.root / "bad-ver.ipa"
        fixture.build_ipa(bad_ver, self.programs, version="1.5.0")
        with self.assertRaises(BuildError) as ctx2:
            self.validate(bad_ver)
        self.assertEqual(ctx2.exception.code, "E_WRONG_BUNDLE")

    def test_rejects_unsupported_slice(self) -> None:
        arm64 = self.root / "arm64.ipa"
        fixture.build_ipa(arm64, self.programs, cputype=12, cpusubtype=6)
        with self.assertRaises(BuildError) as ctx:
            self.validate(arm64)
        self.assertEqual(ctx.exception.code, "E_UNSUPPORTED_SLICE")

    def test_rejects_unknown_fingerprint(self) -> None:
        empty = {"format": "qs-fingerprint-registry/1", "builds": {}}
        with self.assertRaises(BuildError) as ctx:
            self.validate(self.valid_ipa, registry=empty)
        self.assertEqual(ctx.exception.code, "E_UNKNOWN_FINGERPRINT")
        err = ctx.exception.to_dict()
        for key in ("code", "title", "cause", "remedy", "diagnostics"):
            self.assertIn(key, err)

    def test_rejects_insufficient_disk(self) -> None:
        with self.assertRaises(BuildError) as ctx:
            self.validate(self.valid_ipa, free_bytes=1024)
        self.assertEqual(ctx.exception.code, "E_INSUFFICIENT_DISK")


class CodegenUnitTests(unittest.TestCase):
    def test_event_stream_rejects_fabricated_progress(self) -> None:
        with tempfile.TemporaryDirectory(prefix="qs-events-") as td:
            stream = EventStream(Path(td) / "events.ndjson")
            stream.emit("lift", "stage.progress", functions_completed=1, functions_total=4)
            with self.assertRaises(ValueError):
                stream.emit("lift", "stage.progress", percent=50)
            with self.assertRaises(ValueError):
                stream.emit("compile", "stage.progress", eta_seconds=10)
            stream.close()
            records = EventStream.read(Path(td) / "events.ndjson")
        self.assertEqual(len(records), 1)
        self.assertEqual(records[0]["seq"], 1)

    def test_shard_plan_and_va_map(self) -> None:
        programs, vas = fixture.build_programs()
        functions = [
            {"va": va, "size": len(blob), "code_hex": blob.hex()}
            for va, blob in zip(vas, programs)
        ]
        shards = lift.plan_shards(functions, shard_size=2)
        self.assertEqual([name for name, _ in shards], ["shard_000", "shard_001"])
        shard_of = {fn["va"]: name for name, fns in shards for fn in fns}
        va_map = lift.va_map_source(functions, shard_of)
        lines = [ln for ln in va_map.splitlines() if ln and not ln.startswith("#")]
        self.assertEqual(len(lines), 4)
        self.assertEqual(lines[0], f"{vas[0]:x} qs_fn_{vas[0]:x} shard_000")
        self.assertEqual(lines[3], f"{vas[3]:x} qs_fn_{vas[3]:x} shard_001")
        src = lift.shard_source("shard_000", functions[:2])
        self.assertIn(f"void qs_fn_{vas[0]:x}(QsCpu *cpu)", src)
        self.assertIn('#include "qs_runtime.h"', src)


@unittest.skipUnless(HOST_CC is not None, "host C compiler not available")
class BuilderEndToEndTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory(prefix="qs-builder-e2e-")
        self.root = Path(self._tmp.name)
        self.programs, self.vas = fixture.build_programs()
        self.vectors = fixture.build_vectors(self.programs, self.vas)
        self.ipa_path = self.root / "synthetic.ipa"
        info = fixture.build_ipa(self.ipa_path, self.programs)
        self.fingerprint = info["fingerprint"]
        self.registry = {
            "format": "qs-fingerprint-registry/1",
            "builds": {self.fingerprint: {"name": "synthetic-e2e", "supported": True}},
        }
        self.vectors_path = self.root / "vectors.json"
        fixture.write_vectors(self.vectors_path, self.vectors)
        self.workspace = self.root / "workspace"

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def make_job(self, **kw) -> job_mod.BuildJob:
        return job_mod.BuildJob(
            self.ipa_path,
            self.workspace,
            self.registry,
            vectors_path=self.vectors_path,
            shard_size=2,
            **kw,
        )

    def test_build_compile_run_symbolize_and_resume(self) -> None:
        job = self.make_job()
        result = job.run()
        exe = Path(result["exe"])
        self.assertTrue(exe.is_file())
        events = EventStream.read(Path(result["events"]))

        lift_progress = [e for e in events if e["event"] == "stage.progress" and e["stage"] == "lift"]
        self.assertEqual([e["functions_completed"] for e in lift_progress], [1, 2, 3, 4])
        self.assertTrue(all(e["functions_total"] == 4 for e in lift_progress))
        compile_progress = [
            e for e in events if e["event"] == "stage.progress" and e["stage"] == "compile"
        ]
        self.assertEqual([e["jobs_completed"] for e in compile_progress], [1, 2, 3])
        self.assertTrue(all(e["jobs_total"] == 3 for e in compile_progress))
        self.assertFalse(any(e.get("cache_hit") for e in compile_progress))
        self.assertNotIn("percent", json.dumps(events))
        self.assertEqual(sum(1 for e in events if e["event"] == "job.done"), 1)
        self.assertEqual(events[-1]["stage"], "done")

        manifest = json.loads((Path(result["instance_dir"]) / "manifest.json").read_text())
        mismatches = diff.run_diff(manifest, self.vectors, exe)
        self.assertEqual(mismatches, [], "lifted C diverged from reference interpreter")

        # Crash symbolizer maps a synthetic fault PC back to the lifted symbol/shard.
        target_va = self.vas[0] + 4
        sym = subprocess.run(
            [str(exe), "--symbolize", result["va_map"], f"{target_va:x}"],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        self.assertEqual(sym.returncode, 0, sym.stderr)
        self.assertEqual(
            sym.stdout.strip(),
            f"0x{target_va:08x} -> qs_fn_{self.vas[0]:x}+0x4 [shard_000]",
        )

        # Second run reuses the cached objects and interpreter still agrees.
        job2 = self.make_job()
        result2 = job2.run()
        events2 = EventStream.read(Path(result2["events"]))
        compile_done = [e for e in events2 if e["stage"] == "compile" and e["event"] == "stage.done"]
        self.assertEqual(len(compile_done), 1)
        self.assertEqual(compile_done[0]["compiled"], 0)
        self.assertEqual(compile_done[0]["reused"], 3)
        analyze_done = [e for e in events2 if e["stage"] == "analyze" and e["event"] == "stage.done"]
        self.assertTrue(analyze_done[0]["reused"])
        self.assertEqual(diff.run_diff(manifest, self.vectors, Path(result2["exe"])), [])

    def test_cancel_mid_lift_reports_error(self) -> None:
        flag = {"cancel": False}
        holder: dict = {}

        def cancel() -> bool:
            if flag["cancel"]:
                return True
            job_ref = holder.get("job")
            if job_ref is not None and job_ref.events is not None:
                if any(
                    r["event"] == "stage.progress" and r["stage"] == "lift"
                    for r in job_ref.events.records
                ):
                    flag["cancel"] = True
            return flag["cancel"]

        job = self.make_job(cancel=cancel)
        holder["job"] = job
        with self.assertRaises(BuildError) as ctx:
            job.run()
        self.assertEqual(ctx.exception.code, "E_CANCELLED")
        events = EventStream.read(self.workspace / "logs" / "build.ndjson")
        lift_progress = [e for e in events if e["event"] == "stage.progress" and e["stage"] == "lift"]
        self.assertEqual(len(lift_progress), 1)
        self.assertEqual(lift_progress[0]["functions_completed"], 1)
        self.assertEqual(events[-1]["event"], "job.error")
        self.assertEqual(events[-1]["code"], "E_CANCELLED")

    def test_cli_tools_end_to_end(self) -> None:
        registry_path = self.root / "registry.json"
        fixture.write_registry(registry_path, [self.fingerprint])
        ws = self.root / "cli-workspace"
        build = subprocess.run(
            [
                sys.executable,
                str(REPO_ROOT / "tools" / "qs_build.py"),
                str(self.ipa_path),
                "--workspace",
                str(ws),
                "--registry",
                str(registry_path),
                "--vectors",
                str(self.vectors_path),
                "--shard-size",
                "2",
                "--json",
            ],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        self.assertEqual(build.returncode, 0, build.stderr + build.stdout)
        payload = json.loads(build.stdout)
        self.assertTrue(payload["ok"])
        instance = Path(payload["instance_dir"])
        diff_run = subprocess.run(
            [
                sys.executable,
                str(REPO_ROOT / "tools" / "qs_diff.py"),
                "--manifest",
                str(instance / "manifest.json"),
                "--vectors",
                str(self.vectors_path),
                "--exe",
                payload["exe"],
            ],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        self.assertEqual(diff_run.returncode, 0, diff_run.stdout + diff_run.stderr)
        inspect = subprocess.run(
            [
                sys.executable,
                str(REPO_ROOT / "tools" / "qs_ipa.py"),
                "inspect",
                str(self.ipa_path),
                "--registry",
                str(registry_path),
                "--workspace",
                str(ws),
            ],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        self.assertEqual(inspect.returncode, 0, inspect.stderr)
        self.assertEqual(json.loads(inspect.stdout)["fingerprint"], self.fingerprint)
        lift_out = self.root / "lifted-cli"
        lift_run = subprocess.run(
            [
                sys.executable,
                str(REPO_ROOT / "tools" / "qs_lift.py"),
                "--manifest",
                str(instance / "manifest.json"),
                "--out",
                str(lift_out),
                "--vectors",
                str(self.vectors_path),
                "--shard-size",
                "2",
            ],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        self.assertEqual(lift_run.returncode, 0, lift_run.stderr)
        summary = json.loads(lift_run.stdout)
        self.assertEqual(summary["shards"], 2)
        self.assertTrue((lift_out / "va_map.tsv").is_file())
        run_skel = subprocess.run(
            [sys.executable, str(REPO_ROOT / "tools" / "qs_run.py")],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        self.assertEqual(run_skel.returncode, 2)


if __name__ == "__main__":
    unittest.main()
