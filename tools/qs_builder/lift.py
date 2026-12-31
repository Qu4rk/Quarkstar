"""Manifest-driven shard codegen (Phase 3 scaffold).

Turns a binary function manifest (VA, size, code bytes) into C shards using the
repository lifter, plus a generated dispatch/vector host, a VA map for crash
symbolization, and deterministic cache keys. Output is local-only.
"""

from __future__ import annotations

import hashlib
import json
from pathlib import Path

from lifter import arm, emit_c, thumb

LIFTER_VERSION = "qs-lift-p3-3"
DEFAULT_SHARD_SIZE = 200
# Functions above this size compile quickly only at -O0; shards otherwise
# compile at -O2 so the lifted game runs at a usable speed.
BIG_FUNCTION_INSTRUCTIONS = 4000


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
    code = bytes.fromhex(fn["code_hex"])
    va = fn["va"]
    if fn.get("isa") == "arm":
        return arm.decode(code, base_addr=va)
    ranges = fn.get("data_ranges") or []
    if not ranges:
        return thumb.decode(code, base_addr=va)
    instrs: list[dict] = []
    pos = 0
    for rel, length in sorted(ranges):
        if rel > pos:
            instrs.extend(thumb.decode(code[pos:rel], base_addr=va + pos))
        # Thumb instructions are halfword aligned; odd-sized tables are padded.
        end = min(len(code), rel + ((length + 1) & ~1))
        pos = max(pos, end)
    if pos < len(code):
        instrs.extend(thumb.decode(code[pos:], base_addr=va + pos))
    return instrs


