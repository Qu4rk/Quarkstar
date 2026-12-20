"""Synthetic tests for Mach-O dyld metadata and dynamic guest execution."""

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

TEXT_VMADDR = 0x4000
TEXT_VMSIZE = 0x3000
DATA_VMADDR = 0x7000
CODE_VA = 0x5000
STUB_VA = 0x6000
SLOT_VA = DATA_VMADDR  # 0x7000
MOD_INIT_VA = DATA_VMADDR + 0x100  # 0x7100
MOD_INIT_OFF = 0x3100
SCRATCH_VA = DATA_VMADDR + 0x200  # 0x7200


def _uleb(value: int) -> bytes:
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        if value:
            out.append(byte | 0x80)
        else:
            out.append(byte)
            return bytes(out)


def _segment(name: bytes, vmaddr: int, vmsize: int, fileoff: int,
             filesize: int, prot: int, sections: list[bytes]) -> bytes:
    return struct.pack(
        "<2I16s8I",
        loader.LC_SEGMENT,
        56 + 68 * len(sections),
        name,
        vmaddr,
        vmsize,
        fileoff,
        filesize,
        prot,
        prot,
        len(sections),
        0,
    ) + b"".join(sections)


def _section(name: bytes, segname: bytes, addr: int, size: int,
             offset: int, flags: int, reserved1: int = 0,
             reserved2: int = 0) -> bytes:
    return struct.pack(
        "<16s16s9I",
        name,
        segname,
        addr,
        size,
        offset,
        2,
        0,
        0,
        flags,
        reserved1,
        reserved2,
    )


def build_dyld_macho(code: bytes, mod_init: list[int] | None = None) -> bytes:
    """Build a minimal thin ARMv7 Mach-O with two imports and one bind."""
    bind_stream = (
        b"\x40" + b"___stack_chk_guard\x00"
        + b"\x71" + _uleb(0)  # segment 1 (__DATA), offset 0
        + b"\x90"              # DO_BIND
        + b"\x00"              # DONE
    )
    strtab = b"\x00_twice\x00___stack_chk_guard\x00"
    symoff = 0x4040
    stroff = 0x4080
    indirect_off = 0x40C0
    bind_off = 0x4000
    symtab = (
        struct.pack("<IBBHI", 1, 0x01, 0, 0, 0)
        + struct.pack("<IBBHI", 8, 0x01, 0, 0, 0)
    )

    text_seg = _segment(
        b"__TEXT", TEXT_VMADDR, TEXT_VMSIZE, 0, TEXT_VMSIZE, 5,
        [
            _section(b"__text", b"__TEXT", CODE_VA, len(code), 0x1000,
                     0x80000400),
            _section(b"__picsymbolstub4", b"__TEXT", STUB_VA, 16, 0x2000,
                     loader.S_SYMBOL_STUBS, 0, 16),
        ],
    )
    data_sections = [
        _section(b"__nl_symbol_ptr", b"__DATA", SLOT_VA, 4, 0x3000,
                 loader.S_NON_LAZY_SYMBOL_POINTERS, 1, 0),
    ]
    if mod_init:
        data_sections.append(
            _section(b"__mod_init_func", b"__DATA", MOD_INIT_VA,
                     4 * len(mod_init), MOD_INIT_OFF, 0)
        )
    data_seg = _segment(
        b"__DATA", DATA_VMADDR, 0x1000, 0x3000, 0x1000, 3,
        data_sections,
    )
    main_cmd = struct.pack("<2I2Q", loader.LC_MAIN, 24, 0x1000, 0)
    enc_cmd = struct.pack(
        "<5I", loader.LC_ENCRYPTION_INFO, 20, 0x1000, len(code), 0
    )
    symtab_cmd = struct.pack(
        "<2I4I", loader.LC_SYMTAB, 24, symoff, 2, stroff, len(strtab)
    )
    dysymtab_cmd = struct.pack(
        "<2I18I",
        loader.LC_DYSYMTAB, 80,
        0, 0, 0, 0, 0, 2,           # locals/extdefs/undefs
        0, 0, 0, 0, 0, 0,
        indirect_off, 2,
        0, 0, 0, 0,
    )
    dyld_cmd = struct.pack(
        "<2I10I",
        loader.LC_DYLD_INFO_ONLY, 48,
        0, 0,                      # rebase
        bind_off, len(bind_stream),
        0, 0,                      # weak bind
        0, 0,                      # lazy bind
        0, 0,                      # export
    )
    cmds = text_seg + data_seg + main_cmd + enc_cmd + symtab_cmd + dysymtab_cmd + dyld_cmd
    header = struct.pack(
        "<7I", loader.MH_MAGIC, loader.CPU_TYPE_ARM, loader.CPU_SUBTYPE_ARMV7,
        2, 7, len(cmds), 0
    )
    out = bytearray(header + cmds)
    out += b"\x00" * (0x1000 - len(out))
    out += code
    out += b"\x00" * (0x4000 - len(out))
    out += bind_stream
    out += b"\x00" * (symoff - len(out))
    out += symtab
    out += b"\x00" * (stroff - len(out))
    out += strtab
    out += b"\x00" * (indirect_off - len(out))
    out += struct.pack("<2I", 0, 1)
    if mod_init:
        out[MOD_INIT_OFF:MOD_INIT_OFF + 4 * len(mod_init)] = struct.pack(
            f"<{len(mod_init)}I", *mod_init
        )
    return bytes(out)


