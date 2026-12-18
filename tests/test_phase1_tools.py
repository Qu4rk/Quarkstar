"""Synthetic self-tests for the Phase 1 original analysis helpers.

All fixtures are hand-built synthetic bytes/text in temporary directories. No
game data or derived artifacts are used.
"""

from __future__ import annotations

import io
import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from scripts import (  # noqa: E402
    phase1_g4_census,
    phase1_hazards,
    phase1_imports,
    phase1_manifest,
)


class HazardCensusTests(unittest.TestCase):
    def test_mnemonic_base_normalizes_condition_suffix(self) -> None:
        self.assertEqual(phase1_hazards.mnemonic_base("ldrne.w"), "ldr")
        self.assertEqual(phase1_hazards.mnemonic_base("strexeq"), "strex")
        self.assertEqual(phase1_hazards.mnemonic_base("bne"), "b")
        self.assertEqual(phase1_hazards.mnemonic_base("ldrex"), "ldrex")

    def test_compute_arm_ranges_uses_next_start_and_skips_thumb(self) -> None:
        starts = [0x1000, 0x1004, 0x1008, 0x100C, 0x2001, 0x2008]
        self.assertEqual(
            phase1_hazards.compute_arm_ranges(starts, 0x2100),
            [
                (0x1000, 0x1004),
                (0x1004, 0x1008),
                (0x1008, 0x100C),
                (0x100C, 0x2001),
                (0x2008, 0x2100),
            ],
        )
        # A single ARM function at the end uses the text end.
        self.assertEqual(
            phase1_hazards.compute_arm_ranges([0x2001, 0x2008], 0x2020),
            [(0x2008, 0x2020)],
        )

    def test_scan_excludes_arm_ranges_and_counts_thumb_hazards(self) -> None:
        text = (
            "local_inputs/extracted/synthetic:\n"
            "(__TEXT,__text) section\n"
            "    1000:\t00 bf\tnop\n"
            "    1002:\t5f f8 04 f0\tldrex\tr0, [r1]\n"
            "    1006:\tf0 03 2d e9\tpush\tunknown\n"
            "    100c:\t5f f8 4f f0\tdmb\tish\n"
            "    1010:\t01 00 00 ea\tb\t0x1018 @ symbol stub for: ___stack_chk_fail\n"
            "    1014:\t\t.byte   3\t@ KIND_JUMP_TABLE8\n"
        )
        with tempfile.TemporaryDirectory(prefix="qs-hazard-test-") as tmp:
            path = Path(tmp) / "synthetic.disasm"
            path.write_text(text, encoding="utf-8")
            result = phase1_hazards.scan(path, [(0x1004, 0x100C)])
        self.assertEqual(result["instruction_count"], 4)
        self.assertEqual(result["excluded_arm_mode_instructions"], 1)
        self.assertEqual(result["exclusive_atomic_counts"], {"ldrex": 1})
        self.assertEqual(result["barrier_counts"], {"dmb": 1})
        self.assertEqual(result["data_in_code_byte_count"], 1)
        self.assertEqual(result["symbol_stub_call_sites"], 1)
        self.assertEqual(
            result["stub_call_counts_selected"], {"___stack_chk_fail": 1}
        )


