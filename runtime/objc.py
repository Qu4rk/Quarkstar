"""Minimal Objective-C 2.0 guest metadata registry and message dispatch shims.

The target binary is a 32-bit modern-ABI Objective-C Mach-O: classes are
``class_t`` objects whose ``bits`` field at +16 points at ``class_ro_t``; method
lists carry an ``entsizeAndFlags`` header. This module parses the guest's
``__objc_classlist`` / ``__objc_catlist`` metadata, registers host classes for
bound external ``_OBJC_CLASS_$_*`` symbols, and dispatches ``objc_msgSend`` to
guest IMPs or minimal host-side support for Foundation/UIKit objects.
"""

from __future__ import annotations

from dataclasses import dataclass, field

from runtime.libc import read_cstr


_NOT_HANDLED = object()


def _host_array(target, items: list[int]) -> int:
    runtime = target.objc if hasattr(target, "objc") else target
    info = runtime._ensure_host_class("NSArray")
    obj = runtime.alloc_instance(info)
    runtime.host_objects[obj] = {
        "class": info,
        "host": True,
        "items": items,
    }
    return obj


@dataclass
class ObjcClass:
    name: str
    va: int
    meta_va: int
    host: bool = False
    super_va: int = 0
    super_name: str | None = None
    super: "ObjcClass | None" = None
    instance_size: int = 0
    methods: dict[str, int] = field(default_factory=dict)
    class_methods: dict[str, int] = field(default_factory=dict)