def build_init_program(mark: int) -> bytes:
    """Thumb initializer: count calls, record a marker in call order, return."""
    return thumb.encode(
        [
            ("movw", 1, SCRATCH_VA),
            ("ldr", 0, 1, 0),          # r0 = counter at SCRATCH_VA
            ("adds_reg", 2, 1, 0),     # r2 = SCRATCH_VA + counter
            ("adds_imm8", 0, 1),       # r0 += 1
            ("str", 0, 1, 0),          # counter = r0
            ("movs", 3, mark),
            ("strb_imm", 3, 2, 12),    # [SCRATCH_VA + 12 + old counter] = mark
            ("bx", 14),
        ]
    )


def build_initializer_macho(marks: tuple[int, ...]) -> bytes:
    init_base = CODE_VA + 0x40
    code = bytearray(thumb.encode([("bx", 14)]))
    code += b"\x00" * (0x100 - len(code))
    for index, mark in enumerate(marks):
        blob = build_init_program(mark)
        off = 0x40 * (index + 1)
        code[off:off + len(blob)] = blob
    mod_init = [(init_base + 0x40 * i) | 1 for i in range(len(marks))]
    return build_dyld_macho(bytes(code), mod_init=mod_init)


def build_import_program() -> bytes:
    return thumb.encode(
        [
            ("push", [4, 5, 14]),
            ("mov_hi", 4, 0),        # r4 = argc
            ("mov_hi", 5, 1),        # r5 = argv
            ("movs", 0, 7),
            ("movs", 1, 3),
            ("movw", 3, STUB_VA),
            ("movt", 3, 0),
            ("blx_reg", 3),          # call imported _twice
            ("mov_hi", 1, 4),        # r1 = argc
            ("mov_hi", 2, 5),        # r2 = argv
            ("pop", [4, 5, 15]),
        ]
    )


class DyldMetadataTests(unittest.TestCase):
    def test_loader_parses_stubs_pointers_binds_and_imports(self) -> None:
        macho = build_dyld_macho(thumb.encode([("bx", 14)]))
        image = loader.load_macho(macho)
        self.assertEqual(image.stub_symbols, {STUB_VA: "_twice"})
        self.assertEqual(image.symbol_pointers, {SLOT_VA: "___stack_chk_guard"})
        self.assertEqual(len(image.binds), 1)
        bind = image.binds[0]
        self.assertEqual(
            (bind["address"], bind["symbol"], bind["kind"]),
            (SLOT_VA, "___stack_chk_guard", "bind"),
        )
        self.assertIn("_twice", image.imports)
        self.assertIn("___stack_chk_guard", image.imports)
        self.assertEqual(image.exports, {})
        self.assertEqual(image.rebases, [])

    def test_binding_allocates_guest_data_cell(self) -> None:
        image = loader.load_macho(build_dyld_macho(thumb.encode([("bx", 14)])))
        exe = executor.GuestExecutor(image)
        exe.apply_bindings()
        cell = image.memory.read32(SLOT_VA)
        self.assertGreaterEqual(cell, executor.HEAP_BASE)
        self.assertLess(cell, executor.HEAP_BASE + executor.HEAP_SIZE)
        self.assertEqual(image.memory.read32(cell), 0xA5A5A5A5)

    def test_default_rune_locale_provides_darwin_ctype_masks(self) -> None:
        image = loader.load_macho(build_dyld_macho(thumb.encode([("bx", 14)])))
        exe = executor.GuestExecutor(image)
        cell = exe._symbol_cell("__DefaultRuneLocale")
        self.assertEqual(exe._symbol_cell("__DefaultRuneLocale"), cell)
        mem = image.memory
        self.assertTrue(mem.read32(cell + 0x34 + 4 * ord("5")) & 0x400)
        self.assertTrue(mem.read32(cell + 0x34 + 4 * ord("a")) & 0x1000)
        self.assertTrue(mem.read32(cell + 0x34 + 4 * ord("A")) & 0x8000)
        self.assertTrue(mem.read32(cell + 0x34 + 4 * ord("f")) & 0x10000)
        self.assertTrue(mem.read32(cell + 0x34 + 4 * ord(" ")) & 0x4000)
        self.assertTrue(mem.read32(cell + 0x34 + 4 * ord("!")) & 0x2000)
        self.assertFalse(mem.read32(cell + 0x34 + 4 * ord("5")) & 0x100)
        # Byte read used by the guest's isdigit macro (offset 0x35, bit 4).
        self.assertTrue(mem.read8(cell + 0x35 + 4 * ord("7")) & 0x04)
        self.assertFalse(mem.read8(cell + 0x35 + 4 * ord("x")) & 0x04)

    def test_missing_metadata_loads_empty(self) -> None:
        from tests.builder import fixture

        macho = fixture.build_macho([thumb.encode([("bx", 14)])])
        image = loader.load_macho(macho)
        self.assertEqual(image.stub_symbols, {})
        self.assertEqual(image.binds, [])
        self.assertEqual(image.imports, set())


