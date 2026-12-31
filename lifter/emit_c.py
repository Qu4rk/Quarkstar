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
        0x8: "cpu->c && !cpu->z",
        0x9: "!cpu->c || cpu->z",
        0xA: "cpu->n == cpu->v",
        0xB: "cpu->n != cpu->v",
        0xC: "!cpu->z && cpu->n == cpu->v",
        0xD: "cpu->z || cpu->n != cpu->v",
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
    if op == "adds_imm8":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rd'])}, (uint32_t){i['imm8']}, 0u);"
    if op == "subs_imm8":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rd'])}, ~((uint32_t){i['imm8']}), 1u);"
    if op == "adds_imm":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rn'])}, (uint32_t){i['imm3']}, 0u);"
    if op == "subs_imm":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rn'])}, ~((uint32_t){i['imm3']}), 1u);"
    if op == "adds_reg":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rn'])}, {r(i['rm'])}, 0u);"
    if op == "subs_reg":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rn'])}, ~{r(i['rm'])}, 1u);"
    if op == "ands":
        return f"{r(i['rd'])} = {r(i['rd'])} & {r(i['rm'])}; qs_nz(cpu, {r(i['rd'])});"
    if op == "eors":
        return f"{r(i['rd'])} = {r(i['rd'])} ^ {r(i['rm'])}; qs_nz(cpu, {r(i['rd'])});"
    if op == "orrs":
        return f"{r(i['rd'])} = {r(i['rd'])} | {r(i['rm'])}; qs_nz(cpu, {r(i['rd'])});"
    if op == "bics":
        return f"{r(i['rd'])} = {r(i['rd'])} & ~{r(i['rm'])}; qs_nz(cpu, {r(i['rd'])});"
    if op == "mvns":
        return f"{r(i['rd'])} = ~{r(i['rm'])}; qs_nz(cpu, {r(i['rd'])});"
    if op == "muls":
        return f"{r(i['rd'])} = {r(i['rd'])} * {r(i['rm'])}; qs_nz(cpu, {r(i['rd'])});"
    if op == "tst":
        return f"qs_nz(cpu, {r(i['rd'])} & {r(i['rm'])});"
    if op == "rsbs":
        return f"{r(i['rd'])} = qs_add(cpu, 0u, ~{r(i['rm'])}, 1u);"
    if op == "cmn":
        return f"(void)qs_add(cpu, {r(i['rd'])}, {r(i['rm'])}, 0u);"
    if op == "adcs":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rd'])}, {r(i['rm'])}, cpu->c);"
    if op == "sbcs":
        return f"{r(i['rd'])} = qs_add(cpu, {r(i['rd'])}, ~{r(i['rm'])}, cpu->c);"
    if op == "cmp_reg":
        return f"(void)qs_add(cpu, {r(i['rn'])}, ~{r(i['rm'])}, 1u);"
    if op == "lsls_reg":
        return f"{r(i['rd'])} = qs_lsls_reg(cpu, {r(i['rd'])}, {r(i['rm'])});"
    if op == "lsrs_reg":
        return f"{r(i['rd'])} = qs_lsrs_reg(cpu, {r(i['rd'])}, {r(i['rm'])});"
    if op == "asrs_reg":
        return f"{r(i['rd'])} = qs_asrs_reg(cpu, {r(i['rd'])}, {r(i['rm'])});"
    if op == "rors":
        return f"{r(i['rd'])} = qs_rors_reg(cpu, {r(i['rd'])}, {r(i['rm'])});"
    if op == "add_hi":
        if i["rm"] == 15:
            return f"{r(i['rd'])} += 0x{(i['addr'] + 4) & 0xFFFFFFFF:08x}u;"
        return f"{r(i['rd'])} += {r(i['rm'])};"
    if op == "cmp_hi":
        if i["rm"] == 15:
            return (
                f"(void)qs_add(cpu, {r(i['rd'])}, "
                f"~0x{(i['addr'] + 4) & 0xFFFFFFFF:08x}u, 1u);"
            )
        return f"(void)qs_add(cpu, {r(i['rd'])}, ~{r(i['rm'])}, 1u);"
    if op == "mov_hi":
        if i["rm"] == 15:
            return f"{r(i['rd'])} = 0x{(i['addr'] + 4) & 0xFFFFFFFF:08x}u;"
        return f"{r(i['rd'])} = {r(i['rm'])};"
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
    if op == "ldr_literal":
        addr = f"(((uint32_t){i['addr']}u + 4u) & ~3u) + {i['imm8'] * 4}u"
        return f"{r(i['rd'])} = qs_ld32({addr});"
    if op == "ldr_wide_literal":
        return f"{r(i['rd'])} = qs_ld32({i['target']}u);"
    if op in ("ldr_reg", "str_reg", "ldrb_reg", "strb_reg", "ldrh_reg", "strh_reg"):
        addr = f"{r(i['rb'])} + {r(i['ro'])}"
        if op == "ldr_reg":
            return f"{r(i['rd'])} = qs_ld32({addr});"
        if op == "str_reg":
            return f"qs_st32({addr}, {r(i['rd'])});"
        if op == "ldrb_reg":
            return f"{r(i['rd'])} = qs_ld8({addr});"
        if op == "strb_reg":
            return f"qs_st8({addr}, {r(i['rd'])});"
        if op == "ldrh_reg":
            return f"{r(i['rd'])} = qs_ld16({addr});"
        return f"qs_st16({addr}, {r(i['rd'])});"
    if op in ("ldrb_imm", "strb_imm"):
        addr = f"{r(i['rb'])} + {i['imm5']}u"
        if op == "ldrb_imm":
            return f"{r(i['rd'])} = qs_ld8({addr});"
        return f"qs_st8({addr}, {r(i['rd'])});"
    if op in ("ldrh_imm", "strh_imm"):
        addr = f"{r(i['rb'])} + {i['imm5'] * 2}u"
        if op == "ldrh_imm":
            return f"{r(i['rd'])} = qs_ld16({addr});"
        return f"qs_st16({addr}, {r(i['rd'])});"
    if op in ("ldr_sp", "str_sp"):
        addr = f"cpu->r[13] + {i['imm8'] * 4}u"
        if op == "ldr_sp":
            return f"{r(i['rd'])} = qs_ld32({addr});"
        return f"qs_st32({addr}, {r(i['rd'])});"
    if op in ("ldrsb_reg", "ldrsh_reg"):
        addr = f"{r(i['rb'])} + {r(i['ro'])}"
        fn = "qs_ld8s" if op == "ldrsb_reg" else "qs_ld16s"
        return f"{r(i['rd'])} = {fn}({addr});"
    if op == "addw":
        if i["rn"] == 15:
            return (f"{r(i['rd'])} = ((((uint32_t){i['addr']}u + 4u) & ~3u) "
                    f"+ {i['imm12']}u);")
        return f"{r(i['rd'])} = {r(i['rn'])} + {i['imm12']}u;"
    if op == "subw":
        if i["rn"] == 15:
            return (f"{r(i['rd'])} = ((((uint32_t){i['addr']}u + 4u) & ~3u) "
                    f"- {i['imm12']}u);")
        return f"{r(i['rd'])} = {r(i['rn'])} - {i['imm12']}u;"
    if op == "dp_imm":
        mdop = i["mdop"]
        s = i["s"]
        rd = i["rd"]
        rn = i["rn"]
        imm = i["imm32"]
        carry = i["carry"]
        if mdop in (0, 1, 2, 3, 4):
            if mdop == 2 and rn == 15:
                expr = f"{imm}u"
            elif mdop == 3 and rn == 15:
                expr = f"(uint32_t)~{imm}u"
            else:
                a = r(rn)
                expr = {
                    0: f"{a} & {imm}u",
                    1: f"{a} & ~{imm}u",
                    2: f"{a} | {imm}u",
                    3: f"({a} | ~{imm}u)",
                    4: f"{a} ^ {imm}u",
                }[mdop]
            parts = [f"uint32_t res = {expr};"]
            if rd != 15:
                parts.append(f"{r(rd)} = res;")
            if s:
                flag = "qs_nz(cpu, res);"
                if carry is not None:
                    flag += f" cpu->c = {carry}u;"
                parts.append(flag)
            return "{ " + " ".join(parts) + " }"
        a = r(rn)
        if s:
            if mdop == 8:
                call = f"qs_add(cpu, {a}, {imm}u, 0u)"
            elif mdop == 10:
                call = f"qs_add(cpu, {a}, {imm}u, cpu->c)"
            elif mdop == 11:
                call = f"qs_add(cpu, {a}, ~{imm}u, cpu->c)"
            elif mdop == 13:
                call = f"qs_add(cpu, {a}, ~{imm}u, 1u)"
            else:
                call = f"qs_add(cpu, {imm}u, ~{a}, 1u)"
            if rd == 15:
                return f"(void)({call});"
            return f"{r(rd)} = {call};"
        if mdop == 8:
            expr = f"{a} + {imm}u"
        elif mdop == 10:
            expr = f"{a} + {imm}u + cpu->c"
        elif mdop == 11:
            expr = f"{a} + ~{imm}u + cpu->c"
        elif mdop == 13:
            expr = f"{a} - {imm}u"
        else:
            expr = f"{imm}u - {a}"
        if rd == 15:
            return "(void)0;"
        return f"{r(rd)} = {expr};"
    if op in ("pkhbt", "pkhtb"):
        rd, rn, rm, imm = i["rd"], i["rn"], i["rm"], i["imm"]
        if op == "pkhbt":
            expr = f"({r(rn)} & 0xFFFFu) | (({r(rm)} << {imm}u) & 0xFFFF0000u)"
        elif imm == 0:
            expr = (
                f"({r(rn)} & 0xFFFF0000u) | "
                f"((({r(rm)} & 0x80000000u) ? 0xFFFFu : 0u))"
            )
        else:
            expr = (
                f"({r(rn)} & 0xFFFF0000u) | "
                f"(((uint32_t)((int32_t){r(rm)} >> {imm})) & 0xFFFFu)"
            )
        if rd == 15:
            return f"(void)({expr});"
        return f"{r(rd)} = {expr};"
    if op == "dp_reg":
        mdop = i["mdop"]
        s = i["s"]
        rd = i["rd"]
        rn = i["rn"]
        rm = i["rm"]
        st = i["shift_type"]
        amt = i["shift_amount"]
        parts = [
            "uint32_t cc;",
            f"uint32_t op2 = qs_shift_c({r(rm)}, {st}u, {amt}u, cpu->c, &cc);",
        ]
        if mdop in (0, 1, 2, 3, 4):
            if mdop == 2 and rn == 15:
                expr = "op2"
            elif mdop == 3 and rn == 15:
                expr = "(uint32_t)~op2"
            else:
                a = r(rn)
                expr = {
                    0: f"{a} & op2",
                    1: f"{a} & ~op2",
                    2: f"{a} | op2",
                    3: f"({a} | ~op2)",
                    4: f"{a} ^ op2",
                }[mdop]
            parts.append(f"uint32_t res = {expr};")
            if rd != 15:
                parts.append(f"{r(rd)} = res;")
            if s:
                parts.append("qs_nz(cpu, res); cpu->c = cc;")
            else:
                if rd == 15:
                    parts.append("(void)res;")
                parts.append("(void)cc;")
            return "{ " + " ".join(parts) + " }"
        a = r(rn)
        if s:
            parts.append("(void)cc;")
            if mdop == 8:
                call = f"qs_add(cpu, {a}, op2, 0u)"
            elif mdop == 10:
                call = f"qs_add(cpu, {a}, op2, cpu->c)"
            elif mdop == 11:
                call = f"qs_add(cpu, {a}, ~op2, cpu->c)"
            elif mdop == 13:
                call = f"qs_add(cpu, {a}, ~op2, 1u)"
            else:
                call = f"qs_add(cpu, op2, ~{a}, 1u)"
            if rd == 15:
                parts.append(f"(void)({call});")
            else:
                parts.append(f"{r(rd)} = {call};")
        else:
            parts.append("(void)cc;")
            if mdop == 8:
                expr = f"{a} + op2"
            elif mdop == 10:
                expr = f"{a} + op2 + cpu->c"
            elif mdop == 11:
                expr = f"{a} + ~op2 + cpu->c"
            elif mdop == 13:
                expr = f"{a} - op2"
            else:
                expr = f"op2 - {a}"
            if rd == 15:
                parts.append("(void)0;")
            else:
                parts.append(f"{r(rd)} = {expr};")
        return "{ " + " ".join(parts) + " }"
    if op == "shift_reg":
        rd = i["rd"]
        call = (
            f"uint32_t res = qs_shift_reg(cpu, {i['shift_type']}u, "
            f"{r(i['rn'])}, {r(i['rm'])}, {i['s']}u);"
        )
        if rd == 15:
            return "{ " + call + " (void)res; }"
        return "{ " + call + f" {r(rd)} = res; }}"
    if op == "ext":
        kind = i["kind"]
        rm = r(i["rm"])
        if i.get("rotate", 0):
            rm = f"qs_ror32({rm}, {i['rotate'] * 8}u)"
        base = "0u" if i["rn"] == 15 else r(i["rn"])
        expr = {
            "sxtab": f"qs_sx8({rm})", "sxtb": f"qs_sx8({rm})",
            "uxtab": f"({rm} & 0xffu)", "uxtb": f"({rm} & 0xffu)",
            "sxtah": f"qs_sx16({rm})", "sxth": f"qs_sx16({rm})",
            "uxtah": f"({rm} & 0xffffu)", "uxth": f"({rm} & 0xffffu)",
            "sxtb16": f"((qs_sx8({rm} >> 16) & 0xffffu) << 16) | (qs_sx8({rm}) & 0xffffu)",
            "uxtb16": f"(({rm} >> 16) & 0xff00u) | ({rm} & 0xffu)",
        }[kind]
        return f"{r(i['rd'])} = {base} + {expr};"
    if op == "rev":
        fn = {
            "rev": "qs_rev32", "rev16": "qs_rev16",
            "rbit": "qs_rbit", "revsh": "qs_revsh",
        }[i["kind"]]
        return f"{r(i['rd'])} = {fn}({r(i['rm'])});"
    if op == "ldrex":
        return (
            f"{r(i['rt'])} = qs_excl_load(cpu, ({r(i['rn'])} + {i['imm']}u), 4u);"
        )
    if op == "strex":
        return (
            f"{r(i['rd'])} = qs_excl_store(cpu, ({r(i['rn'])} + {i['imm']}u), {r(i['rt'])}, 4u);"
        )
    if op in ("ldrexb", "ldrexh"):
        size = 1 if op == "ldrexb" else 2
        return f"{r(i['rt'])} = qs_excl_load(cpu, {r(i['rn'])}, {size}u);"
    if op in ("strexb", "strexh"):
        size = 1 if op == "strexb" else 2
        return f"{r(i['rd'])} = qs_excl_store(cpu, {r(i['rn'])}, {r(i['rt'])}, {size}u);"
    if op == "ldrexd":
        return (
            "{ uint32_t lo, hi; uint32_t a = " + r(i["rn"]) + "; "
            "qs_excl_load8(cpu, a, &lo, &hi); "
            f"{r(i['rt'])} = lo; {r(i['rt2'])} = hi; }} "
        )
    if op == "strexd":
        return (
            "{ uint32_t a = " + r(i["rn"]) + "; uint32_t lo = " + r(i["rt"])
            + "; uint32_t hi = " + r(i["rt2"]) + "; "
            f"{r(i['rd'])} = qs_excl_store8(cpu, a, lo, hi); }}"
        )
    if op == "clrex":
        return "cpu->excl_valid = 0;"
    if op in ("dmb", "dsb", "isb"):
        return "/* barrier */"
    if op == "vmrs":
        rt = i["rt"]
        if rt == 15:
            return ("{ uint32_t w = cpu->fpscr; cpu->n = (uint8_t)((w >> 31) & 1u); "
                    "cpu->z = (uint8_t)((w >> 30) & 1u); cpu->c = (uint8_t)((w >> 29) & 1u); "
                    "cpu->v = (uint8_t)((w >> 28) & 1u); }")
        return f"cpu->r[{rt}] = qs_fpscr_read(cpu);"
    if op == "vmsr":
        rt = i["rt"]
        return f"qs_fpscr_write(cpu, cpu->r[{rt}]);"
    if op in ("vmov_s_r", "vmov_r_s"):
        sn, rt = i["sn"], i["rt"]
        if op == "vmov_s_r":
            return f"{{ uint32_t w = cpu->r[{rt}]; memcpy(&cpu->vfp[{sn * 4}u], &w, 4); }}"
        return f"{{ uint32_t w; memcpy(&w, &cpu->vfp[{sn * 4}u], 4); cpu->r[{rt}] = w; }}"
    if op in ("vmov_d_lane_r", "vmov_r_d_lane",
              "vmov_d16_lane_r", "vmov_r_d16_lane",
              "vmov_d8_lane_r", "vmov_r_d8_lane"):
        width = 32 if op in ("vmov_d_lane_r", "vmov_r_d_lane") else (16 if "16" in op else 8)
        nbytes = width // 8
        vd, idx, rt = i["vd"], i["index"], i["rt"]
        if op.startswith("vmov_d"):
            return f"qs_vfp_set_lane(cpu, {vd}u, {idx}u, {nbytes}u, cpu->r[{rt}]);"
        return f"cpu->r[{rt}] = qs_vfp_get_lane(cpu, {vd}u, {idx}u, {nbytes}u);"
    if op == "vdup_core":
        return (f"qs_vdup_core(cpu, {i['vd']}u, cpu->r[{i['rt']}], "
                f"{i['bits']}u, {i['q']}u);")
    if op in ("vmov_f32", "vmov_f64"):
        vd, vm = i["vd"], i["vm"]
        width = 8 if op == "vmov_f64" else 4
        return (f"{{ if ({vd}u != {vm}u) memcpy(&cpu->vfp[{vd * width}u], "
                f"&cpu->vfp[{vm * width}u], {width}); }}")
    if op == "vmov_f32_imm":
        vd = i["vd"]
        return (f"{{ uint32_t w = 0x{i['bits'] & 0xFFFFFFFF:08x}u; "
                f"memcpy(&cpu->vfp[{vd * 4}u], &w, 4); }}")
    if op == "vmov_f64_imm":
        vd = i["vd"]
        bits = i["bits"]
        lo = bits & 0xFFFFFFFF
        hi = (bits >> 32) & 0xFFFFFFFF
        return (f"{{ uint32_t w0 = 0x{lo:08x}u, w1 = 0x{hi:08x}u; "
                f"memcpy(&cpu->vfp[{vd * 8}u], &w0, 4); "
                f"memcpy(&cpu->vfp[{vd * 8 + 4}u], &w1, 4); }}")
    if op in ("vneg_f32", "vabs_f32", "vneg_f64", "vabs_f64"):
        return f"{op.replace('vneg', 'qs_vneg').replace('vabs', 'qs_vabs')}(cpu, {i['vd']}u, {i['vm']}u);"
    if op in ("vmov_d_rr", "vmov_rr_d"):
        vd, rt, rt2 = i["vd"], i["rt"], i["rt2"]
        if op == "vmov_d_rr":
            return (
                f"{{ uint32_t w0 = cpu->r[{rt}], w1 = cpu->r[{rt2}]; "
                f"memcpy(&cpu->vfp[{vd * 8}u], &w0, 4); "
                f"memcpy(&cpu->vfp[{vd * 8 + 4}u], &w1, 4); }}"
            )
        return (
            f"{{ uint32_t w0, w1; memcpy(&w0, &cpu->vfp[{vd * 8}u], 4); "
            f"memcpy(&w1, &cpu->vfp[{vd * 8 + 4}u], 4); "
            f"cpu->r[{rt}] = w0; cpu->r[{rt2}] = w1; }}"
        )
    if op in ("vldr_f32", "vldr_f64", "vstr_f32", "vstr_f64"):
        rn = i["rn"]
        elem = 8 if op.endswith("f64") else 4
        base = f"((({i['addr']}u + 4u) & ~3u))" if rn == 15 else r(rn)
        imm = i["imm"]
        delta = f" + {imm}u" if imm >= 0 else f" - {-imm}u"
        load = 1 if op.startswith("vldr") else 0
        return (
            "{ uint32_t a = " + base + delta + "; "
            f"qs_vfp_mem(cpu, a, {i['vd']}u, {elem}u, 1u, {load}u); }}"
        )
    if op in ("vldm", "vstm"):
        rn = i["rn"]
        elem = i["elem"]
        total = elem * i["count"]
        load = 1 if op == "vldm" else 0
        parts = [f"uint32_t base = {r(rn)};"]
        if i["mode"] == "ia":
            parts.append("uint32_t start = base;")
        else:
            parts.append(f"uint32_t start = base - {total}u;")
        parts.append(
            f"qs_vfp_mem(cpu, start, {i['vd']}u, {elem}u, {i['count']}u, {load}u);"
        )
        if i["wback"]:
            if i["mode"] == "ia":
                parts.append(f"{r(rn)} = base + {total}u;")
            else:
                parts.append(f"{r(rn)} = start;")
        return "{ " + " ".join(parts) + " }"
    if op in ("vld1_lane", "vst1_lane"):
        rn = i["rn"]
        rm = i["rm"]
        eb = i["elem_size"] // 8
        load = 1 if op == "vld1_lane" else 0
        parts = [
            f"uint32_t vaddr = cpu->r[{rn}];",
            f"qs_neon_lane(cpu, vaddr, {i['vd']}u, {eb}u, {i['index']}u, {load}u);",
        ]
        if i["wback"]:
            if i["register_index"]:
                parts.append(f"cpu->r[{rn}] = vaddr + cpu->r[{rm}];")
            else:
                parts.append(f"cpu->r[{rn}] = vaddr + {eb}u;")
        return "{ " + " ".join(parts) + " }"
    if op == "vld1_replicate":
        rn = i["rn"]
        rm = i["rm"]
        eb = i["elem_size"] // 8
        count = i.get("count", 1)
        parts = [
            f"uint32_t vaddr = cpu->r[{rn}];",
            f"qs_neon_replicate(cpu, vaddr, {i['vd']}u, {eb}u, {count}u);",
        ]
        if i["wback"]:
            if i["register_index"]:
                parts.append(f"cpu->r[{rn}] = vaddr + cpu->r[{rm}];")
            else:
                parts.append(f"cpu->r[{rn}] = vaddr + {eb}u;")
        return "{ " + " ".join(parts) + " }"
    if op in ("vld1_multi", "vst1_multi"):
        fn = "qs_vld1_multi" if op == "vld1_multi" else "qs_vst1_multi"
        rn = i["rn"]
        rm = i["rm"]
        parts = [
            f"uint32_t vaddr = cpu->r[{rn}];",
            f"{fn}(cpu, vaddr, {i['vd']}u, {i['count']}u);",
        ]
        if i["wback"]:
            if i["register_index"]:
                parts.append(f"cpu->r[{rn}] = vaddr + cpu->r[{rm}];")
            else:
                parts.append(f"cpu->r[{rn}] = vaddr + {8 * i['count']}u;")
        return "{ " + " ".join(parts) + " }"
    if op in ("vld2_multi", "vst2_multi", "vld3_multi", "vst3_multi",
              "vld4_multi", "vst4_multi"):
        rn = i["rn"]
        rm = i["rm"]
        streams = int(op[3])
        total = 8 * streams * i["pairs"]
        load = 1 if op.startswith("vld") else 0
        parts = [
            f"uint32_t vaddr = cpu->r[{rn}];",
            f"qs_neon_struct(cpu, vaddr, {i['vd']}u, {streams}u, {i['spacing']}u, "
            f"{i['pairs']}u, {i['elem_size'] // 8}u, {load}u);",
        ]
        if i["wback"]:
            if i["register_index"]:
                parts.append(f"cpu->r[{rn}] = vaddr + cpu->r[{rm}];")
            else:
                parts.append(f"cpu->r[{rn}] = vaddr + {total}u;")
        return "{ " + " ".join(parts) + " }"
    if op == "movw":
        return f"{r(i['rd'])} = {i['imm16']}u;"
    if op == "movt":
        return (
            f"{r(i['rd'])} = ({r(i['rd'])} & 0xffffu) | "
            f"((uint32_t)({i['imm16']}u) << 16);"
        )
    if op in _DOUBLE_OPS:
        p, w, l = _DOUBLE_OPS[op]
        rn = i["rn"]
        base = f"cpu->r[{rn}]"
        imm = i["imm"]
        delta = f" + {imm}u" if imm >= 0 else f" - {-imm}u"
        parts = []
        if p:
            parts.append(f"uint32_t addr = {base}{delta};")
            if w:
                parts.append(f"cpu->r[{rn}] = addr;")
        else:
            parts.append(f"uint32_t addr = {base};")
            parts.append(f"cpu->r[{rn}] = {base}{delta};")
        if l:
            parts.append("uint32_t lo = qs_ld32(addr); uint32_t hi = qs_ld32(addr + 4u);")
            parts.append(f"{r(i['rt'])} = lo; {r(i['rt2'])} = hi;")
        else:
            parts.append(f"qs_st32(addr, {r(i['rt'])}); qs_st32(addr + 4u, {r(i['rt2'])});")
        return "{ " + " ".join(parts) + " }"
    if op == "arm_parallel":
        kind = {"s": 0, "q": 1, "sh": 2, "u": 3, "uq": 4, "uh": 5}[i["kind"]]
        shape = {"add16": 0, "sub16": 1, "add8": 2, "sub8": 3, "asx": 4, "sax": 5}[i["shape"]]
        return (
            f"qs_arm_parallel(cpu, {i['rd']}u, {i['rn']}u, {i['rm']}u, "
            f"{kind}u, {shape}u);"
        )
    if op == "arm_sel":
        return f"qs_arm_sel(cpu, {i['rd']}u, {i['rn']}u, {i['rm']}u);"
    if op in ("arm_ldr", "arm_str"):
        rd, rn = i["rd"], i["rn"]
        base_expr = f"(((uint32_t){i['addr']}u + 8u))" if rn == 15 else r(rn)
        parts = [f"uint32_t base = {base_expr};"]
        if i.get("rm") is not None:
            parts.append(
                f"uint32_t cc; uint32_t off = qs_shift_c({r(i['rm'])}, "
                f"{i['shift_type']}u, {i['shift_amount']}u, cpu->c, &cc); (void)cc;"
            )
            if i.get("negate"):
                parts.append("off = (uint32_t)(0u - off);")
        else:
            parts.append(f"uint32_t off = {i['imm'] & 0xFFFFFFFF}u;")
        if i["post"]:
            parts.append("uint32_t addr = base;")
            if i["wb"] and rn != 15:
                parts.append(f"{r(rn)} = base + off;")
        else:
            parts.append("uint32_t addr = base + off;")
            if i["wb"] and rn != 15:
                parts.append(f"{r(rn)} = addr;")
        if op == "arm_ldr":
            parts.append(f"{r(rd)} = qs_ld32(addr);")
        else:
            parts.append(f"qs_st32(addr, {r(rd)});")
        return "{ " + " ".join(parts) + " }"
    if op in _WIDE_OPS:
        return _emit_wide_mem(i, i["op"], i["rn"], i["imm"], r(i["rd"]), i["wb"], i["post"])
    if op.endswith("_wide_reg") and op[: -len("_reg")] in _WIDE_OPS:
        size, signed, is_load = _WIDE_OPS[op[: -len("_reg")]]
        addr = f"{r(i['rb'])} + ({r(i['ro'])} << {i['shift']}u)"
        return _emit_wide_access(addr, size, signed, is_load, r(i["rd"]))
    if op == "add_rd_sp":
        return f"{r(i['rd'])} = cpu->r[13] + {i['imm8'] * 4}u;"
    if op == "adr":
        addr = f"(((uint32_t){i['addr']}u + 4u) & ~3u) + {i['imm8'] * 4}u"
        return f"{r(i['rd'])} = {addr};"
    if op == "add_sp":
        return f"cpu->r[13] += {i['imm7'] * 4}u;"
    if op == "sub_sp":
        return f"cpu->r[13] -= {i['imm7'] * 4}u;"
    if op in ("push", "push_w"):
        regs = i["regs"]
        parts = [f"uint32_t sp = cpu->r[13] - {4 * len(regs)}u; cpu->r[13] = sp;"]
        for idx, reg in enumerate(regs):
            parts.append(f"qs_st32(sp + {4 * idx}u, {r(reg)});")
        return "{ " + " ".join(parts) + " }"
    if op in ("pop", "pop_w"):
        regs = i["regs"]
        parts = ["uint32_t sp = cpu->r[13];"]
        for idx, reg in enumerate(regs):
            if reg == 15:
                parts.append(f"uint32_t pc = qs_ld32(sp + {4 * idx}u);")
            else:
                parts.append(f"{r(reg)} = qs_ld32(sp + {4 * idx}u);")
        parts.append(f"cpu->r[13] = sp + {4 * len(regs)}u;")
        if 15 in regs:
            parts.append("cpu->r[15] = pc & ~1u; return;")
        return "{ " + " ".join(parts) + " }"
    if op == "stmia":
        base = r(i["rb"])
        regs = i["regs"]
        parts = [f"uint32_t base = {base};"]
        for idx, reg in enumerate(regs):
            parts.append(f"qs_st32(base + {4 * idx}u, {r(reg)});")
        parts.append(f"{base} = base + {4 * len(regs)}u;")
        return "{ " + " ".join(parts) + " }"
    if op == "ldmia":
        base = r(i["rb"])
        regs = i["regs"]
        parts = [f"uint32_t base = {base};"]
        for idx in range(len(regs)):
            parts.append(f"uint32_t v{idx} = qs_ld32(base + {4 * idx}u);")
        for idx, reg in enumerate(regs):
            parts.append(f"{r(reg)} = v{idx};")
        if i["rb"] not in regs:
            parts.append(f"{base} = base + {4 * len(regs)}u;")
        return "{ " + " ".join(parts) + " }"
    if op == "clz":
        rd, rm = i["rd"], i["rm"]
        return (
            f"{{ uint32_t v = {r(rm)}; uint32_t n = 0; "
            "if (v == 0u) n = 32u; else { while ((v & 0x80000000u) == 0u) { v <<= 1; n++; } } "
            f"{r(rd)} = n; }}"
        )
    if op in ("ubfx", "sbfx", "bfi", "bfc"):
        rd, rn, lsb, width = i["rd"], i["rn"], i["lsb"], i["width"]
        mask = (1 << width) - 1
        if op == "ubfx":
            return f"{r(rd)} = ({r(rn)} >> {lsb}) & {mask:#x}u;"
        if op == "sbfx":
            sign_bit = 1 << (width - 1)
            sign_ext = ((~mask) & 0xFFFFFFFF) if width < 32 else 0
            return (
                f"{{ uint32_t v = ({r(rn)} >> {lsb}) & {mask:#x}u; "
                f"{r(rd)} = (v & {sign_bit:#x}u) ? (v | {sign_ext:#x}u) : v; }}"
            )
        field_mask = ((mask << lsb) & 0xFFFFFFFF)
        if op == "bfc":
            return f"{r(rd)} &= {(~field_mask) & 0xFFFFFFFF:#x}u;"
        return (
            f"{{ uint32_t m = {field_mask:#x}u; "
            f"{r(rd)} = ({r(rd)} & ~m) | (({r(rn)} & {mask:#x}u) << {lsb}); }}"
        )
    if op in ("mul", "mla", "mls"):
        rd, rn, rm, ra = i["rd"], i["rn"], i["rm"], i["ra"]
        if op == "mul":
            return f"{r(rd)} = {r(rn)} * {r(rm)};"
        sign = "-" if op == "mls" else "+"
        return f"{r(rd)} = {r(ra)} {sign} {r(rn)} * {r(rm)};"
    if op in ("smmul", "smmulr", "smmla", "smmlar", "smmls", "smmlsr"):
        rd, rn, rm, ra = i["rd"], i["rn"], i["rm"], i["ra"]
        prod = (
            f"uint64_t prod = (uint64_t)((int64_t)(int32_t){r(rn)} * "
            f"(int64_t)(int32_t){r(rm)}); "
        )
        if op in ("smmls", "smmlsr"):
            res = (
                f"uint64_t res = ((uint64_t)(int64_t)(int32_t){r(ra)} << 32) - prod; "
            )
        elif op in ("smmla", "smmlar"):
            res = (
                f"uint64_t res = ((uint64_t)(int64_t)(int32_t){r(ra)} << 32) + prod; "
            )
        else:
            res = "uint64_t res = prod; "
        rnd = "res += 0x80000000ULL; " if op.endswith("r") else ""
        return (
            "{ " + prod + res + rnd +
            f"{r(rd)} = (uint32_t)(res >> 32); }}"
        )
    if op in ("smulbb", "smulbt", "smultb", "smultt", "smulwb", "smulwt",
              "smlabb", "smlabt", "smlatb", "smlatt", "smlawb", "smlawt"):
        rd, rn, rm, ra = i["rd"], i["rn"], i["rm"], i["ra"]
        if op in ("smulwb", "smulwt", "smlawb", "smlawt"):
            hv = f"({r(rm)} >> 16)" if op.endswith("t") else f"{r(rm)}"
            calc = (
                f"{{ uint32_t h16 = ({hv}) & 0xffffu; "
                "int32_t hs = (h16 & 0x8000u) ? (int32_t)(h16 | 0xffff0000u) : (int32_t)h16; "
                f"int64_t p = (int64_t)(int32_t){r(rn)} * (int64_t)hs; "
                f"uint32_t v = (uint32_t)((uint64_t)p >> 16); "
            )
            if op.startswith("smla"):
                calc += f"{r(rd)} = v + {r(ra)}; }}"
            else:
                calc += f"{r(rd)} = v; }}"
            return calc
        rn_sel = f"(({r(rn)} >> 16) & 0xffffu)" if op[-2] == "t" else f"({r(rn)} & 0xffffu)"
        rm_sel = f"(({r(rm)} >> 16) & 0xffffu)" if op[-1] == "t" else f"({r(rm)} & 0xffffu)"
        calc = (
            f"{{ uint32_t a16 = {rn_sel}, b16 = {rm_sel}; "
            "int32_t sa = (a16 & 0x8000u) ? (int32_t)(a16 | 0xffff0000u) : (int32_t)a16; "
            "int32_t sb = (b16 & 0x8000u) ? (int32_t)(b16 | 0xffff0000u) : (int32_t)b16; "
            "uint32_t p = (uint32_t)(sa * sb); "
        )
        if op.startswith("smla"):
            calc += f"{r(rd)} = p + {r(ra)}; }}"
        else:
            calc += f"{r(rd)} = p; }}"
        return calc
    if op in ("umull", "smull", "umlal", "smlal"):
        rdlo, rdhi, rn, rm = i["rdlo"], i["rdhi"], i["rn"], i["rm"]
        if op in ("smull", "smlal"):
            calc = (
                f"{{ int64_t p = (int64_t)(int32_t){r(rn)} * (int64_t)(int32_t){r(rm)}; "
                "uint64_t u = (uint64_t)p; "
            )
        else:
            calc = f"{{ uint64_t u = (uint64_t){r(rn)} * (uint64_t){r(rm)}; "
        if op in ("umlal", "smlal"):
            calc += (
                f"u += ((uint64_t){r(rdhi)} << 32) | (uint64_t){r(rdlo)}; "
            )
        calc += (
            f"{r(rdlo)} = (uint32_t)u; {r(rdhi)} = (uint32_t)(u >> 32); }}"
        )
        return calc
    if op in ("ldm_w", "stm_w"):
        base = r(i["rn"])
        regs = i["regs"]
        n = len(regs)
        if op == "ldm_w":
            parts = [f"uint32_t base = {base};", f"uint32_t addr = base{' - ' + str(4 * n) + 'u' if i['db'] else ''};"]
            for idx in range(n):
                parts.append(f"uint32_t v{idx} = qs_ld32(addr + {4 * idx}u);")
            for idx, reg in enumerate(regs):
                if reg == 15:
                    parts.append(f"uint32_t pc = v{idx} & ~1u;")
                else:
                    parts.append(f"{r(reg)} = v{idx};")
            if i["wback"] and i["rn"] not in regs:
                parts.append(f"{base} = addr;" if i["db"] else f"{base} = base + {4 * n}u;")
            if 15 in regs:
                parts.append("cpu->r[15] = pc; return;")
            return "{ " + " ".join(parts) + " }"
        parts = [f"uint32_t base = {base};", f"uint32_t addr = base{' - ' + str(4 * n) + 'u' if i['db'] else ''};"]
        for idx, reg in enumerate(regs):
            parts.append(f"qs_st32(addr + {4 * idx}u, {r(reg)});")
        if i["wback"]:
            parts.append(f"{base} = addr;" if i["db"] else f"{base} = base + {4 * n}u;")
        return "{ " + " ".join(parts) + " }"
    if op in ("neon_vhadd_i", "neon_vhsub_i", "neon_vqadd_i", "neon_vqsub_i"):
        kind = {"neon_vhadd_i": 0, "neon_vhsub_i": 1,
                "neon_vqadd_i": 2, "neon_vqsub_i": 3}[op]
        return (
            f"qs_neon_hqaddsub(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
            f"{i['bits'] // 8}u, {kind}u, {1 if i['unsigned'] else 0}u, {i['q']}u);"
        )
    if op in ("neon_vmax_i", "neon_vmin_i"):
        is_min = 1 if op == "neon_vmin_i" else 0
        return (
            f"qs_neon_minmax_i(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
            f"{i['bits'] // 8}u, {is_min}u, {1 if i['unsigned'] else 0}u, {i['q']}u);"
        )
    if op in ("neon_vqdmulh", "neon_vqrdmulh"):
        rnd = 1 if op == "neon_vqrdmulh" else 0
        return (
            f"qs_neon_qdmulh(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
            f"{i['bits'] // 8}u, {rnd}u, {i['q']}u);"
        )
    if op in ("neon_vqdmulh_scalar", "neon_vqrdmulh_scalar"):
        rnd = 1 if op == "neon_vqrdmulh_scalar" else 0
        return (
            f"qs_neon_qdmulh_scalar(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
            f"{i['bits'] // 8}u, {i['lane']}u, {rnd}u, {i['q']}u);"
        )
    if op in ("neon_vqneg_i", "neon_vqabs_i"):
        is_neg = 1 if op == "neon_vqneg_i" else 0
        return (
            f"qs_neon_qnegabs_i(cpu, {i['vd']}u, {i['vm']}u, "
            f"{i['bits'] // 8}u, {is_neg}u, {i['q']}u);"
        )
    if op in ("neon_vshl_i", "neon_vshr_s", "neon_vshr_u", "neon_vsra_s", "neon_vsra_u", "neon_vsli", "neon_vsri"):
        kind = {"neon_vshl_i": 0, "neon_vshr_s": 1, "neon_vshr_u": 1,
                "neon_vsra_s": 2, "neon_vsra_u": 2, "neon_vsli": 3, "neon_vsri": 4}[op]
        uns = 1 if op.endswith("_u") else 0
        return (
            f"qs_neon_shiftimm(cpu, {i['vd']}u, {i['vn']}u, {i['q']}u, {kind}u, "
            f"{i['width']}u, {i['imm']}u, {uns}u);"
        )
    if op in ("neon_add_i", "neon_sub_i", "neon_mul_i"):
        kind = {"neon_add_i": 0, "neon_sub_i": 1, "neon_mul_i": 2}[op]
        width = i["bits"] // 8
        return (
            f"qs_neon_i3(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
            f"{width}u, {kind}u, {i['q']}u);"
        )
    if op in ("neon_vmax_f32", "neon_vmin_f32"):
        is_min = 1 if op == "neon_vmin_f32" else 0
        return (
            f"qs_neon_fminmax(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
            f"{is_min}u, {i['q']}u);"
        )
    if op in ("neon_add_f32", "neon_sub_f32", "neon_mul_f32"):
        kind = {"neon_add_f32": 0, "neon_sub_f32": 1, "neon_mul_f32": 2}[op]
        return (
            f"qs_neon_f3(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
            f"{kind}u, {i['q']}u);"
        )
    if op == "neon_imm":
        return (
            f"qs_neon_imm(cpu, {i['vd']}u, {i['cmode']}u, {i['opbit']}u, "
            f"{i['imm8']}u, {i['q']}u);"
        )
    if op == "neon_vmovl":
        return (
            f"qs_neon_vmovl(cpu, {i['vd']}u, {i['vm']}u, "
            f"{i['bits'] // 8}u, {1 if i['unsigned'] else 0}u);"
        )
    if op in ("neon_vneg_f32", "neon_vabs_f32", "neon_vneg_i", "neon_vabs_i"):
        kind = {"neon_vneg_f32": 0, "neon_vabs_f32": 1,
                "neon_vneg_i": 2, "neon_vabs_i": 3}[op]
        return (
            f"qs_neon_negabs(cpu, {i['vd']}u, {i['vm']}u, {kind}u, "
            f"{i['bits'] // 8}u, {i['q']}u);"
        )
    if op in ("neon_vcvt_s32_f32", "neon_vcvt_u32_f32", "neon_vcvt_f32_s32", "neon_vcvt_f32_u32"):
        kind = {
            "neon_vcvt_s32_f32": 0, "neon_vcvt_u32_f32": 1,
            "neon_vcvt_f32_s32": 2, "neon_vcvt_f32_u32": 3,
        }[op]
        return f"qs_neon_cvt(cpu, {i['vd']}u, {i['vm']}u, {kind}u, {i['q']}u);"
    if op in ("neon_vcvt_s32_f32_fix", "neon_vcvt_u32_f32_fix",
              "neon_vcvt_f32_s32_fix", "neon_vcvt_f32_u32_fix"):
        kind = {
            "neon_vcvt_s32_f32_fix": 0, "neon_vcvt_u32_f32_fix": 1,
            "neon_vcvt_f32_s32_fix": 2, "neon_vcvt_f32_u32_fix": 3,
        }[op]
        return f"qs_neon_cvt_fix(cpu, {i['vd']}u, {i['vm']}u, {kind}u, {i['fbits']}u, {i['q']}u);"
    if op == "neon_vmvn":
        return f"qs_neon_vmvn(cpu, {i['vd']}u, {i['vm']}u, {i['q']}u);"
    if op == "neon_vrev":
        return (f"qs_neon_vrev(cpu, {i['vd']}u, {i['vm']}u, {i['elem'] // 8}u, "
                f"{i['reverse']}u, {i['q']}u);")
    if op in ("neon_vrecpe", "neon_vrsqrte"):
        kind = 1 if op == "neon_vrsqrte" else 0
        return f"qs_neon_recpe(cpu, {i['vd']}u, {i['vm']}u, {kind}u, {i['q']}u);"
    if op == "neon_vdup":
        return (f"qs_neon_vdup(cpu, {i['vd']}u, {i['vm']}u, {i['bits']}u, "
                f"{i['index']}u, {i['q']}u);")
    if op == "neon_vmovn":
        return f"qs_neon_vmovn(cpu, {i['vd']}u, {i['vm']}u, {i['bits']}u);"
    if op in ("neon_vqmovn", "neon_vqmovn_u", "neon_vqmovun"):
        kind = {"neon_vqmovn": 1, "neon_vqmovn_u": 2, "neon_vqmovun": 3}[op]
        return f"qs_neon_qmovn(cpu, {i['vd']}u, {i['vm']}u, {i['bits']}u, {kind}u);"
    if op in ("neon_vtbl", "neon_vtbx"):
        return (f"qs_neon_tbl(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{i['length']}u, {1 if op == 'neon_vtbx' else 0}u);")
    if op == "neon_vcmp0":
        kind = {"gt": 0, "ge": 1, "eq": 2, "le": 3, "lt": 4}[i["pred"]]
        return f"qs_neon_cmp0(cpu, {i['vd']}u, {i['vm']}u, {kind}u, {i['q']}u);"
    if op == "neon_vcmp0_i":
        kind = {"gt": 0, "ge": 1, "eq": 2, "le": 3, "lt": 4}[i["pred"]]
        return (f"qs_neon_cmp0_i(cpu, {i['vd']}u, {i['vm']}u, {i['bits']}u, "
                f"{kind}u, {i['q']}u);")
    if op in ("neon_vtrn", "neon_vzip", "neon_vuzp"):
        kind = {"neon_vtrn": 0, "neon_vzip": 1, "neon_vuzp": 2}[op]
        return (f"qs_neon_perm(cpu, {i['vd']}u, {i['vm']}u, {kind}u, "
                f"{i['bits']}u, {i['q']}u);")
    if op == "neon_vext":
        return (f"qs_neon_vext(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{i['byte_off']}u, {i['q']}u);")
    if op in ("neon_vaddl", "neon_vsubl", "neon_vaddw", "neon_vsubw"):
        kind = {"neon_vaddl": 0, "neon_vaddw": 1, "neon_vsubl": 2, "neon_vsubw": 3}[op]
        return (f"qs_neon_diff(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{i['bits']}u, {1 if i['unsigned'] else 0}u, {kind}u);")
    if op in ("neon_vmull", "neon_vmlal", "neon_vmlsl"):
        kind = {"neon_vmull": 0, "neon_vmlal": 1, "neon_vmlsl": 2}[op]
        return (f"qs_neon_long_mul(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{i['bits']}u, {1 if i['unsigned'] else 0}u, {kind}u);")
    if op in ("neon_vaddhn", "neon_vraddhn", "neon_vsubhn", "neon_vrsubhn"):
        is_sub = 1 if op in ("neon_vsubhn", "neon_vrsubhn") else 0
        rnd = 1 if op in ("neon_vraddhn", "neon_vrsubhn") else 0
        return (f"qs_neon_addhn(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{i['bits']}u, {is_sub}u, {rnd}u);")
    if op in ("neon_vqdmlal", "neon_vqdmlsl", "neon_vqdmull"):
        kind = {"neon_vqdmull": 0, "neon_vqdmlal": 1, "neon_vqdmlsl": 2}[op]
        return (f"qs_neon_qdml(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{i['bits']}u, {kind}u);")
    if op in ("neon_vshrn", "neon_vrshrn", "neon_vqshrn", "neon_vqrshrn",
              "neon_vqshrn_u", "neon_vqrshrn_u", "neon_vqshrun", "neon_vqrshrun"):
        kind = {"neon_vshrn": 0, "neon_vrshrn": 1, "neon_vqshrn": 2, "neon_vqrshrn": 3,
                "neon_vqshrn_u": 4, "neon_vqrshrn_u": 5,
                "neon_vqshrun": 6, "neon_vqrshrun": 7}[op]
        return (f"qs_neon_shrn(cpu, {i['vd']}u, {i['vm']}u, {i['width']}u, "
                f"{i['imm']}u, {kind}u);")
    if op in ("neon_vmla_f32_scalar", "neon_vmls_f32_scalar", "neon_vmul_f32_scalar"):
        kind = {"neon_vmla_f32_scalar": 0, "neon_vmls_f32_scalar": 1,
                "neon_vmul_f32_scalar": 2}[op]
        return (f"qs_neon_scalar_fma(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{i['lane']}u, {kind}u, {i['q']}u);")
    if op in ("neon_vmla_i_scalar", "neon_vmls_i_scalar", "neon_vmul_i_scalar"):
        kind = {"neon_vmla_i_scalar": 0, "neon_vmls_i_scalar": 1,
                "neon_vmul_i_scalar": 2}[op]
        return (f"qs_neon_scalar_mul_i(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{i['bits']}u, {i['lane']}u, {kind}u, {i['q']}u);")
    if op in ("neon_vmull_scalar", "neon_vmlal_scalar", "neon_vmlsl_scalar"):
        kind = {"neon_vmull_scalar": 0, "neon_vmlal_scalar": 1,
                "neon_vmlsl_scalar": 2}[op]
        return (f"qs_neon_long_mul_scalar(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{i['lane']}u, {i['bits']}u, {1 if i['unsigned'] else 0}u, {kind}u);")
    if op == "neon_vshl_reg":
        return (f"qs_neon_vshl_reg(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{i['bits']}u, {1 if i['unsigned'] else 0}u, {i['q']}u);")
    if op in ("neon_vpadd_i", "neon_vpmax_i", "neon_vpmin_i"):
        kind = {"neon_vpadd_i": 0, "neon_vpmax_i": 1, "neon_vpmin_i": 2}[op]
        uns = 1 if i.get("unsigned") else 0
        return (f"qs_neon_pair_i(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{i['bits']}u, {kind}u, {uns}u);")
    if op in ("neon_vpadd_f32", "neon_vpmax_f32", "neon_vpmin_f32"):
        kind = {"neon_vpadd_f32": 0, "neon_vpmax_f32": 1, "neon_vpmin_f32": 2}[op]
        return f"qs_neon_pair_f32(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, {kind}u);"
    if op in ("neon_vcgt_f32", "neon_vcge_f32", "neon_vceq_f32"):
        kind = {"neon_vcgt_f32": 0, "neon_vcge_f32": 1, "neon_vceq_f32": 2}[op]
        return (f"qs_neon_cmp_f32(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{kind}u, {i['q']}u);")
    if op in ("neon_vrecps_f32", "neon_vrsqrts_f32"):
        kind = 0 if op == "neon_vrecps_f32" else 1
        return (f"qs_neon_recps(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{kind}u, {i['q']}u);")
    if op in ("neon_vcgt_i", "neon_vcge_i", "neon_vceq_i", "neon_vtst"):
        kind = {"neon_vcgt_i": 0, "neon_vcge_i": 1, "neon_vceq_i": 2, "neon_vtst": 3}[op]
        uns = 1 if i.get("unsigned") else 0
        return (f"qs_neon_cmp_i(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{i['bits']}u, {kind}u, {uns}u, {i['q']}u);")
    if op in ("neon_vmla_i", "neon_vmls_i"):
        kind = 0 if op == "neon_vmla_i" else 1
        return (f"qs_neon_mla_i(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
                f"{i['bits']}u, {kind}u, {i['q']}u);")
    if op in ("neon_and", "neon_orr", "neon_eor", "neon_bic", "neon_orn",
              "neon_vbsl", "neon_vbit", "neon_vbif"):
        kind = {"neon_and": 0, "neon_orr": 1, "neon_eor": 2, "neon_bic": 3, "neon_orn": 4,
                "neon_vbsl": 5, "neon_vbit": 6, "neon_vbif": 7}[op]
        return (
            f"qs_neon_b3(cpu, {i['vd']}u, {i['vn']}u, {i['vm']}u, "
            f"{kind}u, {i['q']}u);"
        )
    if op == "vadd_f32":
        return f"qs_ws(cpu, {i['vd']}, qs_vaddf(qs_s(cpu, {i['vn']}), qs_s(cpu, {i['vm']})));"
    if op == "vsub_f32":
        return f"qs_ws(cpu, {i['vd']}, qs_vsubf(qs_s(cpu, {i['vn']}), qs_s(cpu, {i['vm']})));"
    if op == "vmul_f32":
        return f"qs_ws(cpu, {i['vd']}, qs_vmulf(qs_s(cpu, {i['vn']}), qs_s(cpu, {i['vm']})));"
    if op == "vnmul_f32":
        return f"qs_ws(cpu, {i['vd']}, qs_vnmulf(qs_s(cpu, {i['vn']}), qs_s(cpu, {i['vm']})));"
    if op == "vdiv_f32":
        return f"qs_ws(cpu, {i['vd']}, qs_vdivf(qs_s(cpu, {i['vn']}), qs_s(cpu, {i['vm']})));"
    if op == "vsqrt_f32":
        return f"qs_ws(cpu, {i['vd']}, qs_vsqrtf(qs_s(cpu, {i['vm']})));"
    if op == "vadd_f64":
        return f"qs_wd(cpu, {i['vd']}, qs_vaddd(qs_d(cpu, {i['vn']}), qs_d(cpu, {i['vm']})));"
    if op == "vsub_f64":
        return f"qs_wd(cpu, {i['vd']}, qs_vsubd(qs_d(cpu, {i['vn']}), qs_d(cpu, {i['vm']})));"
    if op == "vmul_f64":
        return f"qs_wd(cpu, {i['vd']}, qs_vmuld(qs_d(cpu, {i['vn']}), qs_d(cpu, {i['vm']})));"
    if op == "vnmul_f64":
        return f"qs_wd(cpu, {i['vd']}, qs_vnmuld(qs_d(cpu, {i['vn']}), qs_d(cpu, {i['vm']})));"
    if op == "vdiv_f64":
        return f"qs_wd(cpu, {i['vd']}, qs_vdivd(qs_d(cpu, {i['vn']}), qs_d(cpu, {i['vm']})));"
    if op == "vsqrt_f64":
        return f"qs_wd(cpu, {i['vd']}, qs_vsqrtd(qs_d(cpu, {i['vm']})));"
    if op == "vcmp_f32":
        return f"qs_vcmpf(cpu, qs_s(cpu, {i['vd']}), qs_s(cpu, {i['vm']}));"
    if op == "vcmp_f64":
        return f"qs_vcmpd(cpu, qs_d(cpu, {i['vd']}), qs_d(cpu, {i['vm']}));"
    if op == "vcmpz_f32":
        return f"qs_vcmpf(cpu, qs_s(cpu, {i['vd']}), 0.0f);"
    if op == "vcmpz_f64":
        return f"qs_vcmpd(cpu, qs_d(cpu, {i['vd']}), 0.0);"
    vcvt_kinds = {
        "vcvt_f64_f32": 0, "vcvt_f32_f64": 1,
        "vcvt_f32_s32": 2, "vcvt_f32_u32": 3,
        "vcvt_f64_s32": 4, "vcvt_f64_u32": 5,
        "vcvt_s32_f32": 6, "vcvt_u32_f32": 7,
        "vcvt_s32_f64": 8, "vcvt_u32_f64": 9,
    }
    if op in vcvt_kinds:
        return f"qs_vcvt_scalar(cpu, {i['vd']}u, {i['vm']}u, {vcvt_kinds[op]}u);"
    if op == "bkpt":
        return "__builtin_trap();"
    raise ValueError(f"cannot emit op {op!r}")


