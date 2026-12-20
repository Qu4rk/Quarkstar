"""Guest old libstdc++ (libstdc++.6 / GCC 4.x) ABI host shims.

The target uses the pre-C++11 copy-on-write ``std::string`` layout:

* a string object is one 32-bit pointer to its character buffer;
* at ``data - 12`` is a 3-word ``_Rep`` header: length, capacity, refcount;
* characters follow at ``data`` and are NUL-terminated.

The static empty representation is a bound guest data cell whose first 12 bytes
are zero, so ``cell + 12`` is a valid empty string pointer.

Red-black tree helpers match the 32-bit libstdc++ ``_Rb_tree_node_base`` layout:
color at +0 (0 red, 1 black), parent at +4, left at +8, right at +12. The
``_Rb_tree_header`` is itself a node base followed by the node count.
"""

from __future__ import annotations

import re
import struct

from runtime.libc import read_cstr

NODE_COLOR = 0
NODE_PARENT = 4
NODE_LEFT = 8
NODE_RIGHT = 12

RED = 0
BLACK = 1
NPOS = 0xFFFFFFFF


def _rd(mem, addr: int) -> int:
    return mem.read32(addr & 0xFFFFFFFF)


def _wr(mem, addr: int, value: int) -> None:
    mem.write32(addr & 0xFFFFFFFF, value & 0xFFFFFFFF)


def _new_rep(exe, data: bytes, capacity: int | None = None) -> int:
    mem = exe.memory
    length = len(data)
    cap = max(length, capacity if capacity is not None else length)
    base = exe.alloc(12 + cap + 1, 8)
    _wr(mem, base, length)
    _wr(mem, base + 4, cap)
    _wr(mem, base + 8, 0)
    if data:
        mem.write_bytes(base + 12, data)
    mem.write8(base + 12 + length, 0)
    return (base + 12) & 0xFFFFFFFF


def _string_bytes(mem, obj: int) -> bytes:
    if not obj:
        return b""
    data = _rd(mem, obj)
    if not data:
        return b""
    length = _rd(mem, (data - 12) & 0xFFFFFFFF)
    if length == 0:
        return b""
    if length > (1 << 24):
        raise ValueError(f"implausible guest std::string length {length}")
    return mem.read_bytes(data, length)


def _free_rep(exe, data: int) -> None:
    free = getattr(exe, "free", None)
    if free is None or not data:
        return
    try:
        free((data - 12) & 0xFFFFFFFF)
    except Exception:
        return


def _dispose_rep(exe, mem, data: int) -> None:
    """Release one COW reference (libstdc++ 4.x ``_Rep::_M_dispose``).

    The rep refcount counts owners beyond the first: 0 is unique, positive
    is shared, NPOS (-1) is a leaked/static rep that is never destroyed.
    """
    if not data:
        return
    try:
        ref_addr = (data - 4) & 0xFFFFFFFF
        ref = _rd(mem, ref_addr)
        if ref == NPOS:
            return
        if ref == 0:
            _free_rep(exe, data)
        elif ref < (1 << 24):
            _wr(mem, ref_addr, ref - 1)
    except Exception:
        return


def _set_bytes(
    exe,
    mem,
    obj: int,
    data: bytes,
    capacity: int | None = None,
    *,
    dispose: bool = False,
) -> int:
    old_data = 0
    if dispose and obj:
        try:
            old_data = _rd(mem, obj)
        except Exception:
            old_data = 0
    data_ptr = _new_rep(exe, data, capacity)
    _wr(mem, obj, data_ptr)
    if old_data:
        _dispose_rep(exe, mem, old_data)
    return data_ptr


def _append_bytes(exe, mem, obj: int, extra: bytes) -> None:
    old = _string_bytes(mem, obj)
    try:
        old_data = _rd(mem, obj)
        old_cap = _rd(mem, (old_data - 8) & 0xFFFFFFFF) if old_data else 0
    except Exception:
        old_cap = 0
    new = old + extra
    new_cap = max(len(new), old_cap * 2 if old_cap else 0, 8)
    _set_bytes(exe, mem, obj, new, new_cap, dispose=True)


def _inc_ref(mem, data: int) -> None:
    if not data:
        return
    ref = _rd(mem, (data - 4) & 0xFFFFFFFF)
    if ref != NPOS and ref < (1 << 24):
        _wr(mem, (data - 4) & 0xFFFFFFFF, (ref + 1) & 0xFFFFFFFF)


def _grab_rep(exe, mem, this: int, other: int) -> None:
    """Copy-construct a COW string rep (libstdc++ ``_M_grab``).

    A leaked rep (refcount with the sign bit set, normally NPOS) is not
    shared: copying it clones the payload into a fresh unique rep.  Sharing a
    leaked rep lets the source destructor destroy storage still referenced by
    the copy.  Sharable reps (0 or positive) are shared and refcounted.
    """
    data = _rd(mem, other)
    if not data:
        _wr(mem, this, 0)
        return
    ref = _rd(mem, (data - 4) & 0xFFFFFFFF)
    if ref & 0x80000000:
        length = _rd(mem, (data - 12) & 0xFFFFFFFF)
        if length > (1 << 24):
            raise ValueError(f"implausible guest std::string length {length}")
        payload = mem.read_bytes(data, length) if length else b""
        cap = _rd(mem, (data - 8) & 0xFFFFFFFF)
        if cap < length or cap > (1 << 24):
            cap = length
        _wr(mem, this, _new_rep(exe, payload, cap))
        return
    _inc_ref(mem, data)
    _wr(mem, this, data)


def _compare(a: bytes, b: bytes) -> int:
    if a < b:
        return -1
    if a > b:
        return 1
    return 0


def _clamp_range(data: bytes, pos: int, count: int | None = None) -> bytes:
    length = len(data)
    pos = min(max(0, pos), length)
    if count is None:
        return data[pos:]
    return data[pos : pos + count]


def _stack_arg8(mem, cpu, index: int) -> int:
    return mem.read8((cpu.r[13] + index) & 0xFFFFFFFF)


def _new_wide_rep(exe, chars: list[int], capacity: int | None = None) -> int:
    mem = exe.memory
    length = len(chars)
    cap = max(length, capacity if capacity is not None else length)
    base = exe.alloc(12 + 4 * (cap + 1), 8)
    _wr(mem, base, length)
    _wr(mem, base + 4, cap)
    _wr(mem, base + 8, 0)
    for index, ch in enumerate(chars):
        _wr(mem, base + 12 + 4 * index, ch & 0xFFFFFFFF)
    _wr(mem, base + 12 + 4 * length, 0)
    return (base + 12) & 0xFFFFFFFF


def _wide_chars(mem, obj: int) -> list[int]:
    if not obj:
        return []
    data = _rd(mem, obj)
    if not data:
        return []
    length = _rd(mem, (data - 12) & 0xFFFFFFFF)
    if length > (1 << 20):
        raise ValueError(f"implausible guest std::wstring length {length}")
    return [mem.read32((data + 4 * index) & 0xFFFFFFFF) for index in range(length)]


def _in_sub(hay: bytes, needle: bytes, start: int) -> int:
    length = len(hay)
    if start > length:
        return NPOS
    if not needle:
        return start if start <= length else NPOS
    index = hay.find(needle, start)
    return NPOS if index < 0 else index


def _in_rsub(hay: bytes, needle: bytes, pos: int) -> int:
    length = len(hay)
    if not needle:
        return min(pos, length)
    if len(needle) > length:
        return NPOS
    start = min(pos, length - len(needle))
    index = hay.rfind(needle, 0, start + len(needle))
    return NPOS if index < 0 else index


def _chars_in(text: bytes, chars: set[int], start: int, *, inverse: bool, reverse: bool) -> int:
    indices = range(len(text) - 1, -1, -1) if reverse else range(start, len(text))
    for index in indices:
        present = text[index] in chars
        if present != inverse:
            return index
    return NPOS


def _rb_is_header(mem, node: int) -> bool:
    if not node:
        return False
    parent = _rd(mem, node + NODE_PARENT)
    return (
        _rd(mem, node + NODE_COLOR) == RED
        and parent != 0
        and _rd(mem, parent + NODE_PARENT) == node
    )


