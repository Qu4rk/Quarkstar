"""Dynamic guest execution engine for the Phase 4 reference runtime.

Unlike ``lifter.interpret.run`` (which executes a pre-decoded flat instruction
list), this engine fetches and decodes Thumb instructions on demand from the
guest address space, follows local call/return flow, and dispatches Mach-O
import stubs to host shims. It is the reference-runtime path used for M1
real-binary ``main`` bring-up.
"""

from __future__ import annotations

from dataclasses import dataclass, field

from lifter import interpret, thumb
from runtime import audio, compiler_rt, cxx, darwin, foundation, gles, libc, libm, loader, objc, uikit

HEAP_BASE = 0x60000000
HEAP_SIZE = 0x0F000000
HEAP_GROW_BASE = 0x80000000
HEAP_GROW_CHUNK = 0x04000000
HEAP_GROW_LIMIT = 0xF0000000
DATA_CELL_SIZE = 512

# Imported CoreFoundation/Security data symbols are pointers to constant
# CFStringRef values.  Bind cells hold the CFString object pointer.
_CONSTANT_SYMBOL_STRINGS = {
    "_kCFBundleVersionKey": "CFBundleVersion",
    "_kSecClass": "class",
    "_kSecClassGenericPassword": "genp",
    "_kSecAttrAccessGroup": "agrp",
    "_kSecAttrAccount": "acct",
    "_kSecAttrDescription": "desc",
    "_kSecAttrGeneric": "gena",
    "_kSecAttrLabel": "labl",
    "_kSecAttrService": "svce",
    "_kSecValueData": "v_Data",
    "_kSecReturnAttributes": "r_Attributes",
    "_kSecReturnData": "r_Data",
    "_kSecMatchLimit": "m_Limit",
    "_kSecMatchLimitOne": "m_LimitOne",
}


class ExecutionError(RuntimeError):
    """Base error for guest execution failures."""


class ImportNotImplemented(ExecutionError):
    def __init__(self, symbol: str, callsite: int | None) -> None:
        self.symbol = symbol
        self.callsite = callsite
        where = f" at 0x{callsite:08x}" if callsite is not None else ""
        super().__init__(f"unimplemented guest import {symbol!r}{where}")


class UnsupportedExecution(ExecutionError):
    def __init__(self, pc: int, detail: str) -> None:
        self.pc = pc
        self.detail = detail
        super().__init__(f"unsupported guest execution at 0x{pc:08x}: {detail}")


@dataclass
class ExecutionResult:
    reason: str
    steps: int
    pc: int
    imports: list[str] = field(default_factory=list)
    watched: set[int] = field(default_factory=set)
    cpu: interpret.QsCpu | None = None


