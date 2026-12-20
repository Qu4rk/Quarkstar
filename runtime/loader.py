"""Guest Mach-O loader and 32-bit guest address space (Phase 4 scaffold).

The reference runtime keeps a sparse, page-backed address space with 4 GiB
addressing and per-page permissions, so loading a thin/fat armv7 Mach-O does
not require allocating 4 GiB in Python. The loader maps `__TEXT`/`__DATA`/
`__LINKEDIT` segments, zero-fills BSS, rejects encrypted inputs (Rule Zero) and
exposes the entry point plus M1 process-stack setup (argc/argv/envp).
"""

from __future__ import annotations

from dataclasses import dataclass, field

PAGE_SHIFT = 12
PAGE_SIZE = 1 << PAGE_SHIFT
PAGE_MASK = PAGE_SIZE - 1
ADDRESS_LIMIT = 1 << 32

PROT_READ = 1
PROT_WRITE = 2
PROT_EXEC = 4

MH_MAGIC = 0xFEEDFACE
FAT_MAGIC = 0xCAFEBABE
CPU_TYPE_ARM = 12
CPU_SUBTYPE_ARMV7 = 9

LC_SEGMENT = 0x1
LC_SYMTAB = 0x2
LC_DYSYMTAB = 0xB
LC_ENCRYPTION_INFO = 0x21
LC_MAIN = 0x80000028
LC_DYLD_INFO_ONLY = 0x80000022

N_STAB = 0xE0
N_TYPE = 0x0E
N_UNDF = 0x0
N_EXT = 0x01

SECTION_TYPE_MASK = 0xFF
S_NON_LAZY_SYMBOL_POINTERS = 0x6
S_LAZY_SYMBOL_POINTERS = 0x7
S_SYMBOL_STUBS = 0x8

STACK_TOP = 0x70000000
STACK_SIZE = 0x100000


class LoadError(RuntimeError):
    """Raised when an input is not a usable thin ARMv7 cryptid==0 Mach-O."""


class GuestFault(RuntimeError):
    """Raised on an unmapped or permission-violating guest memory access."""

    def __init__(self, addr: int, detail: str) -> None:
        self.addr = addr
        self.detail = detail
        super().__init__(f"guest fault at 0x{addr:08x}: {detail}")


@dataclass(frozen=True)
class MappedRegion:
    name: str
    vmaddr: int
    vmsize: int
    file_size: int
    prot: int


