"""Differential comparison: lifted executable vs reference interpreter."""

from __future__ import annotations

import struct
import subprocess
from pathlib import Path

from lifter import interpret, thumb

ARENA_SIZE = 65536


def fnv32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def format_state(
    va: int,
    regs: list[int],
    flags: tuple[int, int, int, int],
    mem_cksum: int,
    vfp_words: list[int],
) -> str:
    n, z, c, v = flags
    return (
        f"va={va:08x} regs="
        + ",".join(f"{r & 0xFFFFFFFF:08x}" for r in regs)
        + f" flags={n}{z}{c}{v} mem={mem_cksum:08x} vfp="
        + ",".join(f"{w & 0xFFFFFFFF:08x}" for w in vfp_words)
    )


def interpreter_state_line(fn: dict, vector: dict) -> str:
    base_va = int(fn["va"])
    instrs = thumb.decode(bytes.fromhex(fn["code_hex"]), base_addr=base_va)
    cpu = interpret.QsCpu()
    for reg, val in vector.get("regs", []):
        cpu.r[int(reg)] = int(val) & 0xFFFFFFFF
    cpu.n, cpu.z, cpu.c, cpu.v = [int(x) for x in vector.get("flags", [0, 0, 0, 0])]
    mem = bytearray(ARENA_SIZE)
    for addr, val in vector.get("mem_words", []):
        addr = int(addr)
        mem[addr : addr + 4] = (int(val) & 0xFFFFFFFF).to_bytes(4, "little")
    for widx, bits in vector.get("vfp_words", []):
        struct.pack_into("<I", cpu.vfp, int(widx) * 4, int(bits) & 0xFFFFFFFF)
    interpret.run(cpu, mem, instrs, entry=base_va)
    vfp_words = list(struct.unpack_from("<64I", cpu.vfp, 0))
    return format_state(
        vector["va"], cpu.r, (cpu.n, cpu.z, cpu.c, cpu.v), fnv32(bytes(mem)), vfp_words
    )


def run_diff(manifest: dict, vectors: list[dict], exe: Path) -> list[dict]:
    """Return mismatches between the executable output and interpreter."""
    by_va = {fn["va"]: fn for fn in manifest["functions"]}
    proc = subprocess.run(
        [str(exe)], text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False
    )
    if proc.returncode != 0:
        return [
            {
                "va": None,
                "reason": f"exe exit {proc.returncode}",
                "detail": proc.stderr.strip()[-500:],
            }
        ]
    lines = [ln for ln in proc.stdout.splitlines() if ln.startswith("va=")]
    mismatches = []
    for idx, vector in enumerate(vectors):
        va = vector["va"]
        if va not in by_va:
            mismatches.append({"va": va, "reason": "vector VA missing from manifest"})
            continue
        expected = interpreter_state_line(by_va[va], vector)
        got = lines[idx] if idx < len(lines) else "<missing output>"
        if got != expected:
            mismatches.append(
                {"va": va, "reason": "state divergence", "expected": expected, "got": got}
            )
    if len(lines) != len(vectors):
        mismatches.append(
            {
                "va": None,
                "reason": f"output line count {len(lines)} != vector count {len(vectors)}",
            }
        )
    return mismatches