_DOUBLE_OPS = {
    "ldrd": (1, 0, 1), "ldrd_pre": (1, 1, 1), "ldrd_post": (0, 1, 1),
    "strd": (1, 0, 0), "strd_pre": (1, 1, 0), "strd_post": (0, 1, 0),
}

_WIDE_OPS = {
    "strb_wide": (1, False, False),
    "ldrb_wide": (1, False, True),
    "strh_wide": (2, False, False),
    "ldrh_wide": (2, False, True),
    "str_wide": (4, False, False),
    "ldr_wide": (4, False, True),
    "ldrsb_wide": (1, True, True),
    "ldrsh_wide": (2, True, True),
}


def _emit_wide_access(addr: str, size: int, signed: bool, is_load: bool, rd: str) -> str:
    if is_load:
        fn = {(1, False): "qs_ld8", (1, True): "qs_ld8s", (2, False): "qs_ld16",
              (2, True): "qs_ld16s", (4, False): "qs_ld32"}[(size, signed)]
        return f"{rd} = {fn}({addr});"
    fn = {1: "qs_st8", 2: "qs_st16", 4: "qs_st32"}[size]
    return f"{fn}({addr}, {rd});"


def _emit_wide_mem(i: dict, op: str, rn: int, imm: int, rd: str, wb: bool, post: bool) -> str:
    size, signed, is_load = _WIDE_OPS[op]
    base = f"cpu->r[{rn}]"
    delta = f" + {imm}u" if imm >= 0 else f" - {-imm}u"
    parts = [f"uint32_t addr = {base}{'' if post else delta};"]
    if post:
        parts.append(f"cpu->r[{rn}] = {base}{delta};")
    elif wb:
        parts.append(f"cpu->r[{rn}] = addr;")
    parts.append(_emit_wide_access("addr", size, signed, is_load, rd))
    return "{ " + " ".join(parts) + " }"