class GuestMemory:
    """Sparse page-backed 32-bit guest address space with page permissions."""

    def __init__(self) -> None:
        self._pages: dict[int, bytearray] = {}
        self._prot: dict[int, int] = {}
        self.regions: list[MappedRegion] = []

    def map_region(
        self,
        vmaddr: int,
        vmsize: int,
        data: bytes = b"",
        prot: int = PROT_READ | PROT_WRITE,
        name: str = "",
    ) -> MappedRegion:
        vmaddr &= 0xFFFFFFFF
        if vmsize < 0 or vmaddr + vmsize > ADDRESS_LIMIT:
            raise LoadError(f"region {name!r} out of 32-bit address range")
        if len(data) > vmsize:
            raise LoadError(f"region {name!r} data larger than vmsize")
        if vmsize > 0:
            first = vmaddr >> PAGE_SHIFT
            last = (vmaddr + vmsize - 1) >> PAGE_SHIFT
            for page in range(first, last + 1):
                self._prot[page] = self._prot.get(page, 0) | prot
        for index, byte in enumerate(data):
            self._write_byte((vmaddr + index) & 0xFFFFFFFF, byte)
        region = MappedRegion(
            name=name,
            vmaddr=vmaddr,
            vmsize=vmsize,
            file_size=len(data),
            prot=prot,
        )
        self.regions.append(region)
        return region

    def _require(self, addr: int, size: int, perm: int) -> None:
        if addr < 0 or size < 0 or addr + size > ADDRESS_LIMIT:
            raise GuestFault(addr, "address outside 32-bit range")
        if size == 0:
            return
        first = addr >> PAGE_SHIFT
        last = (addr + size - 1) >> PAGE_SHIFT
        for page in range(first, last + 1):
            prot = self._prot.get(page)
            if prot is None:
                raise GuestFault(addr, f"unmapped page 0x{page << PAGE_SHIFT:08x}")
            if (prot & perm) != perm:
                raise GuestFault(
                    addr,
                    f"permission fault (need {perm}, page has {prot})",
                )

    def _read_byte(self, addr: int) -> int:
        page = self._pages.get(addr >> PAGE_SHIFT)
        return page[addr & PAGE_MASK] if page is not None else 0

    def _write_byte(self, addr: int, value: int) -> None:
        index = addr >> PAGE_SHIFT
        page = self._pages.get(index)
        if page is None:
            page = bytearray(PAGE_SIZE)
            self._pages[index] = page
        page[addr & PAGE_MASK] = value & 0xFF

    def read8(self, addr: int) -> int:
        addr &= 0xFFFFFFFF
        self._require(addr, 1, PROT_READ)
        return self._read_byte(addr)

    def write8(self, addr: int, value: int) -> None:
        addr &= 0xFFFFFFFF
        self._require(addr, 1, PROT_WRITE)
        self._write_byte(addr, value)

    def read16(self, addr: int) -> int:
        addr &= 0xFFFFFFFF
        self._require(addr, 2, PROT_READ)
        return self._read_byte(addr) | (self._read_byte(addr + 1) << 8)

    def write16(self, addr: int, value: int) -> None:
        addr &= 0xFFFFFFFF
        self._require(addr, 2, PROT_WRITE)
        self._write_byte(addr, value & 0xFF)
        self._write_byte(addr + 1, (value >> 8) & 0xFF)

    def read32(self, addr: int) -> int:
        addr &= 0xFFFFFFFF
        self._require(addr, 4, PROT_READ)
        return (
            self._read_byte(addr)
            | (self._read_byte(addr + 1) << 8)
            | (self._read_byte(addr + 2) << 16)
            | (self._read_byte(addr + 3) << 24)
        )

    def write32(self, addr: int, value: int) -> None:
        addr &= 0xFFFFFFFF
        self._require(addr, 4, PROT_WRITE)
        self._write_byte(addr, value & 0xFF)
        self._write_byte(addr + 1, (value >> 8) & 0xFF)
        self._write_byte(addr + 2, (value >> 16) & 0xFF)
        self._write_byte(addr + 3, (value >> 24) & 0xFF)

    def read_bytes(self, addr: int, size: int) -> bytes:
        addr &= 0xFFFFFFFF
        self._require(addr, size, PROT_READ)
        return bytes(self._read_byte(addr + i) for i in range(size))

    def write_bytes(self, addr: int, data: bytes) -> None:
        addr &= 0xFFFFFFFF
        self._require(addr, len(data), PROT_WRITE)
        for i, byte in enumerate(data):
            self._write_byte(addr + i, byte)


@dataclass
class LoadedImage:
    memory: GuestMemory
    entry_va: int
    entry_pc: int
    thumb: bool
    regions: list[MappedRegion]
    text_va: int | None
    text_size: int | None
    segments: list[dict] = field(default_factory=list)
    sections: list[dict] = field(default_factory=list)
    stub_symbols: dict[int, str] = field(default_factory=dict)
    symbol_pointers: dict[int, str] = field(default_factory=dict)
    binds: list[dict] = field(default_factory=list)
    rebases: list[int] = field(default_factory=list)
    exports: dict[str, int] = field(default_factory=dict)
    imports: set[str] = field(default_factory=set)


