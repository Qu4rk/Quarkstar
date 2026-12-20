"""Minimal UIKit/Foundation host shims used by the guest bring-up trace.

These objects are guest-resident host objects managed by ``ObjcRuntime``:
their addresses live in the guest heap and their state lives in
``ObjcRuntime.host_objects``. The shims only model the small subset of
Foundation/UIKit/CoreAnimation/EAGL behaviour reached by startup.
"""

from __future__ import annotations

import math
import struct
import time

from runtime.libc import read_cstr

_NOT_HANDLED = object()


def _f32(value: float) -> int:
    return int.from_bytes(struct.pack("<f", float(value)), "little")


class UIKitRuntime:
    def __init__(self, exe) -> None:
        self.exe = exe
        self.objc = exe.objc
        self.timers: list[dict] = []
        self.display_links: list[dict] = []
        self.notification_observers: list[dict] = []
        self.defaults: dict[bytes, object] = {}
        self._became_active = False
        self._layout_pending: list[int] = []

    def _mark_layout(self, obj: int) -> None:
        if obj and obj not in self._layout_pending:
            self._layout_pending.append(obj)

    # ---- object helpers -------------------------------------------------

    def new_host_object(self, cls_name: str, **state) -> int:
        info = self.objc._ensure_host_class(cls_name)
        obj = self.objc.alloc_instance(info)
        entry = {"class": info, "host": True}
        entry.update(state)
        self.objc.host_objects[obj] = entry
        return obj

    def shared(self, cls_name: str, factory) -> int:
        key = f"_shared_{cls_name}"
        existing = getattr(self.exe, key, 0)
        if existing:
            return existing
        obj = factory()
        setattr(self.exe, key, obj)
        return obj

    def _class_name_arg(self, addr: int) -> str:
        if not addr:
            return ""
        if self.objc._is_cfstring(addr):
            return self.objc._cfstring_bytes(addr).decode("utf-8", "replace")
        state = self.objc.host_objects.get(addr, {})
        if "string" in state:
            return state["string"].decode("utf-8", "replace")
        if addr in self.objc.classes_by_va:
            return self.objc.classes_by_va[addr].name
        if addr in self.objc.meta_by_va:
            return self.objc.meta_by_va[addr].name
        try:
            return read_cstr(self.exe.memory, addr).decode("utf-8", "replace")
        except Exception:
            return ""

    def _class_va(self, name: str) -> int:
        info = self.objc.classes.get(name)
        if info is None:
            info = self.objc._ensure_host_class(name)
        return info.va

    def _write_rect(self, addr: int, x: float, y: float, w: float, h: float) -> int:
        if addr:
            self.exe.memory.write_bytes(
                addr, struct.pack("<ffff", x, y, w, h)
            )
        return addr

    # ---- UIKit host fallback -------------------------------------------

    def handle_fallback(
        self,
        receiver: int,
        info,
        selector: str,
        is_class: bool,
        args: list[int],
        kind: str,
        cpu,
        is_stret: bool = False,
    ):
        cls = info.name if info is not None else ""
        if info is not None and not info.host:
            # Guest subclasses inherit UIKit host methods from their nearest
            # host superclass (e.g. MainGLView -> GenericGLView -> UIView).
            cur = info.super
            seen = {id(info)}
            while cur is not None and not cur.host and id(cur) not in seen:
                seen.add(id(cur))
                cur = cur.super
            if cur is not None:
                cls = cur.name
        state = self.objc.host_objects.get(receiver, {})
        result_ptr = cpu.r[0] if is_stret else 0
        if cls == "UIApplication":
            if is_class and selector == "sharedApplication":
                return self.shared(
                    "UIApplication", lambda: self.new_host_object("UIApplication")
                )
            if selector in ("setDelegate:",):
                self.exe.ui_delegate = args[2] if len(args) > 2 else 0
                return None
            if selector in ("delegate",):
                return getattr(self.exe, "ui_delegate", 0)
            if selector in ("keyWindow",):
                return getattr(self.exe, "ui_key_window", 0)
            if selector in ("windows",):
                from runtime.objc import _host_array

                win = getattr(self.exe, "ui_key_window", 0)
                return _host_array(self.objc, [win] if win else [])
            if selector in ("statusBarOrientation",):
                return 3
            if selector in ("statusBarHidden", "isStatusBarHidden"):
                return 0
            if selector in ("statusBarFrame", "applicationFrame"):
                w, h = 480.0, 320.0
                if selector == "applicationFrame":
                    return self._write_rect(result_ptr, 0.0, 0.0, w, h)
                return self._write_rect(result_ptr, 0.0, 0.0, w, 20.0)
            if selector in (
                "setStatusBarHidden:",
                "setStatusBarHidden:animated:",
                "setStatusBarStyle:",
                "setStatusBarStyle:animated:",
                "setStatusBarOrientation:",
                "setStatusBarOrientation:animated:",
                "setApplicationIconBadgeNumber:",
                "setIdleTimerDisabled:",
                "setNetworkActivityIndicatorVisible:",
                "beginIgnoringInteractionEvents",
                "endIgnoringInteractionEvents",
                "setStatusBarHidden",
            ):
                return None
            if selector in ("canOpenURL:",):
                return 0
            if selector in ("openURL:",):
                return 0
            if selector in ("idleTimerDisabled", "networkActivityIndicatorVisible",
                            "ignoresInteractionEvents", "applicationIconBadgeNumber"):
                return 0
            if selector in ("_setStatusBarHidden:animationParameters:",):
                return None
            return _NOT_HANDLED

        if cls == "UIDevice":
            if is_class and selector == "currentDevice":
                return self.shared("UIDevice", lambda: self.new_host_object("UIDevice"))
            if selector == "name":
                return self.objc.make_nsstring("iPhone")
            if selector in ("model", "localizedModel"):
                return self.objc.make_nsstring("iPhone")
            if selector == "systemName":
                return self.objc.make_nsstring("iPhone OS")
            if selector == "systemVersion":
                return self.objc.make_nsstring("7.0")
            if selector == "orientation":
                return 1
            if selector == "batteryLevel":
                return _f32(1.0)
            if selector == "batteryState":
                return 2
            if selector in ("proximityState", "userInterfaceIdiom", "isMultitaskingSupported",
                            "isBatteryMonitoringEnabled", "isProximityMonitoringEnabled"):
                return 0
            if selector in ("identifierForVendor", "identifierForVendorString"):
                obj = self.shared("NSUUID", lambda: self.new_host_object("NSUUID", string=b"00000000-0000-0000-0000-000000000000"))
                if selector == "identifierForVendorString":
                    return self.objc.make_nsstring("00000000-0000-0000-0000-000000000000")
                return obj
            if selector == "uniqueIdentifier":
                return self.objc.make_nsstring("00000000-0000-0000-0000-000000000000")
            if selector in ("beginGeneratingDeviceOrientationNotifications",
                            "endGeneratingDeviceOrientationNotifications",
                            "setBatteryMonitoringEnabled:", "setProximityMonitoringEnabled:"):
                return None
            if selector == "compare:options:":
                return 0
            return _NOT_HANDLED

        if cls == "NSUUID":
            if is_class and selector == "UUID":
                return self.shared("NSUUID", lambda: self.new_host_object("NSUUID", string=b"00000000-0000-0000-0000-000000000000"))
            if selector == "UUIDString":
                return self.objc.make_nsstring("00000000-0000-0000-0000-000000000000")
            if selector in ("init",):
                state["string"] = b"00000000-0000-0000-0000-000000000000"
                return receiver
            return _NOT_HANDLED

        if cls == "NSLocale":
            if is_class and selector in ("currentLocale", "autoupdatingCurrentLocale", "systemLocale"):
                return self.shared("NSLocale", lambda: self.new_host_object("NSLocale"))
            if is_class and selector == "preferredLanguages":
                from runtime.objc import _host_array
                return _host_array(self.objc, [self.objc.make_nsstring("en-US")])
            if is_class and selector == "objectForKey:":
                key = self.objc._host_bytes(args[2]) if len(args) > 2 else b""
                return self._locale_value(key)
            if selector == "objectForKey:":
                key = self.objc._host_bytes(args[2]) if len(args) > 2 else b""
                return self._locale_value(key)
            if selector == "localeIdentifier":
                return self.objc.make_nsstring("en_US")
            if selector == "currencySymbol":
                return self.objc.make_nsstring("$")
            if selector == "decimalSeparator":
                return self.objc.make_nsstring(".")
            return _NOT_HANDLED

        if cls in ("MPMusicPlayerController",):
            if is_class and selector == "iPodMusicPlayer":
                return self.shared("MPMusicPlayerController", lambda: self.new_host_object("MPMusicPlayerController"))
            if is_class and selector in ("applicationMusicPlayer", "systemMusicPlayer"):
                return self.shared("MPMusicPlayerController", lambda: self.new_host_object("MPMusicPlayerController"))
            if selector in ("beginGeneratingPlaybackNotifications", "endGeneratingPlaybackNotifications",
                            "play", "pause", "stop", "skipToNextItem", "skipToPreviousItem",
                            "setVolume:", "setQueueWithQuery:", "setQueueWithItemCollection:",
                            "setRepeatMode:", "setShuffleMode:", "setCurrentPlaybackTime:"):
                return None
            if selector in ("playbackState", "indexOfNowPlayingItem", "numberOfItems"):
                return 0
            if selector in ("volume",):
                return _f32(1.0)
            if selector in ("nowPlayingItem", "currentPlaybackTime"):
                return 0
            return _NOT_HANDLED

        if cls == "UIAccelerometer":
            if is_class and selector == "sharedAccelerometer":
                return self.shared("UIAccelerometer", lambda: self.new_host_object("UIAccelerometer"))
            if selector == "setDelegate:":
                state["delegate"] = args[2] if len(args) > 2 else 0
                self.exe.accelerometer_delegate = state["delegate"]
                return None
            if selector == "setUpdateInterval:":
                state["update_interval"] = args[2] if len(args) > 2 else 0
                return None
            if selector == "updateInterval":
                return _f32(0.1)
            if selector == "delegate":
                return state.get("delegate", 0)
            return _NOT_HANDLED

        if cls in ("GCController",):
            if is_class and selector in ("controllers",):
                from runtime.objc import _host_array
                return _host_array(self.objc, [])
            if is_class and selector in ("startWirelessControllerDiscoveryWithCompletionHandler:",
                                        "stopWirelessControllerDiscovery",
                                        "setShouldMonitorBackgroundEvents:"):
                return None
            if selector in ("vendorName", "productCategory", "playerIndex"):
                return 0
            return _NOT_HANDLED

        if cls == "UIScreen":
            if is_class and selector in ("mainScreen", "screens"):
                if selector == "screens":
                    from runtime.objc import _host_array
                    return _host_array(self.objc, [self.shared("UIScreen", self._new_screen)])
                return self.shared("UIScreen", self._new_screen)
            if selector in ("bounds",):
                return self._write_rect(result_ptr, 0.0, 0.0, 480.0, 320.0)
            if selector in ("applicationFrame",):
                return self._write_rect(result_ptr, 0.0, 0.0, 480.0, 300.0)
            if selector in ("scale",):
                return _f32(1.0)
            if selector in ("brightness",):
                return _f32(1.0)
            if selector in ("setBrightness:", "setWantsSoftwareDimming:"):
                return None
            if selector in ("nativeBounds",):
                return self._write_rect(result_ptr, 0.0, 0.0, 480.0, 320.0)
            if selector in ("availableModes",):
                from runtime.objc import _host_array
                return _host_array(self.objc, [])
            return _NOT_HANDLED

        if cls in ("UIWindow", "UIView", "GenericView", "GenericGLView", "GenericGLViewController",
                   "UIImageView", "UIActivityIndicatorView", "UILabel", "UIButton", "UITextField",
                   "UIScrollView", "UITableView", "UITableViewCell", "UIViewController",
                   "UINavigationController", "UITabBarController", "UIAlertView",
                   "UIActionSheet"):
            return self._view_fallback(receiver, cls, state, selector, is_class, args, kind, is_stret, result_ptr)

        if cls in ("EAGLContext",):
            if is_class and selector == "alloc":
                return self.objc.alloc_instance(info)
            if is_class and selector in ("setCurrentContext:", "currentContext"):
                if selector == "currentContext":
                    return getattr(self.exe, "gl_current_context", 0)
                self.exe.gl_current_context = args[2] if len(args) > 2 else 0
                return None
            if selector in ("initWithAPI:",):
                state.setdefault("api", args[2] if len(args) > 2 else 2)
                return receiver
            if selector in ("API",):
                return state.get("api", 2)
            if selector in ("sharegroup",):
                return self.shared("EAGLSharegroup", lambda: self.new_host_object("EAGLSharegroup"))
            if selector in ("setMultiThreaded:"):
                return None
            if selector in ("setCurrentContext:", "currentContext"):
                return None
            if selector in ("presentRenderbuffer:",):
                self.exe.gles.present_calls += 1
                return 1
            if selector in ("renderbufferStorage:fromDrawable:",):
                return 1
            if selector in ("createRenderbuffer", "createFramebuffer"):
                return 1
            return _NOT_HANDLED

        if cls in ("CAEAGLLayer", "CALayer"):
            if is_class and selector == "layer":
                return self.new_host_object(cls)
            if selector in ("setOpaque:", "setDrawableProperties:", "setFrame:",
                            "setBounds:", "setContentsScale:", "setNeedsDisplay",
                            "setBackgroundColor:", "setHidden:", "setAnchorPoint:"):
                return None
            if selector in ("drawableProperties",):
                return 0
            if selector in ("bounds", "frame"):
                return self._write_rect(result_ptr, 0.0, 0.0, 480.0, 320.0)
            if selector in ("contentsScale", "nativeScale"):
                return _f32(1.0)
            return _NOT_HANDLED

        if cls in ("NSRunLoop",):
            if is_class and selector in ("currentRunLoop", "mainRunLoop"):
                return self.shared("NSRunLoop", lambda: self.new_host_object("NSRunLoop"))
            if selector in ("addTimer:forMode:", "addPort:forMode:"):
                return None
            if selector in ("run", "runUntilDate:", "runMode:beforeDate:"):
                if selector == "runMode:beforeDate:":
                    return 0
                return None
            if selector in ("currentMode",):
                return self.objc.make_nsstring("NSDefaultRunLoopMode")
            return _NOT_HANDLED

        if cls in ("NSTimer",):
            if is_class and selector in (
                "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:",
                "timerWithTimeInterval:target:selector:userInfo:repeats:",
            ):
                timer = self.new_host_object("NSTimer")
                # NSTimeInterval is a double: it occupies the r2:r3 register
                # pair under softfp, so target/selector/userInfo/repeats are
                # in args[4]..args[7].
                iv_lo = args[2] if len(args) > 2 else 0
                iv_hi = args[3] if len(args) > 3 else 0
                interval = struct.unpack("<d", struct.pack("<II", iv_lo, iv_hi))[0]
                entry = state
                entry.update({
                    "timer": timer,
                    "interval": interval,
                    "target": args[4] if len(args) > 4 else 0,
                    "selector_ptr": args[5] if len(args) > 5 else 0,
                    "user_info": args[6] if len(args) > 6 else 0,
                    "repeats": bool(args[7]) if len(args) > 7 else False,
                    "valid": True,
                })
                self.timers.append(entry)
                if selector.startswith("scheduled"):
                    self.exe.timers = self.timers
                return timer
            if selector in ("invalidate",):
                state["valid"] = False
                for entry in self.timers:
                    if entry.get("timer") == receiver:
                        entry["valid"] = False
                return None
            if selector in ("isValid",):
                return 1 if state.get("valid", True) else 0
            if selector in ("fire",):
                return None
            if selector in ("setFireDate:", "setTolerance:"):
                return None
            if selector in ("fireDate", "userInfo"):
                return 0
            if selector in ("timeInterval",):
                return _f32(0.1)
            return _NOT_HANDLED

        if cls in ("CADisplayLink",):
            if is_class and selector == "displayLinkWithTarget:selector:":
                link = self.new_host_object("CADisplayLink")
                entry = state
                entry.update(
                    {
                        "link": link,
                        "target": args[2] if len(args) > 2 else 0,
                        "selector_ptr": args[3] if len(args) > 3 else 0,
                        "valid": True,
                        "interval": 1,
                    }
                )
                self.display_links.append(entry)
                self.exe.display_links = self.display_links
                return link
            if selector in ("addToRunLoop:forMode:", "invalidate"):
                if selector == "invalidate":
                    state["valid"] = False
                    for entry in self.display_links:
                        if entry.get("link") == receiver:
                            entry["valid"] = False
                return None
            if selector in ("setFrameInterval:",):
                state["interval"] = args[2] if len(args) > 2 else 1
                for entry in self.display_links:
                    if entry.get("link") == receiver:
                        entry["interval"] = state["interval"]
                return None
            if selector in ("isPaused",):
                return 0
            if selector in ("setPaused:",):
                return None
            if selector in ("timestamp", "duration", "targetTimestamp"):
                return 0
            return _NOT_HANDLED

        if cls in ("NSThread",):
            if is_class and selector in (
                "detachNewThreadSelector:toTarget:withObject:",
                "detachNewThreadSelector:toTarget:withObject",
            ):
                return None
            if is_class and selector in ("sleepForTimeInterval:", "sleepUntilDate:"):
                return None
            if is_class and selector == "currentThread":
                return self.shared("NSThread", lambda: self.new_host_object("NSThread"))
            if is_class and selector == "mainThread":
                return self.shared("NSThread", lambda: self.new_host_object("NSThread"))
            if is_class and selector == "isMainThread":
                return 1
            if selector in ("setStackSize:", "setThreadPriority:", "setName:"):
                return None
            if selector in ("stackSize",):
                return 0x100000
            if selector in ("isCancelled", "isExecuting", "isFinished"):
                return 0
            if selector == "cancel":
                return None
            return _NOT_HANDLED

        if cls in ("NSNotificationCenter",):
            if is_class and selector == "defaultCenter":
                return self.shared("NSNotificationCenter", lambda: self.new_host_object("NSNotificationCenter"))
            if selector in ("addObserver:selector:name:object:",):
                self.notification_observers.append(
                    {
                        "observer": args[2] if len(args) > 2 else 0,
                        "selector_ptr": args[3] if len(args) > 3 else 0,
                        "name": self.objc._host_bytes(args[4]) if len(args) > 4 else b"",
                        "object": args[5] if len(args) > 5 else 0,
                    }
                )
                return None
            if selector in ("removeObserver:", "removeObserver:name:object:"):
                obs = args[2] if len(args) > 2 else 0
                self.notification_observers = [
                    x for x in self.notification_observers if x["observer"] != obs
                ]
                return None
            if selector in ("postNotificationName:object:", "postNotificationName:object:userInfo:"):
                return None
            return _NOT_HANDLED

        if cls in ("NSUserDefaults",):
            if is_class and selector == "standardUserDefaults":
                return self.shared("NSUserDefaults", lambda: self.new_host_object("NSUserDefaults"))
            if selector in ("objectForKey:", "stringForKey:", "boolForKey:", "integerForKey:",
                            "floatForKey:", "doubleForKey:", "arrayForKey:", "dictionaryForKey:"):
                key = self.objc._host_bytes(args[2]) if len(args) > 2 else b""
                val = self.defaults.get(key)
                if selector == "stringForKey:" and val is not None:
                    return self.objc.make_nsstring(str(val))
                if selector == "boolForKey:":
                    return 1 if val else 0
                if selector in ("integerForKey:",):
                    return int(val or 0)
                if selector in ("floatForKey:", "doubleForKey:"):
                    return _f32(float(val or 0.0))
                return val or 0
            if selector in ("setObject:forKey:",):
                key = self.objc._host_bytes(args[3]) if len(args) > 3 else b""
                val = args[2] if len(args) > 2 else 0
                st = self.objc.host_objects.get(val, {})
                if "string" in st:
                    self.defaults[key] = st["string"].decode("utf-8", "replace")
                else:
                    self.defaults[key] = val
                return None
            if selector in ("setBool:forKey:",):
                key = self.objc._host_bytes(args[3]) if len(args) > 3 else b""
                self.defaults[key] = bool(args[2]) if len(args) > 2 else False
                return None
            if selector in ("setInteger:forKey:",):
                key = self.objc._host_bytes(args[3]) if len(args) > 3 else b""
                self.defaults[key] = int(args[2]) if len(args) > 2 else 0
                return None
            if selector in ("setFloat:forKey:", "setDouble:forKey:"):
                key = self.objc._host_bytes(args[3]) if len(args) > 3 else b""
                bits = args[2] if len(args) > 2 else 0
                self.defaults[key] = struct.unpack("<f", struct.pack("<I", bits))[0]
                return None
            if selector in ("removeObjectForKey:",):
                key = self.objc._host_bytes(args[2]) if len(args) > 2 else b""
                self.defaults.pop(key, None)
                return None
            if selector in ("synchronize", "registerDefaults:"):
                return 1 if selector == "synchronize" else None
            return _NOT_HANDLED

        if cls in ("NSBundle",):
            if is_class and selector == "mainBundle":
                return self.shared("NSBundle", lambda: self.new_host_object("NSBundle"))
            if selector in ("bundlePath", "resourcePath", "executablePath"):
                return self.objc.make_nsstring("/var/mobile/Applications/Quarkstar/gangstar4.app")
            if selector in ("bundleIdentifier",):
                return self.objc.make_nsstring("com.gameloft.gangstar4")
            if selector in ("bundlePath", "resourcePath", "executablePath"):
                return self.objc.make_nsstring(
                    f"{self.exe.foundation.guest_bundle_path.decode('utf-8', 'replace')}"
                    if hasattr(self.exe.foundation, "guest_bundle_path")
                    else "/var/mobile/Applications/Quarkstar/gangstar4.app"
                )
            if selector in ("pathForResource:ofType:",):
                name = self.objc._host_bytes(args[2]) if len(args) > 2 else b""
                ext = self.objc._host_bytes(args[3]) if len(args) > 3 else b""
                path = b"/var/mobile/Applications/Quarkstar/gangstar4.app/" + name
                if ext:
                    path += b"." + ext
                return self.objc.make_nsstring(path)
            if selector in ("infoDictionary",):
                return self._bundle_info_dictionary()
            if selector in ("objectForInfoDictionaryKey:",):
                key = self.objc._host_bytes(args[2]) if len(args) > 2 else b""
                value = self._bundle_info_value(key)
                return self.objc.make_nsstring(value) if value is not None else 0
            if selector in ("localizedStringForKey:value:table:",):
                key = args[2] if len(args) > 2 else 0
                val = args[3] if len(args) > 3 else 0
                return key or val or self.objc.make_nsstring("")
            return _NOT_HANDLED

        if cls in ("NSFileManager",):
            if is_class and selector == "defaultManager":
                return self.shared("NSFileManager", lambda: self.new_host_object("NSFileManager"))
            if selector in ("fileExistsAtPath:", "fileExistsAtPath:isDirectory:"):
                path = self.objc._host_bytes(args[2]) if len(args) > 2 else b""
                from runtime import libc
                exists = libc._vfs_read(self.exe, path) is not None
                if not exists:
                    state_dirs = libc._vfs_state(self.exe)["dirs"]
                    exists = libc._vfs_path(self.exe, path) in state_dirs
                if selector == "fileExistsAtPath:isDirectory:" and len(args) > 3 and args[3]:
                    self.exe.memory.write8(args[3], 0)
                return 1 if exists else 0
            if selector in ("createDirectoryAtPath:withIntermediateDirectories:attributes:error:",
                            "removeItemAtPath:error:", "createFileAtPath:contents:attributes:"):
                return 1
            if selector in ("contentsOfDirectoryAtPath:error:",):
                from runtime.objc import _host_array
                return _host_array(self.objc, [])
            if selector in ("URLsForDirectory:inDomains:",):
                from runtime.objc import _host_array
                return _host_array(self.objc, [])
            return _NOT_HANDLED

        if cls in ("NSData",):
            if is_class and selector in ("data", "alloc"):
                return self.objc.alloc_instance(info) if selector == "alloc" else self.new_host_object("NSData", data=b"")
            if selector in ("initWithBytes:length:",):
                ptr = args[2] if len(args) > 2 else 0
                length = args[3] if len(args) > 3 else 0
                state["data"] = self.exe.memory.read_bytes(ptr, length) if ptr and length else b""
                return receiver
            if selector in ("initWithContentsOfFile:",):
                state["data"] = b""
                return receiver
            if selector in ("length",):
                return len(state.get("data", b""))
            if selector in ("bytes",):
                data = state.get("data", b"")
                if "buffer" not in state:
                    addr = self.exe.alloc(len(data) + 1, 8)
                    self.exe.memory.write_bytes(addr, data)
                    state["buffer"] = addr
                return state["buffer"]
            if selector in ("dataWithBytes:length:",):
                obj = self.new_host_object("NSData")
                ptr = args[2] if len(args) > 2 else 0
                length = args[3] if len(args) > 3 else 0
                self.objc.host_objects[obj]["data"] = self.exe.memory.read_bytes(ptr, length) if ptr and length else b""
                return obj
            if selector in ("release", "dealloc"):
                return None
            if selector in ("retain", "autorelease", "copy"):
                return receiver
            return _NOT_HANDLED

        return _NOT_HANDLED

    def _new_screen(self) -> int:
        return self.new_host_object("UIScreen")

    def _locale_value(self, key_bytes: bytes):
        key = key_bytes.decode("utf-8", "replace") if isinstance(key_bytes, (bytes, bytearray)) else str(key_bytes)
        values = {
            "NSLocaleCountryCode": "US",
            "NSLocaleLanguageCode": "en",
            "NSLocaleIdentifier": "en_US",
            "NSLocaleCurrencyCode": "USD",
            "NSLocaleCurrencySymbol": "$",
            "NSLocaleDecimalSeparator": ".",
            "NSLocaleGroupingSeparator": ",",
            "NSLocaleExemplarCharacterSet": "",
            "NSLocaleQuotationBeginDelimiterKey": "\"",
            "NSLocaleQuotationEndDelimiterKey": "\"",
            "NSLocaleUsesMetricSystem": "1",
        }
        text = values.get(key)
        if text is None:
            text = key or ""
        return self.objc.make_nsstring(text)

    def _bundle_info_value(self, key_bytes: bytes):
        key = key_bytes.decode("utf-8", "replace") if isinstance(key_bytes, (bytes, bytearray)) else str(key_bytes)
        values = {
            "CFBundleIdentifier": "com.gameloft.gangstar4",
            "CFBundleName": "gangstar4",
            "CFBundleDisplayName": "gangstar4",
            "CFBundleExecutable": "gangstar4",
            "CFBundleShortVersionString": "1.6.1",
            "CFBundleVersion": "1.6.1",
            "CFBundleDevelopmentRegion": "en",
            "CFBundleSignature": "????",
            "CFBundlePackageType": "APPL",
            "CFBundleInfoDictionaryVersion": "6.0",
            "LSMinimumSystemVersion": "6.0",
            "MinimumOSVersion": "6.0",
        }
        return values.get(key)

    def _bundle_info_dictionary(self):
        mapping = {}
        for key in ("CFBundleIdentifier", "CFBundleName", "CFBundleDisplayName",
                    "CFBundleExecutable", "CFBundleShortVersionString", "CFBundleVersion",
                    "CFBundleDevelopmentRegion", "CFBundleSignature", "CFBundlePackageType",
                    "CFBundleInfoDictionaryVersion", "LSMinimumSystemVersion", "MinimumOSVersion"):
            value = self._bundle_info_value(key.encode())
            if value is not None:
                mapping[key.encode()] = self.objc.make_nsstring(value)
        return self.objc.make_nsdict(mapping)

    def _view_fallback(self, receiver, cls, state, selector, is_class, args, kind,
                       is_stret, result_ptr):
        if is_class:
            if selector in ("alloc", "new"):
                return self.objc.alloc_instance(state and state.get("class") or self.objc._ensure_host_class(cls))
            if selector in ("layerClass",):
                return self._class_va("CAEAGLLayer")
            if selector in ("appearance",):
                return self.new_host_object(cls)
            return _NOT_HANDLED
        if selector in ("initWithFrame:", "initWithCoder:", "init"):
            return receiver
        if selector in ("bounds", "frame"):
            w = 480.0 if cls in ("UIWindow", "UIView") else 320.0
            h = 320.0 if cls in ("UIWindow", "UIView") else 480.0
            return self._write_rect(result_ptr, 0.0, 0.0, w, h)
        if selector == "transform":
            return self._write_affine(result_ptr, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
        if selector in ("center", "anchorPoint"):
            if selector == "center":
                return self._write_rect(result_ptr, 240.0, 160.0, 0.0, 0.0) if False else self._write_point(result_ptr, 240.0, 160.0)
            return _NOT_HANDLED
        if selector in ("setFrame:", "setBounds:", "setCenter:", "setBackgroundColor:",
                        "setHidden:", "setAlpha:", "setOpaque:", "setAutoresizingMask:",
                        "setAutoresizesSubviews:", "setContentMode:", "setContentScaleFactor:",
                        "setMultipleTouchEnabled:", "setExclusiveTouch:", "setUserInteractionEnabled:",
                        "setNeedsDisplay", "setNeedsDisplayInRect:", "setNeedsLayout",
                        "layoutIfNeeded", "layoutSubviews", "setNeedsUpdateConstraints",
                        "addSubview:", "insertSubview:atIndex:", "insertSubview:belowSubview:",
                        "insertSubview:aboveSubview:", "bringSubviewToFront:",
                        "sendSubviewToBack:", "removeFromSuperview", "addGestureRecognizer:",
                        "removeGestureRecognizer:", "setGestureRecognizers:", "setTransform:",
                        "setClipsToBounds:", "setTag:", "setUserData:", "setSymptoms:",
                        "setAccessibilityLabel:", "setAccessibilityTraits:",
                        "setTitle:forState:", "setImage:forState:", "setBackgroundImage:forState:",
                        "setTitleColor:forState:", "setEnabled:", "setSelected:", "setHighlighted:",
                        "setText:", "setFont:", "setTextColor:", "setTextAlignment:",
                        "setNumberOfLines:", "setLineBreakMode:", "setAdjustsFontSizeToFitWidth:",
                        "setPlaceholder:", "setSecureTextEntry:", "setDelegate:", "setDataSource:",
                        "setRootViewController:", "makeKeyAndVisible", "makeKeyWindow",
                        "resignFirstResponder", "becomeFirstResponder", "setAnimationsEnabled:",
                        "startAnimating", "stopAnimating", "setActivityIndicatorViewStyle:",
                        "setHidesWhenStopped:", "sizeToFit", "setShowsHorizontalScrollIndicator:",
                        "setShowsVerticalScrollIndicator:", "setScrollEnabled:", "setPagingEnabled:",
                        "setScrollsToTop:", "setIndicatorStyle:", "setSeparatorStyle:",
                        "setRowHeight:", "setAllowsSelection:", "setEditing:animated:",
                        "reloadData", "setNavigationBarHidden:animated:", "setToolbarHidden:animated:",
                        "setWantsFullScreenLayout:", "setAutomaticallyAdjustsScrollViewInsets:",
                        "setEdgesForExtendedLayout:", "setExtendedLayoutIncludesOpaqueBars:",
                        "setPreferredContentSize:", "setModalPresentationStyle:",
                        "setModalTransitionStyle:", "dismissViewControllerAnimated:completion:",
                        "setContentOffset:animated:", "setDecelerationRate:",
                        "setStatusBarHidden:", "setTitle:", "setRightBarButtonItem:",
                        "setLeftBarButtonItem:", "setNavigationItem:", "setTabBarItem:",
                        "addChildViewController", "removeFromParentViewController",
                        "didMoveToParentViewController:", "willMoveToParentViewController:",
                        "presentViewController:animated:completion:",
                        "presentModalViewController:animated:", "dismissModalViewControllerAnimated:",
                        "setNavigationBarHidden:", "pushViewController:animated:",
                        "popViewControllerAnimated:", "popToRootViewControllerAnimated:",
                        "dismissPopoverAnimated:", "presentPopoverFromRect:inView:permittedArrowDirections:animated:",
                        "setValue:forKey:", "setValue:forKeyPath:", "setHidesBackButton:",
                        "setBackButtonTitle:", "setPrompt:", "setModalInPopover:"):
            if selector in ("addSubview:", "insertSubview:atIndex:", "setRootViewController:", "presentViewController:animated:completion:"):
                child = args[2] if len(args) > 2 else 0
                if selector == "setRootViewController:":
                    state["rootViewController"] = child
                    self.exe.ui_root_vc = child
                    self._mark_layout(child)
                    child_state = self.objc.host_objects.get(child, {})
                    if child_state.get("view"):
                        self._mark_layout(child_state["view"])
                elif selector == "addSubview:":
                    state.setdefault("subviews", []).append(child)
                    if child:
                        self.objc.host_objects.setdefault(child, {}).setdefault("superview", receiver)
                        self.objc.host_objects[child]["window"] = getattr(self.exe, "ui_key_window", receiver)
                        self._mark_layout(child)
            if selector in ("setNeedsLayout", "layoutIfNeeded", "setNeedsDisplay", "setNeedsDisplayInRect:"):
                self._mark_layout(receiver)
            if selector == "makeKeyAndVisible":
                self.exe.ui_key_window = receiver
                self.exe.ui_root_window = receiver
                self._mark_layout(receiver)
                root = state.get("rootViewController", getattr(self.exe, "ui_root_vc", 0))
                root_state = self.objc.host_objects.get(root, {})
                if root_state.get("view"):
                    self._mark_layout(root_state["view"])
            return None
        if selector == "setView:":
            child = args[2] if len(args) > 2 else 0
            state["view"] = child
            if child:
                self.objc.host_objects.setdefault(child, {})["viewController"] = receiver
                self._mark_layout(child)
            return None
        if selector in ("rootViewController",):
            return state.get("rootViewController", getattr(self.exe, "ui_root_vc", 0))
        if selector in ("subviews",):
            from runtime.objc import _host_array
            return _host_array(self.objc, list(state.get("subviews", [])))
        if selector in ("superview",):
            return state.get("superview", 0)
        if selector in ("window",):
            return state.get("window", getattr(self.exe, "ui_key_window", 0))
        if selector in ("view",):
            return state.get("view", 0)
        if selector in ("isHidden", "isOpaque", "isUserInteractionEnabled", "clipsToBounds"):
            return 1
        if selector in ("alpha", "contentScaleFactor"):
            return _f32(1.0)
        if selector in ("tag", "autoresizingMask"):
            return 0
        if selector in ("isFirstResponder", "canBecomeFirstResponder"):
            return 0 if selector == "isFirstResponder" else 1
        if selector in ("isAnimating", "isHighlighted", "isSelected"):
            return 0
        if selector == "layer":
            layer = state.get("layer")
            if not layer:
                layer = self.new_host_object("CAEAGLLayer")
                state["layer"] = layer
            return layer
        if selector in ("backgroundColor", "textColor", "font", "titleLabel", "imageView",
                        "textLabel", "detailTextLabel", "window", "screen"):
            return state.get(selector.rstrip(":"), 0)
        if selector in ("sizeThatFits:", "sizeToFit"):
            return self._write_point(result_ptr, 0.0, 0.0) if is_stret else None
        if selector in ("pointInside:withEvent:"):
            return 0
        if selector.startswith("set") and selector.endswith(":"):
            state[selector[3:-1]] = args[2] if len(args) > 2 else 0
            return None
        return _NOT_HANDLED

    def _write_point(self, addr: int, x: float, y: float) -> int:
        if addr:
            self.exe.memory.write_bytes(addr, struct.pack("<ff", x, y))
        return addr

    def _write_affine(self, addr: int, a: float, b: float, c: float,
                      d: float, tx: float, ty: float) -> int:
        if addr:
            self.exe.memory.write_bytes(
                addr, struct.pack("<ffffff", a, b, c, d, tx, ty)
            )
        return addr

    # ---- CoreGraphics geometry helpers --------------------------------

    @staticmethod
    def _f32_from_bits(bits: int) -> float:
        return struct.unpack("<f", struct.pack("<I", bits & 0xFFFFFFFF))[0]

    def cg_rect_apply_affine_transform(self, _exe, cpu, mem):
        # Composite return: hidden sret pointer in r0; CGRect (4 floats) in
        # r1..r3 + stack[0]; CGAffineTransform (6 floats) in stack[4..24].
        dest = cpu.r[0]
        sp = cpu.r[13]
        x = self._f32_from_bits(cpu.r[1])
        y = self._f32_from_bits(cpu.r[2])
        w = self._f32_from_bits(cpu.r[3])
        h = self._f32_from_bits(mem.read32(sp))
        t = [self._f32_from_bits(mem.read32((sp + 4 + 4 * i) & 0xFFFFFFFF))
             for i in range(6)]
        a, b, c, d, tx, ty = t
        xs = []
        ys = []
        for px, py in ((x, y), (x + w, y), (x, y + h), (x + w, y + h)):
            xs.append(a * px + c * py + tx)
            ys.append(b * px + d * py + ty)
        min_x, max_x = min(xs), max(xs)
        min_y, max_y = min(ys), max(ys)
        return self._write_rect(dest, min_x, min_y, max_x - min_x, max_y - min_y)

    def cg_rect_get_width(self, _exe, cpu, _mem):
        return cpu.r[2] & 0xFFFFFFFF

    def cg_rect_get_height(self, _exe, cpu, _mem):
        return cpu.r[3] & 0xFFFFFFFF

    def cg_rect_get_min_x(self, _exe, cpu, _mem):
        return cpu.r[0] & 0xFFFFFFFF

    def cg_rect_get_min_y(self, _exe, cpu, _mem):
        return cpu.r[1] & 0xFFFFFFFF

    def cg_rect_get_max_x(self, _exe, cpu, _mem):
        return _f32(self._f32_from_bits(cpu.r[0]) + self._f32_from_bits(cpu.r[2]))

    def cg_rect_get_max_y(self, _exe, cpu, _mem):
        return _f32(self._f32_from_bits(cpu.r[1]) + self._f32_from_bits(cpu.r[3]))

    def cg_rect_get_mid_x(self, _exe, cpu, _mem):
        return _f32(self._f32_from_bits(cpu.r[0]) + self._f32_from_bits(cpu.r[2]) / 2.0)

    def cg_rect_get_mid_y(self, _exe, cpu, _mem):
        return _f32(self._f32_from_bits(cpu.r[1]) + self._f32_from_bits(cpu.r[3]) / 2.0)

    def cg_rect_inset(self, _exe, cpu, mem):
        dest = cpu.r[0]
        sp = cpu.r[13]
        x = self._f32_from_bits(cpu.r[1])
        y = self._f32_from_bits(cpu.r[2])
        w = self._f32_from_bits(cpu.r[3])
        h = self._f32_from_bits(mem.read32(sp))
        dx = self._f32_from_bits(mem.read32((sp + 4) & 0xFFFFFFFF))
        dy = self._f32_from_bits(mem.read32((sp + 8) & 0xFFFFFFFF))
        return self._write_rect(dest, x + dx, y + dy, w - 2.0 * dx, h - 2.0 * dy)

    def cg_rect_offset(self, _exe, cpu, mem):
        dest = cpu.r[0]
        sp = cpu.r[13]
        x = self._f32_from_bits(cpu.r[1])
        y = self._f32_from_bits(cpu.r[2])
        w = self._f32_from_bits(cpu.r[3])
        h = self._f32_from_bits(mem.read32(sp))
        dx = self._f32_from_bits(mem.read32((sp + 4) & 0xFFFFFFFF))
        dy = self._f32_from_bits(mem.read32((sp + 8) & 0xFFFFFFFF))
        return self._write_rect(dest, x + dx, y + dy, w, h)

    # ---- run-loop pumping ----------------------------------------------

    def invoke_guest_method(self, receiver: int, selector_ptr: int, extra_args=(), *, max_steps: int = 30_000_000):
        """Call a guest Objective-C method synchronously (bring-up run loop)."""
        if not receiver or not selector_ptr:
            return None
        selector = self.objc._read_name(selector_ptr) or ""
        info = self.objc.class_for_object(receiver)
        is_class = self.objc._is_class_object(receiver)
        imp = self.objc._lookup(info, selector, is_class)
        if not imp:
            return None
        args = (receiver, selector_ptr) + tuple(extra_args)
        return self.exe.call_guest(imp, args=args, max_steps=max_steps)

    def pump_run_loop(self, *, max_callbacks: int = 8) -> list[str]:
        """Deliver pending NSTimer/CADisplayLink callbacks like UIApplicationMain."""
        delivered: list[str] = []
        # Real UIKit sends applicationDidBecomeActive: after launch completes;
        # the app's event-pump loop checks the m_isForeground ivar set there.
        delegate = getattr(self.exe, "ui_delegate", 0)
        if not self._became_active and delegate:
            self._became_active = True
            selector = "applicationDidBecomeActive:"
            info = self.objc.class_for_object(delegate)
            if info is not None and self.objc._lookup(info, selector, False):
                sel_ptr = self.objc._guest_cstring(selector.encode())
                self.invoke_guest_method(
                    delegate,
                    sel_ptr,
                    (getattr(self.exe, "ui_application", 0),),
                    max_steps=20_000_000,
                )
        # UIKit lays out newly-added views before the run loop fires timers.
        for _ in range(4):
            window = getattr(self.exe, "ui_key_window", 0)
            if window:
                self._mark_layout(window)
            root = getattr(self.exe, "ui_root_vc", 0)
            if root:
                root_view = self.objc.host_objects.get(root, {}).get("view")
                if root_view:
                    self._mark_layout(root_view)
            pending_views = list(self._layout_pending)
            if not pending_views:
                break
            self._layout_pending.clear()
            for view in pending_views:
                info = self.objc.class_for_object(view)
                if info is None or self.objc._lookup(info, "layoutSubviews", False) is None:
                    continue
                sel_ptr = self.objc._guest_cstring(b"layoutSubviews")
                self.invoke_guest_method(view, sel_ptr, max_steps=8_000_000)
                delivered.append("layoutSubviews")
        for _ in range(max_callbacks):
            pending = []
            for entry in list(self.display_links):
                if entry.get("valid", True) and entry.get("target") and entry.get("selector_ptr"):
                    pending.append((entry["link"], entry["target"], entry["selector_ptr"], None))
            for entry in list(self.timers):
                if entry.get("valid", True) and entry.get("target") and entry.get("selector_ptr"):
                    pending.append((entry["timer"], entry["target"], entry["selector_ptr"], entry["timer"]))
            if not pending:
                break
            progressed = False
            for source, target, selector_ptr, timer_obj in pending:
                selector = self.objc._read_name(selector_ptr) or ""
                before_steps = self.exe.steps
                res = self.invoke_guest_method(
                    target, selector_ptr, (timer_obj,) if timer_obj is not None else () 
                )
                if res is not None:
                    delivered.append(selector)
                    progressed = True
                if timer_obj is not None:
                    entry = next((t for t in self.timers if t.get("timer") == timer_obj), None)
                    if entry is not None and not entry.get("repeats", True):
                        entry["valid"] = False
            if not progressed:
                break
        return delivered

    # ---- import shims ---------------------------------------------------

    def shims(self) -> dict:
        return {
            "_UIApplicationMain": self.ui_application_main,
            "_NSStringFromClass": self.nsstring_from_class,
            "_NSClassFromString": self.nsclass_from_string,
            "_CGRectApplyAffineTransform": self.cg_rect_apply_affine_transform,
            "_CGRectGetWidth": self.cg_rect_get_width,
            "_CGRectGetHeight": self.cg_rect_get_height,
            "_CGRectGetMinX": self.cg_rect_get_min_x,
            "_CGRectGetMinY": self.cg_rect_get_min_y,
            "_CGRectGetMaxX": self.cg_rect_get_max_x,
            "_CGRectGetMaxY": self.cg_rect_get_max_y,
            "_CGRectGetMidX": self.cg_rect_get_mid_x,
            "_CGRectGetMidY": self.cg_rect_get_mid_y,
            "_CGRectInset": self.cg_rect_inset,
            "_CGRectOffset": self.cg_rect_offset,
        }

    def ui_application_main(self, exe, cpu, mem):
        argc, argv, principal, delegate_name_ptr = (
            cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        )
        name = self._class_name_arg(delegate_name_ptr) or "GameDelegate"
        info = self.objc.classes.get(name)
        if info is None:
            info = self.objc._ensure_host_class(name)
        delegate = self.objc.alloc_instance(info)
        init_imp = self.objc._lookup(info, "init", False)
        if init_imp:
            delegate = exe.call_guest(
                init_imp, args=(delegate,), max_steps=2_000_000
            ) or delegate
        app_info = self.objc._ensure_host_class("UIApplication")
        app = self.shared(
            "UIApplication",
            lambda: self.new_host_object("UIApplication") if app_info else 0,
        )
        self.exe.ui_application = app
        self.exe.ui_delegate = delegate
        self.exe.argc = argc
        self.exe.argv = argv
        # Prefer the two-argument modern callback, then the legacy one.
        selector = None
        imp = self.objc._lookup(info, "application:didFinishLaunchingWithOptions:", False)
        if imp:
            selector = "application:didFinishLaunchingWithOptions:"
        else:
            imp = self.objc._lookup(info, "applicationDidFinishLaunching:", False)
            if imp:
                selector = "applicationDidFinishLaunching:"
        ret = cpu.r[14] & ~1
        if imp:
            sel_ptr = self.objc._guest_cstring(selector.encode())
            cpu.r[0] = delegate
            cpu.r[1] = sel_ptr
            cpu.r[2] = app
            cpu.r[3] = 0
            cpu.r[14] = ret  # return from the callback straight back to main
            return {"pc": imp & ~1}
        return 0

    def nsstring_from_class(self, exe, cpu, mem):
        addr = cpu.r[0]
        name = ""
        if addr in self.objc.classes_by_va:
            name = self.objc.classes_by_va[addr].name
        elif addr in self.objc.meta_by_va:
            name = self.objc.meta_by_va[addr].name
        else:
            info = self.objc.class_for_object(addr)
            if info is not None:
                name = info.name
        return self.objc.make_nsstring(name)

    def nsclass_from_string(self, exe, cpu, mem):
        name = self._class_name_arg(cpu.r[0])
        info = self.objc.classes.get(name)
        if info is None:
            return 0
        return info.va
