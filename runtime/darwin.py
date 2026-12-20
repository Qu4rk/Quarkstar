"""Host shims for Darwin threading, time, atomics and misc libSystem calls.

The reference executor is single-threaded; pthread primitives are modelled as
deterministic guest-side objects so static initializers and Foundation glue can
run without host threads. Real concurrency is deferred to the runtime phase.
"""

from __future__ import annotations

import struct
import time

from runtime.libc import _alloc, read_cstr


class DarwinRuntime:
    def __init__(self, exe) -> None:
        self.exe = exe
        self._mutexes: dict[int, bool] = {}
        self._keys: dict[int, int] = {}
        self._next_key = 1
        self._specific: dict[tuple[int, int], int] = {}
        self._random_state = 0x12345678
        self.sysctl_queries: set[bytes] = set()

    def _rand32(self) -> int:
        self._random_state = (self._random_state * 1664525 + 1013904223) & 0xFFFFFFFF
        return self._random_state

    def shims(self) -> dict:
        mutexes = self._mutexes

        def mutex_init(_exe, cpu, _mem):
            mutexes[cpu.r[0]] = False
            return 0

        def mutex_lock(_exe, cpu, _mem):
            mutexes[cpu.r[0]] = True
            return 0

        def mutex_trylock(_exe, cpu, _mem):
            if mutexes.get(cpu.r[0]):
                return 16  # EBUSY
            mutexes[cpu.r[0]] = True
            return 0

        def mutex_unlock(_exe, cpu, _mem):
            mutexes[cpu.r[0]] = False
            return 0

        def zero_ret(_exe, _cpu, _mem):
            return 0

        def key_create(exe, cpu, mem):
            key = self._next_key
            self._next_key += 1
            if cpu.r[0]:
                mem.write32(cpu.r[0], key)
            return 0

        def key_delete(_exe, cpu, _mem):
            self._keys.pop(cpu.r[0], None)
            return 0

        def getspecific(_exe, cpu, _mem):
            return self._specific.get((0x1001, cpu.r[0] & 0xFFFFFFFF), 0)

        def setspecific(_exe, cpu, _mem):
            self._specific[(0x1001, cpu.r[0] & 0xFFFFFFFF)] = cpu.r[1]
            return 0

        def pthread_self(_exe, _cpu, _mem):
            return 0x1001

        def pthread_equal(_exe, cpu, _mem):
            return 1 if cpu.r[0] == cpu.r[1] else 0

        def thread_name_get(_exe, cpu, mem):
            buffer, size = cpu.r[1], cpu.r[2]
            if buffer and size:
                name = b"main"[: max(0, size - 1)]
                mem.write_bytes(buffer, name + b"\x00")
            return 0

        def thread_name_set(_exe, _cpu, _mem):
            return 0

        def schedparam_get(_exe, cpu, mem):
            if cpu.r[1]:
                mem.write32(cpu.r[1], 0)
            if cpu.r[2]:
                mem.write32(cpu.r[2], 0)
                mem.write32(cpu.r[2] + 4, 0)
            return 0

        def pthread_create(exe, cpu, mem):
            if cpu.r[0]:
                mem.write32(cpu.r[0], 0x1002)
            return 0

        def osatomic_add32(_exe, cpu, mem):
            delta = cpu.r[0]
            addr = cpu.r[1]
            old = mem.read32(addr)
            mem.write32(addr, (old + delta) & 0xFFFFFFFF)
            return old

        def mach_absolute_time(_exe, _cpu, _mem):
            return time.monotonic_ns() & 0xFFFFFFFF

        def mach_timebase_info(_exe, cpu, mem):
            if cpu.r[0]:
                mem.write32(cpu.r[0], 1)
                mem.write32(cpu.r[0] + 4, 1)
            return 0

        def gettimeofday(_exe, cpu, mem):
            now = time.time()
            sec = int(now)
            usec = int((now - sec) * 1_000_000)
            if cpu.r[0]:
                mem.write32(cpu.r[0], sec & 0xFFFFFFFF)
                mem.write32(cpu.r[0] + 4, usec & 0xFFFFFFFF)
            if cpu.r[1]:
                mem.write32(cpu.r[1], 0)
                mem.write32(cpu.r[1] + 4, 0)
            return 0

        def darwin_time(_exe, cpu, mem):
            sec = int(time.time()) & 0xFFFFFFFF
            if cpu.r[0]:
                mem.write32(cpu.r[0], sec)
            return sec

        def host_get_clock_service(_exe, cpu, mem):
            if cpu.r[2]:
                mem.write32(cpu.r[2], 0x2001)
            return 0

        def difftime(_exe, cpu, _mem):
            t1 = cpu.r[0]
            t0 = cpu.r[1]
            if t1 & 0x80000000:
                t1 -= 0x100000000
            if t0 & 0x80000000:
                t0 -= 0x100000000
            bits = int.from_bytes(struct.pack("<d", float(t1 - t0)), "little")
            cpu.r[0] = bits & 0xFFFFFFFF
            cpu.r[1] = (bits >> 32) & 0xFFFFFFFF
            return None

        def clock_get_time(_exe, cpu, mem):
            ns = time.monotonic_ns()
            ts = cpu.r[1]
            if ts:
                mem.write32(ts, (ns // 1_000_000_000) & 0xFFFFFFFF)
                mem.write32(ts + 4, (ns % 1_000_000_000) & 0xFFFFFFFF)
            return 0

        def getenv(exe, cpu, mem):
            name = read_cstr(mem, cpu.r[0])
            env = getattr(exe, "environment", {})
            if name in env:
                return env[name]
            if name == b"TMPDIR":
                data = b"/var/mobile/tmp"
                addr = _alloc(mem, exe, len(data) + 1)
                mem.write_bytes(addr, data + b"\x00")
                env[name] = addr
                return addr
            return 0

        def getuid(_exe, _cpu, _mem):
            return 501

        def geteuid(_exe, _cpu, _mem):
            return 501

        def getgid(_exe, _cpu, _mem):
            return 20

        def getegid(_exe, _cpu, _mem):
            return 20

        def sysconf(_exe, cpu, _mem):
            return {29: 4096}.get(cpu.r[0], 4096)

        def uname_(_exe, cpu, mem):
            buf = cpu.r[0]
            if buf:
                fields = [
                    b"iPhone",
                    b"iPhone",
                    b"13.0.0",
                    b"Darwin Kernel Version 13.0.0: root:xnu-2422.1.72~6/RELEASE_ARM_S5L8950X",
                    b"iPhone5,1",
                ]
                for index, value in enumerate(fields):
                    mem.write_bytes(buf + index * 256, value[:255] + b"\x00" * (256 - len(value[:255])))
            return 0

        def if_nametoindex(_exe, _cpu, _mem):
            return 0

        def offline_fail(_exe, _cpu, _mem):
            return 0xFFFFFFFF

        def sec_item_copy_matching(_exe, cpu, mem):
            # First launch has no stored keychain item; report errSecItemNotFound.
            if cpu.r[1]:
                mem.write32(cpu.r[1], 0)
            return -25300

        def sec_item_ok(_exe, _cpu, _mem):
            return 0

        def getaddrinfo_fail(_exe, cpu, mem):
            if cpu.r[3]:
                mem.write32(cpu.r[3], 0)
            return 8  # EAI_NONAME

        def zero_ret2(_exe, _cpu, _mem):
            return 0

        def gethostname(_exe, cpu, mem):
            buffer, size = cpu.r[0], cpu.r[1]
            if buffer and size:
                name = b"quarkstar"[: max(0, size - 1)]
                mem.write_bytes(buffer, name + b"\x00")
            return 0

        def sysctlbyname(_exe, cpu, mem):
            name_ptr, oldp, oldlenp, _newp, _newlen = (
                cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3],
                mem.read32(cpu.r[13]) if cpu.r[13] else 0,
            )
            name = read_cstr(mem, name_ptr) if name_ptr else b""
            self.sysctl_queries.add(name)
            profile = {
                b"hw.machine": b"iPhone5,1",
                b"hw.model": b"iPhone5,1",
                b"kern.osversion": b"13.0.0",
                b"kern.ostype": b"Darwin",
                b"kern.osrelease": b"13.0.0",
                b"kern.hostname": b"quarkstar",
                b"hw.cputype": (12).to_bytes(4, "little", signed=True),
                b"hw.cpusubtype": (9).to_bytes(4, "little", signed=True),
                b"hw.byteorder": (1234).to_bytes(4, "little"),
                b"hw.pagesize": (4096).to_bytes(4, "little"),
                b"hw.cachelinesize": (64).to_bytes(4, "little"),
                b"hw.l1dcachesize": (32768).to_bytes(4, "little"),
                b"hw.l1icachesize": (32768).to_bytes(4, "little"),
                b"hw.l2cachesize": (1048576).to_bytes(4, "little"),
                b"hw.physicalcpu": (2).to_bytes(4, "little"),
                b"hw.logicalcpu": (2).to_bytes(4, "little"),
                b"hw.ncpu": (2).to_bytes(4, "little"),
                b"hw.memsize": (0x40000000).to_bytes(8, "little"),
                b"hw.cpufrequency": (800000000).to_bytes(8, "little"),
                b"hw.cpufrequency_max": (1200000000).to_bytes(8, "little"),
                b"hw.busfrequency": (400000000).to_bytes(8, "little"),
                b"sysctl.proc_translated": (0).to_bytes(4, "little"),
                b"kern.hv_vmm_present": (0).to_bytes(4, "little"),
            }
            data = profile.get(name)
            if data is None:
                if name.startswith(b"hw.optional."):
                    data = (0).to_bytes(4, "little")
                else:
                    data = b""
            if oldp == 0:
                if oldlenp:
                    mem.write32(oldlenp, len(data))
                return 0
            capacity = mem.read32(oldlenp) if oldlenp else len(data)
            written = min(capacity, len(data))
            if written:
                mem.write_bytes(oldp, data[:written])
            if oldlenp:
                mem.write32(oldlenp, len(data))
            return 0

        def arc4random(_exe, _cpu, _mem):
            return self._rand32()

        def random_(_exe, _cpu, _mem):
            return self._rand32() & 0x7FFFFFFF

        def srand_(exe, cpu, _mem):
            self._random_state = cpu.r[0] & 0xFFFFFFFF
            return None

        self._tm_addr = 0

        def _tm_storage(exe, mem):
            if not self._tm_addr:
                self._tm_addr = _alloc(mem, exe, 64)
            return self._tm_addr

        def _write_tm(mem, addr, t):
            fields = [
                t.tm_sec, t.tm_min, t.tm_hour, t.tm_mday, t.tm_mon - 1,
                t.tm_year - 1900, (t.tm_wday + 1) % 7, t.tm_yday, t.tm_isdst,
                0, 0,
            ]
            for i, val in enumerate(fields):
                mem.write32(addr + 4 * i, val & 0xFFFFFFFF)

        def _read_tm(mem, addr):
            vals = [mem.read32(addr + 4 * i) for i in range(9)]
            return vals

        def localtime_common(local):
            def impl(exe, cpu, mem):
                t = int(cpu.r[0])
                if t & 0x80000000:
                    t -= 0x100000000
                try:
                    tt = time.localtime(t) if local else time.gmtime(t)
                except (OverflowError, OSError, ValueError):
                    tt = time.gmtime(0)
                addr = _tm_storage(exe, mem)
                _write_tm(mem, addr, tt)
                return addr
            return impl

        def localtime_r_common(local):
            def impl(exe, cpu, mem):
                ptr = cpu.r[0]
                out = cpu.r[1]
                t = mem.read32(ptr)
                if t & 0x80000000:
                    t -= 0x100000000
                try:
                    tt = time.localtime(t) if local else time.gmtime(t)
                except (OverflowError, OSError, ValueError):
                    tt = time.gmtime(0)
                if out:
                    _write_tm(mem, out, tt)
                return out
            return impl

        def mktime_(exe, cpu, mem):
            addr = cpu.r[0]
            v = _read_tm(mem, addr)
            try:
                ts = int(time.mktime((v[5] + 1900, v[4] + 1, v[3], v[2], v[1], v[0], 0, 0, v[8])))
            except (OverflowError, OSError, ValueError):
                ts = 0
            tt = time.localtime(ts)
            _write_tm(mem, addr, tt)
            return ts & 0xFFFFFFFF

        def strftime_(exe, cpu, mem):
            out, maxsize, fmt_addr, tm_addr = cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]
            if not out or not maxsize:
                return 0
            fmt = read_cstr(mem, fmt_addr).decode("latin-1", "replace")
            v = _read_tm(mem, tm_addr) if tm_addr else [0] * 9
            try:
                tt = time.struct_time((v[5] + 1900, v[4] + 1, v[3], v[2], v[1], v[0], 0, v[7], v[8]))
            except ValueError:
                tt = time.gmtime(0)
            try:
                text = time.strftime(fmt, tt)
            except ValueError:
                text = fmt
            data = text.encode("latin-1", "replace")[: max(0, maxsize - 1)]
            mem.write_bytes(out, data + b"\x00")
            return len(data)

        def _call_block(exe, block, *, max_steps: int = 4_000_000):
            if not block:
                return 0
            invoke = exe.memory.read32((block + 12) & 0xFFFFFFFF) & ~1
            if not invoke:
                return 0
            return exe.call_guest(invoke, args=(block,), max_steps=max_steps)

        def dispatch_async(exe, cpu, mem):
            _call_block(exe, cpu.r[1])
            return None

        def dispatch_sync(exe, cpu, mem):
            _call_block(exe, cpu.r[1])
            return None

        def dispatch_once(exe, cpu, mem):
            pred = cpu.r[0]
            if not pred:
                return None
            if mem.read32(pred) != 0xFFFFFFFF:
                mem.write32(pred, 0xFFFFFFFF)
                _call_block(exe, cpu.r[1])
            return None

        def dispatch_after(exe, cpu, mem):
            _call_block(exe, cpu.r[3])
            return None

        def dispatch_queue_create(exe, _cpu, _mem):
            return exe.alloc(4, 4)

        def dispatch_get_global_queue(exe, _cpu, _mem):
            if not getattr(exe, "_dispatch_global_queue", 0):
                exe._dispatch_global_queue = exe.alloc(4, 4)
            return exe._dispatch_global_queue

        return {
            "_pthread_mutex_init": mutex_init,
            "_pthread_mutex_lock": mutex_lock,
            "_pthread_mutex_trylock": mutex_trylock,
            "_pthread_mutex_unlock": mutex_unlock,
            "_pthread_mutex_destroy": zero_ret,
            "_pthread_mutexattr_init": zero_ret,
            "_pthread_mutexattr_destroy": zero_ret,
            "_pthread_mutexattr_settype": zero_ret,
            "_pthread_cond_init": zero_ret,
            "_pthread_cond_wait": zero_ret,
            "_pthread_cond_timedwait": zero_ret,
            "_pthread_cond_signal": zero_ret,
            "_pthread_cond_broadcast": zero_ret,
            "_pthread_cond_destroy": zero_ret,
            "_pthread_attr_init": zero_ret,
            "_pthread_attr_destroy": zero_ret,
            "_pthread_attr_setdetachstate": zero_ret,
            "_pthread_attr_setstacksize": zero_ret,
            "_pthread_create": pthread_create,
            "_pthread_detach": zero_ret,
            "_pthread_join": zero_ret,
            "_pthread_self": pthread_self,
            "_pthread_equal": pthread_equal,
            "_pthread_mach_thread_np": pthread_self,
            "_pthread_key_create": key_create,
            "_pthread_key_delete": key_delete,
            "_pthread_getspecific": getspecific,
            "_pthread_setspecific": setspecific,
            "_pthread_getname_np": thread_name_get,
            "_pthread_setname_np": thread_name_set,
            "_pthread_getschedparam": schedparam_get,
            "_pthread_setschedparam": zero_ret,
            "_OSAtomicAdd32": osatomic_add32,
            "_OSMemoryBarrier": zero_ret,
            "_mach_absolute_time": mach_absolute_time,
            "_mach_timebase_info": mach_timebase_info,
            "_mach_host_self": lambda _e, _c, _m: 1,
            "_mach_task_self_": lambda _e, _c, _m: 2,
            "_mach_thread_self": lambda _e, _c, _m: 0x1001,
            "_mach_port_deallocate": zero_ret,
            "_host_get_clock_service": host_get_clock_service,
            "_gettimeofday": gettimeofday,
            "_time": darwin_time,
            "_clock": lambda _e, _c, _m: 0,
            "_clock_get_time": clock_get_time,
            "_difftime": difftime,
            "_getenv": getenv,
            "_getuid": getuid,
            "_geteuid": geteuid,
            "_getgid": getgid,
            "_getegid": getegid,
            "_sysconf": sysconf,
            "_sysctlbyname": sysctlbyname,
            "_gethostname": gethostname,
            "_uname": uname_,
            "_if_nametoindex": if_nametoindex,
            "_socket": offline_fail,
            "_connect": offline_fail,
            "_bind": offline_fail,
            "_listen": offline_fail,
            "_accept": offline_fail,
            "_send": offline_fail,
            "_sendmsg": offline_fail,
            "_recv": offline_fail,
            "_recvmsg": offline_fail,
            "_setsockopt": offline_fail,
            "_getsockopt": offline_fail,
            "_getaddrinfo": getaddrinfo_fail,
            "_SecItemCopyMatching": sec_item_copy_matching,
            "_SecItemAdd": sec_item_ok,
            "_SecItemUpdate": sec_item_ok,
            "_SecItemDelete": sec_item_ok,
            "_fcntl": zero_ret2,
            "_ioctl": offline_fail,
            "_poll": zero_ret2,
            "_select": zero_ret2,
            "_select$DARWIN_EXTSN": zero_ret2,
            "_arc4random": arc4random,
            "_random": random_,
            "_rand": random_,
            "_srand": srand_,
            "_srandom": srand_,
            "_localtime": localtime_common(True),
            "_gmtime": localtime_common(False),
            "_localtime_r": localtime_r_common(True),
            "_gmtime_r": localtime_r_common(False),
            "_mktime": mktime_,
            "_strftime": strftime_,
            "_usleep": zero_ret,
            "_sleep": zero_ret,
            "_nanosleep": zero_ret,
            "_dispatch_async": dispatch_async,
            "_dispatch_sync": dispatch_sync,
            "_dispatch_once": dispatch_once,
            "_dispatch_after": dispatch_after,
            "_dispatch_queue_create": dispatch_queue_create,
            "_dispatch_get_global_queue": dispatch_get_global_queue,
            "_dispatch_set_target_queue": zero_ret,
            "_dispatch_release": lambda _e, _c, _m: None,
        }