class GuestExecutor:
    """Fetch/decode/execute guest Thumb code with host import shims.

    Shims have signature ``(exe, cpu, memory) -> int | dict | None``. An int
    return value is placed in r0; a dict may update any registers; ``None``
    leaves registers unchanged. Returning from a shim goes to the guest LR.
    """

    def __init__(
        self,
        image: loader.LoadedImage,
        shims: dict | None = None,
        *,
        heap_base: int = HEAP_BASE,
        heap_size: int = HEAP_SIZE,
        use_default_shims: bool = True,
    ) -> None:
        self.image = image
        self.memory = image.memory
        self.cpu = interpret.QsCpu()
        self.heap_base = heap_base
        self.heap_size = heap_size
        self.heap_next = heap_base
        self._alloc_size: dict[int, int] = {}
        self._free_bins: dict[int, list[tuple[int, int]]] = {}
        self._heap_grow_next = HEAP_GROW_BASE
        self.entry_pc = image.entry_pc
        self.steps = 0
        self.imports: list[str] = []
        self.itstate = 0
        self._icache: dict[int, dict] = {}
        self.call_log: list[tuple[int, int, int]] | None = None
        self.watch: set[int] = set()
        self.watched: set[int] = set()
        self.callsites: list[int] = []

        if not any(r.name == "__QSHEAP" for r in self.memory.regions):
            self.memory.map_region(
                heap_base,
                heap_size,
                b"",
                loader.PROT_READ | loader.PROT_WRITE,
                "__QSHEAP",
            )
        self.shims: dict = {}
        if use_default_shims:
            self.shims.update(self._default_shims())
            self.shims.update(libc.libc_shims())
            self.shims.update(cxx.cxx_shims())
            self.shims.update(compiler_rt.shims())
            self.shims.update(libm.libm_shims())
        self._symbol_to_stub: dict[str, int] = {}
        for va, symbol in image.stub_symbols.items():
            self._symbol_to_stub.setdefault(symbol, va)
        self._bound_cells: dict[str, int] = {}
        self.environment: dict[bytes, int] = {}
        self.setjmp_envs: dict[int, dict] = {}
        self.cwd = b"/"
        self.objc = objc.ObjcRuntime(self)
        self.foundation = foundation.FoundationRuntime(self)
        self.darwin = darwin.DarwinRuntime(self)
        self.uikit = uikit.UIKitRuntime(self)
        self.gles = gles.GLESRuntime(self)
        self.audio = audio.AudioRuntime(self)
        if use_default_shims:
            self.shims.update(self.darwin.shims())
            self.shims.update(self.gles.shims())
            self.shims.update(self.audio.shims())
        if use_default_shims:
            self.shims.update(self.objc.shims())
            self.shims.update(self.foundation.shims())
            self.shims.update(self.uikit.shims())
        if shims:
            self.shims.update(shims)

    # ---- memory / binding helpers ------------------------------------

    def _heap_tables(self):
        sizes = getattr(self, "_alloc_size", None)
        if sizes is None:
            sizes = {}
            self._alloc_size = sizes
        bins = getattr(self, "_free_bins", None)
        if bins is None:
            bins = {}
            self._free_bins = bins
        return sizes, bins

    @staticmethod
    def _free_add(bins, addr: int, size: int) -> None:
        cls = max(1, int(size).bit_length())
        bins.setdefault(cls, []).append((addr, size))

    def _grow_heap(self, size: int, align: int) -> int | None:
        chunk = HEAP_GROW_CHUNK
        if size + align > chunk:
            chunk = (size + align + 0xFFFFF) & ~0xFFFFF
        base = getattr(self, "_heap_grow_next", HEAP_GROW_BASE)
        prot = self.memory._prot
        while base + chunk <= HEAP_GROW_LIMIT:
            first = base >> 12
            last = (base + chunk - 1) >> 12
            if all(page not in prot for page in range(first, last + 1)):
                self.memory.map_region(
                    base,
                    chunk,
                    b"",
                    loader.PROT_READ | loader.PROT_WRITE,
                    f"__QSHEAP_GROW_{base:08x}",
                )
                self.heap_base = base
                self.heap_size = chunk
                self.heap_next = (base + align - 1) & ~(align - 1)
                self._heap_grow_next = base + chunk
                return self.heap_next
            base += chunk
        return None

    def alloc(self, size: int, align: int = 8) -> int:
        size = max(0, int(size))
        align = max(1, int(align))
        if size == 0:
            self.heap_next = (self.heap_next + align - 1) & ~(align - 1)
            return self.heap_next
        sizes, bins = self._heap_tables()
        cls = max(1, size.bit_length())
        for key in range(cls, 48):
            bucket = bins.get(key)
            if not bucket:
                continue
            for index in range(len(bucket) - 1, -1, -1):
                baddr, bsize = bucket[index]
                if bsize < size or (baddr & (align - 1)) != 0:
                    continue
                bucket.pop(index)
                if bsize >= size + 32:
                    used = (size + 7) & ~7
                    if bsize - used >= 32:
                        self._free_add(bins, baddr + used, bsize - used)
                        sizes[baddr] = used
                        return baddr
                sizes[baddr] = bsize
                return baddr
        addr = (self.heap_next + align - 1) & ~(align - 1)
        limit = self.heap_base + self.heap_size
        if addr + size > limit:
            grown = self._grow_heap(size, align)
            if grown is None:
                raise ExecutionError("guest heap exhausted")
            sizes[grown] = size
            return grown
        self.heap_next = addr + size
        sizes[addr] = size
        return addr

    def free(self, addr: int) -> None:
        addr = int(addr) & 0xFFFFFFFF
        if not addr:
            return
        sizes, bins = self._heap_tables()
        size = sizes.pop(addr, None)
        if size is None:
            # Block predates allocator tracking (older snapshot) or was never
            # allocated through the guest heap; leave it in place.
            return
        self._free_add(bins, addr, size)

    def _symbol_cell(self, symbol: str) -> int:
        if symbol in self._bound_cells:
            return self._bound_cells[symbol]
        # Data symbols include empty std::string storage, cout/cerr and other
        # runtime globals; leave room for inline construction/field access.
        if symbol == "__DefaultRuneLocale":
            cell = self._make_rune_locale()
            self._bound_cells[symbol] = cell
            return cell
        if symbol == "_CGAffineTransformIdentity":
            cell = self.alloc(24, 16)
            import struct as _struct
            self.memory.write_bytes(cell, _struct.pack("<ffffff", 1.0, 0.0, 0.0, 1.0, 0.0, 0.0))
            self._bound_cells[symbol] = cell
            return cell
        cell = self.alloc(DATA_CELL_SIZE, 16)
        self._bound_cells[symbol] = cell
        if "_S_empty_rep_storage" in symbol:
            # Static empty COW string rep: length 0, capacity 0, refcount -1
            # (leaked), so dispose paths never free the shared static cell.
            self.memory.write32(cell + 8, 0xFFFFFFFF)
        if symbol.startswith("__ZTTSt"):
            # VTT arrays hold construction-vtable pointers; give guest-inlined
            # destructor code readable negative-offset headers to follow.
            vt = (self._fake_vtable_ptr() - 12) & 0xFFFFFFFF
            for off in range(0, DATA_CELL_SIZE, 4):
                self.memory.write32((cell + off) & 0xFFFFFFFF, (vt + 12) & 0xFFFFFFFF)
        if symbol == "___stack_chk_guard":
            self.memory.write32(cell, 0xA5A5A5A5)
        constant = _CONSTANT_SYMBOL_STRINGS.get(symbol)
        if constant is not None:
            self.memory.write32(cell, self.objc.make_nsstring(constant))
        return cell

    def _fake_vtable_ptr(self) -> int:
        ptr = getattr(self, "_fake_vtable_addr", None)
        if ptr is None:
            # 12 readable zero bytes precede the address point (negative offsets).
            ptr = self.alloc(32, 8) + 12
            self._fake_vtable_addr = ptr
        return ptr

    def _make_rune_locale(self) -> int:
        """Allocate a guest ``_DefaultRuneLocale``-shaped ctype table.

        The guest's ctype macros dereference ``__DefaultRuneLocale`` and read
        ``__runetype[c]`` at byte offset ``0x34`` (the compiler loads the
        ``_CTYPE_*`` mask bytes from there).  We mirror Darwin's 32-bit ctype
        masks for ASCII so guest ``isdigit``/``isalpha``/... loops terminate.
        """
        cell = self.alloc(0x440, 16)
        A, C, D, G, L, P, S, U = 0x100, 0x200, 0x400, 0x800, 0x1000, 0x2000, 0x4000, 0x8000
        X, B, R = 0x10000, 0x20000, 0x40000
        for c in range(256):
            if c >= 0x80:
                mask = 0
            elif c < 0x20 or c == 0x7F:
                mask = C
                if c in (9, 10, 11, 12, 13):
                    mask |= S
                if c == 9:
                    mask |= B
            elif c == 0x20:
                mask = S | B | R
            elif 0x30 <= c <= 0x39:
                mask = D | X | G | R
            elif 0x41 <= c <= 0x5A:
                mask = A | U | G | R
                if c <= 0x46:
                    mask |= X
            elif 0x61 <= c <= 0x7A:
                mask = A | L | G | R
                if c <= 0x66:
                    mask |= X
            else:
                mask = P | G | R
            self.memory.write32(cell + 0x34 + 4 * c, mask)
        return cell

    def apply_bindings(self) -> None:
        """Apply dyld bind fixups needed by the guest code.

        We load at the preferred vmaddr (slide 0), so rebases are no-ops.
        Non-lazy function binds point at the matching guest import stub (which
        the executor intercepts); data-symbol binds get a small writable guest
        cell. Lazy pointer slots are pointed at their stub when available.
        """
        for bind in self.image.binds:
            symbol = bind.get("symbol", "")
            addr = bind.get("address")
            if addr is None or not symbol:
                continue
            stub = self._symbol_to_stub.get(symbol)
            objc_value = self.objc.resolve_symbol(symbol)
            if bind.get("kind") == "lazy":
                value = stub if stub is not None else 0
            elif objc_value is not None:
                value = objc_value
            elif symbol in self.image.exports:
                value = self.image.exports[symbol] & ~1
            elif stub is not None:
                value = stub
            else:
                value = self._symbol_cell(symbol)
            self.memory.write32(addr, value + (bind.get("addend") or 0))
        # Rebases are applied against slide 0; read/write round-trip is a no-op.
        for addr in self.image.rebases:
            value = self.memory.read32(addr)
            self.memory.write32(addr, value)

    def setup_process(
        self,
        argv: tuple[str, ...] = ("gangstar4",),
        envp: tuple[str, ...] = (),
        *,
        entry_pc: int | None = None,
    ) -> dict:
        """Map the guest stack, install M1 regs, and apply bind fixups."""
        state = loader.setup_process(self.image, argv=argv, envp=envp)
        for reg, value in state["regs"].items():
            self.cpu.r[reg] = value & 0xFFFFFFFF
        self.environment = {}
        for raw, addr in zip(envp, state.get("envp_strings", [])):
            if b"=" in raw.encode("utf-8"):
                name, _ = raw.encode("utf-8").split(b"=", 1)
                self.environment[name] = addr
        self.apply_bindings()
        self.entry_pc = self.image.entry_pc if entry_pc is None else (entry_pc & ~1)
        self.cpu.r[15] = self.entry_pc
        return state

    # ---- default Darwin / C++ runtime shims ---------------------------

    def _default_shims(self) -> dict:
        def memset(_exe, cpu, mem):
            addr, value, count = cpu.r[0], cpu.r[1] & 0xFF, cpu.r[2]
            for i in range(count):
                mem.write8((addr + i) & 0xFFFFFFFF, value)
            return addr

        def memcpy(_exe, cpu, mem):
            dst, src, count = cpu.r[0], cpu.r[1], cpu.r[2]
            data = mem.read_bytes(src, count)
            mem.write_bytes(dst, data)
            return dst

        def memmove(_exe, cpu, mem):
            dst, src, count = cpu.r[0], cpu.r[1], cpu.r[2]
            data = mem.read_bytes(src, count)
            mem.write_bytes(dst, data)
            return dst

        def getpid(_exe, _cpu, _mem):
            return 0x1234

        def syscall_stub(_exe, _cpu, _mem):
            return 0

        def sysctl_stub(_exe, _cpu, _mem):
            return 0

        def sjlj_noop(_exe, _cpu, _mem):
            return 0

        def setjmp_(_exe, cpu, _mem):
            env = cpu.r[0] & 0xFFFFFFFF
            stores = _exe.setjmp_envs
            stores[env] = {
                "regs": list(cpu.r),
                "n": cpu.n, "z": cpu.z, "c": cpu.c, "v": cpu.v,
                "vfp": bytes(cpu.vfp),
                "pc": cpu.r[14] & ~1,
            }
            return 0

        def longjmp_(_exe, cpu, _mem):
            env = cpu.r[0] & 0xFFFFFFFF
            value = cpu.r[1] & 0xFFFFFFFF
            if value == 0:
                value = 1
            snapshot = _exe.setjmp_envs.get(env)
            if snapshot is None:
                raise ExecutionError(f"longjmp to unknown jmp_buf 0x{env:08x}")
            regs = snapshot["regs"]
            out = {reg: regs[reg] for reg in (4, 5, 6, 7, 8, 9, 10, 11, 13, 14)}
            out[0] = value
            out["pc"] = snapshot["pc"]
            cpu.n = snapshot["n"]
            cpu.z = snapshot["z"]
            cpu.c = snapshot["c"]
            cpu.v = snapshot["v"]
            cpu.vfp[:] = snapshot["vfp"]
            return out

        def operator_new(exe, cpu, _mem):
            return exe.alloc(cpu.r[0], 8)

        def operator_delete(exe, cpu, _mem):
            exe.free(cpu.r[0])
            return None

        def stack_chk_fail(_exe, _cpu, _mem):
            raise ExecutionError("___stack_chk_fail reached")

        return {
            "_memset": memset,
            "_memcpy": memcpy,
            "_memmove": memmove,
            "_getpid": getpid,
            "_syscall": syscall_stub,
            "_sysctl": sysctl_stub,
            "__Unwind_SjLj_Register": sjlj_noop,
            "__Unwind_SjLj_Unregister": sjlj_noop,
            "_setjmp": setjmp_,
            "__setjmp": setjmp_,
            "_sigsetjmp": setjmp_,
            "_longjmp": longjmp_,
            "__longjmp": longjmp_,
            "_siglongjmp": longjmp_,
            "__Znwm": operator_new,
            "__ZdlPv": operator_delete,
            "___stack_chk_fail": stack_chk_fail,
        }

    # ---- import dispatch ----------------------------------------------

    def _dispatch_import(self, symbol: str, callsite: int | None) -> int:
        self.imports.append(symbol)
        handler = self.shims.get(symbol)
        if handler is not None:
            ret = handler(self, self.cpu, self.memory)
            next_pc = None
            if isinstance(ret, dict):
                for reg, value in ret.items():
                    if reg == "pc":
                        next_pc = int(value) & 0xFFFFFFFF
                    else:
                        self.cpu.r[int(reg)] = int(value) & 0xFFFFFFFF
            elif isinstance(ret, int):
                self.cpu.r[0] = ret & 0xFFFFFFFF
            if next_pc is not None:
                return next_pc
            return self.cpu.r[14] & ~1
        if symbol in self.image.exports:
            target = self.image.exports[symbol] & ~1
            # Exported symbols in this binary are Thumb functions if their
            # low bit is set; Mach-O n_value already carries the Thumb bit.
            return target
        raise ImportNotImplemented(symbol, callsite)

    def _resolve_branch(self, target: int, callsite: int | None) -> int:
        """Resolve a branch/call target, intercepting Mach-O import stubs."""
        target &= 0xFFFFFFFF
        if target in self.image.stub_symbols:
            return self._dispatch_import(
                self.image.stub_symbols[target], callsite
            )
        return target & ~1

    # ---- startup initializers ----------------------------------------

    def initializer_entries(self) -> list[int]:
        """Return the guest ``__mod_init_func`` initializer VAs in dyld order."""
        entries: list[int] = []
        for section in self.image.sections:
            if section.get("sectname") != "__mod_init_func":
                continue
            addr = int(section.get("addr", 0))
            size = int(section.get("size", 0))
            for offset in range(0, size - (size % 4), 4):
                value = self.memory.read32(addr + offset)
                if value:
                    entries.append(value)
            break
        return entries

    def call_guest(
        self,
        entry: int,
        *,
        args: tuple[int, ...] = (),
        lr: int = 0,
        max_steps: int = 4_000_000,
    ) -> int:
        """Run one guest call synchronously and return its r0 value.

        The caller's CPU and executor state are restored afterwards so this is
        safe to call from an import shim or host lifecycle callback.
        """
        cpu = self.cpu
        saved_regs = cpu.r[:]
        saved_flags = (cpu.n, cpu.z, cpu.c, cpu.v)
        saved_vfp = bytes(cpu.vfp)
        saved_excl = (cpu.excl_addr, cpu.excl_valid)
        saved_exec = (
            self.steps, self.imports, self.watch, self.watched,
            self.itstate, list(self.callsites),
        )
        try:
            sp = cpu.r[13]
            for i in range(16):
                cpu.r[i] = 0
            for i, value in enumerate(args[:4]):
                cpu.r[i] = int(value) & 0xFFFFFFFF
            cpu.r[13] = sp
            cpu.r[14] = lr & 0xFFFFFFFF
            res = self.run(entry=entry & ~1, max_steps=max_steps)
            if res.reason != "return":
                raise ExecutionError(
                    f"guest call 0x{entry & 0xFFFFFFFF:08x} did not return: "
                    f"{res.reason} at 0x{res.pc:08x} after {res.steps} steps"
                )
            return cpu.r[0] & 0xFFFFFFFF
        finally:
            self.steps, self.imports, self.watch, self.watched, self.itstate, self.callsites = saved_exec
            cpu.r[:] = saved_regs
            cpu.n, cpu.z, cpu.c, cpu.v = saved_flags
            cpu.vfp[:] = saved_vfp
            cpu.excl_addr, cpu.excl_valid = saved_excl

    def run_initializers(self, *, max_steps_per_init: int = 2_000_000) -> list[int]:
        """Run the guest ``__mod_init_func`` initializers in section order.

        Each initializer is entered as a normal AAPCS32 call on the initial
        process stack with ``lr == 0``; returning to zero ends that call. The
        main execution loop subsequently resets its per-run counters.
        """
        entries = self.initializer_entries()
        cpu = self.cpu
        base_sp = cpu.r[13]
        total_steps = 0
        for index, entry in enumerate(entries):
            cpu.r[13] = base_sp
            cpu.r[14] = 0
            for reg in range(4):
                cpu.r[reg] = 0
            res = self.run(entry=entry & ~1, max_steps=max_steps_per_init)
            total_steps += res.steps
            if res.reason != "return":
                raise ExecutionError(
                    f"static initializer {index} at 0x{entry & 0xFFFFFFFF:08x} "
                    f"did not return: {res.reason} at 0x{res.pc:08x} "
                    f"after {res.steps} steps"
                )
        cpu.r[13] = base_sp
        cpu.r[14] = 0
        self.initializer_steps = total_steps
        return entries

    # ---- decode / execute loop ---------------------------------------

    def _decode_at(self, pc: int) -> dict:
        cached = self._icache.get(pc)
        if cached is not None:
            return cached
        hw1 = self.memory.read16(pc)
        size = 4 if (hw1 >> 11) >= 0b11101 else 2
        raw = self.memory.read_bytes(pc, size)
        instrs = thumb.decode(raw, base_addr=pc)
        if not instrs:
            raise UnsupportedExecution(pc, "empty decode")
        self._icache[pc] = instrs[0]
        return instrs[0]

    def run(
        self,
        entry: int | None = None,
        *,
        max_steps: int = 200000,
        watch: set[int] | None = None,
        initial_itstate: int = 0,
    ) -> ExecutionResult:
        pc = self.entry_pc if entry is None else (entry & ~1)
        watch_set = set(watch or ())
        self.watch = watch_set
        self.watched = set()
        self.steps = 0
        self.imports = []
        cpu = self.cpu
        mem = self.memory
        self.itstate = initial_itstate & 0xFF
        itstate = self.itstate
        steps = 0
        icache = self._icache
        stub_symbols = self.image.stub_symbols
        step_fn = interpret._step
        cond_holds = interpret._cond_holds
        reason = "step_limit"
        while pc != 0 and steps < max_steps:
            if watch_set and pc in watch_set:
                self.watched.add(pc)
            instr = icache.get(pc)
            if instr is None:
                if pc in stub_symbols:
                    self.steps = steps
                    self.itstate = itstate
                    pc = self._resolve_branch(pc, None)
                    continue
                instr = self._decode_at(pc)
            op = instr["op"]
            size = instr.get("size", 2)
            steps += 1
            cpu.r[15] = pc & 0xFFFFFFFF

            if op == "it":
                itstate = (
                    ((instr["firstcond"] & 0xF) << 4) | (instr["mask"] & 0xF)
                )
                pc += size
                continue
            if op == "nop":
                pc += size
                continue
            it_suppress_flags = False
            if itstate:
                cond = (itstate >> 4) & 0xF
                nx = ((itstate & 0xE0) | ((itstate << 1) & 0x1F)) & 0xFF
                if (nx & 0x0F) == 0:
                    nx = 0
                # ARMv7 Thumb: 16-bit instructions that normally set flags do
                # not set them inside an IT block (CMP/CMN/TST still do).
                # 32-bit instructions honour their explicit S bit.
                if size == 2 and op not in (
                    "cmp_imm", "cmp_reg", "cmp_hi", "cmn", "tst"
                ):
                    it_suppress_flags = True
                itstate = nx
                if cond != 0xE and not cond_holds(cpu, cond):
                    pc += size
                    continue
            cc = instr.get("cc")
            if cc is not None and cc != 0xE and not cond_holds(cpu, cc):
                pc += size
                continue

            if op == "bx":
                target = cpu.r[instr["rm"]] & 0xFFFFFFFF
                if target == 0:
                    cpu.r[15] = 0
                    pc = 0
                    reason = "return"
                    break
                if target in stub_symbols:
                    self.steps = steps
                    self.itstate = itstate
                    pc = self._resolve_branch(target, pc)
                else:
                    pc = target & ~1
                continue
            if op in ("bl", "blx_imm"):
                cpu.r[14] = (pc + 4) | 1
                target = instr["target"] & 0xFFFFFFFF
                if self.call_log is not None:
                    self.call_log.append((pc, target, cpu.r[13]))
                    if len(self.call_log) > 128:
                        del self.call_log[:-128]
                if target in stub_symbols:
                    self.steps = steps
                    self.itstate = itstate
                    pc = self._resolve_branch(target, pc)
                elif op == "blx_imm":
                    raise UnsupportedExecution(
                        pc,
                        f"ARM branch target 0x{target:08x} is not an import stub",
                    )
                else:
                    pc = target & ~1
                continue
            if op == "blx_reg":
                cpu.r[14] = (pc + 2) | 1
                target = cpu.r[instr["rm"]] & 0xFFFFFFFF
                if target in stub_symbols:
                    self.steps = steps
                    self.itstate = itstate
                    pc = self._resolve_branch(target, pc)
                elif target & 1:
                    pc = target & ~1
                else:
                    raise UnsupportedExecution(
                        pc,
                        f"ARM branch target 0x{target:08x} is not an import stub",
                    )
                continue
            if op == "b_uncond":
                target = instr["target"] & 0xFFFFFFFF
                if target in stub_symbols:
                    self.steps = steps
                    self.itstate = itstate
                    pc = self._resolve_branch(target, pc)
                else:
                    pc = target & ~1
                continue
            if op == "b":
                cond = instr["cond"]
                if cond == 0xE or cond_holds(cpu, cond):
                    target = instr["target"] & 0xFFFFFFFF
                    if target in stub_symbols:
                        self.steps = steps
                        self.itstate = itstate
                        pc = self._resolve_branch(target, pc)
                    else:
                        pc = target & ~1
                else:
                    pc += size
                continue
            if op in ("cbz", "cbnz"):
                val = cpu.r[instr["rn"]]
                take = (val == 0) if op == "cbz" else (val != 0)
                if take:
                    target = instr["target"] & 0xFFFFFFFF
                    if target in stub_symbols:
                        self.steps = steps
                        self.itstate = itstate
                        pc = self._resolve_branch(target, pc)
                    else:
                        pc = target & ~1
                else:
                    pc += size
                continue

            saved_flags = None
            if it_suppress_flags:
                saved_flags = (cpu.n, cpu.z, cpu.c, cpu.v)
            try:
                new_pc = step_fn(cpu, mem, instr)
            except Exception as exc:
                self.steps = steps
                self.itstate = itstate
                raise ExecutionError(
                    f"guest step failed at pc 0x{pc:08x} sp 0x{cpu.r[13]:08x}: {exc}"
                ) from exc
            if saved_flags is not None:
                cpu.n, cpu.z, cpu.c, cpu.v = saved_flags
            if new_pc is not None:
                if new_pc == 0:
                    cpu.r[15] = 0
                    pc = 0
                    reason = "return"
                    break
                if new_pc in stub_symbols:
                    self.steps = steps
                    self.itstate = itstate
                    pc = self._resolve_branch(new_pc, pc)
                else:
                    pc = new_pc & ~1
            else:
                pc = (pc + size) & 0xFFFFFFFF
        else:
            if pc == 0:
                reason = "return"
        self.steps = steps
        self.itstate = itstate
        cpu.r[15] = pc & 0xFFFFFFFF
        return ExecutionResult(
            reason=reason,
            steps=steps,
            pc=pc & 0xFFFFFFFF,
            imports=list(self.imports),
            watched=set(self.watched),
            cpu=cpu,
        )