def emit_fn(instrs: list[dict]) -> str:
    """Emit the body of ``void qs_fn(QsCpu *cpu)``."""
    labels = {i["addr"] for i in instrs}
    lines = []
    if not instrs:
        return "    cpu->r[15] = cpu->r[14] & ~1u;\n    return;"
    entry = instrs[0]["addr"]
    # Mid-function continuation: the host dispatch loop may re-enter a lifted
    # function with cpu->r[15] set to an address inside this function (for
    # example the return address after a cross-function call). Jump directly
    # to the matching instruction label instead of restarting at entry.
    lines.append(f"    if (cpu->r[15] != {entry}u) {{")
    lines.append("        switch (cpu->r[15]) {")
    for addr in sorted(labels):
        lines.append(f"        case {addr}u: goto L_{addr};")
    lines.append("        default: break; /* outside the range: normal entry */")
    lines.append("        }")
    lines.append("    }")
    for i in instrs:
        lines.append(f"L_{i['addr']}:")
        op = i["op"]
        if op in ("it", "nop"):
            continue
        it_cond = i.get("it_cond")
        stmts = None
        if op == "bx":
            stmts = [f"cpu->r[15] = cpu->r[{i['rm']}] & ~1u;", "return;"]
        elif op == "blx_reg":
            stmts = [
                f"cpu->r[14] = ({i['addr']}u + 2u) | 1u;",
                f"cpu->r[15] = cpu->r[{i['rm']}] & ~1u;",
                "return;",
            ]
        elif op in ("bl", "blx_imm"):
            if i["target"] in labels:
                stmts = [
                    f"cpu->r[14] = ({i['addr']}u + 4u) | 1u;",
                    f"goto L_{i['target']};",
                ]
            else:
                # Cross-function / cross-shard call: return to the host
                # dispatch loop with LR set and PC at the target VA.
                stmts = [
                    f"cpu->r[14] = ({i['addr']}u + 4u) | 1u;",
                    f"cpu->r[15] = {i['target']}u;",
                    "return;",
                ]
        elif op == "b":
            if i["cond"] == 0xE:
                if i["target"] in labels:
                    stmts = []
                    if i["target"] <= i["addr"]:
                        stmts.append(f"if (qs_preempt(cpu, {i['addr']}u)) return;")
                    stmts.append(f"goto L_{i['target']};")
                else:
                    stmts = [f"cpu->r[15] = {i['target']}u;", "return;"]
            elif i["target"] in labels:
                stmts = []
                if i["target"] <= i["addr"]:
                    stmts.append(f"if (qs_preempt(cpu, {i['addr']}u)) return;")
                stmts.append(f"if ({_cond_c(i['cond'])}) goto L_{i['target']};")
            else:
                stmts = [
                    f"if ({_cond_c(i['cond'])}) {{ "
                    f"cpu->r[15] = {i['target']}u; return; }}"
                ]
        elif op == "b_uncond":
            if i["target"] in labels:
                stmts = []
                if i["target"] <= i["addr"]:
                    stmts.append(f"if (qs_preempt(cpu, {i['addr']}u)) return;")
                stmts.append(f"goto L_{i['target']};")
            else:
                stmts = [f"cpu->r[15] = {i['target']}u;", "return;"]
        elif op in ("cbz", "cbnz"):
            test = "==" if op == "cbz" else "!="
            if i["target"] in labels:
                stmts = []
                if i["target"] <= i["addr"]:
                    stmts.append(f"if (qs_preempt(cpu, {i['addr']}u)) return;")
                stmts.append(f"if (cpu->r[{i['rn']}] {test} 0u) goto L_{i['target']};")
        elif op in ("tbb", "tbh"):
            rn = i["rn"]
            rm = i["rm"]
            base = f"({i['addr']}u + 4u)" if rn == 15 else f"cpu->r[{rn}]"
            if op == "tbb":
                table = f"qs_ld8({base} + cpu->r[{rm}])"
            else:
                table = f"qs_ld16({base} + (cpu->r[{rm}] << 1))"
            pre = "if (qs_preempt(cpu, " + str(i['addr']) + "u)) return; " if any(label <= i['addr'] for label in labels) else ""
            stmts = [
                pre + "{ uint32_t target = "
                f"{i['addr']}u + 4u + ((uint32_t){table} << 1); "
                "cpu->r[15] = target; switch (target) {"
            ]
            for label in sorted(labels):
                stmts.append(f"case {label}u: goto L_{label};")
            stmts.append("default: return; } }")
        else:
            stmts = [_emit_instr(i)]
        arm_cc = i.get("cc")
        if arm_cc is not None and arm_cc != 0xE:
            stmts = [f"if ({_cond_c(arm_cc)}) {{ " + " ".join(stmts) + " }"]
        if it_cond is None:
            for stmt in stmts:
                lines.append("    " + stmt)
        else:
            body = f"if ({_cond_c(it_cond)}) {{ " + " ".join(stmts) + " }"
            if i.get("size", 2) == 2 and op not in (
                "cmp_imm", "cmp_reg", "cmp_hi", "cmn", "tst"
            ):
                body = (
                    "{ uint8_t _qn = cpu->n, _qz = cpu->z, _qc = cpu->c, _qv = cpu->v; "
                    + body
                    + " cpu->n = _qn; cpu->z = _qz; cpu->c = _qc; cpu->v = _qv; }"
                )
            lines.append("    " + body)
    # Falling off the end of the lifted range continues at the next sequential
    # instruction (the unit may end at an interior label in a larger routine).
    # Explicit returns/branches above already set r15 and return.
    last = instrs[-1]
    next_pc = last["addr"] + last.get("size", 2)
    lines.append(f"    cpu->r[15] = {next_pc}u;")
    lines.append("    return;")
    return "\n".join(lines)


