"""Synthetic tests for CoreFoundation host shims used during bring-up."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from lifter import interpret, thumb  # noqa: E402
from runtime import executor, loader  # noqa: E402
from tests.loader.test_executor import build_dyld_macho  # noqa: E402


def make_executor() -> executor.GuestExecutor:
    image = loader.load_macho(build_dyld_macho(thumb.encode([("bx", 14)])))
    return executor.GuestExecutor(image)


def call(shim, exe, *args):
    cpu = interpret.QsCpu()
    for index, value in enumerate(args):
        cpu.r[index] = value & 0xFFFFFFFF
    return shim(exe, cpu, exe.memory)


class CoreFoundationShimTests(unittest.TestCase):
    def setUp(self) -> None:
        self.exe = make_executor()

    def test_uuid_create_and_string(self) -> None:
        create = self.exe.shims["_CFUUIDCreate"]
        to_string = self.exe.shims["_CFUUIDCreateString"]
        release = self.exe.shims["_CFRelease"]

        ref1 = call(create, self.exe, 0)
        ref2 = call(create, self.exe, 0)
        self.assertTrue(ref1)
        self.assertNotEqual(ref1, ref2)
        self.assertEqual(self.exe.objc.class_for_object(ref1).name, "CFUUID")

        text1 = call(to_string, self.exe, 0, ref1)
        text2 = call(to_string, self.exe, 0, ref2)
        self.assertEqual(self.exe.objc.class_for_object(text1).name, "NSString")
        s1 = self.exe.objc.host_objects[text1]["string"]
        s2 = self.exe.objc.host_objects[text2]["string"]
        self.assertEqual(len(s1), 36)
        self.assertEqual([len(p) for p in s1.split(b"-")], [8, 4, 4, 4, 12])
        self.assertEqual(s1, s1.upper())
        self.assertNotEqual(s1, s2)

        # Deterministic across fresh executors (same call order).
        other = make_executor()
        ref3 = call(other.shims["_CFUUIDCreate"], other, 0)
        text3 = call(other.shims["_CFUUIDCreateString"], other, 0, ref3)
        self.assertEqual(other.objc.host_objects[text3]["string"], s1)
        self.assertIsNone(call(release, self.exe, ref1))


if __name__ == "__main__":
    unittest.main()