def _rb_rotate_left(mem, x: int, header: int) -> None:
    y = _rd(mem, x + NODE_RIGHT)
    yl = _rd(mem, y + NODE_LEFT)
    _wr(mem, x + NODE_RIGHT, yl)
    if yl:
        _wr(mem, yl + NODE_PARENT, x)
    yp = _rd(mem, x + NODE_PARENT)
    _wr(mem, y + NODE_PARENT, yp)
    if x == _rd(mem, header + NODE_PARENT):
        _wr(mem, header + NODE_PARENT, y)
    elif x == _rd(mem, yp + NODE_LEFT):
        _wr(mem, yp + NODE_LEFT, y)
    else:
        _wr(mem, yp + NODE_RIGHT, y)
    _wr(mem, y + NODE_LEFT, x)
    _wr(mem, x + NODE_PARENT, y)


def _rb_rotate_right(mem, x: int, header: int) -> None:
    y = _rd(mem, x + NODE_LEFT)
    yr = _rd(mem, y + NODE_RIGHT)
    _wr(mem, x + NODE_LEFT, yr)
    if yr:
        _wr(mem, yr + NODE_PARENT, x)
    yp = _rd(mem, x + NODE_PARENT)
    _wr(mem, y + NODE_PARENT, yp)
    if x == _rd(mem, header + NODE_PARENT):
        _wr(mem, header + NODE_PARENT, y)
    elif x == _rd(mem, yp + NODE_RIGHT):
        _wr(mem, yp + NODE_RIGHT, y)
    else:
        _wr(mem, yp + NODE_LEFT, y)
    _wr(mem, y + NODE_RIGHT, x)
    _wr(mem, x + NODE_PARENT, y)