class ExecutorTests(unittest.TestCase):
    def test_import_dispatch_and_m1_args(self) -> None:
        image = loader.load_macho(build_dyld_macho(build_import_program()))
        calls = []

        def twice(_exe, cpu, _mem):
            calls.append(cpu.r[0])
            return cpu.r[0] * 2

        exe = executor.GuestExecutor(image, {"_twice": twice})
        state = exe.setup_process(argv=("gangstar4", "arg"), envp=("X=1",))
        result = exe.run(max_steps=1000, watch={CODE_VA})
        self.assertEqual(result.reason, "return")
        self.assertEqual(CODE_VA in result.watched, True)
        self.assertEqual(result.imports, ["_twice"])
        self.assertEqual(calls, [7])
        self.assertEqual(result.cpu.r[0], 14)
        self.assertEqual(result.cpu.r[1], 2)
        self.assertEqual(result.cpu.r[2], state["argv_va"])
        self.assertEqual(
            image.memory.read_bytes(image.memory.read32(state["argv_va"]), 10),
            b"gangstar4\x00",
        )
        self.assertEqual(
            image.memory.read_bytes(state["argv_strings"][1], 4), b"arg\x00"
        )

    def test_unimplemented_import_reports_symbol_and_callsite(self) -> None:
        image = loader.load_macho(build_dyld_macho(build_import_program()))
        exe = executor.GuestExecutor(image)
        exe.setup_process()
        with self.assertRaises(executor.ImportNotImplemented) as ctx:
            exe.run(max_steps=1000)
        self.assertEqual(ctx.exception.symbol, "_twice")
        self.assertIsNotNone(ctx.exception.callsite)

    def test_setjmp_longjmp_restores_guest_state(self) -> None:
        image = loader.load_macho(build_dyld_macho(thumb.encode([("bx", 14)])))
        exe = executor.GuestExecutor(image)
        cpu, mem = exe.cpu, image.memory
        env = exe.alloc(64)
        cpu.r[0] = env
        cpu.r[4] = 0x44
        cpu.r[5] = 0x55
        cpu.r[13] = 0x6FFFF000
        cpu.r[14] = 0x16111
        cpu.n, cpu.z, cpu.c, cpu.v = 0, 1, 0, 1
        cpu.vfp[8] = 0xAB
        self.assertEqual(exe.shims["_setjmp"](exe, cpu, mem), 0)
        # clobber everything setjmp must restore
        cpu.r[4] = 0
        cpu.r[5] = 0
        cpu.r[13] = 0
        cpu.r[14] = 0
        cpu.n, cpu.z, cpu.c, cpu.v = 1, 0, 1, 0
        cpu.vfp[8] = 0
        cpu.r[0] = env
        cpu.r[1] = 0
        res = exe.shims["_longjmp"](exe, cpu, mem)
        self.assertEqual(res["pc"], 0x16110)
        self.assertEqual(res[0], 1)
        self.assertEqual(res[4], 0x44)
        self.assertEqual(res[5], 0x55)
        self.assertEqual(res[13], 0x6FFFF000)
        self.assertEqual(res[14], 0x16111)
        self.assertEqual((cpu.n, cpu.z, cpu.c, cpu.v), (0, 1, 0, 1))
        self.assertEqual(cpu.vfp[8], 0xAB)


