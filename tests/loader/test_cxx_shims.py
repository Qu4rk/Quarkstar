"""Synthetic tests for the guest libc and old libstdc++ host shims."""

from __future__ import annotations

import struct
import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from lifter import interpret, thumb  # noqa: E402
from runtime import cxx, executor, libc, loader  # noqa: E402
from tests.loader.test_executor import build_dyld_macho  # noqa: E402


def make_executor() -> executor.GuestExecutor:
    image = loader.load_macho(build_dyld_macho(thumb.encode([("bx", 14)])))
    return executor.GuestExecutor(image)


def call(shim, exe, *args):
    cpu = interpret.QsCpu()
    for index, value in enumerate(args):
        cpu.r[index] = value & 0xFFFFFFFF
    return shim(exe, cpu, exe.memory)


def bytes_at(exe, addr, count):
    return exe.memory.read_bytes(addr, count)


class LibcShimTests(unittest.TestCase):
    def setUp(self):
        self.exe = make_executor()
        self.shims = libc.libc_shims()

    def test_string_and_memory_helpers(self):
        mem = self.exe.memory
        src = self.exe.alloc(16)
        mem.write_bytes(src, b"hello\x00")
        dst = self.exe.alloc(32)
        self.assertEqual(call(self.shims["_strlen"], self.exe, src), 5)
        self.assertEqual(call(self.shims["_strcpy"], self.exe, dst, src), dst)
        self.assertEqual(bytes_at(self.exe, dst, 6), b"hello\x00")
        self.assertEqual(call(self.shims["_strcmp"], self.exe, src, dst), 0)
        self.assertEqual(call(self.shims["_strncmp"], self.exe, dst, src, 5), 0)
        self.assertEqual(call(self.shims["_strchr"], self.exe, src, ord("l")), src + 2)
        self.assertEqual(call(self.shims["_strrchr"], self.exe, src, ord("l")), src + 3)
        self.assertEqual(call(self.shims["_strstr"], self.exe, src, dst + 2), src + 2)
        self.assertEqual(call(self.shims["_memcmp"], self.exe, src, dst, 5), 0)
        self.assertEqual(call(self.shims["_memchr"], self.exe, src, ord("o"), 5), src + 4)
        self.assertEqual(call(self.shims["_memchr"], self.exe, src, ord("x"), 5), 0)

    def test_allocation_tracking_and_duplication(self):
        mem = self.exe.memory
        src = self.exe.alloc(16)
        mem.write_bytes(src, b"abc\x00")
        dup = call(self.shims["_strdup"], self.exe, src)
        self.assertEqual(bytes_at(self.exe, dup, 4), b"abc\x00")
        buf = call(self.shims["_malloc"], self.exe, 8)
        mem.write_bytes(buf, b"12345678")
        grown = call(self.shims["_realloc"], self.exe, buf, 16)
        self.assertNotEqual(grown, buf)
        self.assertEqual(bytes_at(self.exe, grown, 8), b"12345678")
        call(self.shims["_free"], self.exe, grown)
        self.assertNotIn(grown, self.exe._libc_alloc_sizes)


