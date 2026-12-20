"""Minimal CoreFoundation/Foundation host shims used during bring-up.

CoreFoundation objects are represented as guest host objects carrying Python
state, so Foundation methods and CF functions see the same toll-free-bridged
values. Paths are synthetic guest paths; the guest virtual-file-system layer
will map them to the player's extracted bundle later.
"""

from __future__ import annotations

import struct
import time

from runtime.libc import read_cstr

BUNDLE_PATH = b"/var/mobile/Applications/Quarkstar/gangstar4.app"
HOME_PATH = b"/var/mobile"


def _host_object(exe, class_name: str, **state) -> int:
    info = exe.objc._ensure_host_class(class_name)
    obj = exe.objc.alloc_instance(info)
    exe.objc.host_objects[obj].update(state)
    return obj


def _string_value(exe, addr: int) -> bytes | None:
    if not addr:
        return None
    if exe.objc._is_cfstring(addr):
        return exe.objc._cfstring_bytes(addr)
    state = exe.objc.host_objects.get(addr)
    if state is not None:
        if "string" in state:
            return state["string"]
        if "path" in state:
            return state["path"]
    return None


def _bytes_arg(exe, addr: int) -> bytes:
    value = _string_value(exe, addr)
    if value is not None:
        return value
    return read_cstr(exe.memory, addr)


