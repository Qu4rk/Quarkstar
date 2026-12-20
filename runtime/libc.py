"""Host shims for the Darwin/libc surface reached by the guest runtime.

These shims operate only through guest memory and guest allocations. They are
the host side of ``GuestExecutor`` import dispatch: each handler receives
``(exe, cpu, memory)`` and returns an ``int`` (placed in r0), a register-update
dict, or ``None``.
"""

from __future__ import annotations

import re
import struct


def read_cstr(mem, addr: int, max_len: int = 1 << 20) -> bytes:
    """Read a NUL-terminated byte string from guest memory."""
    if not addr:
        return b""
    out = bytearray()
    while len(out) < max_len:
        byte = mem.read8((addr + len(out)) & 0xFFFFFFFF)
        if byte == 0:
            break
        out.append(byte)
    return bytes(out)


def _alloc(mem, exe, size: int) -> int:
    size = max(0, int(size))
    addr = exe.alloc(size, 8)
    sizes = getattr(exe, "_libc_alloc_sizes", None)
    if sizes is None:
        sizes = {}
        exe._libc_alloc_sizes = sizes
    sizes[addr] = size
    return addr


def _signed(value: int) -> int:
    return value - 0x100000000 if value & 0x80000000 else value


def _parse_int(text: bytes, base: int):
    index = 0
    while index < len(text) and text[index] in b" \t\r\n\f\v":
        index += 1
    negative = False
    if index < len(text) and text[index] in (ord("+"), ord("-")):
        negative = text[index] == ord("-")
        index += 1
    if base == 0:
        if text[index : index + 2].lower() == b"0x":
            base = 16
            index += 2
        elif index < len(text) and text[index] == ord("0"):
            base = 8
        else:
            base = 10
    elif base == 16 and text[index : index + 2].lower() == b"0x":
        index += 2
    digits = b"0123456789abcdefghijklmnopqrstuvwxyz"
    value = 0
    start = index
    while index < len(text):
        ch = text[index]
        if ord("A") <= ch <= ord("Z"):
            ch = ch + 32
        try:
            digit = digits.index(ch)
        except ValueError:
            break
        if digit >= base:
            break
        value = value * base + digit
        index += 1
    if index == start:
        return 0, 0, False
    return (-value if negative else value), index, True


_FLOAT_RE = re.compile(rb"[+-]?(?:(?:\d+(?:\.\d*)?)|(?:\.\d+))(?:[eE][+-]?\d+)?")


def _parse_float_prefix(text: bytes):
    """Parse a leading float from *text*; return (value, consumed, ok)."""
    m = _FLOAT_RE.match(text)
    if m is not None:
        try:
            return float(m.group().decode("ascii")), m.end(), True
        except ValueError:
            return 0.0, 0, False
    lower = text.lower()
    for token, value in ((b"infinity", float("inf")), (b"inf", float("inf")),
                         (b"nan", float("nan"))):
        if lower.startswith(token):
            return value, len(token), True
    return 0.0, 0, False


