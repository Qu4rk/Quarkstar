"""C emitter for the lifter micro-spike.

Generates a self-contained C program that lifts a decoded Thumb-1 instruction
sequence into a ``void qs_fn(QsCpu *cpu)`` function with explicit flag semantics
(no host-flag dependence), plus a ``main`` that seeds the initial guest state and
prints the final state. The differential test compares this output against the
reference interpreter.
"""

from __future__ import annotations

from . import thumb  # noqa: F401  (re-exported for convenience)


def _cond_c(cond: int) -> str:
    return {
        0x0: "cpu->z",
        0x1: "!cpu->z",
        0x2: "cpu->c",
        0x3: "!cpu->c",
        0x4: "cpu->n",
        0x5: "!cpu->n",
        0x6: "cpu->v",
        0x7: "!cpu->v",
        0x8: "(cpu->c && !cpu->z)",
        0x9: "(!cpu->c || cpu->z)",
        0xA: "(cpu->n == cpu->v)",
        0xB: "(cpu->n != cpu->v)",
        0xC: "(!cpu->z && (cpu->n == cpu->v))",
        0xD: "(cpu->z || (cpu->n != cpu->v))",
        0xE: "1",
    }[cond]


def _emit_instr(i: dict) -> str:
    op = i["op"]
    r = lambda n: f"cpu->r[{n}]"  # noqa: E731
    if op == "movs":
        val = i["imm8"]
        return (
            f"{r(i['rd'])} = {val}u; "
            f"cpu->n = (uint8_t)(({val}u >> 7) & 1u); "
            f"cpu->z = (uint8_t)({val}u == 0u); "
            f"cpu->c = 0; cpu->v = 0;"
        )
    if op == "cmp_imm":
        return f"(void)qs_add(cpu, {r(i['rn'])}, ~((uint32_t){i['imm8']}) , 1u);"
    if op == "adds_imm":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rn'])}, (uint32_t){i['imm3']}, 0u);"
    if op == "subs_imm":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rn'])}, ~((uint32_t){i['imm3']}), 1u);"
    if op == "adds_reg":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rn'])}, {r(i['rm'])}, 0u);"
    if op == "subs_reg":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rn'])}, ~{r(i['rm'])}, 1u);"
    if op == "adcs":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rd'])}, {r(i['rm'])}, cpu->c);"
    if op == "sbcs":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rd'])}, ~{r(i['rm'])}, cpu->c);"
    if op == "cmp_reg":
        return f"(void)qs_add(cpu, {r(i['rn'])}, ~{r(i['rm'])}, 1u);"
    if op == "lsls":
        shift = i["imm5"]
        if shift == 0:
            return f"{r(i['rd'])} = {r(i['rm'])}; qs_nz(cpu, {r(i['rd'])});"
        return (
            f"{r(i['rd'])} = {r(i['rm'])} << {shift}u; "
            f"cpu->c = (uint8_t)(({r(i['rm'])} >> {32 - shift}u) & 1u); "
            f"qs_nz(cpu, {r(i['rd'])});"
        )
    if op == "lsrs":
        shift = i["imm5"]
        if shift == 0:
            return (
                f"{r(i['rd'])} = 0u; cpu->c = (uint8_t)(({r(i['rm'])} >> 31u) & 1u); "
                f"qs_nz(cpu, {r(i['rd'])});"
            )
        return (
            f"{r(i['rd'])} = {r(i['rm'])} >> {shift}u; "
            f"cpu->c = (uint8_t)(({r(i['rm'])} >> {shift - 1}u) & 1u); "
            f"qs_nz(cpu, {r(i['rd'])});"
        )
    if op == "asrs":
        shift = i["imm5"]
        if shift == 0:
            return (
                f"{r(i['rd'])} = (int32_t){r(i['rm'])} < 0 ? 0xffffffffu : 0u; "
                f"cpu->c = (uint8_t)(({r(i['rm'])} >> 31u) & 1u); qs_nz(cpu, {r(i['rd'])});"
            )
        return (
            f"{r(i['rd'])} = (uint32_t)((int32_t){r(i['rm'])} >> {shift}); "
            f"cpu->c = (uint8_t)(({r(i['rm'])} >> {shift - 1}u) & 1u); "
            f"qs_nz(cpu, {r(i['rd'])});"
        )
    if op == "ldr":
        return f"{r(i['rd'])} = qs_ld32(cpu->r[{i['rn']}] + {i['imm5'] * 4}u);"
    if op == "str":
        return f"qs_st32(cpu->r[{i['rn']}] + {i['imm5'] * 4}u, {r(i['rd'])});"
    raise ValueError(f"cannot emit op {op!r}")