def extract_armv7_slice(data: bytes) -> bytes:
    """Return the thin ARMv7 slice from a thin or fat Mach-O byte buffer."""
    import struct

    if len(data) < 4:
        raise LoadError("file too small for Mach-O header")
    be_magic = struct.unpack_from(">I", data, 0)[0]
    if be_magic != FAT_MAGIC:
        return data
    if len(data) < 8:
        raise LoadError("truncated fat Mach-O header")
    nfat = struct.unpack_from(">I", data, 4)[0]
    if nfat > 32:
        raise LoadError(f"implausible fat slice count {nfat}")
    for index in range(nfat):
        off = 8 + index * 20
        if off + 20 > len(data):
            raise LoadError("truncated fat arch table")
        cputype, cpusubtype, slice_off, slice_size, _align = struct.unpack_from(
            ">5I", data, off
        )
        if cputype == CPU_TYPE_ARM and (cpusubtype & 0x00FFFFFF) == CPU_SUBTYPE_ARMV7:
            if slice_off + slice_size > len(data):
                raise LoadError("fat slice extends past file end")
            return data[slice_off : slice_off + slice_size]
    raise LoadError("no thin ARMv7 slice found in fat binary")


def load_macho(data: bytes) -> LoadedImage:
    """Validate and map a thin/fat ARMv7 Mach-O into a guest address space."""
    import struct

    thin = extract_armv7_slice(data)
    if len(thin) < 28:
        raise LoadError("file too small for Mach-O header")
    magic = struct.unpack_from("<I", thin, 0)[0]
    if magic != MH_MAGIC:
        raise LoadError(f"unsupported Mach-O magic 0x{magic:08x} (expected thin 32-bit)")
    cputype, cpusubtype, _filetype, ncmds, _sizeofcmds, _flags = struct.unpack_from(
        "<6I", thin, 4
    )
    if cputype != CPU_TYPE_ARM or cpusubtype != CPU_SUBTYPE_ARMV7:
        raise LoadError(f"unsupported slice cputype={cputype} cpusubtype={cpusubtype}")

    memory = GuestMemory()
    segments: list[dict] = []
    sections: list[dict] = []
    symtab = None
    dysymtab = None
    dyld_info = None
    cryptid = None
    entryoff = None
    text_section: tuple[int, int] | None = None
    off = 28
    for _ in range(ncmds):
        if off + 8 > len(thin):
            raise LoadError("truncated load command")
        cmd, cmdsize = struct.unpack_from("<2I", thin, off)
        if cmdsize < 8 or off + cmdsize > len(thin):
            raise LoadError("bad load command size")
        if cmd == LC_SEGMENT:
            if cmdsize < 56:
                raise LoadError("truncated LC_SEGMENT")
            name = thin[off + 8 : off + 24].split(b"\x00", 1)[0].decode(
                "ascii", "replace"
            )
            (
                vmaddr,
                vmsize,
                fileoff,
                filesize,
                _maxprot,
                initprot,
                nsects,
                _segflags,
            ) = struct.unpack_from("<8I", thin, off + 24)
            if fileoff + filesize > len(thin):
                raise LoadError(f"segment {name!r} file range out of bounds")
            if name != "__PAGEZERO":
                memory.map_region(
                    vmaddr,
                    vmsize,
                    thin[fileoff : fileoff + filesize],
                    initprot,
                    name,
                )
            segments.append(
                {
                    "name": name,
                    "vmaddr": vmaddr,
                    "vmsize": vmsize,
                    "fileoff": fileoff,
                    "filesize": filesize,
                    "initprot": initprot,
                }
            )
            sec = off + 56
            for _sect in range(nsects):
                if sec + 68 > off + cmdsize:
                    raise LoadError("truncated section record")
                sectname = thin[sec : sec + 16].split(b"\x00", 1)[0].decode(
                    "ascii", "replace"
                )
                segname = thin[sec + 16 : sec + 32].split(b"\x00", 1)[0].decode(
                    "ascii", "replace"
                )
                addr, size = struct.unpack_from("<2I", thin, sec + 32)
                (sect_off, _align, _reloff, _nreloc, flags, reserved1,
                 reserved2) = struct.unpack_from("<7I", thin, sec + 40)
                sections.append(
                    {
                        "sectname": sectname,
                        "segname": segname,
                        "addr": addr,
                        "size": size,
                        "offset": sect_off,
                        "flags": flags,
                        "reserved1": reserved1,
                        "reserved2": reserved2,
                    }
                )
                if segname == "__TEXT" and sectname == "__text":
                    text_section = (addr, size)
                sec += 68
        elif cmd == LC_SYMTAB:
            if cmdsize < 24:
                raise LoadError("truncated LC_SYMTAB")
            symtab = struct.unpack_from("<4I", thin, off + 8)
        elif cmd == LC_DYSYMTAB:
            if cmdsize < 80:
                raise LoadError("truncated LC_DYSYMTAB")
            dysymtab = struct.unpack_from("<18I", thin, off + 8)
        elif cmd == LC_DYLD_INFO_ONLY:
            if cmdsize < 48:
                raise LoadError("truncated LC_DYLD_INFO_ONLY")
            dyld_info = struct.unpack_from("<10I", thin, off + 8)
        elif cmd == LC_ENCRYPTION_INFO:
            if cmdsize < 20:
                raise LoadError("truncated LC_ENCRYPTION_INFO")
            cryptid = struct.unpack_from("<I", thin, off + 16)[0]
        elif cmd == LC_MAIN:
            if cmdsize < 24:
                raise LoadError("truncated LC_MAIN")
            entryoff = struct.unpack_from("<Q", thin, off + 8)[0]
        off += cmdsize

    if cryptid is None:
        raise LoadError("missing LC_ENCRYPTION_INFO")
    if cryptid != 0:
        raise LoadError(f"encrypted executable cryptid={cryptid} (no decryption)")
    text_seg = next((seg for seg in segments if seg["name"] == "__TEXT"), None)
    if text_seg is None:
        raise LoadError("missing __TEXT segment")
    if entryoff is None:
        raise LoadError("missing LC_MAIN entry point")
    entry_va = (text_seg["vmaddr"] + entryoff - text_seg["fileoff"]) & 0xFFFFFFFF
    entry_pc = entry_va & ~1
    in_exec = any(
        seg["name"] != "__PAGEZERO"
        and (seg["initprot"] & PROT_EXEC)
        and seg["vmaddr"] <= entry_pc < seg["vmaddr"] + seg["vmsize"]
        for seg in segments
    )
    if not in_exec:
        raise LoadError(f"entry VA 0x{entry_va:08x} outside executable segment")
    stub_symbols, symbol_pointers, exports, imports = _parse_dyld_symbols(
        thin, sections, symtab, dysymtab
    )
    binds, rebases = _parse_dyld_fixups(thin, segments, dyld_info)
    return LoadedImage(
        memory=memory,
        entry_va=entry_va,
        entry_pc=entry_pc,
        thumb=bool(entry_va & 1),
        regions=list(memory.regions),
        text_va=text_section[0] if text_section else None,
        text_size=text_section[1] if text_section else None,
        segments=segments,
        sections=sections,
        stub_symbols=stub_symbols,
        symbol_pointers=symbol_pointers,
        binds=binds,
        rebases=rebases,
        exports=exports,
        imports=imports,
    )


