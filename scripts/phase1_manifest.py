#!/usr/bin/env python3
"""Phase 1 read-only Mach-O manifest extractor (Quarkstar original tooling).

Parses a thin 32-bit ARM Mach-O executable and writes local-only JSON manifests
(segments/sections, load commands, dylibs, imports/exports, import stubs,
function starts, ObjC classes/categories/protocols/methods). The binary path and
output directory are caller-supplied; derived manifests belong under the
gitignored `local_inputs/manifests/` directory and must never be committed.

Only aggregate counts and the input file digest are printed to stdout.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
from pathlib import Path

MH_MAGIC = 0xFEEDFACE
MH_EXECUTE = 2
N_STAB = 0xE0
N_PEXT = 0x10
N_TYPE = 0x0E
N_EXT = 0x01
N_UNDF = 0x0
N_ABS = 0x2
N_SECT = 0xE
N_INDR = 0xA

LC_SEGMENT = 0x1
LC_SYMTAB = 0x2
LC_DYSYMTAB = 0xB
LC_LOAD_DYLIB = 0xC
LC_LOAD_WEAK_DYLIB = 0x80000018
LC_SEGMENT_64 = 0x19
LC_UUID = 0x1B
LC_CODE_SIGNATURE = 0x1D
LC_ENCRYPTION_INFO = 0x21
LC_VERSION_MIN_IPHONEOS = 0x25
LC_FUNCTION_STARTS = 0x26
LC_MAIN = 0x80000028
LC_DATA_IN_CODE = 0x29
LC_SOURCE_VERSION = 0x2A
LC_DYLD_INFO_ONLY = 0x80000022
LC_REEXPORT_DYLIB = 0x8000001F
LC_LOAD_UPWARD_DYLIB = 0x80000023

DYLIB_CMDS = {
    LC_LOAD_DYLIB,
    LC_LOAD_WEAK_DYLIB,
    LC_REEXPORT_DYLIB,
    LC_LOAD_UPWARD_DYLIB,
}

S_NON_LAZY_SYMBOL_POINTERS = 0x6
S_LAZY_SYMBOL_POINTERS = 0x7
S_SYMBOL_STUBS = 0x8
S_ATTR_PURE_INSTRUCTIONS = 0x80000000
S_ATTR_SOME_INSTRUCTIONS = 0x00000400


def align4(x: int) -> int:
    return (x + 3) & ~3


def u32(data: bytes, off: int) -> int:
    return struct.unpack_from("<I", data, off)[0]


def s32(data: bytes, off: int) -> int:
    return struct.unpack_from("<i", data, off)[0]


def cstr_bytes(data: bytes, off: int) -> str | None:
    if off is None or off < 0 or off >= len(data):
        return None
    end = data.find(b"\x00", off)
    if end < 0:
        return None
    raw = data[off:end]
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.decode("utf-8", "replace")


class MachO:
    def __init__(self, path: Path) -> None:
        self.path = path
        self.data = path.read_bytes()
        self.segments: list[dict] = []
        self.sections: list[dict] = []
        self.section_by_name: dict[tuple[str, str], dict] = {}
        if len(self.data) < 28:
            raise ValueError("file too small for Mach-O header")
        self.magic, self.cputype, self.cpusubtype, self.filetype, self.ncmds, self.sizeofcmds, self.flags = (
            struct.unpack_from("<7I", self.data, 0)
        )
        if self.magic != MH_MAGIC:
            raise ValueError(f"unsupported Mach-O magic 0x{self.magic:08x} (expected thin 32-bit)")
        self.header = {
            "magic": f"0x{self.magic:08x}",
            "cputype": self.cputype,
            "cpusubtype": self.cpusubtype,
            "filetype": self.filetype,
            "ncmds": self.ncmds,
            "sizeofcmds": self.sizeofcmds,
            "flags": f"0x{self.flags:08x}",
            "macho_file": "MH_EXECUTE" if self.filetype == MH_EXECUTE else str(self.filetype),
        }

    def va_to_off(self, va: int) -> int | None:
        for seg in self.segments:
            start = seg["vmaddr"]
            end = start + seg["filesize"]
            if start <= va < end:
                return seg["fileoff"] + (va - start)
        return None

    def u32_va(self, va: int | None) -> int | None:
        if va is None or va == 0:
            return None
        off = self.va_to_off(va)
        if off is None or off + 4 > len(self.data):
            return None
        return u32(self.data, off)

    def s32_va(self, va: int | None) -> int | None:
        if va is None or va == 0:
            return None
        off = self.va_to_off(va)
        if off is None or off + 4 > len(self.data):
            return None
        return s32(self.data, off)

    def cstr_va(self, va: int | None) -> str | None:
        if va is None or va == 0:
            return None
        off = self.va_to_off(va)
        if off is None:
            return None
        return cstr_bytes(self.data, off)

    def read_u32_array_va(self, va: int, count: int) -> list[int]:
        off = self.va_to_off(va)
        if off is None or off + count * 4 > len(self.data):
            return []
        return list(struct.unpack_from(f"<{count}I", self.data, off))

    def read_section_pointers(self, segname: str, sectname: str) -> list[int]:
        sec = self.section_by_name.get((segname, sectname))
        if not sec or sec["filesize"] < 4:
            return []
        off = sec["fileoff"]
        count = sec["filesize"] // 4
        return list(struct.unpack_from(f"<{count}I", self.data, off))

    # ---- load commands ------------------------------------------------
    def parse_load_commands(self) -> dict:
        cmds: list[dict] = []
        counts: dict[str, int] = {}
        dylibs: list[dict] = []
        symtab = None
        dysymtab = None
        dyld_info = None
        function_starts = None
        entry = None
        encryption = None
        version_min = None
        uuid = None
        code_signature = None
        data_in_code = None
        source_version = None
        off = 28
        for _ in range(self.ncmds):
            cmd, cmdsize = struct.unpack_from("<2I", self.data, off)
            key = f"0x{cmd:08x}"
            counts[key] = counts.get(key, 0) + 1
            entry_rec: dict = {"cmd": key, "cmdsize": cmdsize}
            if cmd == LC_SEGMENT:
                segname = self.data[off + 8 : off + 24].split(b"\x00", 1)[0].decode("ascii", "replace")
                (
                    vmaddr,
                    vmsize,
                    fileoff,
                    filesize,
                    maxprot,
                    initprot,
                    nsects,
                    seg_flags,
                ) = struct.unpack_from("<8I", self.data, off + 24)
                seg = {
                    "name": segname,
                    "vmaddr": vmaddr,
                    "vmsize": vmsize,
                    "fileoff": fileoff,
                    "filesize": filesize,
                    "maxprot": maxprot,
                    "initprot": initprot,
                    "flags": seg_flags,
                    "nsects": nsects,
                }
                self.segments.append(seg)
                so = off + 56
                for _s in range(nsects):
                    sectname = self.data[so : so + 16].split(b"\x00", 1)[0].decode("ascii", "replace")
                    ssegname = self.data[so + 16 : so + 32].split(b"\x00", 1)[0].decode("ascii", "replace")
                    (
                        addr,
                        size,
                        offset,
                        align,
                        reloff,
                        nreloc,
                        sflags,
                        reserved1,
                        reserved2,
                    ) = struct.unpack_from("<9I", self.data, so + 32)
                    sec = {
                        "sectname": sectname,
                        "segname": ssegname,
                        "addr": addr,
                        "size": size,
                        "offset": offset,
                        "align": align,
                        "reloff": reloff,
                        "nreloc": nreloc,
                        "flags": sflags,
                        "type": sflags & 0xFF,
                        "attributes": sflags & ~0xFF,
                        "reserved1": reserved1,
                        "reserved2": reserved2,
                        # Convenience aliases used by REA-inspired local reports.
                        "fileoff": offset,
                        "filesize": size,
                    }
                    self.sections.append(sec)
                    self.section_by_name[(ssegname, sectname)] = sec
                    so += 68
            elif cmd == LC_SYMTAB:
                symoff, nsyms, stroff, strsize = struct.unpack_from("<4I", self.data, off + 8)
                symtab = {"symoff": symoff, "nsyms": nsyms, "stroff": stroff, "strsize": strsize}
            elif cmd == LC_DYSYMTAB:
                vals = struct.unpack_from("<18I", self.data, off + 8)
                keys = [
                    "ilocalsym", "nlocalsym", "iextdefsym", "nextdefsym",
                    "iundefsym", "nundefsym", "tocoff", "ntoc", "modtaboff",
                    "nmodtab", "extrefsymoff", "nextrefsyms", "indirectsymoff",
                    "nindirectsyms", "extreloff", "nextrel", "locreloff", "nlocrel",
                ]
                dysymtab = dict(zip(keys, vals))
            elif cmd in DYLIB_CMDS:
                name_off, timestamp, current_version, compat_version = struct.unpack_from(
                    "<4I", self.data, off + 8
                )
                name = self.data[off + name_off : off + cmdsize].split(b"\x00", 1)[0].decode("utf-8", "replace")
                dylibs.append(
                    {
                        "command": key,
                        "name": name,
                        "timestamp": timestamp,
                        "current_version": current_version,
                        "compat_version": compat_version,
                        "weak": cmd == LC_LOAD_WEAK_DYLIB,
                    }
                )
            elif cmd == LC_DYLD_INFO_ONLY:
                (
                    rebase_off, rebase_size,
                    bind_off, bind_size,
                    weak_bind_off, weak_bind_size,
                    lazy_bind_off, lazy_bind_size,
                    export_off, export_size,
                ) = struct.unpack_from("<10I", self.data, off + 8)
                dyld_info = {
                    "rebase_off": rebase_off, "rebase_size": rebase_size,
                    "bind_off": bind_off, "bind_size": bind_size,
                    "weak_bind_off": weak_bind_off, "weak_bind_size": weak_bind_size,
                    "lazy_bind_off": lazy_bind_off, "lazy_bind_size": lazy_bind_size,
                    "export_off": export_off, "export_size": export_size,
                    "has_rebase": rebase_size > 0,
                    "has_bind": bind_size > 0,
                    "has_lazy_bind": lazy_bind_size > 0,
                    "has_export": export_size > 0,
                }
            elif cmd == LC_FUNCTION_STARTS:
                dataoff, datasize = struct.unpack_from("<2I", self.data, off + 8)
                function_starts = {"dataoff": dataoff, "datasize": datasize}
            elif cmd == LC_MAIN:
                entryoff, stacksize = struct.unpack_from("<2Q", self.data, off + 8)
                entry = {"entryoff": f"0x{entryoff:x}", "entryoff_int": entryoff, "stacksize": stacksize}
            elif cmd == LC_ENCRYPTION_INFO:
                cryptoff, cryptsize, cryptid = struct.unpack_from("<3I", self.data, off + 8)
                encryption = {
                    "cryptoff": cryptoff,
                    "cryptsize": cryptsize,
                    "cryptid": cryptid,
                }
            elif cmd == LC_VERSION_MIN_IPHONEOS:
                version, sdk = struct.unpack_from("<2I", self.data, off + 8)
                version_min = {"version": version, "sdk": sdk}
            elif cmd == LC_UUID:
                uuid = self.data[off + 8 : off + 24].hex()
            elif cmd == LC_CODE_SIGNATURE:
                dataoff, datasize = struct.unpack_from("<2I", self.data, off + 8)
                code_signature = {"dataoff": dataoff, "datasize": datasize}
            elif cmd == LC_DATA_IN_CODE:
                dataoff, datasize = struct.unpack_from("<2I", self.data, off + 8)
                data_in_code = {"dataoff": dataoff, "datasize": datasize}
            elif cmd == LC_SOURCE_VERSION:
                source_version = struct.unpack_from("<Q", self.data, off + 8)[0]
            cmds.append(entry_rec)
            off += cmdsize

        if entry is not None:
            # LC_MAIN entryoff is relative to __TEXT file offset (normally 0),
            # and __TEXT vmaddr maps to guest VA.
            text_segments = [s for s in self.segments if s["name"] == "__TEXT"]
            vm_base = text_segments[0]["vmaddr"] if text_segments else 0
            file_base = text_segments[0]["fileoff"] if text_segments else 0
            entry["entry_va"] = vm_base + (entry["entryoff_int"] - file_base)
            entry["entry_va_hex"] = f"0x{entry['entry_va']:x}"

        return {
            "load_command_counts": counts,
            "load_commands": cmds,
            "dylibs": dylibs,
            "symtab": symtab,
            "dysymtab": dysymtab,
            "dyld_info": dyld_info,
            "function_starts": function_starts,
            "entry": entry,
            "encryption": encryption,
            "version_min": version_min,
            "uuid": uuid,
            "code_signature": code_signature,
            "data_in_code": data_in_code,
            "source_version": source_version,
        }

    # ---- symbols / imports / stubs ------------------------------------
    def parse_symbols(self, symtab: dict) -> dict:
        symoff, nsyms, stroff, strsize = (
            symtab["symoff"], symtab["nsyms"], symtab["stroff"], symtab["strsize"]
        )
        strtab = self.data[stroff : stroff + strsize]
        symbols: list[dict] = []
        imports: list[dict] = []
        exports: list[dict] = []
        local: list[dict] = []
        for i in range(nsyms):
            off = symoff + i * 12
            n_strx, n_type, n_sect, n_desc, n_value = struct.unpack_from("<IBBHI", self.data, off)
            if n_strx < len(strtab):
                end = strtab.find(b"\x00", n_strx)
                if end < 0:
                    end = len(strtab)
                name = strtab[n_strx:end].decode("utf-8", "replace")
            else:
                name = ""
            if n_type & N_STAB:
                continue
            base_type = n_type & N_TYPE
            rec = {
                "index": i,
                "name": name,
                "type": n_type,
                "sect": n_sect,
                "desc": n_desc,
                "value": n_value,
            }
            symbols.append(rec)
            if base_type == N_UNDF:
                is_ext = bool(n_type & N_EXT)
                imports.append(
                    {
                        "name": name,
                        "library_ordinal": (n_desc >> 8) & 0xFF,
                        "desc_flags": n_desc & 0xFF,
                        "weak_import": (n_desc & 0x0040) != 0,
                        "external": is_ext,
                        "index": i,
                    }
                )
            elif n_type & N_EXT:
                exports.append(
                    {
                        "index": i,
                        "name": name,
                        "sect": n_sect,
                        "value": n_value,
                        "address": f"0x{n_value:x}" if n_value else None,
                        "thumb": n_desc & 0x1 if False else None,
                        "desc": n_desc,
                        "type": n_type,
                    }
                )
            elif n_type & N_EXT == 0:
                local.append(rec)
        return {
            "symbol_count": len(symbols),
            "import_count": len(imports),
            "export_count": len(exports),
            "local_count": len(local),
            "imports": sorted(imports, key=lambda r: (r["name"], r["index"])),
            "exports": sorted(exports, key=lambda r: (r["name"], r["value"])),
            "local_symbols": local,
        }

    # ---- dyld bind / rebase opcodes ---------------------------------
    @staticmethod
    def _uleb(buf: bytes, p: int) -> tuple[int, int]:
        result = 0
        shift = 0
        while True:
            if p >= len(buf):
                raise ValueError("truncated ULEB128")
            byte = buf[p]
            p += 1
            result |= (byte & 0x7F) << shift
            if not (byte & 0x80):
                return result, p
            shift += 7
            if shift > 63:
                raise ValueError("ULEB128 too long")

    @staticmethod
    def _sleb(buf: bytes, p: int) -> tuple[int, int]:
        result = 0
        shift = 0
        while True:
            if p >= len(buf):
                raise ValueError("truncated SLEB128")
            byte = buf[p]
            p += 1
            result |= (byte & 0x7F) << shift
            shift += 7
            if not (byte & 0x80):
                if shift < 64 and (byte & 0x40):
                    result |= -(1 << shift)
                return result, p
            if shift > 63:
                raise ValueError("SLEB128 too long")

    def _parse_bind_stream(self, off: int, size: int, kind: str) -> list[dict]:
        buf = self.data[off : off + size]
        p = 0
        ordinal = None
        symbol = None
        sym_flags = 0
        bind_type = 0
        addend = 0
        seg_idx = None
        seg_off = 0
        out: list[dict] = []
        if not buf:
            return out
        while p < len(buf):
            byte = buf[p]
            p += 1
            op = byte & 0xF0
            imm = byte & 0x0F
            if op == 0x00:  # DONE
                if kind != "lazy":
                    break
                continue
            elif op == 0x10:  # SET_DYLIB_ORDINAL_IMM
                ordinal = imm
            elif op == 0x20:  # SET_DYLIB_ORDINAL_ULEB
                ordinal, p = self._uleb(buf, p)
            elif op == 0x30:  # SET_DYLIB_SPECIAL_IMM
                ordinal = 0 if imm == 0 else (imm | 0xF0) - 0x100
            elif op == 0x40:  # SET_SYMBOL_TRAILING_FLAGS_IMM
                end = buf.find(b"\x00", p)
                if end < 0:
                    raise ValueError("unterminated bind symbol")
                sym_flags = imm
                symbol = buf[p:end].decode("utf-8", "replace")
                p = end + 1
            elif op == 0x50:  # SET_TYPE_IMM
                bind_type = imm
            elif op == 0x60:  # SET_ADDEND_SLEB
                addend, p = self._sleb(buf, p)
            elif op == 0x70:  # SET_SEGMENT_AND_OFFSET_ULEB
                seg_idx = imm
                seg_off, p = self._uleb(buf, p)
            elif op == 0x80:  # ADD_ADDR_ULEB
                delta, p = self._uleb(buf, p)
                seg_off = (seg_off + delta) & 0xFFFFFFFF
            elif op == 0x90:  # DO_BIND
                self._record_bind(out, kind, seg_idx, seg_off, symbol, sym_flags, ordinal, bind_type, addend)
                seg_off = (seg_off + 4) & 0xFFFFFFFF
            elif op == 0xA0:  # DO_BIND_ADD_ADDR_ULEB
                delta, p = self._uleb(buf, p)
                self._record_bind(out, kind, seg_idx, seg_off, symbol, sym_flags, ordinal, bind_type, addend)
                seg_off = (seg_off + delta + 4) & 0xFFFFFFFF
            elif op == 0xB0:  # DO_BIND_ADD_ADDR_IMM_SCALED
                self._record_bind(out, kind, seg_idx, seg_off, symbol, sym_flags, ordinal, bind_type, addend)
                seg_off = (seg_off + imm * 4 + 4) & 0xFFFFFFFF
            elif op == 0xC0:  # DO_BIND_ULEB_TIMES_SKIPPING_ULEB
                count, p = self._uleb(buf, p)
                skip, p = self._uleb(buf, p)
                for _ in range(count):
                    self._record_bind(out, kind, seg_idx, seg_off, symbol, sym_flags, ordinal, bind_type, addend)
                    seg_off = (seg_off + skip + 4) & 0xFFFFFFFF
            else:
                raise ValueError(f"unsupported bind opcode 0x{byte:02x} in {kind}")
        return out

    def _record_bind(
        self,
        out: list[dict],
        kind: str,
        seg_idx: int | None,
        seg_off: int,
        symbol: str | None,
        sym_flags: int,
        ordinal: int | None,
        bind_type: int,
        addend: int,
    ) -> None:
        if seg_idx is None or seg_idx >= len(self.segments) or symbol is None:
            raise ValueError("incomplete bind record")
        seg = self.segments[seg_idx]
        va = seg["vmaddr"] + seg_off
        out.append(
            {
                "address": f"0x{va:x}",
                "segment": seg["name"],
                "segment_offset": f"0x{seg_off:x}",
                "symbol": symbol,
                "symbol_flags": sym_flags,
                "dylib_ordinal": ordinal,
                "type": bind_type,
                "addend": addend,
                "kind": kind,
            }
        )

    def _parse_rebase_stream(self, off: int, size: int) -> list[dict]:
        buf = self.data[off : off + size]
        p = 0
        rebase_type = 0
        seg_idx = None
        seg_off = 0
        out: list[dict] = []

        def record(addr_off: int) -> None:
            if seg_idx is None or seg_idx >= len(self.segments):
                raise ValueError("rebase without segment")
            seg = self.segments[seg_idx]
            va = seg["vmaddr"] + addr_off
            out.append(
                {
                    "address": f"0x{va:x}",
                    "segment": seg["name"],
                    "segment_offset": f"0x{addr_off:x}",
                    "type": rebase_type,
                }
            )

        while p < len(buf):
            byte = buf[p]
            p += 1
            op = byte & 0xF0
            imm = byte & 0x0F
            if op == 0x00:  # DONE
                break
            elif op == 0x10:  # SET_TYPE_IMM
                rebase_type = imm
            elif op == 0x20:  # SET_SEGMENT_AND_OFFSET_ULEB
                seg_idx = imm
                seg_off, p = self._uleb(buf, p)
            elif op == 0x30:  # ADD_ADDR_ULEB
                delta, p = self._uleb(buf, p)
                seg_off = (seg_off + delta) & 0xFFFFFFFF
            elif op == 0x40:  # ADD_ADDR_IMM_SCALED
                seg_off = (seg_off + imm * 4) & 0xFFFFFFFF
            elif op == 0x50:  # DO_REBASE_IMM_TIMES
                for _ in range(imm):
                    record(seg_off)
                    seg_off = (seg_off + 4) & 0xFFFFFFFF
            elif op == 0x60:  # DO_REBASE_ULEB_TIMES
                count, p = self._uleb(buf, p)
                for _ in range(count):
                    record(seg_off)
                    seg_off = (seg_off + 4) & 0xFFFFFFFF
            elif op == 0x70:  # DO_REBASE_ADD_ADDR_ULEB
                delta, p = self._uleb(buf, p)
                record(seg_off)
                seg_off = (seg_off + delta + 4) & 0xFFFFFFFF
            elif op == 0x80:  # DO_REBASE_ULEB_TIMES_SKIPPING_ULEB
                count, p = self._uleb(buf, p)
                skip, p = self._uleb(buf, p)
                for _ in range(count):
                    record(seg_off)
                    seg_off = (seg_off + skip + 4) & 0xFFFFFFFF
            else:
                raise ValueError(f"unsupported rebase opcode 0x{byte:02x}")
        return out

    def parse_dyld_fixups(self, dyld_info: dict | None) -> dict:
        if not dyld_info:
            return {"binds": [], "rebases": []}
        binds = self._parse_bind_stream(
            dyld_info["bind_off"], dyld_info["bind_size"], "bind"
        )
        binds += self._parse_bind_stream(
            dyld_info["lazy_bind_off"], dyld_info["lazy_bind_size"], "lazy"
        )
        binds += self._parse_bind_stream(
            dyld_info["weak_bind_off"], dyld_info["weak_bind_size"], "weak"
        )
        rebases = self._parse_rebase_stream(
            dyld_info["rebase_off"], dyld_info["rebase_size"]
        )
        return {"binds": binds, "rebases": rebases}

    def parse_stubs(self, symbols_proc: dict, dysymtab: dict | None) -> dict:
        if not dysymtab:
            return {"stub_map": {}, "pointer_map": {}}
        indirect_off = dysymtab["indirectsymoff"]
        n_indirect = dysymtab["nindirectsyms"]
        indirect = []
        if indirect_off and n_indirect:
            indirect = list(
                struct.unpack_from(f"<{n_indirect}I", self.data, indirect_off)
            )
        # Map symbol index -> name using all parsed nlist entries.
        sym_names: dict[int, str] = {}
        symtab = None
        # Recover from imports/exports/local lists already parsed by index/name.
        for rec in symbols_proc["imports"] + symbols_proc["exports"] + symbols_proc["local_symbols"]:
            sym_names[rec["index"]] = rec["name"]
        for rec in symbols_proc.get("all_symbols", []):
            sym_names[rec["index"]] = rec["name"]

        def resolve(indirect_index: int) -> dict | None:
            if indirect_index >= len(indirect):
                return None
            sym_index = indirect[indirect_index]
            if sym_index & 0xC0000000:
                return None
            name = sym_names.get(sym_index)
            if name is None:
                return None
            return {"symbol": name, "symbol_index": sym_index}

        stub_map: dict[str, dict] = {}
        pointer_map: dict[str, dict] = {}
        for sec in self.sections:
            sec_type = sec["type"]
            if sec_type == S_SYMBOL_STUBS:
                stub_size = sec["reserved2"] or 16
                count = sec["size"] // stub_size
                base_index = sec["reserved1"]
                for i in range(count):
                    target = resolve(base_index + i)
                    if target:
                        va = sec["addr"] + i * stub_size
                        stub_map[f"0x{va:x}"] = target
            elif sec_type in (S_NON_LAZY_SYMBOL_POINTERS, S_LAZY_SYMBOL_POINTERS):
                count = sec["size"] // 4
                base_index = sec["reserved1"]
                for i in range(count):
                    target = resolve(base_index + i)
                    if target:
                        va = sec["addr"] + i * 4
                        pointer_map[f"0x{va:x}"] = {
                            **target,
                            "kind": "non_lazy" if sec_type == S_NON_LAZY_SYMBOL_POINTERS else "lazy",
                            "section": f"{sec['segname']},{sec['sectname']}",
                        }
        return {"stub_map": stub_map, "pointer_map": pointer_map}

    # ---- function starts ---------------------------------------------
    def parse_function_starts(self, info: dict | None, entry_va: int | None) -> list[int]:
        if not info:
            return []
        off = info["dataoff"]
        end = off + info["datasize"]
        if end > len(self.data):
            return []
        text = next((s for s in self.segments if s["name"] == "__TEXT"), None)
        base = text["vmaddr"] if text else 0
        result: list[int] = []
        cursor = off
        current = base
        while cursor < end:
            byte = self.data[cursor]
            cursor += 1
            if byte == 0:
                break
            value = byte & 0x7F
            shift = 7
            while byte & 0x80:
                if cursor >= end:
                    break
                byte = self.data[cursor]
                cursor += 1
                value |= (byte & 0x7F) << shift
                shift += 7
            if value == 0:
                break
            current += value
            result.append(current)
        return result

    # ---- ObjC metadata ------------------------------------------------
    def _pointer_list(self, va: int | None) -> list[int]:
        if va is None or va == 0:
            return []
        first = self.u32_va(va)
        if first is None:
            return []
        # protocol_list_t starts with count; method/class pointer arrays use a
        # sentinel/flag. Callers choose the right helper.
        return [first]

    def _method_list(self, va: int | None) -> list[dict]:
        if va is None or va == 0:
            return []
        flags = self.u32_va(va)
        count = self.u32_va(va + 4)
        if flags is None or count is None:
            return []
        entsize = flags & ~0x3
        if entsize < 12 or entsize > 64:
            return []
        if count > 20000:
            return []
        out: list[dict] = []
        for i in range(count):
            base = va + 8 + i * entsize
            sel_va = self.u32_va(base)
            types_va = self.u32_va(base + 4)
            imp = self.u32_va(base + 8)
            if sel_va is None:
                continue
            name = self.cstr_va(sel_va)
            types = self.cstr_va(types_va) if types_va else None
            out.append(
                {
                    "selector": name,
                    "types": types,
                    "imp": f"0x{imp:x}" if imp else None,
                }
            )
        return out

    def _property_list(self, va: int | None) -> list[dict]:
        if va is None or va == 0:
            return []
        flags = self.u32_va(va)
        count = self.u32_va(va + 4)
        if flags is None or count is None:
            return []
        entsize = flags & ~0x3
        if entsize < 8 or entsize > 64 or count > 10000:
            return []
        out = []
        for i in range(count):
            base = va + 8 + i * entsize
            name = self.cstr_va(self.u32_va(base))
            attrs = self.cstr_va(self.u32_va(base + 4))
            if name is not None:
                out.append({"name": name, "attributes": attrs})
        return out

    def _ivar_list(self, va: int | None) -> list[dict]:
        if va is None or va == 0:
            return []
        flags = self.u32_va(va)
        count = self.u32_va(va + 4)
        if flags is None or count is None:
            return []
        entsize = flags & ~0x3
        if entsize < 16 or entsize > 64 or count > 5000:
            return []
        out = []
        for i in range(count):
            base = va + 8 + i * entsize
            offset_ptr = self.u32_va(base)
            name = self.cstr_va(self.u32_va(base + 4))
            typ = self.cstr_va(self.u32_va(base + 8))
            size = self.u32_va(base + 16) if entsize >= 20 else None
            out.append(
                {
                    "name": name,
                    "type": typ,
                    "offset_ptr": f"0x{offset_ptr:x}" if offset_ptr else None,
                    "size": size,
                }
            )
        return out

    def _protocol_list_entries(self, va: int | None) -> list[int]:
        if va is None or va == 0:
            return []
        count = self.u32_va(va)
        if count is None or count > 2000:
            return []
        return self.read_u32_array_va(va + 4, min(count, 128))

    def _class_ro(self, class_va: int | None) -> dict | None:
        if class_va is None or class_va == 0:
            return None
        data_va = self.u32_va(class_va + 16)
        if data_va is None:
            return None
        flags = self.u32_va(data_va)
        instance_start = self.u32_va(data_va + 4)
        instance_size = self.u32_va(data_va + 8)
        name_va = self.u32_va(data_va + 16)
        methods_va = self.u32_va(data_va + 20)
        protocols_va = self.u32_va(data_va + 24)
        ivars_va = self.u32_va(data_va + 28)
        properties_va = self.u32_va(data_va + 36)
        name = self.cstr_va(name_va)
        if name is None:
            return None
        return {
            "ro_va": f"0x{data_va:x}",
            "flags": flags,
            "instance_start": instance_start,
            "instance_size": instance_size,
            "name": name,
            "methods": self._method_list(methods_va),
            "protocol_vas": self._protocol_list_entries(protocols_va),
            "ivars": self._ivar_list(ivars_va),
            "properties": self._property_list(properties_va),
        }

    def parse_objc(self, bound_symbols: dict[int, str] | None = None) -> dict:
        bound_symbols = bound_symbols or {}

        def bound_objc_name(addr: int) -> str | None:
            sym = bound_symbols.get(addr)
            if not sym:
                return None
            for prefix in ("_OBJC_CLASS_$_", "_OBJC_METACLASS_$_"):
                if sym.startswith(prefix):
                    return sym[len(prefix) :]
            return sym

        classes_va_ptrs = self.read_section_pointers("__DATA", "__objc_classlist")
        nlcls = self.read_section_pointers("__DATA", "__objc_nlclslist")
        cats = self.read_section_pointers("__DATA", "__objc_catlist")
        protos = self.read_section_pointers("__DATA", "__objc_protolist")
        selrefs = self.read_section_pointers("__DATA", "__objc_selrefs")
        classrefs = self.read_section_pointers("__DATA", "__objc_classrefs")
        superrefs = self.read_section_pointers("__DATA", "__objc_superrefs")
        classrefs_sec = self.section_by_name.get(("__DATA", "__objc_classrefs"))
        superrefs_sec = self.section_by_name.get(("__DATA", "__objc_superrefs"))

        class_by_va: dict[int, dict] = {}
        class_records: list[dict] = []
        for class_va in classes_va_ptrs:
            if class_va == 0:
                continue
            ro = self._class_ro(class_va)
            if ro is None:
                class_records.append({"address": f"0x{class_va:x}", "name": None, "parse_error": "no class_ro"})
                continue
            isa_va = self.u32_va(class_va)
            super_va = self.u32_va(class_va + 4)
            meta_ro = self._class_ro(isa_va)
            rec = {
                "address": f"0x{class_va:x}",
                "name": ro["name"],
                "isa": f"0x{isa_va:x}" if isa_va else None,
                "superclass_va": f"0x{super_va:x}" if super_va else None,
                "flags": ro["flags"],
                "instance_start": ro["instance_start"],
                "instance_size": ro["instance_size"],
                "ro_va": ro["ro_va"],
                "methods": ro["methods"],
                "class_methods": meta_ro["methods"] if meta_ro else [],
                "protocol_vas": [f"0x{v:x}" for v in ro["protocol_vas"]],
                "ivars": ro["ivars"],
                "properties": ro["properties"],
            }
            class_by_va[class_va] = rec
            class_records.append(rec)

        # Second pass: resolve superclass names (including exported host classes).
        for rec in class_records:
            super_va_s = rec.get("superclass_va")
            if super_va_s:
                super_va = int(super_va_s, 16)
                sup = class_by_va.get(super_va)
                if sup:
                    rec["superclass_name"] = sup["name"]
                else:
                    ro = self._class_ro(super_va)
                    rec["superclass_name"] = ro["name"] if ro else None
            else:
                class_va = int(rec["address"], 16)
                rec["superclass_name"] = bound_objc_name(class_va + 4)

        category_records: list[dict] = []
        for cat_va in cats:
            if cat_va == 0:
                continue
            name = self.cstr_va(self.u32_va(cat_va))
            cls_va = self.u32_va(cat_va + 4)
            cls_name = bound_objc_name(cat_va + 4)
            if cls_name is None and cls_va:
                ro = self._class_ro(cls_va)
                cls_name = ro["name"] if ro else None
                if cls_name is None:
                    cls_ref = self.u32_va(cls_va)
                    if cls_ref:
                        ro2 = self._class_ro(cls_ref)
                        cls_name = ro2["name"] if ro2 else None
            inst_methods = self._method_list(self.u32_va(cat_va + 8))
            cls_methods = self._method_list(self.u32_va(cat_va + 12))
            proto_vas = self._protocol_list_entries(self.u32_va(cat_va + 16))
            props = self._property_list(self.u32_va(cat_va + 20))
            category_records.append(
                {
                    "address": f"0x{cat_va:x}",
                    "name": name,
                    "class_va": f"0x{cls_va:x}" if cls_va else None,
                    "class_name": cls_name,
                    "instance_methods": inst_methods,
                    "class_methods": cls_methods,
                    "protocol_vas": [f"0x{v:x}" for v in proto_vas],
                    "properties": props,
                }
            )

        protocol_records: list[dict] = []
        seen_proto_vas: set[int] = set()

        def parse_protocol(proto_va: int) -> None:
            if proto_va in seen_proto_vas:
                return
            seen_proto_vas.add(proto_va)
            # Old runtime protocol_t: isa, name, protocols, inst methods,
            # class methods, optional inst, optional class, properties, size.
            name = self.cstr_va(self.u32_va(proto_va + 4))
            if name is None:
                return
            protocol_records.append(
                {
                    "address": f"0x{proto_va:x}",
                    "name": name,
                    "protocols": [f"0x{v:x}" for v in self._protocol_list_entries(self.u32_va(proto_va + 8))],
                    "instance_methods": self._method_list(self.u32_va(proto_va + 12)),
                    "class_methods": self._method_list(self.u32_va(proto_va + 16)),
                    "optional_instance_methods": self._method_list(self.u32_va(proto_va + 20)),
                    "optional_class_methods": self._method_list(self.u32_va(proto_va + 24)),
                    "properties": self._property_list(self.u32_va(proto_va + 28)),
                }
            )

        for proto_va in protos:
            if proto_va:
                parse_protocol(proto_va)
        # Include protocols referenced but not in the top-level protolist.
        for rec in class_records:
            for pva_s in rec.get("protocol_vas", []):
                parse_protocol(int(pva_s, 16))
        for crec in category_records:
            for pva_s in crec.get("protocol_vas", []):
                parse_protocol(int(pva_s, 16))

        selector_records = []
        for sel_va in selrefs:
            if sel_va:
                selector_records.append({"ref": self.cstr_va(sel_va)})
        classref_names = []
        for idx, class_va in enumerate(classrefs):
            slot_va = (classrefs_sec["addr"] + idx * 4) if classrefs_sec else None
            if not class_va:
                classref_names.append(
                    bound_objc_name(slot_va) if slot_va is not None else None
                )
                continue
            ro = self._class_ro(class_va)
            classref_names.append(ro["name"] if ro else None)
        superref_names = []
        for idx, class_va in enumerate(superrefs):
            slot_va = (superrefs_sec["addr"] + idx * 4) if superrefs_sec else None
            if not class_va:
                superref_names.append(
                    bound_objc_name(slot_va) if slot_va is not None else None
                )
                continue
            ro = self._class_ro(class_va)
            superref_names.append(ro["name"] if ro else None)

        instance_methods = sum(len(c["methods"]) for c in class_records if "methods" in c)
        class_methods = sum(len(c["class_methods"]) for c in class_records if "class_methods" in c)
        category_methods = sum(
            len(c["instance_methods"]) + len(c["class_methods"]) for c in category_records
        )
        protocol_methods = sum(
            len(p["instance_methods"])
            + len(p["class_methods"])
            + len(p["optional_instance_methods"])
            + len(p["optional_class_methods"])
            for p in protocol_records
        )

        return {
            "counts": {
                "objc_classlist_ptrs": len(classes_va_ptrs),
                "classes_parsed": sum(1 for c in class_records if c.get("name")),
                "classes_unparsed": sum(1 for c in class_records if not c.get("name")),
                "nlclslist_ptrs": len(nlcls),
                "catlist_ptrs": len(cats),
                "categories_parsed": len(category_records),
                "categories_with_class": sum(1 for c in category_records if c.get("class_name")),
                "superclasses_named": sum(1 for c in class_records if c.get("superclass_name")),
                "protolist_ptrs": len(protos),
                "protocols_parsed": len(protocol_records),
                "selrefs_ptrs": len(selrefs),
                "selrefs_named": sum(1 for s in selector_records if s["ref"]),
                "classrefs_ptrs": len(classrefs),
                "classrefs_named": sum(1 for n in classref_names if n),
                "superrefs_ptrs": len(superrefs),
                "superrefs_named": sum(1 for n in superref_names if n),
                "class_instance_methods": instance_methods,
                "class_class_methods": class_methods,
                "category_methods": category_methods,
                "protocol_methods": protocol_methods,
                "ivars": sum(len(c["ivars"]) for c in class_records if "ivars" in c),
                "properties": sum(len(c["properties"]) for c in class_records if "properties" in c),
            },
            "classes": class_records,
            "categories": category_records,
            "protocols": protocol_records,
            "selectors": selector_records,
            "classrefs": classref_names,
            "superrefs": superref_names,
        }


def build_manifest(binary: Path, out_dir: Path) -> dict:
    macho = MachO(binary)
    lc = macho.parse_load_commands()
    symtab = lc.get("symtab")
    if not symtab:
        raise ValueError("LC_SYMTAB not found")
    symbols = macho.parse_symbols(symtab)
    # Add all symbol names for indirect-symbol resolution.
    symbols_all = {"all_symbols": []}
    # Reuse nlist parse output by resolving names through imports/exports/local.
    for rec in symbols["imports"] + symbols["exports"] + symbols["local_symbols"]:
        symbols_all["all_symbols"].append({"index": rec["index"], "name": rec["name"]})
    # Need local symbol names too.
    symbols["all_symbols"] = symbols_all["all_symbols"]
    stubs = macho.parse_stubs(symbols, lc.get("dysymtab"))
    fixups = macho.parse_dyld_fixups(lc.get("dyld_info"))
    bound_symbols = {
        int(b["address"], 16): b["symbol"] for b in fixups["binds"]
    }
    entry_va = lc["entry"]["entry_va"] if lc.get("entry") else None
    func_starts = macho.parse_function_starts(lc.get("function_starts"), entry_va)
    objc = macho.parse_objc(bound_symbols)

    code_sections = [
        {
            "name": f"{s['segname']},{s['sectname']}",
            "addr": f"0x{s['addr']:x}",
            "size": s["size"],
            "fileoff": s["offset"],
            "flags": f"0x{s['flags']:x}",
        }
        for s in macho.sections
        if (s["type"] == 0 and (s["attributes"] & S_ATTR_PURE_INSTRUCTIONS) != 0)
        or (s["type"] == S_SYMBOL_STUBS)
    ]
    for sec in code_sections:
        off = sec["fileoff"]
        size = sec["size"]
        sec["sha256"] = hashlib.sha256(macho.data[off : off + size]).hexdigest()

    digest = hashlib.sha256(macho.data).hexdigest()
    fingerprint_basis = "\n".join(
        f"{s['name']}:{s['addr']}:{s['size']}:{s['sha256']}" for s in code_sections
    )
    manifest = {
        "input_file": str(binary),
        "size": len(macho.data),
        "sha256": digest,
        "code_section_fingerprint_sha256": hashlib.sha256(
            fingerprint_basis.encode("utf-8")
        ).hexdigest(),
        "header": macho.header,
        "load_command_counts": lc["load_command_counts"],
        "load_commands": lc["load_commands"],
        "dylibs": lc["dylibs"],
        "dylib_count": len(lc["dylibs"]),
        "segments": macho.segments,
        "sections": macho.sections,
        "code_sections": code_sections,
        "entry": lc["entry"],
        "encryption": lc["encryption"],
        "version_min": lc["version_min"],
        "uuid": lc["uuid"],
        "dyld_info": lc["dyld_info"],
        "function_starts": lc["function_starts"],
        "function_start_count": len(func_starts),
        "code_signature": lc["code_signature"],
        "data_in_code": lc["data_in_code"],
        "source_version": lc["source_version"],
        "symtab": symtab,
        "dysymtab": lc["dysymtab"],
        "symbol_counts": {
            "raw_symtab_entries": symtab["nsyms"],
            "non_stab_symbols": symbols["symbol_count"],
            "stabs": symtab["nsyms"] - symbols["symbol_count"],
            "imports": symbols["import_count"],
            "exports": symbols["export_count"],
            "locals": symbols["local_count"],
        },
        "stub_count": len(stubs["stub_map"]),
        "pointer_slot_count": len(stubs["pointer_map"]),
        "bind_count": len(fixups["binds"]),
        "bind_counts_by_kind": {
            kind: sum(1 for b in fixups["binds"] if b["kind"] == kind)
            for kind in ("bind", "lazy", "weak")
        },
        "rebase_count": len(fixups["rebases"]),
        "objc_counts": objc["counts"],
    }

    out_dir.mkdir(parents=True, exist_ok=True)

    def dump(name: str, payload: object) -> None:
        (out_dir / name).write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")

    dump("macho_manifest.json", manifest)
    dump("segments.json", macho.segments)
    dump("sections.json", macho.sections)
    dump("dylibs.json", lc["dylibs"])
    dump("imports.json", symbols["imports"])
    dump("exports.json", symbols["exports"])
    dump("local_symbols.json", symbols["local_symbols"])
    dump("stubs.json", stubs)
    dump("bindings.json", fixups["binds"])
    dump("rebases.json", fixups["rebases"])
    dump("functions.json", [f"0x{va:x}" for va in func_starts])
    dump("objc_manifest.json", objc)
    return manifest


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", required=True, help="local thin ARMv7 Mach-O path (ignored/local)")
    parser.add_argument(
        "--out-dir",
        default="local_inputs/manifests",
        help="local manifest output directory (default: ignored local_inputs/manifests)",
    )
    args = parser.parse_args()
    binary = Path(args.binary).resolve()
    out_dir = Path(args.out_dir).resolve()
    manifest = build_manifest(binary, out_dir)
    print(
        json.dumps(
            {
                "sha256": manifest["sha256"],
                "code_section_fingerprint_sha256": manifest.get(
                    "code_section_fingerprint_sha256"
                ),
                "size": manifest["size"],
                "entry": manifest["entry"],
                "dylib_count": manifest["dylib_count"],
                "symbol_counts": manifest["symbol_counts"],
                "function_start_count": manifest["function_start_count"],
                "stub_count": manifest["stub_count"],
                "pointer_slot_count": manifest["pointer_slot_count"],
                "bind_count": manifest.get("bind_count"),
                "bind_counts_by_kind": manifest.get("bind_counts_by_kind"),
                "rebase_count": manifest.get("rebase_count"),
                "objc_counts": manifest["objc_counts"],
                "output_dir": str(out_dir),
            },
            indent=2,
        )
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