def std_string_shims() -> dict:
    def ctor_cstr(exe, cpu, mem):
        data = read_cstr(mem, cpu.r[1])
        _set_bytes(exe, mem, cpu.r[0], data)
        return None

    def ctor_cstr_n(exe, cpu, mem):
        src, count = cpu.r[1], cpu.r[2]
        data = mem.read_bytes(src, count) if src and count else b""
        _set_bytes(exe, mem, cpu.r[0], data)
        return None

    def ctor_copy(exe, cpu, mem):
        _grab_rep(exe, mem, cpu.r[0], cpu.r[1])
        return None

    def ctor_range(exe, cpu, mem):
        data = _string_bytes(mem, cpu.r[1])
        _set_bytes(exe, mem, cpu.r[0], _clamp_range(data, cpu.r[2], cpu.r[3]))
        return None

    def ctor_fill(exe, cpu, mem):
        count = cpu.r[1]
        byte = cpu.r[2] & 0xFF
        _set_bytes(exe, mem, cpu.r[0], bytes([byte]) * count)
        return None

    def dtor(exe, cpu, mem):
        obj = cpu.r[0]
        if obj:
            try:
                data = _rd(mem, obj)
            except Exception:
                return None
            _dispose_rep(exe, mem, data)
            try:
                _wr(mem, obj, 0)
            except Exception:
                pass
        return None

    def leak_hard(exe, cpu, mem):
        # libstdc++ COW: _M_leak_hard clones a shared rep, then marks the
        # resulting rep leaked (refcount == -1) so later mutations skip it.
        obj = cpu.r[0]
        if not obj:
            return None
        data = _rd(mem, obj)
        if not data:
            return None
        ref = _rd(mem, (data - 4) & 0xFFFFFFFF)
        if ref == NPOS:
            return None
        if ref > 0:
            length = _rd(mem, (data - 12) & 0xFFFFFFFF)
            if length > (1 << 24):
                raise ValueError(f"implausible guest std::string length {length}")
            payload = mem.read_bytes(data, length) if length else b""
            new_data = _new_rep(exe, payload)
            _wr(mem, (new_data - 4) & 0xFFFFFFFF, NPOS)
            _wr(mem, obj, new_data)
            _dispose_rep(exe, mem, data)
        else:
            _wr(mem, (data - 4) & 0xFFFFFFFF, NPOS)
        return None

    def assign_cstr(exe, cpu, mem):
        src, count = cpu.r[1], cpu.r[2]
        data = mem.read_bytes(src, count) if src and count else b""
        _set_bytes(exe, mem, cpu.r[0], data, dispose=True)
        return cpu.r[0]

    def assign_str(exe, cpu, mem):
        data = _string_bytes(mem, cpu.r[1])
        _set_bytes(exe, mem, cpu.r[0], data, dispose=True)
        return cpu.r[0]

    def append_cstr(exe, cpu, mem):
        this, src, count = cpu.r[0], cpu.r[1], cpu.r[2]
        extra = mem.read_bytes(src, count) if src and count else b""
        _append_bytes(exe, mem, this, extra)
        return this

    def append_str(exe, cpu, mem):
        this, other = cpu.r[0], cpu.r[1]
        extra = _string_bytes(mem, other)
        _append_bytes(exe, mem, this, extra)
        return this

    def append_fill(exe, cpu, mem):
        this, count, byte = cpu.r[0], cpu.r[1], cpu.r[2] & 0xFF
        _append_bytes(exe, mem, this, bytes([byte]) * count)
        return this

    def push_back(exe, cpu, mem):
        this = cpu.r[0]
        ch = cpu.r[1] & 0xFF
        if not this:
            return None
        data = _rd(mem, this)
        if not data:
            _wr(mem, this, _new_rep(exe, bytes([ch]), 8))
            return None
        length = _rd(mem, (data - 12) & 0xFFFFFFFF)
        if length > (1 << 24):
            raise ValueError(f"implausible guest std::string length {length}")
        cap = _rd(mem, (data - 8) & 0xFFFFFFFF)
        ref = _rd(mem, (data - 4) & 0xFFFFFFFF)
        shared = ref not in (0, NPOS)
        if not shared and length < cap:
            mem.write8((data + length) & 0xFFFFFFFF, ch)
            mem.write8((data + length + 1) & 0xFFFFFFFF, 0)
            _wr(mem, (data - 12) & 0xFFFFFFFF, length + 1)
            return None
        payload = mem.read_bytes(data, length) if length else b""
        new_cap = max(length + 1, cap * 2 if cap else 0, 8)
        _set_bytes(exe, mem, this, payload + bytes([ch]), new_cap, dispose=True)
        return None

    def insert_cstr(exe, cpu, mem):
        this, pos, src, count = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        old = _string_bytes(mem, this)
        pos = min(pos, len(old))
        extra = mem.read_bytes(src, count) if src and count else b""
        _set_bytes(exe, mem, this, old[:pos] + extra + old[pos:], dispose=True)
        return this

    def replace_cstr(exe, cpu, mem):
        this, pos, count, src = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        extra = _stack_arg8(mem, cpu, 0)
        old = _string_bytes(mem, this)
        pos = min(pos, len(old))
        count = min(count, len(old) - pos)
        new = mem.read_bytes(src, extra) if src and extra else b""
        _set_bytes(exe, mem, this, old[:pos] + new + old[pos + count :], dispose=True)
        return this

    def replace_aux(exe, cpu, mem):
        this, pos, count, fill = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        byte = _stack_arg8(mem, cpu, 0)
        old = _string_bytes(mem, this)
        pos = min(pos, len(old))
        count = min(count, len(old) - pos)
        _set_bytes(exe, mem, this, old[:pos] + bytes([byte]) * fill + old[pos + count :], dispose=True)
        return this

    def replace_safe(exe, cpu, mem):
        this, pos, count, src = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        extra = _stack_arg8(mem, cpu, 0)
        old = _string_bytes(mem, this)
        pos = min(pos, len(old))
        count = min(count, len(old) - pos)
        new = mem.read_bytes(src, extra) if src and extra else b""
        _set_bytes(exe, mem, this, old[:pos] + new + old[pos + count :], dispose=True)
        return this

    def mutate(exe, cpu, mem):
        this, pos, count, fill = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        old = _string_bytes(mem, this)
        pos = min(pos, len(old))
        count = min(count, len(old) - pos)
        _set_bytes(exe, mem, this, old[:pos] + b"\x00" * fill + old[pos + count :], dispose=True)
        return None

    def erase(exe, cpu, mem):
        this, pos, count = cpu.r[0], cpu.r[1], cpu.r[2]
        old = _string_bytes(mem, this)
        pos = min(pos, len(old))
        if count == NPOS:
            count = len(old) - pos
        _set_bytes(exe, mem, this, old[:pos] + old[pos + count :], dispose=True)
        return this

    def resize(exe, cpu, mem):
        this, size, byte = cpu.r[0], cpu.r[1], cpu.r[2] & 0xFF
        old = _string_bytes(mem, this)
        if size <= len(old):
            new = old[:size]
        else:
            new = old + bytes([byte]) * (size - len(old))
        _set_bytes(exe, mem, this, new, dispose=True)
        return None

    def reserve(exe, cpu, mem):
        this = cpu.r[0]
        want = cpu.r[1] & 0xFFFFFFFF
        if not this:
            return None
        data = _rd(mem, this)
        if not data:
            _wr(mem, this, _new_rep(exe, b"", want))
            return None
        length = _rd(mem, (data - 12) & 0xFFFFFFFF)
        cap = _rd(mem, (data - 8) & 0xFFFFFFFF)
        ref = _rd(mem, (data - 4) & 0xFFFFFFFF)
        shared = ref not in (0, NPOS)
        if want <= cap and not shared:
            return None
        payload = mem.read_bytes(data, length) if length else b""
        new_cap = max(want, length, cap)
        if cap:
            new_cap = max(new_cap, cap * 2)
        _wr(mem, this, _new_rep(exe, payload, new_cap))
        _dispose_rep(exe, mem, data)
        return None

    def swap(_exe, cpu, mem):
        left, right = cpu.r[0], cpu.r[1]
        a, b = _rd(mem, left), _rd(mem, right)
        _wr(mem, left, b)
        _wr(mem, right, a)
        return None

    def at(_exe, cpu, mem):
        this, pos = cpu.r[0], cpu.r[1]
        data = _rd(mem, this)
        if not data:
            return 0
        return (data + pos) & 0xFFFFFFFF

    def rep_create(exe, cpu, mem):
        capacity = cpu.r[0]
        base = exe.alloc(12 + capacity + 1, 8)
        _wr(mem, base, 0)
        _wr(mem, base + 4, capacity)
        _wr(mem, base + 8, 0)
        mem.write8(base + 12, 0)
        return base

    def rep_destroy(exe, cpu, mem):
        base = cpu.r[0]
        if base:
            try:
                ref = _rd(mem, (base + 8) & 0xFFFFFFFF)
            except Exception:
                ref = NPOS
            if ref != NPOS:
                free = getattr(exe, "free", None)
                if free is not None:
                    free(base)
        return None

    def compare_str(_exe, cpu, mem):
        return _compare(_string_bytes(mem, cpu.r[0]), _string_bytes(mem, cpu.r[1]))

    def compare_cstr(_exe, cpu, mem):
        return _compare(_string_bytes(mem, cpu.r[0]), read_cstr(mem, cpu.r[1]))

    def compare_range_cstr(_exe, cpu, mem):
        old = _string_bytes(mem, cpu.r[0])
        return _compare(_clamp_range(old, cpu.r[1], cpu.r[2]), read_cstr(mem, cpu.r[3]))

    def compare_range_cstr_n(_exe, cpu, mem):
        old = _string_bytes(mem, cpu.r[0])
        extra = _stack_arg8(mem, cpu, 0)
        right = mem.read_bytes(cpu.r[3], extra) if cpu.r[3] and extra else b""
        return _compare(_clamp_range(old, cpu.r[1], cpu.r[2]), right)

    def compare_range_str(_exe, cpu, mem):
        old = _string_bytes(mem, cpu.r[0])
        right = _string_bytes(mem, cpu.r[3])
        return _compare(_clamp_range(old, cpu.r[1], cpu.r[2]), right)

    def find_cstr(_exe, cpu, mem):
        hay = _string_bytes(mem, cpu.r[0])
        needle = mem.read_bytes(cpu.r[1], cpu.r[3]) if cpu.r[1] and cpu.r[3] else b""
        return _in_sub(hay, needle, cpu.r[2])

    def find_char(_exe, cpu, mem):
        hay = _string_bytes(mem, cpu.r[0])
        return _in_sub(hay, bytes([cpu.r[1] & 0xFF]), cpu.r[2])

    def rfind_cstr(_exe, cpu, mem):
        hay = _string_bytes(mem, cpu.r[0])
        needle = mem.read_bytes(cpu.r[1], cpu.r[3]) if cpu.r[1] and cpu.r[3] else b""
        return _in_rsub(hay, needle, cpu.r[2])

    def rfind_char(_exe, cpu, mem):
        hay = _string_bytes(mem, cpu.r[0])
        return _in_rsub(hay, bytes([cpu.r[1] & 0xFF]), cpu.r[2])

    def find_first_of(_exe, cpu, mem):
        hay = _string_bytes(mem, cpu.r[0])
        chars = set(mem.read_bytes(cpu.r[1], cpu.r[3])) if cpu.r[1] and cpu.r[3] else set()
        pos = cpu.r[2]
        return NPOS if pos > len(hay) else _chars_in(hay, chars, pos, inverse=False, reverse=False)

    def find_last_of(_exe, cpu, mem):
        hay = _string_bytes(mem, cpu.r[0])
        chars = set(mem.read_bytes(cpu.r[1], cpu.r[3])) if cpu.r[1] and cpu.r[3] else set()
        pos = min(cpu.r[2], len(hay))
        return _chars_in(hay, chars, 0, inverse=False, reverse=True) if pos >= len(hay) else (
            _chars_in(hay[: pos + 1], chars, 0, inverse=False, reverse=True)
        )

    def find_first_not_of(_exe, cpu, mem):
        hay = _string_bytes(mem, cpu.r[0])
        chars = set(mem.read_bytes(cpu.r[1], cpu.r[3])) if cpu.r[1] and cpu.r[3] else set()
        pos = cpu.r[2]
        return NPOS if pos > len(hay) else _chars_in(hay, chars, pos, inverse=True, reverse=False)

    def find_first_not_of_char(_exe, cpu, mem):
        hay = _string_bytes(mem, cpu.r[0])
        return _chars_in(hay, {cpu.r[1] & 0xFF}, cpu.r[2], inverse=True, reverse=False)

    def find_last_not_of(_exe, cpu, mem):
        hay = _string_bytes(mem, cpu.r[0])
        chars = set(mem.read_bytes(cpu.r[1], cpu.r[3])) if cpu.r[1] and cpu.r[3] else set()
        pos = min(cpu.r[2], len(hay))
        return _chars_in(hay[: pos + 1], chars, 0, inverse=True, reverse=True)

    def find_last_not_of_char(_exe, cpu, mem):
        hay = _string_bytes(mem, cpu.r[0])
        pos = min(cpu.r[2], len(hay))
        return _chars_in(hay[: pos + 1], {cpu.r[1] & 0xFF}, 0, inverse=True, reverse=True)

    def substr(exe, cpu, mem):
        result, source, pos, count = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        data = _clamp_range(_string_bytes(mem, source), pos, count)
        _set_bytes(exe, mem, result, data)
        return result

    # ---- std::basic_string<wchar_t> (libstdc++ COW, 4-byte elements) ----

    def wctor_copy(exe, cpu, mem):
        this, other = cpu.r[0], cpu.r[1]
        data = _rd(mem, other)
        if not data:
            _wr(mem, this, 0)
            return None
        ref = _rd(mem, (data - 4) & 0xFFFFFFFF)
        if ref & 0x80000000:
            _wr(mem, this, _new_wide_rep(exe, _wide_chars(mem, other)))
            return None
        _inc_ref(mem, data)
        _wr(mem, this, data)
        return None

    def wassign(exe, cpu, mem):
        this, other = cpu.r[0], cpu.r[1]
        old_data = _rd(mem, this)
        _wr(mem, this, _new_wide_rep(exe, _wide_chars(mem, other)))
        _dispose_rep(exe, mem, old_data)
        return this

    def wpush_back(exe, cpu, mem):
        this = cpu.r[0]
        ch = cpu.r[1] & 0xFFFFFFFF
        if not this:
            return None
        data = _rd(mem, this)
        if not data:
            _wr(mem, this, _new_wide_rep(exe, [ch], 8))
            return None
        length = _rd(mem, (data - 12) & 0xFFFFFFFF)
        if length > (1 << 20):
            raise ValueError(f"implausible guest std::wstring length {length}")
        cap = _rd(mem, (data - 8) & 0xFFFFFFFF)
        ref = _rd(mem, (data - 4) & 0xFFFFFFFF)
        shared = ref not in (0, NPOS)
        if not shared and length < cap:
            _wr(mem, data + 4 * length, ch)
            _wr(mem, data + 4 * (length + 1), 0)
            _wr(mem, (data - 12) & 0xFFFFFFFF, length + 1)
            return None
        chars = _wide_chars(mem, this)
        chars.append(ch)
        old_data = data
        new_cap = max(length + 1, cap * 2 if cap else 0, 8)
        _wr(mem, this, _new_wide_rep(exe, chars, new_cap))
        _dispose_rep(exe, mem, old_data)
        return None

    def wmutate(exe, cpu, mem):
        this, pos, len1, len2 = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
        old = _wide_chars(mem, this)
        pos = min(pos, len(old))
        len1 = min(len1, len(old) - pos)
        new = old[:pos] + [0] * len2 + old[pos + len1 :]
        old_data = _rd(mem, this)
        _wr(mem, this, _new_wide_rep(exe, new))
        _dispose_rep(exe, mem, old_data)
        return None

    def wrep_destroy(_exe, _cpu, _mem):
        return None

    return {
        "__ZNSbIwSt11char_traitsIwESaIwEE4_Rep10_M_destroyERKS1_": wrep_destroy,
        "__ZNSbIwSt11char_traitsIwESaIwEE6assignERKS2_": wassign,
        "__ZNSbIwSt11char_traitsIwESaIwEE9_M_mutateEmmm": wmutate,
        "__ZNSbIwSt11char_traitsIwESaIwEE9push_backEw": wpush_back,
        "__ZNSbIwSt11char_traitsIwESaIwEEC1ERKS2_": wctor_copy,
        "__ZNSsC1EPKcRKSaIcE": ctor_cstr,
        "__ZNSsC1EPKcmRKSaIcE": ctor_cstr_n,
        "__ZNSsC1ERKSs": ctor_copy,
        "__ZNSsC1ERKSsmm": ctor_range,
        "__ZNSsC1EmcRKSaIcE": ctor_fill,
        "__ZNSsD1Ev": dtor,
        "__ZNSsD2Ev": dtor,
        "__ZNSs12_M_leak_hardEv": leak_hard,
        "__ZNSs6assignEPKcm": assign_cstr,
        "__ZNSs6assignERKSs": assign_str,
        "__ZNSs6appendEPKcm": append_cstr,
        "__ZNSs6appendERKSs": append_str,
        "__ZNSs6appendEmc": append_fill,
        "__ZNSs9push_backEc": push_back,
        "__ZNSs6insertEmPKcm": insert_cstr,
        "__ZNSs7replaceEmmPKcm": replace_cstr,
        "__ZNSs14_M_replace_auxEmmmc": replace_aux,
        "__ZNSs15_M_replace_safeEmmPKcm": replace_safe,
        "__ZNSs9_M_mutateEmmm": mutate,
        "__ZNSs5eraseEmm": erase,
        "__ZNSs6resizeEmc": resize,
        "__ZNSs7reserveEm": reserve,
        "__ZNSs4swapERSs": swap,
        "__ZNSs2atEm": at,
        "__ZNSs4_Rep9_S_createEmmRKSaIcE": rep_create,
        "__ZNSs4_Rep10_M_destroyERKSaIcE": rep_destroy,
        "__ZNKSs7compareERKSs": compare_str,
        "__ZNKSs7compareEPKc": compare_cstr,
        "__ZNKSs7compareEmmPKc": compare_range_cstr,
        "__ZNKSs7compareEmmPKcm": compare_range_cstr_n,
        "__ZNKSs7compareEmmRKSs": compare_range_str,
        "__ZNKSs4findEPKcmm": find_cstr,
        "__ZNKSs4findEcm": find_char,
        "__ZNKSs5rfindEPKcmm": rfind_cstr,
        "__ZNKSs5rfindEcm": rfind_char,
        "__ZNKSs13find_first_ofEPKcmm": find_first_of,
        "__ZNKSs12find_last_ofEPKcmm": find_last_of,
        "__ZNKSs17find_first_not_ofEPKcmm": find_first_not_of,
        "__ZNKSs17find_first_not_ofEcm": find_first_not_of_char,
        "__ZNKSs16find_last_not_ofEPKcmm": find_last_not_of,
        "__ZNKSs16find_last_not_ofEcm": find_last_not_of_char,
        "__ZNKSs6substrEmm": substr,
    }