def _parse_dyld_symbols(
    thin: bytes,
    sections: list[dict],
    symtab: tuple[int, int, int, int] | None,
    dysymtab: tuple[int, ...] | None,
) -> tuple[dict[int, str], dict[int, str], dict[str, int], set[str]]:
    """Parse nlist names and map symbol stubs/pointer slots to symbol names."""
    import struct

    sym_names: dict[int, str] = {}
    exports: dict[str, int] = {}
    imports: set[str] = set()
    if symtab is not None:
        symoff, nsyms, stroff, strsize = symtab
        if (
            symoff + nsyms * 12 <= len(thin)
            and stroff + strsize <= len(thin)
        ):
            strtab = thin[stroff : stroff + strsize]
            for index in range(nsyms):
                n_strx, n_type, _n_sect, n_desc, n_value = struct.unpack_from(
                    "<IBBHI", thin, symoff + index * 12
                )
                if n_type & N_STAB:
                    continue
                if n_strx < len(strtab):
                    end = strtab.find(b"\x00", n_strx)
                    if end < 0:
                        end = len(strtab)
                    name = strtab[n_strx:end].decode("utf-8", "replace")
                else:
                    name = ""
                if not name:
                    continue
                sym_names[index] = name
                base_type = n_type & N_TYPE
                if base_type == N_UNDF and (n_type & N_EXT):
                    imports.add(name)
                elif base_type != N_UNDF and (n_type & N_EXT):
                    exports[name] = n_value

    indirect: list[int] = []
    if dysymtab is not None and len(dysymtab) >= 14:
        indirect_off = dysymtab[12]
        n_indirect = dysymtab[13]
        if indirect_off and n_indirect and indirect_off + n_indirect * 4 <= len(thin):
            indirect = list(
                struct.unpack_from(f"<{n_indirect}I", thin, indirect_off)
            )

    stub_symbols: dict[int, str] = {}
    symbol_pointers: dict[int, str] = {}

    def resolve(entry_index: int) -> str | None:
        if entry_index >= len(indirect):
            return None
        sym_index = indirect[entry_index]
        if sym_index & 0xC0000000:
            return None
        return sym_names.get(sym_index)

    for sec in sections:
        sec_type = sec["flags"] & SECTION_TYPE_MASK
        if sec_type == S_SYMBOL_STUBS:
            stub_size = sec["reserved2"] or 16
            if stub_size <= 0 or sec["size"] % stub_size:
                continue
            count = sec["size"] // stub_size
            base_index = sec["reserved1"]
            for i in range(count):
                name = resolve(base_index + i)
                if name:
                    stub_symbols[sec["addr"] + i * stub_size] = name
        elif sec_type in (S_NON_LAZY_SYMBOL_POINTERS, S_LAZY_SYMBOL_POINTERS):
            count = sec["size"] // 4
            base_index = sec["reserved1"]
            for i in range(count):
                name = resolve(base_index + i)
                if name:
                    symbol_pointers[sec["addr"] + i * 4] = name
    return stub_symbols, symbol_pointers, exports, imports


