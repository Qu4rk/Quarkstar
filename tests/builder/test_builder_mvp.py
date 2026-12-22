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

from lifter import thumb  # noqa: E402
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
        self.assertIn('#include <string.h>', src)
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


class AnalyzeOnlyTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory(prefix="qs-builder-analyze-")
        self.root = Path(self._tmp.name)
        self.programs, self.vas = fixture.build_programs()
        self.ipa_path = self.root / "synthetic.ipa"
        info = fixture.build_ipa(self.ipa_path, self.programs)
        self.macho = info["macho"]
        self.fingerprint = info["fingerprint"]
        self.registry = {
            "format": "qs-fingerprint-registry/1",
            "builds": {self.fingerprint: {"name": "synthetic-e2e", "supported": True}},
        }
        self.workspace = self.root / "workspace"

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def make_job(self) -> job_mod.BuildJob:
        return job_mod.BuildJob(
            self.ipa_path,
            self.workspace,
            self.registry,
            analyze_only=True,
            shard_size=2,
        )

    def test_analyze_only_stops_before_lift(self) -> None:
        result = self.make_job().run()
        self.assertTrue(result["analyze_only"])
        self.assertEqual(result["functions"], 4)
        self.assertEqual(result["text_va"], fixture.CODE_VA)
        self.assertNotIn("exe", result)
        events = EventStream.read(Path(result["events"]))
        self.assertEqual({e["stage"] for e in events}, {"verify", "analyze", "done"})
        self.assertEqual(sum(1 for e in events if e["event"] == "job.done"), 1)
        self.assertFalse(any(e["stage"] in ("lift", "compile", "link") for e in events))
        manifest = json.loads(Path(result["manifest"]).read_text())
        self.assertEqual(len(manifest["functions"]), 4)
        code_dir = Path(result["instance_dir"]) / "code"
        self.assertFalse(any(code_dir.glob("*.c")))

        result2 = self.make_job().run()
        events2 = EventStream.read(Path(result2["events"]))
        analyze_done = [
            e for e in events2 if e["stage"] == "analyze" and e["event"] == "stage.done"
        ]
        self.assertEqual(len(analyze_done), 1)
        self.assertTrue(analyze_done[0]["reused"])
        self.assertEqual(result2["functions"], 4)

    def test_cli_analyze_only_and_standalone_analyze(self) -> None:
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
                "--analyze-only",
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
        self.assertTrue(payload["analyze_only"])
        self.assertEqual(payload["functions"], 4)
        self.assertTrue(Path(payload["manifest"]).is_file())

        exe_path = self.root / "standalone-exec"
        exe_path.write_bytes(self.macho)
        manifest_out = self.root / "local-run" / "manifest.json"
        analyze = subprocess.run(
            [
                sys.executable,
                str(REPO_ROOT / "tools" / "qs_ipa.py"),
                "analyze",
                str(exe_path),
                "--out",
                str(manifest_out),
            ],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        self.assertEqual(analyze.returncode, 0, analyze.stderr + analyze.stdout)
        summary = json.loads(analyze.stdout)
        self.assertEqual(summary["fingerprint"], self.fingerprint)
        self.assertEqual(summary["entry_va"], fixture.CODE_VA)
        self.assertEqual(summary["text_va"], fixture.CODE_VA)
        self.assertEqual(summary["functions"], 4)
        manifest = json.loads(manifest_out.read_text())
        self.assertEqual(manifest["fingerprint"], self.fingerprint)
        self.assertEqual(len(manifest["functions"]), 4)

        bad = self.root / "not-macho"
        bad.write_bytes(b"not an executable")
        rejected = subprocess.run(
            [sys.executable, str(REPO_ROOT / "tools" / "qs_ipa.py"), "analyze", str(bad)],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        self.assertEqual(rejected.returncode, 1)
        self.assertEqual(json.loads(rejected.stdout)["code"], "E_UNSUPPORTED_SLICE")


@unittest.skipUnless(HOST_CC is not None, "host C compiler not available")
class ExtendedBuilderCodegenTests(unittest.TestCase):
    def test_extended_thumb_shard_compiles_and_matches_interpreter(self) -> None:
        programs = [
            thumb.encode(
                [
                    ("movw", 0, 0x1234),
                    ("movt", 0, 0xABCD),
                    ("add_w_imm", 0, 0, 0x20C),
                    ("str_wide", 0, 2, 0),
                    ("ldr_wide", 1, 2, 0),
                    ("ldrsb_wide", 3, 2, 3),
                    ("bx", 14),
                ]
            ),
            thumb.encode(
                [
                    ("push", [4, 14]),
                    ("lsls_reg", 0, 2),
                    ("rors", 3, 2),
                    ("pop", [4, 15]),
                ]
            ),
            thumb.encode(
                [
                    ("it", "t", "eq"),
                    ("add_w_reg", 0, 0, 2),
                    ("subs_w_reg", 3, 4, 5, "lsl", 3),
                    ("bx", 14),
                ]
            ),
            thumb.encode(
                [
                    ("vst1_multi", 64, 8, 2, 4),
                    ("vld1_multi", 64, 10, 2, 4, 15, 0),
                    ("lsrs_w", 0, 1, 2),
                    ("bx", 14),
                ]
            ),
        ]
        with tempfile.TemporaryDirectory(prefix="qs-builder-ext-") as td:
            root = Path(td)
            ipa_path = root / "synthetic.ipa"
            info = fixture.build_ipa(ipa_path, programs)
            registry = {
                "format": "qs-fingerprint-registry/1",
                "builds": {info["fingerprint"]: {"name": "synthetic-ext", "supported": True}},
            }
            vas = [fixture.CODE_VA]
            for blob in programs[:-1]:
                vas.append(vas[-1] + len(blob))
            vectors = [
                {
                    "va": vas[0],
                    "regs": [[2, 0x200]],
                    "flags": [0, 1, 0, 0],
                    "mem_words": [[0x200, 0x00000005]],
                },
                {"va": vas[1], "regs": [[0, 0x00000081], [2, 4], [13, 0x400], [14, 0x101]]},
                {
                    "va": vas[2],
                    "regs": [[0, 0x10], [2, 5], [4, 0x20], [5, 3]],
                    "flags": [0, 1, 0, 0],
                },
                {
                    "va": vas[3],
                    "regs": [[4, 0x300], [1, 0x80000000], [2, 31]],
                    "flags": [0, 1, 0, 0],
                    "vfp_words": [
                        [16, 0x11223344], [17, 0x55667788],
                        [18, 0x99AABBCC], [19, 0xDDEEFF00],
                    ],
                },
            ]
            vectors_path = root / "vectors.json"
            fixture.write_vectors(vectors_path, vectors)
            job = job_mod.BuildJob(
                ipa_path,
                root / "workspace",
                registry,
                vectors_path=vectors_path,
                shard_size=1,
            )
            result = job.run()
            manifest = json.loads(
                (Path(result["instance_dir"]) / "manifest.json").read_text()
            )
            mismatches = diff.run_diff(manifest, vectors, Path(result["exe"]))
            self.assertEqual(mismatches, [])

    def test_lifted_shard_runs_through_c_host_loop(self) -> None:
        programs = [thumb.encode([("movs", 0, 5), ("adds_imm8", 0, 3), ("bx", 14)])]
        with tempfile.TemporaryDirectory(prefix="qs-builder-host-") as td:
            root = Path(td)
            ipa_path = root / "synthetic.ipa"
            info = fixture.build_ipa(ipa_path, programs)
            registry = {
                "format": "qs-fingerprint-registry/1",
                "builds": {info["fingerprint"]: {"name": "synthetic-host", "supported": True}},
            }
            vectors_path = root / "vectors.json"
            fixture.write_vectors(
                vectors_path, [{"va": fixture.CODE_VA, "regs": []}]
            )
            job = job_mod.BuildJob(
                ipa_path,
                root / "workspace",
                registry,
                vectors_path=vectors_path,
                shard_size=1,
            )
            result = job.run()
            instance = Path(result["instance_dir"])
            macho_path = root / "synthetic.bin"
            macho_path.write_bytes(fixture.build_macho(programs))
            driver = root / "host_driver.c"
            driver.write_text(
                "#include \"qs_host.h\"\n"
                "#include <stdio.h>\n"
                "#include <stdlib.h>\n"
                f"extern void qs_fn_{fixture.CODE_VA:x}(QsCpu *cpu);\n"
                "int main(int argc, char **argv) {\n"
                "    FILE *f; long n; unsigned char *buf; QsHost h; uint32_t steps=0; int st;\n"
                "    if (argc < 2) return 9;\n"
                "    f = fopen(argv[1], \"rb\"); if (!f) return 8;\n"
                "    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);\n"
                "    buf = (unsigned char *)malloc((size_t)n);\n"
                "    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) return 7;\n"
                "    fclose(f);\n"
                "    st = qs_host_init(&h, buf, (uint32_t)n, NULL, NULL, \"synthetic\");\n"
                "    if (st != QS_OK) { printf(\"init=%d %s\\n\", st, h.last_error); return 6; }\n"
                f"    if (qs_dispatch_register_range(&h.dispatch, 0x{fixture.CODE_VA:x}u, "
                f"{len(programs[0])}u, qs_fn_{fixture.CODE_VA:x}) != QS_OK) return 5;\n"
                f"    st = qs_host_call(&h, 0x{fixture.CODE_VA:x}u, 8u, &steps);\n"
                "    printf(\"st=%d steps=%u r0=%u r15=%u\\n\", st, steps, h.cpu.r[0], h.cpu.r[15]);\n"
                "    return (st == QS_OK && steps <= 1u && h.cpu.r[0] == 8u && h.cpu.r[15] == 0u) ? 0 : 4;\n"
                "}\n"
            )
            exe = root / ("host_test.exe" if sys.platform == "win32" else "host_test")
            link_args = [
                HOST_CC,
                *job_mod.CFLAGS,
                job_mod.INCLUDE_FLAG,
                str(driver),
                str(instance / "obj" / "shard_000.o"),
                str(instance / "obj" / "libqs_runtime.a"),
            ]
            if sys.platform == "win32":
                link_args.extend(
                    [
                        "-lole32",
                        "-luuid",
                        "-lmmdevapi",
                        "-lmfplat",
                        "-lmfreadwrite",
                        "-lmfuuid",
                    ]
                )
            link_args.extend(["-lm", "-o", str(exe)])
            subprocess.run(link_args, check=True)
            run = subprocess.run(
                [str(exe), str(macho_path)],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                check=False,
            )
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertIn("st=0", run.stdout)
            self.assertIn("r0=8 r15=0", run.stdout)


if __name__ == "__main__":
    unittest.main()