class ImportClassifierTests(unittest.TestCase):
    def test_classify_representative_symbols(self) -> None:
        cases = [
            ("_pthread_create", 3, ("pthread", "libsystem_pthread")),
            ("_dispatch_async", 3, ("gcd", "libdispatch")),
            ("_OSAtomicAdd32", 3, ("atomics_barriers", "libsystem_platform")),
            ("__Unwind_SjLj_Register", 3, ("sjlj_exceptions", "sjlj")),
            ("_Block_copy", 3, ("darwin_blocks", "blocks")),
            ("_OBJC_CLASS_$_NSObject", 30, ("objc_runtime", "libobjc")),
            ("_objc_msgSend", 30, ("objc_runtime", "libobjc")),
            ("___cxa_throw", 31, ("cpp_runtime", "cxxabi_exceptions")),
            ("__ZNSt6stringD1Ev", 31, ("cpp_runtime", "libstdcxx")),
            ("_glDrawArrays", 8, ("gles", "opengles")),
            ("_NSStringFromClass", 23, ("foundation_corefoundation", "foundation")),
            ("_CFStringCreateWithCString", 32, ("foundation_corefoundation", "corefoundation")),
            ("_SKPaymentQueue", 25, ("services_offline", "storekit")),
            ("_GCControllerDidConnectNotification", 2, ("input_motion", "gamecontroller")),
            ("_CFBundleGetMainBundle", 29, ("network_device", "cfnetwork")),
            ("_unknown_symbol", 999, ("unknown", "ordinal_999")),
        ]
        for name, ordinal, expected in cases:
            with self.subTest(name=name, ordinal=ordinal):
                self.assertEqual(phase1_imports.classify(name, ordinal), expected)

    def test_build_writes_aggregate_summary(self) -> None:
        with tempfile.TemporaryDirectory(prefix="qs-imports-test-") as tmp:
            root = Path(tmp)
            (root / "macho_manifest.json").write_text(
                json.dumps(
                    {
                        "dylibs": [
                            {"name": f"/usr/lib/lib{ordinal}.dylib"}
                            for ordinal in range(1, 31)
                        ]
                    }
                ),
                encoding="utf-8",
            )
            (root / "imports.json").write_text(
                json.dumps(
                    [
                        {"name": "_pthread_create", "library_ordinal": 3, "weak_import": False},
                        {"name": "_objc_msgSend", "library_ordinal": 30, "weak_import": True},
                    ]
                ),
                encoding="utf-8",
            )
            result = phase1_imports.build(root / "macho_manifest.json")
        summary = result["summary"]
        self.assertEqual(summary["import_count"], 2)
        self.assertEqual(summary["unknown_count"], 0)
        self.assertEqual(summary["weak_import_count"], 1)
        self.assertEqual(
            summary["by_category"], {"objc_runtime": 1, "pthread": 1}
        )
        self.assertEqual(len(summary["unreferenced_dylibs"]), 28)
        self.assertNotIn("/usr/lib/lib3.dylib", summary["unreferenced_dylibs"])
        self.assertNotIn("/usr/lib/lib30.dylib", summary["unreferenced_dylibs"])


class ManifestParserTests(unittest.TestCase):
    def _minimal_header(self, magic: int = 0xFEEDFACE) -> bytes:
        return struct.pack("<7I", magic, 12, 9, 2, 0, 0, 0)

    def test_minimal_thin_armv7_header_parses_with_no_load_commands(self) -> None:
        with tempfile.TemporaryDirectory(prefix="qs-manifest-test-") as tmp:
            path = Path(tmp) / "synthetic.macho"
            path.write_bytes(self._minimal_header())
            macho = phase1_manifest.MachO(path)
            self.assertEqual(macho.header["macho_file"], "MH_EXECUTE")
            self.assertEqual(macho.header["cputype"], 12)
            self.assertEqual(macho.header["cpusubtype"], 9)
            parsed = macho.parse_load_commands()
        self.assertEqual(parsed["dylibs"], [])
        self.assertEqual(parsed["load_commands"], [])
        self.assertIsNone(parsed["encryption"])

    def test_header_rejects_non_thin32_magic_and_short_file(self) -> None:
        with tempfile.TemporaryDirectory(prefix="qs-manifest-test-") as tmp:
            fat = Path(tmp) / "fat.macho"
            fat.write_bytes(self._minimal_header(0xCAFEBABE))
            with self.assertRaises(ValueError):
                phase1_manifest.MachO(fat)
            short = Path(tmp) / "short.macho"
            short.write_bytes(b"\xce\xfa\xed\xfe")
            with self.assertRaises(ValueError):
                phase1_manifest.MachO(short)

    def test_uleb_sleb_helpers(self) -> None:
        self.assertEqual(phase1_manifest.MachO._uleb(b"\xac\x02", 0), (300, 2))
        self.assertEqual(phase1_manifest.MachO._sleb(b"\x40", 0), (-64, 1))
        with self.assertRaises(ValueError):
            phase1_manifest.MachO._uleb(b"\x80", 0)


