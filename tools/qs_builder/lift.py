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
        "#include <time.h>",
        '#include "qs_runtime.h"',
        '#include "qs_crash.h"',
        '#include "qs_exec.h"',
        '#include "qs_host.h"',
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

static void qs_write_screenshot(QsHost *h, const char *path) {
    uint32_t sw = 0u, sh = 0u, y, x;
    const uint8_t *pix = NULL;
    FILE *out;
    if (h == NULL || path == NULL || path[0] == '\0' || !h->gles_initialized) return;
    {
        const char *fbsel = getenv("QS_HOST_SCREENSHOT_FB");
        uint32_t want = 0u;
        int use_default = 0;
        if (fbsel != NULL && fbsel[0] != '\0') {
            if (strcmp(fbsel, "default") == 0 || strcmp(fbsel, "0") == 0) use_default = 1;
            else want = (uint32_t)strtoul(fbsel, NULL, 0);
        } else {
            want = h->gles.bound_framebuffer;
        }
        if (!use_default && want != 0u) {
            const QsGlFramebuffer *fb = qs_gles_find_framebuffer(&h->gles, want);
            if (fb != NULL && fb->color != NULL && fb->width > 0u && fb->height > 0u) {
                uint32_t bi, bnz = 0u;
                for (bi = 0u; bi < fb->width * fb->height; bi++) {
                    const uint8_t *bp = fb->color + (size_t)bi * 4u;
                    if (bp[0] || bp[1] || bp[2]) { bnz++; }
                }
                if (bnz > 0u || (fbsel != NULL && fbsel[0] != '\0')) {
                    sw = fb->width;
                    sh = fb->height;
                    pix = fb->color;
                }
            }
        }
    }
    if (pix == NULL) {
        pix = qs_gles_default_pixels(&h->gles, &sw, &sh);
    }
    if (pix == NULL || sw == 0u || sh == 0u) return;
    out = fopen(path, "wb");
    if (out == NULL) return;
    fprintf(out, "P6\n%u %u\n255\n", (unsigned)sw, (unsigned)sh);
    /* GL framebuffer rows are bottom-up; PPM rows are top-down. */
    for (y = sh; y > 0u; y--) {
        for (x = 0u; x < sw; x++) {
            const uint8_t *px = pix + ((size_t)(y - 1u) * sw + x) * 4u;
            fwrite(px, 1, 3, out);
        }
    }
    fclose(out);
}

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
    const char *shot_path = getenv("QS_HOST_SCREENSHOT");
    const char *shot_each = getenv("QS_HOST_SCREENSHOT_EACH");
    const char *shot_frame_env = getenv("QS_HOST_SCREENSHOT_FRAME");
    unsigned long shot_frame = 0ul;
    const char *frame_ms_env = getenv("QS_HOST_FRAME_MS");
    unsigned long frame_ms = 16ul;
    int st;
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
    if (shot_frame_env != NULL && shot_frame_env[0] != '\0') {
        shot_frame = strtoul(shot_frame_env, NULL, 0);
    }
    if (hp == NULL) {
        free(data);
        return 2;
    }
    h = hp;
    st = qs_host_init(h, data, (uint32_t)len, bundle_root, data_root, "gangstar4");
    if (st == QS_OK && getenv("QS_HOST_SOFT_GLES") != NULL && h->gles_initialized) {
        st = qs_gles_soft_init(&h->gles, 480u, 320u);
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
        if (touch_env != NULL && touch_env[0] != '\0') {
            const char *p = touch_env;
            while (*p != '\0') {
                unsigned tf = 0u;
                double tx = 0.0, ty = 0.0;
                int used = 0;
                if (sscanf(p, "%u,%lf,%lf%n", &tf, &tx, &ty, &used) == 3 && used > 0) {
                    if (tf == frame_calls) {
                        st = qs_host_deliver_touch(h, (float)tx, (float)ty, 0u);
                        if (st == QS_OK) st = qs_host_deliver_touch(h, (float)tx, (float)ty, 2u);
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
        if (st == QS_OK && shot_each != NULL && shot_each[0] != '\0'
            && getenv("QS_HOST_SCREENSHOT_ALL_FB") != NULL) {
            char ppath[1024];
            uint32_t fbi;
            for (fbi = 0u; fbi < QS_GLES_MAX_FRAMEBUFFERS; fbi++) {
                const QsGlFramebuffer *ffb = &h->gles.framebuffers[fbi];
                if (!ffb->used || ffb->color == NULL) continue;
                snprintf(ppath, sizeof ppath, "%s_f%u_fb%u.ppm", shot_each,
                         (unsigned)frame_calls, (unsigned)ffb->name);
                {
                    FILE *fo = fopen(ppath, "wb");
                    if (fo != NULL) {
                        uint32_t yy, xx;
                        fprintf(fo, "P6\n%u %u\n255\n", (unsigned)ffb->width, (unsigned)ffb->height);
                        for (yy = ffb->height; yy > 0u; yy--) {
                            for (xx = 0u; xx < ffb->width; xx++) {
                                const uint8_t *px = ffb->color + ((size_t)(yy - 1u) * ffb->width + xx) * 4u;
                                fwrite(px, 1, 3, fo);
                            }
                        }
                        fclose(fo);
                    }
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
        }
        if (st == QS_OK && shot_each != NULL && shot_each[0] != '\0') {
            char pathbuf[1024];
            snprintf(pathbuf, sizeof pathbuf, "%s_f%u.ppm", shot_each, (unsigned)frame_calls);
            qs_write_screenshot(h, pathbuf);
        }
    }
    if (st == QS_OK && shot_path != NULL && shot_path[0] != '\0' && shot_frame == 0ul) {
        qs_write_screenshot(h, shot_path);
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