def shard_source(name: str, functions: list[dict]) -> str:
    lines = [
        "/* Generated locally by Quarkstar qs-lift. Do not commit. */",
        "#include <string.h>",
        '#include "qs_runtime.h"',
        "",
    ]
    for fn in functions:
        instrs = decode_function(fn)
        big = len(instrs) > BIG_FUNCTION_INSTRUCTIONS
        lines.append(
            f"/* shard {name} VA 0x{fn['va']:08x} size {fn['size']} */"
        )
        if big:
            lines.append("#if defined(__clang__)")
            lines.append("#pragma clang optimize off")
            lines.append("#endif")
        lines.append(f"void {fn_symbol(fn['va'])}(QsCpu *cpu) {{")
        lines.append(emit_c.emit_fn(instrs))
        lines.append("}")
        if big:
            lines.append("#if defined(__clang__)")
            lines.append("#pragma clang optimize on")
            lines.append("#endif")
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
        "#include <time.h>",
        '#include "qs_runtime.h"',
        '#include "qs_crash.h"',
        '#include "qs_exec.h"',
        '#include "qs_host.h"',
        '#include "qs_host_sdl.h"',
        "#if defined(_WIN32)",
        "#include <windows.h>",
        "#endif",
        "",
    ]
    for fn in functions:
        out.append(f"void {fn_symbol(fn['va'])}(QsCpu *cpu);")
    out.append("")
    out.append("typedef struct { uint32_t va; uint32_t size; QsFn fn; } QsEntry;")
    out.append("static const QsEntry qs_entries[] = {")
    for fn in functions:
        out.append(f"    {{0x{fn['va']:08x}u, {int(fn.get('size', 0))}u, {fn_symbol(fn['va'])}}},")
    if not functions:
        out.append("    {0u, 0u, NULL},")
    out.append("};")
    out.append("")
    out.append(
        r'''int qs_register_functions(QsDispatch *d) {
    unsigned i;
    int st;
    if (d == NULL) return QS_ERR_ARG;
    for (i = 0; i < sizeof qs_entries / sizeof qs_entries[0]; i++) {
        if (qs_entries[i].fn == NULL || qs_entries[i].va == 0u) continue;
        st = qs_dispatch_register_range(d, qs_entries[i].va, qs_entries[i].size, qs_entries[i].fn);
        if (st != QS_OK) return st;
    }
    return QS_OK;
}

static int qs_read_fbo_pixels(QsHost *h, uint32_t fbo_name, uint32_t w,
                              uint32_t hgt, uint8_t *out, uint32_t bytes) {
    uint32_t dw = 0u, dh = 0u, r;
    if (h == NULL || out == NULL || w == 0u || hgt == 0u ||
        (uint64_t)w * hgt * 4u > (uint64_t)bytes) return 0;
    if (h->gles.real_active) {
        return qs_gles_readback_rgba(&h->gles, fbo_name, 0u, 0u, w, hgt, out, bytes) == QS_OK;
    }
    if (fbo_name == 0u) {
        const uint8_t *dp = qs_gles_default_pixels(&h->gles, &dw, &dh);
        if (dp == NULL || dw < w || dh < hgt) return 0;
        for (r = 0u; r < hgt; r++)
            memcpy(out + (size_t)r * w * 4u, dp + (size_t)r * dw * 4u, (size_t)w * 4u);
        return 1;
    }
    {
        const QsGlFramebuffer *ffb = qs_gles_find_framebuffer(&h->gles, fbo_name);
        if (ffb == NULL || ffb->color == NULL || ffb->width < w || ffb->height < hgt) return 0;
        for (r = 0u; r < hgt; r++)
            memcpy(out + (size_t)r * w * 4u, ffb->color + (size_t)r * ffb->width * 4u, (size_t)w * 4u);
        return 1;
    }
}

static void qs_write_rgba_ppm(const uint8_t *pix, uint32_t w, uint32_t hgt, const char *path) {
    FILE *fo;
    uint32_t yy, xx;
    if (pix == NULL || w == 0u || hgt == 0u || path == NULL || path[0] == '\0') return;
    fo = fopen(path, "wb");
    if (fo == NULL) return;
    fprintf(fo, "P6\n%u %u\n255\n", (unsigned)w, (unsigned)hgt);
    for (yy = hgt; yy > 0u; yy--) {
        for (xx = 0u; xx < w; xx++) {
            const uint8_t *px = pix + ((size_t)(yy - 1u) * w + xx) * 4u;
            fwrite(px, 1, 3, fo);
        }
    }
    fclose(fo);
}

static void qs_write_fbo_ppm(QsHost *h, const QsGlFramebuffer *ffb, const char *path) {
    uint8_t *tmp;
    uint32_t bytes;
    if (h == NULL || ffb == NULL || ffb->width == 0u || ffb->height == 0u ||
        path == NULL || path[0] == '\0') return;
    bytes = ffb->width * ffb->height * 4u;
    tmp = (uint8_t *)malloc(bytes);
    if (tmp == NULL) return;
    if (qs_read_fbo_pixels(h, ffb->name, ffb->width, ffb->height, tmp, bytes)) {
        qs_write_rgba_ppm(tmp, ffb->width, ffb->height, path);
    }
    free(tmp);
}

static void qs_write_screenshot(QsHost *h, const char *path) {
    uint32_t sw = 0u, sh = 0u;
    uint8_t *pix = NULL;
    const char *fbsel = getenv("QS_HOST_SCREENSHOT_FB");
    uint32_t want = 0u;
    int use_default = 0;
    if (h == NULL || path == NULL || path[0] == '\0' || !h->gles_initialized) return;
    if (fbsel != NULL && fbsel[0] != '\0') {
        if (strcmp(fbsel, "default") == 0 || strcmp(fbsel, "0") == 0) use_default = 1;
        else want = (uint32_t)strtoul(fbsel, NULL, 0);
    } else {
        want = h->gles.bound_framebuffer;
    }
    if (!use_default && want != 0u) {
        const QsGlFramebuffer *fb = qs_gles_find_framebuffer(&h->gles, want);
        if (fb != NULL && fb->width > 0u && fb->height > 0u) {
            uint32_t bytes = fb->width * fb->height * 4u;
            uint8_t *buf = (uint8_t *)malloc(bytes);
            if (buf != NULL && qs_read_fbo_pixels(h, fb->name, fb->width, fb->height, buf, bytes)) {
                uint32_t bi, bnz = 0u;
                for (bi = 0u; bi < fb->width * fb->height; bi++) {
                    const uint8_t *bp = buf + (size_t)bi * 4u;
                    if (bp[0] || bp[1] || bp[2]) bnz++;
                }
                if (bnz > 0u || (fbsel != NULL && fbsel[0] != '\0')) {
                    sw = fb->width;
                    sh = fb->height;
                    pix = buf;
                } else {
                    free(buf);
                }
            } else if (buf != NULL) {
                free(buf);
            }
        }
    }
    if (pix == NULL) {
        if (h->gles.real_active) {
            uint32_t dw = h->angle.width != 0u ? h->angle.width : 480u;
            uint32_t dh = h->angle.height != 0u ? h->angle.height : 320u;
            uint32_t bytes = dw * dh * 4u;
            uint8_t *buf = (uint8_t *)malloc(bytes);
            if (buf != NULL && qs_read_fbo_pixels(h, 0u, dw, dh, buf, bytes)) {
                sw = dw;
                sh = dh;
                pix = buf;
            } else {
                free(buf);
            }
        } else {
            const uint8_t *dp = qs_gles_default_pixels(&h->gles, &sw, &sh);
            if (dp != NULL && sw > 0u && sh > 0u) {
                uint32_t bytes = sw * sh * 4u;
                uint8_t *buf = (uint8_t *)malloc(bytes);
                if (buf != NULL) {
                    memcpy(buf, dp, bytes);
                    pix = buf;
                }
            }
        }
    }
    if (pix != NULL && sw > 0u && sh > 0u) {
        qs_write_rgba_ppm(pix, sw, sh, path);
    }
    free(pix);
}

#if defined(_WIN32)
static LONG CALLBACK qs_crash_filter(EXCEPTION_POINTERS *ep) {
    const char *en = getenv("QS_CRASH_DUMP");
    EXCEPTION_RECORD *er;
    CONTEXT *cx;
    HMODULE hm = NULL;
    char mod[300];
    uintptr_t base = 0;
    uintptr_t fault = 0;
    if (en == NULL || en[0] == '\0' || ep == NULL) return EXCEPTION_CONTINUE_SEARCH;
    er = ep->ExceptionRecord;
    cx = ep->ContextRecord;
    if (er->NumberParameters >= 2u) {
        fault = (uintptr_t)er->ExceptionInformation[1];
    }
    mod[0] = '\0';
    if (GetModuleHandleExA(0x00000004u | 0x00000002u, (LPCSTR)(uintptr_t)cx->Rip, &hm) && hm != NULL) {
        GetModuleFileNameA(hm, mod, (DWORD)sizeof mod);
        base = (uintptr_t)hm;
    }
    fprintf(stderr, "QS_CRASH code=0x%08lx addr=%p rip=%p off=0x%llx module=%s rsp=%p rbp=%p rax=%p rbx=%p rcx=%p rdx=%p rsi=%p rdi=%p r8=%p r9=%p r10=%p r11=%p r12=%p r13=%p r14=%p r15=%p\n",
            (unsigned long)er->ExceptionCode, er->ExceptionAddress,
            (void *)(uintptr_t)cx->Rip,
            (unsigned long long)((uintptr_t)cx->Rip - base),
            mod[0] != '\0' ? mod : "-",
            (void *)(uintptr_t)cx->Rsp, (void *)(uintptr_t)cx->Rbp,
            (void *)(uintptr_t)cx->Rax, (void *)(uintptr_t)cx->Rbx,
            (void *)(uintptr_t)cx->Rcx, (void *)(uintptr_t)cx->Rdx,
            (void *)(uintptr_t)cx->Rsi, (void *)(uintptr_t)cx->Rdi,
            (void *)(uintptr_t)cx->R8, (void *)(uintptr_t)cx->R9,
            (void *)(uintptr_t)cx->R10, (void *)(uintptr_t)cx->R11,
            (void *)(uintptr_t)cx->R12,             (void *)(uintptr_t)cx->R13, (void *)(uintptr_t)cx->R14,
            (void *)(uintptr_t)cx->R15);
    fprintf(stderr, "QS_CRASH_FAULT addr=%p params=%lu\n", (void *)fault,
            (unsigned long)er->NumberParameters);
    if (fault != 0u) {
        MEMORY_BASIC_INFORMATION mbi;
        memset(&mbi, 0, sizeof mbi);
        if (VirtualQuery((LPCVOID)fault, &mbi, sizeof mbi) != 0u) {
            fprintf(stderr, "QS_CRASH_MEM fault=%p base=%p allocbase=%p size=0x%llx state=0x%lx protect=0x%lx type=0x%lx\n",
                    (void *)fault, mbi.BaseAddress, mbi.AllocationBase,
                    (unsigned long long)mbi.RegionSize,
                    (unsigned long)mbi.State, (unsigned long)mbi.Protect,
                    (unsigned long)mbi.Type);
        }
    }
    fflush(stderr);
    fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

static int qs_run_host(const char *path, const char *bundle_root, const char *data_root, uint32_t max_dispatches, uint32_t frames) {
    FILE *fp;
    long len;
    uint8_t *data;
    QsHost *hp = (QsHost *)calloc(1u, sizeof *hp);
    QsHost *h;
    uint32_t ran = 0u, steps = 0u;
    uint32_t frame_calls = 0u, frame_presents = 0u, frame_callbacks = 0u;
    uint64_t now_ms = 0u;
    const char *touch_env = getenv("QS_HOST_TOUCH");
    const char *touch_file_env = getenv("QS_HOST_TOUCH_FILE");
    const char *touch_hold_env = getenv("QS_HOST_TOUCH_HOLD");
    unsigned touch_hold_default = 0u;
    const char *shot_path = getenv("QS_HOST_SCREENSHOT");
    const char *shot_each = getenv("QS_HOST_SCREENSHOT_EACH");
    const char *shot_frame_env = getenv("QS_HOST_SCREENSHOT_FRAME");
    unsigned long shot_frame = 0ul;
    const char *fbrange_env = getenv("QS_HOST_SCREENSHOT_FB_RANGE");
    unsigned long fb_range_from = 0ul, fb_range_to = 0ul;
    int fb_range_set = 0;
    const char *shot_frames_env = getenv("QS_HOST_SHOT_FB_FRAMES");
    unsigned shot_frames[64];
    unsigned shot_frame_n = 0u;
    const char *frame_ms_env = getenv("QS_HOST_FRAME_MS");
    unsigned long frame_ms = 16ul;
    const char *soft_from_env = getenv("QS_HOST_SOFT_GLES_FROM");
    unsigned long soft_from = 0ul;
    const char *sdl_env = getenv("QS_HOST_SDL");
    const char *sdl_ev_env = getenv("QS_HOST_SDL_EVENTS");
    unsigned sdl_w = 480u, sdl_h = 320u;
    int sdl_active = 0;
    int sdl_capture_done = 0;
    int st;
#if defined(_WIN32)
    if (getenv("QS_CRASH_DUMP") != NULL) {
        static int qs_crash_handler_installed = 0;
        if (!qs_crash_handler_installed) {
            AddVectoredExceptionHandler(1u, qs_crash_filter);
            qs_crash_handler_installed = 1;
        }
    }
#endif
    fp = fopen(path, "rb");
    if (fp == NULL) {
        fprintf(stderr, "cannot open %s\n", path);
        return 2;
    }
    if (fseek(fp, 0, SEEK_END) != 0 || (len = ftell(fp)) <= 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        fprintf(stderr, "cannot size %s\n", path);
        return 2;
    }
    data = (uint8_t *)malloc((size_t)len);
    if (data == NULL || fread(data, 1, (size_t)len, fp) != (size_t)len) {
        free(data);
        fclose(fp);
        fprintf(stderr, "cannot read %s\n", path);
        return 2;
    }
    fclose(fp);
    if (frame_ms_env != NULL && frame_ms_env[0] != '\0') {
        frame_ms = strtoul(frame_ms_env, NULL, 0);
        if (frame_ms == 0ul) frame_ms = 16ul;
    }
    if (soft_from_env != NULL && soft_from_env[0] != '\0') {
        soft_from = strtoul(soft_from_env, NULL, 0);
    }
    if (sdl_env != NULL && sdl_env[0] != '\0') {
        if (sscanf(sdl_env, "%ux%u", &sdl_w, &sdl_h) != 2 || sdl_w == 0u || sdl_h == 0u) {
            sdl_w = 480u;
            sdl_h = 320u;
        }
    }
    if (touch_hold_env != NULL && touch_hold_env[0] != '\0') {
        touch_hold_default = (unsigned)strtoul(touch_hold_env, NULL, 0);
    }
    if (shot_frame_env != NULL && shot_frame_env[0] != '\0') {
        shot_frame = strtoul(shot_frame_env, NULL, 0);
    }
    if (fbrange_env != NULL && fbrange_env[0] != '\0' &&
        sscanf(fbrange_env, "%lu-%lu", &fb_range_from, &fb_range_to) == 2) {
        fb_range_set = 1;
    }
    if (shot_frames_env != NULL && shot_frames_env[0] != '\0') {
        const char *p = shot_frames_env;
        while (*p != '\0' && shot_frame_n < 64u) {
            char *endp = NULL;
            unsigned long v = strtoul(p, &endp, 0);
            if (endp == p) break;
            shot_frames[shot_frame_n++] = (unsigned)v;
            p = endp;
            while (*p == ',' || *p == ' ') p++;
        }
    }
    if (hp == NULL) {
        free(data);
        return 2;
    }
    h = hp;
    st = qs_host_init(h, data, (uint32_t)len, bundle_root, data_root, "gangstar4");
    {
        const char *angle_env = getenv("QS_HOST_ANGLE");
        if (st == QS_OK && angle_env != NULL && angle_env[0] != '\0' && h->gles_initialized) {
            uint32_t aw = 480u, ah = 320u;
            (void)sscanf(angle_env, "%ux%u", &aw, &ah);
            if (aw == 0u) aw = 480u;
            if (ah == 0u) ah = 320u;
            {
                int ast = qs_host_angle_try_dynamic(h, aw, ah, "Quarkstar");
                fprintf(stderr, "QS_HOST_ANGLE st=%d active=%d backend=%s error=%s\n",
                        ast, h->angle.active,
                        h->angle.backend_name[0] != '\0' ? h->angle.backend_name : "-",
                        h->angle.error[0] != '\0' ? h->angle.error : "-");
                fflush(stderr);
            }
        }
    }
    if (st == QS_OK && getenv("QS_HOST_SOFT_GLES") != NULL && h->gles_initialized) {
        st = qs_gles_soft_init(&h->gles, 480u, 320u);
    }
    if (st == QS_OK && sdl_env != NULL && sdl_env[0] != '\0') {
        int sst = qs_host_sdl_init(h, sdl_w, sdl_h, "Quarkstar");
        fprintf(stderr, "QS_HOST_SDL st=%d active=%d soft=%d error=%s\n",
                sst, h->sdl != NULL ? 1 : 0,
                (h->gles_initialized && h->gles.soft != NULL) ? 1 : 0,
                h->sdl != NULL ? qs_host_sdl_last_error(h) : "-");
        fflush(stderr);
        if (sst == QS_OK) sdl_active = 1;
    }
    if (st == QS_OK) {
        st = qs_register_functions(&h->dispatch);
        if (st == QS_OK) st = qs_host_run_initializers(h, 0u, &ran);
        if (st == QS_OK) st = qs_host_run(h, max_dispatches, &steps);
    }
    while (st == QS_OK && frame_calls < frames) {
        QsHostFrameStats fs;
        clock_t t0 = clock();
        now_ms += (uint64_t)frame_ms;
        if (getenv("QS_HOST_FRAME_LOG") != NULL) {
            fprintf(stderr, "QS_FRAME_BEGIN %u\n", (unsigned)(frame_calls + 1u));
            fflush(stderr);
        }
        if (st == QS_OK && soft_from != 0ul && h->gles_initialized &&
            h->gles.soft == NULL && frame_calls + 1ul >= soft_from) {
            (void)qs_gles_soft_init(&h->gles, 480u, 320u);
        }
        {
            const char *gtr = getenv("QS_TRACE_GL_FRAMES");
            unsigned long ga = 0ul, gb = 0ul;
            if (gtr != NULL && sscanf(gtr, "%lu-%lu", &ga, &gb) == 2) {
                unsigned long gf = (unsigned long)(frame_calls + 1u);
                qs_exec_set_gl_trace((gf >= ga && gf <= gb) ? 1 : 0);
            }
        }
        st = qs_host_frame(h, now_ms, &fs);
        if (st != QS_OK) break;
        if (getenv("QS_HOST_FRAME_LOG") != NULL) {
            fprintf(stderr, "QS_FRAME_END %u st=%d presents=%u timers=%u draws=%u cpu_ms=%ld\n",
                    (unsigned)(frame_calls + 1u), st, (unsigned)fs.presents,
                    (unsigned)fs.timers_ran, (unsigned)h->gles.draw_calls,
                    (long)((clock() - t0) * 1000 / CLOCKS_PER_SEC));
            fflush(stderr);
        }
        frame_calls++;
        frame_presents += fs.presents;
        frame_callbacks += fs.timers_ran;
        if (st == QS_OK && sdl_active) {
            const char *cap_env = getenv("QS_HOST_SDL_CAPTURE_FROM");
            if (cap_env != NULL && cap_env[0] != '\0') {
                unsigned long cf = strtoul(cap_env, NULL, 0);
                if (!sdl_capture_done && cf != 0ul && (unsigned long)frame_calls >= cf &&
                    !h->input.cursor_captured) {
                    (void)qs_input_set_cursor_captured(&h->input, 1);
                    if (h->adapt_initialized) qs_adapt_set_gameplay(&h->adapt, 1);
                    sdl_capture_done = 1;
                    fprintf(stderr, "QS_HOST_SDL_CAPTURE f=%u\n", (unsigned)frame_calls);
                    fflush(stderr);
                }
            }
            if (sdl_ev_env != NULL && sdl_ev_env[0] != '\0') {
                FILE *ef = fopen(sdl_ev_env, "r");
                if (ef != NULL) {
                    char eline[256];
                    while (fgets(eline, sizeof eline, ef) != NULL) {
                        unsigned efnum = 0u;
                        char ekind[16];
                        int ea = 0, eb = 0, ec = 0, ed = 0;
                        if (eline[0] == '#' || eline[0] == '\n' || eline[0] == '\r') continue;
                        ekind[0] = '\0';
                        if (sscanf(eline, "%u,%15[a-z_],%d,%d,%d,%d", &efnum, ekind, &ea, &eb, &ec, &ed) < 3) continue;
                        if (efnum != (unsigned)frame_calls) continue;
                        {
                            int pr = 1;
                            if (strcmp(ekind, "frame_ms") == 0) {
                                if (ea > 0) frame_ms = (unsigned long)ea;
                            } else if (strcmp(ekind, "down") == 0) {
                                (void)qs_host_sdl_push_mouse_motion(h, ea, eb, 0, 0, 0u);
                                pr = qs_host_sdl_push_mouse_button(h, ea, eb, 1u, 1);
                            } else if (strcmp(ekind, "up") == 0) {
                                (void)qs_host_sdl_push_mouse_motion(h, ea, eb, 0, 0, 1u);
                                pr = qs_host_sdl_push_mouse_button(h, ea, eb, 1u, 0);
                            } else if (strcmp(ekind, "move") == 0) {
                                pr = qs_host_sdl_push_mouse_motion(h, ea, eb, ec, ed, 1u);
                            } else if (strcmp(ekind, "key") == 0) {
                                pr = qs_host_sdl_push_key(h, (uint32_t)ea, eb);
                            } else if (strcmp(ekind, "focus") == 0) {
                                pr = qs_host_sdl_push_focus(h, ea);
                            } else if (strcmp(ekind, "padaxis") == 0) {
                                qs_input_set_gamepad_connected(&h->input, 1);
                                qs_input_set_gamepad_axis(&h->input, (uint32_t)ea,
                                                          (float)eb / 1000.0f);
                            } else if (strcmp(ekind, "padbutton") == 0) {
                                qs_input_set_gamepad_connected(&h->input, 1);
                                qs_input_set_gamepad_button(&h->input, (uint32_t)ea, eb);
                            } else if (strcmp(ekind, "capture") == 0) {
                                (void)qs_input_set_cursor_captured(&h->input, ea);
                                if (h->adapt_initialized) qs_adapt_set_gameplay(&h->adapt, ea);
                            }
                            if (getenv("QS_TRACE_TOUCH") != NULL) {
                                fprintf(stderr, "QS_HOST_SDL_EVENT f=%u %s %d %d push=%d\n",
                                        (unsigned)frame_calls, ekind, ea, eb, pr);
                                fflush(stderr);
                            }
                        }
                    }
                    fclose(ef);
                }
            }
            if (!qs_host_sdl_pump(h)) {
                fprintf(stderr, "QS_HOST_SDL_QUIT f=%u\n", (unsigned)frame_calls);
                fflush(stderr);
                break;
            }
            {
                int bt = qs_host_sdl_bridge_input(h);
                if (bt > 0 && getenv("QS_TRACE_TOUCH") != NULL) {
                    fprintf(stderr, "QS_HOST_SDL_BRIDGE f=%u touches=%d delivered=%u\n",
                            (unsigned)frame_calls, bt,
                            (unsigned)h->foundation.touches_delivered);
                    fflush(stderr);
                }
            }
        }
        {
            const char *vfe = getenv("QS_HOST_VFS_FLUSH_EVERY");
            if (vfe != NULL && h->vfs.data_root[0] != '\0') {
                unsigned long vn = strtoul(vfe, NULL, 0);
                if (vn == 0ul) vn = 1ul;
                if ((unsigned long)frame_calls % vn == 0ul) {
                    uint32_t vexp = 0u, vskip = 0u;
                    int vst = qs_vfs_export_memory(&h->vfs, &vexp, &vskip);
                    fprintf(stderr, "QS_VFS_FLUSH_EACH f=%u st=%d exported=%u skipped=%u\n",
                            (unsigned)frame_calls, vst, (unsigned)vexp, (unsigned)vskip);
                    fflush(stderr);
                }
            }
        }
        if (touch_env != NULL && touch_env[0] != '\0') {
            const char *p = touch_env;
            while (*p != '\0') {
                unsigned tf = 0u, hold = touch_hold_default;
                double tx = 0.0, ty = 0.0;
                int used = 0;
                if (sscanf(p, "%u,%lf,%lf%n", &tf, &tx, &ty, &used) == 3 && used > 0) {
                    if (p[used] == ',') {
                        unsigned h = 0u;
                        int used2 = 0;
                        if (sscanf(p + used, ",%u%n", &h, &used2) == 1 && used2 > 0) {
                            hold = h;
                            used += used2;
                        }
                    }
                    if (tf == frame_calls) {
                        st = qs_host_deliver_touch(h, (float)tx, (float)ty, 0u);
                        if (st == QS_OK && hold == 0u)
                            st = qs_host_deliver_touch(h, (float)tx, (float)ty, 2u);
                        if (st != QS_OK) break;
                    }
                    if (st == QS_OK && hold > 0u && tf + hold == frame_calls) {
                        st = qs_host_deliver_touch(h, (float)tx, (float)ty, 2u);
                        if (st != QS_OK) break;
                    }
                    p += used;
                    while (*p == ';' || *p == ' ') p++;
                } else {
                    break;
                }
            }
            if (st != QS_OK) break;
        }
        if (st == QS_OK && touch_file_env != NULL && touch_file_env[0] != '\0') {
            /* Lines of "frame,x,y[,hold]" appended by an external tool while
             * the run is live; each line is delivered on its frame. */
            FILE *tf = fopen(touch_file_env, "r");
            if (tf != NULL) {
                char line[256];
                while (st == QS_OK && fgets(line, sizeof line, tf) != NULL) {
                    unsigned tfnum = 0u, hold = touch_hold_default, slot = 0u;
                    double tx = 0.0, ty = 0.0;
                    int used = 0;
                    if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
                    if (sscanf(line, "%u,%lf,%lf%n", &tfnum, &tx, &ty, &used) == 3 && used > 0) {
                        if (line[used] == ',') {
                            unsigned h = 0u;
                            int used2 = 0;
                            if (sscanf(line + used, ",%u%n", &h, &used2) == 1 && used2 > 0) {
                                hold = h;
                                used += used2;
                                if (line[used] == ',') {
                                    unsigned sl = 0u;
                                    int used3 = 0;
                                    if (sscanf(line + used, ",%u%n", &sl, &used3) == 1 && used3 > 0) slot = sl;
                                }
                            }
                        }
                        if (tfnum == frame_calls) {
                            fprintf(stderr, "QS_TOUCH_FILE begin f=%u x=%.1f y=%.1f hold=%u slot=%u\n",
                                    (unsigned)frame_calls, tx, ty, hold, slot);
                            fflush(stderr);
                            st = qs_host_deliver_touch_slot(h, slot, (float)tx, (float)ty, 0u);
                            if (st == QS_OK && hold == 0u)
                                st = qs_host_deliver_touch_slot(h, slot, (float)tx, (float)ty, 2u);
                        }
                        if (st == QS_OK && hold > 0u && tfnum + hold == frame_calls) {
                            st = qs_host_deliver_touch_slot(h, slot, (float)tx, (float)ty, 2u);
                        }
                    }
                }
                fclose(tf);
            }
        }
        if (st == QS_OK && shot_each != NULL && shot_each[0] != '\0'
            && getenv("QS_HOST_SCREENSHOT_ALL_FB") != NULL) {
            int shot_fb_want = 1;
            unsigned sfi;
            if (fb_range_set)
                shot_fb_want = (frame_calls >= fb_range_from && frame_calls <= fb_range_to);
            if (shot_frames_env != NULL && shot_frame_n > 0u) {
                shot_fb_want = 0;
                for (sfi = 0u; sfi < shot_frame_n; sfi++)
                    if (shot_frames[sfi] == (unsigned)frame_calls) shot_fb_want = 1;
            }
            if (shot_fb_want) {
            char ppath[1024];
            uint32_t fbi;
            for (fbi = 0u; fbi < QS_GLES_MAX_FRAMEBUFFERS; fbi++) {
                const QsGlFramebuffer *ffb = &h->gles.framebuffers[fbi];
                if (!ffb->used || ffb->width == 0u || ffb->height == 0u) continue;
                if (!h->gles.real_active && ffb->color == NULL) continue;
                snprintf(ppath, sizeof ppath, "%s_f%u_fb%u.ppm", shot_each,
                         (unsigned)frame_calls, (unsigned)ffb->name);
                qs_write_fbo_ppm(h, ffb, ppath);
            }
            }
        }
        if (st == QS_OK && getenv("QS_HOST_FBO_EACH") != NULL) {
            uint32_t ddi, ddnz = 0u, ddw = 0u, ddh = 0u, fbi;
            const uint8_t *dpix = qs_gles_default_pixels(&h->gles, &ddw, &ddh);
            if (dpix != NULL) {
                for (ddi = 0u; ddi < ddw * ddh; ddi++) {
                    const uint8_t *dpp = dpix + (size_t)ddi * 4u;
                    if (dpp[0] || dpp[1] || dpp[2]) ddnz++;
                }
            }
            fprintf(stderr, "QS_FBO_EACH f=%u default=%u", (unsigned)frame_calls, (unsigned)ddnz);
            for (fbi = 0u; fbi < QS_GLES_MAX_FRAMEBUFFERS; fbi++) {
                const QsGlFramebuffer *ffb = &h->gles.framebuffers[fbi];
                uint32_t fnz = 0u, fi2;
                if (!ffb->used || ffb->color == NULL) continue;
                for (fi2 = 0u; fi2 < ffb->width * ffb->height; fi2++) {
                    const uint8_t *fp = ffb->color + (size_t)fi2 * 4u;
                    if (fp[0] || fp[1] || fp[2]) fnz++;
                }
                fprintf(stderr, " fb%u=%u", (unsigned)ffb->name, (unsigned)fnz);
            }
            fprintf(stderr, "\n");
        }
        if (st == QS_OK && shot_path != NULL && shot_path[0] != '\0'
            && shot_frame != 0ul && shot_frame == (unsigned long)frame_calls) {
            qs_write_screenshot(h, shot_path);
            if (getenv("QS_HOST_SCREENSHOT_ALL_FB") != NULL) {
                uint32_t fbi;
                for (fbi = 0u; fbi < QS_GLES_MAX_FRAMEBUFFERS; fbi++) {
                    const QsGlFramebuffer *ffb = &h->gles.framebuffers[fbi];
                    char ppath[1024];
                    if (!ffb->used || ffb->width == 0u || ffb->height == 0u) continue;
                    if (!h->gles.real_active && ffb->color == NULL) continue;
                    snprintf(ppath, sizeof ppath, "%s_fb%u.ppm", shot_path,
                             (unsigned)ffb->name);
                    qs_write_fbo_ppm(h, ffb, ppath);
                }
            }
        }
        if (st == QS_OK && shot_each != NULL && shot_each[0] != '\0') {
            char pathbuf[1024];
            snprintf(pathbuf, sizeof pathbuf, "%s_f%u.ppm", shot_each, (unsigned)frame_calls);
            qs_write_screenshot(h, pathbuf);
        }
        if (st == QS_OK && h->mem.pages != NULL) {
            const char *sfr = getenv("QS_HOST_SCAN_FRAMES");
            const char *shex = getenv("QS_HOST_SCAN_HEX");
            if (sfr != NULL && sfr[0] != '\0' && shex != NULL && shex[0] != '\0') {
                unsigned fa = 0u, fb = 0u;
                if (sscanf(sfr, "%u-%u", &fa, &fb) == 2 && frame_calls >= fa && frame_calls <= fb) {
                    size_t hl = strlen(shex), plen2 = hl / 2u, pi2;
                    uint8_t pat2[128];
                    if (plen2 > 0u && plen2 <= sizeof pat2) {
                        int ok = 1;
                        for (pi2 = 0u; pi2 < plen2; pi2++) {
                            unsigned hv = 0u;
                            if (sscanf(shex + pi2 * 2u, "%2x", &hv) != 1) { ok = 0; break; }
                            pat2[pi2] = (uint8_t)hv;
                        }
                        if (ok) {
                            uint32_t pg;
                            unsigned nhits = 0u;
                            for (pg = 0u; pg < QS_GUEST_PAGE_COUNT; pg++) {
                                const uint8_t *page = h->mem.pages[pg];
                                size_t off;
                                if (page == NULL) continue;
                                for (off = 0u; off + plen2 <= QS_GUEST_PAGE_SIZE; off++) {
                                    if (memcmp(page + off, pat2, plen2) != 0) continue;
                                    nhits++;
                                    fprintf(stderr, "QS_HEX_FRAME f=%u hit=0x%08x\n", (unsigned)frame_calls, (unsigned)((pg << QS_GUEST_PAGE_SHIFT) | (uint32_t)off));
                                }
                            }
                            if (nhits == 0u) fprintf(stderr, "QS_HEX_FRAME f=%u hits=0\n", (unsigned)frame_calls);
                        }
                    }
                }
            }
        }
    }
    if (st == QS_OK && shot_path != NULL && shot_path[0] != '\0' && shot_frame == 0ul) {
        qs_write_screenshot(h, shot_path);
    }
    if (st == QS_OK && getenv("QS_HOST_VFS_FLUSH") != NULL && h->vfs.data_root[0] != '\0') {
        uint32_t vexp = 0u, vskip = 0u;
        int vst = qs_vfs_export_memory(&h->vfs, &vexp, &vskip);
        fprintf(stderr, "QS_VFS_FLUSH st=%d exported=%u skipped=%u\n", vst, (unsigned)vexp, (unsigned)vskip);
        fflush(stderr);
    }
    {
        const char *dm = getenv("QS_HOST_DUMP_MEM");
        if (dm != NULL && dm[0] != '\0' && h->mem.pages != NULL) {
            const char *dw = getenv("QS_HOST_DUMP_MEM_WORDS");
            unsigned long words = dw != NULL && dw[0] != '\0' ? strtoul(dw, NULL, 0) : 64ul;
            const char *dp = dm;
            while (*dp != '\0' && words > 0ul) {
                char *end = NULL;
                unsigned long addr = strtoul(dp, &end, 0);
                unsigned long wi;
                if (end == dp) break;
                fprintf(stderr, "QS_MEM base=0x%08lx\n", addr);
                for (wi = 0ul; wi < words; wi++) {
                    uint32_t w = 0u;
                    float f;
                    if (qs_mem_read32(&h->mem, (uint32_t)(addr + wi * 4ul), &w) != QS_OK) break;
                    memcpy(&f, &w, 4);
                    fprintf(stderr, "QS_MEM +%03lx: 0x%08x %.6g\n", wi * 4ul, (unsigned)w, (double)f);
                }
                dp = end;
                while (*dp == ';' || *dp == ',' || *dp == ' ') dp++;
            }
        }
    }
    {
        const char *te = getenv("QS_HOST_DUMP_TEX");
        if (te != NULL && te[0] != '\0' && h->gles_initialized) {
            uint32_t ti;
            for (ti = 0u; ti < QS_GLES_MAX_TEXTURES; ti++) {
                const QsGlTexture *tx = &h->gles.textures[ti];
                char tpath[512];
                FILE *tf;
                uint32_t ty, tx2;
                if (!tx->used || tx->rgba == NULL || tx->width == 0u || tx->height == 0u ||
                    tx->rgba_len < (uint64_t)tx->width * tx->height * 4u) continue;
                if (strcmp(te, "all") != 0) {
                    const char *tp = te;
                    int found = 0;
                    while (*tp != '\0') {
                        char *te2 = NULL;
                        unsigned long want = strtoul(tp, &te2, 0);
                        if (te2 == tp) break;
                        if ((uint32_t)want == tx->name) { found = 1; break; }
                        tp = te2;
                        while (*tp == ';' || *tp == ',' || *tp == ' ') tp++;
                    }
                    if (!found) continue;
                }
                snprintf(tpath, sizeof tpath, "%s%u.ppm", getenv("QS_HOST_DUMP_TEX_PREFIX") != NULL ? getenv("QS_HOST_DUMP_TEX_PREFIX") : "local_run/tmp/tex_", (unsigned)tx->name);
                tf = fopen(tpath, "wb");
                if (tf == NULL) continue;
                fprintf(tf, "P6\n%u %u\n255\n", (unsigned)tx->width, (unsigned)tx->height);
                for (ty = tx->height; ty > 0u; ty--) {
                    for (tx2 = 0u; tx2 < tx->width; tx2++) {
                        const uint8_t *px = tx->rgba + ((size_t)(ty - 1u) * tx->width + tx2) * 4u;
                        fwrite(px, 1, 3, tf);
                    }
                }
                fclose(tf);
                fprintf(stderr, "QS_TEX_DUMP name=%u w=%u h=%u path=%s\n", (unsigned)tx->name, (unsigned)tx->width, (unsigned)tx->height, tpath);
            }
        }
    }
    {
        const char *he = getenv("QS_HOST_SCAN_HEX");
        if (he != NULL && he[0] != '\0' && h->mem.pages != NULL) {
            size_t hlen = strlen(he);
            uint8_t pat[128];
            size_t plen = hlen / 2u, pi;
            if (plen > 0u && plen <= sizeof pat) {
                for (pi = 0u; pi < plen; pi++) {
                    unsigned hv = 0u;
                    if (sscanf(he + pi * 2u, "%2x", &hv) != 1) { plen = 0u; break; }
                    pat[pi] = (uint8_t)hv;
                }
            } else plen = 0u;
            if (plen > 0u) {
                uint32_t pg;
                for (pg = 0u; pg < QS_GUEST_PAGE_COUNT; pg++) {
                    const uint8_t *page = h->mem.pages[pg];
                    size_t off;
                    if (page == NULL) continue;
                    for (off = 0u; off + plen <= QS_GUEST_PAGE_SIZE; off++) {
                        if (memcmp(page + off, pat, plen) != 0) continue;
                        {
                            uint32_t hit = (pg << QS_GUEST_PAGE_SHIFT) | (uint32_t)off;
                            const char *dp = getenv("QS_HOST_SCAN_HEX_DUMP");
                            fprintf(stderr, "QS_HEX hit=0x%08x len=%zu\n", (unsigned)hit, plen);
                            if (dp != NULL && dp[0] != '\0') {
                                const char *sz = getenv("QS_HOST_SCAN_HEX_SIZE");
                                uint32_t total = sz != NULL && sz[0] != '\0' ? (uint32_t)strtoul(sz, NULL, 0) : 524288u;
                                const char *offe = getenv("QS_HOST_SCAN_HEX_OFF");
                                int32_t rel = offe != NULL && offe[0] != '\0' ? (int32_t)strtol(offe, NULL, 0) : 0;
                                uint32_t base = (uint32_t)((int64_t)hit + rel);
                                FILE *hf = fopen(dp, "wb");
                                if (hf != NULL) {
                                    uint32_t wrote = 0u;
                                    while (wrote < total) {
                                        uint8_t buf[16384];
                                        uint32_t chunk = total - wrote < sizeof buf ? total - wrote : (uint32_t)sizeof buf;
                                        if (qs_mem_read(&h->mem, base + wrote, buf, chunk) != QS_OK) break;
                                        fwrite(buf, 1, chunk, hf);
                                        wrote += chunk;
                                    }
                                    fclose(hf);
                                    fprintf(stderr, "QS_HEX_DUMP hit=0x%08x base=0x%08x wrote=%u path=%s\n", (unsigned)hit, (unsigned)base, (unsigned)wrote, dp);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    {
        const char *pe = getenv("QS_HOST_SCAN_PTR");
        if (pe != NULL && pe[0] != '\0' && h->mem.pages != NULL) {
            const char *pp = pe;
            while (*pp != '\0') {
                char *endp = NULL;
                unsigned long pv = strtoul(pp, &endp, 0);
                uint32_t pg;
                if (endp == pp) break;
                for (pg = 0u; pg < QS_GUEST_PAGE_COUNT; pg++) {
                    const uint8_t *page = h->mem.pages[pg];
                    uint32_t off;
                    if (page == NULL) continue;
                    for (off = 0u; off + 4u <= QS_GUEST_PAGE_SIZE; off += 4u) {
                        uint32_t wv = 0u;
                        memcpy(&wv, page + off, 4u);
                        if (wv == (uint32_t)pv) {
                            uint32_t hit = (pg << QS_GUEST_PAGE_SHIFT) | off;
                            uint32_t base = hit > 64u ? hit - 64u : 0u, a;
                            fprintf(stderr, "QS_PTR ptr=0x%08lx hit=0x%08x base=0x%08x\n", pv, (unsigned)hit, (unsigned)base);
                            for (a = base; a < hit + 128u; a += 4u) {
                                uint32_t w = 0u;
                                if (qs_mem_read32(&h->mem, a, &w) != QS_OK) break;
                                fprintf(stderr, " %s%08x:%08x", a == base ? "" : " ", (unsigned)a, (unsigned)w);
                            }
                            fprintf(stderr, "\n");
                        }
                    }
                }
                pp = endp;
                while (*pp == ';' || *pp == ',' || *pp == ' ') pp++;
            }
        }
    }
    {
        const char *ss = getenv("QS_HOST_SCAN_STR");
        if (ss != NULL && ss[0] != '\0' && h->mem.pages != NULL) {
            size_t sl = strlen(ss);
            uint32_t pg;
            for (pg = 0u; pg < QS_GUEST_PAGE_COUNT; pg++) {
                const uint8_t *pp = h->mem.pages[pg];
                size_t off;
                if (pp == NULL || sl == 0u || sl > QS_GUEST_PAGE_SIZE) continue;
                for (off = 0u; off + sl <= QS_GUEST_PAGE_SIZE; off++) {
                    if (memcmp(pp + off, ss, sl) != 0) continue;
                    {
                        uint32_t hit = (pg << QS_GUEST_PAGE_SHIFT) | (uint32_t)off;
                        uint32_t start = hit > 512u ? hit - 512u : 0u;
                        uint32_t end = hit + 2048u, a;
                        fprintf(stderr, "QS_SCAN hit=0x%08x ctx_start=0x%08x\n", (unsigned)hit, (unsigned)start);
                        for (a = start; a < end; a++) {
                            uint32_t b = 0u;
                            if (qs_mem_read8(&h->mem, a, &b) != QS_OK) break;
                            if (b == 10u || b == 9u || (b >= 32u && b < 127u)) fputc((int)b, stderr);
                            else if (b == 0u) fprintf(stderr, "\\0");
                            else fprintf(stderr, "\\x%02x", (unsigned)b);
                        }
                        fprintf(stderr, "\nQS_SCAN_END hit=0x%08x\n", (unsigned)hit);
                    }
                }
            }
        }
    }
    if (getenv("QS_HOST_DUMP_STATE") != NULL) {
        uint32_t di;
        uint32_t tcount = 0u, bcount = 0u, fcount = 0u;
        const QsHostObject *rv = qs_foundation_find_host(&h->foundation, h->foundation.root_vc);
        const QsHostObject *kw = qs_foundation_find_host(&h->foundation, h->foundation.key_window);
        fprintf(stderr, "QS_STATE foundation_objects=%u key_window=0x%08x root_vc=0x%08x layout_count=%u\n",
                h->foundation.object_count, h->foundation.key_window, h->foundation.root_vc, h->foundation.layout_count);
        fprintf(stderr, "QS_HIER root_vc=0x%08x cls=%s view_obj=0x%08x parent=0x%08x window_obj=0x%08x items=%u; key_window=0x%08x items=%u\n",
                h->foundation.root_vc, rv != NULL ? rv->cls : "?", rv != NULL ? rv->view_obj : 0u,
                rv != NULL ? rv->parent : 0u, rv != NULL ? rv->window_obj : 0u,
                rv != NULL ? rv->item_count : 0u, h->foundation.key_window, kw != NULL ? kw->item_count : 0u);
        for (di = 0u; di < h->foundation.object_count; di++) {
            const QsHostObject *o = &h->foundation.objects[di];
            if (o->kind == QS_HOST_VIEW) {
                fprintf(stderr, "QS_VIEW i=%u obj=0x%08x cls=%s parent=0x%08x items=%u frame=%.1f,%.1f,%.1f,%.1f hidden=%d ui=%d win=0x%08x\n",
                        di, o->obj, o->cls, o->parent, o->item_count,
                        (double)o->frame_x, (double)o->frame_y, (double)o->frame_w, (double)o->frame_h,
                        o->hidden, o->user_interaction, o->window_obj);
            }
        }
        for (di = 0u; di < QS_GLES_MAX_TEXTURES; di++) if (h->gles.textures[di].used) tcount++;
        for (di = 0u; di < QS_GLES_MAX_BUFFERS; di++) if (h->gles.buffers[di].used) bcount++;
        for (di = 0u; di < QS_GLES_MAX_FRAMEBUFFERS; di++) if (h->gles.framebuffers[di].used) fcount++;
        fprintf(stderr, "QS_GL real=%d soft=%d angle=%d draws=%u arrays=%u elements=%u clears=%u compiles=%u compile_fail=%u links=%u link_fail=%u tex_image=%u tex_sub=%u comp_tex=%u comp_sub=%u tex_decode=%u/%u/%u cache=%u/%u/%u textures=%u buffers=%u framebuffers=%u current_program=%u bound_tex=%u bound_fb=%u bound_elem=%u viewport=%d,%d,%d,%d clear=%.2f,%.2f,%.2f,%.2f enabled=%u\n",
                h->gles.real_active, h->gles.soft != NULL ? 1 : 0, h->angle.active,
                h->gles.draw_calls, h->gles.draw_arrays_calls, h->gles.draw_elements_calls, h->gles.clear_calls,
                h->gles.shader_compiles, h->gles.shader_compile_failures, h->gles.program_links, h->gles.program_link_failures,
                h->gles.tex_image_calls, h->gles.tex_sub_image_calls, h->gles.compressed_tex_calls, h->gles.compressed_tex_sub_calls,
                h->gles.tex_decode_attempts, h->gles.tex_decode_ok, h->gles.tex_decode_failures,
                h->gles.texture_cache_hits, h->gles.texture_cache_misses, h->gles.texture_cache_stores,
                tcount, bcount, fcount, h->gles.current_program, h->gles.bound_texture, h->gles.bound_framebuffer, h->gles.bound_element_buffer,
                h->gles.viewport[0], h->gles.viewport[1], h->gles.viewport[2], h->gles.viewport[3],
                (double)h->gles.clear_color[0], (double)h->gles.clear_color[1], (double)h->gles.clear_color[2], (double)h->gles.clear_color[3],
                h->gles.enabled_count);
        for (di = 0u; di < QS_GLES_MAX_TEXTURES; di++) {
            if (h->gles.textures[di].used) {
                const QsGlTexture *t = &h->gles.textures[di];
                uint32_t tnz = 0u, ti2;
                if (t->rgba != NULL && t->rgba_len >= 4u) {
                    for (ti2 = 0u; ti2 < t->rgba_len; ti2 += 4u) {
                        if (t->rgba[ti2] || t->rgba[ti2 + 1u] || t->rgba[ti2 + 2u]) tnz++;
                    }
                }
                fprintf(stderr, "QS_TEX name=%u w=%u h=%u fmt=0x%x type=0x%x bytes=%u comp=%d rgba_len=%u decfmt=0x%x nz=%u\n",
                        t->name, t->width, t->height, t->internal_format, t->type, t->bytes, t->compressed, t->rgba_len, t->decoded_format, tnz);
            }
        }
        for (di = 0u; di < QS_GLES_MAX_PROGRAMS; di++) {
            if (h->gles.programs[di].used) {
                const QsGlProgram *pr = &h->gles.programs[di];
                fprintf(stderr, "QS_PROG name=%u link=%d glsl=%d attribs=%u uniforms=%u log=%s\n",
                        pr->name, pr->link_ok, pr->glsl != NULL ? 1 : 0,
                        pr->glsl != NULL ? qs_glsl_attrib_count(pr->glsl) : 0u,
                        pr->glsl != NULL ? qs_glsl_uniform_count(pr->glsl) : 0u,
                        pr->log[0] != '\0' ? pr->log : "-");
                if (getenv("QS_DUMP_PROG") != NULL &&
                    (strcmp(getenv("QS_DUMP_PROG"), "all") == 0 ||
                     pr->name == (uint32_t)strtoul(getenv("QS_DUMP_PROG"), NULL, 0))) {
                    uint32_t ai, sj;
                    for (ai = 0u; ai < pr->attached_count; ai++) {
                        for (sj = 0u; sj < QS_GLES_MAX_SHADERS; sj++) {
                            if (h->gles.shaders[sj].used && h->gles.shaders[sj].name == pr->attached[ai]) {
                                fprintf(stderr, "QS_SRC type=0x%x len=%u\n%.*s\nQSSRC_END\n",
                                        h->gles.shaders[sj].type, h->gles.shaders[sj].source_len,
                                        (int)h->gles.shaders[sj].source_len,
                                        h->gles.shaders[sj].source != NULL ? (const char *)h->gles.shaders[sj].source : "");
                            }
                        }
                    }
                }
            }
        }
        for (di = 0u; di < QS_GLES_MAX_FRAMEBUFFERS; di++) {
            if (h->gles.framebuffers[di].used) {
                const QsGlFramebuffer *fb = &h->gles.framebuffers[di];
                uint32_t fnz = 0u, fi;
                if (fb->color != NULL && fb->width > 0u && fb->height > 0u) {
                    for (fi = 0u; fi < fb->width * fb->height; fi++) {
                        const uint8_t *fp = fb->color + fi * 4u;
                        if (fp[0] || fp[1] || fp[2]) fnz++;
                    }
                }
                fprintf(stderr, "QS_FBO name=%u w=%u h=%u color_tex=%u color_rb=%u depth_rb=%u alloc=%ux%u nonzero=%u\n",
                        fb->name, fb->width, fb->height, fb->color_texture, fb->color_rb, fb->depth_rb, fb->alloc_w, fb->alloc_h, fnz);
            }
        }
        {
            uint32_t ddw = 0u, ddh = 0u, dnz = 0u, di2;
            const uint8_t *dpix = qs_gles_default_pixels(&h->gles, &ddw, &ddh);
            if (dpix != NULL) {
                for (di2 = 0u; di2 < ddw * ddh; di2++) {
                    const uint8_t *dpp = dpix + (size_t)di2 * 4u;
                    if (dpp[0] || dpp[1] || dpp[2]) dnz++;
                }
            }
            fprintf(stderr, "QS_DEFAULT w=%u h=%u nonzero=%u\n", ddw, ddh, dnz);
        }
        fprintf(stderr, "QS_VFS memory_files=%u\n", h->vfs.file_count);
        for (di = 0u; di < h->vfs.file_count && di < 64u; di++) {
            fprintf(stderr, "QS_VFS_FILE path=%s size=%u dir=%d\n", h->vfs.files[di].path, h->vfs.files[di].size, h->vfs.files[di].is_dir);
        }
    }
    if (sdl_active) {
        printf("host_sdl active=1 events=%u presents=%u audio=%d audio_cb_calls=%u guest_frames_pushed=%llu guest_frames_rendered=%llu\n",
               (unsigned)qs_host_sdl_event_count(h),
               (unsigned)qs_host_sdl_present_count(h),
               qs_host_sdl_audio_active(h),
               (unsigned)h->audio_cb_calls,
               (unsigned long long)h->audio.guest_frames_pushed,
               (unsigned long long)h->audio.guest_frames_rendered);
    }
    printf("host status=%d returned=%d initializers=%u steps=%u dispatch_steps=%u stub_calls=%u redirects=%u unresolved_binds=%u import_missing_calls=%u import_missing=%s dispatch_missing_calls=%u last_missing_va=0x%08x foundation_missing=%u foundation_missing_name=%s gles_draws=%u gles_shaders=%u gles_programs=%u gles_links=%u present_calls=%u frames=%u frame_presents=%u frame_callbacks=%u host_objects=%u ui_delegate=0x%08x key_window=0x%08x root_vc=0x%08x became_active=%d layout_count=%u touches_delivered=%u last_touch_target=0x%08x last_pc=0x%08x stage=%s init=%u last_error=%s\n",
           st, st == QS_OK ? h->returned : 0, ran, steps, h->dispatch_steps, h->stub_calls, h->redirects, h->unresolved_binds, h->imports.missing_calls, h->imports.missing, h->dispatch.missing_calls, h->dispatch.last_missing_va, h->foundation.missing_selectors, h->foundation.last_missing, h->gles.draw_calls, h->gles.shader_creates, h->gles.program_creates, h->gles.program_links, h->foundation.present_calls, frame_calls, frame_presents, frame_callbacks, h->foundation.object_count, h->foundation.ui_delegate, h->foundation.key_window, h->foundation.root_vc, h->foundation.became_active, h->foundation.layout_count, h->foundation.touches_delivered, h->foundation.last_touch_target, (unsigned)h->cpu.r[15], h->stage != NULL ? h->stage : "?", (unsigned)h->initializer_index, h->last_error);
    if (st == QS_OK && h->last_error[0] != '\0') st = QS_ERR_FORMAT;
    qs_host_destroy(h);
    free(hp);
    free(data);
    return st == QS_OK ? 0 : 1;
}

'''
    )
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
    out.append("    (void)qs_lookup;")
    out.append("    (void)qs_print_state;")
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
    if (argc >= 5 && strcmp(argv[1], "--host") == 0) {
        uint32_t budget = argc >= 6 ? (uint32_t)strtoul(argv[5], NULL, 10) : 100000000u;
        uint32_t frames = argc >= 7 ? (uint32_t)strtoul(argv[6], NULL, 10) : 0u;
        return qs_run_host(argv[2], argv[3], argv[4], budget, frames);
    }
    qs_run_all();
    return 0;
}"""
    )
    return "\n".join(out) + "\n"


def shard_cache_key(fingerprint: str, source: str, cflags: list[str],
                    interface: str = "") -> str:
    h = hashlib.sha256()
    h.update(b"qs-shard/1\0")
    h.update(fingerprint.encode("ascii"))
    h.update(b"\0")
    h.update(LIFTER_VERSION.encode("ascii"))
    h.update(b"\0")
    h.update(" ".join(cflags).encode("utf-8"))
    h.update(b"\0")
    h.update(interface.encode("ascii"))
    h.update(b"\0")
    h.update(source.encode("utf-8"))
    return h.hexdigest()[:16]


def manifest_digest(manifest: dict) -> str:
    return hashlib.sha256(
        json.dumps(manifest, sort_keys=True, separators=(",", ":")).encode("utf-8")
    ).hexdigest()
