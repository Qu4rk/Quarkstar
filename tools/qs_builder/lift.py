"""Manifest-driven shard codegen (Phase 3 scaffold).

Turns a binary function manifest (VA, size, code bytes) into C shards using the
repository lifter, plus a generated dispatch/vector host, a VA map for crash
symbolization, and deterministic cache keys. Output is local-only.
"""

from __future__ import annotations

import hashlib
import json
from pathlib import Path

from lifter import emit_c, thumb

LIFTER_VERSION = "qs-lift-p3-1"
DEFAULT_SHARD_SIZE = 200


def fn_symbol(va: int) -> str:
    return f"qs_fn_{va:x}"


def shard_name(index: int) -> str:
    return f"shard_{index:03d}"


def plan_shards(functions: list[dict], shard_size: int = DEFAULT_SHARD_SIZE) -> list[tuple[str, list[dict]]]:
    if shard_size <= 0:
        raise ValueError("shard_size must be positive")
    shards: list[tuple[str, list[dict]]] = []
    for i in range(0, len(functions), shard_size):
        shards.append((shard_name(len(shards)), functions[i : i + shard_size]))
    return shards


def decode_function(fn: dict) -> list[dict]:
    # Decode with the function's guest VA so PC-relative operands and branch
    # targets are absolute guest addresses.
    return thumb.decode(bytes.fromhex(fn["code_hex"]), base_addr=fn["va"])


def shard_source(name: str, functions: list[dict]) -> str:
    lines = [
        "/* Generated locally by Quarkstar qs-lift. Do not commit. */",
        '#include "qs_runtime.h"',
        "",
    ]
    for fn in functions:
        instrs = decode_function(fn)
        lines.append(
            f"/* shard {name} VA 0x{fn['va']:08x} size {fn['size']} */"
        )
        lines.append(f"void {fn_symbol(fn['va'])}(QsCpu *cpu) {{")
        lines.append(emit_c.emit_fn(instrs))
        lines.append("}")
        lines.append("")
    return "\n".join(lines)


def va_map_source(functions: list[dict], shard_of: dict[int, str]) -> str:
    lines = ["# Quarkstar VA map: <hex-va> <symbol> <shard>"]
    for fn in sorted(functions, key=lambda f: f["va"]):
        lines.append(f"{fn['va']:x} {fn_symbol(fn['va'])} {shard_of[fn['va']]}")
    return "\n".join(lines) + "\n"


def driver_source(
    functions: list[dict],
    shard_of: dict[int, str],
    vectors: list[dict],
) -> str:
    out = [
        "/* Generated locally by Quarkstar qs-lift. Do not commit. */",
        "#include <stdio.h>",
        "#include <stdlib.h>",
        "#include <string.h>",
        '#include "qs_runtime.h"',
        '#include "qs_crash.h"',
        "",
    ]
    for fn in functions:
        out.append(f"void {fn_symbol(fn['va'])}(QsCpu *cpu);")
    out.append("")
    out.append("typedef struct { uint32_t va; QsFn fn; } QsEntry;")
    out.append("static const QsEntry qs_entries[] = {")
    for fn in functions:
        out.append(f"    {{0x{fn['va']:08x}u, {fn_symbol(fn['va'])}}},")
    if not functions:
        out.append("    {0u, NULL},")
    out.append("};")
    out.append("")
    out.append(
        """static QsFn qs_lookup(uint32_t va) {
    unsigned i;
    for (i = 0; i < sizeof qs_entries / sizeof qs_entries[0]; i++) {
        if (qs_entries[i].va == va) return qs_entries[i].fn;
    }
    return NULL;
}

static void qs_print_state(uint32_t va, const QsCpu *cpu) {
    int i;
    printf("va=%08x regs=", (unsigned)va);
    for (i = 0; i < 16; i++) printf(i ? ",%08x" : "%08x", (unsigned)cpu->r[i]);
    printf(" flags=%u%u%u%u mem=%08x vfp=", (unsigned)cpu->n, (unsigned)cpu->z,
           (unsigned)cpu->c, (unsigned)cpu->v, (unsigned)qs_arena_cksum());
    for (i = 0; i < 64; i++) {
        uint32_t w;
        memcpy(&w, &cpu->vfp[i * 4], 4);
        printf(i ? ",%08x" : "%08x", (unsigned)w);
    }
    printf("\\n");
}"""
    )
    out.append("")
    out.append("static void qs_run_all(void) {")
    out.append("    QsCpu cpu;")
    out.append("    QsFn fn;")
    out.append("    (void)cpu;")
    out.append("    (void)fn;")
    for idx, vec in enumerate(vectors):
        va = vec["va"]
        out.append(f"    /* vector {idx}: VA 0x{va:08x} shard {shard_of.get(va, '?')} */")
        out.append("    qs_cpu_reset(&cpu);")
        out.append("    memset(qs_arena, 0, sizeof qs_arena);")
        for reg, val in vec.get("regs", []):
            out.append(f"    cpu.r[{int(reg)}] = {int(val) & 0xFFFFFFFF}u;")
        n, z, c, v = [int(x) for x in vec.get("flags", [0, 0, 0, 0])]
        out.append(f"    cpu.n = {n}u; cpu.z = {z}u; cpu.c = {c}u; cpu.v = {v}u;")
        for addr, val in vec.get("mem_words", []):
            out.append(f"    qs_st32({int(addr) & 0xFFFFFFFF}u, {int(val) & 0xFFFFFFFF}u);")
        for widx, bits in vec.get("vfp_words", []):
            out.append(
                f"    {{ uint32_t w = {int(bits) & 0xFFFFFFFF}u; "
                f"memcpy(&cpu.vfp[{int(widx) * 4}], &w, 4); }}"
            )
        out.append(f"    fn = qs_lookup(0x{va:08x}u);")
        out.append("    if (fn != NULL) fn(&cpu);")
        out.append(f"    qs_print_state(0x{va:08x}u, &cpu);")
    out.append("}")
    out.append("")
    out.append(
        """int main(int argc, char **argv) {
    if (argc == 4 && strcmp(argv[1], "--symbolize") == 0) {
        static QsSymbol syms[QS_MAX_SYMBOLS];
        char out[160];
        int n = qs_crash_load_map(argv[2], syms, QS_MAX_SYMBOLS);
        unsigned long pc;
        char *end = NULL;
        if (n < 0) {
            fprintf(stderr, "cannot read map\\n");
            return 2;
        }
        pc = strtoul(argv[3], &end, 16);
        if (end == argv[3]) {
            fprintf(stderr, "bad pc\\n");
            return 2;
        }
        if (qs_crash_format(syms, n, (uint32_t)pc, out, (int)sizeof out) != 0) {
            printf("unmapped 0x%08lx\\n", pc);
            return 1;
        }
        printf("%s\\n", out);
        return 0;
    }
    qs_run_all();
    return 0;
}"""
    )
    return "\n".join(out) + "\n"


def shard_cache_key(fingerprint: str, source: str, cflags: list[str]) -> str:
    h = hashlib.sha256()
    h.update(b"qs-shard/1\0")
    h.update(fingerprint.encode("ascii"))
    h.update(b"\0")
    h.update(LIFTER_VERSION.encode("ascii"))
    h.update(b"\0")
    h.update(" ".join(cflags).encode("utf-8"))
    h.update(b"\0")
    h.update(source.encode("utf-8"))
    return h.hexdigest()[:16]


def manifest_digest(manifest: dict) -> str:
    return hashlib.sha256(
        json.dumps(manifest, sort_keys=True, separators=(",", ":")).encode("utf-8")
    ).hexdigest()
