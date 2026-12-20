"""Synthetic tests for the synchronous libdispatch/Block bring-up shims."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from lifter import thumb  # noqa: E402
from runtime import executor, loader  # noqa: E402
from tests.loader.test_executor import build_dyld_macho  # noqa: E402


class DispatchShimTests(unittest.TestCase):
    def setUp(self) -> None:
        image = loader.load_macho(build_dyld_macho(thumb.encode([("bx", 14)])))
        self.exe = executor.GuestExecutor(image)
        self.mem = self.exe.memory
        self.cpu = self.exe.cpu

    def _make_block(self) -> int:
        block = self.exe.alloc(32)
        self.mem.write32(block + 12, 0x1001)  # invoke thunk; target handled by stub test below
        return block

    def test_dispatch_once_sets_predicate(self) -> None:
        calls = []
        self.exe.shims["__Block_copy"] = lambda _e, cpu, _m: cpu.r[0]
        # Use a tiny guest thunk that just returns; block invoke points into
        # mapped synthetic code at the entry stub? Instead intercept call_guest.
        orig = self.exe.call_guest
        self.exe.call_guest = lambda imp, args=(), **kw: calls.append((imp, args)) or 0
        block = self._make_block()
        pred = self.exe.alloc(4)
        self.mem.write32(pred, 0)
        self.cpu.r[0] = pred
        self.cpu.r[1] = block
        self.exe.shims["_dispatch_once"](self.exe, self.cpu, self.mem)
        self.assertEqual(self.mem.read32(pred), 0xFFFFFFFF)
        self.assertEqual(len(calls), 1)
        self.cpu.r[0] = pred
        self.exe.shims["_dispatch_once"](self.exe, self.cpu, self.mem)
        self.assertEqual(len(calls), 1)

    def test_dispatch_async_sync_and_queue_handles(self) -> None:
        calls = []
        self.exe.call_guest = lambda imp, args=(), **kw: calls.append((imp, args)) or 0
        block = self._make_block()
        self.cpu.r[0] = 0
        self.cpu.r[1] = block
        self.exe.shims["_dispatch_async"](self.exe, self.cpu, self.mem)
        self.cpu.r[0] = 0
        self.cpu.r[1] = block
        self.exe.shims["_dispatch_sync"](self.exe, self.cpu, self.mem)
        self.assertEqual(len(calls), 2)
        q = self.exe.shims["_dispatch_queue_create"](self.exe, self.cpu, self.mem)
        self.assertNotEqual(q, 0)
        g = self.exe.shims["_dispatch_get_global_queue"](self.exe, self.cpu, self.mem)
        self.assertNotEqual(g, 0)
        self.assertEqual(g, self.exe.shims["_dispatch_get_global_queue"](self.exe, self.cpu, self.mem))


if __name__ == "__main__":
    unittest.main()