_PROLOGUE = r"""#include <stdint.h>
#include <stdio.h>

typedef struct { uint32_t r[16]; uint8_t n, z, c, v, ge, q; uint32_t fpscr; uint8_t vfp[256]; uint32_t excl_addr; uint8_t excl_valid; } QsCpu;
static uint8_t mem[ARENA];
static int qs_preempt(QsCpu *c, uint32_t resume_pc) { (void)c; (void)resume_pc; return 0; }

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

#define QS_FPSCR_CTRL_MASK 0x07FF9F9Fu
#define QS_FPSCR_NZCV_MASK 0xF0000000u
static uint32_t qs_fpscr_read(const QsCpu *c) {
    return (c->fpscr & (QS_FPSCR_CTRL_MASK | QS_FPSCR_NZCV_MASK)) |
           ((uint32_t)(c->q & 1u) << 27);
}
static void qs_fpscr_write(QsCpu *c, uint32_t w) {
    c->fpscr = w & (QS_FPSCR_CTRL_MASK | QS_FPSCR_NZCV_MASK);
    c->q = (uint8_t)((w >> 27) & 1u);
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

static uint32_t qs_ld8(uint32_t a) { return (uint32_t)mem[a]; }
static uint32_t qs_ld8s(uint32_t a) { return (uint32_t)(int32_t)(int8_t)mem[a]; }
static void qs_st8(uint32_t a, uint32_t v) { mem[a] = (uint8_t)(v & 0xffu); }
static uint32_t qs_ld16(uint32_t a) {
    return (uint32_t)mem[a] | ((uint32_t)mem[a + 1] << 8);
}
static uint32_t qs_ld16s(uint32_t a) {
    return (uint32_t)(int32_t)(int16_t)(uint16_t)(
        (uint32_t)mem[a] | ((uint32_t)mem[a + 1] << 8));
}
static void qs_st16(uint32_t a, uint32_t v) {
    mem[a] = (uint8_t)(v & 0xffu);
    mem[a + 1] = (uint8_t)((v >> 8) & 0xffu);
}

static uint32_t qs_lsls_reg(QsCpu *c, uint32_t v, uint32_t shift) {
    shift &= 0xffu;
    uint32_t r;
    if (shift == 0u) r = v;
    else if (shift < 32u) { c->c = (uint8_t)((v >> (32u - shift)) & 1u); r = v << shift; }
    else if (shift == 32u) { c->c = (uint8_t)(v & 1u); r = 0u; }
    else { c->c = 0; r = 0u; }
    qs_nz(c, r);
    return r;
}

static uint32_t qs_lsrs_reg(QsCpu *c, uint32_t v, uint32_t shift) {
    shift &= 0xffu;
    uint32_t r;
    if (shift == 0u) r = v;
    else if (shift < 32u) { c->c = (uint8_t)((v >> (shift - 1u)) & 1u); r = v >> shift; }
    else if (shift == 32u) { c->c = (uint8_t)((v >> 31) & 1u); r = 0u; }
    else { c->c = 0; r = 0u; }
    qs_nz(c, r);
    return r;
}

static uint32_t qs_asrs_reg(QsCpu *c, uint32_t v, uint32_t shift) {
    shift &= 0xffu;
    uint32_t r;
    if (shift == 0u) r = v;
    else {
        uint32_t sign = (v >> 31) & 1u;
        if (shift < 32u) {
            c->c = (uint8_t)((v >> (shift - 1u)) & 1u);
            r = (v >> shift) | (sign ? (0xffffffffu << (32u - shift)) : 0u);
        } else {
            c->c = (uint8_t)sign;
            r = sign ? 0xffffffffu : 0u;
        }
    }
    qs_nz(c, r);
    return r;
}

static uint32_t qs_rors_reg(QsCpu *c, uint32_t v, uint32_t shift) {
    shift &= 0xffu;
    uint32_t r;
    if (shift == 0u) r = v;
    else {
        uint32_t amount = shift & 31u;
        if (amount == 0u) { r = v; c->c = (uint8_t)((v >> 31) & 1u); }
        else { r = (v >> amount) | (v << (32u - amount)); c->c = (uint8_t)((r >> 31) & 1u); }
    }
    qs_nz(c, r);
    return r;
}

static uint32_t qs_shift_reg(QsCpu *c, uint32_t type, uint32_t v, uint32_t amt, uint32_t setflags) {
    uint32_t res, carry = c->c;
    amt &= 0xffu;
    if (type == 0u) {
        if (amt == 0u) res = v;
        else if (amt < 32u) { carry = (v >> (32u - amt)) & 1u; res = v << amt; }
        else if (amt == 32u) { carry = v & 1u; res = 0u; }
        else { carry = 0u; res = 0u; }
    } else if (type == 1u) {
        if (amt == 0u) res = v;
        else if (amt < 32u) { carry = (v >> (amt - 1u)) & 1u; res = v >> amt; }
        else if (amt == 32u) { carry = (v >> 31) & 1u; res = 0u; }
        else { carry = 0u; res = 0u; }
    } else if (type == 2u) {
        uint32_t sign = (v >> 31) & 1u;
        if (amt == 0u) res = v;
        else if (amt < 32u) {
            carry = (v >> (amt - 1u)) & 1u;
            res = (v >> amt) | (sign ? (0xffffffffu << (32u - amt)) : 0u);
        } else { carry = sign; res = sign ? 0xffffffffu : 0u; }
    } else {
        if (amt == 0u) res = v;
        else if ((amt & 31u) == 0u) { res = v; carry = (v >> 31) & 1u; }
        else { uint32_t a = amt & 31u; res = (v >> a) | (v << (32u - a)); carry = (res >> 31) & 1u; }
    }
    if (setflags) { c->c = (uint8_t)(carry & 1u); qs_nz(c, res); }
    return res;
}

static uint32_t qs_excl_load(QsCpu *c, uint32_t addr, uint32_t size) {
    c->excl_addr = addr;
    c->excl_valid = 1;
    if (size == 1u) return qs_ld8(addr);
    if (size == 2u) return qs_ld16(addr);
    return qs_ld32(addr);
}

static uint32_t qs_excl_store(QsCpu *c, uint32_t addr, uint32_t v, uint32_t size) {
    int ok = c->excl_valid && c->excl_addr == addr;
    c->excl_valid = 0;
    if (!ok) return 1u;
    if (size == 1u) qs_st8(addr, v);
    else if (size == 2u) qs_st16(addr, v);
    else qs_st32(addr, v);
    return 0u;
}

static void qs_excl_load8(QsCpu *c, uint32_t addr, uint32_t *lo, uint32_t *hi) {
    c->excl_addr = addr;
    c->excl_valid = 1;
    *lo = qs_ld32(addr);
    *hi = qs_ld32(addr + 4u);
}

static uint32_t qs_excl_store8(QsCpu *c, uint32_t addr, uint32_t lo, uint32_t hi) {
    int ok = c->excl_valid && c->excl_addr == addr;
    c->excl_valid = 0;
    if (!ok) return 1u;
    qs_st32(addr, lo);
    qs_st32(addr + 4u, hi);
    return 0u;
}

static uint32_t qs_sx8(uint32_t v) {
    uint32_t b = v & 0xffu;
    return (b & 0x80u) ? (b | 0xffffff00u) : b;
}

static uint32_t qs_sx16(uint32_t v) {
    uint32_t h = v & 0xffffu;
    return (h & 0x8000u) ? (h | 0xffff0000u) : h;
}

static uint32_t qs_rev32(uint32_t v) {
    return (v >> 24) | ((v >> 8) & 0x0000ff00u) | ((v << 8) & 0x00ff0000u) | (v << 24);
}

static uint32_t qs_rev16(uint32_t v) {
    return ((v & 0x00ff00ffu) << 8) | ((v >> 8) & 0x00ff00ffu);
}

static uint32_t qs_rbit(uint32_t v) {
    v = ((v >> 1) & 0x55555555u) | ((v & 0x55555555u) << 1);
    v = ((v >> 2) & 0x33333333u) | ((v & 0x33333333u) << 2);
    v = ((v >> 4) & 0x0f0f0f0fu) | ((v & 0x0f0f0f0fu) << 4);
    v = ((v >> 8) & 0x00ff00ffu) | ((v & 0x00ff00ffu) << 8);
    return (v >> 16) | (v << 16);
}

static uint32_t qs_revsh(uint32_t v) {
    uint32_t h = ((v & 0xffu) << 8) | ((v >> 8) & 0xffu);
    return (h & 0x8000u) ? (h | 0xffff0000u) : h;
}

static uint64_t qs_vget(QsCpu *c, uint32_t off, uint32_t width) {
    uint64_t v = 0;
    uint32_t i;
    for (i = 0; i < width; i++) v |= (uint64_t)c->vfp[off + i] << (8u * i);
    return v;
}

static void qs_vput(QsCpu *c, uint32_t off, uint32_t width, uint64_t v) {
    uint32_t i;
    for (i = 0; i < width; i++) c->vfp[off + i] = (uint8_t)((v >> (8u * i)) & 0xffu);
}

static void qs_neon_i3(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t kind, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, off;
    uint64_t mask = width < 8u ? ((1ULL << (width * 8u)) - 1ULL) : ~0ULL;
    for (off = 0; off < nbytes; off += width) {
        uint64_t a = qs_vget(c, vn * 8u + off, width);
        uint64_t b = qs_vget(c, vm * 8u + off, width);
        uint64_t r = kind == 0u ? a + b : (kind == 1u ? a - b : a * b);
        qs_vput(c, vd * 8u + off, width, r & mask);
    }
}

static void qs_neon_f3(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    for (lane = 0; lane < lanes; lane++) {
        float a, b, r;
        memcpy(&a, &c->vfp[vn * 8u + lane * 4u], 4);
        memcpy(&b, &c->vfp[vm * 8u + lane * 4u], 4);
        r = kind == 0u ? a + b : (kind == 1u ? a - b : a * b);
        memcpy(&c->vfp[vd * 8u + lane * 4u], &r, 4);
    }
}

static void qs_neon_imm(QsCpu *c, uint32_t vd, uint32_t cmode, uint32_t opbit, uint32_t imm8, uint32_t q) {
    uint32_t nwords = q ? 4u : 2u, w, base = vd * 8u;
    uint32_t words[4] = {0u, 0u, 0u, 0u};
    int logic = -1;
    uint32_t logic_val = 0u;
    if (cmode <= 7u) {
        uint32_t val = (imm8 << ((cmode >> 1) * 8u)) & 0xffffffffu;
        if (cmode & 1u) { logic = (int)opbit; logic_val = val; }
        else { if (opbit) val = ~val; for (w = 0; w < nwords; w++) words[w] = val; }
    } else if (cmode <= 11u) {
        uint32_t val16 = (imm8 << ((cmode & 2u) ? 8u : 0u)) & 0xffffu;
        uint32_t val = val16 * 0x00010001u;
        if (cmode & 1u) { logic = (int)opbit; logic_val = val; }
        else { if (opbit) val = ~val; for (w = 0; w < nwords; w++) words[w] = val; }
    } else if (cmode == 12u) {
        uint32_t val = ((imm8 << 8) | 0xffu) & 0xffffffffu;
        if (opbit) val = ~val;
        for (w = 0; w < nwords; w++) words[w] = val;
    } else if (cmode == 13u) {
        uint32_t val = ((imm8 << 16) | 0xffffu) & 0xffffffffu;
        if (opbit) val = ~val;
        for (w = 0; w < nwords; w++) words[w] = val;
    } else if (cmode == 14u) {
        if (opbit == 0u) {
            uint32_t val = imm8 * 0x01010101u;
            for (w = 0; w < nwords; w++) words[w] = val;
        } else {
            uint32_t w0 = 0u, w1 = 0u;
            uint32_t b;
            for (b = 0; b < 8u; b++) {
                if (imm8 & (1u << b)) {
                    if (b < 4u) w0 |= 0xffu << (8u * b);
                    else w1 |= 0xffu << (8u * (b - 4u));
                }
            }
            words[0] = w0; words[1] = w1; words[2] = w0; words[3] = w1;
        }
    } else {
        uint32_t bit6 = (imm8 >> 6) & 1u;
        uint32_t exp = (((bit6 ^ 1u) & 1u) << 7) | ((bit6 ? 0x1fu : 0u) << 2) | ((imm8 >> 4) & 3u);
        uint32_t bits = (((imm8 >> 7) & 1u) << 31) | (exp << 23) | ((imm8 & 0xfu) << 19);
        for (w = 0; w < nwords; w++) words[w] = bits;
    }
    if (logic >= 0) {
        for (w = 0; w < nwords; w++) {
            uint32_t old, out;
            memcpy(&old, &c->vfp[base + 4u * w], 4);
            out = logic == 0 ? (old | logic_val) : (old & ~logic_val);
            memcpy(&c->vfp[base + 4u * w], &out, 4);
        }
    } else {
        for (w = 0; w < nwords; w++) memcpy(&c->vfp[base + 4u * w], &words[w], 4);
    }
}

static void qs_neon_vmovl(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t nb_in, uint32_t is_unsigned) {
    uint8_t src[8];
    uint32_t lane, lanes = 8u / nb_in, nb_out = nb_in * 2u, k;
    /* ARM reads the full 64-bit source before writing the 128-bit destination;
       Vd may equal Vm or Vm+1 (source in the upper half of the destination Q). */
    for (k = 0; k < 8u; k++) src[k] = c->vfp[vm * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        uint32_t in = 0;
        uint64_t out;
        for (k = 0; k < nb_in; k++) in |= (uint32_t)src[lane * nb_in + k] << (8u * k);
        if (!is_unsigned && (in & (1u << (nb_in * 8u - 1u)))) {
            if (nb_in == 4u) out = (uint64_t)(int64_t)(int32_t)in;
            else out = (uint64_t)in | (~(uint64_t)0 << (nb_in * 8u));
        } else out = in;
        for (k = 0; k < nb_out; k++) c->vfp[vd * 8u + lane * nb_out + k] = (uint8_t)(out >> (8u * k));
    }
}

static void qs_neon_fminmax(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t is_min, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    for (lane = 0; lane < lanes; lane++) {
        uint32_t ba = 0, bb = 0, out;
        float fa, fb;
        memcpy(&ba, &c->vfp[vn * 8u + 4u * lane], 4);
        memcpy(&bb, &c->vfp[vm * 8u + 4u * lane], 4);
        memcpy(&fa, &ba, 4);
        memcpy(&fb, &bb, 4);
        if (fa != fa || fb != fb) out = 0x7fc00000u;
        else if (fa == 0.0f && fb == 0.0f) {
            uint32_t sa = ba & 0x80000000u, sb = bb & 0x80000000u;
            out = is_min ? (sa | sb) : (sa & sb);
        } else if (fa > fb) out = is_min ? bb : ba;
        else out = is_min ? ba : bb;
        memcpy(&c->vfp[vd * 8u + 4u * lane], &out, 4);
    }
}

static void qs_neon_negabs(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t width, uint32_t q) {
    uint32_t lane, lanes = q ? (16u / width) : (8u / width), mask = (width == 4u) ? 0xffffffffu : ((1u << (8u * width)) - 1u);
    for (lane = 0; lane < lanes; lane++) {
        uint32_t k, val = 0, res;
        for (k = 0; k < width; k++) val |= (uint32_t)c->vfp[vm * 8u + lane * width + k] << (8u * k);
        if (kind == 0u) res = val ^ 0x80000000u;
        else if (kind == 1u) res = val & 0x7fffffffu;
        else if (kind == 2u) res = (0u - val) & mask;
        else {
            int32_t sv;
            if (width == 4u) sv = (int32_t)val;
            else if (width == 2u) sv = (int16_t)val;
            else sv = (int8_t)val;
            res = (sv < 0 ? (uint32_t)(-(int64_t)sv) : (uint32_t)sv) & mask;
        }
        for (k = 0; k < width; k++) c->vfp[vd * 8u + lane * width + k] = (uint8_t)(res >> (8u * k));
    }
}

static int64_t qs_asr64(int64_t v, uint32_t s) {
    if (s == 0u) return v;
    return v >= 0 ? (v >> s) : ~((~v) >> s);
}

static int64_t qs_neon_sxw(uint64_t v, uint32_t width) {
    uint32_t bits = 8u * width;
    uint64_t mask = (bits >= 64u) ? ~(uint64_t)0 : (((uint64_t)1 << bits) - 1u);
    uint64_t sign = (uint64_t)1 << (bits - 1u);
    v &= mask;
    return (v & sign) ? (int64_t)(v | ~mask) : (int64_t)v;
}

static void qs_arm_parallel(QsCpu *c, uint32_t rd, uint32_t rn, uint32_t rm, uint32_t kind, uint32_t shape) {
    uint32_t a = c->r[rn], b = c->r[rm], res = 0u, ge = 0u;
    uint32_t lanes = (shape == 2u || shape == 3u) ? 4u : 2u;
    uint32_t bw = (lanes == 4u) ? 1u : 2u;
    uint64_t mask = (bw == 1u) ? 0xffu : 0xffffu;
    int64_t smax = (int64_t)(mask >> 1), smin = -smax - 1;
    uint32_t lane;
    for (lane = 0; lane < lanes; lane++) {
        uint32_t x, y, is_sub, out;
        int64_t sx, sy, sraw, hraw;
        uint32_t ge_bit = (lanes == 4u) ? (1u << lane) : (3u << (2u * lane));
        if (shape == 0u) { x = (a >> (16u * lane)) & 0xffffu; y = (b >> (16u * lane)) & 0xffffu; is_sub = 0u; }
        else if (shape == 1u) { x = (a >> (16u * lane)) & 0xffffu; y = (b >> (16u * lane)) & 0xffffu; is_sub = 1u; }
        else if (shape == 4u) {
            if (lane == 0u) { x = a & 0xffffu; y = (b >> 16) & 0xffffu; is_sub = 1u; }
            else { x = (a >> 16) & 0xffffu; y = b & 0xffffu; is_sub = 0u; }
        } else if (shape == 5u) {
            if (lane == 0u) { x = a & 0xffffu; y = (b >> 16) & 0xffffu; is_sub = 0u; }
            else { x = (a >> 16) & 0xffffu; y = b & 0xffffu; is_sub = 1u; }
        } else { x = (a >> (8u * lane)) & 0xffu; y = (b >> (8u * lane)) & 0xffu; is_sub = (shape == 3u); }
        sx = qs_neon_sxw(x, bw);
        sy = qs_neon_sxw(y, bw);
        sraw = is_sub ? (sx - sy) : (sx + sy);
        if (kind == 0u) {
            if (sraw >= 0) ge |= ge_bit;
            out = (uint32_t)sraw & (uint32_t)mask;
        } else if (kind == 3u) {
            uint32_t ures = is_sub ? (x - y) : (x + y);
            if (is_sub ? (x >= y) : (ures > (uint32_t)mask)) ge |= ge_bit;
            out = ures & (uint32_t)mask;
        } else if (kind == 1u) {
            if (sraw > smax) { out = (uint32_t)smax; c->q = 1; }
            else if (sraw < smin) { out = (uint32_t)smin & (uint32_t)mask; c->q = 1; }
            else out = (uint32_t)sraw & (uint32_t)mask;
        } else if (kind == 4u) {
            if (is_sub) {
                if (x < y) { out = 0u; c->q = 1; } else out = (x - y) & (uint32_t)mask;
            } else {
                uint32_t s = x + y;
                if (s > (uint32_t)mask) { out = (uint32_t)mask; c->q = 1; } else out = s;
            }
        } else {
            if (kind == 5u) hraw = is_sub ? ((int64_t)x - (int64_t)y) : ((int64_t)x + (int64_t)y);
            else hraw = sraw;
            out = (uint32_t)qs_asr64(hraw, 1u) & (uint32_t)mask;
        }
        res |= out << (8u * bw * lane);
    }
    c->r[rd] = res;
    if (kind == 0u || kind == 3u) c->ge = (uint8_t)(ge & 0xFu);
}

static void qs_arm_sel(QsCpu *c, uint32_t rd, uint32_t rn, uint32_t rm) {
    uint32_t a = c->r[rn], b = c->r[rm], out = 0u, k;
    for (k = 0; k < 4u; k++) {
        uint32_t src = ((c->ge >> k) & 1u) ? a : b;
        out |= ((src >> (8u * k)) & 0xffu) << (8u * k);
    }
    c->r[rd] = out;
}

static void qs_neon_hqaddsub(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t kind, uint32_t is_unsigned, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, lanes = nbytes / width, lane;
    uint32_t bits = width * 8u;
    uint64_t mask = (bits >= 64u) ? ~(uint64_t)0 : (((uint64_t)1 << bits) - 1u);
    int64_t smax = (int64_t)(mask >> 1), smin = -smax - 1;
    int is_sub = (kind == 1u || kind == 3u), is_sat = (kind == 2u || kind == 3u);
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_vget(c, vn * 8u + lane * width, width);
        uint64_t b = qs_vget(c, vm * 8u + lane * width, width);
        uint64_t out;
        if (is_sat) {
            if (is_unsigned) {
                if (is_sub) {
                    if (a < b) { out = 0u; c->q = 1; } else out = a - b;
                } else {
                    uint64_t s = a + b;
                    if (s < a || s > mask) { out = mask; c->q = 1; } else out = s;
                }
            } else if (bits == 64u) {
                uint64_t r = is_sub ? (a - b) : (a + b);
                int ovf = is_sub
                    ? (int)((((a ^ b) & (a ^ r)) >> 63) & 1u)
                    : (int)(((~(a ^ b) & (a ^ r)) >> 63) & 1u);
                if (ovf) {
                    c->q = 1;
                    out = ((a >> 63) & 1u) ? ((uint64_t)1 << 63) : (mask >> 1);
                } else out = r;
            } else {
                int64_t sa = qs_neon_sxw(a, width), sb = qs_neon_sxw(b, width);
                int64_t raw = is_sub ? (sa - sb) : (sa + sb);
                if (raw > smax) { out = (uint64_t)smax; c->q = 1; }
                else if (raw < smin) { out = (uint64_t)smin & mask; c->q = 1; }
                else out = (uint64_t)raw & mask;
            }
        } else {
            int64_t raw;
            if (is_unsigned) {
                raw = is_sub ? ((int64_t)a - (int64_t)b) : ((int64_t)a + (int64_t)b);
            } else {
                int64_t sa = qs_neon_sxw(a, width), sb = qs_neon_sxw(b, width);
                raw = is_sub ? (sa - sb) : (sa + sb);
            }
            out = (uint64_t)qs_asr64(raw, 1u) & mask;
        }
        qs_vput(c, vd * 8u + lane * width, width, out & mask);
    }
}

static void qs_neon_minmax_i(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t is_min, uint32_t is_unsigned, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, lanes = nbytes / width, lane;
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_vget(c, vn * 8u + lane * width, width);
        uint64_t b = qs_vget(c, vm * 8u + lane * width, width);
        int take_a;
        if (is_unsigned) take_a = is_min ? (a <= b) : (a >= b);
        else {
            int64_t sa = qs_neon_sxw(a, width), sb = qs_neon_sxw(b, width);
            take_a = is_min ? (sa <= sb) : (sa >= sb);
        }
        qs_vput(c, vd * 8u + lane * width, width, take_a ? a : b);
    }
}

static void qs_neon_qdmulh(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t round, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, lanes = nbytes / width, lane, bits = width * 8u;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    int64_t smax = (int64_t)(mask >> 1), smin = -smax - 1;
    for (lane = 0; lane < lanes; lane++) {
        int64_t a = qs_neon_sxw(qs_vget(c, vn * 8u + lane * width, width), width);
        int64_t b = qs_neon_sxw(qs_vget(c, vm * 8u + lane * width, width), width);
        int64_t prod = a * b;
        int64_t r = round ? qs_asr64(prod + ((int64_t)1 << (bits - 2u)), bits - 1u)
                          : qs_asr64(prod, bits - 1u);
        if (r > smax) { r = smax; c->q = 1; }
        else if (r < smin) { r = smin; c->q = 1; }
        qs_vput(c, vd * 8u + lane * width, width, (uint64_t)r & mask);
    }
}

static void qs_neon_qdmulh_scalar(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t width, uint32_t lane_idx, uint32_t round, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, lanes = nbytes / width, lane, bits = width * 8u;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    int64_t smax = (int64_t)(mask >> 1), smin = -smax - 1;
    int64_t sb = qs_neon_sxw(qs_vget(c, vm * 8u + lane_idx * width, width), width);
    for (lane = 0; lane < lanes; lane++) {
        int64_t a = qs_neon_sxw(qs_vget(c, vn * 8u + lane * width, width), width);
        int64_t prod = a * sb;
        int64_t r = round ? qs_asr64(prod + ((int64_t)1 << (bits - 2u)), bits - 1u)
                          : qs_asr64(prod, bits - 1u);
        if (r > smax) { r = smax; c->q = 1; }
        else if (r < smin) { r = smin; c->q = 1; }
        qs_vput(c, vd * 8u + lane * width, width, (uint64_t)r & mask);
    }
}

static void qs_neon_qnegabs_i(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t width, uint32_t is_neg, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, lanes = nbytes / width, lane, bits = width * 8u;
    uint64_t mask = (bits >= 64u) ? ~(uint64_t)0 : (((uint64_t)1 << bits) - 1u);
    int64_t smax = (int64_t)(mask >> 1), smin = -smax - 1;
    for (lane = 0; lane < lanes; lane++) {
        int64_t v = qs_neon_sxw(qs_vget(c, vm * 8u + lane * width, width), width);
        int64_t r = is_neg ? -v : (v < 0 ? -v : v);
        if (r > smax) { r = smax; c->q = 1; }
        else if (r < smin) { r = smin; c->q = 1; }
        qs_vput(c, vd * 8u + lane * width, width, (uint64_t)r & mask);
    }
}

static void qs_neon_cvt(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    for (lane = 0; lane < lanes; lane++) {
        uint32_t in = 0, out = 0;
        memcpy(&in, &c->vfp[vm * 8u + lane * 4u], 4);
        if (kind == 0u) {
            float f;
            int32_t v;
            memcpy(&f, &in, 4);
            if (f != f) v = 0;
            else if (f >= 2147483648.0f) v = 0x7fffffff;
            else if (f <= -2147483648.0f) v = (int32_t)-2147483648LL;
            else v = (int32_t)f;
            out = (uint32_t)v;
        } else if (kind == 1u) {
            float f;
            memcpy(&f, &in, 4);
            if (f != f || f <= 0.0f) out = 0u;
            else if (f >= 4294967296.0f) out = 0xffffffffu;
            else out = (uint32_t)f;
        } else if (kind == 2u) {
            float f = (float)(int32_t)in;
            memcpy(&out, &f, 4);
        } else {
            float f = (float)in;
            memcpy(&out, &f, 4);
        }
        memcpy(&c->vfp[vd * 8u + lane * 4u], &out, 4);
    }
}

static void qs_neon_cvt_fix(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t fbits, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    double scale = (double)((uint64_t)1u << fbits);
    for (lane = 0; lane < lanes; lane++) {
        uint32_t in = 0, out = 0;
        memcpy(&in, &c->vfp[vm * 8u + lane * 4u], 4);
        if (kind == 0u) {
            float f;
            int32_t v;
            memcpy(&f, &in, 4);
            if (f != f) v = 0;
            else {
                double scaled = (double)f * scale;
                if (scaled >= 2147483648.0) v = 0x7fffffff;
                else if (scaled <= -2147483648.0) v = (int32_t)-2147483648LL;
                else v = (int32_t)scaled;
            }
            out = (uint32_t)v;
        } else if (kind == 1u) {
            float f;
            memcpy(&f, &in, 4);
            if (f != f) out = 0u;
            else {
                double scaled = (double)f * scale;
                if (scaled <= 0.0) out = 0u;
                else if (scaled >= 4294967296.0) out = 0xffffffffu;
                else out = (uint32_t)scaled;
            }
        } else if (kind == 2u) {
            float f = (float)((double)(int32_t)in / scale);
            memcpy(&out, &f, 4);
        } else {
            float f = (float)((double)in / scale);
            memcpy(&out, &f, 4);
        }
        memcpy(&c->vfp[vd * 8u + lane * 4u], &out, 4);
    }
}

static void qs_neon_shiftimm(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t q, uint32_t kind, uint32_t width, uint32_t imm, uint32_t uns) {
    uint32_t nbytes = width / 8u, total = q ? 128u : 64u, lanes = total / width, lane;
    uint64_t mask = (width == 64u) ? ~(uint64_t)0 : (((uint64_t)1 << width) - 1u);
    for (lane = 0; lane < lanes; lane++) {
        uint32_t k;
        uint64_t a = 0, d = 0, res = 0;
        uint8_t *dp = &c->vfp[vd * 8u + lane * nbytes];
        const uint8_t *sp = &c->vfp[vn * 8u + lane * nbytes];
        for (k = 0; k < nbytes; k++) {
            a |= (uint64_t)sp[k] << (8u * k);
            d |= (uint64_t)dp[k] << (8u * k);
        }
        if (kind == 0u) {
            res = (imm >= 64u) ? 0u : ((a << imm) & mask);
        } else if (kind == 3u) {
            uint64_t lowmask = (imm == 0u) ? 0u : ((imm >= 64u) ? mask : (((uint64_t)1 << imm) - 1u));
            res = (((imm >= 64u) ? 0u : (a << imm)) & mask) | (d & lowmask);
        } else if (kind == 1u) {
            if (uns) res = (imm >= 64u) ? 0u : (a >> imm);
            else {
                uint64_t sign = (a >> (width - 1u)) & 1u;
                if (imm >= width) res = sign ? mask : 0u;
                else {
                    res = (imm >= 64u) ? 0u : (a >> imm);
                    if (sign && imm > 0u) res |= mask & ~(((uint64_t)1 << (width - imm)) - 1u);
                }
            }
            res &= mask;
        } else if (kind == 2u) {
            uint64_t sh;
            if (uns) sh = (imm >= 64u) ? 0u : (a >> imm);
            else {
                uint64_t sign = (a >> (width - 1u)) & 1u;
                if (imm >= width) sh = sign ? mask : 0u;
                else {
                    sh = (imm >= 64u) ? 0u : (a >> imm);
                    if (sign && imm > 0u) sh |= mask & ~(((uint64_t)1 << (width - imm)) - 1u);
                }
            }
            res = (d + (sh & mask)) & mask;
        } else {
            uint32_t shbits = (imm < width) ? (width - imm) : 0u;
            uint64_t lowmask = (shbits >= 64u) ? mask : (((uint64_t)1 << shbits) - 1u);
            uint64_t topmask = mask ^ (lowmask & mask);
            res = (((imm >= 64u) ? 0u : (a >> imm)) & mask) | (d & topmask);
        }
        for (k = 0; k < nbytes; k++) dp[k] = (uint8_t)((res & mask) >> (8u * k));
    }
}

static void qs_neon_b3(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t nbytes = q ? 16u : 8u, k;
    for (k = 0; k < nbytes; k++) {
        uint8_t a = c->vfp[vn * 8u + k], b = c->vfp[vm * 8u + k], r;
        if (kind == 0u) r = (uint8_t)(a & b);
        else if (kind == 1u) r = (uint8_t)(a | b);
        else if (kind == 2u) r = (uint8_t)(a ^ b);
        else if (kind == 3u) r = (uint8_t)(a & (uint8_t)~b);
        else if (kind == 4u) r = (uint8_t)(a | (uint8_t)~b);
        else {
            uint8_t d = c->vfp[vd * 8u + k];
            if (kind == 5u) r = (uint8_t)((a & d) | (b & (uint8_t)~d));
            else if (kind == 6u) r = (uint8_t)((d & (uint8_t)~b) | (a & b));
            else r = (uint8_t)((d & b) | (a & (uint8_t)~b));
        }
        c->vfp[vd * 8u + k] = r;
    }
}

static void qs_vfp_mem(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t elem, uint32_t count, uint32_t load) {
    uint32_t j, k;
    for (j = 0; j < count; j++)
        for (k = 0; k < elem; k++) {
            uint32_t off = vd * elem + j * elem + k;
            uint32_t a = addr + j * elem + k;
            if (load) c->vfp[off] = (uint8_t)qs_ld8(a);
            else qs_st8(a, c->vfp[off]);
        }
}

static void qs_neon_lane(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t eb, uint32_t index, uint32_t load) {
    uint32_t k, off = vd * 8u + index * eb;
    if (load) for (k = 0; k < eb; k++) c->vfp[off + k] = (uint8_t)qs_ld8(addr + k);
    else for (k = 0; k < eb; k++) qs_st8(addr + k, c->vfp[off + k]);
}

static void qs_vst1_multi(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t count) {
    uint32_t i, k;
    if (vd + count > 32u) __builtin_trap();
    for (i = 0; i < count; i++)
        for (k = 0; k < 8u; k++)
            qs_st8(addr + i * 8u + k, c->vfp[(vd + i) * 8u + k]);
}

static void qs_vld1_multi(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t count) {
    uint32_t i, k;
    if (vd + count > 32u) __builtin_trap();
    for (i = 0; i < count; i++)
        for (k = 0; k < 8u; k++)
            c->vfp[(vd + i) * 8u + k] = (uint8_t)qs_ld8(addr + i * 8u + k);
}

static uint32_t qs_ror32(uint32_t v, uint32_t n) {
    n &= 31u;
    return n ? ((v >> n) | (v << (32u - n))) : v;
}

static uint64_t qs_sext(uint64_t v, uint32_t bytes) {
    uint32_t bits = bytes * 8u;
    if (bits >= 64u) return v;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    uint64_t sign = (uint64_t)1 << (bits - 1u);
    v &= mask;
    return (v & sign) ? (v | ~mask) : v;
}

static void qs_neon_vmvn(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t q) {
    uint32_t nb = q ? 16u : 8u, k;
    for (k = 0; k < nb; k++) c->vfp[vd * 8u + k] = (uint8_t)~c->vfp[vm * 8u + k];
}

static void qs_neon_vrev(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t eb, uint32_t revb, uint32_t q) {
    uint8_t src[16];
    uint32_t nb = q ? 16u : 8u, k, chunk_bytes = revb / 8u, elems = revb / (eb * 8u), chunks = nb / chunk_bytes, ci, ei;
    for (k = 0; k < nb; k++) src[k] = c->vfp[vm * 8u + k];
    for (ci = 0; ci < chunks; ci++) {
        for (ei = 0; ei < elems; ei++) {
            uint32_t src_elem = ci * elems + (elems - 1u - ei);
            for (k = 0; k < eb; k++)
                c->vfp[vd * 8u + ci * chunk_bytes + ei * eb + k] = src[src_elem * eb + k];
        }
    }
}

static void qs_neon_recpe(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    for (lane = 0; lane < lanes; lane++) {
        uint32_t bits = 0, out, sign, ab;
        memcpy(&bits, &c->vfp[vm * 8u + lane * 4u], 4);
        sign = bits & 0x80000000u;
        ab = bits & 0x7fffffffu;
        if (ab == 0u) out = sign | 0x7f800000u;
        else if (ab >= 0x7f800000u) out = (ab > 0x7f800000u) ? 0x7fc00000u : sign;
        else if (kind == 1u && sign) out = 0x7fc00000u;
        else {
            uint32_t gb = ((kind == 0u) ? (0x7ef311c3u - ab) : (0x5f3759dfu - (ab >> 1u))) | sign;
            float x, y;
            memcpy(&x, &bits, 4);
            memcpy(&y, &gb, 4);
            if (kind == 0u) { y = y * (2.0f - x * y); y = y * (2.0f - x * y); }
            else { y = y * (1.5f - 0.5f * x * y * y); y = y * (1.5f - 0.5f * x * y * y); }
            memcpy(&out, &y, 4);
        }
        memcpy(&c->vfp[vd * 8u + lane * 4u], &out, 4);
    }
}

static void qs_neon_vdup(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t bits, uint32_t index, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, k;
    uint64_t val = qs_vget(c, vm * 8u + index * eb, eb);
    for (k = 0; k < total; k += eb) qs_vput(c, vd * 8u + k, eb, val);
}

static void qs_neon_vmovn(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t bits) {
    unsigned char src[16];
    uint32_t lanes = 128u / bits, srcb = bits / 8u, dstb = srcb / 2u, lane, k;
    for (k = 0; k < 16u; k++) src[k] = c->vfp[vm * 8u + k];
    for (lane = 0; lane < lanes; lane++)
        for (k = 0; k < dstb; k++)
            c->vfp[vd * 8u + lane * dstb + k] = src[lane * srcb + k];
}

static void qs_neon_cmp0(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    for (lane = 0; lane < lanes; lane++) {
        float a;
        uint32_t out;
        int cond;
        memcpy(&a, &c->vfp[vm * 8u + lane * 4u], 4);
        if (kind == 0u) cond = (a > 0.0f);
        else if (kind == 1u) cond = (a >= 0.0f);
        else if (kind == 2u) cond = (a == 0.0f);
        else if (kind == 3u) cond = (a <= 0.0f);
        else cond = (a < 0.0f);
        out = cond ? 0xffffffffu : 0u;
        memcpy(&c->vfp[vd * 8u + lane * 4u], &out, 4);
    }
}

static void qs_neon_cmp0_i(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t bits, uint32_t kind, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, lanes = total / eb, lane;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_vget(c, vm * 8u + lane * eb, eb);
        int64_t sa = (int64_t)qs_sext(a, eb);
        int cond;
        if (kind == 2u) cond = (a == 0u);
        else if (kind == 0u) cond = (sa > 0);
        else if (kind == 1u) cond = (sa >= 0);
        else if (kind == 3u) cond = (sa <= 0);
        else cond = (sa < 0);
        qs_vput(c, vd * 8u + lane * eb, eb, cond ? mask : 0u);
    }
}

static void qs_neon_perm(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind, uint32_t bits, uint32_t q) {
    uint8_t a[16], b[16], da[16], db[16];
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, n = total / eb, i, k;
    for (i = 0; i < n; i++) {
        for (k = 0; k < eb; k++) {
            a[i * eb + k] = c->vfp[vd * 8u + i * eb + k];
            b[i * eb + k] = c->vfp[vm * 8u + i * eb + k];
        }
    }
    if (kind == 0u) {
        uint32_t chunk = 8u / eb, pairs = chunk / 2u, chunks = n / chunk, ci, p;
        for (ci = 0; ci < chunks; ci++) {
            for (p = 0; p < pairs; p++) {
                uint32_t i0 = ci * chunk + 2u * p, i1 = i0 + 1u;
                for (k = 0; k < eb; k++) {
                    da[i0 * eb + k] = a[i0 * eb + k];
                    da[i1 * eb + k] = b[i0 * eb + k];
                    db[i0 * eb + k] = a[i1 * eb + k];
                    db[i1 * eb + k] = b[i1 * eb + k];
                }
            }
        }
    } else if (kind == 1u) {
        for (i = 0; i < n; i++) {
            uint32_t pos = 2u * i;
            for (k = 0; k < eb; k++) {
                if (pos < n) {
                    da[pos * eb + k] = a[i * eb + k];
                    da[(pos + 1u) * eb + k] = b[i * eb + k];
                } else {
                    db[(pos - n) * eb + k] = a[i * eb + k];
                    db[(pos - n + 1u) * eb + k] = b[i * eb + k];
                }
            }
        }
    } else {
        for (i = 0; i < n; i++) {
            uint32_t je = 2u * i, jo = je + 1u;
            const uint8_t *se = (je < n) ? &a[je * eb] : &b[(je - n) * eb];
            const uint8_t *so = (jo < n) ? &a[jo * eb] : &b[(jo - n) * eb];
            for (k = 0; k < eb; k++) { da[i * eb + k] = se[k]; db[i * eb + k] = so[k]; }
        }
    }
    for (i = 0; i < total; i++) { c->vfp[vd * 8u + i] = da[i]; c->vfp[vm * 8u + i] = db[i]; }
}

static void qs_neon_vext(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t off, uint32_t q) {
    uint8_t src[32];
    uint32_t nb = q ? 16u : 8u, k;
    for (k = 0; k < nb; k++) { src[k] = c->vfp[vn * 8u + k]; src[nb + k] = c->vfp[vm * 8u + k]; }
    for (k = 0; k < nb; k++) c->vfp[vd * 8u + k] = src[off + k];
}

static uint64_t qs_le_get(const unsigned char *buf, uint32_t off, uint32_t n) {
    uint64_t v = 0;
    uint32_t k;
    for (k = 0; k < n; k++) v |= (uint64_t)buf[off + k] << (8u * k);
    return v;
}

static void qs_neon_diff(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t bits, uint32_t is_unsigned, uint32_t kind) {
    unsigned char sn[16], sm[8];
    uint32_t sb = bits / 8u, db = sb * 2u, lanes = 64u / bits, lane, k;
    uint64_t mask = (db == 8u) ? ~(uint64_t)0 : (((uint64_t)1 << (db * 8u)) - 1u);
    uint32_t nbytes = (kind == 1u || kind == 3u) ? 16u : 8u;
    for (k = 0; k < nbytes; k++) sn[k] = c->vfp[vn * 8u + k];
    for (k = 0; k < 8u; k++) sm[k] = c->vfp[vm * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a, b, res;
        if (kind == 0u || kind == 2u) {
            a = qs_le_get(sn, lane * sb, sb);
            b = qs_le_get(sm, lane * sb, sb);
            if (!is_unsigned) { a = qs_sext(a, sb); b = qs_sext(b, sb); }
        } else {
            a = qs_le_get(sn, lane * db, db);
            b = qs_le_get(sm, lane * sb, sb);
            if (!is_unsigned) b = qs_sext(b, sb);
        }
        res = (kind == 0u || kind == 1u) ? (a + b) : (a - b);
        qs_vput(c, vd * 8u + lane * db, db, res & mask);
    }
}

static void qs_neon_long_mul(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t bits, uint32_t is_unsigned, uint32_t kind) {
    unsigned char sn[8], sm[8], sd[16];
    uint32_t sb = bits / 8u, db = sb * 2u, lanes = 64u / bits, lane, k;
    uint64_t mask = (db == 8u) ? ~(uint64_t)0 : (((uint64_t)1 << (db * 8u)) - 1u);
    for (k = 0; k < 8u; k++) { sn[k] = c->vfp[vn * 8u + k]; sm[k] = c->vfp[vm * 8u + k]; }
    for (k = 0; k < 16u; k++) sd[k] = c->vfp[vd * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_le_get(sn, lane * sb, sb);
        uint64_t b = qs_le_get(sm, lane * sb, sb);
        uint64_t prod, dval, res;
        if (!is_unsigned) { a = qs_sext(a, sb); b = qs_sext(b, sb); }
        prod = a * b;
        if (kind == 0u) res = prod;
        else {
            dval = qs_le_get(sd, lane * db, db);
            res = (kind == 1u) ? (dval + prod) : (dval - prod);
        }
        qs_vput(c, vd * 8u + lane * db, db, res & mask);
    }
}

static void qs_neon_vshrn(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t width, uint32_t imm) {
    unsigned char src[16];
    uint32_t sb = width / 8u, db = sb / 2u, lanes = 128u / width, lane, k;
    for (k = 0; k < 16u; k++) src[k] = c->vfp[vm * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        uint32_t offv = lane * sb, offd = vd * 8u + lane * db;
        uint64_t in = 0, sh;
        for (k = 0; k < sb; k++) in |= (uint64_t)src[offv + k] << (8u * k);
        sh = in >> imm;
        for (k = 0; k < db; k++) c->vfp[offd + k] = (uint8_t)(sh >> (8u * k));
    }
}

static void qs_neon_scalar_fma(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t lane_idx, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    uint32_t bb = 0;
    float b;
    memcpy(&bb, &c->vfp[vm * 8u + lane_idx * 4u], 4);
    memcpy(&b, &bb, 4);
    for (lane = 0; lane < lanes; lane++) {
        float a, d, p, r;
        uint32_t ab = 0, db = 0;
        memcpy(&ab, &c->vfp[vn * 8u + lane * 4u], 4);
        memcpy(&db, &c->vfp[vd * 8u + lane * 4u], 4);
        memcpy(&a, &ab, 4);
        memcpy(&d, &db, 4);
        p = a * b;
        if (kind == 0u) r = d + p;
        else if (kind == 1u) r = d - p;
        else r = p;
        memcpy(&db, &r, 4);
        memcpy(&c->vfp[vd * 8u + lane * 4u], &db, 4);
    }
}

static void qs_neon_scalar_mul_i(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t bits, uint32_t lane_idx, uint32_t kind, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, lanes = total / eb, lane;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    uint64_t b = qs_vget(c, vm * 8u + lane_idx * eb, eb);
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_vget(c, vn * 8u + lane * eb, eb);
        uint64_t d = (kind == 2u) ? 0u : qs_vget(c, vd * 8u + lane * eb, eb);
        uint64_t p = (a * b) & mask;
        uint64_t res = (kind == 0u) ? (d + p) : (kind == 1u) ? (d - p) : p;
        qs_vput(c, vd * 8u + lane * eb, eb, res & mask);
    }
}

static void qs_neon_vshl_reg(QsCpu *c, uint32_t vd, uint32_t shift_vn, uint32_t data_vm, uint32_t bits, uint32_t is_unsigned, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, lanes = total / eb, lane;
    uint64_t mask = (eb == 8u) ? ~(uint64_t)0 : (((uint64_t)1 << (eb * 8u)) - 1u);
    for (lane = 0; lane < lanes; lane++) {
        uint64_t data = qs_vget(c, data_vm * 8u + lane * eb, eb);
        uint64_t shbits = qs_vget(c, shift_vn * 8u + lane * eb, eb);
        uint64_t res;
        if (is_unsigned) {
            res = (shbits >= bits) ? 0u : ((data << shbits) & mask);
        } else {
            int64_t sh = (int64_t)qs_sext(shbits, eb);
            if (sh >= 0) {
                res = ((uint64_t)sh >= bits) ? 0u : ((data << (uint32_t)sh) & mask);
            } else {
                uint64_t r = (uint64_t)(-sh);
                if (r >= bits) res = ((data >> (bits - 1u)) & 1u) ? mask : 0u;
                else res = ((uint64_t)((int64_t)(qs_sext(data, eb)) >> r)) & mask;
            }
        }
        qs_vput(c, vd * 8u + lane * eb, eb, res & mask);
    }
}

static void qs_neon_cmp_i(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t bits, uint32_t kind, uint32_t is_unsigned, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, lanes = total / eb, lane;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_vget(c, vn * 8u + lane * eb, eb);
        uint64_t b = qs_vget(c, vm * 8u + lane * eb, eb);
        uint64_t out;
        int cond;
        if (kind == 0u || kind == 1u) {
            if (is_unsigned) cond = (kind == 0u) ? (a > b) : (a >= b);
            else {
                int64_t sa = (int64_t)qs_sext(a, eb), sb = (int64_t)qs_sext(b, eb);
                cond = (kind == 0u) ? (sa > sb) : (sa >= sb);
            }
        } else if (kind == 2u) cond = (a == b);
        else cond = ((a & b) != 0u);
        out = cond ? mask : 0u;
        qs_vput(c, vd * 8u + lane * eb, eb, out);
    }
}

static void qs_neon_cmp_f32(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    for (lane = 0; lane < lanes; lane++) {
        float a, b;
        uint32_t out;
        int cond;
        memcpy(&a, &c->vfp[vn * 8u + lane * 4u], 4);
        memcpy(&b, &c->vfp[vm * 8u + lane * 4u], 4);
        if (kind == 0u) cond = (a > b);
        else if (kind == 1u) cond = (a >= b);
        else cond = (a == b);
        out = cond ? 0xffffffffu : 0u;
        memcpy(&c->vfp[vd * 8u + lane * 4u], &out, 4);
    }
}

static void qs_neon_recps(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t kind, uint32_t q) {
    uint32_t lanes = q ? 4u : 2u, lane;
    for (lane = 0; lane < lanes; lane++) {
        float a, b, p, r;
        uint32_t out;
        memcpy(&a, &c->vfp[vn * 8u + lane * 4u], 4);
        memcpy(&b, &c->vfp[vm * 8u + lane * 4u], 4);
        p = a * b;
        r = (kind == 0u) ? (2.0f - p) : ((3.0f - p) * 0.5f);
        memcpy(&out, &r, 4);
        memcpy(&c->vfp[vd * 8u + lane * 4u], &out, 4);
    }
}

static void qs_neon_pair_i(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t bits, uint32_t kind, uint32_t is_unsigned) {
    uint32_t eb = bits / 8u, src_lanes = 64u / bits, pairs = src_lanes / 2u, p;
    uint64_t mask = ((uint64_t)1 << bits) - 1u, out[8];
    for (p = 0; p < pairs; p++) {
        int side;
        for (side = 0; side < 2; side++) {
            uint32_t base = side ? vm : vn;
            uint64_t a = qs_vget(c, base * 8u + (2u * p) * eb, eb);
            uint64_t b = qs_vget(c, base * 8u + (2u * p + 1u) * eb, eb);
            uint64_t res;
            if (kind == 0u) res = (a + b) & mask;
            else if (is_unsigned) res = (kind == 1u) ? (a > b ? a : b) : (a < b ? a : b);
            else {
                int64_t sa = (int64_t)qs_sext(a, eb), sb = (int64_t)qs_sext(b, eb);
                res = (kind == 1u) ? ((sa > sb) ? a : b) : ((sa < sb) ? a : b);
            }
            out[side * pairs + p] = res;
        }
    }
    for (p = 0; p < src_lanes; p++) qs_vput(c, vd * 8u + p * eb, eb, out[p]);
}

static uint32_t qs_fminmax_pair_bits(uint32_t ba, uint32_t bb, uint32_t is_min) {
    float fa, fb;
    memcpy(&fa, &ba, 4);
    memcpy(&fb, &bb, 4);
    if (fa != fa || fb != fb) return 0x7fc00000u;
    if (fa == 0.0f && fb == 0.0f) {
        uint32_t sa = ba & 0x80000000u, sb = bb & 0x80000000u;
        return is_min ? (sa | sb) : (sa & sb);
    }
    if (fa > fb) return is_min ? bb : ba;
    return is_min ? ba : bb;
}

static void qs_neon_pair_f32(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t kind) {
    uint32_t a0, a1, b0, b1, r0, r1;
    memcpy(&a0, &c->vfp[vn * 8u], 4);
    memcpy(&a1, &c->vfp[vn * 8u + 4u], 4);
    memcpy(&b0, &c->vfp[vm * 8u], 4);
    memcpy(&b1, &c->vfp[vm * 8u + 4u], 4);
    if (kind == 0u) {
        float fa0, fa1, fb0, fb1, fr0, fr1;
        memcpy(&fa0, &a0, 4); memcpy(&fa1, &a1, 4);
        memcpy(&fb0, &b0, 4); memcpy(&fb1, &b1, 4);
        fr0 = fa0 + fa1; fr1 = fb0 + fb1;
        memcpy(&r0, &fr0, 4); memcpy(&r1, &fr1, 4);
    } else {
        uint32_t is_min = (kind == 2u) ? 1u : 0u;
        r0 = qs_fminmax_pair_bits(a0, a1, is_min);
        r1 = qs_fminmax_pair_bits(b0, b1, is_min);
    }
    memcpy(&c->vfp[vd * 8u], &r0, 4);
    memcpy(&c->vfp[vd * 8u + 4u], &r1, 4);
}

static void qs_neon_mla_i(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm, uint32_t bits, uint32_t kind, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, lanes = total / eb, lane;
    uint64_t mask = ((uint64_t)1 << bits) - 1u;
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_vget(c, vn * 8u + lane * eb, eb);
        uint64_t b = qs_vget(c, vm * 8u + lane * eb, eb);
        uint64_t d = qs_vget(c, vd * 8u + lane * eb, eb);
        uint64_t res = (kind == 0u) ? (d + a * b) : (d - a * b);
        qs_vput(c, vd * 8u + lane * eb, eb, res & mask);
    }
}

static void qs_neon_replicate(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t eb, uint32_t count) {
    uint32_t k;
    uint64_t val = 0;
    for (k = 0; k < eb; k++) val |= (uint64_t)qs_ld8(addr + k) << (8u * k);
    for (k = 0; k < count * 8u; k += eb) qs_vput(c, vd * 8u + k, eb, val);
}

static uint32_t qs_shift_c(uint32_t v, uint32_t type, uint32_t amt, uint32_t cin, uint32_t *cout) {
    uint32_t res, c;
    if (type == 0u) {
        if (amt == 0u) { res = v; c = cin & 1u; }
        else { res = v << amt; c = (v >> (32u - amt)) & 1u; }
    } else if (type == 1u) {
        if (amt == 0u) { res = 0u; c = (v >> 31) & 1u; }
        else { res = v >> amt; c = (v >> (amt - 1u)) & 1u; }
    } else if (type == 2u) {
        uint32_t sign = (v >> 31) & 1u;
        if (amt == 0u) { res = sign ? 0xffffffffu : 0u; c = sign; }
        else {
            res = (v >> amt) | (sign ? (0xffffffffu << (32u - amt)) : 0u);
            c = (v >> (amt - 1u)) & 1u;
        }
    } else {
        if (amt == 0u) { res = ((cin & 1u) << 31) | (v >> 1); c = v & 1u; }
        else { res = (v >> amt) | (v << (32u - amt)); c = (res >> 31) & 1u; }
    }
    *cout = c;
    return res;
}

static float qs_s(QsCpu *c, uint32_t n) { float f; memcpy(&f, &c->vfp[n * 4], 4); return f; }
static void qs_ws(QsCpu *c, uint32_t n, float f) { memcpy(&c->vfp[n * 4], &f, 4); }
static double qs_d(QsCpu *c, uint32_t n) { double d; memcpy(&d, &c->vfp[n * 8], 8); return d; }
static void qs_wd(QsCpu *c, uint32_t n, double d) { memcpy(&c->vfp[n * 8], &d, 8); }

static void qs_fpscr_set_nzcv(QsCpu *c, uint32_t bits) {
    c->fpscr = (c->fpscr & ~QS_FPSCR_NZCV_MASK) | (bits & QS_FPSCR_NZCV_MASK);
}

static void qs_vcmpf(QsCpu *c, float a, float b) {
    if (a != a || b != b) qs_fpscr_set_nzcv(c, 0x30000000u);
    else if (a == b)      qs_fpscr_set_nzcv(c, 0x60000000u);
    else if (a > b)       qs_fpscr_set_nzcv(c, 0x20000000u);
    else                  qs_fpscr_set_nzcv(c, 0x80000000u);
}

static void qs_vcmpd(QsCpu *c, double a, double b) {
    if (a != a || b != b) qs_fpscr_set_nzcv(c, 0x30000000u);
    else if (a == b)      qs_fpscr_set_nzcv(c, 0x60000000u);
    else if (a > b)       qs_fpscr_set_nzcv(c, 0x20000000u);
    else                  qs_fpscr_set_nzcv(c, 0x80000000u);
}

static float qs_vf_frombits(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t qs_vf_bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static double qs_vd_frombits(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static uint64_t qs_vd_bits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }

static float qs_vaddf(float a, float b) {
    float r;
    if (a != a) return a;
    if (b != b) return b;
    r = a + b;
    return r != r ? qs_vf_frombits(0x7fc00000u) : r;
}

static float qs_vsubf(float a, float b) {
    float r;
    if (a != a) return a;
    if (b != b) return b;
    r = a - b;
    return r != r ? qs_vf_frombits(0x7fc00000u) : r;
}

static float qs_vmulf(float a, float b) {
    float r;
    if (a != a) return a;
    if (b != b) return b;
    r = a * b;
    return r != r ? qs_vf_frombits(0x7fc00000u) : r;
}

static float qs_vnmulf(float a, float b) {
    float r;
    if (a != a) return a;
    if (b != b) return b;
    r = -(a * b);
    return r != r ? qs_vf_frombits(0x7fc00000u) : r;
}

static float qs_vdivf(float a, float b) {
    float r;
    if (a != a) return a;
    if (b != b) return b;
    if (b == 0.0f) {
        if (a == 0.0f) return qs_vf_frombits(0x7fc00000u);
        return qs_vf_frombits(((qs_vf_bits(a) ^ qs_vf_bits(b)) & 0x80000000u) | 0x7f800000u);
    }
    r = a / b;
    return r != r ? qs_vf_frombits(0x7fc00000u) : r;
}

static double qs_vaddd(double a, double b) {
    double r;
    if (a != a) return a;
    if (b != b) return b;
    r = a + b;
    return r != r ? qs_vd_frombits(0x7ff8000000000000ULL) : r;
}

static double qs_vsubd(double a, double b) {
    double r;
    if (a != a) return a;
    if (b != b) return b;
    r = a - b;
    return r != r ? qs_vd_frombits(0x7ff8000000000000ULL) : r;
}

static double qs_vmuld(double a, double b) {
    double r;
    if (a != a) return a;
    if (b != b) return b;
    r = a * b;
    return r != r ? qs_vd_frombits(0x7ff8000000000000ULL) : r;
}

static double qs_vnmuld(double a, double b) {
    double r;
    if (a != a) return a;
    if (b != b) return b;
    r = -(a * b);
    return r != r ? qs_vd_frombits(0x7ff8000000000000ULL) : r;
}

static double qs_vdivd(double a, double b) {
    double r;
    if (a != a) return a;
    if (b != b) return b;
    if (b == 0.0) {
        if (a == 0.0) return qs_vd_frombits(0x7ff8000000000000ULL);
        return qs_vd_frombits(((qs_vd_bits(a) ^ qs_vd_bits(b)) & 0x8000000000000000ULL) | 0x7ff0000000000000ULL);
    }
    r = a / b;
    return r != r ? qs_vd_frombits(0x7ff8000000000000ULL) : r;
}

static float qs_vsqrtf(float a) {
    if (a != a) return a;
    if (a == 0.0f) return a;
    if (a < 0.0f) return qs_vf_frombits(0x7fc00000u);
    return __builtin_sqrtf(a);
}

static double qs_vsqrtd(double a) {
    if (a != a) return a;
    if (a == 0.0) return a;
    if (a < 0.0) return qs_vd_frombits(0x7ff8000000000000ULL);
    return __builtin_sqrt(a);
}

static void qs_vneg_f32(QsCpu *c, uint32_t vd, uint32_t vm) {
    uint32_t w; memcpy(&w, &c->vfp[vm * 4u], 4); w ^= 0x80000000u;
    memcpy(&c->vfp[vd * 4u], &w, 4);
}
static void qs_vabs_f32(QsCpu *c, uint32_t vd, uint32_t vm) {
    uint32_t w; memcpy(&w, &c->vfp[vm * 4u], 4); w &= 0x7fffffffu;
    memcpy(&c->vfp[vd * 4u], &w, 4);
}
static void qs_vneg_f64(QsCpu *c, uint32_t vd, uint32_t vm) {
    uint64_t w; memcpy(&w, &c->vfp[vm * 8u], 8); w ^= (uint64_t)1 << 63;
    memcpy(&c->vfp[vd * 8u], &w, 8);
}
static void qs_vabs_f64(QsCpu *c, uint32_t vd, uint32_t vm) {
    uint64_t w; memcpy(&w, &c->vfp[vm * 8u], 8); w &= ~((uint64_t)1 << 63);
    memcpy(&c->vfp[vd * 8u], &w, 8);
}

static uint32_t qs_vf2i(double x, uint32_t is_signed) {
    if (x != x) return 0x80000000u;
    if (is_signed) {
        if (x >= 2147483648.0 || x <= -2147483649.0) return 0x80000000u;
        return (uint32_t)(int32_t)x;
    }
    if (x >= 4294967296.0 || x <= -1.0) return 0x80000000u;
    return (uint32_t)x;
}

static void qs_vcvt_scalar(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t kind) {
    uint32_t raw = 0;
    switch (kind) {
    case 0u: qs_wd(c, vd, (double)qs_s(c, vm)); break;
    case 1u: qs_ws(c, vd, (float)qs_d(c, vm)); break;
    case 2u: memcpy(&raw, &c->vfp[vm * 4u], 4); qs_ws(c, vd, (float)(int32_t)raw); break;
    case 3u: memcpy(&raw, &c->vfp[vm * 4u], 4); qs_ws(c, vd, (float)raw); break;
    case 4u: memcpy(&raw, &c->vfp[vm * 4u], 4); qs_wd(c, vd, (double)(int32_t)raw); break;
    case 5u: memcpy(&raw, &c->vfp[vm * 4u], 4); qs_wd(c, vd, (double)raw); break;
    case 6u: raw = qs_vf2i((double)qs_s(c, vm), 1u); memcpy(&c->vfp[vd * 4u], &raw, 4); break;
    case 7u: raw = qs_vf2i((double)qs_s(c, vm), 0u); memcpy(&c->vfp[vd * 4u], &raw, 4); break;
    case 8u: raw = qs_vf2i(qs_d(c, vm), 1u); memcpy(&c->vfp[vd * 4u], &raw, 4); break;
    case 9u: raw = qs_vf2i(qs_d(c, vm), 0u); memcpy(&c->vfp[vd * 4u], &raw, 4); break;
    default: break;
    }
}

static uint32_t qs_vfp_get_lane(QsCpu *c, uint32_t vd, uint32_t idx, uint32_t bytes) {
    uint32_t off = vd * 8u + idx * bytes, v = 0, k;
    for (k = 0; k < bytes; k++) v |= (uint32_t)c->vfp[off + k] << (8u * k);
    return v;
}
static void qs_vfp_set_lane(QsCpu *c, uint32_t vd, uint32_t idx, uint32_t bytes, uint32_t val) {
    uint32_t off = vd * 8u + idx * bytes, k;
    for (k = 0; k < bytes; k++) c->vfp[off + k] = (uint8_t)(val >> (8u * k));
}
static void qs_vdup_core(QsCpu *c, uint32_t vd, uint32_t val, uint32_t bits, uint32_t q) {
    uint32_t eb = bits / 8u, total = q ? 16u : 8u, k, j;
    for (k = 0; k < total; k += eb)
        for (j = 0; j < eb; j++)
            c->vfp[vd * 8u + k + j] = (uint8_t)(val >> (8u * j));
}

static void qs_neon_struct(QsCpu *c, uint32_t addr, uint32_t vd, uint32_t streams,
                           uint32_t spacing, uint32_t pairs, uint32_t eb, uint32_t load) {
    uint32_t elements = 8u / eb, pair, e, s, k;
    for (pair = 0; pair < pairs; pair++)
        for (e = 0; e < elements; e++)
            for (s = 0; s < streams; s++) {
                uint32_t dreg = vd + s * spacing + pair;
                uint32_t off = dreg * 8u + e * eb;
                for (k = 0; k < eb; k++) {
                    if (load) c->vfp[off + k] = (uint8_t)qs_ld8(addr + k);
                    else qs_st8(addr + k, c->vfp[off + k]);
                }
                addr += eb;
            }
}

static void qs_neon_addhn(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm,
                          uint32_t bits, uint32_t is_sub, uint32_t round) {
    unsigned char sn[16], sm[16];
    uint32_t sb = bits / 8u, db = sb / 2u, lanes = 128u / bits, lane, k;
    uint64_t src_mask = (bits == 64u) ? ~(uint64_t)0 : (((uint64_t)1 << bits) - 1u);
    uint64_t dst_mask = ((uint64_t)1 << (db * 8u)) - 1u;
    uint64_t rnd = round ? ((uint64_t)1 << (db * 8u - 1u)) : 0u;
    for (k = 0; k < sb * lanes; k++) { sn[k] = c->vfp[vn * 8u + k]; sm[k] = c->vfp[vm * 8u + k]; }
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_le_get(sn, lane * sb, sb);
        uint64_t b = qs_le_get(sm, lane * sb, sb);
        uint64_t raw = (is_sub ? (a - b) : (a + b)) + rnd;
        raw &= src_mask;
        qs_vput(c, vd * 8u + lane * db, db, (raw >> (db * 8u)) & dst_mask);
    }
}

static int64_t qs_neon_asr64(int64_t v, uint32_t s) {
    if (s == 0u) return v;
    if (s >= 64u) return v < 0 ? -1 : 0;
    return v >= 0 ? (v >> s) : ~((~v) >> s);
}

static void qs_neon_qdml(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm,
                         uint32_t bits, uint32_t kind) {
    unsigned char sn[8], sm[8], sd[16];
    uint32_t sb = bits / 8u, db = sb * 2u, dbits = db * 8u, lanes = 64u / bits, lane, k;
    uint64_t dmask = (dbits == 64u) ? ~(uint64_t)0 : (((uint64_t)1 << dbits) - 1u);
    int64_t dmax = (dbits == 64u) ? INT64_MAX : INT32_MAX;
    int64_t dmin = (dbits == 64u) ? INT64_MIN : INT32_MIN;
    uint64_t pos_limit = (dbits == 64u) ? (uint64_t)INT64_MAX : (uint64_t)INT32_MAX;
    uint64_t neg_limit = (dbits == 64u) ? ((uint64_t)1 << 63) : ((uint64_t)1 << 31);
    for (k = 0; k < 8u; k++) { sn[k] = c->vfp[vn * 8u + k]; sm[k] = c->vfp[vm * 8u + k]; }
    for (k = 0; k < 16u; k++) sd[k] = c->vfp[vd * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        int64_t a = (int64_t)qs_sext(qs_le_get(sn, lane * sb, sb), sb);
        int64_t b = (int64_t)qs_sext(qs_le_get(sm, lane * sb, sb), sb);
        uint64_t ua = a < 0 ? (uint64_t)(-a) : (uint64_t)a;
        uint64_t ub = b < 0 ? (uint64_t)(-b) : (uint64_t)b;
        uint64_t mag = ua * ub * 2u;
        int neg = (a < 0) != (b < 0);
        int sat = 0;
        int64_t res;
        if (mag > (neg ? neg_limit : pos_limit)) {
            res = neg ? dmin : dmax;
            sat = 1;
        } else {
            res = neg ? -(int64_t)mag : (int64_t)mag;
        }
        if (kind != 0u) {
            int64_t dval = (int64_t)qs_sext(qs_le_get(sd, lane * db, db), db);
            if (kind == 1u) {
                if (res > 0 && dval > INT64_MAX - res) { res = INT64_MAX; sat = 1; }
                else if (res < 0 && dval < INT64_MIN - res) { res = INT64_MIN; sat = 1; }
                else res = dval + res;
            } else {
                if (res < 0 && dval > INT64_MAX + res) { res = INT64_MAX; sat = 1; }
                else if (res > 0 && dval < INT64_MIN + res) { res = INT64_MIN; sat = 1; }
                else res = dval - res;
            }
            if (res > dmax) { res = dmax; sat = 1; }
            else if (res < dmin) { res = dmin; sat = 1; }
        }
        if (sat) c->q = 1u;
        qs_vput(c, vd * 8u + lane * db, db, (uint64_t)res & dmask);
    }
}

static void qs_neon_shrn(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t width,
                         uint32_t imm, uint32_t kind) {
    unsigned char src[16];
    uint32_t sb = width / 8u, db = sb / 2u, lanes = 128u / width, lane, k;
    uint32_t rounded = (kind == 1u || kind == 3u || kind == 5u || kind == 7u);
    uint32_t signed_src = (kind == 2u || kind == 3u || kind == 6u || kind == 7u);
    uint32_t saturating = (kind >= 2u);
    uint32_t unsigned_dst = (kind == 4u || kind == 5u || kind == 6u || kind == 7u);
    uint64_t dmask = (db * 8u == 64u) ? ~(uint64_t)0 : (((uint64_t)1 << (db * 8u)) - 1u);
    int64_t dsmax = (int64_t)(dmask >> 1);
    int64_t dsmin = -dsmax - 1;
    for (k = 0; k < sb * lanes; k++) src[k] = c->vfp[vm * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        uint64_t raw = qs_le_get(src, lane * sb, sb);
        uint64_t out = 0;
        uint32_t sat = 0;
        if (signed_src) {
            uint64_t sbits = (uint64_t)(int64_t)qs_sext(raw, sb);
            int64_t val = qs_neon_asr64((int64_t)sbits, imm);
            if (rounded && imm > 0u) val += (int64_t)((sbits >> (imm - 1u)) & 1u);
            if (saturating) {
                if (unsigned_dst) {
                    if (val < 0) { out = 0; sat = 1; }
                    else if ((uint64_t)val > dmask) { out = dmask; sat = 1; }
                    else out = (uint64_t)val;
                } else {
                    if (val > dsmax) { out = (uint64_t)dsmax; sat = 1; }
                    else if (val < dsmin) { out = (uint64_t)dsmin; sat = 1; }
                    else out = (uint64_t)val;
                }
            } else {
                out = (uint64_t)val & dmask;
            }
        } else {
            uint64_t val = raw >> imm;
            if (rounded && imm > 0u) val += (raw >> (imm - 1u)) & 1u;
            if (saturating) {
                if (unsigned_dst) {
                    if (val > dmask) { out = dmask; sat = 1; }
                    else out = val;
                } else {
                    if (val > (uint64_t)dsmax) { out = (uint64_t)dsmax; sat = 1; }
                    else out = val;
                }
            } else {
                out = val & dmask;
            }
        }
        if (sat) c->q = 1u;
        qs_vput(c, vd * 8u + lane * db, db, out & dmask);
    }
}

static void qs_neon_qmovn(QsCpu *c, uint32_t vd, uint32_t vm, uint32_t bits, uint32_t kind) {
    unsigned char src[16];
    uint32_t sb = bits / 8u, db = sb / 2u, lanes = 128u / bits, lane, k;
    uint64_t dmask = ((uint64_t)1 << (db * 8u)) - 1u;
    int64_t dsmax = (int64_t)(dmask >> 1);
    int64_t dsmin = -dsmax - 1;
    for (k = 0; k < sb * lanes; k++) src[k] = c->vfp[vm * 8u + k];
    for (lane = 0; lane < lanes; lane++) {
        uint64_t raw = qs_le_get(src, lane * sb, sb);
        int64_t val;
        uint64_t out;
        if (kind == 1u) {
            val = (int64_t)qs_sext(raw, sb);
            if (val > dsmax) { val = dsmax; c->q = 1u; }
            else if (val < dsmin) { val = dsmin; c->q = 1u; }
            out = (uint64_t)val & dmask;
        } else if (kind == 2u) {
            if (raw > dmask) { out = dmask; c->q = 1u; }
            else out = raw;
        } else {
            val = (int64_t)qs_sext(raw, sb);
            if (val < 0) { out = 0; c->q = 1u; }
            else if ((uint64_t)val > dmask) { out = dmask; c->q = 1u; }
            else out = (uint64_t)val;
        }
        qs_vput(c, vd * 8u + lane * db, db, out);
    }
}

static void qs_neon_tbl(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm,
                        uint32_t length, uint32_t is_tbx) {
    uint8_t idx[8], old[8], table[32], out[8];
    uint32_t k, r, nbytes = 8u * length;
    for (k = 0; k < 8u; k++) { idx[k] = c->vfp[vm * 8u + k]; old[k] = c->vfp[vd * 8u + k]; }
    for (r = 0; r < length; r++)
        for (k = 0; k < 8u; k++) table[r * 8u + k] = c->vfp[(vn + r) * 8u + k];
    for (k = 0; k < 8u; k++) {
        if (idx[k] < nbytes) out[k] = table[idx[k]];
        else out[k] = is_tbx ? old[k] : 0u;
    }
    for (k = 0; k < 8u; k++) c->vfp[vd * 8u + k] = out[k];
}

static void qs_neon_long_mul_scalar(QsCpu *c, uint32_t vd, uint32_t vn, uint32_t vm,
                                    uint32_t lane_idx, uint32_t bits, uint32_t is_unsigned,
                                    uint32_t kind) {
    unsigned char sn[8], sm[8], sd[16];
    uint32_t sb = bits / 8u, db = sb * 2u, lanes = 64u / bits, lane, k;
    uint64_t mask = (db == 8u) ? ~(uint64_t)0 : (((uint64_t)1 << (db * 8u)) - 1u);
    uint64_t b;
    for (k = 0; k < 8u; k++) { sn[k] = c->vfp[vn * 8u + k]; sm[k] = c->vfp[vm * 8u + k]; }
    for (k = 0; k < 16u; k++) sd[k] = c->vfp[vd * 8u + k];
    b = qs_le_get(sm, lane_idx * sb, sb);
    if (!is_unsigned) b = qs_sext(b, sb);
    for (lane = 0; lane < lanes; lane++) {
        uint64_t a = qs_le_get(sn, lane * sb, sb);
        uint64_t prod, res;
        if (!is_unsigned) a = qs_sext(a, sb);
        prod = a * b;
        if (kind == 0u) res = prod;
        else {
            uint64_t dval = qs_le_get(sd, lane * db, db);
            res = (kind == 1u) ? (dval + prod) : (dval - prod);
        }
        qs_vput(c, vd * 8u + lane * db, db, res & mask);
    }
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
    vfp_bytes: bytes = b"\x00" * 256,
) -> str:
    """Emit a complete C program with the lifted function and a runner main."""
    body = _PROLOGUE.replace("ARENA", str(arena_size))
    body += "\nvoid qs_fn(QsCpu *cpu) {\n"
    body += emit_fn(instrs)
    body += "\n}\n\nint main(void) {\n"
    body += "    QsCpu cpu;\n    memset(&cpu, 0, sizeof cpu);\n"
    body += "    memset(mem, 0, sizeof mem);\n"
    for rn, val in regs.items():
        body += f"    cpu.r[{rn}] = {val}u;\n"
    n, z, c, v = flags
    body += f"    cpu.n = {n}u; cpu.z = {z}u; cpu.c = {c}u; cpu.v = {v}u;\n"
    for addr, val in mem_words.items():
        body += f"    qs_st32({addr}u, {val}u);\n"
    if any(vfp_bytes):
        body += "    { static const uint8_t vfp_init[256] = {" + ",".join(
            str(b) for b in vfp_bytes
        ) + "}; memcpy(cpu.vfp, vfp_init, 256); }\n"
    body += "    qs_fn(&cpu);\n"
    body += "    for (int i = 0; i < 16; i++) printf(\"%08x \", cpu.r[i]);\n"
    body += '    printf("\\n");\n'
    body += '    printf("%u %u %u %u\\n", cpu.n, cpu.z, cpu.c, cpu.v);\n'
    body += '    printf("%08x\\n", qs_fnv());\n'
    body += "    for (int i = 0; i < 64; i++) { uint32_t w; memcpy(&w, &cpu.vfp[i*4], 4);"
    body += ' printf("%08x ", w); } printf("\\n");\n'
    body += "    return 0;\n}\n"
    # memset is used, so include string.h.
    return body.replace("#include <stdint.h>", "#include <stdint.h>\n#include <string.h>")