def _uleb(buf: bytes, pos: int) -> tuple[int, int]:
    result = 0
    shift = 0
    while True:
        if pos >= len(buf):
            raise LoadError("truncated ULEB128 in dyld info")
        byte = buf[pos]
        pos += 1
        result |= (byte & 0x7F) << shift
        if not (byte & 0x80):
            return result, pos
        shift += 7
        if shift > 63:
            raise LoadError("ULEB128 too long in dyld info")


def _sleb(buf: bytes, pos: int) -> tuple[int, int]:
    result = 0
    shift = 0
    while True:
        if pos >= len(buf):
            raise LoadError("truncated SLEB128 in dyld info")
        byte = buf[pos]
        pos += 1
        result |= (byte & 0x7F) << shift
        shift += 7
        if not (byte & 0x80):
            if shift < 64 and (byte & 0x40):
                result |= -(1 << shift)
            return result, pos
        if shift > 63:
            raise LoadError("SLEB128 too long in dyld info")


def _decode_bind_stream(buf: bytes, segments: list[dict], kind: str) -> list[dict]:
    pos = 0
    ordinal = 0
    symbol = ""
    flags = 0
    bind_type = 0
    addend = 0
    seg_idx: int | None = None
    seg_off = 0
    out: list[dict] = []

    def record() -> None:
        if seg_idx is None or seg_idx >= len(segments):
            raise LoadError("bind without valid segment")
        if not symbol:
            raise LoadError("bind without symbol")
        out.append(
            {
                "address": (segments[seg_idx]["vmaddr"] + seg_off) & 0xFFFFFFFF,
                "segment": segments[seg_idx]["name"],
                "segment_offset": seg_off,
                "symbol": symbol,
                "kind": kind,
                "flags": flags,
                "dylib_ordinal": ordinal,
                "type": bind_type,
                "addend": addend,
            }
        )

    while pos < len(buf):
        byte = buf[pos]
        pos += 1
        op = byte & 0xF0
        imm = byte & 0x0F
        if op == 0x00:  # DONE
            if kind != "lazy":
                break
            continue
        if op == 0x10:  # SET_DYLIB_ORDINAL_IMM
            ordinal = imm
        elif op == 0x20:  # SET_DYLIB_ORDINAL_ULEB
            ordinal, pos = _uleb(buf, pos)
        elif op == 0x30:  # SET_DYLIB_SPECIAL_IMM
            ordinal = 0 if imm == 0 else (imm | 0xF0) - 0x100
        elif op == 0x40:  # SET_SYMBOL_TRAILING_FLAGS_IMM
            end = buf.find(b"\x00", pos)
            if end < 0:
                raise LoadError("unterminated bind symbol")
            flags = imm
            symbol = buf[pos:end].decode("utf-8", "replace")
            pos = end + 1
        elif op == 0x50:  # SET_TYPE_IMM
            bind_type = imm
        elif op == 0x60:  # SET_ADDEND_SLEB
            addend, pos = _sleb(buf, pos)
        elif op == 0x70:  # SET_SEGMENT_AND_OFFSET_ULEB
            seg_idx = imm
            seg_off, pos = _uleb(buf, pos)
        elif op == 0x80:  # ADD_ADDR_ULEB
            delta, pos = _uleb(buf, pos)
            seg_off = (seg_off + delta) & 0xFFFFFFFF
        elif op == 0x90:  # DO_BIND
            record()
            seg_off = (seg_off + 4) & 0xFFFFFFFF
        elif op == 0xA0:  # DO_BIND_ADD_ADDR_ULEB
            delta, pos = _uleb(buf, pos)
            record()
            seg_off = (seg_off + delta + 4) & 0xFFFFFFFF
        elif op == 0xB0:  # DO_BIND_ADD_ADDR_IMM_SCALED
            record()
            seg_off = (seg_off + imm * 4 + 4) & 0xFFFFFFFF
        elif op == 0xC0:  # DO_BIND_ULEB_TIMES_SKIPPING_ULEB
            count, pos = _uleb(buf, pos)
            skip, pos = _uleb(buf, pos)
            for _ in range(count):
                record()
                seg_off = (seg_off + skip + 4) & 0xFFFFFFFF
        else:
            raise LoadError(f"unsupported bind opcode 0x{byte:02x} in {kind}")
    return out


