#!/usr/bin/env python3
"""Aggregate ARMv7/Thumb-2 hazard census from local objdump output.

Reads a local ignored disassembly text (`__TEXT,__text`) and writes only
aggregate counts to an ignored JSON manifest. No disassembly text or symbol
lists are copied into the tracked repository.
"""

from __future__ import annotations

import argparse
import bisect
import json
import re
from collections import Counter
from pathlib import Path

LINE_RE = re.compile(r"^\s*([0-9a-f]+):\s+(.*)$")
STUB_RE = re.compile(r"@\s+symbol stub for:\s+(\S+)")
DATA_KIND_RE = re.compile(r"@\s+KIND_([A-Z0-9_]+)")

EXCLUSIVE = {
    "ldrex",
    "ldrexb",
    "ldrexh",
    "ldrexd",
    "strex",
    "strexb",
    "strexh",
    "strexd",
    "clrex",
}
BARRIERS = {"dmb", "dsb", "isb"}
SYSTEM = {"svc", "swi", "mrs", "msr", "cps", "cpsid", "cpsie", "mrc", "mcr", "rfe", "srs", "bkpt", "udf", "hvc", "smc"}
SIMD_FP_PREFIXES = (
    "vadd",
    "vsub",
    "vmul",
    "vdiv",
    "vsqrt",
    "vmov",
    "vldr",
    "vstr",
    "vld1",
    "vst1",
    "vld2",
    "vst2",
    "vld3",
    "vst3",
    "vld4",
    "vst4",
    "vpush",
    "vpop",
    "vcvt",
    "vcmp",
    "vabs",
    "vneg",
    "vmax",
    "vmin",
    "vrecpe",
    "vrsqrte",
    "vcls",
    "vclz",
    "vcnt",
    "vdup",
    "vext",
    "vrev",
    "vtrn",
    "vzip",
    "vuzp",
    "vhadd",
    "vhsub",
    "vqadd",
    "vqsub",
    "vshl",
    "vshr",
    "vsli",
    "vsri",
    "vtbl",
    "vtbx",
    "vget",
    "vset",
    "vmrs",
    "vmsr",
    "vmla",
    "vmls",
    "vnm",
    "vorn",
    "vand",
    "vorr",
    "veor",
    "vbic",
    "vbsl",
    "vbit",
    "vbif",
    "vsel",
    "vceq",
    "vcge",
    "vcgt",
    "vcle",
    "vclt",
    "vtst",
)