class StdStringShimTests(unittest.TestCase):
    def setUp(self):
        self.exe = make_executor()
        self.shims = cxx.cxx_shims()

    def obj(self, data: bytes) -> int:
        addr = self.exe.alloc(4)
        self.exe.memory.write32(addr, 0)
        ctor = self.shims["__ZNSsC1EPKcmRKSaIcE"]
        src = self.exe.alloc(len(data) + 1)
        self.exe.memory.write_bytes(src, data + b"\x00")
        call(ctor, self.exe, addr, src, len(data), 0)
        return addr

    def test_cow_layout_constructor_and_copy(self):
        obj = self.obj(b"hello")
        self.assertEqual(cxx._string_bytes(self.exe.memory, obj), b"hello")
        data = self.exe.memory.read32(obj)
        self.assertEqual(self.exe.memory.read32(data - 12), 5)
        self.assertEqual(self.exe.memory.read32(data - 4), 0)
        copy = self.exe.alloc(4)
        call(self.shims["__ZNSsC1ERKSs"], self.exe, copy, obj, 0)
        self.assertEqual(self.exe.memory.read32(copy), data)
        self.assertEqual(self.exe.memory.read32(data - 4), 1)
        call(self.shims["__ZNSsD1Ev"], self.exe, copy)
        self.assertEqual(self.exe.memory.read32(data - 4), 0)

    def test_copy_ctor_of_leaked_rep_clones_instead_of_sharing(self):
        mem = self.exe.memory
        obj = self.obj(b"ApplyMeleeDamage")
        call(self.shims["__ZNSs12_M_leak_hardEv"], self.exe, obj)
        data = mem.read32(obj)
        self.assertEqual(mem.read32(data - 4), 0xFFFFFFFF)
        copy = self.exe.alloc(4)
        mem.write32(copy, 0)
        call(self.shims["__ZNSsC1ERKSs"], self.exe, copy, obj, 0)
        copy_data = mem.read32(copy)
        # The leaked source is cloned into a fresh unique rep.
        self.assertNotEqual(copy_data, data)
        self.assertEqual(mem.read32(copy_data - 4), 0)
        self.assertEqual(cxx._string_bytes(mem, copy), b"ApplyMeleeDamage")
        # Destroying the leaked source rep (as the guest temp destructor does)
        # must not disturb the copied string.
        mem.write32(data - 4, 0xFFFFFFFE)
        call(self.shims["__ZNSs4_Rep10_M_destroyERKSaIcE"], self.exe, data - 12)
        self.assertNotIn(data - 12, self.exe._alloc_size)
        self.assertEqual(cxx._string_bytes(mem, copy), b"ApplyMeleeDamage")
        call(self.shims["__ZNSsD1Ev"], self.exe, copy)
        self.assertNotIn(copy_data - 12, self.exe._alloc_size)

    def test_wide_copy_ctor_of_leaked_rep_clones(self):
        mem = self.exe.memory
        # Build a wide rep directly via push_back and mark it leaked.
        w = self.exe.alloc(4)
        mem.write32(w, 0)
        wpush = self.shims["__ZNSbIwSt11char_traitsIwESaIwEE9push_backEw"]
        call(wpush, self.exe, w, ord("x"))
        wdata = mem.read32(w)
        mem.write32(wdata - 4, 0xFFFFFFFF)
        copy = self.exe.alloc(4)
        mem.write32(copy, 0)
        call(self.shims["__ZNSbIwSt11char_traitsIwESaIwEEC1ERKS2_"], self.exe, copy, w, 0)
        copy_data = mem.read32(copy)
        self.assertNotEqual(copy_data, wdata)
        self.assertEqual(mem.read32(copy_data - 4), 0)
        self.assertEqual(cxx._wide_chars(mem, copy), [ord("x")])

    def test_push_back_grows_geometrically_and_reclaims_reps(self):
        mem = self.exe.memory
        push = self.shims["__ZNSs9push_backEc"]
        obj = self.obj(b"")
        first = mem.read32(obj)
        self.assertEqual(mem.read32(first - 4), 0)
        call(push, self.exe, obj, ord("a"))
        data = mem.read32(obj)
        self.assertNotEqual(data, first)
        self.assertNotIn(first - 12, self.exe._alloc_size)
        self.assertGreaterEqual(mem.read32(data - 8), 8)
        # Unique rep with spare capacity appends in place without allocating.
        tracked = len(self.exe._alloc_size)
        for ch in b"bc":
            call(push, self.exe, obj, ch)
        self.assertEqual(mem.read32(obj), data)
        self.assertEqual(len(self.exe._alloc_size), tracked)
        self.assertEqual(cxx._string_bytes(mem, obj), b"abc")
        # A shared copy clones on push_back and keeps the source unchanged.
        copy = self.exe.alloc(4)
        call(self.shims["__ZNSsC1ERKSs"], self.exe, copy, obj, 0)
        self.assertEqual(mem.read32(data - 4), 1)
        call(push, self.exe, copy, ord("x"))
        copy_data = mem.read32(copy)
        self.assertNotEqual(copy_data, data)
        self.assertEqual(cxx._string_bytes(mem, obj), b"abc")
        self.assertEqual(cxx._string_bytes(mem, copy), b"abcx")
        self.assertEqual(mem.read32(data - 4), 0)
        self.assertEqual(mem.read32(copy_data - 4), 0)
        # Destructors release the reps back to the guest allocator.
        call(self.shims["__ZNSsD1Ev"], self.exe, copy)
        call(self.shims["__ZNSsD1Ev"], self.exe, obj)
        self.assertNotIn(data - 12, self.exe._alloc_size)
        self.assertNotIn(copy_data - 12, self.exe._alloc_size)

    def test_stringstream_guest_object_fields(self):
        base = self.exe.alloc(0x60, 16)
        self.assertIsNone(call(self.shims["__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEEC1ESt13_Ios_Openmode"], self.exe, base, 0x18))
        vptr = self.exe.memory.read32(base + 8)
        self.assertNotEqual(vptr, 0)
        self.assertEqual(self.exe.memory.read32(vptr - 12), 0)
        # Inline libstdc++ code converts the object to its virtual basic_ios
        # base through the primary vptr at offset 0 (and the secondary vptr).
        for off in (0, 4):
            self.assertEqual(self.exe.memory.read32(base + off), vptr)
        empty = self.exe._symbol_cell("__ZNSs4_Rep20_S_empty_rep_storageE")
        self.assertEqual(self.exe.memory.read32(base + 0x30), empty + 12)
        self.assertEqual(self.exe.memory.read32(empty + 8), 0xFFFFFFFF)
        # The guest writes ios flags at base+8+vbase_offset+0xc.
        self.exe.memory.write32(base + 0x20, 0x55)
        call(self.shims["__ZNSo9_M_insertImEERSoT_"], self.exe, base + 8, 42)
        out = self.exe.alloc(4)
        call(self.shims["__ZNKSt15basic_stringbufIcSt11char_traitsIcESaIcEE3strEv"], self.exe, out, base + 0xc)
        self.assertEqual(cxx._string_bytes(self.exe.memory, out), b"42")
        self.assertIn("__ZNSt6localeD1Ev", self.shims)
        self.assertIsNone(call(self.shims["__ZNSt6localeD1Ev"], self.exe, base + 0x28))

    def test_assign_append_insert_erase_and_compare(self):
        obj = self.obj(b"world")
        src = self.exe.alloc(16)
        self.exe.memory.write_bytes(src, b"hello\x00")
        call(self.shims["__ZNSs6assignEPKcm"], self.exe, obj, src, 5)
        self.assertEqual(cxx._string_bytes(self.exe.memory, obj), b"hello")
        call(self.shims["__ZNSs6appendEPKcm"], self.exe, obj, src, 2)
        self.assertEqual(cxx._string_bytes(self.exe.memory, obj), b"hellohe")
        call(self.shims["__ZNSs5eraseEmm"], self.exe, obj, 2, 2)
        self.assertEqual(cxx._string_bytes(self.exe.memory, obj), b"heohe")
        call(self.shims["__ZNSs6insertEmPKcm"], self.exe, obj, 3, src, 2)
        self.assertEqual(cxx._string_bytes(self.exe.memory, obj), b"heohehe")
        other = self.obj(b"abc")
        self.assertGreater(call(self.shims["__ZNKSs7compareERKSs"], self.exe, obj, other), 0)

    def test_reserve_allocates_writable_rep_without_touching_shared_data(self):
        obj = self.obj(b"abc")
        other = self.exe.alloc(4)
        call(self.shims["__ZNSsC1ERKSs"], self.exe, other, obj, 0)
        old_data = self.exe.memory.read32(obj)
        self.assertEqual(self.exe.memory.read32(old_data - 4), 1)
        self.assertIsNone(call(self.shims["__ZNSs7reserveEm"], self.exe, obj, 16))
        new_data = self.exe.memory.read32(obj)
        self.assertNotEqual(new_data, old_data)
        self.assertGreaterEqual(self.exe.memory.read32(new_data - 8), 16)
        self.assertEqual(cxx._string_bytes(self.exe.memory, obj), b"abc")
        self.assertEqual(cxx._string_bytes(self.exe.memory, other), b"abc")
        self.assertEqual(self.exe.memory.read32(other), old_data)
        # Inline guest append after reserve writes directly into the unique rep.
        length = self.exe.memory.read32(new_data - 12)
        self.exe.memory.write8(new_data + length, ord("d"))
        self.exe.memory.write32(new_data - 4, 0)
        self.exe.memory.write32(new_data - 12, length + 1)
        self.assertEqual(cxx._string_bytes(self.exe.memory, obj), b"abcd")
        self.assertEqual(cxx._string_bytes(self.exe.memory, other), b"abc")

    def test_search_and_substr(self):
        obj = self.obj(b"banana")
        src = self.exe.alloc(8)
        self.exe.memory.write_bytes(src, b"na\x00")
        self.assertEqual(
            call(self.shims["__ZNKSs4findEPKcmm"], self.exe, obj, src, 0, 2), 2
        )
        self.assertEqual(
            call(self.shims["__ZNKSs5rfindEPKcmm"], self.exe, obj, src, 0xFFFFFFFF, 2), 4
        )
        self.assertEqual(
            call(self.shims["__ZNKSs13find_first_ofEPKcmm"], self.exe, obj, src, 0, 2), 1
        )
        self.assertEqual(
            call(self.shims["__ZNKSs12find_last_ofEPKcmm"], self.exe, obj, src, 0xFFFFFFFF, 2), 5
        )
        self.assertEqual(
            call(self.shims["__ZNKSs4findEcm"], self.exe, obj, ord("z"), 0), 0xFFFFFFFF
        )
        out = self.exe.alloc(4)
        call(self.shims["__ZNKSs6substrEmm"], self.exe, out, obj, 1, 3)
        self.assertEqual(cxx._string_bytes(self.exe.memory, out), b"ana")

    def test_istream_extract_int(self):
        mem = self.exe.memory
        base = self.exe.alloc(0x60, 16)
        src = self.obj(b"  -42 17")
        call(
            self.shims[
                "__ZNSt19basic_istringstreamIcSt11char_traitsIcESaIcEEC1ERKSsSt13_Ios_Openmode"
            ],
            self.exe,
            base,
            src,
            0x18,
        )
        out = self.exe.alloc(4)
        mem.write32(out, 0)
        self.assertEqual(mem.read8(base + 0x14), 0)
        self.assertEqual(call(self.shims["__ZNSirsERi"], self.exe, base + 8, out), base + 8)
        self.assertEqual(mem.read32(out), (-42) & 0xFFFFFFFF)
        self.assertEqual(mem.read8(base + 0x14), 0)
        call(self.shims["__ZNSirsERi"], self.exe, base + 8, out)
        self.assertEqual(mem.read32(out), 17)
        # The second integer ended at end of buffer: eofbit is set.
        self.assertEqual(mem.read8(base + 0x14) & 2, 2)
        call(self.shims["__ZNSirsERi"], self.exe, base + 8, out)
        self.assertEqual(mem.read32(out), 0)
        self.assertEqual(mem.read8(base + 0x14) & 6, 6)
        # clear() resets the state byte.
        call(self.shims["__ZNSt9basic_iosIcSt11char_traitsIcEE5clearESt12_Ios_Iostate"], self.exe, base, 0)
        self.assertEqual(mem.read8(base + 0x14), 0)

    def test_istream_state_terminates_guest_extraction_loop(self):
        # Mirrors the guest pattern: repeated int/uchar/int extractions from a
        # reused stringstream until eofbit is set (prevents an infinite loop).
        mem = self.exe.memory
        base = self.exe.alloc(0x60, 16)
        self.assertIsNone(call(self.shims["__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEEC1ESt13_Ios_Openmode"], self.exe, base, 0x18))
        text = b"1A2"
        src = self.exe.alloc(len(text) + 1)
        mem.write_bytes(src, text + b"\x00")
        call(self.shims["__ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i"], self.exe, base + 8, src, len(text))
        out_i = self.exe.alloc(4)
        out_c = self.exe.alloc(4)
        ints = []
        chars = []
        guard = 0
        while not (mem.read8(base + 0x14) & 2) and guard < 10:
            guard += 1
            call(self.shims["__ZNSirsERi"], self.exe, base, out_i)
            ints.append(mem.read32(out_i))
            call(self.shims["__ZStrsIcSt11char_traitsIcEERSt13basic_istreamIT_T0_ES6_RS3_"], self.exe, base, out_c)
            chars.append(mem.read32(out_c))
            call(self.shims["__ZNSirsERi"], self.exe, base, out_i)
        self.assertLess(guard, 10)
        self.assertEqual(ints[0], 1)
        self.assertEqual(chars[0], ord("A"))
        self.assertEqual(mem.read8(base + 0x14) & 2, 2)

    def _make_istream(self, text: bytes) -> int:
        base = self.exe.alloc(0x60, 16)
        src = self.obj(text)
        call(
            self.shims[
                "__ZNSt19basic_istringstreamIcSt11char_traitsIcESaIcEEC1ERKSsSt13_Ios_Openmode"
            ],
            self.exe,
            base,
            src,
            0x18,
        )
        return base + 8

    def test_istream_extract_uchar_and_string(self):
        mem = self.exe.memory
        stream = self._make_istream(b" \tAB  word\nnext")
        out = self.exe.alloc(4)
        call(self.shims["__ZStrsIcSt11char_traitsIcEERSt13basic_istreamIT_T0_ES6_RS3_"],
             self.exe, stream, out)
        self.assertEqual(mem.read32(out), ord("A"))
        call(self.shims["__ZStrsIcSt11char_traitsIcEERSt13basic_istreamIT_T0_ES6_RS3_"],
             self.exe, stream, out)
        self.assertEqual(mem.read32(out), ord("B"))
        text_obj = self.obj(b"")
        call(
            self.shims[
                "__ZStrsIcSt11char_traitsIcESaIcEERSt13basic_istreamIT_T0_ES7_RSbIS4_S5_T1_E"
            ],
            self.exe,
            stream,
            text_obj,
        )
        self.assertEqual(cxx._string_bytes(mem, text_obj), b"word")
        # Trailing whitespace and the next token remain for later reads.
        call(self.shims["__ZStrsIcSt11char_traitsIcEERSt13basic_istreamIT_T0_ES6_RS3_"],
             self.exe, stream, out)
        self.assertEqual(mem.read32(out), ord("n"))
        self.assertEqual(mem.read8(stream - 8 + 0x14), 0)
        for expected in (ord("e"), ord("x"), ord("t")):
            call(self.shims["__ZStrsIcSt11char_traitsIcEERSt13basic_istreamIT_T0_ES6_RS3_"],
                 self.exe, stream, out)
            self.assertEqual(mem.read32(out), expected)
        call(self.shims["__ZStrsIcSt11char_traitsIcEERSt13basic_istreamIT_T0_ES6_RS3_"],
             self.exe, stream, out)
        self.assertEqual(mem.read8(stream - 8 + 0x14) & 6, 6)

    def test_istream_getline_and_std_getline(self):
        mem = self.exe.memory
        stream = self._make_istream(b"line one\nsecond line\nthird")
        dst = self.exe.alloc(16)
        mem.write_bytes(dst, b"\xAA" * 16)
        call(self.shims["__ZNSi7getlineEPcic"], self.exe, stream, dst, 16, ord("\n"))
        self.assertEqual(bytes_at(self.exe, dst, 9), b"line one\x00")
        getline = self.shims[
            "__ZSt7getlineIcSt11char_traitsIcESaIcEERSt13basic_istreamIT_T0_ES7_RSbIS4_S5_T1_ES4_"
        ]
        obj = self.obj(b"")
        call(getline, self.exe, stream, obj, ord("\n"))
        self.assertEqual(cxx._string_bytes(mem, obj), b"second line")
        call(getline, self.exe, stream, obj, ord("\n"))
        self.assertEqual(cxx._string_bytes(mem, obj), b"third")
        call(getline, self.exe, stream, obj, ord("\n"))
        self.assertEqual(cxx._string_bytes(mem, obj), b"")

    def test_istream_extract_float_and_double(self):
        mem = self.exe.memory
        stream = self._make_istream(b"  -1.5 2.25e1")
        out_f = self.exe.alloc(4)
        call(self.shims["__ZNSi10_M_extractIfEERSiRT_"], self.exe, stream, out_f)
        self.assertEqual(mem.read_bytes(out_f, 4), struct.pack("<f", -1.5))
        self.assertEqual(mem.read8(stream - 8 + 0x14), 0)
        call(self.shims["__ZNSi10_M_extractIfEERSiRT_"], self.exe, stream, out_f)
        self.assertEqual(mem.read_bytes(out_f, 4), struct.pack("<f", 22.5))
        self.assertEqual(mem.read8(stream - 8 + 0x14) & 2, 2)
        # Float failure sets failbit and zeroes the output.
        stream2 = self._make_istream(b"nope")
        call(self.shims["__ZNSi10_M_extractIfEERSiRT_"], self.exe, stream2, out_f)
        self.assertEqual(mem.read_bytes(out_f, 4), b"\x00\x00\x00\x00")
        self.assertEqual(mem.read8(stream2 - 8 + 0x14) & 4, 4)
        # Double extraction writes eight bytes and consumes the token.
        stream3 = self._make_istream(b"  3.125")
        out_d = self.exe.alloc(8)
        call(self.shims["__ZNSi10_M_extractIdEERSiRT_"], self.exe, stream3, out_d)
        self.assertEqual(mem.read_bytes(out_d, 8), struct.pack("<d", 3.125))
        self.assertEqual(mem.read8(stream3 - 8 + 0x14) & 2, 2)

    def test_rb_tree_insert_and_iteration(self):
        mem = self.exe.memory
        header = self.exe.alloc(20)
        header_addr = header
        for offset in (0, 4):
            mem.write32(header_addr + offset, 0)
        mem.write32(header_addr + 8, header_addr)
        mem.write32(header_addr + 12, header_addr)
        nodes = [self.exe.alloc(16) for _ in range(4)]
        insert = self.shims["__ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_"]
        # Insert values as keys in node+16 payload; use balanced tree shape.
        for node in nodes:
            for offset in (0, 4, 8, 12):
                mem.write32(node + offset, 0)
        root = nodes[0]
        call(insert, self.exe, 1, root, header_addr, header_addr, 0)
        call(insert, self.exe, 1, nodes[1], root, header_addr, 0)
        call(insert, self.exe, 0, nodes[2], root, header_addr, 0)
        call(insert, self.exe, 0, nodes[3], nodes[2], header_addr, 0)
        self.assertEqual(mem.read32(header_addr + 4), nodes[0])
        self.assertEqual(mem.read32(nodes[0] + 0), cxx.BLACK)
        order = []
        node = mem.read32(header_addr + 8)
        inc = self.shims["__ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base"]
        while node != header_addr:
            order.append(node)
            node = call(inc, self.exe, node, 0)
        self.assertEqual(order, [nodes[1], nodes[0], nodes[2], nodes[3]])
        dec = self.shims["__ZSt18_Rb_tree_decrementPSt18_Rb_tree_node_base"]
        prev = call(dec, self.exe, header_addr, 0)
        self.assertEqual(prev, nodes[3])