def _decode_rebase_stream(buf: bytes, segments: list[dict]) -> list[int]:
    pos = 0
    seg_idx: int | None = None
    seg_off = 0
    out: list[int] = []

    def record() -> None:
        if seg_idx is None or seg_idx >= len(segments):
            raise LoadError("rebase without valid segment")
        out.append((segments[seg_idx]["vmaddr"] + seg_off) & 0xFFFFFFFF)

    while pos < len(buf):
        byte = buf[pos]
        pos += 1
        op = byte & 0xF0
        imm = byte & 0x0F
        if op == 0x00:  # DONE
            break
        if op == 0x10:  # SET_TYPE_IMM
            pass
        elif op == 0x20:  # SET_SEGMENT_AND_OFFSET_ULEB
            seg_idx = imm
            seg_off, pos = _uleb(buf, pos)
        elif op == 0x30:  # ADD_ADDR_ULEB
            delta, pos = _uleb(buf, pos)
            seg_off = (seg_off + delta) & 0xFFFFFFFF
        elif op == 0x40:  # ADD_ADDR_IMM_SCALED
            seg_off = (seg_off + imm * 4) & 0xFFFFFFFF
        elif op == 0x50:  # DO_REBASE_IMM_TIMES
            for _ in range(imm):
                record()
                seg_off = (seg_off + 4) & 0xFFFFFFFF
        elif op == 0x60:  # DO_REBASE_ULEB_TIMES
            count, pos = _uleb(buf, pos)
            for _ in range(count):
                record()
                seg_off = (seg_off + 4) & 0xFFFFFFFF
        elif op == 0x70:  # DO_REBASE_ADD_ADDR_ULEB
            delta, pos = _uleb(buf, pos)
            record()
            seg_off = (seg_off + delta + 4) & 0xFFFFFFFF
        elif op == 0x80:  # DO_REBASE_ULEB_TIMES_SKIPPING_ULEB
            count, pos = _uleb(buf, pos)
            skip, pos = _uleb(buf, pos)
            for _ in range(count):
                record()
                seg_off = (seg_off + skip + 4) & 0xFFFFFFFF
        else:
            raise LoadError(f"unsupported rebase opcode 0x{byte:02x}")
    return out