class FoundationRuntime:
    def __init__(self, exe) -> None:
        self.exe = exe
        self._main_bundle: int | None = None
        self._uuid_counter = 0

    def main_bundle(self) -> int:
        if self._main_bundle is None:
            self._main_bundle = _host_object(
                self.exe, "NSBundle", path=BUNDLE_PATH
            )
        return self._main_bundle

    def shims(self) -> dict:
        def cf_bundle_get_main(exe, _cpu, _mem):
            return exe.foundation.main_bundle()

        def cf_bundle_copy_url(exe, cpu, _mem):
            return _host_object(exe, "NSURL", path=BUNDLE_PATH)

        def cf_bundle_info_value(exe, cpu, _mem):
            key = _bytes_arg(exe, cpu.r[1]) if cpu.r[1] else b"CFBundleVersion"
            value = exe.uikit._bundle_info_value(key)
            if value is None:
                return 0
            return exe.objc.make_nsstring(value)

        def cf_url_copy_path(exe, cpu, _mem):
            url = cpu.r[0]
            state = exe.objc.host_objects.get(url, {})
            path = state.get("path", b"")
            return _host_object(exe, "NSString", string=path)

        def cf_string_get_cstring(exe, cpu, mem):
            text = _string_value(exe, cpu.r[0]) or b""
            buffer, size = cpu.r[1], cpu.r[2]
            if not buffer or size == 0:
                return 0
            if len(text) + 1 > size:
                return 0
            mem.write_bytes(buffer, text + b"\x00")
            return 1

        def cf_release(_exe, _cpu, _mem):
            return None

        def cf_retain(_exe, cpu, _mem):
            return cpu.r[0]

        def cf_string_encoding_to_ns(_exe, cpu, _mem):
            return 4 if cpu.r[0] in (0x08000100, 0x08000101) else 0

        def cf_iana_to_encoding(exe, cpu, _mem):
            text = _bytes_arg(exe, cpu.r[0]).lower()
            if text in (b"utf-8", b"utf8"):
                return 0x08000100
            if text in (b"ascii", b"us-ascii"):
                return 0x0600
            return 0

        def cf_string_compare(exe, cpu, _mem):
            left = _bytes_arg(exe, cpu.r[0])
            right = _bytes_arg(exe, cpu.r[1])
            return (left > right) - (left < right)

        def cf_dictionary_contains(exe, cpu, _mem):
            return 0

        def cf_dictionary_get(_exe, _cpu, _mem):
            return 0

        def cf_array_count(exe, cpu, _mem):
            state = exe.objc.host_objects.get(cpu.r[0], {})
            return len(state.get("items", []))

        def cf_array_get(exe, cpu, _mem):
            state = exe.objc.host_objects.get(cpu.r[0], {})
            items = state.get("items", [])
            index = cpu.r[1]
            return items[index] if 0 <= index < len(items) else 0

        def cn_copy_supported(_exe, _cpu, _mem):
            return 0

        def cn_copy_current(_exe, _cpu, _mem):
            return 0

        def sc_reachability_create(exe, cpu, _mem):
            return _host_object(exe, "SCNetworkReachability")

        def sc_reachability_set_callback(_exe, cpu, _mem):
            return 1

        def sc_reachability_get_flags(_exe, cpu, mem):
            if cpu.r[1]:
                mem.write32(cpu.r[1], 0)
            return 1

        def sc_reachability_noop(_exe, _cpu, _mem):
            return 1

        def cf_network_none(_exe, _cpu, _mem):
            return 0

        def ns_log(exe, cpu, _mem):
            text = _string_value(exe, cpu.r[0])
            logs = getattr(exe, "stdout", None)
            if text is not None and logs is not None:
                logs.append(text + b"\n")
            return None

        def dyld_image_count(_exe, _cpu, _mem):
            return 1

        def dyld_get_image_header(exe, _cpu, _mem):
            for seg in exe.image.segments:
                if seg.get("name") == "__TEXT":
                    return seg.get("vmaddr", 0)
            return 0

        def dyld_get_image_name(exe, _cpu, _mem):
            ptr = getattr(exe, "_dyld_image_name_ptr", 0)
            if not ptr:
                data = BUNDLE_PATH + b"/gangstar4"
                ptr = exe.alloc(len(data) + 1, 8)
                exe.memory.write_bytes(ptr, data + b"\x00")
                exe._dyld_image_name_ptr = ptr
            return ptr

        def dl_none(_exe, _cpu, _mem):
            return 0

        def cf_runloop_current(exe, _cpu, _mem):
            loop = getattr(exe, "_cf_runloop", 0)
            if not loop:
                loop = _host_object(exe, "NSRunLoop")
                exe._cf_runloop = loop
            return loop

        def cf_runloop_noop(_exe, _cpu, _mem):
            return None

        def cf_runloop_run_in_mode(_exe, _cpu, _mem):
            return 1  # kCFRunLoopRunFinished (single-threaded bring-up)

        def cf_runloop_source_create(exe, _cpu, _mem):
            return _host_object(exe, "CFRunLoopSource")

        def cf_absolute_time(_exe, cpu, _mem):
            bits = struct.unpack("<Q", struct.pack("<d", time.time()))[0]
            cpu.r[0] = bits & 0xFFFFFFFF
            cpu.r[1] = (bits >> 32) & 0xFFFFFFFF
            return None

        def cf_uuid_create(exe, _cpu, _mem):
            # Deterministic per-call UUID (fixed prefix + counter) for replay.
            exe.foundation._uuid_counter += 1
            raw = struct.pack(">QQ", 0x51534B5354555544, exe.foundation._uuid_counter)
            return _host_object(exe, "CFUUID", uuid=raw)

        def cf_uuid_create_string(exe, cpu, _mem):
            state = exe.objc.host_objects.get(cpu.r[1], {})
            raw = state.get("uuid", b"\x00" * 16).hex().upper()
            text = "-".join((raw[0:8], raw[8:12], raw[12:16], raw[16:20], raw[20:32]))
            return exe.objc.make_nsstring(text)

        def ns_home_directory(exe, _cpu, _mem):
            return _host_object(exe, "NSString", string=HOME_PATH)

        def ns_temporary_directory(exe, _cpu, _mem):
            return _host_object(exe, "NSString", string=HOME_PATH + b"/tmp")

        def ns_search_paths(exe, cpu, _mem):
            directory = cpu.r[0]
            suffixes = {
                5: b"/Library",
                9: b"/Documents",
                12: b"/Desktop",
                13: b"/Library/Caches",
                14: b"/Library/Application Support",
                15: b"/Downloads",
            }
            path = HOME_PATH + suffixes.get(directory, b"")
            item = _host_object(exe, "NSString", string=path)
            return _host_object(exe, "NSArray", items=[item])

        return {
            "_CFBundleGetMainBundle": cf_bundle_get_main,
            "_CFBundleCopyBundleURL": cf_bundle_copy_url,
            "_CFBundleGetValueForInfoDictionaryKey": cf_bundle_info_value,
            "_CFURLCopyFileSystemPath": cf_url_copy_path,
            "_CFStringGetCString": cf_string_get_cstring,
            "_CFUUIDCreate": cf_uuid_create,
            "_CFUUIDCreateString": cf_uuid_create_string,
            "_CFRelease": cf_release,
            "_CFRetain": cf_retain,
            "_CFStringConvertEncodingToNSStringEncoding": cf_string_encoding_to_ns,
            "_CFStringConvertIANACharSetNameToEncoding": cf_iana_to_encoding,
            "_CFStringCompare": cf_string_compare,
            "_CFDictionaryContainsKey": cf_dictionary_contains,
            "_CFDictionaryGetValue": cf_dictionary_get,
            "_CFArrayGetCount": cf_array_count,
            "_CFArrayGetValueAtIndex": cf_array_get,
            "_NSHomeDirectory": ns_home_directory,
            "_NSTemporaryDirectory": ns_temporary_directory,
            "_NSSearchPathForDirectoriesInDomains": ns_search_paths,
            "_CNCopySupportedInterfaces": cn_copy_supported,
            "_CNCopyCurrentNetworkInfo": cn_copy_current,
            "_SCNetworkReachabilityCreateWithAddress": sc_reachability_create,
            "_SCNetworkReachabilityCreateWithName": sc_reachability_create,
            "_SCNetworkReachabilitySetCallback": sc_reachability_set_callback,
            "_SCNetworkReachabilityScheduleWithRunLoop": sc_reachability_noop,
            "_SCNetworkReachabilityUnscheduleFromRunLoop": sc_reachability_noop,
            "_SCNetworkReachabilityGetFlags": sc_reachability_get_flags,
            "_CFNetworkCopyProxiesForURL": cf_network_none,
            "_CFNetworkCopyProxiesForAutoConfigurationScript": cf_network_none,
            "_CFNetworkCopySystemProxySettings": cf_network_none,
            "_NSLog": ns_log,
            "__dyld_image_count": dyld_image_count,
            "__dyld_get_image_header": dyld_get_image_header,
            "__dyld_get_image_name": dyld_get_image_name,
            "_dlopen": dl_none,
            "_dlsym": dl_none,
            "_dlclose": dl_none,
            "_CFRunLoopGetCurrent": cf_runloop_current,
            "_CFRunLoopAddSource": cf_runloop_noop,
            "_CFRunLoopRun": cf_runloop_noop,
            "_CFRunLoopRunInMode": cf_runloop_run_in_mode,
            "_CFRunLoopSourceCreate": cf_runloop_source_create,
            "_CFRunLoopStop": cf_runloop_noop,
            "_CFAbsoluteTimeGetCurrent": cf_absolute_time,
        }