class ListShimTests(unittest.TestCase):
    def setUp(self):
        self.exe = make_executor()
        self.shims = cxx.cxx_shims()
        self.mem = self.exe.memory

    def _node(self, addr=None):
        addr = self.exe.alloc(8) if addr is None else addr
        self.mem.write32(addr, addr)
        self.mem.write32(addr + 4, addr)
        return addr

    def _order(self, sentinel):
        out = []
        cur = self.mem.read32(sentinel)
        while cur != sentinel and cur not in out:
            out.append(cur)
            cur = self.mem.read32(cur)
        return out, cur

    def test_hook_unhook_and_transfer(self):
        s = self._node()
        a, b, c = self._node(), self._node(), self._node()
        hook = self.shims["__ZNSt15_List_node_base4hookEPS_"]
        unhook = self.shims["__ZNSt15_List_node_base6unhookEv"]
        call(hook, self.exe, a, s)
        call(hook, self.exe, b, s)
        call(hook, self.exe, c, b)
        self.assertEqual(self._order(s), ([a, c, b], s))
        self.assertEqual(self.mem.read32(s + 4), b)
        self.assertEqual(self.mem.read32(a + 4), s)
        self.assertEqual(self.mem.read32(b + 4), c)
        call(unhook, self.exe, c)
        self.assertEqual(self._order(s), ([a, b], s))
        self.assertEqual(self.mem.read32(c), c)
        self.assertEqual(self.mem.read32(c + 4), c)

        s2 = self._node()
        x = self._node()
        call(hook, self.exe, x, s2)
        transfer = self.shims["__ZNSt15_List_node_base8transferEPS_S0_"]
        call(transfer, self.exe, s2, a, s)
        self.assertEqual(self._order(s), ([], s))
        self.assertEqual(self._order(s2), ([x, a, b], s2))
        self.assertEqual(self.mem.read32(a + 4), x)
        self.assertEqual(self.mem.read32(b + 4), a)
        self.assertEqual(self.mem.read32(s2 + 4), b)

    def test_swap(self):
        s1, s2 = self._node(), self._node()
        a, b = self._node(), self._node()
        hook = self.shims["__ZNSt15_List_node_base4hookEPS_"]
        swap = self.shims["__ZNSt15_List_node_base4swapERS_S0_"]
        call(hook, self.exe, a, s1)
        call(hook, self.exe, b, s2)
        call(swap, self.exe, s1, s2)
        self.assertEqual(self._order(s1), ([b], s1))
        self.assertEqual(self._order(s2), ([a], s2))
        self.assertEqual(self.mem.read32(s1 + 4), b)
        self.assertEqual(self.mem.read32(s2 + 4), a)


