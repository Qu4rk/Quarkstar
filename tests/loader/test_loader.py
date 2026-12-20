"""Synthetic tests for the Phase 4 guest Mach-O loader and address space."""

from __future__ import annotations

import struct
import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from lifter import interpret, thumb  # noqa: E402
from runtime import loader  # noqa: E402
from tests.builder import fixture  # noqa: E402


class GuestMemoryTests(unittest.TestCase):
    def test_map_permissions_zero_fill_and_faults(self) -> None:
        mem = loader.GuestMemory()
        mem.map_region(
            0x1000,
            0x2000,
            b"\x11\x22\x33\x44",
            loader.PROT_READ | loader.PROT_EXEC,
            "__TEXT",
        )
        self.assertEqual(mem.read32(0x1000), 0x44332211)
        self.assertEqual(mem.read_bytes(0x1000 + 0x1FFC, 4), b"\x00\x00\x00\x00")
        with self.assertRaises(loader.GuestFault):
            mem.write8(0x1000, 1)
        mem.map_region(0x3000, 0x1000, b"", loader.PROT_READ | loader.PROT_WRITE, "__STACK")
        mem.write32(0x3000, 0xDEADBEEF)
        self.assertEqual(mem.read32(0x3000), 0xDEADBEEF)
        with self.assertRaises(loader.GuestFault):
            mem.read8(0x5000)
        with self.assertRaises(loader.GuestFault):
            mem.read8(0xFFFFFFFF + 1)

    def test_unaligned_and_cross_page_access(self) -> None:
        mem = loader.GuestMemory()
        mem.map_region(0x2000, 0x2000, b"", loader.PROT_READ | loader.PROT_WRITE)
        mem.write_bytes(0x2FFE, b"\xaa\xbb\xcc\xdd")
        self.assertEqual(mem.read32(0x2FFE), 0xDDCCBBAA)
        self.assertEqual(mem.read16(0x2FFE), 0xBBAA)
        self.assertEqual(mem.read_bytes(0x2FFC, 4), b"\x00\x00\xaa\xbb")


class MachOLoaderTests(unittest.TestCase):
    def setUp(self) -> None:
        self.program = thumb.encode(
            [
                ("movs", 0, 7),
                ("bx", 14),
            ]
        )
        self.macho = fixture.build_macho([self.program])

    def test_loads_thin_synthetic_macho(self) -> None:
        image = loader.load_macho(self.macho)
        self.assertEqual(image.entry_va, fixture.CODE_VA)
        self.assertEqual(image.entry_pc, fixture.CODE_VA)
        self.assertFalse(image.thumb)
        self.assertEqual([r.name for r in image.regions], ["__TEXT"])
        self.assertEqual(image.regions[0].prot, loader.PROT_READ | loader.PROT_EXEC)
        self.assertEqual(image.text_va, fixture.CODE_VA)
        self.assertEqual(image.text_size, len(self.program))
        self.assertEqual(
            image.memory.read_bytes(fixture.CODE_VA, len(self.program)),
            self.program,
        )
        with self.assertRaises(loader.GuestFault):
            image.memory.write8(fixture.CODE_VA, 0)

    def test_rejects_encrypted_and_wrong_slice(self) -> None:
        encrypted = fixture.build_macho([self.program], cryptid=1)
        with self.assertRaises(loader.LoadError) as ctx:
            loader.load_macho(encrypted)
        self.assertIn("cryptid=1", str(ctx.exception))

        wrong_slice = fixture.build_macho([self.program], cpusubtype=6)
        with self.assertRaises(loader.LoadError) as ctx2:
            loader.load_macho(wrong_slice)
        self.assertIn("cpusubtype=6", str(ctx2.exception))

        with self.assertRaises(loader.LoadError):
            loader.load_macho(b"not a macho")

    def test_selects_armv7_slice_from_fat_binary(self) -> None:
        thin = self.macho
        header_size = 8 + 2 * 20
        other = b"\x00" * 16
        thin_off = header_size + len(other)
        payload = bytearray()
        payload += struct.pack(">2I", 0xCAFEBABE, 2)
        payload += struct.pack(">5I", 12, 6, header_size, len(other), 4)
        payload += struct.pack(">5I", 12, 9, thin_off, len(thin), 4)
        payload += other
        payload += thin
        image = loader.load_macho(bytes(payload))
        self.assertEqual(image.entry_va, fixture.CODE_VA)
        self.assertEqual(image.text_va, fixture.CODE_VA)

        only_bad = bytearray()
        only_bad += struct.pack(">2I", 0xCAFEBABE, 1)
        only_bad += struct.pack(">5I", 12, 6, header_size + 20, len(thin), 4)
        only_bad += b"\x00" * 20
        only_bad += thin
        with self.assertRaises(loader.LoadError):
            loader.load_macho(bytes(only_bad))

    def test_m1_synthetic_main_gets_valid_argc_argv_envp(self) -> None:
        # main(r0=argc, r1=argv, r2=envp):
        #   saves r4,r5,lr; r4 = (argc << 4) | argv[1][0]; verify envp[0] == 0;
        #   store/load the result through sp; return via pop {r4, r5, pc}.
        program = thumb.encode(
            [
                ("push", [4, 5, 14]),
                ("mov_hi", 4, 0),
                ("ldr", 5, 1, 1),
                ("ldrb_imm", 6, 5, 0),
                ("lsls", 4, 4, 4),
                ("orrs", 4, 6),
                ("ldr", 7, 2, 0),
                ("cmp_imm", 7, 0),
                ("b", "eq", "ok"),
                ("movs", 4, 0xFF),
                ("label", "ok"),
                ("mov_hi", 0, 4),
                ("str_sp", 0, 0),
                ("ldr_sp", 1, 0),
                ("mov_hi", 0, 1),
                ("pop", [4, 5, 15]),
            ]
        )
        macho = fixture.build_macho([program])
        image = loader.load_macho(macho)
        state = loader.setup_process(image, argv=("gangstar4", "abc"), envp=())
        self.assertLessEqual(state["sp"], loader.STACK_TOP)
        self.assertEqual(state["sp"] & 7, 0)
        self.assertEqual(image.memory.read_bytes(state["argv_strings"][1], 3), b"abc")
        self.assertEqual(image.memory.read32(state["envp_va"]), 0)
        self.assertEqual(image.memory.read32(state["argv_va"] + 4), state["argv_strings"][1])

        instrs = thumb.decode(
            image.memory.read_bytes(image.text_va, image.text_size),
            base_addr=image.text_va,
        )
        cpu = interpret.QsCpu()
        for reg, value in state["regs"].items():
            cpu.r[reg] = value
        interpret.run(cpu, image.memory, instrs, entry=image.entry_pc)
        self.assertEqual(cpu.r[0], (2 << 4) | ord("a"))
        self.assertEqual(cpu.r[7], 0)
        self.assertEqual(cpu.r[13], state["sp"])
        self.assertEqual(cpu.r[15], 0)


if __name__ == "__main__":
    unittest.main()