def rb_tree_shims() -> dict:
    def insert_and_rebalance(_exe, cpu, mem):
        insert_left = cpu.r[0] & 0xFF
        x, parent, header = cpu.r[1], cpu.r[2], cpu.r[3]
        _wr(mem, x + NODE_PARENT, parent)
        if insert_left:
            _wr(mem, parent + NODE_LEFT, x)
            if parent == header:
                _wr(mem, header + NODE_PARENT, x)
                _wr(mem, header + NODE_RIGHT, x)
            elif parent == _rd(mem, header + NODE_LEFT):
                _wr(mem, header + NODE_LEFT, x)
        else:
            _wr(mem, parent + NODE_RIGHT, x)
            if parent == _rd(mem, header + NODE_RIGHT):
                _wr(mem, header + NODE_RIGHT, x)
        _wr(mem, x + NODE_LEFT, 0)
        _wr(mem, x + NODE_RIGHT, 0)
        _wr(mem, x + NODE_COLOR, RED)
        while (
            x != _rd(mem, header + NODE_PARENT)
            and _rd(mem, _rd(mem, x + NODE_PARENT) + NODE_COLOR) == RED
        ):
            xp = _rd(mem, x + NODE_PARENT)
            xpp = _rd(mem, xp + NODE_PARENT)
            if xp == _rd(mem, xpp + NODE_LEFT):
                y = _rd(mem, xpp + NODE_RIGHT)
                if y and _rd(mem, y + NODE_COLOR) == RED:
                    _wr(mem, xp + NODE_COLOR, BLACK)
                    _wr(mem, y + NODE_COLOR, BLACK)
                    _wr(mem, xpp + NODE_COLOR, RED)
                    x = xpp
                    continue
                if x == _rd(mem, xp + NODE_RIGHT):
                    x = xp
                    _rb_rotate_left(mem, x, header)
                _wr(mem, _rd(mem, x + NODE_PARENT) + NODE_COLOR, BLACK)
                _wr(mem, xpp + NODE_COLOR, RED)
                _rb_rotate_right(mem, xpp, header)
            else:
                y = _rd(mem, xpp + NODE_LEFT)
                if y and _rd(mem, y + NODE_COLOR) == RED:
                    _wr(mem, xp + NODE_COLOR, BLACK)
                    _wr(mem, y + NODE_COLOR, BLACK)
                    _wr(mem, xpp + NODE_COLOR, RED)
                    x = xpp
                    continue
                if x == _rd(mem, xp + NODE_LEFT):
                    x = xp
                    _rb_rotate_right(mem, x, header)
                _wr(mem, _rd(mem, x + NODE_PARENT) + NODE_COLOR, BLACK)
                _wr(mem, xpp + NODE_COLOR, RED)
                _rb_rotate_left(mem, xpp, header)
        root = _rd(mem, header + NODE_PARENT)
        if root:
            _wr(mem, root + NODE_COLOR, BLACK)
        return None

    def increment(_exe, cpu, mem):
        x = cpu.r[0]
        if _rd(mem, x + NODE_RIGHT):
            x = _rd(mem, x + NODE_RIGHT)
            while _rd(mem, x + NODE_LEFT):
                x = _rd(mem, x + NODE_LEFT)
            return x
        y = _rd(mem, x + NODE_PARENT)
        while True:
            if not y:
                return x
            if _rb_is_header(mem, y):
                return y
            if x != _rd(mem, y + NODE_RIGHT):
                return y
            x = y
            y = _rd(mem, x + NODE_PARENT)

    def decrement(_exe, cpu, mem):
        x = cpu.r[0]
        if _rb_is_header(mem, x):
            return _rd(mem, x + NODE_RIGHT)
        if _rd(mem, x + NODE_LEFT):
            x = _rd(mem, x + NODE_LEFT)
            while _rd(mem, x + NODE_RIGHT):
                x = _rd(mem, x + NODE_RIGHT)
            return x
        while True:
            y = _rd(mem, x + NODE_PARENT)
            if not y:
                return x
            if _rb_is_header(mem, y):
                return y
            if x != _rd(mem, y + NODE_LEFT):
                return y
            x = y

    def rebalance_for_erase(_exe, cpu, mem):
        z, header = cpu.r[0], cpu.r[1]
        root_slot = header + NODE_PARENT
        left_slot = header + NODE_LEFT
        right_slot = header + NODE_RIGHT
        y = z
        x = 0
        x_parent = 0
        if _rd(mem, y + NODE_LEFT) == 0:
            x = _rd(mem, y + NODE_RIGHT)
        elif _rd(mem, y + NODE_RIGHT) == 0:
            x = _rd(mem, y + NODE_LEFT)
        else:
            y = _rd(mem, y + NODE_RIGHT)
            while _rd(mem, y + NODE_LEFT):
                y = _rd(mem, y + NODE_LEFT)
            x = _rd(mem, y + NODE_RIGHT)
        if y != z:
            z_left = _rd(mem, z + NODE_LEFT)
            _wr(mem, z_left + NODE_PARENT, y)
            _wr(mem, y + NODE_LEFT, z_left)
            z_right = _rd(mem, z + NODE_RIGHT)
            if y != z_right:
                y_parent = _rd(mem, y + NODE_PARENT)
                x_parent = y_parent
                if x:
                    _wr(mem, x + NODE_PARENT, y_parent)
                _wr(mem, y_parent + NODE_LEFT, x)
                _wr(mem, y + NODE_RIGHT, z_right)
                _wr(mem, z_right + NODE_PARENT, y)
            else:
                x_parent = y
            z_parent = _rd(mem, z + NODE_PARENT)
            if _rd(mem, root_slot) == z:
                _wr(mem, root_slot, y)
            elif _rd(mem, z_parent + NODE_LEFT) == z:
                _wr(mem, z_parent + NODE_LEFT, y)
            else:
                _wr(mem, z_parent + NODE_RIGHT, y)
            _wr(mem, y + NODE_PARENT, z_parent)
            y_color = _rd(mem, y + NODE_COLOR)
            _wr(mem, y + NODE_COLOR, _rd(mem, z + NODE_COLOR))
            _wr(mem, z + NODE_COLOR, y_color)
            y = z
        else:
            z_parent = _rd(mem, z + NODE_PARENT)
            x_parent = z_parent
            if x:
                _wr(mem, x + NODE_PARENT, z_parent)
            if _rd(mem, root_slot) == z:
                _wr(mem, root_slot, x)
            elif _rd(mem, z_parent + NODE_LEFT) == z:
                _wr(mem, z_parent + NODE_LEFT, x)
            else:
                _wr(mem, z_parent + NODE_RIGHT, x)
            if _rd(mem, left_slot) == z:
                if _rd(mem, z + NODE_RIGHT) == 0:
                    _wr(mem, left_slot, z_parent)
                else:
                    m = x
                    while _rd(mem, m + NODE_LEFT):
                        m = _rd(mem, m + NODE_LEFT)
                    _wr(mem, left_slot, m)
            if _rd(mem, right_slot) == z:
                if _rd(mem, z + NODE_LEFT) == 0:
                    _wr(mem, right_slot, z_parent)
                else:
                    m = x
                    while _rd(mem, m + NODE_RIGHT):
                        m = _rd(mem, m + NODE_RIGHT)
                    _wr(mem, right_slot, m)
        if _rd(mem, y + NODE_COLOR) != RED:
            root = _rd(mem, root_slot)
            while x != root and (x == 0 or _rd(mem, x + NODE_COLOR) == BLACK):
                if x == _rd(mem, x_parent + NODE_LEFT):
                    w = _rd(mem, x_parent + NODE_RIGHT)
                    if _rd(mem, w + NODE_COLOR) == RED:
                        _wr(mem, w + NODE_COLOR, BLACK)
                        _wr(mem, x_parent + NODE_COLOR, RED)
                        _rb_rotate_left(mem, x_parent, header)
                        w = _rd(mem, x_parent + NODE_RIGHT)
                    wl = _rd(mem, w + NODE_LEFT)
                    wr = _rd(mem, w + NODE_RIGHT)
                    if (wl == 0 or _rd(mem, wl + NODE_COLOR) == BLACK) and (
                        wr == 0 or _rd(mem, wr + NODE_COLOR) == BLACK
                    ):
                        _wr(mem, w + NODE_COLOR, RED)
                        x = x_parent
                        x_parent = _rd(mem, x_parent + NODE_PARENT)
                    else:
                        if wr == 0 or _rd(mem, wr + NODE_COLOR) == BLACK:
                            if wl:
                                _wr(mem, wl + NODE_COLOR, BLACK)
                            _wr(mem, w + NODE_COLOR, RED)
                            _rb_rotate_right(mem, w, header)
                            w = _rd(mem, x_parent + NODE_RIGHT)
                        _wr(mem, w + NODE_COLOR, _rd(mem, x_parent + NODE_COLOR))
                        _wr(mem, x_parent + NODE_COLOR, BLACK)
                        wr = _rd(mem, w + NODE_RIGHT)
                        if wr:
                            _wr(mem, wr + NODE_COLOR, BLACK)
                        _rb_rotate_left(mem, x_parent, header)
                        break
                else:
                    w = _rd(mem, x_parent + NODE_LEFT)
                    if _rd(mem, w + NODE_COLOR) == RED:
                        _wr(mem, w + NODE_COLOR, BLACK)
                        _wr(mem, x_parent + NODE_COLOR, RED)
                        _rb_rotate_right(mem, x_parent, header)
                        w = _rd(mem, x_parent + NODE_LEFT)
                    wl = _rd(mem, w + NODE_LEFT)
                    wr = _rd(mem, w + NODE_RIGHT)
                    if (wr == 0 or _rd(mem, wr + NODE_COLOR) == BLACK) and (
                        wl == 0 or _rd(mem, wl + NODE_COLOR) == BLACK
                    ):
                        _wr(mem, w + NODE_COLOR, RED)
                        x = x_parent
                        x_parent = _rd(mem, x_parent + NODE_PARENT)
                    else:
                        if wl == 0 or _rd(mem, wl + NODE_COLOR) == BLACK:
                            if wr:
                                _wr(mem, wr + NODE_COLOR, BLACK)
                            _wr(mem, w + NODE_COLOR, RED)
                            _rb_rotate_left(mem, w, header)
                            w = _rd(mem, x_parent + NODE_LEFT)
                        _wr(mem, w + NODE_COLOR, _rd(mem, x_parent + NODE_COLOR))
                        _wr(mem, x_parent + NODE_COLOR, BLACK)
                        wl = _rd(mem, w + NODE_LEFT)
                        if wl:
                            _wr(mem, wl + NODE_COLOR, BLACK)
                        _rb_rotate_right(mem, x_parent, header)
                        break
            if x:
                _wr(mem, x + NODE_COLOR, BLACK)
        return y

    return {
        "__ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_": insert_and_rebalance,
        "__ZSt28_Rb_tree_rebalance_for_erasePSt18_Rb_tree_node_baseRS_": rebalance_for_erase,
        "__ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base": increment,
        "__ZSt18_Rb_tree_incrementPKSt18_Rb_tree_node_base": increment,
        "__ZSt18_Rb_tree_decrementPSt18_Rb_tree_node_base": decrement,
        "__ZSt18_Rb_tree_decrementPKSt18_Rb_tree_node_base": decrement,
    }