class RbEraseShimTests(unittest.TestCase):
    def setUp(self):
        self.exe = make_executor()
        self.shims = cxx.cxx_shims()
        self.mem = self.exe.memory
        self.header = self.exe.alloc(20)
        self.mem.write32(self.header + 0, cxx.RED)
        self.mem.write32(self.header + 4, 0)
        self.mem.write32(self.header + 8, self.header)
        self.mem.write32(self.header + 12, self.header)
        self.insert = self.shims["__ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_"]
        self.erase = self.shims["__ZSt28_Rb_tree_rebalance_for_erasePSt18_Rb_tree_node_baseRS_"]
        self.inc = self.shims["__ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base"]

    def new_node(self):
        node = self.exe.alloc(16)
        for off in (0, 4, 8, 12):
            self.mem.write32(node + off, 0)
        return node

    def validate(self):
        mem = self.mem
        root = mem.read32(self.header + 4)
        order = []
        node = mem.read32(self.header + 8)
        while node != self.header and len(order) < 64:
            order.append(node)
            node = self.inc(self.exe, type("C", (), {"r": [node] + [0] * 15})(), mem)
        if root == 0:
            self.assertEqual(order, [])
            self.assertEqual(mem.read32(self.header + 8), self.header)
            self.assertEqual(mem.read32(self.header + 12), self.header)
            return order
        self.assertEqual(mem.read32(root + 0), cxx.BLACK)
        self.assertEqual(mem.read32(root + 4), self.header)
        self.assertEqual(mem.read32(self.header + 8), order[0])
        self.assertEqual(mem.read32(self.header + 12), order[-1])

        def walk(n, parent, lo, hi):
            if n == 0:
                return 1
            self.assertEqual(mem.read32(n + 4), parent)
            color = mem.read32(n + 0)
            self.assertIn(color, (cxx.RED, cxx.BLACK))
            left = mem.read32(n + 8)
            right = mem.read32(n + 12)
            if color == cxx.RED:
                for child in (left, right):
                    if child:
                        self.assertEqual(mem.read32(child + 0), cxx.BLACK)
            hl = walk(left, n, lo, hi)
            hr = walk(right, n, lo, hi)
            self.assertEqual(hl, hr)
            return hl + (1 if color == cxx.BLACK else 0)

        walk(root, self.header, 0, 0)
        return order

    def test_erase_rebalances_and_updates_header(self):
        n0, n1, n2, n3 = [self.new_node() for _ in range(4)]
        call(self.insert, self.exe, 1, n0, self.header, self.header)
        call(self.insert, self.exe, 1, n1, n0, self.header)
        call(self.insert, self.exe, 0, n2, n0, self.header)
        call(self.insert, self.exe, 0, n3, n2, self.header)
        self.assertEqual(self.validate(), [n1, n0, n2, n3])
        for node in (n0, n1, n2, n3):
            ret = call(self.erase, self.exe, node, self.header)
            self.assertEqual(ret, node)
            self.validate()
        self.assertEqual(self.validate(), [])


