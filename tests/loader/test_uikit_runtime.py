"""Synthetic tests for UIKit layout/timer bookkeeping in the host shims."""

from __future__ import annotations

import struct
import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from lifter import thumb  # noqa: E402
from runtime import executor, loader  # noqa: E402
from tests.builder import fixture  # noqa: E402


def make_executor() -> executor.GuestExecutor:
    macho = fixture.build_macho([thumb.encode([("bx", 14)])])
    image = loader.load_macho(macho)
    exe = executor.GuestExecutor(image, use_default_shims=False)
    return exe


class UIKitRuntimeTests(unittest.TestCase):
    def _call(self, exe, receiver, selector, args, *, is_class=False):
        info = exe.objc.class_for_object(receiver)
        return exe.uikit.handle_fallback(
            receiver, info, selector, is_class, args, "msg", exe.cpu
        )

    def test_set_view_stores_child_and_marks_layout(self) -> None:
        exe = make_executor()
        vc = exe.uikit.new_host_object("UIViewController")
        view = exe.uikit.new_host_object("GenericGLView")
        self._call(exe, vc, "setView:", [vc, 0, view])
        self.assertEqual(exe.uikit._layout_pending, [view])
        self.assertEqual(self._call(exe, vc, "view", [vc, 0]), view)

    def test_root_view_controller_marks_attached_view(self) -> None:
        exe = make_executor()
        window = exe.uikit.new_host_object("UIWindow")
        vc = exe.uikit.new_host_object("UIViewController")
        view = exe.uikit.new_host_object("GenericGLView")
        self._call(exe, vc, "setView:", [vc, 0, view])
        exe.uikit._layout_pending.clear()
        self._call(exe, window, "setRootViewController:", [window, 0, vc])
        self.assertEqual(exe.uikit._layout_pending, [vc, view])
        self.assertEqual(self._call(exe, window, "rootViewController", [window, 0]), vc)

    def test_view_layer_is_a_host_caeagllayer(self) -> None:
        exe = make_executor()
        view = exe.uikit.new_host_object("GenericGLView")
        layer = self._call(exe, view, "layer", [view, 0])
        self.assertNotEqual(layer, 0)
        self.assertEqual(self._call(exe, view, "layer", [view, 0]), layer)
        self.assertEqual(exe.objc.class_for_object(layer).name, "CAEAGLLayer")

    def test_timer_invalidate_updates_run_loop_entry(self) -> None:
        exe = make_executor()
        timer_cls = exe.objc._ensure_host_class("NSTimer")
        lo, hi = struct.unpack("<II", struct.pack("<d", 0.0))
        sel_ptr = exe.objc._guest_cstring(b"drawViewEventPump:")
        timer = exe.uikit.handle_fallback(
            timer_cls.va,
            timer_cls,
            "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:",
            True,
            [timer_cls.va, 0, lo, hi, 0x1234, sel_ptr, 0, 0],
            "msg",
            exe.cpu,
        )
        self.assertEqual(len(exe.uikit.timers), 1)
        entry = exe.uikit.timers[0]
        self.assertTrue(entry["valid"])
        self.assertEqual(entry["target"], 0x1234)
        self._call(exe, timer, "invalidate", [timer, 0])
        self.assertFalse(entry["valid"])
        self.assertEqual(self._call(exe, timer, "isValid", [timer, 0]), 0)

    def test_pump_layout_and_rearmed_timer_stay_valid(self) -> None:
        exe = make_executor()
        u = exe.uikit
        vc = u.new_host_object("UIViewController")
        view = u.new_host_object("GenericGLView")
        view_info = exe.objc.class_for_object(view)
        view_info.methods["layoutSubviews"] = 0x1000
        self._call(exe, vc, "setView:", [vc, 0, view])
        exe.ui_root_vc = vc

        timer_cls = exe.objc._ensure_host_class("NSTimer")
        self_call = []

        def arm_timer(tag):
            lo, hi = struct.unpack("<II", struct.pack("<d", 0.0))
            sel_ptr = exe.objc._guest_cstring(b"drawViewEventPump:")
            timer = exe.uikit.handle_fallback(
                timer_cls.va,
                timer_cls,
                "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:",
                True,
                [timer_cls.va, 0, lo, hi, 0x5000 + tag, sel_ptr, 0, 0],
                "msg",
                exe.cpu,
            )
            return timer

        first = arm_timer(0)
        calls = []

        def fake_invoke(receiver, selector_ptr, extra_args=(), *, max_steps=0):
            sel = exe.objc._read_name(selector_ptr)
            calls.append((receiver, sel))
            if sel == "layoutSubviews":
                return 0
            if sel == "drawViewEventPump:":
                self._call(exe, extra_args[0], "invalidate", [extra_args[0], 0])
                if len([c for c in calls if c[1] == "drawViewEventPump:"]) == 1:
                    arm_timer(1)
            return 0

        u.invoke_guest_method = fake_invoke
        delivered = u.pump_run_loop(max_callbacks=1)
        self.assertIn("layoutSubviews", delivered)
        self.assertEqual([c[1] for c in calls].count("drawViewEventPump:"), 1)
        self.assertFalse(u.timers[0]["valid"])
        self.assertTrue(u.timers[1]["valid"])

    def test_new_returns_allocated_instance_not_class_object(self) -> None:
        exe = make_executor()
        cls = exe.objc._ensure_host_class("UIView")
        exe.cpu.r[13] = 0
        obj = exe.objc._host_fallback(cls.va, cls, "new", True, exe.cpu, "msg")
        self.assertIsInstance(obj, int)
        self.assertNotEqual(obj, cls.va)
        self.assertIs(exe.objc.class_for_object(obj), cls)

    def test_super2_class_method_lookup_and_fallback_alloc(self) -> None:
        from runtime.objc import ObjcClass

        exe = make_executor()
        base = ObjcClass(name="Base", va=0x111100, meta_va=0x111110)
        mid = ObjcClass(name="Mid", va=0x111200, meta_va=0x111210, super=base)
        sub = ObjcClass(name="Sub", va=0x111300, meta_va=0x111310, super=mid)
        for cls in (base, mid, sub):
            exe.objc.classes[cls.name] = cls
            exe.objc.classes_by_va[cls.va] = cls
            exe.objc.meta_by_va[cls.meta_va] = cls
        mid.class_methods["alloc"] = 0x222201
        base.class_methods["alloc"] = 0x222101

        super_ptr = exe.alloc(8)
        exe.memory.write32(super_ptr, sub.va)
        exe.memory.write32(super_ptr + 4, mid.meta_va)
        sel_ptr = exe.objc._guest_cstring(b"alloc")
        cpu = exe.cpu
        cpu.r[0] = super_ptr
        cpu.r[1] = sel_ptr
        cpu.r[13] = 0
        res = exe.objc.msg_send(cpu, "super2")
        # objc_msgSendSuper2 starts lookup at the superclass of the
        # defining class (Mid -> Base) while preserving receiver Sub.
        self.assertEqual(res, {"pc": 0x222100})
        self.assertEqual(cpu.r[0], sub.va)

        # Falling off the superclass chain must allocate the receiver class,
        # not the defining superclass.
        base.class_methods.clear()
        mid.class_methods.clear()
        cpu.r[0] = super_ptr
        cpu.r[1] = sel_ptr
        res = exe.objc.msg_send(cpu, "super2")
        self.assertIsInstance(res, int)
        self.assertEqual(exe.memory.read32(res), sub.va)
        self.assertIs(exe.objc.class_for_object(res), sub)

    def test_view_transform_identity_and_cg_rect_helpers(self) -> None:
        exe = make_executor()
        u = exe.uikit
        mem = exe.memory
        view = u.new_host_object("UIView")
        out = exe.alloc(24)
        exe.cpu.r[0] = out
        info = exe.objc.class_for_object(view)
        ret = u.handle_fallback(view, info, "transform", False, [view, 0], "msg", exe.cpu, is_stret=True)
        self.assertEqual(ret, out)
        self.assertEqual(struct.unpack("<ffffff", mem.read_bytes(out, 24)), (1.0, 0.0, 0.0, 1.0, 0.0, 0.0))

        # CGRectApplyAffineTransform: sret ptr in r0, rect in r1..r3 + stack[0],
        # identity transform in stack[4..24].
        sp = exe.alloc(0x40)
        exe.cpu.r[13] = sp
        dest = exe.alloc(16)
        exe.cpu.r[0] = dest
        exe.cpu.r[1] = struct.unpack("<I", struct.pack("<f", 10.0))[0]
        exe.cpu.r[2] = struct.unpack("<I", struct.pack("<f", 20.0))[0]
        exe.cpu.r[3] = struct.unpack("<I", struct.pack("<f", 100.0))[0]
        mem.write_bytes(sp, struct.pack("<f", 50.0))
        mem.write_bytes(sp + 4, struct.pack("<ffffff", 2.0, 0.0, 0.0, 2.0, 5.0, 7.0))
        ret = u.cg_rect_apply_affine_transform(exe, exe.cpu, mem)
        self.assertEqual(ret, dest)
        rect = struct.unpack("<ffff", mem.read_bytes(dest, 16))
        self.assertEqual(rect, (25.0, 47.0, 200.0, 100.0))

        # CGRectGetWidth reads rect words from r0..r3.
        exe.cpu.r[0] = struct.unpack("<I", struct.pack("<f", 1.0))[0]
        exe.cpu.r[1] = struct.unpack("<I", struct.pack("<f", 2.0))[0]
        exe.cpu.r[2] = struct.unpack("<I", struct.pack("<f", 32.5))[0]
        exe.cpu.r[3] = struct.unpack("<I", struct.pack("<f", 48.0))[0]
        self.assertEqual(u.cg_rect_get_width(exe, exe.cpu, mem), exe.cpu.r[2])
        self.assertEqual(u.cg_rect_get_height(exe, exe.cpu, mem), exe.cpu.r[3])
        mid = u.cg_rect_get_mid_x(exe, exe.cpu, mem)
        self.assertEqual(struct.unpack("<f", struct.pack("<I", mid))[0], 17.25)


if __name__ == "__main__":
    unittest.main()