class G4CensusTests(unittest.TestCase):
    @staticmethod
    def _build_synthetic(files: list[tuple[str, int, bytes, int]]) -> bytes:
        count = len(files)
        names = b"".join(name.encode("utf-8") + b"\0" for name, _, _, _ in files)
        name_offsets: list[int] = []
        name_cursor = 0
        for name, _, _, _ in files:
            name_offsets.append(name_cursor)
            name_cursor += len(name.encode("utf-8")) + 1
        copy1 = 0x80
        copy2 = copy1 + count * 36
        name_off = copy1 + 2 * count * 36
        data_base = name_off + len(names)
        cursor = data_base
        entries = bytearray()
        payload = bytearray()
        for i, (_, flag, chunk, original) in enumerate(files):
            entries += struct.pack(
                "<Q4I", 0x100 + i, flag, len(chunk), original, cursor
            )
            payload += chunk
            cursor += len(chunk)
        secondary = b"\0" * (count * 8)
        directory = (
            bytes(entries)
            + struct.pack(f"<{count}I", *name_offsets)
            + secondary
        )
        header = bytearray(0x80)
        header[0:8] = b"Voxarch2"
        values = {
            8: 0,
            12: 2,
            16: count,
            20: len(names),
            24: 0x80,
            28: copy2,
            32: copy1 + count * 24,
            36: copy2 + count * 24,
            40: name_off,
            44: 0x1A7DAF1C,
            48: 0x12B9B0A1,
            52: copy1 + count * 28,
            56: copy2 + count * 28,
            60: 0,
            64: 0x11111111,
            68: 0x22222222,
            72: 0x11111111,
            76: 0x22222222,
            80: 0x33333333,
            84: 0x44444444,
            88: 0x33333333,
            92: 0x44444444,
        }
        for off, value in values.items():
            struct.pack_into("<I", header, off, value)
        return bytes(header + directory + directory + names + payload)

    def test_parse_synthetic_archive_and_content_classes(self) -> None:
        data = self._build_synthetic(
            [
                ("alpha.bin", 1, b"\x01\x02\x03\x04", 10),
                ("beta.txt", 0, b"hello!", 0),
            ]
        )
        result = phase1_g4_census.parse_archive(
            io.BytesIO(data), len(data), "Payload/Example.app/synthetic.g4"
        )
        self.assertEqual(result["entry_count"], 2)
        self.assertEqual(result["flag_counts"], {"0": 1, "1": 1})
        self.assertEqual(result["content_classes"], {"bin": 1, "txt": 1})
        self.assertEqual(result["stored_payload_bytes"], 10)
        self.assertEqual(result["original_payload_bytes"], 10)
        self.assertTrue(result["index_copies_equal"])
        self.assertTrue(result["payload_tiling_exact"])
        self.assertEqual(result["entries"][0]["offset"], result["data_base"])

    def test_texts_g4_entries_are_content_keys_not_extensions(self) -> None:
        data = self._build_synthetic([("global.english", 1, b"abc", 20)])
        result = phase1_g4_census.parse_archive(
            io.BytesIO(data), len(data), "Payload/Example.app/texts.g4"
        )
        self.assertEqual(result["content_classes"], {"text-key": 1})

    def test_rejects_magic_index_copy_and_payload_violations(self) -> None:
        data = self._build_synthetic([("alpha.bin", 0, b"abcd", 0)])
        bad_magic = bytearray(data)
        bad_magic[0] ^= 0xFF
        with self.assertRaises(phase1_g4_census.VoxarchError):
            phase1_g4_census.parse_archive(io.BytesIO(bytes(bad_magic)), len(data), "a.g4")

        copy2 = 0x80 + 36
        bad_copy = bytearray(data)
        bad_copy[copy2] ^= 0x01
        with self.assertRaises(phase1_g4_census.VoxarchError):
            phase1_g4_census.parse_archive(io.BytesIO(bytes(bad_copy)), len(data), "a.g4")

        bad_offset = bytearray(data)
        struct.pack_into("<I", bad_offset, 0x80 + 20, 0xFFFF)
        with self.assertRaises(phase1_g4_census.VoxarchError):
            phase1_g4_census.parse_archive(io.BytesIO(bytes(bad_offset)), len(data), "a.g4")


if __name__ == "__main__":
    unittest.main()