def _parse_dyld_fixups(
    thin: bytes,
    segments: list[dict],
    dyld_info: tuple[int, ...] | None,
) -> tuple[list[dict], list[int]]:
    """Decode dyld rebase/bind opcode streams into fixup records."""
    if dyld_info is None or len(dyld_info) < 10:
        return [], []
    (
        rebase_off, rebase_size,
        bind_off, bind_size,
        weak_bind_off, weak_bind_size,
        lazy_bind_off, lazy_bind_size,
        _export_off, _export_size,
    ) = dyld_info[:10]
    binds: list[dict] = []
    for off, size, kind in (
        (bind_off, bind_size, "bind"),
        (lazy_bind_off, lazy_bind_size, "lazy"),
        (weak_bind_off, weak_bind_size, "weak"),
    ):
        if not size:
            continue
        if off + size > len(thin):
            raise LoadError(f"{kind} info stream out of bounds")
        binds.extend(_decode_bind_stream(thin[off : off + size], segments, kind))
    rebases: list[int] = []
    if rebase_size:
        if rebase_off + rebase_size > len(thin):
            raise LoadError("rebase info stream out of bounds")
        rebases = _decode_rebase_stream(
            thin[rebase_off : rebase_off + rebase_size], segments
        )
    return binds, rebases


def setup_process(
    image: LoadedImage,
    argv: tuple[str, ...] = ("gangstar4",),
    envp: tuple[str, ...] = (),
    *,
    stack_top: int = STACK_TOP,
    stack_size: int = STACK_SIZE,
) -> dict:
    """Map a guest stack and build the M1 argc/argv/envp entry state."""
    memory = image.memory
    base = stack_top - stack_size
    memory.map_region(base, stack_size, b"", PROT_READ | PROT_WRITE, "__STACK")
    sp = stack_top

    def push_bytes(raw: bytes) -> int:
        nonlocal sp
        sp = (sp - len(raw)) & ~3
        if sp < base:
            raise LoadError("guest stack overflow while placing arguments")
        memory.write_bytes(sp, raw)
        return sp

    argv_vas = [push_bytes(arg.encode("utf-8") + b"\x00") for arg in argv]
    envp_vas = [push_bytes(item.encode("utf-8") + b"\x00") for item in envp]

    def write_vector(values: list[int]) -> int:
        nonlocal sp
        sp = (sp - 4 * (len(values) + 1)) & ~7
        if sp < base:
            raise LoadError("guest stack overflow while placing pointer table")
        for index, value in enumerate(values):
            memory.write32(sp + 4 * index, value)
        memory.write32(sp + 4 * len(values), 0)
        return sp

    envp_va = write_vector(envp_vas)
    argv_va = write_vector(argv_vas)
    sp &= ~7
    return {
        "regs": {0: len(argv), 1: argv_va, 2: envp_va, 13: sp, 14: 0},
        "entry_va": image.entry_va,
        "entry_pc": image.entry_pc,
        "argv_va": argv_va,
        "envp_va": envp_va,
        "argv_strings": argv_vas,
        "envp_strings": envp_vas,
        "sp": sp,
    }
