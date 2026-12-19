"""Generate a synthetic lifted C shard for the Spike 5 builder toolchain test.

Uses the repository's Quarkstar lifter to translate a small synthetic Thumb
program into a C shard (`void qs_fn(QsCpu *cpu)`), and prints the expected
result computed by the reference interpreter. Generated output must stay in a
temp/build directory and never be committed.
"""

from __future__ import annotations

import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from lifter import emit_c, interpret, thumb  # noqa: E402

PROGRAM = [
    ("movs", 0, 4),          # counter = 4
    ("movs", 1, 0),          # sum = 0
    ("ldr", 3, 2, 1),        # r3 = [r2 + 4] == 0xDEADBEEF
    ("label", "loop"),
    ("cmp_imm", 0, 0),
    ("b", "eq", "done"),
    ("adds_reg", 1, 1, 0),   # sum += counter
    ("subs_imm", 0, 0, 1),   # counter -= 1
    ("b", "al", "loop"),
    ("label", "done"),
    ("str", 1, 2, 2),        # [r2 + 8] = sum (10)
    ("bx", 14),
]


def shard_source() -> str:
    instrs = thumb.decode(thumb.encode(PROGRAM))
    body = emit_c.emit_fn(instrs)
    return '#include "qs_runtime.h"\n\nvoid qs_fn(QsCpu *cpu) {\n' + body + "\n}\n"


def expected_line() -> str:
    instrs = thumb.decode(thumb.encode(PROGRAM))
    cpu = interpret.QsCpu()
    cpu.r[2] = 0x100
    mem = bytearray(65536)
    mem[0x104:0x108] = (0xDEADBEEF).to_bytes(4, "little")
    interpret.run(cpu, mem, instrs)
    h = 0x811C9DC5
    for b in mem:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return (
        f"r1={cpu.r[1]} r3={cpu.r[3]:08x} flags={cpu.n}{cpu.z}{cpu.c}{cpu.v} "
        f"w108={int.from_bytes(mem[0x108:0x10C], 'little'):08x} cksum={h:08x}"
    )


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print(f"usage: {argv[0]} OUT.c", file=sys.stderr)
        return 2
    Path(argv[1]).write_text(shard_source())
    print(f"expected {expected_line()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