def list_shims() -> dict:
    def hook(_exe, cpu, mem):
        node, pos = cpu.r[0], cpu.r[1]
        prev = _rd(mem, pos + 4)
        _wr(mem, node, pos)
        _wr(mem, node + 4, prev)
        _wr(mem, prev, node)
        _wr(mem, pos + 4, node)
        return None

    def unhook(_exe, cpu, mem):
        node = cpu.r[0]
        prev = _rd(mem, node + 4)
        nxt = _rd(mem, node)
        _wr(mem, prev, nxt)
        _wr(mem, nxt + 4, prev)
        _wr(mem, node, node)
        _wr(mem, node + 4, node)
        return None

    def transfer(_exe, cpu, mem):
        # this = destination position node, r1 = \_\_first, r2 = \_\_last
        pos, first, last = cpu.r[0], cpu.r[1], cpu.r[2]
        if pos == last:
            return None
        last_prev = _rd(mem, last + 4)
        first_prev = _rd(mem, first + 4)
        pos_prev = _rd(mem, pos + 4)
        # Remove [first, last) from its old position.
        _wr(mem, last_prev, pos)
        _wr(mem, first_prev, last)
        _wr(mem, pos_prev, first)
        # Splice [first, last) before pos.
        _wr(mem, pos + 4, last_prev)
        _wr(mem, last + 4, first_prev)
        _wr(mem, first + 4, pos_prev)
        return None

    def swap(_exe, cpu, mem):
        x, y = cpu.r[0], cpu.r[1]
        if x == y:
            return None
        nx, px = _rd(mem, x), _rd(mem, x + 4)
        ny, py = _rd(mem, y), _rd(mem, y + 4)
        x_empty = nx == x
        y_empty = ny == y
        if x_empty and y_empty:
            return None
        if x_empty:
            _wr(mem, x, ny)
            _wr(mem, x + 4, py)
            _wr(mem, ny + 4, x)
            _wr(mem, py, x)
            _wr(mem, y, y)
            _wr(mem, y + 4, y)
            return None
        if y_empty:
            _wr(mem, y, nx)
            _wr(mem, y + 4, px)
            _wr(mem, nx + 4, y)
            _wr(mem, px, y)
            _wr(mem, x, x)
            _wr(mem, x + 4, x)
            return None
        _wr(mem, x, ny)
        _wr(mem, x + 4, py)
        _wr(mem, y, nx)
        _wr(mem, y + 4, px)
        _wr(mem, ny + 4, x)
        _wr(mem, py, x)
        _wr(mem, nx + 4, y)
        _wr(mem, px, y)
        return None

    return {
        "__ZNSt15_List_node_base4hookEPS_": hook,
        "__ZNSt15_List_node_base6unhookEv": unhook,
        "__ZNSt15_List_node_base8transferEPS_S0_": transfer,
        "__ZNSt15_List_node_base4swapERS_S0_": swap,
    }


