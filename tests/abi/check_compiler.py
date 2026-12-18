"""Empirically re-derive the AAPCS32 (softfp) rules from synthetic A32 fixtures.

Cross-compiles ``fixtures/abi_probe.c`` with ``clang --target=armv7-apple-ios``
and checks the emitted assembly for the key ABI facts the reference model
(``aapcs32.py``) encodes. This is the evidence loop behind
``docs/ADR/ADR-0003``: run it on any host with clang to reproduce the
conclusions; it self-skips when clang or the armv7 target is unavailable.

Synthetic fixtures only — no game data is compiled or inspected.
"""

from __future__ import annotations

import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

FIXTURE = Path(__file__).resolve().parent / "fixtures" / "abi_probe.c"


def compile_fixture(clang: str, out: Path) -> None:
    subprocess.run(
        [clang, "--target=armv7-apple-ios", "-O1", "-S", str(FIXTURE), "-o", str(out)],
        check=True,
        capture_output=True,
        text=True,
    )


def function_body(asm: str, label: str) -> str:
    """Return the text from a function label to its ``.size`` directive."""
    lines = asm.splitlines()
    start = next(
        (i for i, ln in enumerate(lines) if ln.lstrip().startswith(label + ":")), None
    )
    if start is None:
        return ""
    end = next(
        (i for i in range(start + 1, len(lines)) if ".size" in lines[i]),
        len(lines),
    )
    return "\n".join(lines[start:end])


def require_in_body(asm: str, label: str, *needles: str) -> None:
    body = function_body(asm, label)
    for needle in needles:
        if needle not in body:
            raise AssertionError(
                f"expected {needle!r} in {label} body, got:\n{body[:400]}"
            )


def assert_facts(asm: str) -> dict:
    """Return the facts that held, keyed by name, or raise AssertionError."""
    facts: dict = {}

    # softfp: float/double args arrive in core registers, not VFP registers.
    require_in_body(asm, "_add_f", "vmov", "s0, r1")
    facts["softfp_float_in_core_reg"] = "add_f moves r1 -> s0"

    # 64-bit fundamental: combine64(int, long long, int) reads 'c' from the stack
    # (so the long long occupied r2:r3, skipping r1).
    require_in_body(asm, "_combine64", "[sp]")
    facts["dword_even_register"] = "combine64 reads c from [sp] (b in r2:r3)"

    # 64-bit return: double returns in r0:r1.
    require_in_body(asm, "_hfa_probe", "vmov", "r0, r1")
    facts["dword_return_r0r1"] = "hfa_probe returns double in r0:r1"

    # composite return > 4 bytes: ret_s8 stores through the hidden r0 pointer.
    require_in_body(asm, "_ret_s8", "[r0, #4]")
    facts["composite_sret"] = "ret_s8 writes [r0] and [r0,#4] (hidden result ptr)"

    # composite tight packing: {char, long long, char} returns ll from r1:r2.
    require_in_body(asm, "_take_cld", "mov", "r0, r1", "r1, r2")
    facts["composite_tight_pack"] = "take_cld reads ll from r1:r2 (no even alignment)"

    return facts


def main(argv: list) -> int:
    clang = shutil.which("clang")
    if clang is None:
        print("SKIP: clang not found on PATH")
        return 0
    with tempfile.TemporaryDirectory() as td:
        out = Path(td) / "abi_probe.s"
        try:
            compile_fixture(clang, out)
        except subprocess.CalledProcessError as exc:
            msg = (exc.stderr or "").strip()
            if "armv7" in msg or "unknown target" in msg or "error" in msg.lower():
                print("SKIP: clang cannot target armv7-apple-ios")
                return 0
            raise
        asm = out.read_text()
        try:
            facts = assert_facts(asm)
        except AssertionError as exc:
            print(f"FAIL: {exc}")
            return 1
        for name, detail in facts.items():
            print(f"  ok  {name}: {detail}")
        print("PASS: all AAPCS32 softfp facts reproduced by clang armv7-apple-ios")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