def libc_shims() -> dict:
    def strlen(_exe, cpu, mem):
        addr = cpu.r[0]
        length = 0
        while mem.read8((addr + length) & 0xFFFFFFFF) != 0:
            length += 1
        return length

    def strcmp(_exe, cpu, mem):
        left = read_cstr(mem, cpu.r[0])
        right = read_cstr(mem, cpu.r[1])
        return (left > right) - (left < right)

    def strncmp(_exe, cpu, mem):
        count = cpu.r[2]
        left = read_cstr(mem, cpu.r[0], count)
        right = read_cstr(mem, cpu.r[1], count)
        left = left[:count].ljust(count, b"\x00") if len(left) < count else left
        right = right[:count].ljust(count, b"\x00") if len(right) < count else right
        return (left > right) - (left < right)

    def strcasecmp(_exe, cpu, mem):
        left = read_cstr(mem, cpu.r[0]).lower()
        right = read_cstr(mem, cpu.r[1]).lower()
        return (left > right) - (left < right)

    def strncasecmp(_exe, cpu, mem):
        count = cpu.r[2]
        left = read_cstr(mem, cpu.r[0], count)[:count].lower()
        right = read_cstr(mem, cpu.r[1], count)[:count].lower()
        for i in range(count):
            a = left[i] if i < len(left) else 0
            b = right[i] if i < len(right) else 0
            if a != b:
                return (a > b) - (a < b)
            if a == 0:
                break
        return 0

    def strcpy(_exe, cpu, mem):
        dst = cpu.r[0]
        data = read_cstr(mem, cpu.r[1])
        mem.write_bytes(dst, data + b"\x00")
        return dst

    def strncpy(_exe, cpu, mem):
        dst, src, count = cpu.r[0], cpu.r[1], cpu.r[2]
        data = read_cstr(mem, src, count)[:count]
        mem.write_bytes(dst, data + b"\x00" * (count - len(data)))
        return dst

    def strcat(_exe, cpu, mem):
        dst, src = cpu.r[0], cpu.r[1]
        current = read_cstr(mem, dst)
        data = read_cstr(mem, src)
        mem.write_bytes(dst + len(current), data + b"\x00")
        return dst

    def strncat(_exe, cpu, mem):
        dst, src, count = cpu.r[0], cpu.r[1], cpu.r[2]
        current = read_cstr(mem, dst)
        data = read_cstr(mem, src, count)[:count]
        mem.write_bytes(dst + len(current), data + b"\x00")
        return dst

    def strlcpy(_exe, cpu, mem):
        dst, src, size = cpu.r[0], cpu.r[1], cpu.r[2]
        data = read_cstr(mem, src)
        if size:
            copy = data[: max(0, size - 1)]
            mem.write_bytes(dst, copy + b"\x00")
        return len(data)

    def strlcat(_exe, cpu, mem):
        dst, src, size = cpu.r[0], cpu.r[1], cpu.r[2]
        current = read_cstr(mem, dst)
        data = read_cstr(mem, src)
        if size:
            room = max(0, size - len(current) - 1)
            if room:
                mem.write_bytes(dst + len(current), data[:room] + b"\x00")
        return len(current) + len(data)

    def strchr(_exe, cpu, mem):
        addr, target = cpu.r[0], cpu.r[1] & 0xFF
        index = 0
        while True:
            byte = mem.read8((addr + index) & 0xFFFFFFFF)
            if byte == target:
                return (addr + index) & 0xFFFFFFFF
            if byte == 0:
                return 0
            index += 1

    def strrchr(_exe, cpu, mem):
        addr, target = cpu.r[0], cpu.r[1] & 0xFF
        found = 0
        index = 0
        while True:
            byte = mem.read8((addr + index) & 0xFFFFFFFF)
            if byte == target:
                found = (addr + index) & 0xFFFFFFFF
            if byte == 0:
                return found
            index += 1

    def strstr(_exe, cpu, mem):
        hay = read_cstr(mem, cpu.r[0])
        needle = read_cstr(mem, cpu.r[1])
        index = hay.find(needle)
        return 0 if index < 0 else (cpu.r[0] + index) & 0xFFFFFFFF

    def strcspn(_exe, cpu, mem):
        text = read_cstr(mem, cpu.r[0])
        reject = set(read_cstr(mem, cpu.r[1]))
        for index, byte in enumerate(text):
            if byte in reject:
                return index
        return len(text)

    def strpbrk(_exe, cpu, mem):
        addr = cpu.r[0]
        accept = set(read_cstr(mem, cpu.r[1]))
        index = 0
        while True:
            byte = mem.read8((addr + index) & 0xFFFFFFFF)
            if byte == 0:
                return 0
            if byte in accept:
                return (addr + index) & 0xFFFFFFFF
            index += 1

    def memcmp(_exe, cpu, mem):
        left = mem.read_bytes(cpu.r[0], cpu.r[2])
        right = mem.read_bytes(cpu.r[1], cpu.r[2])
        return (left > right) - (left < right)

    def memchr(_exe, cpu, mem):
        addr, target, count = cpu.r[0], cpu.r[1] & 0xFF, cpu.r[2]
        for index in range(count):
            if mem.read8((addr + index) & 0xFFFFFFFF) == target:
                return (addr + index) & 0xFFFFFFFF
        return 0

    def bzero(_exe, cpu, mem):
        addr, count = cpu.r[0], cpu.r[1]
        if count:
            mem.write_bytes(addr, b"\x00" * count)
        return None

    def bcopy(_exe, cpu, mem):
        src, dst, count = cpu.r[0], cpu.r[1], cpu.r[2]
        if count:
            data = mem.read_bytes(src, count)
            mem.write_bytes(dst, data)
        return None

    def strdup(exe, cpu, mem):
        data = read_cstr(mem, cpu.r[0])
        addr = _alloc(mem, exe, len(data) + 1)
        mem.write_bytes(addr, data + b"\x00")
        return addr

    def strndup(exe, cpu, mem):
        data = read_cstr(mem, cpu.r[0], cpu.r[1])[: cpu.r[1]]
        addr = _alloc(mem, exe, len(data) + 1)
        mem.write_bytes(addr, data + b"\x00")
        return addr

    def malloc(exe, cpu, mem):
        return _alloc(mem, exe, cpu.r[0])

    def calloc(exe, cpu, mem):
        total = (cpu.r[0] * cpu.r[1]) & 0xFFFFFFFF
        return _alloc(mem, exe, total)

    def _release(exe, sizes, ptr):
        if sizes is not None:
            sizes.pop(ptr, None)
        free_fn = getattr(exe, "free", None)
        if free_fn is not None and ptr:
            free_fn(ptr)

    def realloc(exe, cpu, mem):
        old, size = cpu.r[0], cpu.r[1]
        sizes = getattr(exe, "_libc_alloc_sizes", None)
        if old == 0:
            return _alloc(mem, exe, size)
        if size == 0:
            _release(exe, sizes, old)
            return 0
        old_size = sizes.get(old, 0) if sizes is not None else 0
        addr = _alloc(mem, exe, size)
        if old_size:
            mem.write_bytes(addr, mem.read_bytes(old, min(old_size, size)))
        _release(exe, sizes, old)
        return addr

    def free(exe, _cpu, _mem):
        sizes = getattr(exe, "_libc_alloc_sizes", None)
        _release(exe, sizes, _cpu.r[0])
        return None

    def strtol(_exe, cpu, mem):
        text = read_cstr(mem, cpu.r[0])
        value, end, parsed = _parse_int(text, _signed(cpu.r[2]))
        if not parsed:
            value = 0
        if cpu.r[1]:
            mem.write32(cpu.r[1], (cpu.r[0] + end) & 0xFFFFFFFF)
        return value

    def strtoul(_exe, cpu, mem):
        text = read_cstr(mem, cpu.r[0])
        value, end, parsed = _parse_int(text, _signed(cpu.r[2]))
        if not parsed:
            value = 0
        if cpu.r[1]:
            mem.write32(cpu.r[1], (cpu.r[0] + end) & 0xFFFFFFFF)
        return value & 0xFFFFFFFF

    def strtoll(exe, cpu, mem):
        text = read_cstr(mem, cpu.r[0])
        value, end, parsed = _parse_int(text, _signed(cpu.r[2]))
        if not parsed:
            value = 0
        if cpu.r[1]:
            mem.write32(cpu.r[1], (cpu.r[0] + end) & 0xFFFFFFFF)
        value &= 0xFFFFFFFFFFFFFFFF
        return {0: value & 0xFFFFFFFF, 1: (value >> 32) & 0xFFFFFFFF}

    def strtoull(exe, cpu, mem):
        text = read_cstr(mem, cpu.r[0])
        value, end, parsed = _parse_int(text, _signed(cpu.r[2]))
        if not parsed:
            value = 0
        if cpu.r[1]:
            mem.write32(cpu.r[1], (cpu.r[0] + end) & 0xFFFFFFFF)
        value &= 0xFFFFFFFFFFFFFFFF
        return {0: value & 0xFFFFFFFF, 1: (value >> 32) & 0xFFFFFFFF}

    class _ArgReader:
        def __init__(self, exe, mem, cpu, next_reg=0, stack_off=0):
            self.exe = exe
            self.mem = mem
            self.cpu = cpu
            self.next_reg = next_reg
            self.stack_off = stack_off

        def word(self, align8=False):
            if self.next_reg < 4:
                if align8 and (self.next_reg & 1):
                    self.next_reg += 1
                if self.next_reg < 4:
                    val = self.cpu.r[self.next_reg] & 0xFFFFFFFF
                    self.next_reg += 1
                    return val
                self.stack_off = 0
            sp = self.cpu.r[13]
            if align8:
                self.stack_off = (self.stack_off + 7) & ~7
            val = self.mem.read32((sp + self.stack_off) & 0xFFFFFFFF)
            self.stack_off += 4
            return val

        def u64(self):
            lo = self.word(align8=True)
            hi = self.word()
            return lo | (hi << 32)

        def s64(self):
            val = self.u64()
            return val - (1 << 64) if val & (1 << 63) else val

        def u32(self):
            return self.word()

        def s32(self):
            val = self.word()
            return val - 0x100000000 if val & 0x80000000 else val

        def double(self):
            bits = self.u64()
            return struct.unpack("<d", struct.pack("<Q", bits))[0]

    def _format_specs(exe, mem, fmt: bytes, reader):
        out = bytearray()
        i = 0
        n = len(fmt)
        while i < n:
            ch = fmt[i]
            if ch != 0x25:
                out.append(ch)
                i += 1
                continue
            i += 1
            if i >= n:
                break
            if fmt[i] == 0x25:
                out.append(0x25)
                i += 1
                continue
            flags = ""
            while i < n and chr(fmt[i]) in "-+0 #'":
                flags += chr(fmt[i])
                i += 1
            width = None
            if i < n and fmt[i] == 0x2A:
                width = reader.s32()
                if width < 0:
                    flags += "-"
                    width = -width
                i += 1
            else:
                start = i
                while i < n and 0x30 <= fmt[i] <= 0x39:
                    i += 1
                if i > start:
                    width = int(fmt[start:i])
            precision = None
            if i < n and fmt[i] == 0x2E:
                i += 1
                if i < n and fmt[i] == 0x2A:
                    precision = max(0, reader.s32())
                    i += 1
                else:
                    start = i
                    while i < n and 0x30 <= fmt[i] <= 0x39:
                        i += 1
                    precision = int(fmt[start:i]) if i > start else 0
            length = ""
            while i < n and chr(fmt[i]) in "hljztLq":
                ch2 = chr(fmt[i])
                if ch2 in "hjlq" and i + 1 < n and chr(fmt[i + 1]) == ch2:
                    length += ch2 * 2
                    i += 2
                else:
                    length += ch2
                    i += 1
            if i >= n:
                break
            conv = chr(fmt[i])
            i += 1
            spec = "%" + flags
            if width is not None:
                spec += str(width)
            if precision is not None:
                spec += "." + str(precision)
            if conv in "di":
                value = reader.s64() if length in ("ll", "q", "j") else reader.s32()
                spec += "d"
                out.extend((spec % value).encode())
            elif conv in "uoxX":
                value = reader.u64() if length in ("ll", "q", "j", "z", "t") else reader.u32()
                spec += conv
                out.extend((spec % value).encode())
            elif conv == "p":
                value = reader.u32()
                spec += "x"
                out.extend((spec % value).encode())
            elif conv == "c":
                value = reader.s32() & 0xFF
                if width is None:
                    out.append(value)
                else:
                    pad = " " * max(0, (width or 1) - 1)
                    if "-" in flags:
                        out.extend(bytes([value]) + pad.encode())
                    else:
                        out.extend(pad.encode() + bytes([value]))
            elif conv == "s":
                ptr = reader.u32()
                if ptr == 0:
                    raw = b"(null)"
                else:
                    raw = read_cstr(mem, ptr)
                if precision is not None:
                    raw = raw[:precision]
                if width is not None and len(raw) < width:
                    pad = b" " * (width - len(raw))
                    raw = (raw + pad) if "-" in flags else (pad + raw)
                out.extend(raw)
            elif conv in "fFeEgGaA":
                value = reader.double()
                pyconv = {"F": "f", "E": "e", "G": "g", "A": "a"}.get(conv, conv)
                if conv in "aA":
                    raw = format(value, ".6g").encode()
                    out.extend(raw)
                else:
                    spec2 = "%" + flags
                    if width is not None:
                        spec2 += str(width)
                    if precision is not None:
                        spec2 += "." + str(precision)
                    spec2 += pyconv
                    out.extend((spec2 % value).encode())
            else:
                out.append(0x25)
                out.append(ord(conv))
        return bytes(out)

    def vsnprintf(exe, cpu, mem):
        dest, size, fmt_ptr, ap = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        reader = _ArgReader(exe, mem, cpu)
        if ap:
            # va_list points at the next argument; emulate an AAPCS argument cursor.
            class _PtrReader:
                def __init__(self, ptr):
                    self.ptr = ptr
                def word(self, align8=False):
                    if align8:
                        self.ptr = (self.ptr + 7) & ~7
                    v = mem.read32(self.ptr & 0xFFFFFFFF)
                    self.ptr = (self.ptr + 4) & 0xFFFFFFFF
                    return v
                def u64(self):
                    lo = self.word(True)
                    hi = self.word()
                    return lo | (hi << 32)
                def s64(self):
                    v = self.u64()
                    return v - (1 << 64) if v & (1 << 63) else v
                def u32(self):
                    return self.word()
                def s32(self):
                    v = self.word()
                    return v - 0x100000000 if v & 0x80000000 else v
                def double(self):
                    bits = self.u64()
                    return struct.unpack("<d", struct.pack("<Q", bits))[0]
            reader = _PtrReader(ap)
        fmt = read_cstr(mem, fmt_ptr)
        data = _format_specs(exe, mem, fmt, reader)
        if dest and size:
            copy = data[: max(0, size - 1)]
            mem.write_bytes(dest, copy + b"\x00")
        return len(data)

    def snprintf(exe, cpu, mem):
        dest, size, fmt_ptr = cpu.r[0], cpu.r[1], cpu.r[2]
        reader = _ArgReader(exe, mem, cpu, next_reg=3)
        data = _format_specs(exe, mem, read_cstr(mem, fmt_ptr), reader)
        if dest and size:
            mem.write_bytes(dest, data[: max(0, size - 1)] + b"\x00")
        return len(data)

    def sprintf(exe, cpu, mem):
        dest, fmt_ptr = cpu.r[0], cpu.r[1]
        reader = _ArgReader(exe, mem, cpu, next_reg=2)
        data = _format_specs(exe, mem, read_cstr(mem, fmt_ptr), reader)
        if dest:
            mem.write_bytes(dest, data + b"\x00")
        return len(data)

    def snprintf_chk(exe, cpu, mem):
        # (str, maxlen, flag, slen, fmt, ...) -- fifth fixed arg is on stack.
        dest, size = cpu.r[0], cpu.r[1]
        fmt_ptr = mem.read32(cpu.r[13])
        reader = _ArgReader(exe, mem, cpu, next_reg=4, stack_off=4)
        data = _format_specs(exe, mem, read_cstr(mem, fmt_ptr), reader)
        if dest and size:
            mem.write_bytes(dest, data[: max(0, size - 1)] + b"\x00")
        return len(data)

    def sprintf_chk(exe, cpu, mem):
        dest, fmt_ptr = cpu.r[0], cpu.r[3]
        reader = _ArgReader(exe, mem, cpu, next_reg=4, stack_off=0)
        data = _format_specs(exe, mem, read_cstr(mem, fmt_ptr), reader)
        if dest:
            mem.write_bytes(dest, data + b"\x00")
        return len(data)

    def printf(exe, cpu, mem):
        fmt_ptr = cpu.r[0]
        reader = _ArgReader(exe, mem, cpu, next_reg=1)
        data = _format_specs(exe, mem, read_cstr(mem, fmt_ptr), reader)
        logs = getattr(exe, "stdout", None)
        if logs is not None:
            logs.append(data)
        return len(data)

    def fprintf(exe, cpu, mem):
        fmt_ptr = cpu.r[1]
        reader = _ArgReader(exe, mem, cpu, next_reg=2)
        data = _format_specs(exe, mem, read_cstr(mem, fmt_ptr), reader)
        logs = getattr(exe, "stdout", None)
        if logs is not None:
            logs.append(data)
        return len(data)

    def vfprintf(exe, cpu, mem):
        fmt_ptr = cpu.r[1]
        ap = cpu.r[2]
        class _PtrReader:
            def __init__(self, ptr):
                self.ptr = ptr
            def word(self, align8=False):
                if align8:
                    self.ptr = (self.ptr + 7) & ~7
                v = mem.read32(self.ptr & 0xFFFFFFFF)
                self.ptr = (self.ptr + 4) & 0xFFFFFFFF
                return v
            def u64(self): return self.word(True) | (self.word() << 32)
            def s64(self):
                v = self.u64(); return v - (1 << 64) if v & (1 << 63) else v
            def u32(self): return self.word()
            def s32(self):
                v = self.word(); return v - 0x100000000 if v & 0x80000000 else v
            def double(self):
                return struct.unpack("<d", struct.pack("<Q", self.u64()))[0]
        data = _format_specs(exe, mem, read_cstr(mem, fmt_ptr), _PtrReader(ap))
        logs = getattr(exe, "stdout", None)
        if logs is not None:
            logs.append(data)
        return len(data)

    def puts(exe, cpu, mem):
        data = read_cstr(mem, cpu.r[0])
        logs = getattr(exe, "stdout", None)
        if logs is not None:
            logs.append(data + b"\n")
        return len(data) + 1

    def fputs(exe, cpu, mem):
        data = read_cstr(mem, cpu.r[0])
        logs = getattr(exe, "stdout", None)
        if logs is not None:
            logs.append(data)
        return 0

    def _vfs_state(exe):
        state = getattr(exe, "_vfs_state", None)
        if state is None:
            state = {"files": {}, "dirs": set(), "open": {}, "next_fd": 3, "dirs_open": {}, "next_dir": 1, "next_ino": 1}
            exe._vfs_state = state
        return state

    def _vfs_norm(path: bytes) -> bytes:
        import posixpath
        if not path:
            return b"/"
        return posixpath.normpath(path.decode("utf-8", "replace")).encode("utf-8")

    def _vfs_path(exe, path: bytes) -> bytes:
        if path.startswith(b"/"):
            return _vfs_norm(path)
        cwd = getattr(exe, "cwd", b"/") or b"/"
        joined = (cwd.rstrip(b"/") + b"/" + path) if cwd != b"/" else b"/" + path
        return _vfs_norm(joined)

    def _vfs_host_path(exe, path: bytes) -> str | None:
        import os
        state = _vfs_state(exe)
        full = _vfs_path(exe, path)
        if full in state["files"]:
            return None
        root = getattr(exe, "vfs_root", None) or os.environ.get("QS_VFS_ROOT")
        if not root:
            return None
        prefix = b"/var/mobile/Applications/Quarkstar/gangstar4.app"
        rel = None
        if full == prefix:
            rel = b""
        elif full.startswith(prefix + b"/"):
            rel = full[len(prefix) + 1:]
        elif not path.startswith(b"/"):
            rel = _vfs_norm(path).lstrip(b"/")
        elif full.startswith(b"/var/mobile/Documents"):
            rel = b"Documents/" + full[len(b"/var/mobile/Documents"):].lstrip(b"/")
        if rel is None:
            return None
        rel_s = rel.decode("utf-8", "replace")
        if ".." in rel_s.split("/"):
            return None
        candidate = os.path.join(root, rel_s)
        try:
            if os.path.isfile(candidate):
                return candidate
        except OSError:
            pass
        return None

    def _vfs_read(exe, path: bytes) -> bytes | None:
        state = _vfs_state(exe)
        full = _vfs_path(exe, path)
        if full in state["files"]:
            return state["files"][full]
        candidate = _vfs_host_path(exe, path)
        if candidate is not None:
            try:
                with open(candidate, "rb") as f:
                    return f.read()
            except OSError:
                pass
        return None

    def _vfs_size(exe, path: bytes) -> int | None:
        import os
        state = _vfs_state(exe)
        full = _vfs_path(exe, path)
        if full in state["files"]:
            return len(state["files"][full])
        candidate = _vfs_host_path(exe, path)
        if candidate is not None:
            try:
                return os.path.getsize(candidate)
            except OSError:
                pass
        return None

    def _entry_size(entry: dict) -> int:
        return entry["size"] if entry.get("file") is not None else len(entry.get("data") or b"")

    def _entry_read(entry: dict, pos: int, count: int) -> bytes:
        if entry.get("file") is not None:
            f = entry["file"]
            f.seek(pos)
            return f.read(count)
        data = entry.get("data") or b""
        return bytes(data[pos:pos + count])

    def _entry_to_memory(entry: dict) -> bytearray:
        if entry.get("file") is not None:
            f = entry["file"]
            f.seek(0)
            data = bytearray(f.read())
            f.close()
            entry["file"] = None
            entry["data"] = data
            entry["size"] = len(data)
            entry["writing"] = True
        return entry["data"]

    def _vfs_write(exe, path: bytes, data: bytes) -> None:
        state = _vfs_state(exe)
        state["files"][_vfs_path(exe, path)] = bytes(data)

    def _vfs_dir_entries(exe, path: bytes) -> list[tuple[bytes, int]]:
        import os
        state = _vfs_state(exe)
        full = _vfs_path(exe, path)
        if len(full) > 1:
            full = full.rstrip(b"/")
        entries: dict[bytes, int] = {}
        prefix = full.rstrip(b"/") + b"/"
        for name, _data in state["files"].items():
            if name.startswith(prefix):
                rest = name[len(prefix):]
                if rest:
                    part = rest.split(b"/", 1)[0]
                    entries[part] = 4 if b"/" in rest else 8
        for name in state["dirs"]:
            if name.startswith(prefix):
                rest = name[len(prefix):]
                if rest and b"/" not in rest.rstrip(b"/"):
                    entries[rest.rstrip(b"/")] = 4
        root = getattr(exe, "vfs_root", None) or os.environ.get("QS_VFS_ROOT")
        if root:
            bundle = b"/var/mobile/Applications/Quarkstar/gangstar4.app"
            docs = b"/var/mobile/Documents"
            host_dir = None
            if full == b"/":
                host_dir = None
            elif full == bundle or full == bundle + b"/":
                host_dir = root
            elif full.startswith(bundle + b"/"):
                host_dir = os.path.join(root, full[len(bundle) + 1:].decode("utf-8", "replace"))
            elif full == docs or full == docs + b"/":
                host_dir = os.path.join(root, "Documents")
            elif full.startswith(docs + b"/"):
                host_dir = os.path.join(root, "Documents", full[len(docs) + 1:].decode("utf-8", "replace"))
            if host_dir and os.path.isdir(host_dir):
                try:
                    for entry in os.listdir(host_dir):
                        name_b = os.fsencode(entry)
                        try:
                            is_dir = os.path.isdir(os.path.join(host_dir, entry))
                        except OSError:
                            is_dir = False
                        entries.setdefault(name_b, 4 if is_dir else 8)
                except OSError:
                    pass
        return sorted(entries.items())

    def opendir(exe, cpu, mem):
        path = read_cstr(mem, cpu.r[0])
        state = _vfs_state(exe)
        entries = _vfs_dir_entries(exe, path)
        handle = exe.alloc(4, 4)
        buf = exe.alloc(1056, 4)
        state["dirs_open"][handle] = {"entries": entries, "idx": 0, "buf": buf}
        return handle

    def _write_dirent(exe, buf, name: bytes, dtype: int) -> None:
        state = _vfs_state(exe)
        ino = state["next_ino"]
        state["next_ino"] += 1
        rec = (21 + len(name) + 1 + 3) & ~3
        exe.memory.write_bytes(buf, b"\x00" * min(1056, max(rec, 24 + len(name))))
        exe.memory.write32(buf, ino)
        exe.memory.write32(buf + 4, 0)
        exe.memory.write32(buf + 8, 0)  # d_seekoff low/high
        exe.memory.write8(buf + 16, rec & 0xFF)
        exe.memory.write8(buf + 17, (rec >> 8) & 0xFF)
        exe.memory.write8(buf + 18, len(name) & 0xFF)
        exe.memory.write8(buf + 19, (len(name) >> 8) & 0xFF)
        exe.memory.write8(buf + 20, dtype)
        exe.memory.write_bytes(buf + 21, name[:1023] + b"\x00")

    def readdir(exe, cpu, mem):
        state = _vfs_state(exe)
        d = state["dirs_open"].get(cpu.r[0])
        if d is None or d["idx"] >= len(d["entries"]):
            return 0
        name, dtype = d["entries"][d["idx"]]
        d["idx"] += 1
        _write_dirent(exe, d["buf"], name, dtype)
        return d["buf"]

    def readdir_r(exe, cpu, mem):
        state = _vfs_state(exe)
        d = state["dirs_open"].get(cpu.r[0])
        ent, res = cpu.r[1], cpu.r[2]
        if d is None or d["idx"] >= len(d["entries"]):
            if res:
                mem.write32(res, 0)
            return 0
        name, dtype = d["entries"][d["idx"]]
        d["idx"] += 1
        if ent:
            _write_dirent(exe, ent, name, dtype)
        if res:
            mem.write32(res, ent)
        return 0

    def closedir(exe, cpu, mem):
        _vfs_state(exe)["dirs_open"].pop(cpu.r[0], None)
        return 0

    def _vfs_fd(exe, path: bytes, mode: str) -> int:
        import os
        state = _vfs_state(exe)
        full = _vfs_path(exe, path)
        writing = any(c in mode for c in "wa+")
        truncate = "w" in mode
        fd = None
        if full in state["files"]:
            data = state["files"][full]
            if truncate:
                data = b""
                state["files"][full] = data
            if "a" in mode:
                pos = len(data)
            else:
                pos = 0
            fd = state["next_fd"]
            state["next_fd"] += 1
            state["open"][fd] = {
                "path": full, "data": bytearray(data), "file": None,
                "size": len(data), "pos": pos, "writing": writing,
            }
            return fd
        host_path = _vfs_host_path(exe, path)
        if host_path is not None and not writing:
            try:
                f = open(host_path, "rb")
                size = os.fstat(f.fileno()).st_size
            except OSError:
                return -1
            fd = state["next_fd"]
            state["next_fd"] += 1
            state["open"][fd] = {
                "path": full, "data": None, "file": f,
                "size": size, "pos": 0, "writing": False,
            }
            return fd
        if host_path is not None and writing:
            try:
                with open(host_path, "rb") as f:
                    data = f.read()
            except OSError:
                data = b""
            if truncate:
                data = b""
            state["files"][full] = bytes(data)
            fd = state["next_fd"]
            state["next_fd"] += 1
            state["open"][fd] = {
                "path": full, "data": bytearray(data), "file": None,
                "size": len(data), "pos": len(data) if "a" in mode else 0,
                "writing": True,
            }
            return fd
        if "r" in mode and "+" not in mode:
            return -1
        data = b""
        state["files"][full] = data
        fd = state["next_fd"]
        state["next_fd"] += 1
        state["open"][fd] = {
            "path": full, "data": bytearray(), "file": None,
            "size": 0, "pos": 0, "writing": writing,
        }
        return fd

    def unlink(exe, cpu, mem):
        state = _vfs_state(exe)
        state["files"].pop(_vfs_path(exe, read_cstr(mem, cpu.r[0])), None)
        return 0

    def rename_(exe, cpu, mem):
        src = _vfs_path(exe, read_cstr(mem, cpu.r[0]))
        dst = _vfs_path(exe, read_cstr(mem, cpu.r[1]))
        state = _vfs_state(exe)
        if src in state["files"]:
            state["files"][dst] = state["files"].pop(src)
        elif src not in state["files"] and dst not in state["files"]:
            state["files"][dst] = _vfs_read(exe, src) or b""
        return 0

    def mkdir(exe, cpu, mem):
        state = _vfs_state(exe)
        state["dirs"].add(_vfs_path(exe, read_cstr(mem, cpu.r[0])))
        return 0

    def access_(exe, cpu, mem):
        path = read_cstr(mem, cpu.r[0])
        state = _vfs_state(exe)
        full = _vfs_path(exe, path)
        if full in state["files"] or full in state["dirs"] or _vfs_read(exe, path) is not None:
            return 0
        return 0

    def open_(exe, cpu, mem):
        path = read_cstr(mem, cpu.r[0])
        flags = cpu.r[1]
        acc = flags & 3
        if acc == 0:
            mode = "rb"
        else:
            mode = "r+" if acc == 2 else "wb"
        if flags & 0x200 and "w" not in mode:
            mode = mode.replace("r", "r+")
        return _vfs_fd(exe, path, mode)

    def read_(exe, cpu, mem):
        fd, buf, count = cpu.r[0], cpu.r[1], cpu.r[2]
        state = _vfs_state(exe)
        if fd in (0,):
            return 0
        entry = state["open"].get(fd)
        if entry is None or not buf or not count:
            return 0
        pos = entry["pos"]
        chunk = _entry_read(entry, pos, count)
        if chunk:
            mem.write_bytes(buf, chunk)
            entry["pos"] = pos + len(chunk)
        return len(chunk)

    def pread_(exe, cpu, mem):
        fd, buf, count, off = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        state = _vfs_state(exe)
        entry = state["open"].get(fd)
        if entry is None or not buf or not count:
            return 0
        chunk = _entry_read(entry, off, count)
        if chunk:
            mem.write_bytes(buf, chunk)
        return len(chunk)

    def write_(exe, cpu, mem):
        fd, buf, count = cpu.r[0], cpu.r[1], cpu.r[2]
        data = mem.read_bytes(buf, count) if buf and count else b""
        if fd in (1, 2) and data:
            logs = getattr(exe, "stdout", None)
            if logs is not None:
                logs.append(data)
            return count
        state = _vfs_state(exe)
        entry = state["open"].get(fd)
        if entry is not None:
            buf_data = _entry_to_memory(entry)
            pos = entry["pos"]
            end = pos + len(data)
            if end > len(buf_data):
                buf_data.extend(b"\x00" * (end - len(buf_data)))
            buf_data[pos:end] = data
            entry["pos"] = end
            entry["size"] = len(buf_data)
            entry["writing"] = True
            state["files"][entry["path"]] = bytes(buf_data)
            return len(data)
        return count

    def close_(exe, cpu, mem):
        state = _vfs_state(exe)
        fd = cpu.r[0]
        entry = state["open"].pop(fd, None)
        if entry is not None:
            if entry.get("file") is not None:
                entry["file"].close()
            elif entry.get("writing"):
                state["files"][entry["path"]] = bytes(entry["data"])
        return 0

    def lseek_(exe, cpu, mem):
        state = _vfs_state(exe)
        entry = state["open"].get(cpu.r[0])
        if entry is None:
            return 0xFFFFFFFF
        off = _signed(cpu.r[1])
        whence = cpu.r[2]
        if whence == 0:
            pos = off
        elif whence == 1:
            pos = entry["pos"] + off
        else:
            pos = _entry_size(entry) + off
        entry["pos"] = max(0, pos)
        return entry["pos"]

    def fopen_(exe, cpu, mem):
        path = read_cstr(mem, cpu.r[0])
        mode = read_cstr(mem, cpu.r[1]).decode("ascii", "replace")
        fd = _vfs_fd(exe, path, mode)
        return fd if fd >= 0 else 0

    def fclose_(exe, cpu, mem):
        state = _vfs_state(exe)
        entry = state["open"].pop(cpu.r[0], None)
        if entry is not None:
            if entry.get("file") is not None:
                entry["file"].close()
            elif entry.get("writing"):
                state["files"][entry["path"]] = bytes(entry["data"])
        return 0

    def fread_(exe, cpu, mem):
        ptr, size, nmemb, stream = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        total = size * nmemb
        state = _vfs_state(exe)
        entry = state["open"].get(stream)
        if entry is None or not ptr or not total:
            return 0
        chunk = _entry_read(entry, entry["pos"], total)
        if chunk:
            mem.write_bytes(ptr, chunk)
            entry["pos"] += len(chunk)
        return len(chunk) // size if size else 0

    def fwrite_(exe, cpu, mem):
        ptr, size, nmemb, stream = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        total = size * nmemb
        data = mem.read_bytes(ptr, total) if ptr and total else b""
        state = _vfs_state(exe)
        entry = state["open"].get(stream)
        if entry is not None:
            buf_data = _entry_to_memory(entry)
            pos = entry["pos"]
            end = pos + len(data)
            if end > len(buf_data):
                buf_data.extend(b"\x00" * (end - len(buf_data)))
            buf_data[pos:end] = data
            entry["pos"] = end
            entry["size"] = len(buf_data)
            entry["writing"] = True
            state["files"][entry["path"]] = bytes(buf_data)
        return nmemb
        logs = getattr(exe, "stdout", None)
        if logs is not None and data:
            logs.append(data)
        return nmemb

    def fseek_(exe, cpu, mem):
        state = _vfs_state(exe)
        entry = state["open"].get(cpu.r[0])
        if entry is None:
            return -1
        off = _signed(cpu.r[1])
        whence = cpu.r[2]
        if whence == 0:
            pos = off
        elif whence == 1:
            pos = entry["pos"] + off
        else:
            pos = _entry_size(entry) + off
        if pos < 0:
            return -1
        entry["pos"] = pos
        return 0

    def ftell_(exe, cpu, mem):
        state = _vfs_state(exe)
        entry = state["open"].get(cpu.r[0])
        return entry["pos"] if entry is not None else -1

    def fflush_(exe, cpu, mem):
        return 0

    def feof_(exe, cpu, mem):
        state = _vfs_state(exe)
        entry = state["open"].get(cpu.r[0])
        if entry is None:
            return 1
        return 1 if entry["pos"] >= _entry_size(entry) else 0

    def ferror_(_exe, _cpu, _mem):
        return 0

    def fileno_(exe, cpu, mem):
        return cpu.r[0]

    def fgets_(exe, cpu, mem):
        buf, size, stream = cpu.r[0], cpu.r[1], cpu.r[2]
        state = _vfs_state(exe)
        entry = state["open"].get(stream)
        if entry is None or not buf or size <= 0:
            return 0
        pos = entry["pos"]
        if pos >= _entry_size(entry):
            return 0
        chunk = _entry_read(entry, pos, size - 1)
        nl = chunk.find(b"\n")
        if nl >= 0:
            out = chunk[:nl + 1]
        else:
            out = chunk
        entry["pos"] = pos + len(out)
        mem.write_bytes(buf, bytes(out) + b"\x00")
        return buf

    def stat_(exe, cpu, mem):
        path = read_cstr(mem, cpu.r[0])
        buf = cpu.r[1]
        size = _vfs_size(exe, path)
        if buf:
            mem.write_bytes(buf, b"\x00" * 64)
            if size is not None:
                mem.write32(buf + 4, 0o100644)
                mem.write32(buf + 48, size)
        return 0 if size is not None else 0xFFFFFFFF

    def fstat_(exe, cpu, mem):
        fd, buf = cpu.r[0], cpu.r[1]
        state = _vfs_state(exe)
        entry = state["open"].get(fd)
        if buf:
            mem.write_bytes(buf, b"\x00" * 64)
            if entry is not None:
                mem.write32(buf + 4, 0o100644)
                mem.write32(buf + 48, _entry_size(entry))
        return 0 if entry is not None else 0xFFFFFFFF

    def lstat_(exe, cpu, mem):
        return stat_(exe, cpu, mem)

    def basename_(exe, cpu, mem):
        raw = read_cstr(mem, cpu.r[0]) if cpu.r[0] else b""
        cleaned = raw.rstrip(b"/") or raw
        base = cleaned.rsplit(b"/", 1)[-1] or b"/"
        out = _alloc(mem, exe, len(base) + 1)
        mem.write_bytes(out, base + b"\x00")
        return out

    def strerror_r_(exe, cpu, mem):
        code, buf, size = _signed(cpu.r[0]), cpu.r[1], cpu.r[2]
        text = {
            0: "Undefined error: 0",
            1: "Operation not permitted",
            2: "No such file or directory",
            12: "Cannot allocate memory",
            13: "Permission denied",
            22: "Invalid argument",
            35: "Resource temporarily unavailable",
        }.get(abs(code), "Unknown error: %d" % code).encode()
        if buf and size:
            mem.write_bytes(buf, text[: max(0, size - 1)] + b"\x00")
        return 0

    def statfs_(exe, cpu, mem):
        if cpu.r[1]:
            mem.write_bytes(cpu.r[1], b"\x00" * 64)
        return 0

    def getifaddrs_fail(_exe, cpu, mem):
        if cpu.r[0]:
            mem.write32(cpu.r[0], 0)
        return -1

    def fputs(exe, cpu, mem):
        data = read_cstr(mem, cpu.r[0])
        stream = cpu.r[1]
        state = _vfs_state(exe)
        entry = state["open"].get(stream)
        if entry is not None:
            buf_data = _entry_to_memory(entry)
            pos = entry["pos"]
            end = pos + len(data)
            if end > len(buf_data):
                buf_data.extend(b"\x00" * (end - len(buf_data)))
            buf_data[pos:end] = data
            entry["pos"] = end
            entry["size"] = len(buf_data)
            entry["writing"] = True
            state["files"][entry["path"]] = bytes(buf_data)
            return 0
        logs = getattr(exe, "stdout", None)
        if logs is not None:
            logs.append(data)
        return 0

    def fwrite(exe, cpu, mem):
        ptr, size, nmemb = cpu.r[0], cpu.r[1], cpu.r[2]
        stream = cpu.r[3]
        total = size * nmemb
        if ptr and total:
            data = mem.read_bytes(ptr, total)
            state = _vfs_state(exe)
            entry = state["open"].get(stream)
            if entry is not None:
                buf_data = _entry_to_memory(entry)
                pos = entry["pos"]
                end = pos + len(data)
                if end > len(buf_data):
                    buf_data.extend(b"\x00" * (end - len(buf_data)))
                buf_data[pos:end] = data
                entry["pos"] = end
                entry["size"] = len(buf_data)
                entry["writing"] = True
                state["files"][entry["path"]] = bytes(buf_data)
                return nmemb
            logs = getattr(exe, "stdout", None)
            if logs is not None:
                logs.append(data)
        return nmemb

    def chdir(exe, cpu, mem):
        exe.cwd = read_cstr(mem, cpu.r[0])
        return 0

    def getcwd(exe, cpu, mem):
        data = getattr(exe, "cwd", b"/") or b"/"
        size = cpu.r[1]
        buffer = cpu.r[0]
        if not buffer:
            return _alloc(mem, exe, len(data) + 1)
        if size == 0:
            return 0
        copy = data[: max(0, size - 1)]
        mem.write_bytes(buffer, copy + b"\x00")
        return buffer if len(data) + 1 <= size else 0

    def strerror(exe, cpu, mem):
        errors = getattr(exe, "_error_strings", None)
        if errors is None:
            errors = {}
            exe._error_strings = errors
        code = _signed(cpu.r[0])
        if code not in errors:
            text = {
                0: "Undefined error: 0",
                1: "Operation not permitted",
                2: "No such file or directory",
                12: "Cannot allocate memory",
                13: "Permission denied",
                22: "Invalid argument",
            }.get(code, f"Unknown error: {code}").encode()
            addr = _alloc(mem, exe, len(text) + 1)
            mem.write_bytes(addr, text + b"\x00")
            errors[code] = addr
        return errors[code]

    def atoi(exe, cpu, mem):
        value, end, parsed = _parse_int(read_cstr(mem, cpu.r[0]), 10)
        return (value if parsed else 0) & 0xFFFFFFFF

    def atof(exe, cpu, mem):
        value, consumed, ok = _parse_float_prefix(read_cstr(mem, cpu.r[0]))
        if not ok:
            value = 0.0
        bits = struct.unpack("<Q", struct.pack("<d", value))[0]
        cpu.r[0] = bits & 0xFFFFFFFF
        cpu.r[1] = (bits >> 32) & 0xFFFFFFFF
        return None

    def strtod(exe, cpu, mem):
        ptr = cpu.r[0]
        value, consumed, ok = _parse_float_prefix(read_cstr(mem, ptr))
        if not ok:
            value = 0.0
        if cpu.r[1]:
            mem.write32(cpu.r[1], (ptr + consumed) & 0xFFFFFFFF)
        bits = struct.unpack("<Q", struct.pack("<d", value))[0]
        cpu.r[0] = bits & 0xFFFFFFFF
        cpu.r[1] = (bits >> 32) & 0xFFFFFFFF
        return None

    def sscanf(exe, cpu, mem):
        src_ptr, fmt_ptr = cpu.r[0], cpu.r[1]
        src = read_cstr(mem, src_ptr)
        fmt = read_cstr(mem, fmt_ptr)
        reader = _ArgReader(exe, mem, cpu, next_reg=2)
        si = 0
        fi = 0
        assigned = 0
        sn = len(src)
        fn = len(fmt)

        def skip_ws(index: int) -> int:
            while index < sn and src[index] in b" \t\r\n\f\v":
                index += 1
            return index

        while fi < fn:
            fc = fmt[fi]
            if fc in b" \t\r\n\f\v":
                while fi < fn and fmt[fi] in b" \t\r\n\f\v":
                    fi += 1
                si = skip_ws(si)
                continue
            if fc != 0x25:
                if si < sn and src[si] == fc:
                    si += 1
                    fi += 1
                    continue
                break
            fi += 1
            if fi >= fn:
                break
            if fmt[fi] == 0x25:
                if si < sn and src[si] == 0x25:
                    si += 1
                    fi += 1
                    continue
                break
            suppress = False
            if fmt[fi] == 0x2A:  # '*'
                suppress = True
                fi += 1
            width = None
            start = fi
            while fi < fn and 0x30 <= fmt[fi] <= 0x39:
                fi += 1
            if fi > start:
                width = int(fmt[start:fi])
            length = ""
            while fi < fn and chr(fmt[fi]) in "hljztLq":
                ch2 = chr(fmt[fi])
                if ch2 in "hjlq" and fi + 1 < fn and chr(fmt[fi + 1]) == ch2:
                    length += ch2 * 2
                    fi += 2
                else:
                    length += ch2
                    fi += 1
            if fi >= fn:
                break
            conv = chr(fmt[fi])
            fi += 1
            if conv != "c":
                si = skip_ws(si)
            if conv in "diuoxX":
                base = {"d": 10, "u": 10, "i": 0, "o": 8, "x": 16, "X": 16}[conv]
                seg = src[si : si + width] if width is not None else src[si:]
                value, consumed, ok = _parse_int(seg, base)
                if not ok:
                    break
                si += consumed
                if not suppress:
                    ptr = reader.u32()
                    if length == "hh":
                        mem.write8(ptr, value & 0xFF)
                    elif length == "h":
                        mem.write16(ptr, value & 0xFFFF)
                    elif length in ("ll", "q", "j"):
                        v = value & 0xFFFFFFFFFFFFFFFF
                        mem.write32(ptr, v & 0xFFFFFFFF)
                        mem.write32(ptr + 4, (v >> 32) & 0xFFFFFFFF)
                    else:
                        mem.write32(ptr, value & 0xFFFFFFFF)
                    assigned += 1
            elif conv in "fFeEgGaA":
                seg = src[si : si + width] if width is not None else src[si:]
                value, consumed, ok = _parse_float_prefix(seg)
                if not ok:
                    break
                si += consumed
                if not suppress:
                    ptr = reader.u32()
                    if length in ("l", "L"):
                        bits = struct.unpack("<Q", struct.pack("<d", value))[0]
                        mem.write32(ptr, bits & 0xFFFFFFFF)
                        mem.write32(ptr + 4, (bits >> 32) & 0xFFFFFFFF)
                    else:
                        bits = struct.unpack("<I", struct.pack("<f", value))[0]
                        mem.write32(ptr, bits)
                    assigned += 1
            elif conv == "c":
                count = width or 1
                if si + count > sn:
                    break
                if not suppress:
                    ptr = reader.u32()
                    mem.write_bytes(ptr, src[si : si + count])
                    assigned += 1
                si += count
            elif conv == "s":
                start = si
                limit = si + width if width is not None else sn
                while si < sn and si < limit and src[si] not in b" \t\r\n\f\v":
                    si += 1
                if si == start:
                    break
                if not suppress:
                    ptr = reader.u32()
                    mem.write_bytes(ptr, src[start:si] + b"\x00")
                    assigned += 1
            elif conv == "n":
                if not suppress:
                    ptr = reader.u32()
                    mem.write32(ptr, si)
            else:
                break
        return assigned

    def _ctype_mask(c: int) -> int:
        A, C, D, G, L, P, S, U = 0x100, 0x200, 0x400, 0x800, 0x1000, 0x2000, 0x4000, 0x8000
        X, B, R = 0x10000, 0x20000, 0x40000
        if c >= 0x80:
            return 0
        if c < 0x20 or c == 0x7F:
            mask = C
            if c in (9, 10, 11, 12, 13):
                mask |= S
            if c == 9:
                mask |= B
            return mask
        if c == 0x20:
            return S | B | R
        if 0x30 <= c <= 0x39:
            return D | X | G | R
        if 0x41 <= c <= 0x5A:
            mask = A | U | G | R
            if c <= 0x46:
                mask |= X
            return mask
        if 0x61 <= c <= 0x7A:
            mask = A | L | G | R
            if c <= 0x66:
                mask |= X
            return mask
        return P | G | R

    def maskrune(_exe, cpu, _mem):
        return _ctype_mask(cpu.r[0] & 0xFF) & (cpu.r[1] & 0xFFFFFFFF)

    def fortify_copy(dst_idx=0, src_idx=1, count_idx=2):
        def fn(_exe, cpu, mem):
            dst, src, count = cpu.r[dst_idx], cpu.r[src_idx], cpu.r[count_idx]
            if count:
                mem.write_bytes(dst, mem.read_bytes(src, count))
            return dst
        return fn

    def memmove_chk(_exe, cpu, mem):
        dst, src, count = cpu.r[0], cpu.r[1], cpu.r[2]
        if count:
            mem.write_bytes(dst, mem.read_bytes(src, count))
        return dst

    def memset_chk(_exe, cpu, mem):
        dst, value, count = cpu.r[0], cpu.r[1] & 0xFF, cpu.r[2]
        if count:
            mem.write_bytes(dst, bytes([value]) * count)
        return dst

    def strcat_chk(_exe, cpu, mem):
        dst, src = cpu.r[0], cpu.r[1]
        current = read_cstr(mem, dst)
        mem.write_bytes(dst + len(current), read_cstr(mem, src) + b"\x00")
        return dst

    def strcpy_chk(_exe, cpu, mem):
        dst, src = cpu.r[0], cpu.r[1]
        mem.write_bytes(dst, read_cstr(mem, src) + b"\x00")
        return dst

    def strncpy_chk(_exe, cpu, mem):
        dst, src, count = cpu.r[0], cpu.r[1], cpu.r[2]
        data = read_cstr(mem, src, count)[:count]
        mem.write_bytes(dst, data + b"\x00" * (count - len(data)))
        return dst

    def assert_rtn(_exe, cpu, mem):
        func = read_cstr(mem, cpu.r[0]).decode("utf-8", "replace")
        file = read_cstr(mem, cpu.r[1]).decode("utf-8", "replace")
        line = cpu.r[2]
        expr = read_cstr(mem, cpu.r[3]).decode("utf-8", "replace")
        raise RuntimeError(f"guest assertion failed: {func}: {file}:{line}: {expr}")

    def abort_(_exe, _cpu, _mem):
        raise RuntimeError("guest abort()")

    def abs_(_exe, cpu, _mem):
        value = _signed(cpu.r[0])
        return abs(value) & 0xFFFFFFFF

    def atol_(_exe, cpu, mem):
        return int(_parse_int(read_cstr(mem, cpu.r[0]), 10)[0]) & 0xFFFFFFFF

    def qsort_(exe, cpu, mem):
        base, nmemb, size, compar = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        if not base or not nmemb or not size or not compar:
            return None
        items = [mem.read_bytes((base + i * size) & 0xFFFFFFFF, size) for i in range(nmemb)]
        import functools

        def cmp(a, b):
            pa = exe.alloc(size, 8)
            pb = exe.alloc(size, 8)
            mem.write_bytes(pa, a)
            mem.write_bytes(pb, b)
            res = exe.call_guest(compar, args=(pa, pb), max_steps=1_000_000)
            return _signed(int(res or 0))

        items.sort(key=functools.cmp_to_key(cmp))
        for i, item in enumerate(items):
            mem.write_bytes((base + i * size) & 0xFFFFFFFF, item)
        return None

    def bsearch_(exe, cpu, mem):
        key, base, nmemb, size, compar = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3], mem.read32(cpu.r[13])
        lo, hi = 0, nmemb
        while lo < hi:
            mid = (lo + hi) // 2
            elem = (base + mid * size) & 0xFFFFFFFF
            res = _signed(int(exe.call_guest(compar, args=(key, elem), max_steps=1_000_000) or 0))
            if res == 0:
                return elem
            if res < 0:
                hi = mid
            else:
                lo = mid + 1
        return 0

    def strtok_r(exe, cpu, mem):
        saved_ptr = cpu.r[2]
        delim = mem.read_bytes(cpu.r[1], 256) if cpu.r[1] else b"\x00"
        delims = set(delim.split(b"\x00", 1)[0])
        cur = cpu.r[0]
        if not cur:
            cur = mem.read32(saved_ptr)
        if not cur:
            return 0
        while True:
            ch = mem.read8(cur)
            if ch == 0:
                mem.write32(saved_ptr, 0)
                return 0
            if ch not in delims:
                break
            cur = (cur + 1) & 0xFFFFFFFF
        start = cur
        while True:
            ch = mem.read8(cur)
            if ch == 0:
                mem.write32(saved_ptr, 0)
                return start
            if ch in delims:
                mem.write8(cur, 0)
                mem.write32(saved_ptr, (cur + 1) & 0xFFFFFFFF)
                return start
            cur = (cur + 1) & 0xFFFFFFFF

    def strtok_(exe, cpu, mem):
        slot = getattr(exe, "_strtok_slot", None)
        if slot is None:
            slot = exe.alloc(4, 4)
            mem.write32(slot, 0)
            exe._strtok_slot = slot
        saved = cpu.r[2]
        cpu.r[2] = slot
        try:
            return strtok_r(exe, cpu, mem)
        finally:
            cpu.r[2] = saved

    def setlocale_(_exe, _cpu, _mem):
        ptr = getattr(_exe, "_c_locale_ptr", None)
        if ptr is None:
            ptr = _exe.alloc(8, 8)
            _exe.memory.write_bytes(ptr, b"C\x00")
            _exe._c_locale_ptr = ptr
        return ptr

    def errno_cell(_exe, _cpu, _mem):
        ptr = getattr(_exe, "_errno_cell", None)
        if ptr is None:
            ptr = _exe.alloc(4, 4)
            _exe._errno_cell = ptr
        return ptr

    def swprintf(_exe, cpu, mem):
        dst, width, fmt = cpu.r[0], cpu.r[1], cpu.r[2]
        chars = []
        while True:
            c = mem.read32((fmt + 4 * len(chars)) & 0xFFFFFFFF)
            if c == 0:
                break
            chars.append(c)
        out = chars[: max(0, width - 1)] if width else []
        for i, c in enumerate(out):
            mem.write32((dst + 4 * i) & 0xFFFFFFFF, c)
        if width:
            mem.write32((dst + 4 * len(out)) & 0xFFFFFFFF, 0)
        return len(out)

    def wcslen(_exe, cpu, mem):
        addr = cpu.r[0]
        n = 0
        while mem.read32((addr + 4 * n) & 0xFFFFFFFF) != 0:
            n += 1
        return n

    def wcscmp(_exe, cpu, mem):
        a, b = cpu.r[0], cpu.r[1]
        n = 0
        while True:
            ca = _signed(mem.read32((a + 4 * n) & 0xFFFFFFFF))
            cb = _signed(mem.read32((b + 4 * n) & 0xFFFFFFFF))
            if ca != cb:
                return (ca > cb) - (ca < cb)
            if ca == 0:
                return 0
            n += 1

    def wcscpy(_exe, cpu, mem):
        dst, src = cpu.r[0], cpu.r[1]
        n = 0
        while True:
            c = mem.read32((src + 4 * n) & 0xFFFFFFFF)
            mem.write32((dst + 4 * n) & 0xFFFFFFFF, c)
            if c == 0:
                return dst
            n += 1

    def wmemcpy(_exe, cpu, mem):
        dst, src, count = cpu.r[0], cpu.r[1], cpu.r[2]
        if count:
            mem.write_bytes(dst, mem.read_bytes(src, count * 4))
        return dst

    def wmemmove(_exe, cpu, mem):
        dst, src, count = cpu.r[0], cpu.r[1], cpu.r[2]
        if count:
            mem.write_bytes(dst, mem.read_bytes(src, count * 4))
        return dst

    def wmemcmp(_exe, cpu, mem):
        a, b, count = cpu.r[0], cpu.r[1], cpu.r[2]
        for i in range(count):
            ca = _signed(mem.read32((a + 4 * i) & 0xFFFFFFFF))
            cb = _signed(mem.read32((b + 4 * i) & 0xFFFFFFFF))
            if ca != cb:
                return (ca > cb) - (ca < cb)
        return 0

    def wmemchr(_exe, cpu, mem):
        addr, target, count = cpu.r[0], cpu.r[1] & 0xFFFFFFFF, cpu.r[2]
        for i in range(count):
            if (mem.read32((addr + 4 * i) & 0xFFFFFFFF) & 0xFFFFFFFF) == target:
                return (addr + 4 * i) & 0xFFFFFFFF
        return 0

    def tolower_(_exe, cpu, _mem):
        c = cpu.r[0] & 0xFF
        return (c + 32) if 0x41 <= c <= 0x5A else c

    def toupper_(_exe, cpu, _mem):
        c = cpu.r[0] & 0xFF
        return (c - 32) if 0x61 <= c <= 0x7A else c

    return {
        "__tolower": tolower_,
        "___tolower": tolower_,
        "_tolower": tolower_,
        "__toupper": toupper_,
        "___toupper": toupper_,
        "_toupper": toupper_,
        "_strlen": strlen,
        "_strcmp": strcmp,
        "_strncmp": strncmp,
        "_strcasecmp": strcasecmp,
        "_strncasecmp": strncasecmp,
        "_strcpy": strcpy,
        "_strncpy": strncpy,
        "_strcat": strcat,
        "_strncat": strncat,
        "_strlcpy": strlcpy,
        "_strlcat": strlcat,
        "_strchr": strchr,
        "_strrchr": strrchr,
        "_strstr": strstr,
        "_strcspn": strcspn,
        "_strpbrk": strpbrk,
        "_memcmp": memcmp,
        "_memchr": memchr,
        "_bzero": bzero,
        "_bcopy": bcopy,
        "_strdup": strdup,
        "_strndup": strndup,
        "_malloc": malloc,
        "_calloc": calloc,
        "_realloc": realloc,
        "_free": free,
        "_atoi": atoi,
        "_atof": atof,
        "_strtod": strtod,
        "_sscanf": sscanf,
        "_strtol": strtol,
        "_strtoul": strtoul,
        "_strtoll": strtoll,
        "_strtoull": strtoull,
        "_strerror": strerror,
        "_chdir": chdir,
        "_getcwd": getcwd,
        "_vsnprintf": vsnprintf,
        "_snprintf": snprintf,
        "_sprintf": sprintf,
        "___snprintf_chk": snprintf_chk,
        "___sprintf_chk": sprintf_chk,
        "_printf": printf,
        "_fprintf": fprintf,
        "_vfprintf": vfprintf,
        "_puts": puts,
        "_fputs": fputs,
        "_write": write_,
        "_fwrite": fwrite_,
        "_unlink": unlink,
        "_remove": unlink,
        "_rename": rename_,
        "_mkdir": mkdir,
        "_access": access_,
        "_open": open_,
        "_read": read_,
        "_pread": pread_,
        "_close": close_,
        "_lseek": lseek_,
        "_fopen": fopen_,
        "_fopen$DARWIN_EXTSN": fopen_,
        "_fclose": fclose_,
        "_fread": fread_,
        "_fseek": fseek_,
        "_ftell": ftell_,
        "_fflush": fflush_,
        "_feof": feof_,
        "_ferror": ferror_,
        "_fileno": fileno_,
        "_fgets": fgets_,
        "_stat": stat_,
        "_fstat": fstat_,
        "_lstat": lstat_,
        "_opendir": opendir,
        "_readdir": readdir,
        "_readdir$INODE64": readdir,
        "_readdir_r": readdir_r,
        "_closedir": closedir,
        "_basename": basename_,
        "_strerror_r": strerror_r_,
        "_statfs": statfs_,
        "_freeifaddrs": lambda _exe, _cpu, _mem: None,
        "_getifaddrs": getifaddrs_fail,
        "_wcslen": wcslen,
        "_wcscmp": wcscmp,
        "_wcscpy": wcscpy,
        "_wmemcpy": wmemcpy,
        "_wmemmove": wmemmove,
        "_wmemcmp": wmemcmp,
        "_wmemchr": wmemchr,
        "_swprintf": swprintf,
        "__maskrune": maskrune,
        "___maskrune": maskrune,
        "___memcpy_chk": fortify_copy(),
        "___memmove_chk": memmove_chk,
        "___memset_chk": memset_chk,
        "___strcat_chk": strcat_chk,
        "___strcpy_chk": strcpy_chk,
        "___strncpy_chk": strncpy_chk,
        "___assert_rtn": assert_rtn,
        "_abort": abort_,
        "_exit": abort_,
        "_abs": abs_,
        "_atol": atol_,
        "_qsort": qsort_,
        "_bsearch": bsearch_,
        "_strtok": strtok_,
        "_strtok_r": strtok_r,
        "_setlocale": setlocale_,
        "___error": errno_cell,
        "_perror": lambda _exe, _cpu, _mem: None,
        "_fsync": lambda _exe, _cpu, _mem: 0,
        "_sched_yield": lambda _exe, _cpu, _mem: 0,
        "_sched_get_priority_max": lambda _exe, _cpu, _mem: 0,
        "_sched_get_priority_min": lambda _exe, _cpu, _mem: 0,
        "__Block_copy": lambda _exe, cpu, _mem: cpu.r[0],
        "__Block_object_assign": lambda _exe, _cpu, _mem: None,
        "__Block_object_dispose": lambda _exe, _cpu, _mem: None,
    }