def cxx_shims() -> dict:
    shims = {}
    shims.update(std_string_shims())
    shims.update(rb_tree_shims())
    shims.update(list_shims())

    def operator_new_aligned(exe, cpu, _mem):
        return exe.alloc(cpu.r[0], 8)

    def operator_new_nothrow(exe, cpu, _mem):
        try:
            return exe.alloc(cpu.r[0], 8)
        except Exception:
            return 0

    def operator_delete(exe, cpu, _mem):
        exe.free(cpu.r[0])
        return None

    def guard_acquire(_exe, cpu, mem):
        guard = cpu.r[0]
        if not guard:
            return 0
        if mem.read8(guard) == 0:
            mem.write8((guard + 1) & 0xFFFFFFFF, 1)
            return 1
        return 0

    def guard_release(_exe, cpu, mem):
        guard = cpu.r[0]
        if guard:
            mem.write8(guard, 1)
            mem.write8((guard + 1) & 0xFFFFFFFF, 0)
        return None

    def guard_abort(_exe, cpu, mem):
        guard = cpu.r[0]
        if guard:
            mem.write8((guard + 1) & 0xFFFFFFFF, 0)
        return None

    def cxa_atexit(exe, cpu, _mem):
        table = getattr(exe, "_cxa_atexit", None)
        if table is None:
            table = []
            exe._cxa_atexit = table
        table.append((cpu.r[0], cpu.r[1], cpu.r[2]))
        return 0

    def cxa_finalize(_exe, _cpu, _mem):
        return 0

    def ios_base_noop(_exe, _cpu, _mem):
        return None

    def sync_with_stdio(_exe, _cpu, _mem):
        return 1

    def exception_what(exe, _cpu, _mem):
        text = getattr(exe, "_bad_alloc_text", None)
        if text is None:
            text = exe.alloc(32, 8)
            exe.memory.write_bytes(text, b"std::bad_alloc\x00")
            exe._bad_alloc_text = text
        return text

    def throw_bad_alloc(_exe, _cpu, _mem):
        from runtime.executor import ExecutionError

        raise ExecutionError("guest threw std::bad_alloc")

    def cxa_alloc_exception(exe, cpu, _mem):
        return exe.alloc(max(16, cpu.r[0]), 8)

    def cxa_noop(_exe, _cpu, _mem):
        return 0

    def _sstream_map(exe):
        data = getattr(exe, "_sstream_map", None)
        if data is None:
            data = {"base": {}, "ostream": {}, "streambuf": {}, "owner": {}, "buf": {}}
            exe._sstream_map = data
        return data

    def _register_sstream(exe, base: int, initial: bytes = b"") -> bytearray:
        data = _sstream_map(exe)
        buf = bytearray(initial)
        data["base"][base] = buf
        for offset in (0, 4, 8, 12, 16):
            ptr = (base + offset) & 0xFFFFFFFF
            data["ostream"][ptr] = buf
            data["streambuf"][ptr] = buf
            data.setdefault("owner", {})[ptr] = base
        return buf

    def _stream_base(exe, ptr: int):
        return _sstream_map(exe).get("owner", {}).get(ptr)

    def _or_stream_state(exe, mem, ptr: int, bits: int) -> None:
        base = _stream_base(exe, ptr)
        if base is not None:
            addr = (base + 0x14) & 0xFFFFFFFF
            mem.write8(addr, (mem.read8(addr) | bits) & 0xFF)

    def _find_sstream_buf(exe, ptr: int):
        data = _sstream_map(exe)
        for table in (data["ostream"], data["streambuf"], data["base"]):
            buf = table.get(ptr)
            if buf is not None:
                return buf
        return None

    def _init_sstream_guest(exe, mem, base: int) -> None:
        # The guest also touches a few ABI fields directly (the ostream vptr is
        # used to locate ios_base flags; the inline destructor releases the
        # stringbuf _M_string and sets vptrs from the imported VTT).
        vt = getattr(exe, "_fake_sstream_vtable", None)
        if vt is None:
            vt = (exe.alloc(32, 8) + 12) & 0xFFFFFFFF
            exe._fake_sstream_vtable = vt
        # Primary and secondary vptrs (basic_iostream/istream/ostream base
        # subobjects) are all reached through inline guest code.  The guest
        # converts the stream pointer to its virtual basic_ios base by reading
        # the virtual-base offset from [primary vptr - 12].
        for off in (0, 4, 8):
            _wr(mem, (base + off) & 0xFFFFFFFF, vt)
        # ios_base/basic_ios stream state byte (embedded iostate: bad=1, eof=2,
        # fail=4); guest inline code tests eofbit after extractions.
        mem.write8((base + 0x14) & 0xFFFFFFFF, 0)
        empty = exe._symbol_cell("__ZNSs4_Rep20_S_empty_rep_storageE")
        _wr(mem, (base + 0x30) & 0xFFFFFFFF, (empty + 12) & 0xFFFFFFFF)

    def sstream_ctor_mode(exe, cpu, mem):
        base = cpu.r[0]
        _init_sstream_guest(exe, mem, base)
        _register_sstream(exe, base)
        return None

    def sstream_ctor_string(exe, cpu, mem):
        base = cpu.r[0]
        initial = _string_bytes(mem, cpu.r[1])
        _init_sstream_guest(exe, mem, base)
        _register_sstream(exe, base, initial)
        return None

    def sstream_dtor(exe, cpu, _mem):
        data = _sstream_map(exe)
        base = cpu.r[0]
        data["base"].pop(base, None)
        for offset in (0, 4, 8, 12, 16):
            addr = (base + offset) & 0xFFFFFFFF
            data["ostream"].pop(addr, None)
            data["streambuf"].pop(addr, None)
            data.setdefault("owner", {}).pop(addr, None)
        return None

    def basic_ios_clear(exe, cpu, mem):
        # basic_ios::clear(iostate state): the guest passes the virtual-base
        # basic_ios pointer; map it back to the owning stringstream object.
        ptr, state = cpu.r[0], cpu.r[1] & 0xFF
        base = _stream_base(exe, ptr)
        if base is not None:
            mem.write8((base + 0x14) & 0xFFFFFFFF, state)
        return None

    def ostream_insert(exe, cpu, mem):
        ptr, cstr, count = cpu.r[0], cpu.r[1], cpu.r[2]
        buf = _find_sstream_buf(exe, ptr)
        if buf is not None and cstr and count > 0:
            try:
                buf.extend(mem.read_bytes(cstr, count))
            except Exception:
                pass
        return ptr

    def ostream_int(exe, cpu, _mem):
        ptr = cpu.r[0]
        value = cpu.r[1]
        if value >= 0x80000000:
            value -= 0x100000000
        buf = _find_sstream_buf(exe, ptr)
        if buf is not None:
            buf.extend(str(value).encode("ascii"))
        return ptr

    def ostream_short(exe, cpu, _mem):
        ptr = cpu.r[0]
        value = cpu.r[1] & 0xFFFF
        if value >= 0x8000:
            value -= 0x10000
        buf = _find_sstream_buf(exe, ptr)
        if buf is not None:
            buf.extend(str(value).encode("ascii"))
        return ptr

    def ostream_uint(exe, cpu, _mem):
        ptr = cpu.r[0]
        value = cpu.r[1] & 0xFFFFFFFF
        buf = _find_sstream_buf(exe, ptr)
        if buf is not None:
            buf.extend(str(value).encode("ascii"))
        return ptr

    def ostream_ulong(exe, cpu, _mem):
        ptr = cpu.r[0]
        value = cpu.r[1] & 0xFFFFFFFF
        buf = _find_sstream_buf(exe, ptr)
        if buf is not None:
            buf.extend(str(value).encode("ascii"))
        return ptr

    def ostream_long(exe, cpu, _mem):
        ptr = cpu.r[0]
        value = cpu.r[1] & 0xFFFFFFFF
        if value >= 0x80000000:
            value -= 0x100000000
        buf = _find_sstream_buf(exe, ptr)
        if buf is not None:
            buf.extend(str(value).encode("ascii"))
        return ptr

    def stringbuf_str(exe, cpu, mem):
        out_obj, sbuf = cpu.r[0], cpu.r[1]
        buf = _find_sstream_buf(exe, sbuf)
        data = bytes(buf) if buf is not None else b""
        _set_bytes(exe, mem, out_obj, data)
        return out_obj

    def stringbuf_assign(exe, cpu, mem):
        sbuf, obj = cpu.r[0], cpu.r[1]
        buf = _find_sstream_buf(exe, sbuf)
        if buf is not None:
            buf[:] = bytearray(_string_bytes(mem, obj))
        return None

    def streambuf_xsputn(exe, cpu, mem):
        sbuf, cstr, count = cpu.r[0], cpu.r[1], cpu.r[2]
        buf = _find_sstream_buf(exe, sbuf)
        if buf is not None and cstr and count > 0:
            try:
                buf.extend(mem.read_bytes(cstr, count))
            except Exception:
                pass
        return count

    def istream_int(exe, cpu, mem):
        # std::istream& operator>>(std::istream&, int&): parse a decimal integer
        # from the stringstream buffer (default dec basefield), consume the
        # parsed prefix, and store the 32-bit result via r1.
        ptr, out_ptr = cpu.r[0], cpu.r[1]
        buf = _find_sstream_buf(exe, ptr)
        if buf is not None:
            data = bytes(buf)
            i = 0
            n = len(data)
            while i < n and data[i] in (0x20, 0x09, 0x0A, 0x0D, 0x0B, 0x0C):
                i += 1
            sign = 1
            if i < n and data[i] in (0x2B, 0x2D):
                if data[i] == 0x2D:
                    sign = -1
                i += 1
            start = i
            value = 0
            while i < n and 0x30 <= data[i] <= 0x39:
                value = value * 10 + (data[i] - 0x30)
                i += 1
            if i > start:
                _wr(mem, out_ptr, (sign * value) & 0xFFFFFFFF)
                del buf[:i]
                if not buf:
                    _or_stream_state(exe, mem, ptr, 2)
            else:
                if out_ptr:
                    _wr(mem, out_ptr, 0)
                _or_stream_state(exe, mem, ptr, 4 | (2 if i >= n else 0))
        return ptr

    def _ws_len(data: bytes, i: int) -> int:
        n = len(data)
        while i < n and data[i] in (0x20, 0x09, 0x0A, 0x0D, 0x0B, 0x0C):
            i += 1
        return i

    _FLOAT_RE = re.compile(
        rb"[+-]?(?:(?:[0-9]+(?:\.[0-9]*)?)|(?:\.[0-9]+))(?:[eE][+-]?[0-9]+)?"
    )

    def _istream_float(exe, cpu, mem, pack_fmt: str, size: int):
        # std::istream::_M_extract<float/double>(T&): parse a formatted
        # floating-point token from the stringstream buffer.  This is the
        # libstdc++ helper reached when the guest reads numeric config values
        # with operator>> on a stringstream.
        ptr, out_ptr = cpu.r[0], cpu.r[1]
        buf = _find_sstream_buf(exe, ptr)
        if buf is not None:
            data = bytes(buf)
            i = _ws_len(data, 0)
            match = _FLOAT_RE.match(data, i)
            if match is not None:
                try:
                    value = float(match.group(0))
                    packed = struct.pack(pack_fmt, value)
                except (ValueError, OverflowError, struct.error):
                    match = None
            if match is not None:
                if out_ptr:
                    mem.write_bytes(out_ptr, packed)
                del buf[: match.end()]
                if not buf:
                    _or_stream_state(exe, mem, ptr, 2)
            else:
                if out_ptr:
                    mem.write_bytes(out_ptr, b"\x00" * size)
                _or_stream_state(exe, mem, ptr, 4 | (2 if i >= len(data) else 0))
        return ptr

    def istream_float(exe, cpu, mem):
        return _istream_float(exe, cpu, mem, "<f", 4)

    def istream_double(exe, cpu, mem):
        return _istream_float(exe, cpu, mem, "<d", 8)

    def istream_uchar(exe, cpu, mem):
        # std::istream& operator>>(std::istream&, unsigned char&): skip
        # whitespace, extract one byte, and store it via r1.
        ptr, out_ptr = cpu.r[0], cpu.r[1]
        buf = _find_sstream_buf(exe, ptr)
        if buf is not None:
            data = bytes(buf)
            i = _ws_len(data, 0)
            if i < len(data):
                _wr(mem, out_ptr, data[i])
                del buf[: i + 1]
            else:
                _or_stream_state(exe, mem, ptr, 2 | 4)
        return ptr

    def istream_string(exe, cpu, mem):
        # std::istream& operator>>(std::istream&, std::string&): formatted
        # string extraction (skip whitespace, read until whitespace/EOF).
        ptr, out_obj = cpu.r[0], cpu.r[1]
        buf = _find_sstream_buf(exe, ptr)
        if buf is not None:
            data = bytes(buf)
            i = _ws_len(data, 0)
            start = i
            n = len(data)
            while i < n and data[i] not in (0x20, 0x09, 0x0A, 0x0D, 0x0B, 0x0C):
                i += 1
            _set_bytes(exe, mem, out_obj, data[start:i], dispose=True)
            del buf[:i]
            if i == start:
                _or_stream_state(exe, mem, ptr, 2 | 4)
            elif not buf:
                _or_stream_state(exe, mem, ptr, 2)
        return ptr

    def istream_getline_cstr(exe, cpu, mem):
        # std::istream::getline(char* s, int n, char delim): read up to n-1
        # characters until delim; consume delim without storing it.
        ptr, dst, count, delim = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3] & 0xFF
        buf = _find_sstream_buf(exe, ptr)
        if buf is not None:
            data = bytes(buf)
            if count < 0:
                count = 0x7FFFFFFF
            limit = max(count - 1, 0)
            chars = bytearray()
            pos = 0
            n = len(data)
            while pos < n and len(chars) < limit and data[pos] != delim:
                chars.append(data[pos])
                pos += 1
            if pos < n and data[pos] == delim:
                pos += 1
            if dst:
                mem.write_bytes(dst, bytes(chars) + b"\x00")
            del buf[:pos]
            if not data:
                _or_stream_state(exe, mem, ptr, 6)
            elif len(chars) >= limit and limit > 0 and pos < n and data[pos] != delim:
                _or_stream_state(exe, mem, ptr, 4)
            elif pos >= n and (n == 0 or data[n - 1] != delim):
                _or_stream_state(exe, mem, ptr, 2)
        return ptr

    def std_getline(exe, cpu, mem):
        # std::getline(istream&, string&, char): read until delim/EOF and
        # consume the delimiter when present.
        ptr, out_obj, delim = cpu.r[0], cpu.r[1], cpu.r[2] & 0xFF
        buf = _find_sstream_buf(exe, ptr)
        if buf is not None:
            data = bytes(buf)
            n = len(data)
            pos = data.find(bytes((delim,)))
            if pos < 0:
                line, consume = data, n
            else:
                line, consume = data[:pos], pos + 1
            _set_bytes(exe, mem, out_obj, line, dispose=True)
            del buf[:consume]
            if pos < 0:
                _or_stream_state(exe, mem, ptr, 2 | (4 if n == 0 else 0))
        return ptr

    def basic_ios_widen(_exe, cpu, _mem):
        return cpu.r[1] & 0xFF

    def basic_ios_narrow(_exe, cpu, _mem):
        return cpu.r[1] & 0xFF

    shims.update(
        {
            "__Znwm": operator_new_aligned,
            "__Znam": operator_new_aligned,
            "__ZnwmRKSt9nothrow_t": operator_new_nothrow,
            "__ZnamRKSt9nothrow_t": operator_new_nothrow,
            "__ZdlPv": operator_delete,
            "__ZdaPv": operator_delete,
            "__ZdlPvRKSt9nothrow_t": operator_delete,
            "___cxa_guard_acquire": guard_acquire,
            "___cxa_guard_release": guard_release,
            "___cxa_guard_abort": guard_abort,
            "___cxa_atexit": cxa_atexit,
            "___cxa_finalize": cxa_finalize,
            "___cxa_allocate_exception": cxa_alloc_exception,
            "___cxa_free_exception": cxa_noop,
            "__ZNSt8ios_base4InitC1Ev": ios_base_noop,
            "__ZNSt8ios_base4InitD1Ev": ios_base_noop,
            "__ZNSt8ios_base4InitC2Ev": ios_base_noop,
            "__ZNSt8ios_base4InitD2Ev": ios_base_noop,
            "__ZNSt8ios_baseC2Ev": ios_base_noop,
            "__ZNSt8ios_baseD2Ev": ios_base_noop,
            "__ZNSt6localeC1Ev": ios_base_noop,
            "__ZNSt6localeC2Ev": ios_base_noop,
            "__ZNSt6localeD1Ev": ios_base_noop,
            "__ZNSt6localeD2Ev": ios_base_noop,
            "__ZNSt8ios_base15sync_with_stdioEb": sync_with_stdio,
            "__ZNSt9bad_allocD1Ev": ios_base_noop,
            "__ZNSt9bad_allocD2Ev": ios_base_noop,
            "__ZNSt13bad_exceptionD2Ev": ios_base_noop,
            "__ZNSt9exceptionD2Ev": ios_base_noop,
            "__ZNKSt9bad_alloc4whatEv": exception_what,
            "__ZSt17__throw_bad_allocv": throw_bad_alloc,
            "__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEEC1ESt13_Ios_Openmode": sstream_ctor_mode,
            "__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEEC1ERKSsSt13_Ios_Openmode": sstream_ctor_string,
            "__ZNSt19basic_istringstreamIcSt11char_traitsIcESaIcEEC1ERKSsSt13_Ios_Openmode": sstream_ctor_string,
            "__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEEC1ESt13_Ios_Openmode": sstream_ctor_mode,
            "__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEED1Ev": sstream_dtor,
            "__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEED2Ev": sstream_dtor,
            "__ZNSt19basic_istringstreamIcSt11char_traitsIcESaIcEED1Ev": sstream_dtor,
            "__ZNSt19basic_istringstreamIcSt11char_traitsIcESaIcEED2Ev": sstream_dtor,
            "__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEED1Ev": sstream_dtor,
            "__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEED2Ev": sstream_dtor,
            "__ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i": ostream_insert,
            "__ZNSolsEi": ostream_int,
            "__ZNSolsEs": ostream_short,
            "__ZNSo9_M_insertImEERSoT_": ostream_ulong,
            "__ZNSo9_M_insertIjEERSoT_": ostream_uint,
            "__ZNSo9_M_insertIlEERSoT_": ostream_long,
            "__ZNSo9_M_insertIiEERSoT_": ostream_int,
            "__ZNKSt15basic_stringbufIcSt11char_traitsIcESaIcEE3strEv": stringbuf_str,
            "__ZNSt15basic_stringbufIcSt11char_traitsIcESaIcEE3strERKSs": stringbuf_assign,
            "__ZNSt15basic_streambufIcSt11char_traitsIcEE6xsputnEPKci": streambuf_xsputn,
            "__ZNSirsERi": istream_int,
            "__ZNSi10_M_extractIiEERSiRT_": istream_int,
            "__ZNSi10_M_extractIfEERSiRT_": istream_float,
            "__ZNSi10_M_extractIdEERSiRT_": istream_double,
            "__ZStrsIcSt11char_traitsIcEERSt13basic_istreamIT_T0_ES6_RS3_": istream_uchar,
            "__ZStrsIcSt11char_traitsIcESaIcEERSt13basic_istreamIT_T0_ES7_RSbIS4_S5_T1_E": istream_string,
            "__ZNSi7getlineEPcic": istream_getline_cstr,
            "__ZSt7getlineIcSt11char_traitsIcESaIcEERSt13basic_istreamIT_T0_ES7_RSbIS4_S5_T1_ES4_": std_getline,
            "__ZNKSt9basic_iosIcSt11char_traitsIcEE5widenEc": basic_ios_widen,
            "__ZNKSt9basic_iosIcSt11char_traitsIcEE6narrowEcc": basic_ios_narrow,
            "__ZNSdC2EPSt15basic_streambufIcSt11char_traitsIcEE": ios_base_noop,
            "__ZNSiC1EPSt15basic_streambufIcSt11char_traitsIcEE": ios_base_noop,
            "__ZNSoC1EPSt15basic_streambufIcSt11char_traitsIcEE": ios_base_noop,
            "__ZNSolsEPSt15basic_streambufIcSt11char_traitsIcEE": ios_base_noop,
            "__ZNSt9basic_iosIcSt11char_traitsIcEE4initEPSt15basic_streambufIcS1_E": ios_base_noop,
            "__ZNSt9basic_iosIcSt11char_traitsIcEE5clearESt12_Ios_Iostate": basic_ios_clear,
            "__ZNSt9basic_iosIcSt11char_traitsIcEE5imbueERKSt6locale": ios_base_noop,
        }
    )
    return shims