class ObjcRuntime:
    def __init__(self, exe) -> None:
        self.exe = exe
        self.memory = exe.memory
        self.classes: dict[str, ObjcClass] = {}
        self.classes_by_va: dict[int, ObjcClass] = {}
        self.meta_by_va: dict[int, ObjcClass] = {}
        self.host_objects: dict[int, dict] = {}
        self.missing_selectors: list[str] = []
        self.trace_selectors = False
        self.trace_log: list[tuple] = []
        self._host_class_cache: dict[str, ObjcClass] = {}
        self._bind_by_addr = {
            b["address"]: b.get("symbol", "")
            for b in getattr(exe.image, "binds", [])
            if b.get("address") is not None
        }
        self._parse_guest_metadata()
        self._register_bound_host_classes()
        self._link_superclasses()

    # ---- metadata parsing ------------------------------------------------

    def _section(self, name: str) -> dict | None:
        for section in getattr(self.exe.image, "sections", []):
            if section.get("sectname") == name:
                return section
        return None

    def _section_pointers(self, name: str) -> list[int]:
        section = self._section(name)
        if not section or not section.get("size"):
            return []
        data = self.memory.read_bytes(section["addr"], section["size"])
        return [
            int.from_bytes(data[i : i + 4], "little")
            for i in range(0, len(data) - 3, 4)
        ]

    def _read_u32(self, addr: int) -> int:
        try:
            return self.memory.read32(addr)
        except Exception:
            return 0

    def _read_name(self, addr: int) -> str | None:
        if not addr:
            return None
        try:
            return read_cstr(self.memory, addr, 512).decode("utf-8", "replace")
        except Exception:
            return None

    def _method_list(self, va: int) -> dict[str, int]:
        methods: dict[str, int] = {}
        if not va:
            return methods
        flags = self._read_u32(va)
        count = self._read_u32(va + 4)
        entsize = flags & ~0x3
        if entsize < 12 or entsize > 64 or count > 20000:
            return methods
        for i in range(count):
            base = va + 8 + i * entsize
            sel_va = self._read_u32(base)
            imp = self._read_u32(base + 8)
            name = self._read_name(sel_va)
            if name and imp:
                methods[name] = imp
        return methods

    def _class_ro(self, class_va: int) -> dict | None:
        if not class_va:
            return None
        data_va = self._read_u32(class_va + 16)
        if not data_va:
            return None
        name = self._read_name(self._read_u32(data_va + 16))
        if not name:
            return None
        return {
            "name": name,
            "instance_size": self._read_u32(data_va + 8),
            "methods": self._method_list(self._read_u32(data_va + 20)),
        }

    def _bind_class_name(self, addr: int) -> str | None:
        symbol = self._bind_by_addr.get(addr, "")
        for prefix in ("_OBJC_CLASS_$_", "_OBJC_METACLASS_$_"):
            if symbol.startswith(prefix):
                return symbol[len(prefix) :]
        return None

    def _parse_guest_metadata(self) -> None:
        for class_va in self._section_pointers("__objc_classlist"):
            if not class_va:
                continue
            ro = self._class_ro(class_va)
            if not ro:
                continue
            isa_va = self._read_u32(class_va)
            meta_ro = self._class_ro(isa_va)
            super_va = self._read_u32(class_va + 4)
            super_name = self._read_name(
                self._read_u32(super_va + 16) if super_va else 0
            )
            if not super_name:
                super_name = self._bind_class_name(class_va + 4)
            info = ObjcClass(
                name=ro["name"],
                va=class_va,
                meta_va=isa_va,
                super_va=super_va,
                super_name=super_name,
                instance_size=ro["instance_size"],
                methods=dict(ro["methods"]),
                class_methods=dict(meta_ro["methods"]) if meta_ro else {},
            )
            self.classes[info.name] = info
            self.classes_by_va[class_va] = info
            if isa_va:
                self.meta_by_va[isa_va] = info

        for cat_va in self._section_pointers("__objc_catlist"):
            if not cat_va:
                continue
            cls_va = self._read_u32(cat_va + 4)
            cls_name = self._bind_class_name(cat_va + 4)
            if not cls_name and cls_va:
                ro = self._class_ro(cls_va)
                cls_name = ro["name"] if ro else None
            target = self.classes.get(cls_name or "")
            if target is None:
                continue
            target.methods.update(
                self._method_list(self._read_u32(cat_va + 8))
            )
            target.class_methods.update(
                self._method_list(self._read_u32(cat_va + 12))
            )

    def _new_host_class(self, name: str) -> ObjcClass:
        meta_va = self.exe.alloc(0x40, 8)
        class_va = self.exe.alloc(0x40, 8)
        self.memory.write32(class_va, meta_va)
        self.memory.write32(meta_va, 0)
        info = ObjcClass(
            name=name,
            va=class_va,
            meta_va=meta_va,
            host=True,
        )
        self.classes[name] = info
        self.classes_by_va[class_va] = info
        self.meta_by_va[meta_va] = info
        return info

    def _register_bound_host_classes(self) -> None:
        names = set()
        for symbol in self._bind_by_addr.values():
            if symbol.startswith("_OBJC_CLASS_$_"):
                names.add(symbol[len("_OBJC_CLASS_$_") :])
        for name in sorted(names):
            if name not in self.classes:
                self._new_host_class(name)
        if "NSObject" not in self.classes:
            self._new_host_class("NSObject")

    def _ensure_host_class(self, name: str) -> ObjcClass:
        if name in self.classes:
            return self.classes[name]
        return self._new_host_class(name)

    def _link_superclasses(self) -> None:
        for info in list(self.classes.values()):
            if info.super is not None:
                continue
            target = None
            if info.super_va and info.super_va in self.classes_by_va:
                target = self.classes_by_va[info.super_va]
            elif info.super_name:
                target = self._ensure_host_class(info.super_name)
            if target is not info:
                info.super = target

    # ---- symbol / class helpers -----------------------------------------

    def resolve_symbol(self, symbol: str) -> int | None:
        if symbol.startswith("_OBJC_CLASS_$_"):
            name = symbol[len("_OBJC_CLASS_$_") :]
            return self._ensure_host_class(name).va
        if symbol.startswith("_OBJC_METACLASS_$_"):
            name = symbol[len("_OBJC_METACLASS_$_") :]
            info = self._ensure_host_class(name)
            return info.meta_va
        return None

    def _is_cfstring(self, addr: int) -> bool:
        sec = self._section("__cfstring")
        if not sec or not addr:
            return False
        return sec["addr"] <= addr < sec["addr"] + sec["size"] and ((addr - sec["addr"]) % 4 == 0)

    def _cfstring_bytes(self, addr: int) -> bytes:
        try:
            flags = self._read_u32(addr + 4)
            cstr_ptr = self._read_u32(addr + 8)
            length = self._read_u32(addr + 12)
            if cstr_ptr and 0 < length < (1 << 20):
                return read_cstr(self.memory, cstr_ptr, length + 1)[:length]
        except Exception:
            pass
        return b""

    def class_for_object(self, obj: int) -> ObjcClass | None:
        if not obj:
            return None
        if self._is_cfstring(obj):
            return self._ensure_host_class("NSString")
        if obj in self.classes_by_va:
            return self.classes_by_va[obj]
        if obj in self.host_objects:
            return self.host_objects[obj].get("class")
        isa = self._read_u32(obj)
        if isa in self.classes_by_va:
            return self.classes_by_va[isa]
        if isa in self.meta_by_va:
            return self.meta_by_va[isa]
        return None

    def alloc_instance(self, info: ObjcClass) -> int:
        size = max(int(info.instance_size) if info.instance_size else 0, 0x40)
        obj = self.exe.alloc(size, 8)
        self.memory.write32(obj, info.va)
        self.host_objects[obj] = {"class": info, "host": info.host}
        return obj

    def _lookup(self, info: ObjcClass | None, selector: str, class_method: bool) -> int | None:
        seen = set()
        while info is not None and id(info) not in seen:
            seen.add(id(info))
            table = info.class_methods if class_method else info.methods
            imp = table.get(selector)
            if imp:
                return imp
            info = info.super
        return None

    # ---- message dispatch -----------------------------------------------

    def _is_class_object(self, receiver: int) -> bool:
        return receiver in self.classes_by_va or receiver in self.meta_by_va

    def msg_send(self, cpu, kind: str = "msg") -> dict | None:
        mem = self.memory
        if kind == "super2":
            super_ptr = cpu.r[0]
            receiver = self._read_u32(super_ptr)
            start_class = self._read_u32(super_ptr + 4)
            selector_ptr = cpu.r[1]
            cpu.r[0] = receiver
            start_info = self.classes_by_va.get(start_class) or self.meta_by_va.get(start_class)
            is_class_msg = self._is_class_object(receiver)
            receiver_info = self.class_for_object(receiver) or start_info
            if start_info is not None and start_info.super is not None:
                lookup_start = start_info.super
            else:
                lookup_start = start_info
            class_method = is_class_msg
        else:
            selector_ptr = cpu.r[1]
            if kind == "stret":
                receiver = cpu.r[1]
                selector_ptr = cpu.r[2]
            else:
                receiver = cpu.r[0]
            if not receiver:
                return 0
            is_class_msg = self._is_class_object(receiver)
            receiver_info = self.class_for_object(receiver)
            if receiver_info is None:
                self._note_missing(f"<unknown-receiver:{receiver:#x}>")
                return 0
            lookup_start = receiver_info
            class_method = is_class_msg

        selector = self._read_name(selector_ptr) or ""
        imp = self._lookup(lookup_start, selector, class_method)
        if self.trace_selectors:
            self.trace_log.append(
                (receiver, selector, imp, cpu.r[2], cpu.r[3], cpu.r[14])
            )
        if imp is not None:
            return {"pc": imp & ~1}
        result = self._host_fallback(
            receiver, receiver_info, selector, class_method, cpu, kind
        )
        return result

    def _note_missing(self, selector: str) -> None:
        if selector not in self.missing_selectors:
            self.missing_selectors.append(selector)

    def _host_fallback(self, receiver, info, selector, is_class, cpu, kind):
        mem = self.memory
        sp = cpu.r[13]
        stack_args = [mem.read32((sp + 4 * i) & 0xFFFFFFFF) for i in range(8)] if sp else [0] * 8
        if kind == "stret":
            args = [cpu.r[1], cpu.r[2], cpu.r[3]] + stack_args
        else:
            args = [cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]] + stack_args
        if self._is_cfstring(receiver) and receiver not in self.host_objects:
            info = self._ensure_host_class("NSString")
            self.host_objects[receiver] = {
                "class": info,
                "host": True,
                "string": self._cfstring_bytes(receiver),
                "cfstring": True,
            }
        if selector in ("alloc", "allocWithZone:", "new"):
            return self.alloc_instance(info)
        if selector == "class":
            if is_class:
                return info.va
            return self._read_u32(receiver)
        if selector in ("superclass",):
            return info.super.va if info and info.super else 0
        if selector in ("respondsToSelector:",):
            sel = self._read_name(args[2] if len(args) > 2 else 0) or ""
            if self._lookup(info, sel, is_class) is not None:
                return 1
            return 0
        if selector == "isKindOfClass:":
            other_va = args[2] if len(args) > 2 else 0
            cur = info
            while cur is not None:
                if cur.va == other_va:
                    return 1
                cur = cur.super
            return 0
        if selector in ("isMemberOfClass:",):
            return 1 if (len(args) > 2 and args[2] == info.va) else 0
        if selector in ("retain", "autorelease", "retainAutorelease",
                        "retainAutoreleaseReturnValue", "autoreleaseReturnValue",
                        "retainAutoreleasedReturnValue", "self"):
            return receiver if kind != "stret" else receiver
        if selector.startswith("init"):
            self._init_host_object(receiver, selector, args)
            return receiver if kind != "stret" else receiver
        if selector in ("release", "dealloc", "drain", "finalize"):
            self.host_objects.pop(receiver, None)
            return None
        if selector in ("hash",):
            return receiver
        if selector in ("isEqual:", "isEqualToString:"):
            other = args[2] if len(args) > 2 else 0
            return 1 if other == receiver else 0
        if info is not None and info.name in ("NSString", "NSMutableString"):
            result = self._string_fallback(receiver, selector, args, cpu, kind)
            if result is not _NOT_HANDLED:
                return result
        if info is not None and info.name == "NSURL":
            result = self._url_fallback(receiver, selector, args, kind)
            if result is not _NOT_HANDLED:
                return result
        if info is not None and info.name in (
            "NSArray", "NSMutableArray", "NSSet", "NSMutableSet", "NSDictionary",
            "NSMutableDictionary",
        ):
            result = self._collection_fallback(receiver, info, selector, args, cpu, kind)
            if result is not _NOT_HANDLED:
                return result
        uikit = getattr(self.exe, "uikit", None)
        if uikit is not None and info is not None:
            result = uikit.handle_fallback(
                receiver, info, selector, is_class, args, kind, cpu,
                is_stret=(kind == "stret"),
            )
            if result is not _NOT_HANDLED:
                return result
        if selector in ("description", "debugDescription"):
            if info is not None and "string" in self.host_objects.get(receiver, {}):
                return receiver
            return self.make_nsstring(info.name if info else "")
        if selector in ("timeIntervalSince1970",):
            return 0
        if selector in ("count", "length", "integerValue", "intValue", "unsignedIntValue"):
            return 0
        if selector in ("BOOLValue",):
            return 0
        if selector in ("objectAtIndex:", "objectForKey:"):
            return 0
        if selector in ("mutableCopy", "copy"):
            return receiver
        if selector in ("respondsToSelector:withObject:",):
            return 0
        if selector in ("addObject:", "removeObject:", "removeAllObjects",
                        "addSubview:", "removeFromSuperview", "setNeedsDisplay",
                        "setHidden:", "setFrame:", "addTarget:action:forControlEvents:"):
            return None
        self._note_missing(f"{info.name}.{selector}")
        return 0

    def _host_bytes(self, addr: int) -> bytes:
        if self._is_cfstring(addr):
            return self._cfstring_bytes(addr)
        state = self.host_objects.get(addr)
        if state is not None:
            if "string" in state:
                return state["string"]
            if "path" in state:
                return state["path"]
            if "items" in state:
                return b""
        if addr in self.classes_by_va:
            return b""
        try:
            return read_cstr(self.memory, addr)
        except Exception:
            return b""

    def _new_string(self, data: bytes) -> int:
        info = self._ensure_host_class("NSString")
        obj = self.alloc_instance(info)
        self.host_objects[obj] = {
            "class": info,
            "host": True,
            "string": data,
        }
        return obj

    def _guest_cstring(self, data: bytes) -> int:
        addr = self.exe.alloc(len(data) + 1, 8)
        self.memory.write_bytes(addr, data + b"\x00")
        return addr

    def _string_fallback(self, receiver, selector, args, cpu, kind):
        is_class = receiver in self.classes_by_va or receiver in self.meta_by_va
        if is_class:
            if selector in ("alloc", "new"):
                return self.alloc_instance(self.classes_by_va[receiver])
            if selector == "pathWithComponents:":
                arr = self.host_objects.get(args[2] if len(args) > 2 else 0, {})
                parts = [self._host_bytes(item) for item in arr.get("items", [])]
                if parts and parts[0].startswith(b"/"):
                    path = b"/" + b"/".join(part.strip(b"/") for part in parts[1:] if part)
                    if len(parts) == 1:
                        path = parts[0]
                else:
                    path = b"/".join(part.strip(b"/") for part in parts if part)
                return self._new_string(path)
            if selector in ("string", "stringWithString:"):
                value = self._host_bytes(args[2]) if selector.endswith(":") and len(args) > 2 else b""
                return self._new_string(value)
            if selector in ("stringWithUTF8String:", "stringWithCString:encoding:"):
                value = self._host_bytes(args[2]) if len(args) > 2 and args[2] else b""
                return self._new_string(value)
            if selector == "stringWithFormat:":
                return self._new_string(self._host_bytes(args[2]) if len(args) > 2 else b"")
            return _NOT_HANDLED
        state = self.host_objects.get(receiver)
        if state is None or "string" not in state:
            return _NOT_HANDLED
        data = state["string"]
        if selector in ("UTF8String", "fileSystemRepresentation", "cString"):
            if "c_buffer" not in state:
                state["c_buffer"] = self._guest_cstring(data)
            return state["c_buffer"]
        if selector in ("cStringUsingEncoding:", "fileSystemRepresentation"):
            if "c_buffer" not in state:
                state["c_buffer"] = self._guest_cstring(data)
            return state["c_buffer"]
        if selector in ("getCString:maxLength:encoding:", "getCString:maxLength:"):
            buffer, maxlen = args[2], args[3]
            if not buffer or maxlen <= 0 or len(data) + 1 > maxlen:
                return 0
            self.memory.write_bytes(buffer, data + b"\x00")
            return 1
        if selector in ("length",):
            return len(data)
        if selector in ("isEqualToString:", "isEqual:"):
            return 1 if args[2] and self._host_bytes(args[2]) == data else 0
        if selector in ("compare:",):
            other = self._host_bytes(args[2]) if len(args) > 2 else b""
            return (data > other) - (data < other)
        if selector in ("hasPrefix:", "hasSuffix:", "containsString:"):
            other = self._host_bytes(args[2]) if len(args) > 2 else b""
            if selector == "hasPrefix:":
                return 1 if data.startswith(other) else 0
            if selector == "hasSuffix:":
                return 1 if data.endswith(other) else 0
            return 1 if other in data else 0
        if selector in ("stringByAppendingString:",):
            return self._new_string(data + self._host_bytes(args[2]))
        if selector in ("stringByAppendingPathComponent:",):
            extra = self._host_bytes(args[2])
            if data.endswith(b"/"):
                return self._new_string(data + extra)
            return self._new_string(data + b"/" + extra)
        if selector in ("lastPathComponent",):
            return self._new_string(data.rsplit(b"/", 1)[-1])
        if selector in ("pathExtension",):
            part = data.rsplit(b"/", 1)[-1]
            return self._new_string(part.rsplit(b".", 1)[-1] if b"." in part else b"")
        if selector in ("stringByDeletingLastPathComponent",):
            head = data.rsplit(b"/", 1)[0] or b"/"
            return self._new_string(head)
        if selector in ("stringByDeletingPathExtension",):
            head = data.rsplit(b"/", 1)[0]
            base = data.rsplit(b"/", 1)[-1]
            if b"." in base:
                base = base.rsplit(b".", 1)[0]
            return self._new_string((head + b"/" if head else b"") + base)
        if selector in ("componentsSeparatedByString:",):
            sep = self._host_bytes(args[2])
            items = []
            for part in (data.split(sep) if sep else [data]):
                items.append(self._new_string(part))
            return _host_array(self, items)
        if selector in ("copy", "mutableCopy", "autorelease", "retain"):
            return receiver
        if selector in ("release", "dealloc"):
            return None
        if selector in ("initWithUTF8String:", "initWithCString:encoding:",
                        "initWithString:", "initWithFormat:"):
            value = self._host_bytes(args[2]) if len(args) > 2 and args[2] else b""
            state["string"] = value
            return receiver
        return _NOT_HANDLED

    def _url_fallback(self, receiver, selector, args, kind):
        state = self.host_objects.get(receiver, {})
        if selector == "alloc":
            return self.alloc_instance(self.classes_by_va[receiver])
        if selector in ("path", "relativePath"):
            return self._new_string(state.get("path", b""))
        if selector in ("absoluteString", "description"):
            return self._new_string(state.get("path", b""))
        if selector in ("fileSystemRepresentation",):
            return self._guest_cstring(state.get("path", b""))
        if selector in ("initWithString:", "initFileURLWithPath:"):
            state["path"] = self._host_bytes(args[2]) if len(args) > 2 else b""
            return receiver
        if selector == "lastPathComponent":
            return self._new_string(state.get("path", b"").rsplit(b"/", 1)[-1])
        if selector == "pathExtension":
            part = state.get("path", b"").rsplit(b"/", 1)[-1]
            return self._new_string(part.rsplit(b".", 1)[-1] if b"." in part else b"")
        if selector in ("copy", "autorelease", "retain"):
            return receiver
        if selector in ("release", "dealloc"):
            return None
        return _NOT_HANDLED

    def _collection_fallback(self, receiver, info, selector, args, cpu, kind):
        state = self.host_objects.get(receiver)
        is_class = receiver in self.classes_by_va or receiver in self.meta_by_va
        if is_class:
            if selector in ("alloc", "array", "dictionary", "set", "new"):
                obj = self.alloc_instance(info)
                if info.name in ("NSArray", "NSMutableArray", "NSSet", "NSMutableSet"):
                    self.host_objects[obj]["items"] = []
                elif info.name in ("NSDictionary", "NSMutableDictionary"):
                    self.host_objects[obj]["dict"] = {}
                return obj
            if selector == "arrayWithObjects:":
                # Variadic array constructor not fully modelled; return empty.
                obj = self.alloc_instance(info)
                self.host_objects[obj]["items"] = []
                return obj
            if selector == "arrayWithObjects:count:":
                ptr = args[2] if len(args) > 2 else 0
                count = args[3] if len(args) > 3 else 0
                items = []
                if ptr and count:
                    items = [self.memory.read32(ptr + 4 * i) for i in range(count)]
                return _host_array(self, items)
            if selector in ("arrayWithObject:",):
                return _host_array(self, [args[2]] if len(args) > 2 else [])
            if selector in ("arrayWithArray:",):
                other = self.host_objects.get(args[2] if len(args) > 2 else 0, {})
                return _host_array(self, list(other.get("items", [])))
            if selector in ("arrayWithCapacity:",):
                return _host_array(self, [])
            return _NOT_HANDLED
        if selector in ("count",):
            if "items" in state:
                return len(state["items"])
            if "dict" in state:
                return len(state["dict"])
        if selector in ("objectAtIndex:", "objectAtIndexes:"):
            index = args[2] if len(args) > 2 else 0
            items = state.get("items", [])
            return items[index] if 0 <= index < len(items) else 0
        if selector == "objectForKey:":
            key = self._host_bytes(args[2]) if len(args) > 2 else b""
            return state.get("dict", {}).get(key, 0)
        if selector == "allKeys":
            result = _host_array(self, [])
            items = []
            for key in state.get("dict", {}):
                items.append(self.make_nsstring(key))
            self.host_objects[result]["items"] = items
            return result
        if selector == "allObjects":
            return _host_array(self, list(state.get("items", state.get("dict", {}).values())))
        if selector in ("lastObject",):
            items = state.get("items", [])
            return items[-1] if items else 0
        if selector in ("firstObject",):
            items = state.get("items", [])
            return items[0] if items else 0
        if selector in ("addObject:", "addObjectsFromArray:"):
            if "items" in state:
                if selector == "addObject:":
                    state["items"].append(args[2] if len(args) > 2 else 0)
                else:
                    other = self.host_objects.get(args[2], {})
                    state["items"].extend(other.get("items", []))
            return None
        if selector in ("setObject:forKey:",):
            key = self._host_bytes(args[3]) if len(args) > 3 else b""
            state.setdefault("dict", {})[key] = args[2] if len(args) > 2 else 0
            return None
        if selector in ("removeObjectForKey:",):
            key = self._host_bytes(args[2]) if len(args) > 2 else b""
            state.get("dict", {}).pop(key, None)
            return None
        if selector in ("removeAllObjects",):
            if "items" in state:
                state["items"] = []
            if "dict" in state:
                state["dict"] = {}
            return None
        if selector in ("containsObject:",):
            return 1 if args[2] in state.get("items", []) else 0
        if selector in ("indexOfObject:",):
            try:
                return state.get("items", []).index(args[2])
            except ValueError:
                return 0x7FFFFFFF
        if selector in ("arrayByAddingObject:",):
            obj = _host_array(self, list(state.get("items", [])) + [args[2]])
            return obj
        if selector in ("copy", "mutableCopy", "autorelease", "retain", "init"):
            return receiver
        if selector in ("release", "dealloc"):
            return None
        return _NOT_HANDLED

    def _init_host_object(self, receiver: int, selector: str, args: list[int]) -> None:
        state = self.host_objects.get(receiver)
        if state is None:
            return
        cls_name = state["class"].name
        if cls_name in ("NSString", "NSMutableString"):
            if "CString" in selector and len(args) > 2 and args[2]:
                state["string"] = read_cstr(self.memory, args[2])
            elif "UTF8String" in selector and len(args) > 2 and args[2]:
                state["string"] = read_cstr(self.memory, args[2])
            elif "Format" in selector or "format" in selector:
                state["string"] = b""
            elif "String" in selector and len(args) > 2 and args[2]:
                state["string"] = self._nsstring_bytes(args[2])

    def _nsstring_bytes(self, addr: int) -> bytes:
        if not addr:
            return b""
        if self._is_cfstring(addr):
            return self._cfstring_bytes(addr)
        state = self.host_objects.get(addr)
        if state and "string" in state:
            return state["string"]
        if addr in self.classes_by_va:
            return b""
        try:
            return read_cstr(self.memory, addr)
        except Exception:
            return b""

    def make_nsdict(self, mapping: dict[bytes, int]) -> int:
        info = self._ensure_host_class("NSDictionary")
        obj = self.alloc_instance(info)
        self.host_objects[obj] = {
            "class": info,
            "host": True,
            "dict": dict(mapping),
        }
        return obj

    def make_nsstring(self, text: str | bytes) -> int:
        info = self._ensure_host_class("NSString")
        obj = self.alloc_instance(info)
        self.host_objects[obj] = {
            "class": info,
            "host": True,
            "string": text.encode() if isinstance(text, str) else text,
        }
        return obj

    # ---- C runtime helper shims -----------------------------------------

    def shims(self) -> dict:
        def msg_send(exe, cpu, _mem):
            return exe.objc.msg_send(cpu, "msg")

        def msg_send_stret(exe, cpu, _mem):
            return exe.objc.msg_send(cpu, "stret")

        def msg_send_super2(exe, cpu, _mem):
            return exe.objc.msg_send(cpu, "super2")

        def objc_get_class(exe, cpu, _mem):
            name = read_cstr(exe.memory, cpu.r[0]).decode("utf-8", "replace")
            info = exe.objc.classes.get(name)
            return info.va if info else 0

        def sel_register_name(_exe, cpu, _mem):
            return cpu.r[0]

        def retain(_exe, cpu, _mem):
            return cpu.r[0]

        def release(_exe, _cpu, _mem):
            return None

        def class_get_method_impl(exe, cpu, _mem):
            cls_va, sel_ptr = cpu.r[0], cpu.r[1]
            info = exe.objc.classes_by_va.get(cls_va) or exe.objc.meta_by_va.get(cls_va)
            sel = exe.objc._read_name(sel_ptr) or ""
            imp = exe.objc._lookup(info, sel, False)
            return imp or 0

        def class_responds(exe, cpu, _mem):
            cls_va, sel_ptr = cpu.r[0], cpu.r[1]
            info = exe.objc.classes_by_va.get(cls_va) or exe.objc.meta_by_va.get(cls_va)
            sel = exe.objc._read_name(sel_ptr) or ""
            return 1 if exe.objc._lookup(info, sel, False) else 0

        def store_strong(exe, cpu, _mem):
            if cpu.r[0]:
                exe.memory.write32(cpu.r[0], cpu.r[1])
            return None

        def get_property(exe, cpu, _mem):
            offset = cpu.r[2]
            return exe.memory.read32((cpu.r[0] + offset) & 0xFFFFFFFF)

        def set_property(exe, cpu, _mem):
            offset = cpu.r[2]
            exe.memory.write32((cpu.r[0] + offset) & 0xFFFFFFFF, cpu.r[3])
            return None

        def copy_struct(exe, cpu, _mem):
            dst, src, size = cpu.r[0], cpu.r[1], cpu.r[2]
            if size:
                exe.memory.write_bytes(dst, exe.memory.read_bytes(src, size))
            return None

        def begin_catch(_exe, cpu, _mem):
            return cpu.r[0]

        def end_catch(_exe, _cpu, _mem):
            return None

        def sync_enter(_exe, _cpu, _mem):
            return 0

        def sync_exit(_exe, _cpu, _mem):
            return 0

        def noop(_exe, _cpu, _mem):
            return None

        def exception_throw(_exe, cpu, _mem):
            raise RuntimeError(f"guest Objective-C exception at 0x{cpu.r[0]:08x}")

        return {
            "_objc_msgSend": msg_send,
            "_objc_msgSend_stret": msg_send_stret,
            "_objc_msgSendSuper2": msg_send_super2,
            "_objc_getClass": objc_get_class,
            "_sel_registerName": sel_register_name,
            "_objc_retain": retain,
            "_objc_retainAutorelease": retain,
            "_objc_retainAutoreleaseReturnValue": retain,
            "_objc_retainAutoreleasedReturnValue": retain,
            "_objc_autorelease": retain,
            "_objc_autoreleaseReturnValue": retain,
            "_objc_retainBlock": retain,
            "_objc_release": release,
            "_objc_storeStrong": store_strong,
            "_objc_getProperty": get_property,
            "_objc_setProperty": set_property,
            "_objc_setProperty_nonatomic": set_property,
            "_objc_copyStruct": copy_struct,
            "_objc_begin_catch": begin_catch,
            "_objc_end_catch": end_catch,
            "_objc_sync_enter": sync_enter,
            "_objc_sync_exit": sync_exit,
            "_objc_enumerationMutation": noop,
            "_objc_terminate": noop,
            "_class_getMethodImplementation": class_get_method_impl,
            "_class_respondsToSelector": class_responds,
            "_objc_exception_throw": exception_throw,
            "_objc_exception_rethrow": exception_throw,
        }