def mnemonic_base(raw: str) -> str:
    """Normalize Thumb width/condition suffixes to the base mnemonic."""
    m = raw.lower()
    if "." in m:
        m = m.split(".", 1)[0]
    # Strip common condition suffix for branch/data mnemonics.
    for suffix in ("eq", "ne", "cs", "hs", "cc", "lo", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le", "al"):
        if len(m) >= len(suffix) + 1 and m.endswith(suffix):
            base = m[: -len(suffix)]
            if base in {"b", "bl", "bx", "blx", "mov", "add", "sub", "and", "orr", "eor", "bic", "cmp", "cmn", "tst", "teq", "ldr", "str", "ldrb", "strb", "ldrh", "strh", "ldrd", "strd", "mul", "mla", "asr", "lsl", "lsr", "ror", "rsb", "adc", "sbc", "mvn", "neg", "ldrex", "strex", "ldrexb", "strexb", "ldrexh", "strexh", "ldrexd", "strexd", "clrex", "dmb", "dsb", "isb"}:
                return base
    return m


def compute_arm_ranges(function_starts: list[int], text_end: int | None) -> list[tuple[int, int]]:
    """Return [start, end) ranges for ARM-mode functions.

    LC_FUNCTION_STARTS encodes Thumb functions with bit 0 set; a clear low bit
    means ARM mode. Sizes come from the next function start, so the full start
    list (Thumb and ARM) must be supplied.
    """
    starts = sorted(set(function_starts))
    ranges: list[tuple[int, int]] = []
    for index, start in enumerate(starts):
        if start & 1:
            continue
        end = starts[index + 1] if index + 1 < len(starts) else text_end
        if end is None or end <= start:
            continue
        ranges.append((start, end))
    return ranges


def scan(text_path: Path, arm_ranges: list[tuple[int, int]] | None = None) -> dict:
    instructions = 0
    data_in_code = 0
    data_kinds: Counter[str] = Counter()
    raw_mnemonics: Counter[str] = Counter()
    base_mnemonics: Counter[str] = Counter()
    it_blocks = 0
    exclusive: Counter[str] = Counter()
    barriers: Counter[str] = Counter()
    system: Counter[str] = Counter()
    pc_relative = 0
    fp_ctrl_refs = 0
    simd_fp: Counter[str] = Counter()
    doubleword_mem: Counter[str] = Counter()
    div_sqrt: Counter[str] = Counter()
    stub_calls: Counter[str] = Counter()
    comment_calls = 0
    min_addr: int | None = None
    max_addr: int | None = None
    it_prefix_count = 0
    reg_indirect_branch = 0
    switch_tables = 0
    lines = 0
    excluded_arm_lines = 0
    excluded_arm_instructions = 0
    range_starts = [r[0] for r in (arm_ranges or [])]

    def in_arm_range(addr: int) -> bool:
        if not arm_ranges:
            return False
        index = bisect.bisect_right(range_starts, addr) - 1
        return index >= 0 and addr < arm_ranges[index][1]

    with text_path.open("r", encoding="utf-8", errors="replace") as handle:
        for line in handle:
            lines += 1
            m = LINE_RE.match(line)
            if not m:
                continue
            addr = int(m.group(1), 16)
            if in_arm_range(addr):
                excluded_arm_lines += 1
                if not m.group(2).lstrip("\t").startswith("."):
                    excluded_arm_instructions += 1
                continue
            rest = m.group(2).lstrip("\t")
            if not rest or rest.startswith("@") or rest.startswith(";"):
                continue
            # Instruction fields are separated by tabs: bytes, mnemonic,
            # operands, then an optional @ comment. `.byte` data-in-code
            # lines have no encoded-bytes column, so `.byte` is field 0.
            parts = rest.split("\t")
            if parts[0].startswith("."):
                raw = parts[0].strip()
                operands = ""
                comment = parts[1].strip() if len(parts) > 1 else ""
            else:
                if len(parts) < 2:
                    continue
                raw = parts[1].strip()
                operands = parts[2].strip() if len(parts) > 2 else ""
                comment = parts[3].strip() if len(parts) > 3 else ""
            if raw.startswith(".byte"):
                data_in_code += 1
                dm = DATA_KIND_RE.search(comment)
                if dm:
                    data_kinds[dm.group(1)] += 1
                continue
            if not raw:
                continue
            instructions += 1
            if min_addr is None or addr < min_addr:
                min_addr = addr
            if max_addr is None or addr > max_addr:
                max_addr = addr
            raw_mnemonics[raw] += 1
            base = mnemonic_base(raw)
            base_mnemonics[base] += 1
            low = raw.lower()
            if low.startswith("it"):
                # Match it/itt/ite/ittt/... only, not unrelated mnemonics.
                prefix = low.split(".", 1)[0]
                if re.fullmatch(r"it[te]*", prefix):
                    it_blocks += 1
            if base in EXCLUSIVE:
                exclusive[base] += 1
            if base in BARRIERS:
                barriers[base] += 1
            if base in SYSTEM:
                system[base] += 1
            full = (raw + " " + operands).lower()
            if "[pc" in operands.lower():
                pc_relative += 1
            if "fpscr" in full or "fpexc" in full or "fpcr" in full:
                fp_ctrl_refs += 1
            if base in {"ldrd", "strd"}:
                doubleword_mem[base] += 1
            if base in {"sdiv", "udiv", "sdiv.w", "udiv.w"}:
                div_sqrt[base] += 1
            if low.startswith(SIMD_FP_PREFIXES):
                # Use family prefix before dot, collapse condition suffixes.
                fam = base
                if fam.startswith("v"):
                    simd_fp[fam] += 1
            if base in {"tbb", "tbh"}:
                switch_tables += 1
            if base in {"bx", "blx"} and not "0x" in operands:
                reg_indirect_branch += 1
            sm = STUB_RE.search(line)
            if sm:
                comment_calls += 1
                stub_calls[sm.group(1)] += 1

    return {
        "disassembly_lines": lines,
        "instruction_count": instructions,
        "address_range": {
            "min": f"0x{min_addr:x}" if min_addr is not None else None,
            "max": f"0x{max_addr:x}" if max_addr is not None else None,
        },
        "data_in_code_byte_count": data_in_code,
        "data_in_code_kinds": dict(sorted(data_kinds.items())),
        "arm_mode_ranges": [
            {"start": f"0x{start:x}", "end": f"0x{end:x}", "bytes": end - start}
            for start, end in (arm_ranges or [])
        ],
        "arm_mode_range_count": len(arm_ranges or []),
        "arm_mode_bytes": sum(end - start for start, end in (arm_ranges or [])),
        "excluded_arm_mode_lines": excluded_arm_lines,
        "excluded_arm_mode_instructions": excluded_arm_instructions,
        "it_block_count": it_blocks,
        "unique_raw_mnemonics": len(raw_mnemonics),
        "top_raw_mnemonics": raw_mnemonics.most_common(40),
        "exclusive_atomic_counts": dict(sorted(exclusive.items())),
        "barrier_counts": dict(sorted(barriers.items())),
        "system_instruction_counts": dict(sorted(system.items())),
        "pc_relative_operand_instructions": pc_relative,
        "fp_control_register_refs": fp_ctrl_refs,
        "simd_fp_family_counts": dict(sorted(simd_fp.items())),
        "simd_fp_instruction_count": sum(simd_fp.values()),
        "doubleword_mem_counts": dict(sorted(doubleword_mem.items())),
        "divide_sqrt_counts": dict(sorted(div_sqrt.items())),
        "switch_table_branch_count": switch_tables,
        "register_indirect_branch_count": reg_indirect_branch,
        "symbol_stub_call_sites": comment_calls,
        "stub_call_counts_selected": {
            k: v
            for k, v in sorted(stub_calls.items())
            if (
                "Unwind_SjLj" in k
                or "cxa" in k
                or "exception" in k
                or "personality" in k
                or "setjmp" in k
                or "longjmp" in k
                or "stack_chk" in k
                or k in {"_mprotect", "_vm_protect", "_mmap", "_munmap", "_dlopen", "_dlsym", "_syscall", "_sysctl", "_pthread_create"}
            )
        },
        "stub_call_top20": stub_calls.most_common(20),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--disasm",
        default="local_inputs/analysis/text_disasm.txt",
        help="local objdump text output (ignored local_inputs only)",
    )
    parser.add_argument(
        "--out",
        default="local_inputs/manifests/hazard_summary.json",
        help="local ignored summary output",
    )
    parser.add_argument(
        "--arm-functions",
        help="local functions.json from phase1_manifest.py; enables ARM-mode exclusion",
    )
    parser.add_argument(
        "--text-end",
        help="end VA of __TEXT,__text as hex (used with --arm-functions)",
    )
    args = parser.parse_args()
    arm_ranges = None
    if args.arm_functions:
        starts = [
            int(value, 16)
            for value in json.loads(Path(args.arm_functions).read_text(encoding="utf-8"))
        ]
        text_end = int(args.text_end, 16) if args.text_end else None
        arm_ranges = compute_arm_ranges(starts, text_end)
    result = scan(Path(args.disasm), arm_ranges)
    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({k: v for k, v in result.items() if k not in {"top_raw_mnemonics", "stub_call_top20", "simd_fp_family_counts"}}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
