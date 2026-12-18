"""AAPCS32 (base standard / softfp) argument & result assignment — reference model.

Encodes the calling convention the game binary actually uses, derived
empirically by cross-compiling synthetic A32 fixtures with clang
(``--target=armv7-apple-ios``) and reading the emitted assembly. This is the
ground truth for the QsRuntime guest<->host bridge: given a signature it says
where each argument lives in guest state (r0-r3 plus the stack) and where the
result goes (r0 / r0:r1 / a hidden ``sret`` pointer).

Verified facts (see ``tests/abi/fixtures/``, ``tests/abi/check_compiler.py``,
and ``docs/ADR/ADR-0003-abi-guest-memory-exception-model.md``):

* **softfp** — floats and doubles travel in core registers (or the stack), never
  in VFP/NEON registers. HFA (homogeneous floating-point aggregate) placement in
  VFP registers does **not** apply to this binary.
* Fundamental 64-bit values (``long long``, ``double``) start in an *even*
  register pair (r0:r1 or r2:r3) or an 8-byte-aligned stack slot.
* Composite arguments are **tight-packed**: their members are flattened to
  4-byte words with no internal padding and no even-register alignment, assigned
  left-to-right into r0-r3 then the stack.
* Composite results > 4 bytes are returned via a hidden ``sret`` pointer in r0
  (shifting real arguments right); fundamental 64-bit results return in r0:r1.

Scope: non-variadic C functions. Variadic calls marshal the *named* arguments
with the same rules and save r0-r3 into a register-save area on the stack for
the anonymous arguments (documented in the ADR).
"""

from __future__ import annotations

from typing import List, Optional, Tuple

# ---------------------------------------------------------------------------
# Type model
# ---------------------------------------------------------------------------
# A type is a tuple ``(words, align8, members)``:
#   * fundamental word  (int, float, pointer, char, short, bool, enum): (1, False, None)
#   * fundamental dword (long long, double):                          (2, True,  None)
#   * composite          (struct/union/array):                        (n, align8?, (members...))
# For a composite, ``words`` is the tight flattening of its members (no internal
# padding); ``align8`` records its natural alignment for documentation only —
# assignment never rounds composites to even registers.


def word(name: str = "int") -> Tuple[int, bool, None]:
    """A fundamental 4-byte type (int/float/pointer/char/short/bool/enum)."""
    return (1, False, None)


def dword(name: str = "long long") -> Tuple[int, bool, None]:
    """A fundamental 8-byte type (long long / double)."""
    return (2, True, None)


def composite(*members: Tuple[int, bool, Optional[tuple]]) -> Tuple[int, bool, tuple]:
    """A struct/union/array, flattened to its members (tight pack)."""
    words = sum(m[0] for m in members)
    align8 = any(m[1] for m in members)
    return (words, align8, members)


def is_composite(t: Tuple[int, bool, Optional[tuple]]) -> bool:
    return t[2] is not None


def is_fundamental_dword(t: Tuple[int, bool, Optional[tuple]]) -> bool:
    return (not is_composite(t)) and t[0] == 2


# ---------------------------------------------------------------------------
# Argument assignment
# ---------------------------------------------------------------------------

# Location tuples:
#   ('sret',)                        result pointer in r0 (hidden return slot)
#   ('reg', r0_index, words)         entirely in r0-r3, starting at r0_index
#   ('stack', byte_off, words)       entirely on the stack
#   ('split', r0_index, nreg, byte_off, nstack)   registers then stack
Location = Tuple


def assign_arguments(
    types: List[Tuple[int, bool, Optional[tuple]]], sret: bool = False
) -> Tuple[List[Location], int]:
    """Assign arguments to core registers and the stack.

    Returns ``(locations, stack_bytes)`` where ``stack_bytes`` is the total
    stack area consumed by arguments (in bytes, relative to the guest SP at
    function entry). Stack byte offsets inside locations use the same base.
    """
    ncrn = 0  # next core register number (0=r0 .. 4=none left)
    nsaa = 0  # next stack argument address, bytes relative to entry SP
    locations: List[Location] = []
    if sret:
        # AAPCS rule A.4: a memory result takes r0 and shifts NCRN to r1.
        locations.append(("sret",))
        ncrn = 1
    for t in types:
        words = t[0]
        align8 = is_fundamental_dword(t)
        # Rule C.3: a fundamental 64-bit value starts in an even register.
        if align8 and ncrn < 4 and ncrn % 2 == 1:
            ncrn += 1
        if ncrn < 4:
            if ncrn + words <= 4:
                locations.append(("reg", ncrn, words))
                ncrn += words
            else:
                # Rule C.5: split between the remaining registers and the stack.
                nreg = 4 - ncrn
                nstack = words - nreg
                locations.append(("split", ncrn, nreg, nsaa, nstack))
                ncrn = 4
                nsaa += nstack * 4
        else:
            if align8:
                # Rule C.7: an 8-byte-aligned value on the stack is double-word aligned.
                nsaa = (nsaa + 7) & ~7
            locations.append(("stack", nsaa, words))
            nsaa += words * 4
    return locations, nsaa


def assign_result(t: Tuple[int, bool, Optional[tuple]]) -> str:
    """Return where a function result lives: ``'r0'``, ``'r0r1'``, or ``'sret'``."""
    if is_composite(t):
        return "r0" if t[0] <= 1 else "sret"
    return "r0" if t[0] == 1 else "r0r1"