def emit_fn(instrs: list[dict]) -> str:
    """Emit the body of ``void qs_fn(QsCpu *cpu)``."""
    lines = []
    for i in instrs:
        lines.append(f"L_{i['addr']}:")
        if i["op"] == "bx":
            lines.append(f"    cpu->r[15] = cpu->r[{i['rm']}] & ~1u;")
            lines.append("    return;")
        elif i["op"] == "b":
            if i["cond"] == 0xE:
                lines.append(f"    goto L_{i['target']};")
            else:
                lines.append(f"    if ({_cond_c(i['cond'])}) goto L_{i['target']};")
        else:
            lines.append(f"    {_emit_instr(i)}")
    return "\n".join(lines)


_PROLOGUE = r"""#include <stdint.h>
#include <stdio.h>

typedef struct { uint32_t r[16]; uint8_t n, z, c, v; } QsCpu;
static uint8_t mem[ARENA];

static void qs_nz(QsCpu *c, uint32_t x) {
    c->n = (uint8_t)((x >> 31) & 1u);
    c->z = (uint8_t)(x == 0u);
}

static uint32_t qs_add(QsCpu *c, uint32_t a, uint32_t b, uint32_t cin) {
    uint64_t s = (uint64_t)a + (uint64_t)b + (uint64_t)cin;
    uint32_t res = (uint32_t)s;
    c->n = (uint8_t)((res >> 31) & 1u);
    c->z = (uint8_t)(res == 0u);
    c->c = (uint8_t)((s >> 32) & 1u);
    c->v = (uint8_t)((((uint32_t)((((a & 0x7fffffffu) + (b & 0x7fffffffu) + cin) >> 31))) ^ c->c) & 1u);
    return res;
}

static uint32_t qs_ld32(uint32_t a) {
    return (uint32_t)mem[a] | ((uint32_t)mem[a + 1] << 8) |
           ((uint32_t)mem[a + 2] << 16) | ((uint32_t)mem[a + 3] << 24);
}

static void qs_st32(uint32_t a, uint32_t v) {
    mem[a] = (uint8_t)(v & 0xffu);
    mem[a + 1] = (uint8_t)((v >> 8) & 0xffu);
    mem[a + 2] = (uint8_t)((v >> 16) & 0xffu);
    mem[a + 3] = (uint8_t)((v >> 24) & 0xffu);
}

static uint32_t qs_fnv(void) {
    uint32_t h = 0x811c9dc5u;
    for (uint32_t i = 0; i < ARENA; i++) { h ^= mem[i]; h *= 0x01000193u; }
    return h;
}
"""


def emit_c_program(
    instrs: list[dict],
    regs: dict[int, int],
    flags: tuple[int, int, int, int],
    mem_words: dict[int, int],
    arena_size: int = 65536,
) -> str:
    """Emit a complete C program with the lifted function and a runner main."""
    body = _PROLOGUE.replace("ARENA", str(arena_size))
    body += "\nvoid qs_fn(QsCpu *cpu) {\n"
    body += emit_fn(instrs)
    body += "\n}\n\nint main(void) {\n"
    body += "    QsCpu cpu;\n    memset(cpu.r, 0, sizeof cpu.r);\n"
    body += "    memset(mem, 0, sizeof mem);\n"
    for rn, val in regs.items():
        body += f"    cpu.r[{rn}] = {val}u;\n"
    n, z, c, v = flags
    body += f"    cpu.n = {n}u; cpu.z = {z}u; cpu.c = {c}u; cpu.v = {v}u;\n"
    for addr, val in mem_words.items():
        body += f"    qs_st32({addr}u, {val}u);\n"
    body += "    qs_fn(&cpu);\n"
    body += "    for (int i = 0; i < 16; i++) printf(\"%08x \", cpu.r[i]);\n"
    body += '    printf("\\n");\n'
    body += '    printf("%u %u %u %u\\n", cpu.n, cpu.z, cpu.c, cpu.v);\n'
    body += '    printf("%08x\\n", qs_fnv());\n'
    body += "    return 0;\n}\n"
    # memset is used, so include string.h.
    return body.replace("#include <stdint.h>", "#include <stdint.h>\n#include <string.h>")