class StaticInitializerTests(unittest.TestCase):
    def test_initializer_entries_reads_mod_init_func_in_order(self) -> None:
        macho = build_initializer_macho((0x0A, 0x0B, 0x0C))
        image = loader.load_macho(macho)
        exe = executor.GuestExecutor(image)
        init_base = CODE_VA + 0x40
        self.assertEqual(
            exe.initializer_entries(),
            [init_base | 1, (init_base + 0x40) | 1, (init_base + 0x80) | 1],
        )
        plain = loader.load_macho(build_dyld_macho(thumb.encode([("bx", 14)])))
        self.assertEqual(executor.GuestExecutor(plain).initializer_entries(), [])

    def test_run_initializers_runs_all_in_order_and_returns(self) -> None:
        macho = build_initializer_macho((0x0A, 0x0B, 0x0C))
        image = loader.load_macho(macho)
        exe = executor.GuestExecutor(image)
        exe.setup_process()
        base_sp = exe.cpu.r[13]
        entries = exe.run_initializers()
        self.assertEqual(len(entries), 3)
        self.assertGreater(exe.initializer_steps, 0)
        self.assertEqual(exe.cpu.r[13], base_sp)
        self.assertEqual(exe.cpu.r[14], 0)
        mem = image.memory
        self.assertEqual(mem.read32(SCRATCH_VA), 3)
        self.assertEqual(
            mem.read_bytes(SCRATCH_VA + 12, 3), bytes([0x0A, 0x0B, 0x0C])
        )

    def test_run_initializers_dispatches_import_stubs(self) -> None:
        init = thumb.encode(
            [
                ("push", [14]),
                ("movs", 0, 7),
                ("movw", 3, STUB_VA),
                ("movt", 3, 0),
                ("blx_reg", 3),
                ("adds_imm8", 0, 1),
                ("pop", [15]),
            ]
        )
        code = bytearray(thumb.encode([("bx", 14)]))
        code += b"\x00" * (0x40 - len(code))
        code += init
        entry = (CODE_VA + 0x40) | 1
        macho = build_dyld_macho(bytes(code), mod_init=[entry])
        image = loader.load_macho(macho)
        calls = []

        def twice(_exe, cpu, _mem):
            calls.append(cpu.r[0])
            return cpu.r[0] * 2

        exe = executor.GuestExecutor(image, {"_twice": twice})
        exe.setup_process()
        self.assertEqual(exe.run_initializers(), [entry])
        self.assertEqual(calls, [7])
        self.assertEqual(exe.cpu.r[0], 15)

    def test_run_initializers_reports_non_returning_initializer(self) -> None:
        init = thumb.encode([("label", "loop"), ("b_uncond", "loop")])
        code = bytearray(thumb.encode([("bx", 14)]))
        code += b"\x00" * (0x40 - len(code))
        code += init
        entry = (CODE_VA + 0x40) | 1
        macho = build_dyld_macho(bytes(code), mod_init=[entry])
        exe = executor.GuestExecutor(loader.load_macho(macho))
        exe.setup_process()
        with self.assertRaises(executor.ExecutionError) as ctx:
            exe.run_initializers(max_steps_per_init=25)
        msg = str(ctx.exception)
        self.assertIn("static initializer 0", msg)
        self.assertIn(f"0x{entry:08x}", msg)
        self.assertIn("step_limit", msg)


class GuestAllocatorTests(unittest.TestCase):
    def _executor(self) -> executor.GuestExecutor:
        image = loader.load_macho(build_dyld_macho(thumb.encode([("bx", 14)])))
        return executor.GuestExecutor(image)

    def test_free_reuses_blocks_and_splits_large_ones(self) -> None:
        exe = self._executor()
        first = exe.alloc(64)
        second = exe.alloc(64)
        self.assertNotEqual(first, second)
        exe.free(first)
        reused = exe.alloc(64)
        self.assertEqual(reused, first)
        # A smaller request splits a larger freed block and keeps the tail.
        big = exe.alloc(256)
        exe.free(big)
        small = exe.alloc(32)
        self.assertEqual(small, big)
        tail = exe.alloc(200)
        self.assertEqual(tail, big + 32)
        # Untracked pointers (older snapshots) are ignored.
        exe.free(0xCAFE0000)
        exe.free(0)

    def test_heap_grows_when_initial_arena_is_full(self) -> None:
        exe = self._executor()
        exe.heap_next = exe.heap_base + exe.heap_size
        addr = exe.alloc(0x2000)
        self.assertGreaterEqual(addr, executor.HEAP_GROW_BASE)
        self.assertLess(addr, executor.HEAP_GROW_LIMIT)
        exe.memory.write_bytes(addr, b"grown")
        self.assertEqual(exe.memory.read_bytes(addr, 5), b"grown")
        # A second overflow maps the next chunk without overlapping the first.
        exe.heap_next = exe.heap_base + exe.heap_size
        addr2 = exe.alloc(16)
        self.assertGreaterEqual(addr2, addr + executor.HEAP_GROW_CHUNK)

    def test_operator_delete_returns_memory_to_guest_heap(self) -> None:
        from runtime import cxx

        exe = self._executor()
        shims = cxx.cxx_shims()
        block = exe.alloc(48)
        cpu = exe.cpu
        cpu.r[0] = block
        shims["__ZdlPv"](exe, cpu, exe.memory)
        self.assertNotIn(block, exe._alloc_size)
        again = exe.alloc(48)
        self.assertEqual(again, block)


if __name__ == "__main__":
    unittest.main()