class WideStringShimTests(unittest.TestCase):
    def setUp(self):
        self.exe = make_executor()
        self.shims = cxx.cxx_shims()
        self.mem = self.exe.memory

    def _chars(self, obj):
        data = self.mem.read32(obj)
        length = self.mem.read32(data - 12)
        return [self.mem.read32(data + 4 * i) for i in range(length)]

    def test_wide_string_copy_assign_push_back_and_mutate(self):
        src = self.exe.alloc(4)
        data = cxx._new_wide_rep(self.exe, [0x41, 0x42])
        self.mem.write32(src, data)
        dst = self.exe.alloc(4)
        call(self.shims["__ZNSbIwSt11char_traitsIwESaIwEEC1ERKS2_"], self.exe, dst, src)
        self.assertEqual(self.mem.read32(dst), data)
        self.assertEqual(self.mem.read32(data - 4), 1)
        self.assertEqual(self._chars(dst), [0x41, 0x42])
        other = self.exe.alloc(4)
        call(self.shims["__ZNSbIwSt11char_traitsIwESaIwEE6assignERKS2_"], self.exe, other, dst)
        self.assertEqual(self._chars(other), [0x41, 0x42])
        call(self.shims["__ZNSbIwSt11char_traitsIwESaIwEE9push_backEw"], self.exe, other, 0x43)
        self.assertEqual(self._chars(other), [0x41, 0x42, 0x43])
        call(self.shims["__ZNSbIwSt11char_traitsIwESaIwEE9_M_mutateEmmm"], self.exe, other, 1, 1, 1)
        self.assertEqual(self._chars(other), [0x41, 0, 0x43])
        self.assertIsNone(call(self.shims["__ZNSbIwSt11char_traitsIwESaIwEE4_Rep10_M_destroyERKS1_"], self.exe, other, 0))


if __name__ == "__main__":
    unittest.main()
