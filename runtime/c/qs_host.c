/* Quarkstar C runtime host wiring. Original code; no game data. */
#include "qs_host.h"
#include "qs_host_sdl.h"
#include "qs_platform_extra.h"
#include "qs_threads.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <process.h>
#else
#include <pthread.h>
#include <unistd.h>
#endif

static void host_error(QsHost *h, const char *msg, uint32_t value) {
    if (h == NULL) {
        return;
    }
    snprintf(h->last_error, sizeof h->last_error, "%s 0x%08x", msg,
             (unsigned)value);
}

static long host_time_ms(void) {
    return (long)((clock() * 1000) / CLOCKS_PER_SEC);
}

volatile uint32_t qs_diag_pc = 0u;
volatile uint32_t qs_diag_sp = 0u;
QsCpu *volatile qs_diag_cpu = NULL;
#define HOST_RING_CAP 512u
static uint32_t host_ring_pc[HOST_RING_CAP];
static uint32_t host_ring_lr[HOST_RING_CAP];
static uint32_t host_ring_sp[HOST_RING_CAP];
static uint32_t host_ring_r[HOST_RING_CAP][4];
static uint32_t host_ring_n;
#define HOST_WATCH_CAP 256u
static uint32_t g_watch_hash[HOST_WATCH_CAP];
static uint32_t g_watch_cur[HOST_WATCH_CAP];
static uint32_t g_watch_n;
static int g_watch_active;
static unsigned long g_watch_first_frame;
volatile unsigned long g_host_frame_index = 0ul;
static QsHost *volatile g_host_current = NULL;
static int g_prof_active;
#define QS_PCW_MAX 48
static uint32_t g_pcw_va[QS_PCW_MAX];
static uint32_t g_pcw_cnt[QS_PCW_MAX];
static uint32_t g_pcw_lr[QS_PCW_MAX][4];
static uint32_t g_pcw_r0[QS_PCW_MAX];
static uint32_t g_eng_seen;
static int g_pcw_n;
static int g_pcw_inited;
static uint16_t g_pcw_ht[1024];

static void pcwatch_init(void) {
    const char *spec;
    if (g_pcw_inited) return;
    g_pcw_inited = 1;
    spec = getenv("QS_PCWATCH");
    if (spec == NULL || spec[0] == '\0') return;
    memset(g_pcw_ht, 0, sizeof g_pcw_ht);
    while (*spec != '\0' && g_pcw_n < QS_PCW_MAX) {
        char *end = NULL;
        unsigned long v = strtoul(spec, &end, 0);
        unsigned slot, k;
        if (end == spec) break;
        if ((v & ~1ul) != 0ul) {
            uint32_t va = (uint32_t)(v & ~1ul);
            g_pcw_va[g_pcw_n] = va;
            slot = (unsigned)(((va * 2654435761u) >> 22) & 1023u);
            for (k = 0u; k < 16u; k++) {
                unsigned s = (slot + k) & 1023u;
                if (g_pcw_ht[s] == 0u) {
                    g_pcw_ht[s] = (uint16_t)(g_pcw_n + 1);
                    g_pcw_n++;
                    break;
                }
                if (g_pcw_va[g_pcw_ht[s] - 1u] == va) break;
            }
        }
        spec = end;
        while (*spec == ',' || *spec == ' ') spec++;
    }
}

static void pcwatch_reset_frame(void) {
    if (g_pcw_n == 0) return;
    memset(g_pcw_cnt, 0, sizeof g_pcw_cnt);
    memset(g_pcw_lr, 0, sizeof g_pcw_lr);
    memset(g_pcw_r0, 0, sizeof g_pcw_r0);
}

static void pcwatch_hit(uint32_t pc, uint32_t lr, uint32_t r0) {
    unsigned slot = (unsigned)(((pc * 2654435761u) >> 22) & 1023u);
    unsigned k;
    for (k = 0u; k < 16u; k++) {
        unsigned s = (slot + k) & 1023u;
        uint16_t idx = g_pcw_ht[s];
        int i;
        if (idx == 0u) return;
        if (g_pcw_va[idx - 1u] != pc) continue;
        i = (int)(idx - 1u);
        if (pc == 0x00026da8u && r0 != 0u) g_eng_seen = r0;
        g_pcw_cnt[i]++;
        if (g_pcw_lr[i][0] == 0u) {
            g_pcw_lr[i][0] = lr;
            g_pcw_r0[i] = r0;
        } else if (lr != g_pcw_lr[i][0] && lr != g_pcw_lr[i][1] &&
                   lr != g_pcw_lr[i][2]) {
            if (g_pcw_lr[i][1] == 0u) g_pcw_lr[i][1] = lr;
            else if (g_pcw_lr[i][2] == 0u) g_pcw_lr[i][2] = lr;
            else if (g_pcw_lr[i][3] == 0u) g_pcw_lr[i][3] = lr;
        }
        return;
    }
}

/* Env-gated diagnostic: dump the update-scheduler gate inputs at the entry
 * of the engine scheduler (0x28388), world update (0x2745c) and app tick
 * (0x3e1270).  Only active when QS_GATE_TRACE is set; QS_GATE_FROM=<frame>
 * delays output until the requested host frame. */
static int g_gt_inited;
static int g_gt_on;
static unsigned long g_gt_from;
static uint32_t gt_rd32(QsHost *h, uint32_t addr) {
    uint32_t v = 0u;
    if (addr != 0u) (void)qs_mem_read32(&h->mem, addr, &v);
    return v;
}
static uint32_t gt_rd8(QsHost *h, uint32_t addr) {
    uint32_t v = 0u;
    if (addr != 0u) (void)qs_mem_read8(&h->mem, addr, &v);
    return v & 0xFFu;
}
static void gate_trace_probe(QsHost *h, uint32_t pc) {
    uint32_t p1, p2, p3, p4, tim, q220, q1a4, idx, off, slotaddr, eng;
    if (!g_gt_inited) {
        const char *e;
        g_gt_inited = 1;
        e = getenv("QS_GATE_TRACE");
        if (e != NULL && e[0] != '\0' && e[0] != '0') g_gt_on = 1;
        e = getenv("QS_GATE_FROM");
        if (e != NULL) g_gt_from = strtoul(e, NULL, 0);
    }
    if (!g_gt_on || g_host_frame_index < g_gt_from) return;
    if (pc != 0x00028388u && pc != 0x0002745cu && pc != 0x003e1270u &&
        pc != 0x00028476u && pc != 0x00028300u && pc != 0x000282fcu &&
        pc != 0x000f0900u && pc != 0x0002822eu) return;
    p1 = gt_rd32(h, 0xE3C0E0u);
    p2 = gt_rd32(h, 0xE3C0E4u);
    p3 = gt_rd32(h, 0xE3C0DCu);
    p4 = gt_rd32(h, 0xE3C0E8u);
    tim = gt_rd32(h, 0xEECE18u);
    q220 = gt_rd32(h, 0xE3C220u);
    q1a4 = gt_rd32(h, 0xE3C1A4u);
    idx = gt_rd32(h, q220);
    off = gt_rd32(h, q1a4);
    slotaddr = idx * 0x1C8u + off + 0x158u;
    eng = (pc == 0x00028476u) ? h->cpu.r[8] :
          (pc == 0x00028300u || pc == 0x000282fcu || pc == 0x0002822eu) ? h->cpu.r[4] : h->cpu.r[0];
    fprintf(stderr,
            "QS_GT f=%lu pc=%08x r0=%08x r1=%08x r4=%08x lr=%08x b48=%08x c4c=%08x c50=%08x "
            "p1=%08x:%u p2=%08x:%u p3=%08x:%u p4=%08x:%u "
            "tim=%08x tc=%08x t10=%08x x=%08x x54=%08x b4120=%08x b4130=%08x "
            "q220=%08x idx=%08x q1a4=%08x off=%08x slotaddr=%08x slot=%u "
            "eng3e4=%08x e364=%u e365=%u e366=%u e367=%u\n",
            g_host_frame_index, (unsigned)pc, (unsigned)h->cpu.r[0],
            (unsigned)h->cpu.r[1], (unsigned)h->cpu.r[4], (unsigned)h->cpu.r[14],
            (unsigned)gt_rd32(h, 0xEECF48u), (unsigned)gt_rd32(h, 0xEECF4Cu),
            (unsigned)gt_rd32(h, 0xEECF50u),
            (unsigned)p1, (unsigned)gt_rd8(h, p1), (unsigned)p2, (unsigned)gt_rd8(h, p2),
            (unsigned)p3, (unsigned)gt_rd8(h, p3), (unsigned)p4, (unsigned)gt_rd8(h, p4),
            (unsigned)tim, (unsigned)gt_rd32(h, tim + 0xCu),
            (unsigned)gt_rd32(h, tim + 0x10u),
            (unsigned)gt_rd32(h, 0xEECE1Cu),
            (unsigned)gt_rd32(h, gt_rd32(h, 0xEECE1Cu) + 0x54u),
            (unsigned)gt_rd32(h, 0xB14120u), (unsigned)gt_rd32(h, 0xB14130u),
            (unsigned)q220, (unsigned)idx, (unsigned)q1a4, (unsigned)off,
            (unsigned)slotaddr, (unsigned)gt_rd8(h, slotaddr),
            (unsigned)gt_rd32(h, eng + 0x3E4u),
            (unsigned)gt_rd8(h, eng + 0x364u), (unsigned)gt_rd8(h, eng + 0x365u),
            (unsigned)gt_rd8(h, eng + 0x366u), (unsigned)gt_rd8(h, eng + 0x367u));
    if (pc == 0x000f0900u) {
        uint32_t o = h->cpu.r[0];
        if (o >= 0x1000u && o < 0xF0000000u) {
            fprintf(stderr, "QS_G2 f=%lu pc=f0900 o=%08x b1a=%u bc0=%u bc1=%u bc2=%u p80=%08x p84=%08x bc=%08x\n",
                    g_host_frame_index, (unsigned)o, (unsigned)gt_rd8(h, o + 0x1Au),
                    (unsigned)gt_rd8(h, o + 0xC0u), (unsigned)gt_rd8(h, o + 0xC1u),
                    (unsigned)gt_rd8(h, o + 0xC2u), (unsigned)gt_rd32(h, o + 0x80u),
                    (unsigned)gt_rd32(h, o + 0x84u), (unsigned)gt_rd32(h, o + 0xBCu));
        }
    }
    if (pc == 0x00028300u || pc == 0x000282fcu || pc == 0x0002822eu) {
        fprintf(stderr, "QS_G2 f=%lu pc=%08x r0=%08x r1=%08x r4=%08x g828=%08x g680=%08x dt=%08x\n",
                g_host_frame_index, (unsigned)pc, (unsigned)h->cpu.r[0],
                (unsigned)h->cpu.r[1], (unsigned)h->cpu.r[4],
                (unsigned)gt_rd32(h, 0xEEB828u), (unsigned)gt_rd32(h, 0xECB680u),
                (unsigned)gt_rd32(h, h->cpu.r[4] + 0x3E4u));
    }
}

static void pcwatch_report_frame(void) {
    int i;
    int any = 0;
    if (g_pcw_n == 0) return;
    fprintf(stderr, "QS_PCW f=%lu", g_host_frame_index);
    for (i = 0; i < g_pcw_n; i++) {
        if (g_pcw_cnt[i] == 0u) continue;
        any = 1;
        fprintf(stderr, " %08x:%u", (unsigned)g_pcw_va[i],
                (unsigned)g_pcw_cnt[i]);
        if (g_pcw_lr[i][0] != 0u) {
            fprintf(stderr, "@%08x,%08x,%08x,%08x",
                    (unsigned)g_pcw_lr[i][0], (unsigned)g_pcw_lr[i][1],
                    (unsigned)g_pcw_lr[i][2], (unsigned)g_pcw_lr[i][3]);
        }
    }
    if (!any) fprintf(stderr, " none");
    fprintf(stderr, "\n");
}

static unsigned long g_glsum_draws;
static unsigned long g_glsum_arrays;
static unsigned long g_glsum_elements;
static unsigned long g_glsum_fb[12];
static int g_frame_has_glsum;

static void glsum_reset_frame(void) {
    g_glsum_draws = 0ul;
    g_glsum_arrays = 0ul;
    g_glsum_elements = 0ul;
    memset(g_glsum_fb, 0, sizeof g_glsum_fb);
}

static void glsum_report_frame(void) {
    int i;
    if (!g_frame_has_glsum) return;
    fprintf(stderr, "QS_GSUM f=%lu draws=%lu arrays=%lu elements=%lu",
            g_host_frame_index, g_glsum_draws, g_glsum_arrays, g_glsum_elements);
    for (i = 0; i < 12; i++) {
        if (g_glsum_fb[i] != 0ul) fprintf(stderr, " fb%d=%lu", i, g_glsum_fb[i]);
    }
    fprintf(stderr, "\n");
}

#define QS_PROF_PC_CAP 96
#define QS_PROF_LR_CAP 48
static uint32_t g_prof_pc[QS_PROF_PC_CAP];
static uint32_t g_prof_pc_cnt[QS_PROF_PC_CAP];
static int g_prof_pc_n;
static uint32_t g_prof_lr[QS_PROF_LR_CAP];
static uint32_t g_prof_lr_cnt[QS_PROF_LR_CAP];
static int g_prof_lr_n;
#define QS_PROF_IMP_CAP 64
static const char *g_prof_imp[QS_PROF_IMP_CAP];
static uint32_t g_prof_imp_cnt[QS_PROF_IMP_CAP];
static int g_prof_imp_n;

static void prof_reset(void) {
    g_prof_pc_n = 0;
    g_prof_lr_n = 0;
    g_prof_imp_n = 0;
}

static void prof_hit_import(const char *sym) {
    int i;
    if (sym == NULL || sym[0] == '\0') return;
    for (i = 0; i < g_prof_imp_n; i++) {
        if (strcmp(g_prof_imp[i], sym) == 0) {
            g_prof_imp_cnt[i]++;
            return;
        }
    }
    if (g_prof_imp_n < QS_PROF_IMP_CAP) {
        g_prof_imp[g_prof_imp_n] = sym;
        g_prof_imp_cnt[g_prof_imp_n] = 1u;
        g_prof_imp_n++;
    }
}

static int prof_frame_wanted(const char *spec, unsigned long frame) {
    const char *p = spec;
    if (spec == NULL || spec[0] == '\0') return 0;
    while (*p != '\0') {
        char *end = NULL;
        unsigned long lo, hi;
        while (*p == ',' || *p == ' ') p++;
        if (*p == '\0') break;
        lo = strtoul(p, &end, 0);
        if (end == p) break;
        hi = lo;
        p = end;
        if (*p == '-') {
            const char *q = p + 1;
            hi = strtoul(q, &end, 0);
            if (end != q) p = end;
        }
        if (frame >= lo && frame <= hi) return 1;
        while (*p != '\0' && *p != ',') p++;
    }
    return 0;
}

static void prof_hit(uint32_t *vals, uint32_t *cnts, int *n, int cap, uint32_t v) {
    int i;
    for (i = 0; i < *n; i++) {
        if (vals[i] == v) {
            cnts[i]++;
            return;
        }
    }
    if (*n < cap) {
        vals[*n] = v;
        cnts[*n] = 1u;
        (*n)++;
    }
}

static void prof_print(const char *tag, QsHost *h, uint64_t total) {
    int order[QS_PROF_PC_CAP];
    int lorder[QS_PROF_LR_CAP];
    int i, j;
    for (i = 0; i < g_prof_pc_n; i++) order[i] = i;
    for (i = 0; i < g_prof_pc_n; i++) {
        for (j = i + 1; j < g_prof_pc_n; j++) {
            if (g_prof_pc_cnt[order[j]] > g_prof_pc_cnt[order[i]]) {
                int t = order[i]; order[i] = order[j]; order[j] = t;
            }
        }
    }
    for (i = 0; i < g_prof_lr_n; i++) lorder[i] = i;
    for (i = 0; i < g_prof_lr_n; i++) {
        for (j = i + 1; j < g_prof_lr_n; j++) {
            if (g_prof_lr_cnt[lorder[j]] > g_prof_lr_cnt[lorder[i]]) {
                int t = lorder[i]; lorder[i] = lorder[j]; lorder[j] = t;
            }
        }
    }
    fprintf(stderr, "QS_PROFILE %s frame=%lu steps=%llu pc", tag,
            g_host_frame_index, (unsigned long long)total);
    for (i = 0; i < g_prof_pc_n && i < 64; i++) {
        fprintf(stderr, " %08x:%u", (unsigned)g_prof_pc[order[i]],
                (unsigned)g_prof_pc_cnt[order[i]]);
    }
    fprintf(stderr, "\nQS_PROFILE %s lr", tag);
    for (i = 0; i < g_prof_lr_n && i < 32; i++) {
        fprintf(stderr, " %08x:%u", (unsigned)g_prof_lr[lorder[i]],
                (unsigned)g_prof_lr_cnt[lorder[i]]);
    }
    if (g_prof_imp_n > 0) {
        int iorder[QS_PROF_IMP_CAP];
        int m = g_prof_imp_n < 24 ? g_prof_imp_n : 24;
        for (i = 0; i < g_prof_imp_n; i++) iorder[i] = i;
        for (i = 0; i < m; i++) {
            for (j = i + 1; j < g_prof_imp_n; j++) {
                if (g_prof_imp_cnt[iorder[j]] > g_prof_imp_cnt[iorder[i]]) {
                    int t = iorder[i]; iorder[i] = iorder[j]; iorder[j] = t;
                }
            }
        }
        fprintf(stderr, "\nQS_PROFILE %s import", tag);
        for (i = 0; i < m; i++) {
            fprintf(stderr, " %s:%u", g_prof_imp[iorder[i]],
                    (unsigned)g_prof_imp_cnt[iorder[i]]);
        }
    }
    fprintf(stderr, "\n");
    fflush(stderr);
    (void)h;
}

static void host_dump_dispatch_ring(const char *tag) {
    uint32_t i;
    uint32_t limit = host_ring_n < 160u ? host_ring_n : 160u;
    for (i = 0u; i < limit; i++) {
        uint32_t k = (host_ring_n - 1u - i) & (HOST_RING_CAP - 1u);
        fprintf(stderr,
                "%s n=%u pc=0x%08x lr=0x%08x sp=0x%08x r0=0x%08x r1=0x%08x "
                "r2=0x%08x r3=0x%08x\n",
                tag, (unsigned)i, (unsigned)host_ring_pc[k],
                (unsigned)host_ring_lr[k], (unsigned)host_ring_sp[k],
                (unsigned)host_ring_r[k][0], (unsigned)host_ring_r[k][1],
                (unsigned)host_ring_r[k][2], (unsigned)host_ring_r[k][3]);
    }
    fflush(stderr);
}

/* Diagnostic hang watchdog (opt-in via QS_HANG_WATCH_MS). Prints the
 * current dispatch PC, stage and ring; exits if the dispatch ring stops
 * moving or repeats one PC for two consecutive intervals. */
static volatile int g_wd_started = 0;

static unsigned long long host_wd_now_ms(void) {
#if defined(_WIN32)
    return (unsigned long long)GetTickCount64();
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0ull;
    }
    return (unsigned long long)ts.tv_sec * 1000ull +
           (unsigned long long)(ts.tv_nsec / 1000000l);
#endif
}

static void host_wd_sleep_ms(unsigned ms) {
#if defined(_WIN32)
    Sleep(ms);
#else
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    (void)nanosleep(&ts, NULL);
#endif
}

static void host_wd_report(const char *tag, unsigned long long elapsed_ms,
                           unsigned top_pc, unsigned top_count) {
    QsHost *h = g_host_current;
    QsCpu *c = qs_diag_cpu;
    uint32_t rn = host_ring_n;
    unsigned long f = g_host_frame_index;
    int i;
    fprintf(stderr,
            "QS_WD %s f=%lu ring=%u pc=0x%08x lr=0x%08x sp=0x%08x stage=%s "
            "idle_ms=%llu top_pc=0x%08x top_count=%u\n",
            tag, f, (unsigned)rn, (unsigned)qs_diag_pc,
            c != NULL ? (unsigned)c->r[14] : 0u,
            c != NULL ? (unsigned)c->r[13] : 0u,
            h != NULL && h->stage != NULL ? h->stage : "?", elapsed_ms,
            top_pc, top_count);
    fprintf(stderr, "QS_WD_RING f=%lu", f);
    for (i = 0; i < 24 && i < (int)rn; i++) {
        uint32_t k = (rn - 1u - (uint32_t)i) & (HOST_RING_CAP - 1u);
        fprintf(stderr, " %08x", (unsigned)host_ring_pc[k]);
    }
    fprintf(stderr, "\n");
    if (c != NULL) {
        fprintf(stderr,
                "QS_WD_REG f=%lu r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x "
                "r5=%08x r6=%08x r7=%08x r8=%08x r9=%08x r10=%08x r11=%08x "
                "r12=%08x sp=%08x lr=%08x r15=%08x\n",
                f, (unsigned)c->r[0], (unsigned)c->r[1],
                (unsigned)c->r[2], (unsigned)c->r[3], (unsigned)c->r[4],
                (unsigned)c->r[5], (unsigned)c->r[6], (unsigned)c->r[7],
                (unsigned)c->r[8], (unsigned)c->r[9], (unsigned)c->r[10],
                (unsigned)c->r[11], (unsigned)c->r[12], (unsigned)c->r[13],
                (unsigned)c->r[14], (unsigned)c->r[15]);
    }
    fflush(stderr);
}

static void host_wd_tick_state(unsigned long long *last_change_io,
                               unsigned long *last_f_io,
                               uint32_t *last_rn_io, unsigned *repeat_io) {
    unsigned long long now = host_wd_now_ms();
    unsigned long f = g_host_frame_index;
    uint32_t rn = host_ring_n;
    unsigned top_pc = 0u, top_count = 0u;
    uint32_t window = rn < 128u ? rn : 128u;
    uint32_t i, j;
    for (i = 0u; i < window; i++) {
        uint32_t k = (rn - 1u - i) & (HOST_RING_CAP - 1u);
        uint32_t pc = host_ring_pc[k];
        uint32_t count = 0u;
        for (j = 0u; j < window; j++) {
            uint32_t kj = (rn - 1u - j) & (HOST_RING_CAP - 1u);
            if (host_ring_pc[kj] == pc) {
                count++;
            }
        }
        if (count > top_count) {
            top_count = count;
            top_pc = pc;
        }
    }
    if (f != *last_f_io || rn != *last_rn_io) {
        *last_f_io = f;
        *last_rn_io = rn;
        *last_change_io = now;
    }
    if (window >= 64u && top_count >= (window * 3u) / 4u) {
        (*repeat_io)++;
    } else {
        *repeat_io = 0u;
    }
    host_wd_report("tick", now - *last_change_io, top_pc, top_count);
}

#if defined(_WIN32)
static DWORD WINAPI host_wd_main(LPVOID arg)
#else
static void *host_wd_main(void *arg)
#endif
{
    unsigned long long interval = 10000ull;
    unsigned long long last_change, last_print;
    unsigned long last_f;
    uint32_t last_rn;
    unsigned repeat = 0u;
    const char *iv = getenv("QS_HANG_WATCH_MS");
    const char *ex = getenv("QS_HANG_EXIT");
    int exit_on_hang = ex == NULL || ex[0] == '\0' || ex[0] != '0';
    (void)arg;
    if (iv != NULL && iv[0] != '\0') {
        unsigned long long v = strtoull(iv, NULL, 0);
        if (v >= 200ull) {
            interval = v;
        }
    }
    last_change = host_wd_now_ms();
    last_print = last_change;
    last_f = g_host_frame_index;
    last_rn = host_ring_n;
    fprintf(stderr, "QS_WD_START interval=%llu exit=%d\n", interval,
            exit_on_hang);
    fflush(stderr);
    for (;;) {
        unsigned long long now, settle;
        unsigned long long stall_ms = interval * 3ull;
        if (stall_ms < 30000ull) {
            stall_ms = 30000ull;
        }
        host_wd_sleep_ms(interval >= 1000ull ? 1000u : (unsigned)interval);
        now = host_wd_now_ms();
        if (now - last_print >= interval) {
            last_print = now;
            host_wd_tick_state(&last_change, &last_f, &last_rn, &repeat);
            if (repeat >= 2u) {
                host_wd_report("REPEAT", now - last_change, qs_diag_pc,
                               128u);
                if (exit_on_hang) {
                    fflush(stderr);
                    _exit(97);
                }
                repeat = 0u;
            }
        }
        settle = now - last_change;
        if (settle >= stall_ms) {
            host_wd_report("STUCK", settle, qs_diag_pc, 0u);
            if (exit_on_hang) {
                fflush(stderr);
                _exit(97);
            }
            last_change = now;
        }
    }
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

static void host_wd_start(void) {
    const char *iv;
    if (g_wd_started) {
        return;
    }
    iv = getenv("QS_HANG_WATCH_MS");
    if (iv == NULL || iv[0] == '\0') {
        return;
    }
    g_wd_started = 1;
#if defined(_WIN32)
    {
        HANDLE th = CreateThread(NULL, 0, host_wd_main, NULL, 0, NULL);
        if (th != NULL) {
            CloseHandle(th);
        }
    }
#else
    {
        pthread_t th;
        if (pthread_create(&th, NULL, host_wd_main, NULL) == 0) {
            (void)pthread_detach(th);
        }
    }
#endif
}

static void host_watch_report(void) {
    uint32_t i;
    if (!g_watch_active || g_watch_first_frame == 0ul ||
        g_host_frame_index < g_watch_first_frame ||
        g_host_frame_index > g_watch_first_frame + 14ul) {
        return;
    }
    fprintf(stderr, "QS_WATCH_BEGIN f=%lu\n", g_host_frame_index);
    for (i = 0u; i < HOST_WATCH_CAP; i++) {
        if (g_watch_hash[i] != 0u && g_watch_cur[i] != 0u) {
            fprintf(stderr, "QS_WATCH f=%lu pc=%08x cnt=%u\n",
                    g_host_frame_index, (unsigned)g_watch_hash[i],
                    (unsigned)g_watch_cur[i]);
        }
    }
    fprintf(stderr, "QS_WATCH_END f=%lu\n", g_host_frame_index);
    fflush(stderr);
}

static void host_watch_init(void) {
    uint32_t i, off;
    memset(g_watch_hash, 0, sizeof g_watch_hash);
    memset(g_watch_cur, 0, sizeof g_watch_cur);
    g_watch_n = 0u;
    g_watch_first_frame = g_host_frame_index;
    for (i = 0u; i < host_ring_n && i < 160u; i++) {
        uint32_t k = (host_ring_n - 1u - i) & (HOST_RING_CAP - 1u);
        uint32_t v = host_ring_pc[k];
        uint32_t hk;
        if (v == 0u) continue;
        hk = (v ^ (v >> 11)) & (HOST_WATCH_CAP - 1u);
        for (off = 0u; off < HOST_WATCH_CAP; off++) {
            if (g_watch_hash[hk] == 0u) {
                g_watch_hash[hk] = v;
                g_watch_n++;
                break;
            }
            if (g_watch_hash[hk] == v) break;
            hk = (hk + 1u) & (HOST_WATCH_CAP - 1u);
        }
    }
    g_watch_active = 1;
    fprintf(stderr, "QS_WATCH_INIT f=%lu entries=%u\n", g_host_frame_index,
            (unsigned)g_watch_n);
    host_dump_dispatch_ring("QS_HRING");
}

static void host_watch_tick(uint32_t pc) {
    uint32_t hk, off;
    if (!g_watch_active || pc == 0u) return;
    hk = (pc ^ (pc >> 11)) & (HOST_WATCH_CAP - 1u);
    for (off = 0u; off < HOST_WATCH_CAP; off++) {
        if (g_watch_hash[hk] == 0u) return;
        if (g_watch_hash[hk] == pc) {
            g_watch_cur[hk]++;
            return;
        }
        hk = (hk + 1u) & (HOST_WATCH_CAP - 1u);
    }
}

static void host_fault_dump_words(QsHost *h, const char *name,
                                  uint32_t addr, uint32_t words) {
    uint32_t i;
    if (addr >= 0x1000u && addr < 0xF0000000u) {
        fprintf(stderr, "QS_FAULT_MEM %s base=0x%08x\n", name, (unsigned)addr);
        for (i = 0u; i < words; i++) {
            uint32_t w = 0u;
            if (qs_mem_read32(&h->mem, addr + i * 4u, &w) != QS_OK) {
                break;
            }
            fprintf(stderr, "QS_FAULT_MEM %s +%03x: 0x%08x\n", name,
                    (unsigned)(i * 4u), (unsigned)w);
        }
    }
}

static void host_fault_dump_regions(QsHost *h) {
    uint32_t r0 = h->cpu.r[0], r5 = h->cpu.r[5], r6 = h->cpu.r[6];
    uint32_t r10 = h->cpu.r[10], r11 = h->cpu.r[11];
    if (r6 >= 32u) host_fault_dump_words(h, "r6", r6 - 32u, 40u);
    if (r5 >= 32u) host_fault_dump_words(h, "r5", r5 - 32u, 40u);
    if (r0 >= 32u) host_fault_dump_words(h, "r0", r0 - 32u, 24u);
    if (r10 >= 32u) host_fault_dump_words(h, "r10", r10 - 32u, 32u);
    if (r11 >= 32u) host_fault_dump_words(h, "r11", r11 - 32u, 24u);
    host_fault_dump_words(h, "sp", h->cpu.r[13], 48u);
    host_fault_dump_words(h, "fp", h->cpu.r[7], 48u);
    fprintf(stderr, "QS_FAULT_MEM heap_live=%u allocs=%u frees=%u grows=%u\n",
            (unsigned)qs_heap_live_bytes(&h->heap),
            (unsigned)h->heap.alloc_calls, (unsigned)h->heap.free_calls,
            (unsigned)h->heap.grow_calls);
}

static void host_fault(void *user, uint32_t addr, int is_write) {
    QsHost *h = (QsHost *)user;
    uint32_t i;
    if (h == NULL) {
        return;
    }
    fprintf(stderr, "QS_HOST_RING");
    for (i = 0u; i < host_ring_n && i < HOST_RING_CAP; i++) {
        uint32_t k = (host_ring_n - 1u - i) & (HOST_RING_CAP - 1u);
        fprintf(stderr, " %08x", (unsigned)host_ring_pc[k]);
    }
    fprintf(stderr, "\n");
    fprintf(stderr,
            "QS_HOST_FAULT stage=%s init=%u addr=0x%08x write=%d "
            "pc=0x%08x lr=0x%08x sp=0x%08x dispatch_steps=%u calls=%u\n",
            h->stage != NULL ? h->stage : "?", (unsigned)h->initializer_index,
            (unsigned)addr, is_write, (unsigned)h->cpu.r[15],
            (unsigned)h->cpu.r[14], (unsigned)h->cpu.r[13],
            (unsigned)h->dispatch_steps, (unsigned)h->dispatch.calls);
    fprintf(stderr,
            "QS_HOST_REGS r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x "
            "r4=0x%08x r5=0x%08x r6=0x%08x r7=0x%08x r8=0x%08x r9=0x%08x "
            "r10=0x%08x r11=0x%08x r12=0x%08x\n",
            (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1],
            (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3],
            (unsigned)h->cpu.r[4], (unsigned)h->cpu.r[5],
            (unsigned)h->cpu.r[6], (unsigned)h->cpu.r[7],
            (unsigned)h->cpu.r[8], (unsigned)h->cpu.r[9],
            (unsigned)h->cpu.r[10], (unsigned)h->cpu.r[11],
            (unsigned)h->cpu.r[12]);
    {
        uint32_t fp = h->cpu.r[7];
        uint32_t depth;
        if (getenv("QS_FAULT_DUMP_MEM") != NULL) {
            host_fault_dump_regions(h);
        }
        fprintf(stderr, "QS_HOST_CALLSTACK r7=0x%08x lr=0x%08x sp=0x%08x\n",
                (unsigned)h->cpu.r[7], (unsigned)h->cpu.r[14],
                (unsigned)h->cpu.r[13]);
        for (depth = 0u; depth < 24u && fp >= 0x60000000u && fp < 0x70000000u;
             depth++) {
            uint32_t prev = 0u, ret = 0u;
            if (qs_mem_read32(&h->mem, fp, &prev) != QS_OK ||
                qs_mem_read32(&h->mem, fp + 4u, &ret) != QS_OK) {
                break;
            }
            fprintf(stderr, "QS_HOST_FRAME %u fp=0x%08x ret=0x%08x\n",
                    (unsigned)depth, (unsigned)fp, (unsigned)ret);
            if (prev <= fp || prev >= 0x70000000u) {
                break;
            }
            fp = prev;
        }
    }
    fflush(stderr);
}


/* Bind cells for imported data symbols: constant CFString pointers, the ctype
 * table, geometry constants, static empty string reps and VTT arrays. Mirrors
 * runtime/executor.py GuestExecutor._symbol_cell. */
static const struct {
    const char *symbol;
    const char *text;
} host_constant_symbols[] = {
    {"_kCFBundleVersionKey", "CFBundleVersion"},
    {"_kSecClass", "class"},
    {"_kSecClassGenericPassword", "genp"},
    {"_kSecAttrAccessGroup", "agrp"},
    {"_kSecAttrAccount", "acct"},
    {"_kSecAttrDescription", "desc"},
    {"_kSecAttrGeneric", "gena"},
    {"_kSecAttrLabel", "labl"},
    {"_kSecAttrService", "svce"},
    {"_kSecValueData", "v_Data"},
    {"_kSecReturnAttributes", "r_Attributes"},
    {"_kSecReturnData", "r_Data"},
    {"_kSecMatchLimit", "m_Limit"},
    {"_kSecMatchLimitOne", "m_LimitOne"},
};

static uint32_t host_heap_cell(QsHost *h, uint32_t size, uint32_t align) {
    int err = 0;
    uint32_t addr = qs_heap_alloc(&h->heap, size, align, &err);
    if (addr != 0u) {
        uint32_t n = size < 0x440u ? size : 0x440u;
        uint8_t *buf = (uint8_t *)malloc(n);
        if (buf == NULL) {
            return 0u;
        }
        memset(buf, 0, n);
        (void)qs_mem_write(&h->mem, addr, buf, n);
        free(buf);
    }
    return addr;
}

static int host_is_data_symbol(const char *symbol) {
    static const char *exact[] = {
        "__DefaultRuneLocale", "_CGAffineTransformIdentity", "_CGRectZero",
        "_CGSizeZero", "_mach_task_self_", "___stack_chk_guard",
        "_UIWindowLevelNormal", "_UIBackgroundTaskInvalid",
        "__NSConcreteGlobalBlock", "__NSConcreteStackBlock",
        "__objc_empty_cache", "__objc_empty_vtable", "___stdinp",
        "___stdoutp", "___stderrp", "__dispatch_main_q",
        "___CFConstantStringClassReference",
        "__ZSt4cout", "__ZSt4cerr", "__ZSt4clog",
        "__ZSt5wcout", "__ZSt5wcerr", "__ZSt5wclog",
    };
    size_t i;
    if (symbol == NULL) {
        return 0;
    }
    for (i = 0u; i < sizeof exact / sizeof exact[0]; i++) {
        if (strcmp(symbol, exact[i]) == 0) {
            return 1;
        }
    }
    if (strncmp(symbol, "_k", 2u) == 0 || strncmp(symbol, "_NS", 3u) == 0 ||
        strncmp(symbol, "_UI", 3u) == 0 || strncmp(symbol, "_GC", 3u) == 0 ||
        strncmp(symbol, "_GK", 3u) == 0 || strncmp(symbol, "_MP", 3u) == 0 ||
        strncmp(symbol, "_CTRadio", 8u) == 0 ||
        strstr(symbol, "_S_empty_rep_storage") != NULL ||
        strncmp(symbol, "__ZTT", 5u) == 0) {
        return 1;
    }
    return 0;
}

static int host_bind_cached_cell(QsHost *h, const char *symbol,
                                 uint32_t *value_out) {
    size_t i;
    uint32_t cell = 0u, j;
    for (i = 0u; i < h->bind_cell_count; i++) {
        if (strcmp(h->bind_cells[i].symbol, symbol) == 0) {
            *value_out = h->bind_cells[i].addr;
            return QS_OK;
        }
    }
    if (strncmp(symbol, "__ZSt", 5u) == 0) {
        int cst = qs_cxx_init_std_stream(&h->cxx, symbol, &cell);
        if (cst == QS_OK && cell != 0u) {
            goto cache_cell;
        }
    }
    if (strcmp(symbol, "__DefaultRuneLocale") == 0) {
        static const uint32_t A = 0x100, C = 0x200, D = 0x400, G = 0x800,
                              L = 0x1000, P = 0x2000, S = 0x4000, U = 0x8000,
                              X = 0x10000, B = 0x20000, R = 0x40000;
        uint32_t c;
        cell = host_heap_cell(h, 0x440u, 16u);
        if (cell == 0u) {
            return QS_ERR_RANGE;
        }
        for (c = 0u; c < 256u; c++) {
            uint32_t mask;
            if (c >= 0x80u) {
                mask = 0u;
            } else if (c < 0x20u || c == 0x7Fu) {
                mask = C;
                if (c >= 9u && c <= 13u) {
                    mask |= S;
                }
                if (c == 9u) {
                    mask |= B;
                }
            } else if (c == 0x20u) {
                mask = S | B | R;
            } else if (c >= 0x30u && c <= 0x39u) {
                mask = D | X | G | R;
            } else if (c >= 0x41u && c <= 0x5Au) {
                mask = A | U | G | R;
                if (c <= 0x46u) {
                    mask |= X;
                }
            } else if (c >= 0x61u && c <= 0x7Au) {
                mask = A | L | G | R;
                if (c <= 0x66u) {
                    mask |= X;
                }
            } else {
                mask = P | G | R;
            }
            (void)qs_mem_write32(&h->mem, cell + 0x34u + 4u * c, mask);
        }
        goto cache_cell;
    }
    if (strcmp(symbol, "_CGAffineTransformIdentity") == 0) {
        static const uint32_t identity[6] = {0x3F800000u, 0u, 0u,
                                             0x3F800000u, 0u, 0u};
        cell = host_heap_cell(h, 24u, 16u);
        if (cell == 0u) {
            return QS_ERR_RANGE;
        }
        for (i = 0u; i < 6u; i++) {
            (void)qs_mem_write32(&h->mem, cell + 4u * (uint32_t)i,
                                 identity[i]);
        }
        goto cache_cell;
    }
    if (strcmp(symbol, "_mach_task_self_") == 0) {
        cell = host_heap_cell(h, 4u, 8u);
        if (cell == 0u) {
            return QS_ERR_RANGE;
        }
        (void)qs_mem_write32(&h->mem, cell, 2u);
        goto cache_cell;
    }
    if (strcmp(symbol, "_UIBackgroundTaskInvalid") == 0) {
        cell = host_heap_cell(h, 4u, 8u);
        if (cell == 0u) {
            return QS_ERR_RANGE;
        }
        (void)qs_mem_write32(&h->mem, cell, 0xFFFFFFFFu);
        goto cache_cell;
    }
    if (strcmp(symbol, "_UIWindowLevelNormal") == 0 ||
        strcmp(symbol, "_CGRectZero") == 0 ||
        strcmp(symbol, "_CGSizeZero") == 0) {
        cell = host_heap_cell(h, strcmp(symbol, "_CGRectZero") == 0 ? 16u : 8u,
                              16u);
        if (cell == 0u) {
            return QS_ERR_RANGE;
        }
        goto cache_cell;
    }
    cell = host_heap_cell(h, 512u, 16u);
    if (cell == 0u) {
        return QS_ERR_RANGE;
    }
    if (strcmp(symbol, "___stack_chk_guard") == 0) {
        (void)qs_mem_write32(&h->mem, cell, 0xA5A5A5A5u);
    } else if (strcmp(symbol, "__objc_empty_cache") == 0 ||
               strcmp(symbol, "__objc_empty_vtable") == 0) {
        (void)qs_mem_write32(&h->mem, cell, 0u);
    } else if (strstr(symbol, "_S_empty_rep_storage") != NULL) {
        (void)qs_mem_write32(&h->mem, cell + 8u, 0xFFFFFFFFu);
    } else if (strncmp(symbol, "__ZTT", 5u) == 0) {
        if (h->fake_vtable_addr == 0u) {
            uint32_t fv = host_heap_cell(h, 32u, 8u);
            if (fv == 0u) {
                return QS_ERR_RANGE;
            }
            h->fake_vtable_addr = fv + 12u;
        }
        for (j = 0u; j < 512u; j += 4u) {
            (void)qs_mem_write32(&h->mem, cell + j, h->fake_vtable_addr);
        }
    } else {
        for (i = 0u; i < sizeof host_constant_symbols /
                            sizeof host_constant_symbols[0]; i++) {
            if (strcmp(symbol, host_constant_symbols[i].symbol) == 0) {
                uint32_t str =
                    qs_foundation_make_nsstring(&h->foundation,
                                                host_constant_symbols[i].text);
                if (str != 0u) {
                    (void)qs_mem_write32(&h->mem, cell, str);
                }
                break;
            }
        }
        if (i == sizeof host_constant_symbols /
                     sizeof host_constant_symbols[0] &&
            (strncmp(symbol, "_kCF", 4u) == 0 ||
             strncmp(symbol, "_NS", 3u) == 0 ||
             strncmp(symbol, "_UI", 3u) == 0 ||
             strncmp(symbol, "_GC", 3u) == 0 ||
             strncmp(symbol, "_GK", 3u) == 0 ||
             strncmp(symbol, "_MP", 3u) == 0)) {
            uint32_t str =
                qs_foundation_make_nsstring(&h->foundation, symbol + 1u);
            if (str != 0u) {
                (void)qs_mem_write32(&h->mem, cell, str);
            }
        }
    }
cache_cell:
    if (h->bind_cell_count == h->bind_cell_cap) {
        uint32_t cap = h->bind_cell_cap == 0u ? 64u : h->bind_cell_cap * 2u;
        QsHostBindCell *p;
        if (cap < h->bind_cell_cap) {
            return QS_ERR_TOO_MANY;
        }
        p = (QsHostBindCell *)realloc(h->bind_cells,
                                      (size_t)cap * sizeof *p);
        if (p == NULL) {
            return QS_ERR_NOMEM;
        }
        h->bind_cells = p;
        h->bind_cell_cap = cap;
    }
    {
        size_t n = strlen(symbol) + 1u;
        char *name = (char *)malloc(n);
        if (name == NULL) {
            return QS_ERR_NOMEM;
        }
        memcpy(name, symbol, n);
        h->bind_cells[h->bind_cell_count].symbol = name;
        h->bind_cells[h->bind_cell_count].addr = cell;
        h->bind_cell_count++;
    }
    *value_out = cell;
    return QS_OK;
}

static int host_bind_data_symbol(QsHost *h, const char *symbol,
                                 uint32_t *value_out) {
    if (!host_is_data_symbol(symbol)) {
        return QS_ERR_NOT_FOUND;
    }
    return host_bind_cached_cell(h, symbol, value_out);
}
/* EAGL -[EAGLContext renderbufferStorage:fromDrawable:]: give the bound
 * renderbuffer real drawable-sized storage so the guest's screen FBO is
 * complete under the real GLES backend (mirrors EAGL's internal storage). */
static int host_drawable_storage(void *user, uint32_t target) {
    QsHost *h = (QsHost *)user;
    uint32_t w = 480u, ht = 320u;
    if (h == NULL || !h->gles_initialized) {
        return QS_ERR_ARG;
    }
    if (h->angle.active && h->angle.width != 0u && h->angle.height != 0u) {
        w = h->angle.width;
        ht = h->angle.height;
    }
    return qs_gles_drawable_storage(&h->gles, target, w, ht);
}

static int host_guest_call(void *user, uint32_t entry, const uint32_t *args,
                           uint32_t nargs, uint32_t *result) {
    QsHost *h = (QsHost *)user;
    QsCpu saved;
    int saved_returned, saved_running;
    const char *saved_stage;
    uint32_t steps = 0u, i;
    int st;
    if (h == NULL || result == NULL) {
        return QS_ERR_ARG;
    }
    saved = h->cpu;
    saved_returned = h->returned;
    saved_running = h->running_initializers;
    saved_stage = h->stage;
    if (getenv("QS_TRACE_NEST") != NULL) {
        fprintf(stderr, "QS_GUEST_CALL entry=0x%08x saved_sp=0x%08x saved_lr=0x%08x saved_pc=0x%08x\n",
                (unsigned)(entry & ~1u), (unsigned)saved.r[13],
                (unsigned)saved.r[14], (unsigned)saved.r[15]);
        fflush(stderr);
    }
    for (i = 0u; i < 16u; i++) {
        h->cpu.r[i] = 0u;
    }
    h->cpu.r[13] = saved.r[13];
    h->cpu.r[14] = 0u;
    for (i = 0u; i < nargs && i < 4u; i++) {
        h->cpu.r[i] = args[i];
    }
    h->cpu.r[15] = entry & ~1u;
    h->returned = 0;
    h->running_initializers = 1;
    h->stage = "callback";
    st = qs_host_run(h, 2000000u, &steps);
    if (st == QS_OK && !h->returned) {
        st = QS_ERR_TIMEOUT;
        host_error(h, "guest callback did not return at", entry & ~1u);
    }
    if (st == QS_OK) {
        *result = h->cpu.r[0];
    }
    h->cpu = saved;
    h->returned = saved_returned;
    h->running_initializers = saved_running;
    h->stage = saved_stage;
    return st;
}

static int host_libc_invoke(void *user, QsCpu *cpu, uint32_t entry,
                            const uint32_t *args, uint32_t nargs,
                            uint32_t *result) {
    QsHost *h = (QsHost *)user;
    QsCpu saved;
    int saved_returned, saved_running;
    const char *saved_stage;
    uint32_t i, steps = 0u;
    int st;
    if (h == NULL || cpu == NULL || result == NULL) {
        return QS_ERR_ARG;
    }
    saved = h->cpu;
    saved_returned = h->returned;
    saved_running = h->running_initializers;
    saved_stage = h->stage;
    if (getenv("QS_TRACE_NEST") != NULL) {
        fprintf(stderr, "QS_LIBC_INVOKE entry=0x%08x cpu_sp=0x%08x h_sp=0x%08x cpu_lr=0x%08x\n",
                (unsigned)(entry & ~1u), (unsigned)cpu->r[13],
                (unsigned)h->cpu.r[13], (unsigned)cpu->r[14]);
        fflush(stderr);
    }
    h->cpu = *cpu;
    for (i = 0u; i < nargs && i < 4u; i++) {
        h->cpu.r[i] = args[i];
    }
    /* A libc callback (qsort/bsearch comparator) is a standalone guest call:
     * LR must be a return sentinel so the callback's bx lr ends the nested run
     * instead of returning into the guest caller and running it re-entrantly. */
    h->cpu.r[14] = 0u;
    h->returned = 0;
    h->running_initializers = 1;
    h->stage = "callback";
    st = qs_host_call(h, entry, 1000000u, &steps);
    if (st == QS_OK && !h->returned) {
        st = QS_ERR_TIMEOUT;
        host_error(h, "libc callback did not return at", entry & ~1u);
    }
    if (st == QS_OK) {
        *result = h->cpu.r[0];
        *cpu = h->cpu;
    }
    h->cpu = saved;
    h->returned = saved_returned;
    h->running_initializers = saved_running;
    h->stage = saved_stage;
    return st;
}

static int host_resolve_bind(void *user, const QsLoadedImage *img,
                             const QsBindRecord *bind, const char *symbol,
                             uint32_t *value_out) {
    QsHost *h = (QsHost *)user;
    uint32_t value = 0u;
    if (h == NULL || img == NULL || symbol == NULL || value_out == NULL) {
        return QS_ERR_ARG;
    }
    if (bind != NULL && bind->kind == QS_BIND_KIND_LAZY) {
        if (qs_find_stub_address(img, symbol, &value) == QS_OK) {
            *value_out = value;
        } else {
            *value_out = 0u;
        }
        return QS_OK;
    }
    if (strncmp(symbol, "_OBJC_CLASS_$_", 14u) == 0 ||
        strncmp(symbol, "_OBJC_METACLASS_$_", 18u) == 0) {
        if (qs_objc_resolve_symbol(&h->objc, &h->mem, &h->heap, symbol,
                                   &value) == QS_OK) {
            *value_out = value;
            return QS_OK;
        }
    }
    if (qs_find_export_value(img, symbol, &value) == QS_OK) {
        *value_out = value;
        return QS_OK;
    }
    if (qs_find_stub_address(img, symbol, &value) == QS_OK) {
        *value_out = value;
        return QS_OK;
    }
    if (host_bind_data_symbol(h, symbol, &value) == QS_OK) {
        if (getenv("QS_TRACE_IMPORTS") != NULL &&
            strstr(symbol, "empty_rep_storage") != NULL) {
            fprintf(stderr, "QS_BIND_EMPTY addr=0x%08x sym=%s value=0x%08x\n",
                    bind != NULL ? (unsigned)bind->address : 0u, symbol,
                    (unsigned)value);
        }
        *value_out = value;
        return QS_OK;
    }
    /* Every remaining data or unknown symbol gets a cached writable guest
     * cell, matching the Python reference _symbol_cell behavior. */
    if (host_bind_cached_cell(h, symbol, &value) == QS_OK) {
        *value_out = value;
        return QS_OK;
    }
    h->unresolved_binds++;
    *value_out = 0u;
    (void)bind;
    return QS_OK;
}

static int host_register_all(QsHost *h) {
    int st;
    st = qs_core_imports_register(&h->imports);
    if (st != QS_OK) {
        return st;
    }
    st = qs_foundation_register_imports(&h->imports, &h->foundation);
    if (st != QS_OK) {
        return st;
    }
    st = qs_libc_register_imports(&h->imports, &h->libc);
    if (st != QS_OK) {
        return st;
    }
    st = qs_gcd_register_imports(&h->imports, &h->gcd);
    if (st != QS_OK) {
        return st;
    }
    st = qs_services_register_imports(&h->imports, &h->services);
    if (st != QS_OK) {
        return st;
    }
    st = qs_cxx_register(&h->imports, &h->cxx);
    if (st != QS_OK) {
        return st;
    }
    st = qs_sjlj_register_imports(&h->imports, &h->sjlj);
    if (st != QS_OK) {
        return st;
    }
    st = qs_objc_bridge_register(&h->imports, &h->objc_bridge);
    if (st != QS_OK) {
        return st;
    }
    st = qs_platform_register_extra(&h->imports, &h->foundation, &h->libc);
    if (st != QS_OK) {
        return st;
    }
    st = qs_gles_register_imports(&h->imports, &h->gles);
    if (st != QS_OK) {
        return st;
    }
    st = qs_audio_register_imports(&h->imports, &h->audio);
    if (st != QS_OK) {
        return st;
    }
    h->imports_registered = 1u;
    return QS_OK;
}

int qs_host_init(QsHost *h, const uint8_t *data, uint32_t size,
                 const char *bundle_root, const char *data_root,
                 const char *argv0) {
    const char *argv[1];
    int st;
    if (h == NULL || data == NULL || size == 0u) {
        return QS_ERR_ARG;
    }
    memset(h, 0, sizeof *h);
    h->stage = "init";
    qs_guest_set_fault_hook(host_fault, h);

    st = qs_mem_init(&h->mem);
    if (st != QS_OK) {
        return st;
    }
    h->mem_initialized = 1;
    qs_threads_reset(&h->mem);

    st = qs_load_macho(&h->mem, data, size, &h->image);
    if (st != QS_OK) {
        if (h->image.error[0] != '\0') {
            snprintf(h->last_error, sizeof h->last_error, "%s",
                     h->image.error);
        } else {
            host_error(h, "load failed", (uint32_t)st);
        }
        goto fail;
    }
    h->image_loaded = 1;

    st = qs_heap_init(&h->heap, &h->mem, 0x18000000u, 0x01000000u);
    if (st != QS_OK) {
        goto fail;
    }
    h->heap_initialized = 1;

    st = qs_dispatch_init(&h->dispatch);
    if (st != QS_OK) {
        goto fail;
    }
    h->dispatch_initialized = 1;

    st = qs_import_init(&h->imports);
    if (st != QS_OK) {
        goto fail;
    }
    h->imports_initialized = 1;

    qs_sjlj_init(&h->sjlj);

    st = qs_objc_parse(&h->objc, &h->mem, &h->image);
    if (st != QS_OK) {
        goto fail;
    }
    h->objc_initialized = 1;

    qs_objc_bridge_init(&h->objc_bridge, &h->objc, &h->mem, &h->heap);

    st = qs_vfs_init(&h->vfs, bundle_root, data_root);
    if (st != QS_OK) {
        goto fail;
    }
    h->vfs_initialized = 1;
    if (bundle_root != NULL && bundle_root[0] != '\0') {
        st = qs_vfs_set_cwd(&h->vfs, QS_VFS_BUNDLE_PREFIX);
        if (st != QS_OK) {
            goto fail;
        }
    }

    st = qs_foundation_init(&h->foundation, &h->objc_bridge, &h->objc,
                            &h->mem, &h->heap, &h->vfs, &h->image);
    if (st != QS_OK) {
        goto fail;
    }
    h->foundation_initialized = 1;
    qs_foundation_set_guest_call(&h->foundation, host_guest_call, h);

    qs_cxx_init(&h->cxx, &h->mem, &h->heap);
    qs_cxx_set_sjlj(&h->cxx, &h->sjlj);
    qs_cxx_set_vfs(&h->cxx, &h->vfs);
    qs_cxx_set_dispatch(&h->cxx, &h->dispatch);
    h->cxx_initialized = 1;

    st = qs_libc_init(&h->libc, &h->mem, &h->heap, &h->vfs);
    if (st != QS_OK) {
        goto fail;
    }
    h->libc_initialized = 1;
    qs_libc_set_invoke(&h->libc, host_libc_invoke, h);

    st = qs_gcd_init(&h->gcd, &h->mem, &h->heap, &h->dispatch);
    if (st != QS_OK) {
        goto fail;
    }
    h->gcd_initialized = 1;
    qs_gcd_set_imports(&h->gcd, &h->imports, &h->image);

    qs_services_init(&h->services);

    qs_gles_init(&h->gles, &h->mem, &h->heap);
    h->gles_initialized = 1;
    qs_angle_init(&h->angle, 1280u, 720u);
    h->angle_initialized = 1;
    qs_foundation_set_drawable_storage(&h->foundation,
                                       host_drawable_storage, h);
    qs_hooks_init(&h->hooks,
                  "071dc23adfa06b55371dd689da74a6f5b80279e0dbc4b32cf985e732c4ef9d50");
    h->hooks_initialized = 1;
    qs_mixer_init(&h->mixer, QS_MIXER_SAMPLE_RATE);
    h->mixer_initialized = 1;
    qs_audio_init(&h->audio, &h->mem, &h->heap);
    h->audio_initialized = 1;
    qs_audio_attach_mixer(&h->audio, &h->mixer);
    qs_audio_device_init(&h->audio_device, QS_MIXER_SAMPLE_RATE, 1024u);
    h->audio_device_initialized = 1;
    qs_input_init(&h->input);
    h->input_initialized = 1;
    qs_input_set_logical_size(&h->input, 1280u, 720u);
    qs_adapt_init(&h->adapt,
                  "071dc23adfa06b55371dd689da74a6f5b80279e0dbc4b32cf985e732c4ef9d50");
    h->adapt_initialized = 1;
    qs_media_init(&h->media);
    h->media_initialized = 1;
    if (data_root != NULL && data_root[0] != '\0') {
        char save_root[QS_SAVE_PATH_MAX];
        if (snprintf(save_root, sizeof save_root, "%s/saves/default",
                     data_root) > 0 &&
            qs_save_init(&h->saves, save_root, 3u) == QS_OK) {
            h->saves_initialized = 1;
        }
    }

    st = host_register_all(h);
    if (st != QS_OK) {
        host_error(h, "import registration failed", (uint32_t)st);
        goto fail;
    }

    st = qs_apply_rebases(&h->mem, &h->image, 0);
    if (st != QS_OK) {
        host_error(h, "rebase failed", (uint32_t)st);
        goto fail;
    }
    st = qs_apply_bindings(&h->mem, &h->image, host_resolve_bind, h);
    if (st != QS_OK) {
        host_error(h, "bind failed", (uint32_t)st);
        goto fail;
    }

    argv[0] = argv0 != NULL ? argv0 : "gangstar4";
    st = qs_setup_process(&h->mem, &h->image, 1, argv, 0, NULL, &h->process);
    if (st != QS_OK) {
        host_error(h, "process setup failed", (uint32_t)st);
        goto fail;
    }
    qs_guest_bind_memory(&h->mem);
    qs_host_reset_entry(h);
    h->stage = "ready";
    host_wd_start();
    return QS_OK;

fail:
    {
        char saved[QS_HOST_ERROR_MAX];
        memcpy(saved, h->last_error, sizeof saved);
        qs_host_destroy(h);
        memcpy(h->last_error, saved, sizeof saved);
    }
    return st != QS_OK ? st : QS_ERR_FORMAT;
}

void qs_host_reset_entry(QsHost *h) {
    if (h == NULL) {
        return;
    }
    memset(&h->cpu, 0, sizeof h->cpu);
    h->cpu.r[0] = h->process.r0;
    h->cpu.r[1] = h->process.r1;
    h->cpu.r[2] = h->process.r2;
    h->cpu.r[13] = h->process.sp;
    h->cpu.r[14] = h->process.lr;
    h->cpu.r[15] = h->process.entry_pc;
    h->returned = 0;
}

void qs_host_destroy(QsHost *h) {
    if (h == NULL) {
        return;
    }
    qs_guest_unbind_memory();
    qs_guest_set_fault_hook(NULL, NULL);
    if (h->sdl != NULL) {
        qs_host_sdl_destroy(h);
    }
    if (h->audio_device_initialized) {
        qs_audio_device_destroy(&h->audio_device);
    }
    if (h->saves_initialized) {
        qs_save_destroy(&h->saves);
    }
    if (h->media_initialized) {
        qs_media_destroy(&h->media);
    }
    if (h->input_initialized) {
        qs_input_destroy(&h->input);
    }
    if (h->mixer_initialized) {
        qs_mixer_destroy(&h->mixer);
    }
    if (h->audio_initialized) {
        qs_audio_destroy(&h->audio);
    }
    if (h->gles_initialized) {
        qs_gles_real_detach(&h->gles);
    }
    if (h->angle_initialized) {
        qs_angle_destroy(&h->angle);
    }
    if (h->gles_initialized) {
        qs_gles_destroy(&h->gles);
    }
    if (h->bind_cells != NULL) {
        uint32_t bi;
        for (bi = 0u; bi < h->bind_cell_count; bi++) {
            free(h->bind_cells[bi].symbol);
        }
        free(h->bind_cells);
    }
    free(h->stub_cache);
    if (h->foundation_initialized) {
        qs_foundation_destroy(&h->foundation);
    }
    if (h->gcd_initialized) {
        qs_gcd_destroy(&h->gcd);
    }
    if (h->libc_initialized) {
        qs_libc_destroy(&h->libc);
    }
    if (h->cxx_initialized) {
        qs_cxx_destroy(&h->cxx);
    }
    if (h->vfs_initialized) {
        qs_vfs_destroy(&h->vfs);
    }
    if (h->objc_initialized) {
        qs_objc_destroy(&h->objc);
    }
    if (h->imports_initialized) {
        qs_import_destroy(&h->imports);
    }
    if (h->dispatch_initialized) {
        qs_dispatch_destroy(&h->dispatch);
    }
    if (h->heap_initialized) {
        qs_heap_destroy(&h->heap);
    }
    if (h->image_loaded) {
        qs_image_destroy(&h->image);
    }
    if (h->mem_initialized) {
        qs_mem_destroy(&h->mem);
    }
    memset(h, 0, sizeof *h);
}

int qs_host_run_initializers(QsHost *h, uint32_t max_entries,
                             uint32_t *ran_out) {
    QsCpu saved;
    uint32_t total = 0u, count = 0u, limit, i, ran = 0u;
    uint32_t *entries = NULL;
    int saved_returned;
    int st;
    if (ran_out != NULL) {
        *ran_out = 0u;
    }
    if (h == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_initializer_entries(&h->mem, &h->image, NULL, 0u, &total);
    if (st == QS_OK) {
        return QS_OK;
    }
    if (st != QS_ERR_TOO_MANY) {
        host_error(h, "initializer scan failed", (uint32_t)st);
        return st;
    }
    if (max_entries != 0u && total > max_entries) {
        return QS_ERR_TOO_MANY;
    }
    entries = (uint32_t *)malloc((size_t)total * sizeof *entries);
    if (entries == NULL) {
        return QS_ERR_NOMEM;
    }
    st = qs_initializer_entries(&h->mem, &h->image, entries, total, &count);
    if (st != QS_OK) {
        free(entries);
        host_error(h, "initializer load failed", (uint32_t)st);
        return st;
    }
    limit = count;
    if (max_entries != 0u && limit > max_entries) {
        limit = max_entries;
    }
    saved = h->cpu;
    saved_returned = h->returned;
    h->running_initializers = 1;
    h->stage = "initializers";
    for (i = 0u; i < limit; i++) {
        uint32_t steps = 0u;
        h->initializer_index = i + 1u;
        h->cpu.r[13] = saved.r[13];
        h->cpu.r[14] = 0u;
        h->cpu.r[0] = 0u;
        h->cpu.r[1] = 0u;
        h->cpu.r[2] = 0u;
        h->cpu.r[3] = 0u;
        h->cpu.r[15] = entries[i] & ~1u;
        h->returned = 0;
        st = qs_host_run(h, 2000000u, &steps);
        if (st == QS_OK && !h->returned) {
            st = QS_ERR_TIMEOUT;
            host_error(h, "initializer did not return at", entries[i] & ~1u);
        } else if (st != QS_OK && h->last_error[0] == '\0') {
            host_error(h, "initializer failed at", entries[i] & ~1u);
        }
        if (st != QS_OK) {
            break;
        }
        ran = i + 1u;
    }
    h->running_initializers = 0;
    h->initializer_index = 0u;
    h->cpu = saved;
    h->returned = saved_returned;
    h->initializers_ran += ran;
    h->stage = "ready";
    free(entries);
    if (ran_out != NULL) {
        *ran_out = ran;
    }
    return st;
}

static int host_is_stub(const QsHost *h, uint32_t pc) {
    uint32_t lo = 0u, hi = h->image.stub_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        uint32_t addr = h->image.stubs[mid].addr & ~1u;
        if (addr == pc) {
            return 1;
        }
        if (addr < pc) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return 0;
}

static void host_build_stub_cache(QsHost *h) {
    uint32_t i, count = h->image.stub_count;
    QsHostStubCache *cache;
    if (h->stub_cache_ready) {
        return;
    }
    if (count == 0u || h->image.stubs == NULL) {
        h->stub_cache_ready = 1;
        return;
    }
    cache = (QsHostStubCache *)calloc((size_t)count, sizeof *cache);
    if (cache == NULL) {
        return;
    }
    for (i = 0u; i < count; i++) {
        const char *sym =
            qs_find_stub_symbol(&h->image, h->image.stubs[i].addr & ~1u);
        int idx;
        uint32_t export_va = 0u;
        cache[i].pc = h->image.stubs[i].addr & ~1u;
        cache[i].symbol = sym != NULL ? sym : "?";
        idx = qs_import_find(&h->imports, cache[i].symbol);
        if (idx < 0 && sym != NULL &&
            qs_find_export_value(&h->image, sym, &export_va) == QS_OK) {
            cache[i].export_va = export_va & ~1u;
        }
        cache[i].import_idx = idx;
    }
    h->stub_cache = cache;
    h->stub_cache_count = count;
    h->stub_cache_ready = 1;
}

static const QsHostStubCache *host_find_stub(const QsHost *h, uint32_t pc) {
    uint32_t lo = 0u, hi = h->stub_cache_count;
    if (h->stub_cache == NULL) {
        return NULL;
    }
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (h->stub_cache[mid].pc == pc) {
            return &h->stub_cache[mid];
        }
        if (h->stub_cache[mid].pc < pc) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return NULL;
}

static uint32_t host_rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int host_obj_name(QsHost *h, uint32_t obj, char *out, unsigned cap) {
    uint32_t np = 0u, bv = 0u;
    unsigned i;
    if (qs_mem_read32(&h->mem, obj + 8u, &np) != QS_OK ||
        np < 0x4000u || np >= 0xf0000000u) {
        return 0;
    }
    for (i = 0u; i < cap; i++) {
        if (qs_mem_read8(&h->mem, np + 8u + i, &bv) != QS_OK) return 0;
        if (bv == 0u) break;
        if (bv < 0x20u || bv > 0x7eu) return 0;
        out[i] = (char)bv;
    }
    if (i < 3u || i >= cap) return 0;
    out[i] = '\0';
    return 1;
}

static void host_preview(QsHost *h, uint32_t addr, unsigned n, char *out) {
    unsigned i;
    for (i = 0u; i < n; i++) {
        uint32_t bv = 0u;
        if (qs_mem_read8(&h->mem, addr + i, &bv) != QS_OK) bv = 0u;
        out[i] = (bv >= 0x20u && bv < 0x7fu) ? (char)bv : '.';
    }
    out[n] = '\0';
}

static void host_scan_hitzones(QsHost *h) {
    static const char needle[] = "libassets.hitzone2";
    const uint32_t nlen = sizeof needle - 1u;
    uint32_t nps[64];
    uint32_t seen_obj[128];
    unsigned nnp = 0u, nseen = 0u;
    uint32_t p;
    for (p = 0u; p < QS_GUEST_PAGE_COUNT && nnp < 64u; p++) {
        uint32_t base, off;
        const uint8_t *b = h->mem.pages[p];
        if (b == NULL || (h->mem.page_prot[p] & QS_PROT_READ) == 0u) {
            continue;
        }
        base = p << QS_GUEST_PAGE_SHIFT;
        for (off = 8u; off + nlen + 1u <= QS_GUEST_PAGE_SIZE; off++) {
            if (b[off] == 'l' && b[off + 1u] == 'i' &&
                b[off + 2u] == 'b' && b[off + 3u] == 'a' &&
                memcmp(b + off, needle, nlen) == 0 &&
                b[off + nlen] == '\0') {
                nps[nnp++] = base + off - 8u;
                off += nlen;
                if (nnp >= 64u) break;
            }
        }
    }
    fprintf(stderr, "QS_HZ_SCAN string_copies=%u\n", nnp);
    if (nnp == 0u) return;
    for (p = 0u; p < QS_GUEST_PAGE_COUNT && nseen < 128u; p++) {
        const uint8_t *b = h->mem.pages[p];
        uint32_t base, off;
        if (b == NULL || (h->mem.page_prot[p] & QS_PROT_WRITE) == 0u) {
            continue;
        }
        base = p << QS_GUEST_PAGE_SHIFT;
        for (off = 0u; off + 4u <= QS_GUEST_PAGE_SIZE; off += 4u) {
            uint32_t w = host_rd32(b + off);
            unsigned k;
            int match = 0;
            uint32_t obj, vt = 0u, w1 = 0u, w4 = 0u, w12 = 0u, pw[6];
            int lvl;
            unsigned seen_i;
            for (k = 0u; k < nnp; k++) {
                if (nps[k] == w) { match = 1; break; }
            }
            if (!match) continue;
            obj = base + off - 8u;
            for (seen_i = 0u; seen_i < nseen; seen_i++) {
                if (seen_obj[seen_i] == obj) break;
            }
            if (seen_i < nseen) continue;
            if (nseen < 128u) seen_obj[nseen] = obj;
            nseen++;
            (void)qs_mem_read32(&h->mem, obj, &vt);
            (void)qs_mem_read32(&h->mem, obj + 4u, &w1);
            (void)qs_mem_read32(&h->mem, obj + 0x10u, &w4);
            (void)qs_mem_read32(&h->mem, obj + 0x30u, &w12);
            {
                uint32_t par0 = 0u;
                (void)qs_mem_read32(&h->mem, obj + 0x38u, &par0);
                fprintf(stderr, "QS_HZ_ANY obj=%08x vt=%08x w1=%08x w4=%08x w12=%08x par=%08x\n",
                        (unsigned)obj, (unsigned)vt, (unsigned)w1, (unsigned)w4,
                        (unsigned)w12, (unsigned)par0);
            }
            if (vt != 0x00e96278u) continue;
            for (k = 0u; k < 6u; k++) {
                (void)qs_mem_read32(&h->mem, obj + 0x70u + k * 4u, &pw[k]);
            }
            {
                float m[6];
                unsigned mi;
                for (mi = 0u; mi < 6u; mi++) {
                    memcpy(&m[mi], &pw[mi], 4u);
                }
                fprintf(stderr,
                        "QS_HZ obj=%08x vt=%08x w1=%08x w4=%08x w12=%08x M=(%.4f %.4f %.4f | %.4f %.4f %.4f) origin_screen=(%.1f,%.1f)\n",
                        (unsigned)obj, (unsigned)vt, (unsigned)w1, (unsigned)w4,
                        (unsigned)w12, (double)m[0], (double)m[1], (double)m[2],
                        (double)m[3], (double)m[4], (double)m[5],
                        (double)(m[2] / 2.1333333333),
                        (double)((m[5] - 42.6666666667) / 2.1333333333));
            }
            {
                uint32_t cur = obj;
                for (lvl = 0; lvl < 9; lvl++) {
                    uint32_t np = 0u, par = 0u, bv = 0u;
                    char nm[41];
                    unsigned si;
                    int ok = 1;
                    if (qs_mem_read32(&h->mem, cur + 8u, &np) != QS_OK ||
                        np < 0x4000u || np >= 0xf0000000u) break;
                    for (si = 0u; si < 40u; si++) {
                        if (qs_mem_read8(&h->mem, np + 8u + si, &bv) != QS_OK) {
                            ok = 0;
                            break;
                        }
                        if (bv == 0u) break;
                        if (bv < 0x20u || bv > 0x7eu) { ok = 0; break; }
                        nm[si] = (char)bv;
                    }
                    if (ok && si >= 3u && si < 40u) {
                        nm[si] = '\0';
                        fprintf(stderr, "QS_HZ_CHAIN obj=%08x lvl=%d p=%08x name=\"%s\"\n",
                                (unsigned)obj, lvl, (unsigned)cur, nm);
                    }
                    if (qs_mem_read32(&h->mem, cur + 0x38u, &par) != QS_OK ||
                        par < 0x10000u || par >= 0xf0000000u || par == cur) break;
                    cur = par;
                }
            }
            if (nseen >= 128u) break;
        }
    }
    fprintf(stderr, "QS_HZ_SCAN objects=%u\n", nseen);
    {
        static const uint32_t root_vt = 0x00e96a48u;
        unsigned roots = 0u;
        for (p = 0u; p < QS_GUEST_PAGE_COUNT && roots < 64u; p++) {
            const uint8_t *b = h->mem.pages[p];
            uint32_t base, off;
            if (b == NULL || (h->mem.page_prot[p] & QS_PROT_READ) == 0u) {
                continue;
            }
            base = p << QS_GUEST_PAGE_SHIFT;
            for (off = 0u; off + 4u <= QS_GUEST_PAGE_SIZE; off += 4u) {
                uint32_t w1 = 0u, w4 = 0u, np = 0u, par = 0u, obj;
                char nm[49], pv[33], pv2[33], parnm[49];
                int has_nm, has_par;
                if (host_rd32(b + off) != root_vt) continue;
                obj = base + off;
                (void)qs_mem_read32(&h->mem, obj + 4u, &w1);
                (void)qs_mem_read32(&h->mem, obj + 0x10u, &w4);
                if (w1 > 0x20u || w4 != 0x1950d9b0u) continue;
                (void)qs_mem_read32(&h->mem, obj + 8u, &np);
                (void)qs_mem_read32(&h->mem, obj + 0x38u, &par);
                has_nm = host_obj_name(h, obj, nm, sizeof nm);
                has_par = par >= 0x10000u ? host_obj_name(h, par, parnm, sizeof parnm) : 0;
                host_preview(h, np, 24u, pv);
                host_preview(h, np + 8u, 24u, pv2);
                fprintf(stderr,
                        "QS_ROOT obj=%08x w1=%08x np=%08x par=%08x name=%s parname=%s npraw=\"%s\" np8=\"%s\"\n",
                        (unsigned)obj, (unsigned)w1, (unsigned)np, (unsigned)par,
                        has_nm ? nm : "?", has_par ? parnm : "?", pv, pv2);
                roots++;
                if (roots >= 64u) break;
            }
        }
        fprintf(stderr, "QS_ROOT_SCAN count=%u\n", roots);
    }
}

static void host_scan_tree(QsHost *h, const char *spec) {
    uint32_t targets[4];
    unsigned nt = 0u, ti, p;
    char buf[128];
    char *tok;
    int all_vt = 0;
    if (spec == NULL || strlen(spec) >= sizeof buf) return;
    if (spec[0] == '!') { all_vt = 1; spec++; }
    strcpy(buf, spec);
    for (tok = strtok(buf, ", "); tok != NULL && nt < 4u;
         tok = strtok(NULL, ", ")) {
        targets[nt++] = (uint32_t)strtoul(tok, NULL, 16);
    }
    for (ti = 0u; ti < nt; ti++) {
        uint32_t target = targets[ti];
        unsigned printed = 0u;
        fprintf(stderr, "QS_TREE_SCAN target=%08x\n", (unsigned)target);
        for (p = 0u; p < QS_GUEST_PAGE_COUNT && printed < 500u; p++) {
            const uint8_t *b = h->mem.pages[p];
            uint32_t base, off;
            if (b == NULL || (h->mem.page_prot[p] & QS_PROT_READ) == 0u) {
                continue;
            }
            base = p << QS_GUEST_PAGE_SHIFT;
            for (off = 0u; off + 4u <= QS_GUEST_PAGE_SIZE; off += 4u) {
                uint32_t obj, vt = 0u, w1 = 0u, w4 = 0u, cur, par1 = 0u, par = 0u, w5 = 0u, w9 = 0u, w12 = 0u, w2 = 0u;
                uint32_t pw[6];
                unsigned k, depth = 0u;
                int found = 0;
                float m[6];
                char nm[49], pv[25];
                int has_nm;
                (void)qs_mem_read32(&h->mem, base + off, &vt);
                if (!all_vt && vt != 0x00e96278u) continue;
                obj = base + off;
                (void)qs_mem_read32(&h->mem, obj + 4u, &w1);
                (void)qs_mem_read32(&h->mem, obj + 0x10u, &w4);
                if (!all_vt && (w4 != 0x1950d9b0u || w1 > 0x400u)) continue;
                if (qs_mem_read32(&h->mem, obj + 0x38u, &par1) != QS_OK) continue;
                cur = obj;
                par = par1;
                for (k = 0u; k < 12u; k++) {
                    if (par < 0x10000u || par >= 0xf0000000u || par == cur) break;
                    depth++;
                    if (par == target) {
                        found = 1;
                        break;
                    }
                    cur = par;
                    if (qs_mem_read32(&h->mem, cur + 0x38u, &par) != QS_OK) break;
                }
                if (!found) continue;
                (void)qs_mem_read32(&h->mem, obj + 8u, &w2);
                (void)qs_mem_read32(&h->mem, obj + 0x14u, &w5);
                (void)qs_mem_read32(&h->mem, obj + 0x24u, &w9);
                (void)qs_mem_read32(&h->mem, obj + 0x30u, &w12);
                for (k = 0u; k < 6u; k++) {
                    (void)qs_mem_read32(&h->mem, obj + 0x70u + k * 4u, &pw[k]);
                    memcpy(&m[k], &pw[k], 4u);
                }
                has_nm = host_obj_name(h, obj, nm, sizeof nm);
                host_preview(h, w2, 24u, pv);
                fprintf(stderr,
                        "QS_TREE obj=%08x par=%08x d=%u vt=%08x w1=%08x w5=%08x w9=%08x w12=%08x M=(%.4f %.4f %.4f | %.4f %.4f %.4f) name=%s w2raw=\"%s\"\n",
                        (unsigned)obj, (unsigned)par1, depth, (unsigned)vt, (unsigned)w1,
                        (unsigned)w5, (unsigned)w9, (unsigned)w12,
                        (double)m[0], (double)m[1], (double)m[2],
                        (double)m[3], (double)m[4], (double)m[5],
                        has_nm ? nm : "?", pv);
                if (w12 == 0x0bu) {
                    unsigned wi;
                    fprintf(stderr, "QS_TREEW obj=%08x", (unsigned)obj);
                    for (wi = 0u; wi < 32u; wi++) {
                        uint32_t wv = 0u;
                        (void)qs_mem_read32(&h->mem, obj + 0x30u + wi * 4u, &wv);
                        fprintf(stderr, " %08x", (unsigned)wv);
                    }
                    fprintf(stderr, "\n");
                }
                printed++;
                if (printed >= 500u) break;
            }
        }
        fprintf(stderr, "QS_TREE_COUNT target=%08x count=%u\n", (unsigned)target, printed);
    }
}

static void qs_gate_dump_string(QsGuestMemory *mem, const char *tag,
                                uint32_t slot_addr) {
    uint32_t dp = 0u, len = 0u, cap = 0u, rc = 0u, v = 0u;
    char buf[65];
    unsigned i, n;
    (void)qs_mem_read32(mem, slot_addr, &dp);
    if (dp < 0x1000u) {
        fprintf(stderr, "QS_GATE_STR tag=%s slot=%08x invalid data=%08x\n",
                tag, (unsigned)slot_addr, (unsigned)dp);
        return;
    }
    (void)qs_mem_read32(mem, dp - 12u, &len);
    (void)qs_mem_read32(mem, dp - 8u, &cap);
    (void)qs_mem_read32(mem, dp - 4u, &rc);
    n = len < 64u ? (unsigned)len : 64u;
    for (i = 0u; i < n; i++) {
        if (qs_mem_read8(mem, dp + i, &v) == QS_OK && v >= 0x20u && v < 0x7fu) {
            buf[i] = (char)v;
        } else {
            buf[i] = '.';
        }
    }
    buf[n] = '\0';
    fprintf(stderr,
            "QS_GATE_STR tag=%s slot=%08x data=%08x rep=%08x len=%u cap=%u rc=%u str=\"%s\"\n",
            tag, (unsigned)slot_addr, (unsigned)dp, (unsigned)(dp - 12u),
            (unsigned)len, (unsigned)cap, (unsigned)rc, buf);
}

static void qs_gate_dump_global(QsGuestMemory *mem) {
    uint32_t rep = 0u, len = 0u, cap = 0u, rc = 0u, v = 0u;
    char buf[65];
    unsigned i, n;
    (void)qs_mem_read32(mem, 0x00e3c068u, &rep);
    if (rep < 0x1000u) {
        fprintf(stderr, "QS_GATE_GLOBAL rep=%08x invalid\n", (unsigned)rep);
        return;
    }
    (void)qs_mem_read32(mem, rep, &len);
    (void)qs_mem_read32(mem, rep + 4u, &cap);
    (void)qs_mem_read32(mem, rep + 8u, &rc);
    n = len < 64u ? (unsigned)len : 64u;
    for (i = 0u; i < n; i++) {
        if (qs_mem_read8(mem, rep + 12u + i, &v) == QS_OK && v >= 0x20u && v < 0x7fu) {
            buf[i] = (char)v;
        } else {
            buf[i] = '.';
        }
    }
    buf[n] = '\0';
    fprintf(stderr,
            "QS_GATE_GLOBAL slot=e3c068 rep=%08x len=%u cap=%u rc=%u str=\"%s\"\n",
            (unsigned)rep, (unsigned)len, (unsigned)cap, (unsigned)rc, buf);
}

int qs_host_run(QsHost *h, uint32_t max_dispatches, uint32_t *steps_out) {
    int gdraw_on = getenv("QS_GDRAW") != NULL;
    int ring_watch_on = getenv("QS_RING_WATCH") != NULL;
    const char *trace = getenv("QS_TRACE_DISPATCH");
    const char *trace_from = getenv("QS_TRACE_FROM");
    const char *trace_to = getenv("QS_TRACE_TO");
    int trace_sample = getenv("QS_SAMPLE") != NULL;
    int trace_imports = getenv("QS_TRACE_IMPORTS") != NULL;
    int trace_a66 = getenv("QS_TRACE_A66AA8") != NULL;
    int trace_a66_zero = getenv("QS_TRACE_A66ZERO") != NULL;
    int trace_obj0 = getenv("QS_TRACE_OBJ0") != NULL;
    static int trace_obj0_hits = 0;
    unsigned long trace_min =
        trace_from != NULL ? strtoul(trace_from, NULL, 0) : 0ul;
    unsigned long trace_max =
        trace_to != NULL ? strtoul(trace_to, NULL, 0) : 0ul;
    uint32_t steps = 0u;
    const char *trace_pc_env = getenv("QS_TRACE_PC");
    unsigned long trace_pcs[8];
    int trace_npcs = 0;
    if (trace_pc_env != NULL) {
        const char *tp = trace_pc_env;
        while (*tp != '\0' && trace_npcs < 8) {
            char *end = NULL;
            unsigned long v = strtoul(tp, &end, 0);
            if (end == tp) break;
            trace_pcs[trace_npcs++] = v;
            tp = end;
            while (*tp == ',' || *tp == ' ') tp++;
        }
    }
    const char *trace_hits_env = getenv("QS_TRACE_HITS");
    unsigned long trace_hits_max = trace_hits_env != NULL ? strtoul(trace_hits_env, NULL, 0) : 12ul;
    const char *trace_pc_from_env = getenv("QS_TRACE_PC_FROM");
    const char *trace_pc_to_env = getenv("QS_TRACE_PC_TO");
    unsigned long trace_pc_from = trace_pc_from_env != NULL ? strtoul(trace_pc_from_env, NULL, 0) : 0ul;
    unsigned long trace_pc_to = trace_pc_to_env != NULL ? strtoul(trace_pc_to_env, NULL, 0) : 0ul;
    const char *trace_r0_env = getenv("QS_TRACE_R0");
    unsigned long trace_r0 = trace_r0_env != NULL ? strtoul(trace_r0_env, NULL, 0) : 0ul;
    const char *trace_lr_env = getenv("QS_TRACE_LR");
    unsigned long trace_lr = trace_lr_env != NULL ? strtoul(trace_lr_env, NULL, 0) : 0ul;
    const char *trace_after_env = getenv("QS_TRACE_AFTER_PC");
    unsigned long trace_after_pc = trace_after_env != NULL ? strtoul(trace_after_env, NULL, 0) : 0ul;
    const char *trace_after_n_env = getenv("QS_TRACE_AFTER_N");
    unsigned long trace_after_n = trace_after_n_env != NULL ? strtoul(trace_after_n_env, NULL, 0) : 400ul;
    int trace_after_on = 0;
    unsigned long trace_after_count = 0ul;
    static uint32_t trace_pc_hits;
    static uint32_t trace_lr_hits;
    int gate_diag = getenv("QS_GATE_DIAG") != NULL;
    int ev_dump = getenv("QS_DUMP_EV") != NULL;
    int ui_dump = getenv("QS_DUMP_UI") != NULL;
    int hit_dump = getenv("QS_DUMP_HIT") != NULL;
    int scan_hitzones = getenv("QS_SCAN_HITZONES") != NULL;
    const char *scan_tree_env = getenv("QS_SCAN_TREE");
    static int scan_hitzones_done = 0;
    static unsigned long hit_call_no = 0ul;
    const char *trace_dbl_env = getenv("QS_TRACE_DBL");
    const char *trace_b5f_env = getenv("QS_TRACE_B5F");
    const char *trace_cont_env = getenv("QS_TRACE_CONT");
    unsigned long gate_calls = 0ul;
    if (steps_out != NULL) {
        *steps_out = 0u;
    }
    if (h == NULL) {
        return QS_ERR_ARG;
    }
    host_build_stub_cache(h);
    g_frame_has_glsum = gdraw_on;
    h->last_error[0] = '\0';
    if (!h->running_initializers) {
        h->stage = "run";
    }
    {
        while (max_dispatches == 0u || steps < max_dispatches) {
        uint32_t pc = h->cpu.r[15] & ~1u;
        int st;
        int trace_match = 0;
        if (g_pcw_n != 0) {
            pcwatch_hit(pc, h->cpu.r[14], h->cpu.r[0]);
        }
        gate_trace_probe(h, pc);
        if (gate_diag) {
            if (pc == 0x0047fb3cu) {
                uint32_t f0c = 0u, w38 = 0u;
                gate_calls++;
                (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 0x0cu, &f0c);
                (void)qs_mem_read8(&h->mem, h->cpu.r[0] + 0x38u, &w38);
                fprintf(stderr,
                        "QS_GATE_ENTRY n=%lu dt=%u obj=%08x f0c=%08x b38=%u sp=%08x\n",
                        gate_calls, (unsigned)h->cpu.r[1],
                        (unsigned)h->cpu.r[0], (unsigned)f0c, (unsigned)w38,
                        (unsigned)h->cpu.r[13]);
            } else if (pc == 0x0047fbf2u || pc == 0x0047fc08u) {
                uint32_t f0c = 0u, w38 = 0u;
                (void)qs_mem_read32(&h->mem, h->cpu.r[10] + 0x0cu, &f0c);
                (void)qs_mem_read8(&h->mem, h->cpu.r[10] + 0x38u, &w38);
                fprintf(stderr,
                        "QS_GATE_CHK1 pc=%08x n=%lu r0=%08x f0c=%08x b38=%u\n",
                        (unsigned)pc, gate_calls, (unsigned)h->cpu.r[0],
                        (unsigned)f0c, (unsigned)w38);
                if (pc == 0x0047fc08u) qs_gate_dump_global(&h->mem);
            } else if (pc == 0x0047fc26u || pc == 0x0047fc42u ||
                       pc == 0x0047fc50u) {
                fprintf(stderr, "QS_GATE_STAGE pc=%08x n=%lu r4=%08x\n",
                        (unsigned)pc, gate_calls, (unsigned)h->cpu.r[4]);
                qs_gate_dump_string(&h->mem, "s70", h->cpu.r[13] + 0x70u);
                qs_gate_dump_string(&h->mem, "s74", h->cpu.r[13] + 0x74u);
                qs_gate_dump_global(&h->mem);
            } else if (pc == 0x0047fcdau) {
                fprintf(stderr, "QS_GATE_SNS_RET n=%lu\n", gate_calls);
            }
        }
        {
            int ti;
            for (ti = 0; ti < trace_npcs; ti++) {
                if ((unsigned long)pc == trace_pcs[ti]) {
                    trace_match = 1;
                    break;
                }
            }
        }
        if (ui_dump && pc == 0x00bc0ea0u) {
            static unsigned ui_dump_n = 0u;
            uint32_t inner = h->cpu.r[0], slot = h->cpu.r[1], idx = h->cpu.r[2];
            if (ui_dump_n < 16u && idx < 4u) {
                uint32_t mgr = 0u, mvt = 0u, sy = 0u, f138 = 0u, f13c = 0u, s72 = 0u;
                uint32_t st_x = 0u, st_y = 0u, f74 = 0u, f7c = 0u, f80 = 0u, f84 = 0u, f88 = 0u;
                uint32_t sl2 = 0u, sl3 = 0u, sl4 = 0u, sl5 = 0u;
                uint32_t base = inner + idx * 36u;
                ui_dump_n++;
                (void)qs_mem_read32(&h->mem, inner + 0x24u, &mgr);
                (void)qs_mem_read32(&h->mem, mgr, &mvt);
                (void)qs_mem_read8(&h->mem, mgr + 0xe8u, &sy);
                (void)qs_mem_read8(&h->mem, inner + 0x138u, &f138);
                (void)qs_mem_read8(&h->mem, inner + 0x13cu, &f13c);
                (void)qs_mem_read32(&h->mem, base + 0x68u, &st_x);
                (void)qs_mem_read32(&h->mem, base + 0x6cu, &st_y);
                (void)qs_mem_read8(&h->mem, base + 0x70u, &s72);
                (void)qs_mem_read32(&h->mem, base + 0x74u, &f74);
                (void)qs_mem_read32(&h->mem, base + 0x7cu, &f7c);
                (void)qs_mem_read32(&h->mem, base + 0x80u, &f80);
                (void)qs_mem_read32(&h->mem, base + 0x84u, &f84);
                (void)qs_mem_read8(&h->mem, base + 0x88u, &f88);
                (void)qs_mem_read32(&h->mem, slot, &sl2);
                (void)qs_mem_read32(&h->mem, slot + 4u, &sl3);
                (void)qs_mem_read32(&h->mem, slot + 8u, &sl4);
                (void)qs_mem_read32(&h->mem, slot + 12u, &sl5);
                fprintf(stderr,
                        "QS_UI n=%u inner=%08x idx=%u slot=%08x mgr=%08x mvt=%08x me8=%u f138=%u f13c=%08x stxy=%08x,%08x st=%u f74=%08x f7c=%08x f80=%08x f84=%08x f88=%u slotw=%08x,%08x,%08x,%08x lr=%08x step=%u\n",
                        ui_dump_n, (unsigned)inner, (unsigned)idx, (unsigned)slot,
                        (unsigned)mgr, (unsigned)mvt, (unsigned)(sy & 0xffu),
                        (unsigned)(f138 & 0xffu), (unsigned)f13c,
                        (unsigned)st_x, (unsigned)st_y, (unsigned)(s72 & 0xffu),
                        (unsigned)f74, (unsigned)f7c, (unsigned)f80, (unsigned)f84,
                        (unsigned)(f88 & 0xffu), (unsigned)sl2, (unsigned)sl3,
                        (unsigned)sl4, (unsigned)sl5, (unsigned)h->cpu.r[14],
                        (unsigned)steps);
                fflush(stderr);
            }
        }
        if (pc == 0x00bc1984u) {
            const char *hit_log_env = getenv("QS_HIT_LOG");
            const char *skip_env = getenv("QS_SCAN_SKIP");
            unsigned long skip = skip_env != NULL ? strtoul(skip_env, NULL, 0) : 0ul;
            hit_call_no++;
            if (hit_log_env != NULL) {
                float hx, hy;
                uint32_t xb = h->cpu.r[2], yb = h->cpu.r[3];
                memcpy(&hx, &xb, 4);
                memcpy(&hy, &yb, 4);
                fprintf(stderr,
                        "QS_HITCALL n=%lu lr=%08x tgt=%08x x=%.3f y=%.3f r0=%08x\n",
                        hit_call_no, (unsigned)h->cpu.r[14],
                        (unsigned)h->cpu.r[1], (double)hx, (double)hy,
                        (unsigned)h->cpu.r[0]);
                fflush(stderr);
            }
            if (scan_hitzones && !scan_hitzones_done && hit_call_no > skip) {
                scan_hitzones_done = 1;
                host_scan_hitzones(h);
                if (scan_tree_env != NULL) {
                    host_scan_tree(h, scan_tree_env);
                }
                fflush(stderr);
            }
        }
        if (0 && scan_hitzones && !scan_hitzones_done && pc == 0x00bc1984u) {
            scan_hitzones_done = 1;
            host_scan_hitzones(h);
            if (scan_tree_env != NULL) {
                host_scan_tree(h, scan_tree_env);
            }
            fflush(stderr);
        }
        if (hit_dump && pc == 0x00bc1984u) {
            static uint32_t hit_seen[32];
            static unsigned hit_seen_n = 0u;
            uint32_t tgt = h->cpu.r[1];
            unsigned hi;
            int is_new = 1;
            for (hi = 0u; hi < hit_seen_n; hi++) {
                if (hit_seen[hi] == tgt) {
                    is_new = 0;
                    break;
                }
            }
            if (is_new && hit_seen_n < 32u && tgt >= 0x10000u && tgt < 0xf0000000u) {
                uint32_t wi;
                hit_seen[hit_seen_n++] = tgt;
                fprintf(stderr, "QS_HIT tgt=%08x words:", (unsigned)tgt);
                for (wi = 0u; wi < 48u; wi++) {
                    uint32_t wv = 0u;
                    if (qs_mem_read32(&h->mem, tgt + wi * 4u, &wv) != QS_OK) {
                        wv = 0xdeadbeefu;
                    }
                    fprintf(stderr, " %08x", (unsigned)wv);
                }
                fprintf(stderr, "\n");
                for (wi = 0u; wi < 48u; wi++) {
                    uint32_t wv = 0u;
                    char sb[48];
                    unsigned si;
                    int ok = 1;
                    if (qs_mem_read32(&h->mem, tgt + wi * 4u, &wv) != QS_OK) {
                        continue;
                    }
                    if (wv < 0x4000u || wv >= 0xf0000000u) {
                        continue;
                    }
                    for (si = 0u; si < sizeof sb - 1u; si++) {
                        uint32_t bv = 0u;
                        if (qs_mem_read8(&h->mem, wv + si, &bv) != QS_OK) {
                            ok = 0;
                            break;
                        }
                        if (bv == 0u) {
                            ok = 2;
                            break;
                        }
                        if (bv < 0x20u || bv > 0x7eu) {
                            ok = 0;
                            break;
                        }
                        sb[si] = (char)bv;
                    }
                    if (ok == 2 && si >= 4u) {
                        sb[si] = '\0';
                        fprintf(stderr, "QS_HIT_STR off=%u ptr=%08x str=\"%s\"\n",
                                (unsigned)(wi * 4u), (unsigned)wv, sb);
                    }
                }
                {
                    uint32_t p = tgt;
                    int lvl;
                    for (lvl = 0; lvl < 10; lvl++) {
                        uint32_t pw[32], pnext = 0u;
                        unsigned wi2;
                        for (wi2 = 0u; wi2 < 32u; wi2++) {
                            if (qs_mem_read32(&h->mem, p + wi2 * 4u, &pw[wi2]) != QS_OK) {
                                pw[wi2] = 0xdeadbeefu;
                            }
                        }
                        fprintf(stderr, "QS_HIT_CHAIN lvl=%d p=%08x w=", lvl, (unsigned)p);
                        for (wi2 = 0u; wi2 < 32u; wi2++) {
                            fprintf(stderr, " %08x", (unsigned)pw[wi2]);
                        }
                        fprintf(stderr, "\n");
                        {
                            uint32_t np = pw[2];
                            char sb[48];
                            unsigned si;
                            int ok = 1;
                            if (np >= 0x4000u && np < 0xf0000000u) {
                                char pv[49];
                                unsigned pi;
                                for (pi = 0u; pi < 48u; pi++) {
                                    uint32_t bv = 0u;
                                    if (qs_mem_read8(&h->mem, np + pi, &bv) != QS_OK) {
                                        bv = 0u;
                                    }
                                    pv[pi] = (bv >= 0x20u && bv < 0x7fu) ? (char)bv : '.';
                                }
                                pv[48] = '\0';
                                fprintf(stderr, "QS_HIT_NP lvl=%d np=%08x raw=\"%s\"\n",
                                        lvl, (unsigned)np, pv);
                                for (si = 0u; si < sizeof sb - 1u; si++) {
                                    uint32_t bv = 0u;
                                    if (qs_mem_read8(&h->mem, np + 8u + si, &bv) != QS_OK) {
                                        ok = 0;
                                        break;
                                    }
                                    if (bv == 0u) {
                                        ok = 2;
                                        break;
                                    }
                                    if (bv < 0x20u || bv > 0x7eu) {
                                        ok = 0;
                                        break;
                                    }
                                    sb[si] = (char)bv;
                                }
                                if (ok == 2 && si >= 3u) {
                                    sb[si] = '\0';
                                    fprintf(stderr, "QS_HIT_NAME lvl=%d np=%08x name=\"%s\"\n",
                                            lvl, (unsigned)np, sb);
                                }
                            }
                        }
                        if (lvl < 3) {
                            uint32_t lmptr = pw[17], p4c = pw[19], mw[8], mw2[12];
                            unsigned mi;
                            if (lmptr >= 0x10000u && lmptr < 0xf0000000u) {
                                for (mi = 0u; mi < 8u; mi++) {
                                    (void)qs_mem_read32(&h->mem, lmptr + mi * 4u, &mw[mi]);
                                }
                                fprintf(stderr, "QS_HIT_LM lvl=%d ptr=%08x w=", lvl, (unsigned)lmptr);
                                for (mi = 0u; mi < 8u; mi++) fprintf(stderr, " %08x", (unsigned)mw[mi]);
                                fprintf(stderr, "\n");
                            }
                            if (p4c >= 0x10000u && p4c < 0xf0000000u) {
                                for (mi = 0u; mi < 12u; mi++) {
                                    (void)qs_mem_read32(&h->mem, p4c + mi * 4u, &mw2[mi]);
                                }
                                fprintf(stderr, "QS_HIT_P4C lvl=%d ptr=%08x w=", lvl, (unsigned)p4c);
                                for (mi = 0u; mi < 12u; mi++) fprintf(stderr, " %08x", (unsigned)mw2[mi]);
                                fprintf(stderr, "\n");
                            }
                        }
                        pnext = pw[14];
                        if (pnext < 0x10000u || pnext >= 0xf0000000u || pnext == p) {
                            break;
                        }
                        p = pnext;
                    }
                }
                fflush(stderr);
            }
        }
        if (pc == 0x00bc5cb8u || pc == 0x00bc5d12u || pc == 0x00bc6062u || pc == 0x00ba9d9cu || pc == 0x00ba9dc0u || pc == 0x00bc5d20u || pc == 0x00bcd72cu || pc == 0x00bc5fb8u) {
            static int hspec_env = -1, hitall_env = -1;
            if (hspec_env < 0) hspec_env = getenv("QS_HSPEC") != NULL;
            if (hitall_env < 0) hitall_env = getenv("QS_HITALL") != NULL;
            if (hspec_env && ((hit_call_no >= 1ul && hit_call_no <= 4ul) ||
                              (hitall_env && hit_call_no >= 1ul && hit_call_no <= 12ul))) {
                if (pc == 0x00bc5cb8u) {
                    uint32_t obj = h->cpu.r[0], p4c = 0u, q = 0u, xb = h->cpu.r[1], yb = h->cpu.r[2], f60 = 0u;
                    float fx = 0.0f, fy = 0.0f;
                    static int no3d_env = -1, p4cdump_env = -1;
                    if (no3d_env < 0) no3d_env = getenv("QS_NO3D") != NULL;
                    if (p4cdump_env < 0) p4cdump_env = getenv("QS_P4CDUMP") != NULL;
                    (void)qs_mem_read32(&h->mem, obj + 0x4cu, &p4c);
                    if (p4c >= 0x10000u && p4c < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, p4c + 0x8cu, &q);
                        (void)qs_mem_read8(&h->mem, p4c + 0x60u, &f60);
                        if (no3d_env && f60 != 0u) {
                            (void)qs_mem_write8(&h->mem, p4c + 0x60u, 0u);
                            f60 = 0u;
                        }
                        if (p4cdump_env) {
                            uint32_t bits[10], holder = 0u, r11 = 0u, arr = 0u, cnt = 0u, arr2 = 0u, cnt2 = 0u;
                            float pv[10];
                            unsigned pi;
                            for (pi = 0u; pi < 10u; pi++) {
                                bits[pi] = 0u;
                                (void)qs_mem_read32(&h->mem, p4c + 0x64u + pi * 4u, &bits[pi]);
                                memcpy(&pv[pi], &bits[pi], 4);
                            }
                            (void)qs_mem_read32(&h->mem, obj + 0x10u, &holder);
                            if (holder >= 0x10000u && holder < 0xf0000000u) {
                                (void)qs_mem_read32(&h->mem, holder + 0x88u, &r11);
                            }
                            if (r11 >= 0x10000u && r11 < 0xf0000000u) {
                                (void)qs_mem_read32(&h->mem, r11 + 0x40u, &arr);
                                (void)qs_mem_read32(&h->mem, r11 + 0x44u, &cnt);
                                (void)qs_mem_read32(&h->mem, r11 + 0x50u, &arr2);
                                (void)qs_mem_read32(&h->mem, r11 + 0x54u, &cnt2);
                            }
                            fprintf(stderr, "QS_HSPEC pf n=%lu obj=%08x p4c=%08x q=%08x f60=%u holder=%08x r11=%08x arr=%08x cnt=%u arr2=%08x cnt2=%u vals=%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f\n",
                                    hit_call_no, (unsigned)obj, (unsigned)p4c, (unsigned)q, (unsigned)f60,
                                    (unsigned)holder, (unsigned)r11, (unsigned)arr, (unsigned)cnt,
                                    (unsigned)arr2, (unsigned)cnt2,
                                    (double)pv[0], (double)pv[1], (double)pv[2], (double)pv[3], (double)pv[4],
                                    (double)pv[5], (double)pv[6], (double)pv[7], (double)pv[8], (double)pv[9]);
                            if (cnt > 0u && cnt <= 64u && arr >= 0x10000u && arr < 0xf0000000u) {
                                uint32_t mb[16];
                                float mv[16];
                                unsigned mi2;
                                for (mi2 = 0u; mi2 < 16u; mi2++) {
                                    mb[mi2] = 0u;
                                    (void)qs_mem_read32(&h->mem, arr + (cnt - 1u) * 64u + mi2 * 4u, &mb[mi2]);
                                    memcpy(&mv[mi2], &mb[mi2], 4);
                                }
                                fprintf(stderr, "QS_HSPEC lastmat obj=%08x cnt=%u m=%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f\n",
                                        (unsigned)obj, (unsigned)cnt,
                                        (double)mv[0], (double)mv[1], (double)mv[2], (double)mv[3],
                                        (double)mv[4], (double)mv[5], (double)mv[6], (double)mv[7],
                                        (double)mv[8], (double)mv[9], (double)mv[10], (double)mv[11],
                                        (double)mv[12], (double)mv[13], (double)mv[14], (double)mv[15]);
                            }
                        }
                    }
                    memcpy(&fx, &xb, 4); memcpy(&fy, &yb, 4);
                    fprintf(stderr, "QS_HSPEC entry n=%lu obj=%08x p4c=%08x q=%08x f60=%u in=(%.4f,%.4f)\n",
                            hit_call_no, (unsigned)obj, (unsigned)p4c, (unsigned)q, (unsigned)f60, (double)fx, (double)fy);
                    if (f60 != 0u) {
                        uint32_t ctxp = h->cpu.r[3], cb[6];
                        float cv[6];
                        unsigned ci;
                        for (ci = 0u; ci < 6u; ci++) {
                            cb[ci] = 0u;
                            if (ctxp >= 0x10000u && ctxp < 0xf0000000u) {
                                (void)qs_mem_read32(&h->mem, ctxp + ci * 4u, &cb[ci]);
                            }
                            memcpy(&cv[ci], &cb[ci], 4);
                        }
                        fprintf(stderr, "QS_HSPEC ctx obj=%08x r3=%08x c=%.5f,%.5f,%.5f,%.5f,%.5f,%.5f\n",
                                (unsigned)obj, (unsigned)ctxp, (double)cv[0], (double)cv[1],
                                (double)cv[2], (double)cv[3], (double)cv[4], (double)cv[5]);
                    }
                } else if (pc == 0x00bcd72cu) {
                    uint32_t lr = h->cpu.r[14] & ~1u;
                    if (lr == 0x00bc5fb8u) {
                        float r0v[4], r1v[3], r2v[3], v7, v8, v9, v0, v1, v2;
                        uint32_t rb[4];
                        unsigned ri;
                        for (ri = 0u; ri < 4u; ri++) {
                            rb[ri] = 0u;
                            if (h->cpu.r[0] >= 0x10000u) (void)qs_mem_read32(&h->mem, h->cpu.r[0] + ri * 4u, &rb[ri]);
                            memcpy(&r0v[ri], &rb[ri], 4);
                        }
                        for (ri = 0u; ri < 3u; ri++) {
                            rb[ri] = 0u;
                            if (h->cpu.r[1] >= 0x10000u) (void)qs_mem_read32(&h->mem, h->cpu.r[1] + ri * 4u, &rb[ri]);
                            memcpy(&r1v[ri], &rb[ri], 4);
                            rb[ri] = 0u;
                            if (h->cpu.r[2] >= 0x10000u) (void)qs_mem_read32(&h->mem, h->cpu.r[2] + ri * 4u, &rb[ri]);
                            memcpy(&r2v[ri], &rb[ri], 4);
                        }
                        memcpy(&v7, &h->cpu.vfp[7 * 8], 4);
                        memcpy(&v8, &h->cpu.vfp[8 * 8], 4);
                        memcpy(&v9, &h->cpu.vfp[9 * 8], 4);
                        memcpy(&v0, &h->cpu.vfp[0 * 8], 4);
                        memcpy(&v1, &h->cpu.vfp[1 * 8], 4);
                        memcpy(&v2, &h->cpu.vfp[2 * 8], 4);
                        fprintf(stderr, "QS_HSPEC bcdin r0=(%.5f,%.5f,%.5f,%.5f) r1=(%.5f,%.5f,%.5f) r2=(%.5f,%.5f,%.5f) v7=%.5f v8=%.5f v9=%.5f v0=%.5f v1=%.5f v2=%.5f\n",
                                (double)r0v[0], (double)r0v[1], (double)r0v[2], (double)r0v[3],
                                (double)r1v[0], (double)r1v[1], (double)r1v[2],
                                (double)r2v[0], (double)r2v[1], (double)r2v[2],
                                (double)v7, (double)v8, (double)v9, (double)v0, (double)v1, (double)v2);
                    }
                } else if (pc == 0x00bc5fb8u) {
                    uint32_t obj = h->cpu.r[4], ctxp = 0u, rb = 0u;
                    float plane[4], pv[3], outv[3], cv[6];
                    unsigned ri;
                    for (ri = 0u; ri < 4u; ri++) {
                        rb = 0u;
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 0x38u + ri * 4u, &rb);
                        memcpy(&plane[ri], &rb, 4);
                    }
                    for (ri = 0u; ri < 3u; ri++) {
                        rb = 0u;
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 0x20u + ri * 4u, &rb);
                        memcpy(&pv[ri], &rb, 4);
                        rb = 0u;
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 0x2cu + ri * 4u, &rb);
                        memcpy(&outv[ri], &rb, 4);
                    }
                    (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 0x18u, &ctxp);
                    for (ri = 0u; ri < 6u; ri++) {
                        rb = 0u;
                        if (ctxp >= 0x10000u && ctxp < 0xf0000000u) (void)qs_mem_read32(&h->mem, ctxp + ri * 4u, &rb);
                        memcpy(&cv[ri], &rb, 4);
                    }
                    fprintf(stderr, "QS_HSPEC bcdout obj=%08x plane=(%.5f,%.5f,%.5f,%.5f) P=(%.5f,%.5f,%.5f) out=(%.5f,%.5f,%.5f) ctx=(%.4f,%.4f,%.4f,%.4f,%.4f,%.4f)\n",
                            (unsigned)obj,
                            (double)plane[0], (double)plane[1], (double)plane[2], (double)plane[3],
                            (double)pv[0], (double)pv[1], (double)pv[2],
                            (double)outv[0], (double)outv[1], (double)outv[2],
                            (double)cv[0], (double)cv[1], (double)cv[2], (double)cv[3], (double)cv[4], (double)cv[5]);
                } else if (pc == 0x00bc6062u) {
                    uint32_t obj = h->cpu.r[4], xb = 0u, yb = 0u, ctxp = 0u, cb[6], p4c = 0u, f60 = 0u;
                    float fx = 0.0f, fy = 0.0f, cv[6];
                    unsigned ci;
                    (void)qs_mem_read32(&h->mem, obj + 0x4cu, &p4c);
                    if (p4c >= 0x10000u) (void)qs_mem_read8(&h->mem, p4c + 0x60u, &f60);
                    if (p4c >= 0x10000u && p4c < 0xf0000000u && f60 != 0u) {
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 0x114u, &xb);
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 0x118u, &yb);
                        memcpy(&fx, &xb, 4); memcpy(&fy, &yb, 4);
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 0x18u, &ctxp);
                        for (ci = 0u; ci < 6u; ci++) {
                            cb[ci] = 0u;
                            if (ctxp >= 0x10000u && ctxp < 0xf0000000u) {
                                (void)qs_mem_read32(&h->mem, ctxp + ci * 4u, &cb[ci]);
                            }
                            memcpy(&cv[ci], &cb[ci], 4);
                        }
                        fprintf(stderr, "QS_HSPEC f60out n=%lu obj=%08x out=(%.4f,%.4f) ctxp=%08x c=%.5f,%.5f,%.5f,%.5f,%.5f,%.5f\n",
                                hit_call_no, (unsigned)obj, (double)fx, (double)fy, (unsigned)ctxp,
                                (double)cv[0], (double)cv[1], (double)cv[2], (double)cv[3],
                                (double)cv[4], (double)cv[5]);
                    }
                } else if (pc == 0x00bc5d12u) {
                    uint32_t obj = h->cpu.r[4], p4c = 0u, q = 0u, xb = 0u, yb = 0u;
                    float fx = 0.0f, fy = 0.0f;
                    (void)qs_mem_read32(&h->mem, obj + 0x4cu, &p4c);
                    if (p4c >= 0x10000u) (void)qs_mem_read32(&h->mem, p4c + 0x8cu, &q);
                    (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 0x114u, &xb);
                    (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 0x118u, &yb);
                    memcpy(&fx, &xb, 4); memcpy(&fy, &yb, 4);
                    fprintf(stderr, "QS_HSPEC ret obj=%08x p4c=%08x q=%08x out=(%.4f,%.4f)\n",
                            (unsigned)obj, (unsigned)p4c, (unsigned)q, (double)fx, (double)fy);
                } else if (pc == 0x00ba9d9cu) {
                    uint32_t q = h->cpu.r[0], obj = h->cpu.r[1], xp = h->cpu.r[2], yp = h->cpu.r[3];
                    uint32_t xb = 0u, yb = 0u;
                    float fx = 0.0f, fy = 0.0f;
                    if (xp >= 0x10000u) (void)qs_mem_read32(&h->mem, xp, &xb);
                    if (yp >= 0x10000u) (void)qs_mem_read32(&h->mem, yp, &yb);
                    memcpy(&fx, &xb, 4); memcpy(&fy, &yb, 4);
                    fprintf(stderr, "QS_HSPEC call q=%08x obj=%08x &x=%08x &y=%08x in=(%.4f,%.4f)\n",
                            (unsigned)q, (unsigned)obj, (unsigned)xp, (unsigned)yp, (double)fx, (double)fy);
                } else if (pc == 0x00ba9dc0u) {
                    uint32_t q = h->cpu.r[4], p1 = 0u, p2 = 0u;
                    float s16 = 0.0f, s18 = 0.0f, fx = 0.0f, fy = 0.0f;
                    if (q >= 0x10000u) {
                        (void)qs_mem_read32(&h->mem, q + 0x234u, &p1);
                        (void)qs_mem_read32(&h->mem, q + 0x238u, &p2);
                    }
                    memcpy(&s16, h->cpu.vfp + 64u, 4);
                    memcpy(&s18, h->cpu.vfp + 72u, 4);
                    memcpy(&fx, &p1, 4); memcpy(&fy, &p2, 4);
                    fprintf(stderr, "QS_HSPEC q=%08x q234=(%.4f,%.4f) s16=%.4f s18=%.4f\n",
                            (unsigned)q, (double)fx, (double)fy, (double)s16, (double)s18);
                } else {
                    uint32_t obj = h->cpu.r[4], p4c = 0u, q = 0u;
                    (void)qs_mem_read32(&h->mem, obj + 0x4cu, &p4c);
                    if (p4c >= 0x10000u) (void)qs_mem_read32(&h->mem, p4c + 0x8cu, &q);
                    fprintf(stderr, "QS_HSPEC 3dpath obj=%08x p4c=%08x q=%08x\n",
                            (unsigned)obj, (unsigned)p4c, (unsigned)q);
                }
                fflush(stderr);
            }
        }
        if (pc == 0x00bb7cf0u || pc == 0x00bb7c20u || pc == 0x00bb7c21u) {
            static int hitwrap_env = -1;
            static unsigned hitwrap_n = 0u;
            if (hitwrap_env < 0) hitwrap_env = getenv("QS_HITWRAP") != NULL;
            if (hitwrap_env && hitwrap_n < 200u) {
                uint32_t obj = h->cpu.r[0], xb = h->cpu.r[1], yb = h->cpu.r[2], vt = 0u;
                uint32_t bb[6];
                float fx = 0.0f, fy = 0.0f, fb[6];
                unsigned bi;
                (void)qs_mem_read32(&h->mem, obj, &vt);
                for (bi = 0u; bi < 6u; bi++) {
                    bb[bi] = 0u;
                    (void)qs_mem_read32(&h->mem, obj + 0x230u + bi * 4u, &bb[bi]);
                    memcpy(&fb[bi], &bb[bi], 4);
                }
                memcpy(&fx, &xb, 4);
                memcpy(&fy, &yb, 4);
                hitwrap_n++;
                fprintf(stderr, "QS_HITWRAP n=%u pc=%08x obj=%08x vt=%08x in=(%.4f,%.4f) b=(%.4f,%.4f,%.4f,%.4f,%.4f,%.4f)\n",
                        hitwrap_n, (unsigned)pc, (unsigned)obj, (unsigned)vt,
                        (double)fx, (double)fy, (double)fb[0], (double)fb[1],
                        (double)fb[2], (double)fb[3], (double)fb[4], (double)fb[5]);
                fflush(stderr);
            }
        }
        if (pc == 0x00bc5cb8u || pc == 0x00bc60f2u || pc == 0x00bc6062u) {
            static int hitrec_env = -1, hitall_env = -1;
            if (hitrec_env < 0) hitrec_env = getenv("QS_HITREC") != NULL;
            if (hitall_env < 0) hitall_env = getenv("QS_HITALL") != NULL;
            if (hitrec_env && (hit_call_no == 3ul ||
                               (hitall_env && hit_call_no >= 1ul && hit_call_no <= 12ul))) {
                if (pc == 0x00bc6062u) {
                    uint32_t obj = h->cpu.r[4], cid = 0u, par = 0u, pcid = 0u, xb = 0u, yb = 0u;
                    float lx = 0.0f, ly = 0.0f;
                    (void)qs_mem_read32(&h->mem, obj + 0x30u, &cid);
                    (void)qs_mem_read32(&h->mem, obj + 0x38u, &par);
                    if (par >= 0x10000u) (void)qs_mem_read32(&h->mem, par + 0x30u, &pcid);
                    if (cid == 0x0bu || pcid == 0x0bu || cid == 0x1au || cid == 0x19u || cid == 0x0au) {
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 276u, &xb);
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 280u, &yb);
                        memcpy(&lx, &xb, 4);
                        memcpy(&ly, &yb, 4);
                        fprintf(stderr, "QS_HPOINT n=%lu obj=%08x cid=%x par=%08x pcid=%x lx=%.4f ly=%.4f\n",
                                hit_call_no, (unsigned)obj, (unsigned)cid, (unsigned)par,
                                (unsigned)pcid, (double)lx, (double)ly);
                    }
                } else if (pc == 0x00bc5cb8u) {
                    uint32_t obj = h->cpu.r[0], cid = 0u, par = 0u, vis = 0u, dep = 0u, cdep = 0u, pcid = 0u;
                    uint32_t lmptr = 0u, p4c = 0u, kids = 0u, nkids = 0u, wm[6], mw[6], xb = h->cpu.r[1], yb = h->cpu.r[2];
                    float hx = 0.0f, hy = 0.0f;
                    unsigned mi;
                    (void)qs_mem_read32(&h->mem, obj + 0x30u, &cid);
                    (void)qs_mem_read32(&h->mem, obj + 0x38u, &par);
                    if (par >= 0x10000u) (void)qs_mem_read32(&h->mem, par + 0x30u, &pcid);
                    memcpy(&hx, &xb, 4);
                    memcpy(&hy, &yb, 4);
                    (void)qs_mem_read8(&h->mem, obj + 0x94u, &vis);
                    (void)qs_mem_read16(&h->mem, obj + 0x8cu, &dep);
                    (void)qs_mem_read16(&h->mem, obj + 0x8eu, &cdep);
                    (void)qs_mem_read32(&h->mem, obj + 0x44u, &lmptr);
                    (void)qs_mem_read32(&h->mem, obj + 0x4cu, &p4c);
                    (void)qs_mem_read32(&h->mem, obj + 0xd4u, &kids);
                    (void)qs_mem_read32(&h->mem, obj + 0xd8u, &nkids);
                    for (mi = 0u; mi < 6u; mi++) {
                        (void)qs_mem_read32(&h->mem, obj + 0x70u + mi * 4u, &wm[mi]);
                    }
                    memset(mw, 0, sizeof mw);
                    if (lmptr >= 0x10000u && lmptr < 0xf0000000u) {
                        for (mi = 0u; mi < 6u; mi++) {
                            (void)qs_mem_read32(&h->mem, lmptr + mi * 4u, &mw[mi]);
                        }
                    }
                    if (cid == 0x1du || cid == 0x0bu || pcid == 0x1eu || pcid == 0x24u) {
                        uint32_t b0 = 0u, b1 = 0u, b2 = 0u, b3 = 0u;
                        float f0 = 0.0f, f1 = 0.0f, f2 = 0.0f, f3 = 0.0f;
                        (void)qs_mem_read32(&h->mem, obj + 0x230u, &b0);
                        (void)qs_mem_read32(&h->mem, obj + 0x234u, &b1);
                        (void)qs_mem_read32(&h->mem, obj + 0x238u, &b2);
                        (void)qs_mem_read32(&h->mem, obj + 0x23cu, &b3);
                        memcpy(&f0, &b0, 4); memcpy(&f1, &b1, 4);
                        memcpy(&f2, &b2, 4); memcpy(&f3, &b3, 4);
                        fprintf(stderr, "QS_HBOUNDS obj=%08x cid=%x B=(%.4f,%.4f,%.4f,%.4f)\n",
                                (unsigned)obj, (unsigned)cid, (double)f0, (double)f1,
                                (double)f2, (double)f3);
                    }
                    if (1) {
                        fprintf(stderr, "QS_HREC n=%lu obj=%08x cid=%x par=%08x pcid=%x x=%.4f y=%.4f vis=%u dep=%u cdep=%u lm=%08x p4c=%08x kids=%08x n=%u LM=(%08x %08x %08x %08x %08x %08x) WM=(%08x %08x %08x %08x %08x %08x)\n",
                                hit_call_no, (unsigned)obj, (unsigned)cid, (unsigned)par,
                                (unsigned)pcid, (double)hx, (double)hy,
                                (unsigned)vis, (unsigned)dep, (unsigned)cdep, (unsigned)lmptr,
                                (unsigned)p4c, (unsigned)kids, (unsigned)nkids,
                                (unsigned)mw[0], (unsigned)mw[1], (unsigned)mw[2],
                                (unsigned)mw[3], (unsigned)mw[4], (unsigned)mw[5],
                                (unsigned)wm[0], (unsigned)wm[1], (unsigned)wm[2],
                                (unsigned)wm[3], (unsigned)wm[4], (unsigned)wm[5]);
                    }
                } else {
                    uint32_t child = h->cpu.r[6], ret = h->cpu.r[0], cid = 0u, par = 0u, pcid = 0u;
                    (void)qs_mem_read32(&h->mem, child + 0x30u, &cid);
                    (void)qs_mem_read32(&h->mem, child + 0x38u, &par);
                    if (par >= 0x10000u) (void)qs_mem_read32(&h->mem, par + 0x30u, &pcid);
                    if (ret != 0u || pcid == 0x0bu) {
                        fprintf(stderr, "QS_HRET n=%lu child=%08x cid=%x par=%08x pcid=%x ret=%08x\n",
                                hit_call_no, (unsigned)child, (unsigned)cid,
                                (unsigned)par, (unsigned)pcid, (unsigned)ret);
                    }
                }
                fflush(stderr);
            }
        }
        if (pc == 0x00bc1ae8u || pc == 0x00ba95c0u || pc == 0x00ba96cau || pc == 0x00ba96deu) {
            static int h3d_env = -1;
            if (h3d_env < 0) h3d_env = getenv("QS_H3D") != NULL;
            if (h3d_env && hit_call_no >= 1ul && hit_call_no <= 12ul) {
                uint32_t xb = 0u, yb = 0u;
                float tx = 0.0f, ty = 0.0f;
                memcpy(&xb, &h->cpu.vfp[64], 4);
                memcpy(&yb, &h->cpu.vfp[72], 4);
                memcpy(&tx, &xb, 4);
                memcpy(&ty, &yb, 4);
                if (pc == 0x00bc1ae8u) {
                    fprintf(stderr, "QS_H3D touch n=%lu obj=%08x d8=%.4f d9=%.4f int=(%d,%d)\n",
                            hit_call_no, (unsigned)h->cpu.r[10], (double)tx, (double)ty,
                            (int)h->cpu.r[1], (int)h->cpu.r[2]);
                } else if (pc == 0x00ba95c0u) {
                    uint32_t view = 0u, v172 = 0u, v176 = 0u, n556 = 0u, n560 = 0u;
                    (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 0x208u, &view);
                    if (view >= 0x10000u && view < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, view + 172u, &v172);
                        (void)qs_mem_read32(&h->mem, view + 176u, &v176);
                    }
                    (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 0x22cu, &n556);
                    (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 0x230u, &n560);
                    fprintf(stderr, "QS_H3D node=%08x view=%08x v172=%08x v176=%08x n556=%08x n560=%08x d8=%.4f d9=%.4f\n",
                            (unsigned)h->cpu.r[0], (unsigned)view, (unsigned)v172, (unsigned)v176,
                            (unsigned)n556, (unsigned)n560, (double)tx, (double)ty);
                } else if (pc == 0x00ba96cau) {
                    uint32_t rb0 = 0u, rb1 = 0u;
                    float rx = 0.0f, ry = 0.0f;
                    (void)qs_mem_read32(&h->mem, h->cpu.r[4] + 0x234u, &rb0);
                    (void)qs_mem_read32(&h->mem, h->cpu.r[4] + 0x238u, &rb1);
                    memcpy(&rx, &rb0, 4);
                    memcpy(&ry, &rb1, 4);
                    fprintf(stderr, "QS_H3D result n=%lu node=%08x out=(%.4f,%.4f)\n",
                            hit_call_no, (unsigned)h->cpu.r[4], (double)rx, (double)ry);
                } else {
                    fprintf(stderr, "QS_H3D sentinel n=%lu node=%08x\n", hit_call_no, (unsigned)h->cpu.r[4]);
                }
                fflush(stderr);
            }
        }
        if (ev_dump && pc == 0x00bdf218u) {
            static unsigned ev_dump_n = 0u;
            uint32_t evm = h->cpu.r[0], evp = h->cpu.r[1];
            uint32_t lo = 0u, hi = 0u, etype = 0u;
            (void)qs_mem_read8(&h->mem, evp, &lo);
            (void)qs_mem_read8(&h->mem, evp + 1u, &hi);
            etype = (lo & 0xffu) | ((hi & 0xffu) << 8);
            if (ev_dump_n < 16u && etype >= 0xc8u) {
                uint32_t vt = 0u, fn = 0u, node = 0u, map_found = 0u;
                uint32_t sentinel = evm + 0x60u, guard = 0u;
                uint32_t idx_a = 0u, idx_b = 0u;
                int have_idx = 0;
                unsigned wi;
                ev_dump_n++;
                (void)qs_mem_read32(&h->mem, evm, &vt);
                (void)qs_mem_read32(&h->mem, vt + 8u, &fn);
                (void)qs_mem_read32(&h->mem, evm + 0x48u + 8u, &node);
                for (guard = 0u; guard < 64u && node != 0u; guard++) {
                    uint32_t k = 0u, nxt = 0u;
                    (void)qs_mem_read32(&h->mem, node + 0x10u, &k);
                    if (etype < k) {
                        (void)qs_mem_read32(&h->mem, node + 8u, &nxt);
                        node = nxt;
                    } else if (etype > k) {
                        (void)qs_mem_read32(&h->mem, node + 0xcu, &nxt);
                        node = nxt;
                    } else {
                        map_found = node + 0x14u;
                        break;
                    }
                }
                if (map_found != 0u) {
                    (void)qs_mem_read32(&h->mem, map_found + 8u, &idx_a);
                    (void)qs_mem_read32(&h->mem, map_found + 0xcu, &idx_b);
                    have_idx = 1;
                }
                fprintf(stderr,
                        "QS_EVHDR n=%u evm=%08x vt=%08x fn8=%08x ev=%08x type=%u idxa=%u idxb=%u mapnode=%08x lr=%08x r2=%08x r3=%08x step=%u\n",
                        ev_dump_n, (unsigned)evm, (unsigned)vt, (unsigned)fn,
                        (unsigned)evp, (unsigned)etype, (unsigned)idx_a,
                        (unsigned)idx_b, (unsigned)map_found,
                        (unsigned)h->cpu.r[14], (unsigned)h->cpu.r[2],
                        (unsigned)h->cpu.r[3], (unsigned)steps);
                fprintf(stderr, "QS_EVB");
                for (wi = 0u; wi < 16u; wi++) {
                    uint32_t w = 0u;
                    if (qs_mem_read32(&h->mem, evp + wi * 4u, &w) != QS_OK) w = 0xdeadbeefu;
                    fprintf(stderr, " %08x", (unsigned)w);
                }
                fprintf(stderr, "\n");
                (void)qs_mem_read32(&h->mem, sentinel, &node);
                for (guard = 0u; guard < 64u && node != 0u && node != sentinel; guard++) {
                    uint32_t obj = 0u, nvt = 0u, nfn = 0u, active = 0u;
                    uint32_t n0c = 0u, n10 = 0u, b0 = 0u, b1 = 0u, b2 = 0u, b3 = 0u;
                    uint32_t o0c = 0u, o10 = 0u, o14 = 0u, o18 = 0u;
                    uint32_t inner = 0u, ivt = 0u, ivt14 = 0u;
                    uint32_t nnext = 0u;
                    int acc = -1;
                    (void)qs_mem_read32(&h->mem, node, &nnext);
                    (void)qs_mem_read32(&h->mem, node + 4u, &n0c);
                    (void)qs_mem_read32(&h->mem, node + 8u, &obj);
                    (void)qs_mem_read32(&h->mem, node + 0xcu, &n10);
                    (void)qs_mem_read32(&h->mem, node + 0x14u, &b0);
                    (void)qs_mem_read32(&h->mem, node + 0x18u, &b1);
                    (void)qs_mem_read32(&h->mem, node + 0x1cu, &b2);
                    (void)qs_mem_read32(&h->mem, node + 0x20u, &b3);
                    (void)qs_mem_read32(&h->mem, obj, &nvt);
                    (void)qs_mem_read32(&h->mem, nvt + 8u, &nfn);
                    (void)qs_mem_read8(&h->mem, obj + 4u, &active);
                    (void)qs_mem_read32(&h->mem, obj + 0xcu, &o0c);
                    (void)qs_mem_read32(&h->mem, obj + 0x10u, &o10);
                    (void)qs_mem_read32(&h->mem, obj + 0x14u, &o14);
                    (void)qs_mem_read32(&h->mem, obj + 0x18u, &o18);
                    (void)qs_mem_read32(&h->mem, obj + 8u, &inner);
                    (void)qs_mem_read32(&h->mem, inner, &ivt);
                    (void)qs_mem_read32(&h->mem, ivt + 0x14u, &ivt14);
                    if (have_idx) {
                        int32_t ri = (int32_t)idx_b;
                        if (b0 == b2 && b3 == b1) {
                            acc = 1;
                        } else if (ri < 0) {
                            acc = 0;
                        } else {
                            uint32_t total = (b2 - b0) + ((b3 - b1) << 3);
                            if (total <= idx_b) {
                                acc = 0;
                            } else {
                                uint32_t word = 0u;
                                if (qs_mem_read32(&h->mem, b0 + ((idx_b >> 5) << 2), &word) == QS_OK)
                                    acc = (word & (1u << (idx_b & 31u))) != 0u ? 1 : 0;
                                else
                                    acc = -1;
                            }
                        }
                    }
                    fprintf(stderr,
                            "QS_EVL i=%u node=%08x next=%08x obj=%08x vt=%08x fn8=%08x act=%u n0c=%08x n10=%08x b0=%08x b1=%08x b2=%08x b3=%08x of0c=%08x of10=%08x of14=%08x of18=%08x inner=%08x ivt=%08x ivt14=%08x acc=%d\n",
                            guard, (unsigned)node, (unsigned)nnext, (unsigned)obj,
                            (unsigned)nvt, (unsigned)nfn, (unsigned)(active & 0xffu),
                            (unsigned)n0c, (unsigned)n10, (unsigned)b0, (unsigned)b1,
                            (unsigned)b2, (unsigned)b3, (unsigned)o0c,
                            (unsigned)o10, (unsigned)o14, (unsigned)o18,
                            (unsigned)inner, (unsigned)ivt, (unsigned)ivt14, acc);
                    if (guard == 3u && inner >= 0x10000u && inner < 0xf0000000u) {
                        unsigned si;
                        fprintf(stderr, "QS_SLOTS inner=%08x", (unsigned)inner);
                        for (si = 0u; si < 16u; si++) {
                            uint32_t w = 0u;
                            (void)qs_mem_read32(&h->mem, inner + 0xf8u + si * 4u, &w);
                            fprintf(stderr, " %08x", (unsigned)w);
                        }
                        fprintf(stderr, "\n");
                    }
                    node = nnext;
                }
                fflush(stderr);
            }
        }
        if (gate_diag &&
            (pc == 0x0047fb3cu || pc == 0x0047fbf2u || pc == 0x0047fc08u ||
             pc == 0x0047fc26u || pc == 0x0047fc42u || pc == 0x0047fc50u ||
             pc == 0x0047fcdau)) {
            fflush(stderr);
        }
        if (trace_obj0 && pc == 0x00ba0cc8u && trace_obj0_hits < 12) {
            uint32_t ov = h->cpu.r[0], ovt = 0u, mi;
            trace_obj0_hits++;
            (void)qs_mem_read32(&h->mem, ov, &ovt);
            fprintf(stderr, "QSOBJ0 n=%d obj=0x%08x vt=0x%08x lr=0x%08x step=%u", trace_obj0_hits,
                    (unsigned)ov, (unsigned)ovt, (unsigned)h->cpu.r[14], (unsigned)steps);
            for (mi = 0u; mi < 4u; mi++) {
                uint32_t mv;
                if (qs_mem_read32(&h->mem, ov + 0x190u + mi * 4u, &mv) == QS_OK)
                    fprintf(stderr, " m0%d=%08x", mi, (unsigned)mv);
            }
            for (mi = 0u; mi < 4u; mi++) {
                uint32_t mv;
                if (qs_mem_read32(&h->mem, ov + 0x1d0u + 12u * 4u + mi * 4u, &mv) == QS_OK)
                    fprintf(stderr, " m1c%d=%08x", mi, (unsigned)mv);
            }
            fprintf(stderr, "\n");
            fflush(stderr);
        }
        if (trace_a66 && pc == 0x00a66aa8u) {
            uint32_t o = h->cpu.r[0], vt = 0u, tgt = 0u;
            (void)qs_mem_read32(&h->mem, o, &vt);
            (void)qs_mem_read32(&h->mem, vt + 80u, &tgt);
            fprintf(stderr, "QSA66 obj=0x%08x vt=0x%08x tgt=0x%08x mode=%u out=0x%08x r3=0x%08x lr=0x%08x step=%u\n",
                    (unsigned)o, (unsigned)vt, (unsigned)tgt, (unsigned)h->cpu.r[1],
                    (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3], (unsigned)h->cpu.r[14], (unsigned)steps);
            fflush(stderr);
        }
        if (trace_a66_zero && pc == 0x00a66aa8u && h->cpu.r[1] == 1u &&
            h->cpu.r[2] >= 0x10000u && h->cpu.r[2] < 0xf0000000u &&
            (h->cpu.r[2] & 3u) == 0u) {
            uint32_t mw[16];
            unsigned mi, mnz = 0u;
            int mok = 1;
            for (mi = 0u; mi < 16u; mi++) {
                if (qs_mem_read32(&h->mem, h->cpu.r[2] + mi * 4u, &mw[mi]) != QS_OK) {
                    mok = 0;
                    break;
                }
                if (mw[mi] != 0u) mnz++;
            }
            if (mok && mnz < 6u) {
                uint32_t ovt = 0u;
                (void)qs_mem_read32(&h->mem, h->cpu.r[0], &ovt);
                fprintf(stderr, "QSA66ZERO obj=0x%08x vt=0x%08x out=0x%08x r3=0x%08x lr=0x%08x step=%u nz=%u",
                        (unsigned)h->cpu.r[0], (unsigned)ovt, (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3],
                        (unsigned)h->cpu.r[14], (unsigned)steps, (unsigned)mnz);
                for (mi = 0u; mi < 16u; mi++) {
                    fprintf(stderr, " %08x", (unsigned)mw[mi]);
                }
                fprintf(stderr, "\n");
                fflush(stderr);
            }
        }
        if (trace_a66 && pc == 0x00b1480cu) {
            uint32_t mw[16];
            unsigned mi;
            int mok = 1;
            fprintf(stderr, "QSB14 obj=0x%08x mode=%u out=0x%08x r3=0x%08x lr=0x%08x step=%u\n",
                    (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1], (unsigned)h->cpu.r[2],
                    (unsigned)h->cpu.r[3], (unsigned)h->cpu.r[14], (unsigned)steps);
            for (mi = 0u; mi < 16u; mi++) {
                if (qs_mem_read32(&h->mem, h->cpu.r[2] + mi * 4u, &mw[mi]) != QS_OK) {
                    mok = 0;
                    break;
                }
            }
            if (mok) {
                fprintf(stderr, "QSB14MAT");
                for (mi = 0u; mi < 16u; mi++) {
                    fprintf(stderr, " %08x", (unsigned)mw[mi]);
                }
                fprintf(stderr, "\n");
            }
            fflush(stderr);
        }
        if (trace_after_pc != 0ul) {
            if (!trace_after_on && (unsigned long)pc == trace_after_pc) {
                trace_after_on = 1;
                fprintf(stderr, "QS_TRACE_AFTER_BEGIN pc=0x%08x lr=0x%08x sp=0x%08x step=%u dispatch=%llu\n",
                        (unsigned)pc, (unsigned)h->cpu.r[14], (unsigned)h->cpu.r[13],
                        (unsigned)steps, (unsigned long long)h->dispatch_steps);
                if (getenv("QS_TRACE_AFTER_DUMP") != NULL) {
                    uint32_t base = h->cpu.r[4], i, w = 0u;
                    for (i = 0u; i < 13u; i++) {
                        fprintf(stderr, " r%u=0x%08x", (unsigned)i,
                                (unsigned)h->cpu.r[i]);
                    }
                    fprintf(stderr, "\n");
                    if (base >= 0x1000u && base < 0xf0000000u &&
                        (base & 3u) == 0u) {
                        fprintf(stderr, "QS_TRACE_AFTER_DUMP r4=0x%08x\n", (unsigned)base);
                        for (i = 0u; i < 40u; i++) {
                            if (qs_mem_read32(&h->mem, base + i * 4u, &w) != QS_OK) w = 0xdeadbeefu;
                            fprintf(stderr, " +%03x=%08x", (unsigned)(i * 4u), (unsigned)w);
                            if ((i % 8u) == 7u) fprintf(stderr, "\n");
                        }
                        {
                            uint32_t p48 = 0u, p56 = 0u;
                            (void)qs_mem_read32(&h->mem, base + 48u, &p48);
                            (void)qs_mem_read32(&h->mem, base + 56u, &p56);
                            fprintf(stderr, "QS_TRACE_AFTER_DUMP p48=0x%08x p56=0x%08x\n", (unsigned)p48, (unsigned)p56);
                            if (p56 >= 0x1000u && p56 < 0xf0000000u && (p56 & 3u) == 0u) {
                                for (i = 0u; i < 16u; i++) {
                                    if (qs_mem_read32(&h->mem, p56 + i * 4u, &w) != QS_OK) w = 0xdeadbeefu;
                                    fprintf(stderr, " p56+%02x=%08x", (unsigned)(i * 4u), (unsigned)w);
                                    if ((i % 8u) == 7u) fprintf(stderr, "\n");
                                }
                            }
                        }
                    }
                    fflush(stderr);
                }
            }
            if (trace_after_on && trace_after_count < trace_after_n) {
                trace_after_count++;
                fprintf(stderr, "QS_TRACE_AFTER n=%lu step=%u pc=0x%08x r15=0x%08x lr=0x%08x sp=0x%08x r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x\n",
                        trace_after_count, (unsigned)steps, (unsigned)pc,
                        (unsigned)h->cpu.r[15], (unsigned)h->cpu.r[14],
                        (unsigned)h->cpu.r[13], (unsigned)h->cpu.r[0],
                        (unsigned)h->cpu.r[1], (unsigned)h->cpu.r[2],
                        (unsigned)h->cpu.r[3]);
                fflush(stderr);
            }
        }
        if (trace_lr != 0ul && ((unsigned long)(h->cpu.r[14] & ~1u) == trace_lr) && trace_lr_hits < 16u) {
            trace_lr_hits++;
            fprintf(stderr, "QS_TRACE_LR lr=0x%08x pc=0x%08x r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x sp=0x%08x step=%u\n",
                    (unsigned)h->cpu.r[14], (unsigned)pc, (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1],
                    (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3], (unsigned)h->cpu.r[13], (unsigned)steps);
        }
        {
            const char *dbl = trace_dbl_env;
            if (dbl != NULL && dbl[0] != '\0' && pc == 0x00bb28f0u &&
                h->cpu.r[0] >= 0x10000u && h->cpu.r[0] < 0xf0000000u &&
                (h->cpu.r[0] & 3u) == 0u) {
                uint32_t lo = 0u, hi = 0u, lo2 = 0u, hi2 = 0u;
                double dx = 0.0, dy = 0.0, minx = atof(dbl);
                if (qs_mem_read32(&h->mem, h->cpu.r[0], &lo) == QS_OK &&
                    qs_mem_read32(&h->mem, h->cpu.r[0] + 4u, &hi) == QS_OK &&
                    qs_mem_read32(&h->mem, h->cpu.r[0] + 8u, &lo2) == QS_OK &&
                    qs_mem_read32(&h->mem, h->cpu.r[0] + 12u, &hi2) == QS_OK) {
                    uint64_t b1 = ((uint64_t)hi << 32) | lo, b2 = ((uint64_t)hi2 << 32) | lo2;
                    memcpy(&dx, &b1, 8); memcpy(&dy, &b2, 8);
                    if (dx >= minx && dx < 1.0e7 && dy > -1.0e7 && dy < 1.0e7)
                        fprintf(stderr, "QS_DBL lr=0x%08x r0=0x%08x x=%.4f y=%.4f step=%u\n",
                                (unsigned)h->cpu.r[14], (unsigned)h->cpu.r[0], dx, dy, (unsigned)steps);
                }
            }
        }
        if (trace_b5f_env != NULL) {
            static uint32_t tb_walk_hits = 0u, tb_ctor_hits = 0u, tb_ap_hits = 0u;
            if ((pc == 0x00b5f4f4u || pc == 0x00b5f608u) && tb_walk_hits < 10u) {
                uint32_t th = h->cpu.r[0], nd = h->cpu.r[1];
                uint32_t vt = 0u, s1 = 0u, s2 = 0u, s3 = 0u, acc = 0u;
                uint32_t d1 = 0u, d2 = 0u, d3 = 0u;
                uint32_t n4 = 0u, n8 = 0u, n12 = 0u, n16 = 0u, n20 = 0u;
                uint32_t p1 = 0u, pt = 0u, lo = 0u, hi = 0u, lo2 = 0u, hi2 = 0u;
                double px = 0.0, py = 0.0;
                tb_walk_hits++;
                (void)qs_mem_read32(&h->mem, th, &vt);
                (void)qs_mem_read32(&h->mem, th + 2956u, &s1);
                (void)qs_mem_read32(&h->mem, th + 2964u, &s2);
                (void)qs_mem_read32(&h->mem, th + 2968u, &s3);
                (void)qs_mem_read32(&h->mem, th + 3092u, &acc);
                (void)qs_mem_read32(&h->mem, th + 128u, &d1);
                (void)qs_mem_read32(&h->mem, th + 136u, &d2);
                (void)qs_mem_read32(&h->mem, th + 140u, &d3);
                (void)qs_mem_read32(&h->mem, nd + 4u, &n4);
                (void)qs_mem_read32(&h->mem, nd + 8u, &n8);
                (void)qs_mem_read32(&h->mem, nd + 12u, &n12);
                (void)qs_mem_read32(&h->mem, nd + 16u, &n16);
                (void)qs_mem_read32(&h->mem, nd + 20u, &n20);
                fprintf(stderr, "QS_B5F pc=%08x this=%08x vt=%08x s1=%08x s2=%08x s3=%08x acc=%08x def=%08x,%08x,%08x node=%08x n=%08x,%08x,%08x,%08x,%08x lr=%08x step=%u\n",
                        (unsigned)pc, (unsigned)th, (unsigned)vt, (unsigned)s1, (unsigned)s2,
                        (unsigned)s3, (unsigned)acc, (unsigned)d1, (unsigned)d2, (unsigned)d3,
                        (unsigned)nd, (unsigned)n4, (unsigned)n8, (unsigned)n12, (unsigned)n16,
                        (unsigned)n20, (unsigned)h->cpu.r[14], (unsigned)steps);
                if (qs_mem_read32(&h->mem, n16, &p1) == QS_OK &&
                    qs_mem_read32(&h->mem, p1 + 12u, &pt) == QS_OK &&
                    qs_mem_read32(&h->mem, pt, &lo) == QS_OK &&
                    qs_mem_read32(&h->mem, pt + 4u, &hi) == QS_OK &&
                    qs_mem_read32(&h->mem, pt + 8u, &lo2) == QS_OK &&
                    qs_mem_read32(&h->mem, pt + 12u, &hi2) == QS_OK) {
                    uint64_t b1 = ((uint64_t)hi << 32) | lo, b2 = ((uint64_t)hi2 << 32) | lo2;
                    memcpy(&px, &b1, 8); memcpy(&py, &b2, 8);
                    fprintf(stderr, "QS_B5F_PT n16=%08x pt=%08x xy=%.4f,%.4f\n", (unsigned)p1,
                            (unsigned)pt, px, py);
                }
                fflush(stderr);
            } else if ((pc == 0x00baa7b8u || pc == 0x00bab6c8u) && tb_ctor_hits < 12u) {
                tb_ctor_hits++;
                fprintf(stderr, "QS_B5F_CTOR pc=%08x r0=%08x r1=%08x r2=%08x r3=%08x lr=%08x step=%u\n",
                        (unsigned)pc, (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1],
                        (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3], (unsigned)h->cpu.r[14],
                        (unsigned)steps);
                fflush(stderr);
            } else if (pc == 0x00bb2624u && tb_ap_hits < 16u) {
                uint32_t a0 = 0u, a1 = 0u, a2 = 0u, a3 = 0u, a4 = 0u, a5 = 0u;
                uint32_t wx = 0u, wy = 0u;
                float fx = 0.0f, fy = 0.0f;
                tb_ap_hits++;
                (void)qs_mem_read32(&h->mem, h->cpu.r[0], &a0);
                (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 4u, &a1);
                (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 8u, &a2);
                (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 12u, &a3);
                (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 16u, &a4);
                (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 20u, &a5);
                (void)qs_mem_read32(&h->mem, h->cpu.r[1], &wx);
                (void)qs_mem_read32(&h->mem, h->cpu.r[1] + 4u, &wy);
                memcpy(&fx, &wx, 4); memcpy(&fy, &wy, 4);
                fprintf(stderr, "QS_B5F_AP this=%08x pt=%08x xy=%.3f,%.3f f=%08x,%08x,%08x,%08x,%08x,%08x lr=%08x step=%u\n",
                        (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1], (double)fx, (double)fy,
                        (unsigned)a0, (unsigned)a1, (unsigned)a2, (unsigned)a3, (unsigned)a4,
                        (unsigned)a5, (unsigned)h->cpu.r[14], (unsigned)steps);
                fflush(stderr);
            }
        }
        {
            const char *ce = trace_cont_env;
            if (ce != NULL && ce[0] != '\0') {
                static uint32_t cont_1668_n = 0u, cont_2338_n = 0u, cont_2c24_n = 0u, cont_dump_n = 0u;
                static uint32_t cont_win_end = 0u, cont_win_n = 0u, cont_win_id = 0u;
                if (cont_win_end != 0u && steps > cont_win_end) { cont_win_end = 0u; }
                if (cont_win_end != 0u && cont_win_n < 6000u &&
                    (pc == 0x00bb24f8u || pc == 0x00bb21bcu || pc == 0x00bb22f4u ||
                     pc == 0x00bb2624u || pc == 0x00bb2c24u || pc == 0x00bb2338u)) {
                    cont_win_n++;
                    if (pc == 0x00bb24f8u) {
                        uint32_t vd = 0u, vc = 0u, vcap = 0u, lo = 0u, hi = 0u;
                        float fx = 0.0f, fy = 0.0f;
                        (void)qs_mem_read32(&h->mem, h->cpu.r[0], &vd);
                        (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 4u, &vc);
                        (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 8u, &vcap);
                        if (h->cpu.r[1] >= 0x10000u && h->cpu.r[1] < 0xf0000000u && (h->cpu.r[1] & 3u) == 0u) {
                            (void)qs_mem_read32(&h->mem, h->cpu.r[1], &lo);
                            (void)qs_mem_read32(&h->mem, h->cpu.r[1] + 4u, &hi);
                        }
                        memcpy(&fx, &lo, 4); memcpy(&fy, &hi, 4);
                        fprintf(stderr, "QS_CW n=%u w=%u pc=bb24f8 lr=%08x vec=%08x data=%08x cnt=%u cap=%u pt=%.3f,%.3f step=%u\n",
                                (unsigned)cont_win_n, (unsigned)cont_win_id, (unsigned)h->cpu.r[14],
                                (unsigned)h->cpu.r[0], (unsigned)vd, (unsigned)vc, (unsigned)vcap,
                                (double)fx, (double)fy, (unsigned)steps);
                    } else if (pc == 0x00bb21bcu) {
                        uint32_t s0 = 0u, s1 = 0u, s2 = 0u, s3 = 0u, s4 = 0u, s5 = 0u;
                        float fr0 = 0.0f, fr1 = 0.0f, fr2 = 0.0f, fst0 = 0.0f, fst1 = 0.0f, fst2 = 0.0f;
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13], &s0);
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 4u, &s1);
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 8u, &s2);
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 12u, &s3);
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 16u, &s4);
                        (void)qs_mem_read32(&h->mem, h->cpu.r[13] + 20u, &s5);
                        memcpy(&fr0, &h->cpu.r[0], 4); memcpy(&fr1, &h->cpu.r[1], 4); memcpy(&fr2, &h->cpu.r[2], 4);
                        memcpy(&fst0, &s0, 4); memcpy(&fst1, &s1, 4); memcpy(&fst2, &s2, 4);
                        fprintf(stderr, "QS_CW n=%u w=%u pc=bb21bc lr=%08x r0=%08x r1=%08x r2=%08x r3=%08x st=%08x,%08x,%08x,%08x,%08x,%08x f_r0=%.3f f_r1=%.3f f_r2=%.3f st_f=%.3f,%.3f,%.3f step=%u\n",
                                (unsigned)cont_win_n, (unsigned)cont_win_id, (unsigned)h->cpu.r[14],
                                (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1], (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3],
                                (unsigned)s0, (unsigned)s1, (unsigned)s2, (unsigned)s3, (unsigned)s4, (unsigned)s5,
                                (double)fr0, (double)fr1, (double)fr2, (double)fst0, (double)fst1, (double)fst2,
                                (unsigned)steps);
                    } else if (pc == 0x00bb22f4u) {
                        uint32_t c32 = 0u, c36 = 0u;
                        (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 32u, &c32);
                        (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 36u, &c36);
                        fprintf(stderr, "QS_CW n=%u w=%u pc=bb22f4 lr=%08x rec=%08x c32=%08x c36=%08x step=%u\n",
                                (unsigned)cont_win_n, (unsigned)cont_win_id, (unsigned)h->cpu.r[14],
                                (unsigned)h->cpu.r[0], (unsigned)c32, (unsigned)c36, (unsigned)steps);
                    } else if (pc == 0x00bb2624u) {
                        uint32_t lo = 0u, hi = 0u; float fx = 0.0f, fy = 0.0f;
                        (void)qs_mem_read32(&h->mem, h->cpu.r[1], &lo);
                        (void)qs_mem_read32(&h->mem, h->cpu.r[1] + 4u, &hi);
                        memcpy(&fx, &lo, 4); memcpy(&fy, &hi, 4);
                        fprintf(stderr, "QS_CW n=%u w=%u pc=bb2624 lr=%08x owner=%08x pt=%08x xy=%.3f,%.3f step=%u\n",
                                (unsigned)cont_win_n, (unsigned)cont_win_id, (unsigned)h->cpu.r[14],
                                (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1], (double)fx, (double)fy, (unsigned)steps);
                    } else {
                        fprintf(stderr, "QS_CW n=%u w=%u pc=%08x lr=%08x r0=%08x r1=%08x r2=%08x r3=%08x step=%u\n",
                                (unsigned)cont_win_n, (unsigned)cont_win_id, (unsigned)pc,
                                (unsigned)h->cpu.r[14], (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1],
                                (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3], (unsigned)steps);
                    }
                }
                if (pc == 0x00bb1668u && cont_1668_n < 20000u) {
                    uint32_t shape = h->cpu.r[1], mem20 = h->cpu.r[0];
                    uint32_t m0 = 0u, m4 = 0u, m8 = 0u, m12 = 0u, m16 = 0u;
                    uint32_t s24 = 0u, s32 = 0u, s48 = 0u, s60 = 0u, s64 = 0u;
                    cont_1668_n++;
                    (void)qs_mem_read32(&h->mem, mem20, &m0);
                    (void)qs_mem_read32(&h->mem, mem20 + 4u, &m4);
                    (void)qs_mem_read32(&h->mem, mem20 + 8u, &m8);
                    (void)qs_mem_read32(&h->mem, mem20 + 12u, &m12);
                    (void)qs_mem_read32(&h->mem, mem20 + 16u, &m16);
                    (void)qs_mem_read32(&h->mem, shape + 24u, &s24);
                    (void)qs_mem_read32(&h->mem, shape + 32u, &s32);
                    (void)qs_mem_read32(&h->mem, shape + 48u, &s48);
                    (void)qs_mem_read32(&h->mem, shape + 60u, &s60);
                    (void)qs_mem_read32(&h->mem, shape + 64u, &s64);
                    fprintf(stderr, "QS_C1668 n=%u mem20=%08x arg2=%08x lr=%08x shape=%08x s24=%u nf=%u ns=%u recs=%08x nr=%u m=%08x,%08x,%08x,%08x,%08x step=%u disp=%llu\n",
                            (unsigned)cont_1668_n, (unsigned)mem20, (unsigned)h->cpu.r[2],
                            (unsigned)h->cpu.r[14], (unsigned)shape, (unsigned)s24,
                            (unsigned)s32, (unsigned)s48, (unsigned)s60, (unsigned)s64,
                            (unsigned)m0, (unsigned)m4, (unsigned)m8, (unsigned)m12,
                            (unsigned)m16, (unsigned)steps,
                            (unsigned long long)h->dispatch_steps);
                    if ((s32 >= 8u || s64 >= 12u) && cont_win_end == 0u) {
                        cont_win_end = steps + 240000u;
                        cont_win_id = cont_1668_n;
                        cont_win_n = 0u;
                        fprintf(stderr, "QS_CWIN n=%u step=%u end=%u\n",
                                (unsigned)cont_win_id, (unsigned)steps, (unsigned)cont_win_end);
                    }
                    if (shape >= 0x10000u && shape < 0xf0000000u && (shape & 3u) == 0u) {
                        uint32_t r;
                        fprintf(stderr, "QS_C1668_SHAPE");
                        for (r = 0u; r < 20u; r++) {
                            uint32_t w = 0u;
                            (void)qs_mem_read32(&h->mem, shape + r * 4u, &w);
                            fprintf(stderr, " %08x", (unsigned)w);
                        }
                        fprintf(stderr, "\n");
                        if (s60 >= 0x10000u && s60 < 0xf0000000u && (s60 & 3u) == 0u) {
                            for (r = 0u; r < s64 && r < 24u; r++) {
                                uint32_t rb = s60 + r * 40u, q;
                                fprintf(stderr, "QS_C1668_REC r=%u base=%08x:", (unsigned)r, (unsigned)rb);
                                for (q = 0u; q < 10u; q++) {
                                    uint32_t w = 0u;
                                    if (qs_mem_read32(&h->mem, rb + q * 4u, &w) != QS_OK) w = 0xdeadu;
                                    fprintf(stderr, " %08x", (unsigned)w);
                                    if (q == 0u && w >= 0x10000u && w < 0xf0000000u && (w & 3u) == 0u) {
                                        uint32_t k, fw[8];
                                        for (k = 0u; k < 8u; k++) { fw[k] = 0xdeadu; (void)qs_mem_read32(&h->mem, w + k * 4u, &fw[k]); }
                                        fprintf(stderr, "[p0:%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x]",
                                                (unsigned)fw[0], (unsigned)fw[1], (unsigned)fw[2], (unsigned)fw[3],
                                                (unsigned)fw[4], (unsigned)fw[5], (unsigned)fw[6], (unsigned)fw[7]);
                                    }
                                }
                                fprintf(stderr, "\n");
                                {
                                    uint32_t pp = 0u, fl;
                                    (void)qs_mem_read32(&h->mem, rb + 20u, &pp);
                                    if (pp >= 0x10000u && pp < 0xf0000000u && (pp & 3u) == 0u) {
                                        fprintf(stderr, "QS_C1668_P r=%u ptr=%08x:", (unsigned)r, (unsigned)pp);
                                        for (fl = 0u; fl < 24u; fl++) {
                                            uint32_t w = 0xdeadu;
                                            (void)qs_mem_read32(&h->mem, pp + fl * 4u, &w);
                                            fprintf(stderr, " %08x", (unsigned)w);
                                        }
                                        fprintf(stderr, "\n");
                                    }
                                }
                            }
                        }
                    }
                } else if (pc == 0x00bb2338u && cont_2338_n < 20000u) {
                    uint32_t list = h->cpu.r[0], mem20 = h->cpu.r[1], owner = h->cpu.r[2];
                    uint32_t b0 = 0u;
                    uint32_t f4 = 0u, f8 = 0u, arr = 0u, nent = 0u;
                    int ok = (list >= 0x10000u && list < 0xf0000000u && (list & 3u) == 0u);
                    cont_2338_n++;
                    if (ok && qs_mem_read8(&h->mem, list, &b0) != QS_OK) ok = 0;
                    if (ok && qs_mem_read32(&h->mem, list + 4u, &f4) != QS_OK) ok = 0;
                    if (ok && qs_mem_read32(&h->mem, list + 8u, &f8) != QS_OK) ok = 0;
                    if (ok && qs_mem_read32(&h->mem, list + 12u, &arr) != QS_OK) ok = 0;
                    if (ok && qs_mem_read32(&h->mem, list + 16u, &nent) != QS_OK) ok = 0;
                    if (!ok || nent > 64u) {
                        fprintf(stderr, "QS_C2338 n=%u INVALID list=%08x b0=%u f4=%08x arr=%08x nent=%u mem20=%08x owner=%08x lr=%08x step=%u\n",
                                (unsigned)cont_2338_n, (unsigned)list, (unsigned)b0,
                                (unsigned)f4, (unsigned)arr, (unsigned)nent,
                                (unsigned)mem20, (unsigned)owner,
                                (unsigned)h->cpu.r[14], (unsigned)steps);
                    } else {
                        uint32_t i, j, tot = 0u;
                        float minx = 1e30f, maxx = -1e30f, miny = 1e30f, maxy = -1e30f;
                        int rangeok = 1;
                        for (i = 0u; i < nent && rangeok; i++) {
                            uint32_t e = arr + 20u * i, ptr = 0u, n = 0u;
                            if (qs_mem_read32(&h->mem, e + 4u, &ptr) != QS_OK ||
                                qs_mem_read32(&h->mem, e + 8u, &n) != QS_OK) { rangeok = 0; break; }
                            if (n > 1024u) { rangeok = 0; break; }
                            if (n == 0u) continue;
                            if (ptr < 0x10000u || ptr > 0xf0000000u || (ptr & 3u) != 0u) { rangeok = 0; break; }
                            for (j = 0u; j < n; j++) {
                                uint32_t wx = 0u, wy = 0u;
                                float fx, fy;
                                if (qs_mem_read32(&h->mem, ptr + j * 8u, &wx) != QS_OK ||
                                    qs_mem_read32(&h->mem, ptr + j * 8u + 4u, &wy) != QS_OK) { rangeok = 0; break; }
                                memcpy(&fx, &wx, 4); memcpy(&fy, &wy, 4);
                                if (!(fx > -1.0e6f && fx < 1.0e6f && fy > -1.0e6f && fy < 1.0e6f)) { rangeok = 0; break; }
                                if (fx < minx) minx = fx;
                                if (fx > maxx) maxx = fx;
                                if (fy < miny) miny = fy;
                                if (fy > maxy) maxy = fy;
                                tot++;
                            }
                        }
                        if (!rangeok) {
                            fprintf(stderr, "QS_C2338 n=%u BADRANGE list=%08x b0=%u arr=%08x nent=%u mem20=%08x owner=%08x lr=%08x step=%u\n",
                                    (unsigned)cont_2338_n, (unsigned)list, (unsigned)b0,
                                    (unsigned)arr, (unsigned)nent, (unsigned)mem20,
                                    (unsigned)owner, (unsigned)h->cpu.r[14], (unsigned)steps);
                        } else {
                            int detail = (tot >= 12u && (maxx - minx) >= 3000.0f) || (maxx - minx) >= 8000.0f || (maxy - miny) >= 5000.0f;
                            {
                                uint32_t so24 = 0u, so60 = 0u;
                                uint32_t so52 = 0u, so55 = 0u;
                                (void)qs_mem_read32(&h->mem, owner + 24u, &so24);
                                (void)qs_mem_read32(&h->mem, owner + 60u, &so60);
                                (void)qs_mem_read8(&h->mem, owner + 52u, &so52);
                                (void)qs_mem_read8(&h->mem, owner + 55u, &so55);
                                fprintf(stderr, "QS_C2338 n=%u list=%08x b0=%u f4=%08x arr=%08x nent=%u tot=%u bbox=%.1f..%.1f,%.1f..%.1f mem20=%08x owner=%08x o24=%u o52=%u o55=%u o60=%08x lr=%08x step=%u\n",
                                        (unsigned)cont_2338_n, (unsigned)list, (unsigned)b0,
                                        (unsigned)f4, (unsigned)arr, (unsigned)nent, (unsigned)tot,
                                        (double)minx, (double)maxx, (double)miny, (double)maxy,
                                        (unsigned)mem20, (unsigned)owner,
                                        (unsigned)so24, (unsigned)so52, (unsigned)so55,
                                        (unsigned)so60, (unsigned)h->cpu.r[14], (unsigned)steps);
                            }
                            if (detail && cont_dump_n < 40u) {
                                uint32_t o24 = 0u, o60 = 0u, o23 = 0u;
                                uint32_t o52 = 0u, o55 = 0u;
                                cont_dump_n++;
                                (void)qs_mem_read32(&h->mem, owner + 24u, &o24);
                                (void)qs_mem_read32(&h->mem, owner + 60u, &o60);
                                (void)qs_mem_read32(&h->mem, owner, &o23);
                                (void)qs_mem_read8(&h->mem, owner + 52u, &o52);
                                (void)qs_mem_read8(&h->mem, owner + 55u, &o55);
                                fprintf(stderr, "QS_CDUMP n=%u owner=%08x o0=%08x o24=%u o52=%u o55=%u o60=%08x listb0=%u lf4=%08x nent=%u\n",
                                        (unsigned)cont_dump_n, (unsigned)owner, (unsigned)o23,
                                        (unsigned)o24, (unsigned)o52, (unsigned)o55, (unsigned)o60,
                                        (unsigned)b0, (unsigned)f4, (unsigned)nent);
                                for (i = 0u; i < nent; i++) {
                                    uint32_t e = arr + 20u * i, ptr = 0u, n = 0u;
                                    uint32_t fl = 0u;
                                    (void)qs_mem_read8(&h->mem, e, &fl);
                                    (void)qs_mem_read32(&h->mem, e + 4u, &ptr);
                                    (void)qs_mem_read32(&h->mem, e + 8u, &n);
                                    fprintf(stderr, "QS_CENT i=%u e=%08x flag=%u ptr=%08x n=%u pts=",
                                            (unsigned)i, (unsigned)e, (unsigned)fl,
                                            (unsigned)ptr, (unsigned)n);
                                    for (j = 0u; j < n && j < 1200u; j++) {
                                        uint32_t wx = 0u, wy = 0u;
                                        float fx = 0.0f, fy = 0.0f;
                                        (void)qs_mem_read32(&h->mem, ptr + j * 8u, &wx);
                                        (void)qs_mem_read32(&h->mem, ptr + j * 8u + 4u, &wy);
                                        memcpy(&fx, &wx, 4); memcpy(&fy, &wy, 4);
                                        fprintf(stderr, "%s%.1f,%.1f", j ? ";" : "", (double)fx, (double)fy);
                                    }
                                    fprintf(stderr, "\n");
                                }
                            }
                        }
                    }
                } else if (pc == 0x00bb2c24u && cont_2c24_n < 40000u) {
                    uint32_t owner = h->cpu.r[0], mem20 = h->cpu.r[1], pts = h->cpu.r[2];
                    uint32_t o24 = 0u, o60 = 0u, p0 = 0u, p4 = 0u, p8 = 0u;
                    uint32_t o52 = 0u, o55 = 0u;
                    cont_2c24_n++;
                    (void)qs_mem_read32(&h->mem, owner + 24u, &o24);
                    (void)qs_mem_read32(&h->mem, owner + 60u, &o60);
                    (void)qs_mem_read8(&h->mem, owner + 52u, &o52);
                    (void)qs_mem_read8(&h->mem, owner + 55u, &o55);
                    (void)qs_mem_read32(&h->mem, pts, &p0);
                    (void)qs_mem_read32(&h->mem, pts + 4u, &p4);
                    (void)qs_mem_read32(&h->mem, pts + 8u, &p8);
                    fprintf(stderr, "QS_C2C24 n=%u owner=%08x o24=%u o52=%u o55=%u o60=%08x mem20=%08x pts=%08x p=%08x,%08x,%08x lr=%08x step=%u\n",
                            (unsigned)cont_2c24_n, (unsigned)owner, (unsigned)o24,
                            (unsigned)o52, (unsigned)o55, (unsigned)o60,
                            (unsigned)mem20, (unsigned)pts, (unsigned)p0, (unsigned)p4,
                            (unsigned)p8, (unsigned)h->cpu.r[14], (unsigned)steps);
                }
            }
        }
        if (getenv("QS_RGATE") != NULL && pc == 0x000287a0u) {
            static unsigned long rgate_n = 0ul;
            if (rgate_n < 220ul) {
                uint32_t eng = h->cpu.r[0], evt = 0u, r4 = 0u, r4vt = 0u;
                uint32_t b24 = 0u, B = 0u, r6b = 0u;
                uint32_t g150 = 0u, gvt = 0u, fn1c8 = 0u, fn2c0 = 0u, fn134 = 0u, fn13c = 0u;
                uint32_t p14 = 0u, a6 = 0u, a8 = 0u;
                uint32_t fl[12];
                uint32_t flb[14];
                unsigned qi;
                rgate_n++;
                (void)qs_mem_read32(&h->mem, eng, &evt);
                (void)qs_mem_read32(&h->mem, eng + 0xcu, &r4);
                if (r4 != 0u) {
                    (void)qs_mem_read32(&h->mem, r4, &r4vt);
                    (void)qs_mem_read32(&h->mem, r4 + 0x24u, &b24);
                    B = b24 + 0xcu;
                    r6b = b24 + 0x3a8u;
                }
                {
                    static const uint32_t offs[14] = {0x170u, 0x1b4u, 0x1acu, 0x1b8u, 0x128u, 0x1b0u, 0x134u, 0x120u, 0x5cu, 0x58u, 0x60u, 0x1c8u, 0x1ccu, 0x1d0u};
                    for (qi = 0u; qi < 14u; qi++) {
                        flb[qi] = 0u;
                        if (r6b != 0u) (void)qs_mem_read16(&h->mem, r6b + offs[qi], &flb[qi]);
                        if (qi < 12u) {
                            fl[qi] = 0u;
                            if (B != 0u) (void)qs_mem_read16(&h->mem, B + offs[qi], &fl[qi]);
                        }
                    }
                }
                if (B != 0u) {
                    (void)qs_mem_read32(&h->mem, B + 0x14u, &p14);
                    if (p14 != 0u) {
                        (void)qs_mem_read16(&h->mem, p14 + 6u, &a6);
                        (void)qs_mem_read16(&h->mem, p14 + 8u, &a8);
                    }
                }
                (void)qs_mem_read32(&h->mem, 0x00eec91cu, &g150);
                if (g150 != 0u) {
                    (void)qs_mem_read32(&h->mem, g150, &gvt);
                    if (gvt != 0u) {
                        (void)qs_mem_read32(&h->mem, gvt + 0x1c8u, &fn1c8);
                        (void)qs_mem_read32(&h->mem, gvt + 0x2c0u, &fn2c0);
                        (void)qs_mem_read32(&h->mem, gvt + 0x134u, &fn134);
                        (void)qs_mem_read32(&h->mem, gvt + 0x13cu, &fn13c);
                    }
                }
                fprintf(stderr, "QS_RGATE f=%lu eng=%08x evt=%08x r4=%08x r4vt=%08x b24=%08x B=%08x r6b=%08x Bflags=%04x,%04x,%04x,%04x,%04x,%04x,%04x,%04x,%04x,%04x,%04x,%04x R6flags58=%04x,60=%04x,170=%04x,1b4=%04x,1ac=%04x,1b8=%04x,128=%04x,1b0=%04x,134=%04x,120=%04x,5c=%04x,1c8=%04x,1cc=%04x,1d0=%04x g150=%08x gvt=%08x fn1c8=%08x fn2c0=%08x fn134=%08x fn13c=%08x p14=%08x a6=%04x a8=%04x\n",
                        (unsigned long)g_host_frame_index, (unsigned)eng, (unsigned)evt,
                        (unsigned)r4, (unsigned)r4vt, (unsigned)b24, (unsigned)B, (unsigned)r6b,
                        (unsigned)fl[0], (unsigned)fl[1], (unsigned)fl[2], (unsigned)fl[3],
                        (unsigned)fl[4], (unsigned)fl[5], (unsigned)fl[6], (unsigned)fl[7],
                        (unsigned)fl[8], (unsigned)fl[9], (unsigned)fl[10], (unsigned)fl[11],
                        (unsigned)flb[9], (unsigned)flb[10], (unsigned)flb[0], (unsigned)flb[1],
                        (unsigned)flb[2], (unsigned)flb[3], (unsigned)flb[4], (unsigned)flb[5],
                        (unsigned)flb[6], (unsigned)flb[7], (unsigned)flb[8], (unsigned)flb[11],
                        (unsigned)flb[12], (unsigned)flb[13], (unsigned)g150, (unsigned)gvt,
                        (unsigned)fn1c8, (unsigned)fn2c0, (unsigned)fn134, (unsigned)fn13c,
                        (unsigned)p14, (unsigned)a6, (unsigned)a8);
                fflush(stderr);
            }
        }
        if (trace_match &&
            (trace_pc_from == 0ul || g_host_frame_index >= trace_pc_from) &&
            (trace_pc_to == 0ul || g_host_frame_index <= trace_pc_to) &&
            (trace_r0 == 0ul || (unsigned long)h->cpu.r[0] == trace_r0) &&
            (unsigned long)trace_pc_hits < trace_hits_max) {
            trace_pc_hits++;
            fprintf(stderr, "QS_TRACE_PC pc=0x%08x lr=0x%08x sp=0x%08x r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x step=%u\n",
                    (unsigned)pc, (unsigned)h->cpu.r[14], (unsigned)h->cpu.r[13],
                    (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1],
                    (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3], (unsigned)steps);
            if (getenv("QS_TRACE_REGS") != NULL) {
                fprintf(stderr, "QS_TREG r4=%08x r5=%08x r6=%08x r7=%08x r8=%08x r9=%08x r10=%08x r11=%08x r12=%08x\n",
                        (unsigned)h->cpu.r[4], (unsigned)h->cpu.r[5],
                        (unsigned)h->cpu.r[6], (unsigned)h->cpu.r[7],
                        (unsigned)h->cpu.r[8], (unsigned)h->cpu.r[9],
                        (unsigned)h->cpu.r[10], (unsigned)h->cpu.r[11],
                        (unsigned)h->cpu.r[12]);
            }
            if (getenv("QS_TRACE_R0DUMP") != NULL &&
                h->cpu.r[0] >= 0x10000u && h->cpu.r[0] < 0xf0000000u &&
                (h->cpu.r[0] & 3u) == 0u) {
                uint32_t di;
                fprintf(stderr, "QS_TR0");
                for (di = 0u; di < 24u; di++) {
                    uint32_t dv = 0u;
                    if (qs_mem_read32(&h->mem, h->cpu.r[0] + di * 4u, &dv) != QS_OK) dv = 0xdeadbeefu;
                    fprintf(stderr, " %08x", (unsigned)dv);
                }
                fprintf(stderr, "\n");
            }
            if (getenv("QS_TRACE_VEC") != NULL) {
                uint32_t f0 = 0u, vd = 0u, vc = 0u, vcap = 0u, f16 = 0u;
                uint32_t r0w[3] = {0u, 0u, 0u}, r1w[3] = {0u, 0u, 0u};
                {
                    int wi;
                    for (wi = 0; wi < 3; wi++) {
                        (void)qs_mem_read32(&h->mem, h->cpu.r[0] + (uint32_t)wi * 4u, &r0w[wi]);
                        (void)qs_mem_read32(&h->mem, h->cpu.r[1] + (uint32_t)wi * 4u, &r1w[wi]);
                    }
                    fprintf(stderr, "QS_TRAW r0=%08x,%08x,%08x r1=%08x,%08x,%08x r2=%08x,%08x,%08x\n",
                            (unsigned)r0w[0], (unsigned)r0w[1], (unsigned)r0w[2],
                            (unsigned)r1w[0], (unsigned)r1w[1], (unsigned)r1w[2],
                            (unsigned)0u, (unsigned)0u, (unsigned)0u);
                }
                uint32_t a0b = 0u, a0arr = 0u, a0cnt = 0u;
                (void)qs_mem_read32(&h->mem, h->cpu.r[1], &f0);
                (void)qs_mem_read32(&h->mem, h->cpu.r[1] + 4u, &vd);
                (void)qs_mem_read32(&h->mem, h->cpu.r[1] + 8u, &vc);
                (void)qs_mem_read32(&h->mem, h->cpu.r[1] + 12u, &vcap);
                (void)qs_mem_read32(&h->mem, h->cpu.r[1] + 16u, &f16);
                (void)qs_mem_read8(&h->mem, h->cpu.r[0], &a0b);
                (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 12u, &a0arr);
                (void)qs_mem_read32(&h->mem, h->cpu.r[0] + 16u, &a0cnt);
                fprintf(stderr, "QS_TVEC f0=%08x data=%08x cnt=%u cap=%u f16=%08x a0b=%u a0arr=%08x a0cnt=%u pts:",
                        (unsigned)f0, (unsigned)vd, (unsigned)vc, (unsigned)vcap, (unsigned)f16,
                        (unsigned)a0b, (unsigned)a0arr, (unsigned)a0cnt);
                if (vd >= 0x10000u && vd < 0xf0000000u && (vd & 3u) == 0u) {
                    uint32_t pi;
                    for (pi = 0u; pi < 8u && pi < vc; pi++) {
                        uint32_t wx = 0u, wy = 0u;
                        float fx = 0.0f, fy = 0.0f;
                        if (qs_mem_read32(&h->mem, vd + pi * 8u, &wx) != QS_OK) break;
                        if (qs_mem_read32(&h->mem, vd + pi * 8u + 4u, &wy) != QS_OK) break;
                        memcpy(&fx, &wx, 4);
                        memcpy(&fy, &wy, 4);
                        fprintf(stderr, " (%g,%g)", (double)fx, (double)fy);
                    }
                }
                fprintf(stderr, "\n");
                if (a0arr >= 0x10000u && a0arr < 0xf0000000u && (a0arr & 3u) == 0u) {
                    uint32_t ei;
                    for (ei = 0u; ei < 4u && ei < a0cnt; ei++) {
                        uint32_t e = a0arr + ei * 20u, ef0 = 0u, ed = 0u, ec = 0u, ecap = 0u, ef16 = 0u;
                        (void)qs_mem_read32(&h->mem, e, &ef0);
                        (void)qs_mem_read32(&h->mem, e + 4u, &ed);
                        (void)qs_mem_read32(&h->mem, e + 8u, &ec);
                        (void)qs_mem_read32(&h->mem, e + 12u, &ecap);
                        (void)qs_mem_read32(&h->mem, e + 16u, &ef16);
                        fprintf(stderr, "QS_TENTRY i=%u at=%08x f0=%08x data=%08x cnt=%u cap=%u f16=%08x\n",
                                (unsigned)ei, (unsigned)e, (unsigned)ef0, (unsigned)ed, (unsigned)ec,
                                (unsigned)ecap, (unsigned)ef16);
                    }
                }
            }
            {
                uint32_t mp = h->cpu.r[2];
                if (mp >= 0x10000u && mp < 0xf0000000u && (mp & 3u) == 0u) {
                    uint32_t mi;
                    fprintf(stderr, "QS_TRACE_M2");
                    for (mi = 0u; mi < 16u; mi++) {
                        uint32_t mv = 0u;
                        if (qs_mem_read32(&h->mem, mp + mi * 4u, &mv) != QS_OK) mv = 0xdeadbeefu;
                        fprintf(stderr, " %08x", (unsigned)mv);
                    }
                    fprintf(stderr, "\n");
                }
            }
            if (h->cpu.r[1] >= 0x10000u && h->cpu.r[1] < 0xf0000000u && (h->cpu.r[1] & 3u) == 0u) {
                uint32_t fi;
                fprintf(stderr, "QS_TRACE_F1");
                for (fi = 0u; fi < 6u; fi++) {
                    uint32_t fv = 0u;
                    if (qs_mem_read32(&h->mem, h->cpu.r[1] + fi * 4u, &fv) != QS_OK) fv = 0xdeadbeefu;
                    fprintf(stderr, " %08x", (unsigned)fv);
                }
                fprintf(stderr, "\n");
            }
            if (h->cpu.r[3] >= 0x10000u && h->cpu.r[3] < 0xf0000000u && (h->cpu.r[3] & 3u) == 0u) {
                uint32_t fi;
                fprintf(stderr, "QS_TRACE_F3");
                for (fi = 0u; fi < 4u; fi++) {
                    uint32_t fv = 0u;
                    if (qs_mem_read32(&h->mem, h->cpu.r[3] + fi * 4u, &fv) != QS_OK) fv = 0xdeadbeefu;
                    fprintf(stderr, " %08x", (unsigned)fv);
                }
                fprintf(stderr, "\n");
            }
            if (getenv("QS_TRACE_CTX") != NULL && pc == 0x00b7a498u &&
                h->cpu.r[1] >= 0x10000u && h->cpu.r[1] < 0xf0000000u) {
                uint32_t ctx_cal = 1u;
                static unsigned trace_ctx_n;
                (void)qs_mem_read8(&h->mem, h->cpu.r[1], &ctx_cal);
                if (ctx_cal == 0u) {
                unsigned ctx_lo = 0u, ctx_hi = 12u;
                const char *ce;
                ce = getenv("QS_CTX_FROM");
                if (ce != NULL) ctx_lo = (unsigned)strtoul(ce, NULL, 0);
                ce = getenv("QS_CTX_TO");
                if (ce != NULL) ctx_hi = (unsigned)strtoul(ce, NULL, 0);
                if (trace_ctx_n + 1u >= ctx_lo && trace_ctx_n + 1u <= ctx_hi) {
                    uint32_t sp = h->cpu.r[13], ctx = 0u, off = 0u, code = 0u;
                    uint32_t ai, nm;
                    char nbuf[64];
                    (void)qs_mem_read32(&h->mem, sp + 0xccu, &ctx);
                    (void)qs_mem_read32(&h->mem, sp + 0xc8u, &off);
                    if (ctx >= 0x10000u && ctx < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, ctx + 0x54u, &code);
                    }
                    fprintf(stderr, "QS_CTX n=%u lr=%08x sp=%08x ctx=%08x off=%u code=%08x",
                            trace_ctx_n + 1u, (unsigned)h->cpu.r[14], (unsigned)sp, (unsigned)ctx,
                            (unsigned)off, (unsigned)code);
                    for (ai = 0u; ai < 3u; ai++) {
                        nbuf[0] = '\0';
                        nm = 0u;
                        (void)qs_mem_read32(&h->mem, sp + ai * 4u, &nm);
                        if (nm >= 0x10000u && nm < 0xf0000000u) {
                            unsigned nc;
                            for (nc = 0u; nc < sizeof nbuf - 1u; nc++) {
                                uint32_t b = 0u;
                                if (qs_mem_read8(&h->mem, nm + nc, &b) != QS_OK ||
                                    b == 0u || b < 0x20u || b > 0x7eu) {
                                    break;
                                }
                                nbuf[nc] = (char)b;
                            }
                            nbuf[nc] = '\0';
                        }
                        fprintf(stderr, " arg%u=%08x \"%s\"", ai, (unsigned)nm, nbuf);
                    }
                    fprintf(stderr, "\n");
                    if (ctx >= 0x10000u && ctx < 0xf0000000u) {
                        fprintf(stderr, "QS_CTXW");
                        for (ai = 0u; ai < 24u; ai++) {
                            uint32_t wv = 0u;
                            if (qs_mem_read32(&h->mem, ctx + ai * 4u, &wv) != QS_OK) {
                                wv = 0xdeadbeefu;
                            }
                            fprintf(stderr, " %08x", (unsigned)wv);
                        }
                        fprintf(stderr, "\n");
                    }
                    if (code >= 0x10000u && code < 0xf0000000u) {
                        uint32_t base = off > 96u ? code + off - 96u : code;
                        uint32_t span = off > 96u ? 160u : 176u;
                        fprintf(stderr, "QS_CTXB base=%08x off=%u",
                                (unsigned)base, (unsigned)off);
                        for (ai = 0u; ai < span; ai++) {
                            uint32_t b = 0u;
                            if (qs_mem_read8(&h->mem, base + ai, &b) != QS_OK) {
                                b = 0xeeu;
                            }
                            fprintf(stderr, " %02x", (unsigned)b);
                        }
                        fprintf(stderr, "\n");
                    }
                    fflush(stderr);
                }
                trace_ctx_n++;
                }
            }
            if (getenv("QS_TRACE_CHAIN") != NULL) {
                uint32_t co = h->cpu.r[0];
                int cl;
                for (cl = 0; cl < 8; cl++) {
                    uint32_t cv = 0u, cp = 0u, cm[6];
                    int ci;
                    if (co < 0x10000u || co >= 0xf0000000u || (co & 3u) != 0u) break;
                    if (qs_mem_read32(&h->mem, co, &cv) != QS_OK) cv = 0xdeadbeefu;
                    if (qs_mem_read32(&h->mem, co + 56u, &cp) != QS_OK) cp = 0xdeadbeefu;
                    for (ci = 0; ci < 6; ci++) {
                        if (qs_mem_read32(&h->mem, co + 112u + (uint32_t)ci * 4u, &cm[ci]) != QS_OK) cm[ci] = 0xdeadbeefu;
                    }
                    fprintf(stderr, "QS_CHAIN lvl=%d obj=0x%08x vt=0x%08x parent=0x%08x m=%08x,%08x,%08x,%08x,%08x,%08x\n",
                            cl, (unsigned)co, (unsigned)cv, (unsigned)cp,
                            (unsigned)cm[0], (unsigned)cm[1], (unsigned)cm[2],
                            (unsigned)cm[3], (unsigned)cm[4], (unsigned)cm[5]);
                    if (cp == 0u || cp == 0xdeadbeefu) break;
                    co = cp;
                }
                {
                    uint32_t gp = 0u, gm[6];
                    int ci;
                    if (qs_mem_read32(&h->mem, 0xe3e4b8u, &gp) == QS_OK && gp >= 0x10000u && gp < 0xf0000000u) {
                        for (ci = 0; ci < 6; ci++) {
                            if (qs_mem_read32(&h->mem, gp + (uint32_t)ci * 4u, &gm[ci]) != QS_OK) gm[ci] = 0xdeadbeefu;
                        }
                        fprintf(stderr, "QS_CHAIN_DEFAULT ptr=0x%08x m=%08x,%08x,%08x,%08x,%08x,%08x\n",
                                (unsigned)gp, (unsigned)gm[0], (unsigned)gm[1], (unsigned)gm[2],
                                (unsigned)gm[3], (unsigned)gm[4], (unsigned)gm[5]);
                    }
                }
            }
            fflush(stderr);
        }
        qs_diag_cpu = &h->cpu;
        qs_diag_pc = pc;
        qs_diag_sp = h->cpu.r[13];
        host_ring_pc[host_ring_n & (HOST_RING_CAP - 1u)] = pc;
        host_ring_lr[host_ring_n & (HOST_RING_CAP - 1u)] = h->cpu.r[14];
        host_ring_sp[host_ring_n & (HOST_RING_CAP - 1u)] = h->cpu.r[13];
        host_ring_r[host_ring_n & (HOST_RING_CAP - 1u)][0] = h->cpu.r[0];
        host_ring_r[host_ring_n & (HOST_RING_CAP - 1u)][1] = h->cpu.r[1];
        host_ring_r[host_ring_n & (HOST_RING_CAP - 1u)][2] = h->cpu.r[2];
        host_ring_r[host_ring_n & (HOST_RING_CAP - 1u)][3] = h->cpu.r[3];
        host_ring_n++;
        host_watch_tick(pc);
        if (g_prof_active) {
            prof_hit(g_prof_pc, g_prof_pc_cnt, &g_prof_pc_n, QS_PROF_PC_CAP, pc);
            prof_hit(g_prof_lr, g_prof_lr_cnt, &g_prof_lr_n, QS_PROF_LR_CAP,
                     h->cpu.r[14]);
        }
        if (trace != NULL && trace[0] != '\0' &&
            (unsigned long)steps >= trace_min &&
            (trace_max == 0ul || (unsigned long)steps <= trace_max)) {
            fprintf(stderr, "QS_DISPATCH stage=%s step=%u init=%u pc=0x%08x lr=0x%08x\n",
                    h->stage != NULL ? h->stage : "?", (unsigned)steps,
                    (unsigned)h->initializer_index, (unsigned)pc,
                    (unsigned)h->cpu.r[14]);
            fflush(stderr);
        }
        if (pc == 0u) {
            h->returned = 1;
            break;
        }
        {
            static int tltr_init = 0;
            static const char *tltr_env = NULL;
            if (!tltr_init) {
                tltr_init = 1;
                tltr_env = getenv("QS_TL_TRACE");
            }
            if (tltr_env != NULL && tltr_env[0] != '\0') {
                if (pc == 0x7f7c8u || pc == 0x8899cu || pc == 0xb26214u ||
                    pc == 0xb2606cu || pc == 0xb25f38u || pc == 0x411cacu ||
                    pc == 0xb21d80u || pc == 0xb21b84u || pc == 0xb21cbcu ||
                    pc == 0xb21de0u) {
                    uint32_t tw[8];
                    unsigned twi;
                    uint32_t tp = h->cpu.r[2];
                    char tbuf[33];
                    unsigned tbi;
                    for (twi = 0u; twi < 8u; twi++) tw[0] = 0u;
                    for (twi = 0u; twi < 6u; twi++) tw[twi] = 0u;
                    if (tp >= 0x1000u && tp < 0xf0000000u) {
                        for (twi = 0u; twi < 6u; twi++) {
                            (void)qs_mem_read32(&h->mem, tp + twi * 4u, &tw[twi]);
                        }
                    }
                    tbuf[0] = '\0';
                    if (pc == 0x8899cu && tp >= 0x1000u && tp < 0xf0000000u) {
                        for (tbi = 0u; tbi < 32u; tbi++) {
                            uint32_t tb = 0u;
                            if (qs_mem_read8(&h->mem, tp + tbi, &tb) != QS_OK ||
                                tb == 0u || tb < 0x20u || tb > 0x7eu) break;
                            tbuf[tbi] = (char)tb;
                            tbuf[tbi + 1u] = '\0';
                        }
                    }
                    fprintf(stderr, "QS_TLTR f=%lu pc=%08x r0=%08x r1=%08x r2=%08x r3=%08x lr=%08x sp=%08x w=%08x,%08x,%08x,%08x,%08x,%08x key=%s\n",
                            g_host_frame_index, (unsigned)pc,
                            (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1],
                            (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3],
                            (unsigned)h->cpu.r[14], (unsigned)h->cpu.r[13],
                            (unsigned)tw[0], (unsigned)tw[1], (unsigned)tw[2],
                            (unsigned)tw[3], (unsigned)tw[4], (unsigned)tw[5], tbuf);
                    fflush(stderr);
                }
                if (pc == 0x8899cu) {
                    static unsigned long tltr889 = 0ul;
                    if (tltr889 < 400ul) tltr889++;
                }
            }
        }
        {
            const QsHostStubCache *cached = host_find_stub(h, pc);
        if (cached != NULL || host_is_stub(h, pc)) {
            uint32_t lr;
            const char *_sym = cached != NULL
                                   ? cached->symbol
                                   : qs_find_stub_symbol(&h->image, pc);
            if (_sym != NULL) {
                if (gdraw_on && strncmp(_sym, "_glDraw", 7u) == 0) {
                    g_frame_has_glsum = 1;
                    g_glsum_draws++;
                    if (strcmp(_sym, "_glDrawElements") == 0) g_glsum_elements++;
                    else g_glsum_arrays++;
                    {
                        uint32_t fbi = h->gles.bound_framebuffer;
                        if (fbi < 12u) g_glsum_fb[fbi]++;
                        else g_glsum_fb[11]++;
                    }
                }
                if (gdraw_on &&
                    strncmp(_sym, "_glDraw", 7u) == 0 &&
                    g_host_frame_index >= 108ul &&
                    g_host_frame_index <= 140ul) {
                    fprintf(stderr,
                            "QS_GDRAW f=%lu sym=%s r0=%08x r1=%u r2=0x%x "
                            "r3=0x%08x lr=%08x prog=%u fb=%u\n",
                            g_host_frame_index, _sym, (unsigned)h->cpu.r[0],
                            (unsigned)h->cpu.r[1], (unsigned)h->cpu.r[2],
                            (unsigned)h->cpu.r[3], (unsigned)h->cpu.r[14],
                            (unsigned)h->gles.current_program,
                            (unsigned)h->gles.bound_framebuffer);
                    fflush(stderr);
                }
                if (!g_watch_active && ring_watch_on &&
                    strcmp(_sym, "_glDrawElements") == 0 &&
                    h->cpu.r[1] >= 1000u && g_host_frame_index >= 110ul &&
                    g_host_frame_index <= 114ul) {
                    host_watch_init();
                }
            }
            if (trace_sample && _sym != NULL) {
                static const char *_sn[32]; static uint32_t _sc[32]; static int _nn;
                int _k; for (_k = 0; _k < _nn; _k++) if (strcmp(_sn[_k], _sym) == 0) break;
                if (_k == _nn && _nn < 32) { _sn[_nn] = _sym; _sc[_nn] = 0u; _nn++; }
                if (_k < 32) { _sc[_k]++; if ((_sc[_k] % 20000u) == 0u) {
                    fprintf(stderr, "QS_IMPORT_COUNT %s=%u step=%u\n", _sym, (unsigned)_sc[_k], (unsigned)h->dispatch_steps); fflush(stderr); } }
            }
            if (g_prof_active) {
                prof_hit_import(_sym != NULL ? _sym
                                             : (cached != NULL ? cached->symbol : "?"));
            }
            if (cached != NULL && cached->import_idx >= 0) {
                st = qs_import_call_index(&h->imports, &h->mem, &h->cpu,
                                          cached->import_idx, cached->symbol, pc,
                                          pc);
            } else if (cached != NULL && cached->export_va != 0u) {
                h->cpu.r[15] = cached->export_va & ~1u;
                h->stub_calls++;
                h->redirects++;
                steps++;
                continue;
            } else {
                st = qs_stub_call(&h->image, &h->imports, &h->mem, &h->cpu,
                                  pc, pc);
            }
            h->stub_calls++;
            if (st == QS_REDIRECT) {
                h->redirects++;
                steps++;
                continue;
            }
            if (st == QS_BLOCKED) {
                h->cpu.r[15] = pc;
                if (steps_out != NULL) {
                    *steps_out = steps;
                }
                return QS_BLOCKED;
            }
            if (st == QS_YIELD) {
                lr = h->cpu.r[14] & ~1u;
                h->cpu.r[15] = lr;
                if (steps_out != NULL) {
                    *steps_out = steps;
                }
                return QS_YIELD;
            }
            if (st != QS_OK) {
                const char *sym = _sym != NULL
                                      ? _sym
                                      : qs_find_stub_symbol(&h->image, pc);
                host_error(h, "import call failed at pc", pc);
                if (trace_imports) {
                    fprintf(stderr,
                            "QS_HOST_IMPORT_FAIL pc=0x%08x sym=%s st=%d "
                            "r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x "
                            "sp=0x%08x lr=0x%08x cxx_error=%s\n",
                            (unsigned)pc, sym != NULL ? sym : "?", st,
                            (unsigned)h->cpu.r[0], (unsigned)h->cpu.r[1],
                            (unsigned)h->cpu.r[2], (unsigned)h->cpu.r[3],
                            (unsigned)h->cpu.r[13], (unsigned)h->cpu.r[14],
                            h->cxx.error);
                    fflush(stderr);
                }
                if (steps_out != NULL) {
                    *steps_out = steps;
                }
                return st;
            }
            lr = h->cpu.r[14] & ~1u;
            h->cpu.r[15] = lr;
            steps++;
            continue;
        }
        }
        st = qs_dispatch_call(&h->dispatch, &h->cpu, pc);
        if (st == QS_REDIRECT) {
            h->redirects++;
            steps++;
            continue;
        }
        if (st == QS_ERR_NOT_FOUND) {
            if (getenv("QS_TRACE_RING") != NULL) {
                fprintf(stderr, "QS_DISPATCH_RING_NOT_FOUND pc=0x%08x\n", (unsigned)pc);
                host_dump_dispatch_ring("QS_RING");
            }
            host_error(h, "no lifted function for pc", pc);
            if (steps_out != NULL) {
                *steps_out = steps;
            }
            return QS_ERR_NOT_FOUND;
        }
        if (st != QS_OK) {
            host_error(h, "dispatch failed at pc", pc);
            if (steps_out != NULL) {
                *steps_out = steps;
            }
            return st;
        }
        steps++;
        h->dispatch_steps++;
        if ((h->dispatch_steps % 250000u) == 0u && trace_sample) {
            fprintf(stderr, "QS_SAMPLE n=%u pc=0x%08x next=0x%08x lr=0x%08x sp=0x%08x\n",
                    (unsigned)h->dispatch_steps, (unsigned)pc,
                    (unsigned)h->cpu.r[15], (unsigned)h->cpu.r[14],
                    (unsigned)h->cpu.r[13]);
            fflush(stderr);
        }
        /* Returning to the same PC is valid when an in-function recursive
         * call unwinds through several stack frames (for example std::sort). */
        }
    }
    if (steps_out != NULL) {
        *steps_out = steps;
    }
    return QS_OK;
}

int qs_host_call(QsHost *h, uint32_t va, uint32_t max_dispatches,
                 uint32_t *steps_out) {
    int st;
    if (h == NULL) {
        return QS_ERR_ARG;
    }
    h->cpu.r[15] = va & ~1u;
    st = qs_dispatch_call(&h->dispatch, &h->cpu, va);
    if (st != QS_OK) {
        host_error(h, "call failed at va", va & ~1u);
        return st;
    }
    h->dispatch_steps++;
    if ((h->cpu.r[15] & ~1u) == (va & ~1u)) {
        if (steps_out != NULL) {
            *steps_out = 1u;
        }
        return QS_OK;
    }
    return qs_host_run(h, max_dispatches, steps_out);
}

int qs_host_pump(QsHost *h, uint64_t now_ms, uint32_t *ran_out) {
    uint32_t gcd_ran = 0u, timer_ran = 0u;
    int st;
    if (ran_out != NULL) {
        *ran_out = 0u;
    }
    if (h == NULL) {
        return QS_ERR_ARG;
    }
    h->now_ms = now_ms;
    qs_gcd_set_time_ms(&h->gcd, now_ms);
    st = qs_gcd_pump(&h->gcd, &h->cpu, 8u, &gcd_ran);
    if (st != QS_OK) {
        host_error(h, "gcd pump failed", (uint32_t)st);
        if (ran_out != NULL) {
            *ran_out = gcd_ran;
        }
        return st;
    }
    st = qs_foundation_pump_timers(&h->foundation, &h->cpu, now_ms, 8u,
                                   &timer_ran);
    if (ran_out != NULL) {
        *ran_out = gcd_ran + timer_ran;
    }
    if (st != QS_OK && st != QS_REDIRECT) {
        host_error(h, "timer pump failed", (uint32_t)st);
    }
    return st;
}

int qs_host_angle_start(QsHost *h, const QsAngleBackend *backend,
                        const char *name) {
    if (h == NULL || !h->angle_initialized) {
        return QS_ERR_ARG;
    }
    if (h->gles_initialized) {
        qs_gles_real_detach(&h->gles);
    }
    return qs_angle_start(&h->angle, backend, name);
}

int qs_host_angle_try_dynamic(QsHost *h, uint32_t width, uint32_t height,
                              const char *title) {
    int st;
    if (h == NULL || !h->angle_initialized) {
        return QS_ERR_ARG;
    }
    if (h->gles_initialized) {
        qs_gles_real_detach(&h->gles);
    }
    st = qs_angle_try_dynamic(&h->angle, width, height, title);
    if (st == QS_OK && h->gles_initialized &&
        qs_gles_real_attach(&h->gles, &h->angle) != QS_OK) {
        qs_angle_shutdown(&h->angle);
        return QS_ERR_NOT_FOUND;
    }
    return st;
}

int qs_host_angle_try_dynamic_window(QsHost *h, uint32_t width,
                                     uint32_t height, const char *title,
                                     void *native_window) {
    int st;
    if (h == NULL || !h->angle_initialized) {
        return QS_ERR_ARG;
    }
    if (h->gles_initialized) {
        qs_gles_real_detach(&h->gles);
    }
    st = qs_angle_try_dynamic_window(&h->angle, width, height, title,
                                     native_window);
    if (st == QS_OK && h->gles_initialized &&
        qs_gles_real_attach(&h->gles, &h->angle) != QS_OK) {
        qs_angle_shutdown(&h->angle);
        return QS_ERR_NOT_FOUND;
    }
    return st;
}

int qs_host_audio_device_open(QsHost *h, const QsAudioDeviceBackend *backend,
                              void *user) {
    if (h == NULL || !h->audio_device_initialized ||
        !h->audio_initialized) {
        return QS_ERR_ARG;
    }
    return qs_audio_device_open(&h->audio_device, backend, user);
}

void qs_host_audio_device_close(QsHost *h) {
    if (h == NULL || !h->audio_device_initialized) {
        return;
    }
    qs_audio_device_close(&h->audio_device);
}

static void host_pump_guest_threads(QsHost *h, uint64_t now_ms);

static int host_run_callback(QsHost *h) {
    QsCpu saved = h->cpu;
    const char *saved_stage = h->stage;
    int saved_returned = h->returned;
    int saved_running = h->running_initializers;
    int prof_on = 0;
    const char *prof_env = getenv("QS_PROFILE_FRAME");
    const char *trace_env = getenv("QS_TRACE_CALLBACK");
    if (prof_frame_wanted(prof_env, g_host_frame_index)) {
        prof_on = 1;
        prof_reset();
        g_prof_active = 1;
    }
    const char *budget_env = getenv("QS_CALLBACK_BUDGET");
    const char *chunk_env = getenv("QS_CALLBACK_CHUNK");
    uint32_t chunk_limit = 100000000u;
    uint32_t target = h->cpu.r[15] & ~1u;
    uint64_t total = 0u;
    uint64_t max_total = 0u;
    int chunks = 0;
    int st = QS_OK;
    if (budget_env != NULL && budget_env[0] != '\0') {
        max_total = strtoull(budget_env, NULL, 0);
    }
    if (chunk_env != NULL && chunk_env[0] != '\0') {
        unsigned long v = strtoul(chunk_env, NULL, 0);
        if (v != 0ul) {
            chunk_limit = (uint32_t)v;
        }
    }
    if (trace_env != NULL) {
        fprintf(stderr, "QS_CB_BEGIN target=0x%08x stage=%s sp=0x%08x saved_sp=0x%08x lr=0x%08x\n",
                (unsigned)target, h->stage != NULL ? h->stage : "?",
                (unsigned)h->cpu.r[13], (unsigned)saved.r[13],
                (unsigned)h->cpu.r[14]);
        fflush(stderr);
    }
    h->cpu.r[14] = 0u;
    for (;;) {
        uint32_t steps = 0u;
        uint64_t pump_now = h->now_ms;
        int pump_guard = 0;
        st = qs_host_run(h, chunk_limit, &steps);
        total += steps;
        chunks++;
        while (st == QS_BLOCKED && pump_guard < 2000000) {
            uint32_t more = 0u;
            pump_now += 1u;
            qs_threads_set_now_ms(pump_now);
            host_pump_guest_threads(h, pump_now);
            st = qs_host_run(h, chunk_limit, &more);
            total += more;
            pump_guard++;
        }
        if (st == QS_BLOCKED) {
            st = QS_ERR_TIMEOUT;
        }
        if (pump_now > h->now_ms) {
            qs_threads_wake_all();
        }
        if (trace_env != NULL && (chunks <= 8 || (chunks % 100) == 0)) {
            fprintf(stderr, "QS_CB_CHUNK target=0x%08x chunk=%d steps=%llu total=%llu pc=0x%08x st=%d\n",
                    (unsigned)target, chunks,
                    (unsigned long long)steps, (unsigned long long)total,
                    (unsigned)h->cpu.r[15], st);
            fflush(stderr);
        }
        if (st != QS_OK) break;
        if (h->cpu.r[15] == 0u) break;
        if (max_total != 0u && total >= max_total) {
            st = QS_ERR_TIMEOUT;
            break;
        }
        if (trace_env != NULL && chunks == 1) {
            fprintf(stderr, "QS_CB_RESUME target=0x%08x total=%llu\n",
                    (unsigned)target, (unsigned long long)total);
            fflush(stderr);
        }
    }
    if (prof_on) {
        g_prof_active = 0;
        prof_print("cb", h, total);
    }
    if (trace_env != NULL || chunks > 1 || st != QS_OK) {
        fprintf(stderr, "QS_CB_DONE target=0x%08x st=%d chunks=%d steps=%llu pc=0x%08x sp=0x%08x saved_sp=0x%08x\n",
                (unsigned)target, st, chunks, (unsigned long long)total,
                (unsigned)h->cpu.r[15], (unsigned)h->cpu.r[13],
                (unsigned)saved.r[13]);
        fflush(stderr);
    }
    h->cpu = saved;
    h->stage = saved_stage;
    h->returned = saved_returned;
    h->running_initializers = saved_running;
    return st;
}

int qs_host_deliver_touch(QsHost *h, float x, float y, uint32_t phase) {
    return qs_host_deliver_touch_slot(h, 0u, x, y, phase);
}

int qs_host_deliver_touch_slot(QsHost *h, uint32_t slot, float x, float y,
                               uint32_t phase) {
    int st;
    int trace = getenv("QS_TRACE_TOUCH") != NULL;
    if (h == NULL || !h->foundation_initialized) {
        return QS_ERR_ARG;
    }
    h->stage = "touch";
    st = qs_foundation_deliver_touch_slot(&h->foundation, &h->cpu, x, y, phase,
                                          slot);
    if (trace) {
        fprintf(stderr,
                "QS_TOUCH slot=%u phase=%u x=%.1f y=%.1f target=0x%08x st=%d\n",
                (unsigned)slot, (unsigned)phase, (double)x, (double)y,
                (unsigned)h->foundation.last_touch_target, st);
        fflush(stderr);
    }
    if (st == QS_REDIRECT) {
        st = host_run_callback(h);
    }
    if (trace) {
        uint32_t app = 0u, inp = 0u, ictx = 0u, s0 = 0u;
        uint32_t cnt = 0u, b48 = 0u, b4c = 0u, w44 = 0u, w28 = 0u;
        (void)qs_mem_read32(&h->mem, 0x00f04f48u, &app);
        if (app >= 0x1000u) {
            inp = app + 0x180u;
            (void)qs_mem_read32(&h->mem, inp + 0x24u, &ictx);
        }
        if (ictx >= 0x1000u) {
            s0 = ictx + 0x63cu;
            (void)qs_mem_read32(&h->mem, s0 + 0x44u, &cnt);
            (void)qs_mem_read32(&h->mem, s0 + 0x48u, &b48);
            (void)qs_mem_read32(&h->mem, s0 + 0x4cu, &b4c);
            (void)qs_mem_read32(&h->mem, s0 + 0x28u, &w28);
            (void)qs_mem_read32(&h->mem, s0 + 0x08u, &w44);
        }
        fprintf(stderr,
                "QS_TOUCH_DONE phase=%u st=%d returned=%d pc=0x%08x r0=0x%08x app=%08x ctx=%08x s0=%08x cnt=%u s48=%08x s4c=%08x w08=%08x w28=%08x\n",
                (unsigned)phase, st, h->returned, (unsigned)h->cpu.r[15],
                (unsigned)h->cpu.r[0], (unsigned)app, (unsigned)ictx,
                (unsigned)s0, (unsigned)cnt, (unsigned)b48, (unsigned)b4c,
                (unsigned)w44, (unsigned)w28);
        fflush(stderr);
    }
    h->stage = "frame";
    return st;
}

static void host_pump_guest_threads(QsHost *h, uint64_t now_ms) {
    int i, n;
    int trace = getenv("QS_TRACE_THREADS") != NULL;
    const char *budget_env = getenv("QS_THREAD_BUDGET");
    uint32_t budget = budget_env != NULL && budget_env[0] != '\0'
                          ? (uint32_t)strtoul(budget_env, NULL, 0)
                          : QS_THREAD_DEFAULT_BUDGET;
    if (budget == 0u) {
        budget = QS_THREAD_DEFAULT_BUDGET;
    }
    {
        const char *preempt_env = getenv("QS_PREEMPT_STEPS");
        uint32_t preempt = preempt_env != NULL && preempt_env[0] != '\0'
                               ? (uint32_t)strtoul(preempt_env, NULL, 0)
                               : 0u;
        qs_preempt_set(preempt);
    }
    if (h == NULL) {
        return;
    }
    {
        const char *tpf = getenv("QS_THREAD_PROFILE_FROM");
        const char *tpt = getenv("QS_THREAD_PROFILE_TO");
        int tprof_wanted = 0;
        unsigned long tprof_min = 2000ul;
        unsigned long trun = 0ul, tsum = 0ul, tbudget = 0ul;
        int tdiag = getenv("QS_THREAD_DIAG") != NULL;
        if (tpf != NULL && tpf[0] != '\0') {
            unsigned long lo = strtoul(tpf, NULL, 0);
            unsigned long hi = (tpt != NULL && tpt[0] != '\0')
                                   ? strtoul(tpt, NULL, 0)
                                   : lo;
            if (g_host_frame_index >= lo && g_host_frame_index <= hi) {
                tprof_wanted = 1;
            }
        }
        {
            const char *tm = getenv("QS_THREAD_PROFILE_MIN");
            if (tm != NULL && tm[0] != '\0') {
                tprof_min = strtoul(tm, NULL, 0);
            }
        }
    n = qs_threads_count();
    for (i = 0; i < n; i++) {
        QsGuestThread *t = qs_threads_at(i);
        QsCpu saved_cpu;
        const char *saved_stage;
        int saved_returned, saved_running;
        uint32_t steps = 0u;
        uint32_t log_before;
        uint32_t wake_before;
        int st;
        int tprof_on = 0;
        if (t == NULL || !t->active || t->finished) {
            continue;
        }
        if (t->wake_ms > now_ms) {
            continue;
        }
        saved_cpu = h->cpu;
        saved_stage = h->stage;
        saved_returned = h->returned;
        saved_running = h->running_initializers;
        h->cpu = t->cpu;
        h->returned = 0;
        h->stage = "thread";
        h->running_initializers = 1;
        qs_threads_set_current((int)t->tid);
        log_before = h->imports.log_count;
        wake_before = (uint32_t)(t->wake_ms > now_ms ? t->wake_ms - now_ms : 0u);
        if (trace) {
            fprintf(stderr, "QS_THREAD_BEGIN tid=0x%08x pc=0x%08x lr=0x%08x\n",
                    (unsigned)t->tid, (unsigned)t->cpu.r[15],
                    (unsigned)t->cpu.r[14]);
            fflush(stderr);
        }
        if (tprof_wanted && !g_prof_active) {
            tprof_on = 1;
            prof_reset();
            g_prof_active = 1;
        }
        {
            int tt_on = getenv("QS_FRAME_TIME") != NULL;
            long tt0 = tt_on ? host_time_ms() : 0;
            st = qs_host_run(h, budget, &steps);
            if (tt_on) {
                fprintf(stderr, "QS_TTIME f=%lu i=%d ms=%ld steps=%u st=%d\n",
                        g_host_frame_index, i, host_time_ms() - tt0,
                        (unsigned)steps, st);
                fflush(stderr);
            }
        }
        if (tprof_on) {
            g_prof_active = 0;
            if ((unsigned long)steps >= tprof_min) {
                fprintf(stderr,
                        "QS_TPROFILE f=%lu i=%d tid=%u start=%08x steps=%u st=%d pc=%08x lr=%08x budget=%u wake_slack=%u\n",
                        g_host_frame_index, i, (unsigned)t->tid,
                        (unsigned)t->start_va, (unsigned)steps, st,
                        (unsigned)t->cpu.r[15], (unsigned)t->cpu.r[14],
                        (unsigned)budget, (unsigned)wake_before);
                prof_print("thr", h, steps);
            }
        }
        if (tdiag) {
            trun++;
            tsum += steps;
            if (steps == budget && st == QS_OK &&
                (h->cpu.r[15] & ~1u) != 0u) {
                tbudget++;
            }
        }
        if (getenv("QS_TRACE_TIMP") != NULL &&
            h->imports.log_count != log_before) {
            const char *nm[8];
            uint32_t cnt[8];
            int nn = 0;
            uint32_t k, consider = h->imports.log_count - log_before;
            if (consider > QS_IMPORT_LOG_MAX) {
                consider = QS_IMPORT_LOG_MAX;
            }
            for (k = 0u; k < consider; k++) {
                uint32_t idx = h->imports.log_count - consider + k;
                const QsCallLogEntry *e = &h->imports.log[idx % QS_IMPORT_LOG_MAX];
                const char *sym = qs_find_stub_symbol(&h->image, e->target);
                int j, found = -1;
                if (sym == NULL) {
                    sym = qs_find_stub_symbol(&h->image, e->site);
                }
                if (sym == NULL) {
                    sym = "?";
                }
                for (j = 0; j < nn; j++) {
                    if (nm[j] == sym) {
                        found = j;
                        break;
                    }
                }
                if (found >= 0) {
                    cnt[found]++;
                } else if (nn < 8) {
                    nm[nn] = sym;
                    cnt[nn] = 1u;
                    nn++;
                }
            }
            fprintf(stderr, "QS_TIMP tid=0x%08x st=%d steps=%u pc=0x%08x n=%u",
                    (unsigned)t->tid, st, (unsigned)steps,
                    (unsigned)t->cpu.r[15], (unsigned)consider);
            for (k = 0u; k < (uint32_t)nn; k++) {
                fprintf(stderr, " %s=%u", nm[k], (unsigned)cnt[k]);
            }
            fprintf(stderr, "\n");
            fflush(stderr);
        }
        qs_threads_set_current(0);
        t->cpu = h->cpu;
        t->started = 1;
        if (st == QS_YIELD) {
            uint32_t us = qs_threads_last_yield_us();
            uint64_t delta_ms = ((uint64_t)us + 999u) / 1000u;
            if (delta_ms == 0u) {
                delta_ms = 1u;
            }
            t->wake_ms = now_ms + delta_ms;
        } else if (st == QS_BLOCKED) {
            t->wake_ms = now_ms + 1u;
        } else if (st == QS_OK && (h->cpu.r[15] & ~1u) == 0u) {
            t->finished = 1;
            t->exit_value = h->cpu.r[0];
        } else if (st == QS_OK) {
            t->wake_ms = now_ms + 1u;
        } else {
            t->finished = 1;
            if (trace) {
                fprintf(stderr, "QS_THREAD_ERR tid=0x%08x st=%d steps=%u pc=0x%08x lr=0x%08x\n",
                        (unsigned)t->tid, st, (unsigned)steps,
                        (unsigned)h->cpu.r[15], (unsigned)h->cpu.r[14]);
                fflush(stderr);
            }
        }
        if (trace) {
            fprintf(stderr, "QS_THREAD tid=0x%08x st=%d steps=%u pc=0x%08x done=%d wake=%llu\n",
                    (unsigned)t->tid, st, (unsigned)steps,
                    (unsigned)t->cpu.r[15], t->finished,
                    (unsigned long long)t->wake_ms);
            fflush(stderr);
        }
        h->cpu = saved_cpu;
        h->stage = saved_stage;
        h->returned = saved_returned;
        h->running_initializers = saved_running;
    }
    if (tdiag) {
        fprintf(stderr, "QS_TSUM f=%lu ran=%lu steps=%lu budget_hits=%lu\n",
                g_host_frame_index, trun, tsum, tbudget);
    }
    }
}

/* Deliver the guest AudioUnit render callback, as CoreAudio does while an
 * output unit runs. The guest declares its stream format via
 * AudioUnitSetProperty(kAudioUnitProperty_StreamFormat); buffers match that
 * format (default 44.1 kHz, 16-bit stereo = 4 bytes/frame). The default path
 * requests elapsed-microseconds * sample-rate frames per host frame in
 * <=4096-frame buffers, so the guest audio clock follows host frame time.
 * Env overrides: QS_PUMP_AUDIO_CB=<callbacks per frame> (fixed count),
 * QS_PUMP_AUDIO_FRAMES=<frames per callback>, QS_PUMP_AUDIO_FROM/TO=<frame>,
 * QS_NO_AUDIO_PUMP=1 disables the default pump, QS_TRACE_AUDIO_CB logs. */
static int host_pump_audio_callback(QsHost *h, uint64_t step_us) {
    const char *env = getenv("QS_PUMP_AUDIO_CB");
    const char *noenv = getenv("QS_NO_AUDIO_PUMP");
    const char *frames_env = getenv("QS_PUMP_AUDIO_FRAMES");
    uint32_t rate, channels, bpf, max_frames = 4096u, frames, bytes, i;
    uint32_t list, ts, flags, data;
    uint64_t total, remain;
    unsigned long ci, count = 0ul;
    int trace = getenv("QS_TRACE_AUDIO_CB") != NULL;
    int explicit = env != NULL && env[0] != '\0';
    if (h == NULL || h->audio_cb_failed || !h->audio_initialized) {
        return QS_OK;
    }
    if (!h->audio.started || h->audio.render_callback == 0u) {
        return QS_OK;
    }
    if (!explicit && noenv != NULL && noenv[0] != '\0') {
        return QS_OK;
    }
    {
        const char *from_env = getenv("QS_PUMP_AUDIO_FROM");
        const char *to_env = getenv("QS_PUMP_AUDIO_TO");
        if (from_env != NULL && from_env[0] != '\0' &&
            g_host_frame_index < strtoul(from_env, NULL, 0)) {
            return QS_OK;
        }
        if (to_env != NULL && to_env[0] != '\0' &&
            g_host_frame_index > strtoul(to_env, NULL, 0)) {
            return QS_OK;
        }
    }
    rate = h->audio.stream_sample_rate;
    if (rate < 8000u || rate > 192000u) {
        rate = 44100u;
    }
    channels = h->audio.stream_channels;
    if (channels < 1u || channels > 8u) {
        channels = 2u;
    }
    bpf = h->audio.stream_bytes_per_frame;
    if (bpf < 2u * channels || bpf > 8u * channels) {
        bpf = channels * 2u;
    }
    if (frames_env != NULL && frames_env[0] != '\0') {
        unsigned long v = strtoul(frames_env, NULL, 0);
        if (v >= 64ul && v <= 4096ul) {
            max_frames = (uint32_t)v;
        }
    }
    if (explicit) {
        count = strtoul(env, NULL, 0);
        if (count == 0ul) {
            count = 1ul;
        }
        if (count > 4096ul) {
            count = 4096ul;
        }
        total = (uint64_t)max_frames * (uint64_t)count;
    } else {
        uint64_t want = (step_us * (uint64_t)rate + 999999u) / 1000000u;
        if (want == 0u) {
            want = 1u;
        }
        if (want > 2000000u) {
            want = 2000000u;
        }
        total = want;
        count = (unsigned long)((total + max_frames - 1u) / max_frames);
    }
    bytes = max_frames * bpf;
    if (h->audio_cb_list == 0u) {
        int err = 0;
        list = qs_heap_alloc(&h->heap, 160u, 8u, &err);
        if (list == 0u) {
            h->audio_cb_failed = 1;
            return QS_OK;
        }
        h->audio_cb_list = list;
    }
    if (h->audio_cb_data == 0u || h->audio_cb_data_bytes < bytes) {
        int err = 0;
        if (h->audio_cb_data != 0u) {
            (void)qs_heap_free(&h->heap, h->audio_cb_data);
        }
        data = qs_heap_alloc(&h->heap, bytes, 16u, &err);
        if (data == 0u) {
            h->audio_cb_failed = 1;
            return QS_OK;
        }
        h->audio_cb_data = data;
        h->audio_cb_data_bytes = bytes;
    }
    list = h->audio_cb_list;
    data = h->audio_cb_data;
    ts = list + 16u;
    flags = list + 80u;
    for (i = 0u; i < 16u; i++) {
        (void)qs_mem_write32(&h->mem, ts + i * 4u, 0u);
    }
    for (i = 0u; i < 2u; i++) {
        (void)qs_mem_write32(&h->mem, flags + i * 4u, 0u);
    }
    remain = total;
    for (ci = 0ul; ci < count && remain > 0u; ci++) {
        QsCpu saved = h->cpu;
        const char *saved_stage = h->stage;
        int saved_returned = h->returned;
        int saved_running = h->running_initializers;
        int st;
        if (explicit) {
            frames = max_frames;
            remain = remain > frames ? remain - frames : 0u;
        } else {
            frames = remain > max_frames ? max_frames : (uint32_t)remain;
            remain -= frames;
        }
        bytes = frames * bpf;
        (void)qs_mem_write32(&h->mem, list + 0u, 1u);
        (void)qs_mem_write32(&h->mem, list + 4u, channels);
        (void)qs_mem_write32(&h->mem, list + 8u, bytes);
        (void)qs_mem_write32(&h->mem, list + 12u, data);
        for (i = 0u; i + 4u <= bytes; i += 4u) {
            (void)qs_mem_write32(&h->mem, data + i, 0u);
        }
        for (; i < bytes; i++) {
            (void)qs_mem_write8(&h->mem, data + i, 0u);
        }
        h->cpu = saved;
        h->cpu.r[0] = h->audio.render_user;
        h->cpu.r[1] = flags;
        h->cpu.r[2] = ts;
        h->cpu.r[3] = 0u;
        h->cpu.r[13] = 0x6fff0000u;
        h->cpu.r[14] = 0u;
        h->cpu.r[15] = h->audio.render_callback & ~1u;
        (void)qs_mem_write32(&h->mem, h->cpu.r[13] + 0u, frames);
        (void)qs_mem_write32(&h->mem, h->cpu.r[13] + 4u, list);
        h->stage = "audio_cb";
        h->returned = 0;
        h->running_initializers = 1;
        st = host_run_callback(h);
        h->audio_cb_calls++;
        if (st == QS_OK || st == QS_YIELD) {
            h->audio_cb_frames_total += (uint64_t)frames;
        }
        if (trace) {
            uint32_t nbuf = 0u, bsz = 0u, bdata = 0u, ch = 0u;
            (void)qs_mem_read32(&h->mem, list + 0u, &nbuf);
            (void)qs_mem_read32(&h->mem, list + 4u, &ch);
            (void)qs_mem_read32(&h->mem, list + 8u, &bsz);
            (void)qs_mem_read32(&h->mem, list + 12u, &bdata);
            fprintf(stderr, "QS_AUDIO_CB call=%u st=%d frames=%u nbuf=%u ch=%u bsz=%u data=%08x err=%s\n",
                    (unsigned)h->audio_cb_calls, st, (unsigned)frames,
                    (unsigned)nbuf, (unsigned)ch, (unsigned)bsz,
                    (unsigned)bdata, h->last_error);
            fflush(stderr);
        }
        if ((st == QS_OK || st == QS_YIELD) && h->audio_cb_data != 0u) {
            /* Capture the PCM the guest render callback wrote into the
             * AudioBufferList so qs_audio_render can feed the host audio
             * device (SDL/WASAPI queue) with real game audio. */
            uint32_t nbuf = 0u, bch = 0u, bsz = 0u, bdata = 0u;
            (void)qs_mem_read32(&h->mem, list + 0u, &nbuf);
            (void)qs_mem_read32(&h->mem, list + 4u, &bch);
            (void)qs_mem_read32(&h->mem, list + 8u, &bsz);
            (void)qs_mem_read32(&h->mem, list + 12u, &bdata);
            if (bdata == 0u) {
                bdata = data;
            }
            if (bsz == 0u || bsz > frames * bpf) {
                bsz = frames * bpf;
            }
            if (nbuf > 0u && bch >= 1u && bch <= 8u && bsz >= bpf) {
                uint8_t *raw = (uint8_t *)malloc(bsz);
                if (raw != NULL) {
                    if (qs_mem_read(&h->mem, bdata, raw, bsz) == QS_OK) {
                        uint32_t bits = h->audio.stream_bits_per_channel != 0u
                                            ? h->audio.stream_bits_per_channel
                                            : 16u;
                        int qst = qs_audio_guest_push(&h->audio, raw,
                                                      bsz / bpf, bpf, bch,
                                                      bits,
                                                      h->audio.stream_format_flags);
                        if (trace) {
                            fprintf(stderr,
                                    "QS_AUDIO_CB_PCM call=%u bytes=%u frames=%u ch=%u bits=%u flags=0x%x st=%d pushed=%llu dropped=%llu\n",
                                    (unsigned)h->audio_cb_calls, (unsigned)bsz,
                                    (unsigned)(bsz / bpf), (unsigned)bch,
                                    (unsigned)bits,
                                    (unsigned)h->audio.stream_format_flags,
                                    qst,
                                    (unsigned long long)h->audio.guest_frames_pushed,
                                    (unsigned long long)h->audio.guest_frames_dropped);
                            fflush(stderr);
                        }
                    }
                    free(raw);
                }
            }
        }
        h->cpu = saved;
        h->stage = saved_stage;
        h->returned = saved_returned;
        h->running_initializers = saved_running;
        if (st != QS_OK && st != QS_YIELD) {
            fprintf(stderr, "QS_AUDIO_CB_ERR call=%u st=%d err=%s\n",
                    (unsigned)h->audio_cb_calls, st, h->last_error);
            fflush(stderr);
            h->audio_cb_failed = 1;
            break;
        }
        if (explicit && remain == 0u && ci + 1ul < count) {
            remain = total;
        }
    }
    return QS_OK;
}

int qs_host_frame(QsHost *h, uint64_t now_ms, QsHostFrameStats *stats_out) {
    QsHostFrameStats s;
    uint32_t ran = 0u;
    uint32_t life_ran = 0u;
    int st;
    memset(&s, 0, sizeof s);
    s.present_backend = -1;
    if (h == NULL) {
        return QS_ERR_ARG;
    }
    g_host_current = h;
    h->stage = "frame";
    g_host_frame_index++;
    pcwatch_init();
    pcwatch_reset_frame();
    glsum_reset_frame();
    if (g_watch_active) {
        memset(g_watch_cur, 0, sizeof g_watch_cur);
    }
    uint64_t audio_step_us = 16000u;
    {
        uint64_t prev_ms = h->now_ms;
        uint64_t delta_ms;
        const char *frame_us;
        h->now_ms = now_ms;
        qs_threads_set_now_ms(now_ms);
        delta_ms = now_ms > prev_ms ? now_ms - prev_ms : 16u;
        frame_us = getenv("QS_FRAME_US");
        audio_step_us = frame_us != NULL
                            ? (uint64_t)strtoull(frame_us, NULL, 0)
                            : delta_ms * 1000u;
        if (h->libc_initialized) {
            qs_libc_advance_us(&h->libc, audio_step_us);
        }
    }
    {
    int ft_on = getenv("QS_FRAME_TIME") != NULL;
    long ft0 = ft_on ? host_time_ms() : 0;
    long ft1 = ft0, ft2 = ft0, ft3 = ft0, ft4 = ft0;
    st = qs_host_pump(h, now_ms, &ran);
    if (st == QS_REDIRECT) {
        st = host_run_callback(h);
        ran++;
    }
    if (ft_on) ft1 = host_time_ms();
    if (st != QS_OK) {
        if (stats_out != NULL) {
            *stats_out = s;
        }
        return st;
    }
    if (h->foundation_initialized) {
        st = qs_foundation_pump_run_loop(&h->foundation, &h->cpu, now_ms,
                                         1u, &life_ran);
        if (st == QS_REDIRECT) {
            st = host_run_callback(h);
        }
        if (st != QS_OK) {
            if (stats_out != NULL) {
                *stats_out = s;
            }
            return st;
        }
    }
    if (ft_on) ft2 = host_time_ms();
    s.timers_ran = ran + life_ran;
    host_pump_guest_threads(h, now_ms);
    if (ft_on) ft3 = host_time_ms();
    if (!(h->audio_initialized && h->audio.clock_paused)) {
        /* Do not push guest audio while the audio clock is paused (for
         * example on SDL focus-loss auto-pause); it would only fill the
         * guest ring and drop frames. */
        (void)host_pump_audio_callback(h, audio_step_us);
    }
    if (getenv("QS_AUDIO_NULL_DRAIN") != NULL) {
        /* Simulated-time audio sink for soak validation: discard exactly the
         * guest audio produced for this host frame step from the guest ring
         * instead of a device queue, so fast simulated-time frames do not
         * back-pressure the ring. This does not touch the mixer or advance
         * the audio/video clock (those belong to device rendering). */
        uint32_t rate = h->audio.stream_sample_rate;
        uint32_t want;
        if (rate < 8000u || rate > 192000u) {
            rate = 44100u;
        }
        want = (uint32_t)((audio_step_us * (uint64_t)rate + 999999u) / 1000000u);
        if (h->audio.guest_ring_cap > 0u && h->audio.guest_ring_count > 0u) {
            uint32_t take = want < h->audio.guest_ring_count
                                ? want
                                : h->audio.guest_ring_count;
            h->audio.guest_ring_head =
                (h->audio.guest_ring_head + take) % h->audio.guest_ring_cap;
            h->audio.guest_ring_count -= take;
            h->audio.guest_frames_rendered += take;
        }
    } else if (h->audio_device_initialized && h->audio_device.opened &&
        h->audio_initialized) {
        uint32_t chunks = 0u;
        uint32_t pump_max = 4u;
        uint32_t queue_target = 2u;
        const char *pump_env = getenv("QS_AUDIO_PUMP_CHUNKS");
        const char *queue_env = getenv("QS_AUDIO_QUEUE_CHUNKS");
        if (pump_env != NULL && pump_env[0] != '\0') {
            unsigned long pv = strtoul(pump_env, NULL, 0);
            if (pv > 0ul && pv <= 256ul) {
                pump_max = (uint32_t)pv;
            }
        }
        if (queue_env != NULL && queue_env[0] != '\0') {
            unsigned long qv = strtoul(queue_env, NULL, 0);
            if (qv > 0ul && qv <= 256ul) {
                queue_target = (uint32_t)qv;
            }
        }
        st = qs_audio_device_pump_to(&h->audio_device, &h->audio, pump_max,
                                     queue_target, &chunks);
        if (st != QS_OK && st != QS_ERR_NOT_FOUND) {
            if (stats_out != NULL) {
                *stats_out = s;
            }
            return st;
        }
        s.audio_chunks = chunks;
    }
    if (h->media_initialized && h->media.state == QS_MEDIA_PLAYING &&
        h->audio_initialized) {
        s.media_frames =
            qs_media_tick(&h->media, qs_audio_clock_frames(&h->audio),
                          QS_MIXER_SAMPLE_RATE, 30u, 1u);
    }
    if (h->angle_initialized && h->angle.active) {
        st = qs_angle_make_current(&h->angle);
        if (st == QS_OK) {
            st = qs_angle_swap(&h->angle);
        }
        if (st != QS_OK) {
            if (stats_out != NULL) {
                *stats_out = s;
            }
            return st;
        }
        s.present_backend = 2;
        s.presents = 1u;
    } else if (h->sdl != NULL) {
        st = qs_host_sdl_present(h);
        if (st != QS_OK) {
            if (stats_out != NULL) {
                *stats_out = s;
            }
            return st;
        }
        s.present_backend = 1;
        s.presents = 1u;
    } else if (h->gles_initialized) {
        st = qs_gles_present(&h->gles);
        if (st != QS_OK) {
            if (stats_out != NULL) {
                *stats_out = s;
            }
            return st;
        }
        s.present_backend = 0;
        s.presents = 1u;
    }
    if (h->input_initialized) {
        qs_input_end_frame(&h->input);
    }
    if (ft_on) {
        ft4 = host_time_ms();
        fprintf(stderr, "QS_FTIME f=%lu pump=%ld runloop=%ld threads=%ld tail=%ld\n",
                g_host_frame_index, ft1 - ft0, ft2 - ft1, ft3 - ft2,
                ft4 - ft3);
        fflush(stderr);
    }
    }
    if (getenv("QS_DUMP_SNS") != NULL) {
        uint32_t cp = 0u;
        if (qs_mem_read32(&h->mem, 0x00ecb614u, &cp) == QS_OK && cp != 0u) {
            uint32_t head = 0u, node = 0u, i;
            if (qs_mem_read32(&h->mem, cp + 0x1cu, &head) == QS_OK && head != 0u) {
                node = head;
                for (i = 0u; i < 16u && node != 0u && node != cp + 0x1cu; i++) {
                    uint32_t req = 0u, next = 0u;
                    (void)qs_mem_read32(&h->mem, node, &next);
                    if (qs_mem_read32(&h->mem, node + 8u, &req) == QS_OK && req != 0u) {
                        uint32_t st4 = 0u, typ = 0u, cli = 0u, c8 = 0u, fl = 0u;
                        (void)qs_mem_read32(&h->mem, req + 4u, &st4);
                        (void)qs_mem_read32(&h->mem, req + 8u, &typ);
                        (void)qs_mem_read32(&h->mem, req + 0x10u, &cli);
                        (void)qs_mem_read32(&h->mem, req + 0xc8u, &c8);
                        (void)qs_mem_read32(&h->mem, req + 0x14u, &fl);
                        fprintf(stderr, "QS_SNS req=0x%08x st=%u type=%u cli=%u flagbyte=0x%x c8=%u\\n",
                                req, st4, typ, cli, fl & 0xffu, c8);
                    }
                    node = next;
                }
            }
        }
        fflush(stderr);
    }
    if (getenv("QS_DUMP_CAM") != NULL) {
        uint32_t base = 0x82738f20u, vt = 0u, t0 = 0u, t1 = 0u, t2 = 0u;
        uint32_t e0 = 0u, e1 = 0u, e2 = 0u, fov = 0u, asp = 0u;
        if (qs_mem_read32(&h->mem, base + 0u, &vt) == QS_OK &&
            qs_mem_read32(&h->mem, base + 64u, &t0) == QS_OK) {
            (void)qs_mem_read32(&h->mem, base + 68u, &t1);
            (void)qs_mem_read32(&h->mem, base + 72u, &t2);
            (void)qs_mem_read32(&h->mem, base + 268u, &e0);
            (void)qs_mem_read32(&h->mem, base + 272u, &e1);
            (void)qs_mem_read32(&h->mem, base + 276u, &e2);
            (void)qs_mem_read32(&h->mem, base + 296u, &fov);
            (void)qs_mem_read32(&h->mem, base + 300u, &asp);
            fprintf(stderr, "QS_CAM vt=0x%08x tgt=%08x,%08x,%08x eye=%08x,%08x,%08x fov=%08x asp=%08x\n",
                    vt, t0, t1, t2, e0, e1, e2, fov, asp);
            if (getenv("QS_CAM_MAT") != NULL) {
                uint32_t mi;
                fprintf(stderr, "QCMAT");
                for (mi = 0u; mi < 16u; mi++) {
                    uint32_t mv = 0u;
                    (void)qs_mem_read32(&h->mem, base + 0x200u + mi * 4u, &mv);
                    fprintf(stderr, " %08x", (unsigned)mv);
                }
                fprintf(stderr, "\n");
            }
            if (getenv("QS_CAM_FULL") != NULL && vt == 0x00e84250u) {
                static int cam_full_done = 0;
                if (!cam_full_done) {
                    uint32_t co;
                    cam_full_done = 1;
                    for (co = 0u; co < 0x350u; co += 4u) {
                        uint32_t cv = 0u;
                        (void)qs_mem_read32(&h->mem, base + co, &cv);
                        fprintf(stderr, "QCAM %03x=%08x\n", (unsigned)co, (unsigned)cv);
                    }
                    (void)qs_mem_read32(&h->mem, vt + 0x40u, &t0);
                    (void)qs_mem_read32(&h->mem, vt + 0x48u, &t1);
                    (void)qs_mem_read32(&h->mem, vt + 0x184u, &t2);
                    fprintf(stderr, "QCVT40=%08x QCVT48=%08x QCVT184=%08x\n", (unsigned)t0, (unsigned)t1, (unsigned)t2);
                    fflush(stderr);
                }
            }
        }
        fflush(stderr);
    }
    if (getenv("QS_DUMP_MGR") != NULL) {
        uint32_t mgr = 0x00ecd190u, cam = 0u;
        (void)qs_mem_read32(&h->mem, mgr + 0xcu, &cam);
        if (cam == 0u) cam = 0x82738f20u;
        uint32_t mvt = 0u, mc = 0u, mo = 0u, m30 = 0u;
        uint32_t cvt = 0u, c40[3] = {0,0,0}, c90[3] = {0,0,0}, ct[3] = {0,0,0}, cu[3] = {0,0,0};
        uint32_t c344 = 0u, cvt344 = 0u, o40[3] = {0,0,0}, o90[3] = {0,0,0}, ovt = 0u, o8[3] = {0,0,0}, o9c[3] = {0,0,0};
        if (getenv("QS_FORCE_ACTIVE") != NULL) {
            uint32_t fvt = 0u, ff = 0u;
            if (qs_mem_read32(&h->mem, 0x85c0d268u, &fvt) == QS_OK && fvt == 0x00e48990u &&
                qs_mem_read32(&h->mem, 0x85c0d268u + 0xf4u, &ff) == QS_OK) {
                (void)qs_mem_write32(&h->mem, 0x85c0d268u + 0xf4u, ff | 0x18u);
            }
        }
        (void)qs_mem_read32(&h->mem, mgr + 0u, &mvt);
        (void)qs_mem_read32(&h->mem, mgr + 0xcu, &mc);
        (void)qs_mem_read32(&h->mem, mgr + 0x14u, &mo);
        (void)qs_mem_read32(&h->mem, mgr + 0x30u, &m30);
        (void)qs_mem_read32(&h->mem, cam + 0u, &cvt);
        for (unsigned di = 0; di < 3; di++) {
            (void)qs_mem_read32(&h->mem, cam + 64u + di*4u, &c40[di]);
            (void)qs_mem_read32(&h->mem, cam + 144u + di*4u, &c90[di]);
            (void)qs_mem_read32(&h->mem, cam + 268u + di*4u, &ct[di]);
            (void)qs_mem_read32(&h->mem, cam + 280u + di*4u, &cu[di]);
        }
        (void)qs_mem_read32(&h->mem, cam + 0x344u, &c344);
        if (mo != 0u) {
            (void)qs_mem_read32(&h->mem, mo + 0u, &ovt);
            for (unsigned di = 0; di < 3; di++) {
                (void)qs_mem_read32(&h->mem, mo + 64u + di*4u, &o40[di]);
                (void)qs_mem_read32(&h->mem, mo + 144u + di*4u, &o90[di]);
                (void)qs_mem_read32(&h->mem, mo + 8u + di*4u, &o8[di]);
                (void)qs_mem_read32(&h->mem, mo + 0x9cu + di*4u, &o9c[di]);
            }
        }
        if (c344 != 0u) (void)qs_mem_read32(&h->mem, c344 + 0u, &cvt344);
        {
            uint32_t anchor = 0u, avt = 0u, af4 = 0u;
            uint32_t owner = 0u, owvt = 0u, a8fn = 0u, p174 = 0u, p188 = 0u, of4 = 0u;
            uint32_t o48 = 0u, o48vt = 0u, o48f4 = 0u;
            uint32_t ob0 = 0u, ob8 = 0u, oc0 = 0u, oc4 = 0u, oc8 = 0u;
            uint32_t aworld[3] = {0,0,0};
            (void)qs_mem_read32(&h->mem, mgr + 0x38u, &anchor);
            if (anchor != 0u) {
                (void)qs_mem_read32(&h->mem, anchor + 0u, &avt);
                (void)qs_mem_read32(&h->mem, anchor + 0xf4u, &af4);
                (void)qs_mem_read32(&h->mem, anchor + 0x30u, &aworld[0]);
                (void)qs_mem_read32(&h->mem, anchor + 0x34u, &aworld[1]);
                (void)qs_mem_read32(&h->mem, anchor + 0x38u, &aworld[2]);
            }
            if (mo != 0u) {
                (void)qs_mem_read32(&h->mem, mo + 4u, &owner);
                (void)qs_mem_read32(&h->mem, mo + 0x174u, &p174);
                (void)qs_mem_read32(&h->mem, mo + 0x188u, &p188);
                if (owner != 0u) {
                    uint32_t oi;
                    fprintf(stderr, "QS_OWNER_W");
                    for (oi = 0u; oi < 80u; oi += 4u) {
                        uint32_t ov = 0u;
                        (void)qs_mem_read32(&h->mem, owner + oi, &ov);
                        fprintf(stderr, " %08x", (unsigned)ov);
                    }
                    fprintf(stderr, "\n");
                    (void)qs_mem_read32(&h->mem, owner + 0u, &owvt);
                    (void)qs_mem_read32(&h->mem, owner + 0xf4u, &of4);
                    if (owvt != 0u) (void)qs_mem_read32(&h->mem, owvt + 0xa8u, &a8fn);
                    (void)qs_mem_read32(&h->mem, owner + 0xb0u, &ob0);
                    (void)qs_mem_read32(&h->mem, owner + 0xb8u, &ob8);
                    (void)qs_mem_read32(&h->mem, owner + 0xc0u, &oc0);
                    (void)qs_mem_read32(&h->mem, owner + 0xc4u, &oc4);
                    (void)qs_mem_read32(&h->mem, owner + 0xc8u, &oc8);
                    (void)qs_mem_read32(&h->mem, owner + 0x48u, &o48);
                    if (o48 != 0u) {
                        (void)qs_mem_read32(&h->mem, o48 + 0u, &o48vt);
                        (void)qs_mem_read32(&h->mem, o48 + 0xf4u, &o48f4);
                        if (getenv("QS_FORCE_ACTIVE") != NULL) {
                            (void)qs_mem_write32(&h->mem, o48 + 0xf4u, o48f4 | 0x18u);
                            o48f4 |= 0x18u;
                        }
                    }
                }
            }
            fprintf(stderr, "QS_MGRX anchor=0x%08x avt=0x%08x af4=0x%08x aworld=%08x,%08x,%08x owner=0x%08x owvt=0x%08x a8fn=0x%08x of4=%08x p174=%u p188=0x%08x ob0=%08x ob8=%08x oc0=%08x oc4=%08x oc8=%08x o48=0x%08x o48vt=0x%08x o48f4=0x%08x\n",
                    anchor, avt, af4, aworld[0], aworld[1], aworld[2], owner, owvt, a8fn, of4, p174, p188, ob0, ob8, oc0, oc4, oc8, o48, o48vt, o48f4);
        }
        fprintf(stderr, "QS_MGR mvt=0x%08x cam=0x%08x obj14=0x%08x o30=0x%08x cvt=0x%08x c40=%08x,%08x,%08x c90=%08x,%08x,%08x tgt=%08x,%08x,%08x up=%08x,%08x,%08x c344=0x%08x cvt344=0x%08x ovt=0x%08x o40=%08x,%08x,%08x o90=%08x,%08x,%08x o8=%08x,%08x,%08x o9c=%08x,%08x,%08x\n",
                mvt, mc, mo, m30, cvt, c40[0], c40[1], c40[2], c90[0], c90[1], c90[2],
                ct[0], ct[1], ct[2], cu[0], cu[1], cu[2], c344, cvt344, ovt,
                o40[0], o40[1], o40[2], o90[0], o90[1], o90[2],
                o8[0], o8[1], o8[2], o9c[0], o9c[1], o9c[2]);
        fflush(stderr);
        if (getenv("QS_MGR2") != NULL) {
            static int mgr2_done = 0;
            if (!mgr2_done && mo != 0u) {
                uint32_t oi;
                mgr2_done = 1;
                fprintf(stderr, "QMGR2 slots");
                for (oi = 0x10u; oi <= 0x40u; oi += 4u) {
                    uint32_t sv = 0u;
                    (void)qs_mem_read32(&h->mem, mgr + oi, &sv);
                    fprintf(stderr, " %02x=%08x", (unsigned)oi, (unsigned)sv);
                }
                fprintf(stderr, "\nQOBJ14");
                for (oi = 0u; oi < 0x120u; oi += 4u) {
                    uint32_t sv = 0u;
                    (void)qs_mem_read32(&h->mem, mo + oi, &sv);
                    fprintf(stderr, " %03x=%08x", (unsigned)oi, (unsigned)sv);
                }
                fprintf(stderr, "\nQOBJ30");
                for (oi = 0u; oi < 0x80u; oi += 4u) {
                    uint32_t sv = 0u;
                    (void)qs_mem_read32(&h->mem, m30 + oi, &sv);
                    fprintf(stderr, " %02x=%08x", (unsigned)oi, (unsigned)sv);
                }
                fprintf(stderr, "\n");
                fflush(stderr);
            }
        }
        {
            const char *sv = getenv("QS_SCAN_VT");
            static unsigned long scan_frame = 0ul;
            if (sv != NULL && sv[0] != '\0') {
                unsigned long target = 80ul;
                const char *sf = getenv("QS_SCAN_FRAME");
                if (sf != NULL && sf[0] != '\0') target = strtoul(sf, NULL, 0);
                scan_frame++;
                if (scan_frame == target) {
                    uint32_t want = (uint32_t)strtoul(sv, NULL, 0);
                    uint32_t pi;
                    uint32_t hist = 0u;
                    fprintf(stderr, "QS_SCAN_START vt=0x%08x frame=%lu\n", want, scan_frame);
                    for (pi = 0u; pi < QS_GUEST_PAGE_COUNT; pi++) {
                        uint8_t *pg = h->mem.pages[pi];
                        uint32_t wi;
                        if (pg == NULL) continue;
                        for (wi = 0u; wi < 1024u; wi++) {
                            uint32_t v = (uint32_t)pg[wi * 4u] |
                                ((uint32_t)pg[wi * 4u + 1u] << 8) |
                                ((uint32_t)pg[wi * 4u + 2u] << 16) |
                                ((uint32_t)pg[wi * 4u + 3u] << 24);
                            if (v == want) {
                                fprintf(stderr, "QS_SCAN_HIT addr=0x%08x\n",
                                        (unsigned)((pi << 12) + wi * 4u));
                                if (++hist >= 16u) break;
                            }
                        }
                        if (hist >= 16u) break;
                    }
                    fprintf(stderr, "QS_SCAN_DONE hits=%u\n", (unsigned)hist);
                    fflush(stderr);
                }
            }
        }
    }
    {
        const char *cmg_env = getenv("QS_DUMP_CMD_MGR");
        if (cmg_env != NULL && cmg_env[0] != '\0') {
            static unsigned long cmg_n = 0ul;
            unsigned long cmg_max = strtoul(cmg_env, NULL, 0);
            cmg_n++;
            if (cmg_max == 0ul || cmg_n <= cmg_max) {
                uint32_t mgr = 0x00ed1040u, root = 0u, ui = 0u;
                uint32_t stack[64];
                int sp_n = 0;
                int keys = 0;
                (void)qs_mem_read32(&h->mem, mgr + 0x14u, &root);
                if (root != 0u && root < 0xf0000000u && (root & 3u) == 0u) {
                    uint32_t cur = root;
                    uint32_t guard = 0u;
                    fprintf(stderr, "QS_CMG n=%lu root=%08x", cmg_n, (unsigned)root);
                    while ((cur != 0u || sp_n > 0) && guard++ < 128u) {
                        while (cur != 0u && sp_n < 64 && guard++ < 128u) {
                            stack[sp_n++] = cur;
                            if (qs_mem_read32(&h->mem, cur + 0xcu, &cur) != QS_OK) { cur = 0u; break; }
                        }
                        if (sp_n <= 0) break;
                        cur = stack[--sp_n];
                        {
                            uint32_t key = 0u, head = 0u, e = 0u, ei = 0u;
                            if (qs_mem_read32(&h->mem, cur + 0x10u, &key) == QS_OK &&
                                qs_mem_read32(&h->mem, cur + 0x14u, &head) == QS_OK) {
                                uint32_t sent = cur + 0x14u;
                                fprintf(stderr, " K%u[%08x]=", (unsigned)key, (unsigned)cur);
                                e = head;
                                for (ei = 0u; ei < 8u && e != 0u && e != sent; ei++) {
                                    uint32_t obj = 0u, vt = 0u, fn = 0u, nxt = 0u;
                                    (void)qs_mem_read32(&h->mem, e + 8u, &obj);
                                    if (obj != 0u && obj < 0xf0000000u) {
                                        (void)qs_mem_read32(&h->mem, obj, &vt);
                                        if (vt != 0u && vt < 0xf0000000u)
                                            (void)qs_mem_read32(&h->mem, vt + 8u, &fn);
                                    }
                                    fprintf(stderr, "%s%08x{vt=%08x fn=%08x}", ei ? "," : "",
                                            (unsigned)obj, (unsigned)vt, (unsigned)fn);
                                    if (qs_mem_read32(&h->mem, e, &nxt) != QS_OK) break;
                                    e = nxt;
                                }
                                keys++;
                            }
                            if (qs_mem_read32(&h->mem, cur + 8u, &cur) != QS_OK) cur = 0u;
                        }
                    }
                    fprintf(stderr, " keys=%d\n", keys);
                } else {
                    fprintf(stderr, "QS_CMG n=%lu root=%08x empty\n", cmg_n, (unsigned)root);
                }
                (void)qs_mem_read32(&h->mem, 0x00eed128u, &ui);
                if (ui != 0u && ui < 0xf0000000u) {
                    uint32_t uv = 0u, uw[6] = {0,0,0,0,0,0}, ub = 0u;
                    int wi;
                    (void)qs_mem_read32(&h->mem, ui, &uv);
                    for (wi = 0; wi < 6; wi++)
                        (void)qs_mem_read32(&h->mem, ui + (uint32_t)wi * 4u, &uw[wi]);
                    (void)qs_mem_read8(&h->mem, ui + 0xcu, &ub);
                    fprintf(stderr, "QS_UIMOD n=%lu obj=%08x vt=%08x w0..5=%08x,%08x,%08x,%08x,%08x,%08x b0c=%u\n",
                            cmg_n, (unsigned)ui, (unsigned)uv,
                            (unsigned)uw[0], (unsigned)uw[1], (unsigned)uw[2],
                            (unsigned)uw[3], (unsigned)uw[4], (unsigned)uw[5],
                            (unsigned)ub);
                }
                {
                    uint32_t app = 0x00ecda90u, vapp = 0u, u40 = 0u, sub = 0u, vt40 = 0u, vtsub = 0u;
                    uint32_t fn0 = 0u, fn4 = 0u, fn8 = 0u, fnc = 0u, fn10 = 0u, w8c = 0u, w30 = 0u, w38 = 0u, w3c = 0u;
                    if (app != 0u && app < 0xf0000000u && (app & 3u) == 0u) {
                        (void)qs_mem_read32(&h->mem, app, &vapp);
                        (void)qs_mem_read32(&h->mem, app + 8u, &w8c);
                        (void)qs_mem_read32(&h->mem, app + 0x30u, &w30);
                        (void)qs_mem_read32(&h->mem, app + 0x38u, &w38);
                        (void)qs_mem_read32(&h->mem, app + 0x3cu, &w3c);
                        (void)qs_mem_read32(&h->mem, app + 0x40u, &u40);
                        if (u40 != 0u && u40 < 0xf0000000u && (u40 & 3u) == 0u) {
                            (void)qs_mem_read32(&h->mem, u40, &vt40);
                            (void)qs_mem_read32(&h->mem, u40 + 4u, &sub);
                            if (sub != 0u && sub < 0xf0000000u && (sub & 3u) == 0u) {
                                (void)qs_mem_read32(&h->mem, sub, &vtsub);
                                if (vtsub != 0u && vtsub < 0xf0000000u && (vtsub & 3u) == 0u) {
                                    (void)qs_mem_read32(&h->mem, vtsub, &fn0);
                                    (void)qs_mem_read32(&h->mem, vtsub + 4u, &fn4);
                                    (void)qs_mem_read32(&h->mem, vtsub + 8u, &fn8);
                                    (void)qs_mem_read32(&h->mem, vtsub + 0xcu, &fnc);
                                    (void)qs_mem_read32(&h->mem, vtsub + 0x10u, &fn10);
                                }
                            }
                        }
                        fprintf(stderr, "QS_UIAPP n=%lu app=%08x vt=%08x w8=%08x w30=%08x w38=%08x w3c=%08x u40=%08x vt40=%08x sub=%08x vtsub=%08x fn=%08x,%08x,%08x,%08x,%08x\n",
                                cmg_n, (unsigned)app, (unsigned)vapp, (unsigned)w8c,
                                (unsigned)w30, (unsigned)w38, (unsigned)w3c, (unsigned)u40,
                                (unsigned)vt40, (unsigned)sub, (unsigned)vtsub,
                                (unsigned)fn0, (unsigned)fn4, (unsigned)fn8, (unsigned)fnc,
                                (unsigned)fn10);
                        {
                            uint32_t scrp = 0u;
                            int si;
                            (void)qs_mem_read32(&h->mem, app + 0xcu, &scrp);
                            if (scrp != 0u && scrp < 0xf0000000u && (scrp & 3u) == 0u) {
                                fprintf(stderr, "QS_SCR n=%lu ptr=%08x", cmg_n, (unsigned)scrp);
                                for (si = 0; si < 46; si++) {
                                    uint32_t sp = 0u, svt = 0u;
                                    if (qs_mem_read32(&h->mem, scrp + (uint32_t)si * 4u, &sp) != QS_OK) break;
                                    if (sp != 0u && sp < 0xf0000000u && (sp & 3u) == 0u) {
                                        (void)qs_mem_read32(&h->mem, sp, &svt);
                                        fprintf(stderr, " %d:%08x:%08x", si, (unsigned)sp, (unsigned)svt);
                                    }
                                }
                                fprintf(stderr, "\n");
                            } else {
                                fprintf(stderr, "QS_SCR n=%lu ptr=%08x invalid\n", cmg_n, (unsigned)scrp);
                            }
                        }
                    }
                    if (ui != 0u && ui < 0xf0000000u) {
                        uint32_t slots = 0u;
                        int si;
                        (void)qs_mem_read32(&h->mem, ui + 4u, &slots);
                        if (slots != 0u && slots < 0xf0000000u && (slots & 3u) == 0u) {
                            for (si = 0; si < 4; si++) {
                                uint32_t s = slots + (uint32_t)si * 0x2cu;
                                uint32_t w[12] = {0};
                                int wj;
                                for (wj = 0; wj < 12; wj++)
                                    (void)qs_mem_read32(&h->mem, s + (uint32_t)wj * 4u, &w[wj]);
                                fprintf(stderr, "QS_SLOT n=%lu i=%d w=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
                                        cmg_n, si, (unsigned)w[0], (unsigned)w[1], (unsigned)w[2],
                                        (unsigned)w[3], (unsigned)w[4], (unsigned)w[5], (unsigned)w[6],
                                        (unsigned)w[7], (unsigned)w[8], (unsigned)w[9], (unsigned)w[10]);
                            }
                        }
                    }
                }
                fflush(stderr);
            }
        }
        {
            const char *fte = getenv("QS_FORCE_TOUCH_ENABLE");
            if (fte != NULL && fte[0] != '\0') {
                static unsigned long fte_n = 0ul;
                unsigned long from = strtoul(fte, NULL, 0);
                uint32_t fui = 0u;
                fte_n++;
                if (from == 0ul || fte_n >= from) {
                    (void)qs_mem_read32(&h->mem, 0x00eed128u, &fui);
                    if (fui >= 0x1000u && fui < 0xf0000000u && (fui & 3u) == 0u) {
                        (void)qs_mem_write8(&h->mem, fui + 0xcu, 1u);
                    }
                }
            }
        }
    }
    {
        const char *wo = getenv("QS_WATCH_OBJ");
        if (wo != NULL && wo[0] != '\0') {
            static unsigned long wof_n = 0ul;
            char wbuf[128];
            char *wtok;
            wof_n++;
            if (strlen(wo) < sizeof wbuf) {
                strcpy(wbuf, wo);
                for (wtok = strtok(wbuf, ", "); wtok != NULL; wtok = strtok(NULL, ", ")) {
                    uint32_t wo_obj = (uint32_t)strtoul(wtok, NULL, 16);
                    uint32_t wo_vt = 0u, wo_w1 = 0u, wo_w9 = 0u, wo_cid = 0u, wo_par = 0u;
                    uint32_t wo_fl = 0u, wo_m[6];
                    float wo_f[6];
                    unsigned wo_k;
                    (void)qs_mem_read32(&h->mem, wo_obj, &wo_vt);
                    (void)qs_mem_read32(&h->mem, wo_obj + 4u, &wo_w1);
                    (void)qs_mem_read32(&h->mem, wo_obj + 0x24u, &wo_w9);
                    (void)qs_mem_read32(&h->mem, wo_obj + 0x30u, &wo_cid);
                    (void)qs_mem_read32(&h->mem, wo_obj + 0x38u, &wo_par);
                    (void)qs_mem_read32(&h->mem, wo_obj + 0x8cu, &wo_fl);
                    for (wo_k = 0u; wo_k < 6u; wo_k++) {
                        (void)qs_mem_read32(&h->mem, wo_obj + 0x70u + wo_k * 4u, &wo_m[wo_k]);
                        memcpy(&wo_f[wo_k], &wo_m[wo_k], 4u);
                    }
                    fprintf(stderr, "QS_WOBJ f=%lu obj=%08x vt=%08x w1=%08x w9=%08x cid=%08x par=%08x fl8c=%08x M=(%.4f %.4f %.4f | %.4f %.4f %.4f)\n",
                            wof_n, (unsigned)wo_obj, (unsigned)wo_vt, (unsigned)wo_w1, (unsigned)wo_w9,
                            (unsigned)wo_cid, (unsigned)wo_par, (unsigned)wo_fl,
                            (double)wo_f[0], (double)wo_f[1], (double)wo_f[2],
                            (double)wo_f[3], (double)wo_f[4], (double)wo_f[5]);
                }
            }
        }
    }
    {
        const char *tlp = getenv("QS_TL_PROBE");
        if (tlp != NULL && tlp[0] != '\0') {
            const char *tl_from = getenv("QS_TL_FROM");
            unsigned long tl_min = tl_from != NULL ? strtoul(tl_from, NULL, 0) : 1ul;
            if (g_host_frame_index >= tl_min) {
                uint32_t tc = 0x00ecc090u, ts = 0x00ed0020u;
                uint32_t tc48 = 0u, tcp8 = 0u, tc50 = 0u, tc54 = 0u, tmgr = 0u;
                uint32_t tkw[6], tnw[8];
                uint32_t tnode = 0u, tret = 0u, tr8 = 0u, tst = 0xffffffffu;
                uint32_t tb0 = 0u, tb64 = 0u;
                uint32_t tnb4 = 0u, tnb8 = 0u, t89 = 0u, tf9 = 0u, tov = 0u;
                uint32_t tovt = 0u, tovfp = 0u;
                uint32_t tn188 = 0u, tdrv = 0u, tdrvvt = 0u, tdrv18 = 0u, tdrv1c = 0u, tdrv20 = 0u, tdrv34 = 0u;
                uint32_t tt10 = 0u, tt58 = 0u, tt64 = 0u, tt6c = 0u;
                int t89st = 0, tf9st = 0, tovst = 0;
                unsigned ti;
                QsCpu saved = h->cpu;
                for (ti = 0u; ti < 6u; ti++) tkw[ti] = 0u;
                for (ti = 0u; ti < 8u; ti++) tnw[ti] = 0u;
                (void)qs_mem_read8(&h->mem, tc + 0x48u, &tc48);
                (void)qs_mem_read32(&h->mem, tc + 8u, &tcp8);
                (void)qs_mem_read32(&h->mem, tc + 0x50u, &tc50);
                (void)qs_mem_read32(&h->mem, tc + 0x54u, &tc54);
                (void)qs_mem_read32(&h->mem, 0x00f04e60u, &tmgr);
                for (ti = 0u; ti < 6u; ti++) {
                    (void)qs_mem_read32(&h->mem, ts + 0x9cu + ti * 4u, &tkw[ti]);
                }
                {
                    uint32_t tc9c = 0u, tc98 = 0u, tc10 = 0u, tc14 = 0u, tc18 = 0u;
                    uint32_t ts2d = 0u, ts80 = 0u, ts9c_sc0 = 0u, ts9c_sc1 = 0u, ts9c_sc2 = 0u;
                    uint32_t ts94p = 0u, ts94len = 0u, ts98p = 0u, ts98len = 0u;
                    char ts94s[33], ts98s[33];
                    unsigned tsi;
                    (void)qs_mem_read32(&h->mem, tc + 0x98u, &tc98);
                    (void)qs_mem_read32(&h->mem, tc + 0x9cu, &tc9c);
                    (void)qs_mem_read32(&h->mem, tc + 0x10u, &tc10);
                    (void)qs_mem_read32(&h->mem, tc + 0x14u, &tc14);
                    (void)qs_mem_read32(&h->mem, tc + 0x18u, &tc18);
                    (void)qs_mem_read8(&h->mem, ts + 0x2du, &ts2d);
                    (void)qs_mem_read32(&h->mem, ts + 0x80u, &ts80);
                    (void)qs_mem_read8(&h->mem, ts + 0xc0u, &ts9c_sc0);
                    (void)qs_mem_read8(&h->mem, ts + 0xc1u, &ts9c_sc1);
                    (void)qs_mem_read8(&h->mem, ts + 0xc2u, &ts9c_sc2);
                    ts94p = 0u; ts98p = 0u;
                    (void)qs_mem_read32(&h->mem, ts + 0x94u, &ts94p);
                    (void)qs_mem_read32(&h->mem, ts + 0x98u, &ts98p);
                    ts94s[0] = '\0'; ts98s[0] = '\0'; ts94len = 0u; ts98len = 0u;
                    if (ts94p >= 0x1000u && ts94p < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, ts94p - 12u, &ts94len);
                        for (tsi = 0u; tsi < 32u; tsi++) {
                            uint32_t tb = 0u;
                            if (tsi >= ts94len) break;
                            if (qs_mem_read8(&h->mem, ts94p + tsi, &tb) != QS_OK) break;
                            ts94s[tsi] = (tb >= 32u && tb < 127u) ? (char)tb : '.';
                            ts94s[tsi + 1u] = '\0';
                        }
                    }
                    if (ts98p >= 0x1000u && ts98p < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, ts98p - 12u, &ts98len);
                        for (tsi = 0u; tsi < 32u; tsi++) {
                            uint32_t tb = 0u;
                            if (tsi >= ts98len) break;
                            if (qs_mem_read8(&h->mem, ts98p + tsi, &tb) != QS_OK) break;
                            ts98s[tsi] = (tb >= 32u && tb < 127u) ? (char)tb : '.';
                            ts98s[tsi + 1u] = '\0';
                        }
                    }
                    fprintf(stderr, "QS_TLPC f=%lu c48=%u cp8=%08x c50=%08x c54=%08x c98=%08x c9c=%08x mgr=%08x kw=%08x,%08x,%08x,%08x,%08x,%08x s2d=%u s80=%08x sc=%u.%u.%u s94=%08x.%u.%s s98=%08x.%u.%s tc10=%08x tc14=%08x tc18=%08x mgr48=%u\n",
                            g_host_frame_index, (unsigned)tc48, (unsigned)tcp8,
                            (unsigned)tc50, (unsigned)tc54, (unsigned)tc98,
                            (unsigned)tc9c, (unsigned)tmgr,
                            (unsigned)tkw[0], (unsigned)tkw[1], (unsigned)tkw[2],
                            (unsigned)tkw[3], (unsigned)tkw[4], (unsigned)tkw[5],
                            (unsigned)ts2d, (unsigned)ts80,
                            (unsigned)ts9c_sc0, (unsigned)ts9c_sc1, (unsigned)ts9c_sc2,
                            (unsigned)ts94p, (unsigned)ts94len, ts94s,
                            (unsigned)ts98p, (unsigned)ts98len, ts98s,
                            (unsigned)tc10, (unsigned)tc14, (unsigned)tc18, (unsigned)tc48);
                    fflush(stderr);
                }
                if (tmgr != 0u && tmgr < 0xf0000000u) {
                    h->cpu.r[0] = tmgr;
                    h->cpu.r[1] = ts + 0x9cu;
                    h->cpu.r[14] = 0u;
                    tst = qs_host_call(h, 0xb25b70u, 300000u, NULL);
                    tnode = h->cpu.r[0];
                    if (tst == QS_OK && tnode >= 0x1000u && tnode < 0xf0000000u) {
                        for (ti = 0u; ti < 8u; ti++) {
                            (void)qs_mem_read32(&h->mem, tnode + ti * 4u, &tnw[ti]);
                        }
                        (void)qs_mem_read8(&h->mem, tnode + 0xb0u, &tb0);
                        (void)qs_mem_read8(&h->mem, tnode + 0x64u, &tb64);
                        (void)qs_mem_read32(&h->mem, tnode + 0x1cu, &tnw[2]);
                        (void)qs_mem_read32(&h->mem, tnode + 0x20u, &tnw[3]);
                        (void)qs_mem_read32(&h->mem, tnode + 0xacu, &tnw[4]);
                        (void)qs_mem_read32(&h->mem, tnode + 0x150u, &tnw[5]);
                        tnw[6] = tb64;
                        (void)qs_mem_read32(&h->mem, tnode + 0u, &tnw[7]);
                        (void)qs_mem_read32(&h->mem, tnode + 0xb4u, &tnb4);
                        (void)qs_mem_read32(&h->mem, tnode + 0xb8u, &tnb8);
                        (void)qs_mem_read32(&h->mem, tnode + 0x188u, &tn188);
                        (void)qs_mem_read32(&h->mem, tnode + 0x154u, &tdrv);
                        if (tdrv >= 0x1000u && tdrv < 0xf0000000u) {
                            (void)qs_mem_read32(&h->mem, tdrv, &tdrvvt);
                            if (tdrvvt >= 0x1000u && tdrvvt < 0xf0000000u) {
                                (void)qs_mem_read32(&h->mem, tdrvvt + 0x18u, &tdrv18);
                                (void)qs_mem_read32(&h->mem, tdrvvt + 0x1cu, &tdrv1c);
                                (void)qs_mem_read32(&h->mem, tdrvvt + 0x20u, &tdrv20);
                                (void)qs_mem_read32(&h->mem, tdrvvt + 0x34u, &tdrv34);
                            }
                        }
                        if (tnw[5] >= 0x1000u && tnw[5] < 0xf0000000u) {
                            (void)qs_mem_read32(&h->mem, tnw[5] + 0x10u, &tt10);
                            (void)qs_mem_read32(&h->mem, tnw[5] + 0x58u, &tt58);
                            (void)qs_mem_read32(&h->mem, tnw[5] + 0x64u, &tt64);
                            (void)qs_mem_read32(&h->mem, tnw[5] + 0x6cu, &tt6c);
                        }
                    }
                    h->cpu.r[0] = tmgr;
                    h->cpu.r[1] = ts + 0x9cu;
                    h->cpu.r[14] = 0u;
                    (void)qs_host_call(h, 0xb227ecu, 300000u, NULL);
                    tret = h->cpu.r[0];
                    h->cpu.r[0] = tc;
                    h->cpu.r[1] = ts + 0x9cu;
                    h->cpu.r[14] = 0u;
                    (void)qs_host_call(h, 0x8880cu, 300000u, NULL);
                    tr8 = h->cpu.r[0];
                    h->cpu.r[0] = tc;
                    h->cpu.r[1] = ts + 0x9cu;
                    h->cpu.r[14] = 0u;
                    t89st = qs_host_call(h, 0x88960u, 300000u, NULL);
                    t89 = h->cpu.r[0];
                    h->cpu.r[0] = ts;
                    h->cpu.r[1] = 0u;
                    h->cpu.r[14] = 0u;
                    tf9st = qs_host_call(h, 0xf0900u, 300000u, NULL);
                    tf9 = h->cpu.r[0];
                    if (tnw[5] >= 0x1000u && tnw[5] < 0xf0000000u) {
                        uint32_t tvf = 0u;
                        (void)qs_mem_read32(&h->mem, tnw[5], &tovt);
                        if (tovt >= 0x1000u && tovt < 0xf0000000u) {
                            (void)qs_mem_read32(&h->mem, tovt + 0x20u, &tovfp);
                            (void)qs_mem_read32(&h->mem, tovt + 0x0cu, &tvf);
                            if (tovfp >= 0x1000u && tovfp < 0xf0000000u) {
                                h->cpu.r[0] = tnw[5];
                                h->cpu.r[1] = 0u;
                                h->cpu.r[2] = 0u;
                                h->cpu.r[3] = 0u;
                                h->cpu.r[14] = 0u;
                                tovst = qs_host_call(h, tovfp, 300000u, NULL);
                                tov = h->cpu.r[0];
                            }
                            (void)tvf;
                        }
                    }
                }
                h->cpu = saved;
                fprintf(stderr, "QS_TLP f=%lu c48=%u cp8=%08x c50=%08x c54=%08x mgr=%08x kw=%08x,%08x,%08x,%08x,%08x,%08x st=%x node=%08x nb4=%08x nb8=%08x n1c=%08x n20=%08x nac=%08x n150=%08x nvt=%08x n64=%u nb0=%u rt=%08x r8=%08x\n",
                        tlp != NULL ? g_host_frame_index : g_host_frame_index,                        (unsigned)tc48, (unsigned)tcp8, (unsigned)tc50, (unsigned)tc54,
                        (unsigned)tmgr,
                        (unsigned)tkw[0], (unsigned)tkw[1], (unsigned)tkw[2],
                        (unsigned)tkw[3], (unsigned)tkw[4], (unsigned)tkw[5],
                        (unsigned)tst, (unsigned)tnode,
                        (unsigned)tnw[0], (unsigned)tnw[1], (unsigned)tnw[2],
                        (unsigned)tnw[3], (unsigned)tnw[4], (unsigned)tnw[5],
                        (unsigned)tnw[7], (unsigned)tnw[6], (unsigned)tb0,
                        (unsigned)tret, (unsigned)tr8);
                fprintf(stderr, "QS_TLP2 f=%lu nb4=%08x nb8=%08x st89=%d r89=%08x stf9=%d rf9=%08x ovt=%08x ovfp=%08x stov=%d rov=%08x\n",
                        g_host_frame_index, (unsigned)tnb4, (unsigned)tnb8,
                        t89st, (unsigned)t89, tf9st, (unsigned)tf9,
                        (unsigned)tovt, (unsigned)tovfp, tovst, (unsigned)tov);
                fprintf(stderr, "QS_TLP3 f=%lu n188=%08x drv=%08x drvvt=%08x d18=%08x d1c=%08x d20=%08x d34=%08x t10=%08x t58=%08x t64=%08x t6c=%08x\n",
                        g_host_frame_index, (unsigned)tn188, (unsigned)tdrv,
                        (unsigned)tdrvvt, (unsigned)tdrv18, (unsigned)tdrv1c,
                        (unsigned)tdrv20, (unsigned)tdrv34, (unsigned)tt10,
                        (unsigned)tt58, (unsigned)tt64, (unsigned)tt6c);
                fflush(stderr);
            }
        }
    }
    {
        const char *tlro = getenv("QS_TL_RO");
        if (tlro != NULL && tlro[0] != '\0') {
            const char *ro_from = getenv("QS_TL_RO_FROM");
            unsigned long ro_min = ro_from != NULL ? strtoul(ro_from, NULL, 0) : 1ul;
            if (g_host_frame_index >= ro_min) {
                uint32_t ts = 0x00ed0020u;
                uint32_t s10 = 0u, s1a = 0u, s2c = 0u, s2d = 0u, s3c = 0u;
                uint32_t s80 = 0u, s84 = 0u, sbc = 0u, s94p = 0u, s98p = 0u;
                uint32_t c0 = 0u, c1 = 0u, c2 = 0u;
                uint32_t v80 = 0u, v84 = 0u, m80 = 0u, m84 = 0u;
                uint32_t w9c[6];
                uint32_t b80[8], b84[8];
                unsigned i;
                for (i = 0u; i < 6u; i++) w9c[i] = 0u;
                for (i = 0u; i < 8u; i++) { b80[i] = 0u; b84[i] = 0u; }
                (void)qs_mem_read32(&h->mem, ts + 0x10u, &s10);
                (void)qs_mem_read8(&h->mem, ts + 0x1au, &s1a);
                (void)qs_mem_read8(&h->mem, ts + 0x2cu, &s2c);
                (void)qs_mem_read8(&h->mem, ts + 0x2du, &s2d);
                (void)qs_mem_read32(&h->mem, ts + 0x3cu, &s3c);
                (void)qs_mem_read32(&h->mem, ts + 0x80u, &s80);
                (void)qs_mem_read32(&h->mem, ts + 0x84u, &s84);
                (void)qs_mem_read32(&h->mem, ts + 0xbcu, &sbc);
                (void)qs_mem_read32(&h->mem, ts + 0x94u, &s94p);
                (void)qs_mem_read32(&h->mem, ts + 0x98u, &s98p);
                (void)qs_mem_read8(&h->mem, ts + 0xc0u, &c0);
                (void)qs_mem_read8(&h->mem, ts + 0xc1u, &c1);
                (void)qs_mem_read8(&h->mem, ts + 0xc2u, &c2);
                for (i = 0u; i < 6u; i++)
                    (void)qs_mem_read32(&h->mem, ts + 0x9cu + i * 4u, &w9c[i]);
                if (s80 >= 0x1000u && s80 < 0xf0000000u) {
                    (void)qs_mem_read32(&h->mem, s80, &v80);
                    if (v80 >= 0x1000u && v80 < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, v80 + 0x50u, &m80);
                    }
                    for (i = 0u; i < 8u; i++)
                        (void)qs_mem_read32(&h->mem, s80 + i * 4u, &b80[i]);
                }
                if (s84 >= 0x1000u && s84 < 0xf0000000u) {
                    (void)qs_mem_read32(&h->mem, s84, &v84);
                    if (v84 >= 0x1000u && v84 < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, v84 + 0x50u, &m84);
                    }
                    for (i = 0u; i < 8u; i++)
                        (void)qs_mem_read32(&h->mem, s84 + i * 4u, &b84[i]);
                }
                fprintf(stderr, "QS_TLRO f=%lu s10=%u sb=%u.%u.%u.%u s2c=%u s2d=%u s3c=%08x s80=%08x v80=%08x m80=%08x s84=%08x v84=%08x m84=%08x sbc=%08x s94=%08x s98=%08x kw=%08x,%08x,%08x,%08x,%08x,%08x\n",
                        g_host_frame_index, (unsigned)s10, (unsigned)s1a,
                        (unsigned)c0, (unsigned)c1, (unsigned)c2,
                        (unsigned)s2c, (unsigned)s2d, (unsigned)s3c,
                        (unsigned)s80, (unsigned)v80, (unsigned)m80,
                        (unsigned)s84, (unsigned)v84, (unsigned)m84,
                        (unsigned)sbc, (unsigned)s94p, (unsigned)s98p,
                        (unsigned)w9c[0], (unsigned)w9c[1], (unsigned)w9c[2],
                        (unsigned)w9c[3], (unsigned)w9c[4], (unsigned)w9c[5]);
                fprintf(stderr, "QS_TLRO80 f=%lu w=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
                        g_host_frame_index, (unsigned)b80[0], (unsigned)b80[1],
                        (unsigned)b80[2], (unsigned)b80[3], (unsigned)b80[4],
                        (unsigned)b80[5], (unsigned)b80[6], (unsigned)b80[7]);
                fprintf(stderr, "QS_TLRO84 f=%lu w=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
                        g_host_frame_index, (unsigned)b84[0], (unsigned)b84[1],
                        (unsigned)b84[2], (unsigned)b84[3], (unsigned)b84[4],
                        (unsigned)b84[5], (unsigned)b84[6], (unsigned)b84[7]);
                fflush(stderr);
            }
        }
    }
    if (getenv("QS_FRAME_DIAG") != NULL) {
        static unsigned long fdiag_n = 0ul;
        uint32_t stv = 0u, mgr = 0x00ecd190u, gval = 0u;
        uint32_t mvt = 0u, mc = 0u, mo = 0u, m10 = 0u, m14 = 0u, m18 = 0u, m38 = 0u;
        uint32_t m50 = 0u, m54 = 0u, m58 = 0u, m90 = 0u, m94 = 0u, ma0 = 0u, mdc = 0u;
        uint32_t ovt = 0u, otgt = 0u, o174 = 0u, o188 = 0u;
        uint32_t opos0 = 0u, opos1 = 0u, opos2 = 0u, o5c = 0u, o60 = 0u, o40 = 0u, o27c = 0u;
        uint32_t cvt = 0u, ctx0 = 0u, ctx1 = 0u, ctx2 = 0u, ceye0 = 0u, ceye1 = 0u, ceye2 = 0u;
        uint32_t cfov = 0u, casp = 0u, cfar = 0u, cnear = 0u, viewnz = 0u, i;
        uint32_t del = 0u, disa = 0u, dfg = 0u, dep = 0u, danim = 0u;
        uint32_t dinlink = 0u, den = 0u, dloop = 0u, dupd = 0u;
        float dummy = 0.0f;
        (void)dummy;
        fdiag_n++;
        (void)qs_mem_read32(&h->mem, 0x00eecf80u, &stv);
        (void)qs_mem_read32(&h->mem, 0x00eeb95cu, &gval);
        if (h->foundation_initialized) {
            del = h->foundation.ui_delegate;
        }
        if (del != 0u) {
            (void)qs_mem_read32(&h->mem, del, &disa);
            (void)qs_mem_read8(&h->mem, del + 0x40u, &dfg);
            (void)qs_mem_read8(&h->mem, del + 0x41u, &dep);
            (void)qs_mem_read8(&h->mem, del + 0x1cu, &danim);
            (void)qs_mem_read8(&h->mem, del + 0x60u, &dinlink);
            (void)qs_mem_read8(&h->mem, del + 0x61u, &den);
            (void)qs_mem_read8(&h->mem, del + 0xbcu, &dloop);
            (void)qs_mem_read32(&h->mem, del + 0x20u, &dupd);
        }
        (void)qs_mem_read32(&h->mem, mgr + 0u, &mvt);
        (void)qs_mem_read32(&h->mem, mgr + 0xcu, &mc);
        (void)qs_mem_read32(&h->mem, mgr + 0x10u, &m10);
        (void)qs_mem_read32(&h->mem, mgr + 0x14u, &m14);
        (void)qs_mem_read32(&h->mem, mgr + 0x18u, &m18);
        (void)qs_mem_read32(&h->mem, mgr + 0x38u, &m38);
        (void)qs_mem_read32(&h->mem, mgr + 0x50u, &m50);
        (void)qs_mem_read32(&h->mem, mgr + 0x54u, &m54);
        (void)qs_mem_read32(&h->mem, mgr + 0x58u, &m58);
        (void)qs_mem_read32(&h->mem, mgr + 0x90u, &m90);
        (void)qs_mem_read32(&h->mem, mgr + 0x94u, &m94);
        (void)qs_mem_read32(&h->mem, mgr + 0xa0u, &ma0);
        (void)qs_mem_read32(&h->mem, mgr + 0xdcu, &mdc);
        mo = m14;
        if (mo != 0u) {
            (void)qs_mem_read32(&h->mem, mo + 0u, &ovt);
            (void)qs_mem_read32(&h->mem, mo + 4u, &otgt);
            (void)qs_mem_read32(&h->mem, mo + 0x174u, &o174);
            (void)qs_mem_read32(&h->mem, mo + 0x188u, &o188);
            (void)qs_mem_read32(&h->mem, mo + 0x9cu, &opos0);
            (void)qs_mem_read32(&h->mem, mo + 0xa0u, &opos1);
            (void)qs_mem_read32(&h->mem, mo + 0xa4u, &opos2);
            (void)qs_mem_read32(&h->mem, mo + 0x5cu, &o5c);
            (void)qs_mem_read32(&h->mem, mo + 0x60u, &o60);
            (void)qs_mem_read32(&h->mem, mo + 0x40u, &o40);
            (void)qs_mem_read32(&h->mem, mo + 0x27cu, &o27c);
        }
        if (mc != 0u) {
            (void)qs_mem_read32(&h->mem, mc + 0u, &cvt);
            (void)qs_mem_read32(&h->mem, mc + 0x10u, &ctx0);
            (void)qs_mem_read32(&h->mem, mc + 0x14u, &ctx1);
            (void)qs_mem_read32(&h->mem, mc + 0x18u, &ctx2);
            (void)qs_mem_read32(&h->mem, mc + 0x10cu, &ceye0);
            (void)qs_mem_read32(&h->mem, mc + 0x110u, &ceye1);
            (void)qs_mem_read32(&h->mem, mc + 0x114u, &ceye2);
            (void)qs_mem_read32(&h->mem, mc + 0x128u, &cfov);
            (void)qs_mem_read32(&h->mem, mc + 0x12cu, &casp);
            (void)qs_mem_read32(&h->mem, mc + 0x130u, &cnear);
            (void)qs_mem_read32(&h->mem, mc + 0x134u, &cfar);
            for (i = 0u; i < 16u; i++) {
                uint32_t v = 0u;
                (void)qs_mem_read32(&h->mem, mc + 0x200u + i * 4u, &v);
                if (v != 0u) viewnz++;
            }
        }
        fprintf(stderr, "QS_FDIAG f=%lu ms=%llu state=%u glb=%08x mvt=%08x cam=%08x act=%08x slot0=%08x anchor=%08x m10=%08x m14=%08x m50=%08x,%08x,%08x m90=%08x m94=%08x ma0=%08x mdc=%08x obj=[vt=%08x tgt=%08x f174=%08x f188=%08x pos=%08x,%08x,%08x f5c=%08x f60=%08x f40=%08x f27c=%08x] cam=[vt=%08x tgtmat=%08x,%08x,%08x eye=%08x,%08x,%08x fov=%08x asp=%08x near=%08x far=%08x viewnz=%u] draws=%u progs=%u obj=%u layout=%u\n",
                fdiag_n, (unsigned long long)now_ms, (unsigned)stv, (unsigned)gval,
                (unsigned)mvt, (unsigned)mc, (unsigned)m14, (unsigned)m18,
                (unsigned)m38, (unsigned)m10, (unsigned)m14,
                (unsigned)m50, (unsigned)m54, (unsigned)m58,
                (unsigned)m90, (unsigned)m94, (unsigned)ma0, (unsigned)mdc,
                (unsigned)ovt, (unsigned)otgt, (unsigned)o174, (unsigned)o188,
                (unsigned)opos0, (unsigned)opos1, (unsigned)opos2,
                (unsigned)o5c, (unsigned)o60, (unsigned)o40, (unsigned)o27c,
                (unsigned)cvt, (unsigned)ctx0, (unsigned)ctx1, (unsigned)ctx2,
                (unsigned)ceye0, (unsigned)ceye1, (unsigned)ceye2,
                (unsigned)cfov, (unsigned)casp, (unsigned)cnear, (unsigned)cfar,
                (unsigned)viewnz, (unsigned)h->gles.draw_calls,
                (unsigned)h->gles.program_creates,
                (unsigned)h->foundation.object_count,
                (unsigned)h->foundation.layout_count);
        fprintf(stderr, "QS_DDIAG f=%lu del=0x%08x isa=0x%08x fg=%u ep=%u anim=%u inlink=%u en=%u loop=%u upd=%u\n",
                fdiag_n, (unsigned)del, (unsigned)disa, (unsigned)dfg,
                (unsigned)dep, (unsigned)danim, (unsigned)dinlink,
                (unsigned)den, (unsigned)dloop, (unsigned)dupd);
        {
            uint32_t g476e = 0u, s1p = 0u, s1f = 0u, s2v = 0u, b48 = 0u;
            uint32_t f185 = 0u, f187 = 0u, f189 = 0u, f18a = 0u;
            uint32_t f838 = 0u, f83c = 0u, eng = g_eng_seen;
            uint32_t e364 = 0u, sub = 0u, r8p = 0u, r5p = 0u;
            uint32_t r5vt = 0u, r5v40 = 0u, s1vt = 0u, s2vt = 0u;
            (void)qs_mem_read8(&h->mem, 0x00eed185u, &f185);
            (void)qs_mem_read8(&h->mem, 0x00eed187u, &f187);
            (void)qs_mem_read8(&h->mem, 0x00eed189u, &f189);
            (void)qs_mem_read8(&h->mem, 0x00eed18au, &f18a);
            (void)qs_mem_read8(&h->mem, 0x00eeb81cu, &g476e);
            (void)qs_mem_read8(&h->mem, 0x00eeb838u, &f838);
            (void)qs_mem_read8(&h->mem, 0x00eeb83cu, &f83c);
            (void)qs_mem_read32(&h->mem, 0x00ece3d0u, &s1vt);
            (void)qs_mem_read32(&h->mem, 0x00ed0020u, &s2vt);
            (void)qs_mem_read32(&h->mem, 0x00ece3d8u, &s1p);
            if (s1p >= 0x1000u && s1p < 0xf0000000u) {
                (void)qs_mem_read32(&h->mem, s1p + 0x1cu, &s1f);
            }
            (void)qs_mem_read32(&h->mem, 0x00ed005cu, &s2v);
            (void)qs_mem_read32(&h->mem, 0x00eecf48u, &b48);
            if (eng >= 0x1000u && eng < 0xf0000000u) {
                (void)qs_mem_read8(&h->mem, eng + 0x364u, &e364);
                (void)qs_mem_read32(&h->mem, eng + 0x32cu, &sub);
                if (sub >= 0x1000u && sub < 0xf0000000u) {
                    (void)qs_mem_read32(&h->mem, sub + 8u, &r8p);
                    (void)qs_mem_read32(&h->mem, sub + 0x10u, &r5p);
                }
                if (r5p >= 0x1000u && r5p < 0xf0000000u) {
                    (void)qs_mem_read32(&h->mem, r5p, &r5vt);
                    if (r5vt >= 0x1000u && r5vt < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, r5vt + 0x40u, &r5v40);
                    }
                }
            }
            fprintf(stderr, "QS_GDIAG f=%lu g476e=%u f185=%u f187=%u f189=%u f18a=%u f838=%u f83c=%u s2v=%08x b48=%08x s1p=%08x s1f=%08x s1vt=%08x s2vt=%08x eng=%08x e364=%u sub=%08x r8=%08x r5=%08x r5vt=%08x r5v40=%08x\n",
                    fdiag_n, (unsigned)g476e, (unsigned)f185, (unsigned)f187,
                    (unsigned)f189, (unsigned)f18a, (unsigned)f838, (unsigned)f83c,
                    (unsigned)s2v, (unsigned)b48,
                    (unsigned)s1p, (unsigned)s1f, (unsigned)s1vt, (unsigned)s2vt,
                    (unsigned)eng, (unsigned)e364, (unsigned)sub, (unsigned)r8p,
                    (unsigned)r5p, (unsigned)r5vt, (unsigned)r5v40);
        }
        {
            uint32_t s48 = 0u, t4c = 0u, s50 = 0u, s54 = 0u, s58 = 0u, s5c = 0u;
            uint32_t c08 = 0u, c0c = 0u, g98 = 0u, g9c = 0u;
            uint32_t nb = 0u, ne = 0u, nl = 0u;
            unsigned ni;
            (void)qs_mem_read32(&h->mem, 0x00eecf48u, &s48);
            (void)qs_mem_read32(&h->mem, 0x00eecf4cu, &t4c);
            (void)qs_mem_read32(&h->mem, 0x00eecf50u, &s50);
            (void)qs_mem_read32(&h->mem, 0x00eecf54u, &s54);
            (void)qs_mem_read32(&h->mem, 0x00eecf58u, &s58);
            (void)qs_mem_read8(&h->mem, 0x00eecf5cu, &s5c);
            (void)qs_mem_read32(&h->mem, 0x00f08e08u, &c08);
            (void)qs_mem_read32(&h->mem, 0x00f08e0cu, &c0c);
            (void)qs_mem_read32(&h->mem, 0x00eed098u, &g98);
            (void)qs_mem_read32(&h->mem, 0x00eed09cu, &g9c);
            (void)qs_mem_read32(&h->mem, 0x00ece3dcu, &nb);
            (void)qs_mem_read32(&h->mem, 0x00ece3e0u, &ne);
            (void)qs_mem_read32(&h->mem, 0x00ece3d8u, &nl);
            fprintf(stderr, "QS_SMDIAG f=%lu st=%u t4c=%u f50=%08x f54=%u f58=%08x f5c=%u c08=%u c0c=%u g98=%08x g9c=%08x nb=%08x ne=%08x nl=%08x\n",
                    fdiag_n, (unsigned)s48, (unsigned)t4c, (unsigned)s50,
                    (unsigned)s54, (unsigned)s58, (unsigned)s5c, (unsigned)c08,
                    (unsigned)c0c, (unsigned)g98, (unsigned)g9c, (unsigned)nb,
                    (unsigned)ne, (unsigned)nl);
            if (nb >= 0x1000u && ne > nb && ne < 0xf0000000u) {
                uint32_t cnt = (ne - nb) / 36u;
                if (cnt > 6u) {
                    cnt = 6u;
                }
                for (ni = 0u; ni < cnt; ni++) {
                    uint32_t na = nb + ni * 36u;
                    uint32_t nw[10];
                    unsigned k;
                    for (k = 0u; k < 10u; k++) {
                        nw[k] = 0u;
                        (void)qs_mem_read32(&h->mem, na + k * 4u, &nw[k]);
                    }
                    fprintf(stderr, "QS_SNODE f=%lu i=%u a=%08x w0=%08x w1=%08x st=%u e1=%u e2=%u d1=%u d2=%u val=%u prop=%u\n",
                            fdiag_n, ni, (unsigned)na, (unsigned)nw[0],
                            (unsigned)nw[1], (unsigned)nw[2], (unsigned)nw[3],
                            (unsigned)nw[4], (unsigned)nw[5], (unsigned)nw[6],
                            (unsigned)nw[7], (unsigned)(nw[8] & 0xffu));
                }
            }
        }
        if (mc != 0u) {
            uint32_t ctrl = 0u, cvt2 = 0u, ctgt2 = 0u, cf4 = 0u, cf5 = 0u;
            uint32_t c18[3] = {0,0,0}, c24[3] = {0,0,0}, c30[3] = {0,0,0};
            uint32_t v1a8[6] = {0,0,0,0,0,0};
            unsigned ci;
            (void)qs_mem_read32(&h->mem, mc + 0x360u, &ctrl);
            if (ctrl >= 0x1000u && ctrl < 0xf0000000u) {
                (void)qs_mem_read32(&h->mem, ctrl + 0u, &cvt2);
                (void)qs_mem_read32(&h->mem, ctrl + 4u, &ctgt2);
                for (ci = 0u; ci < 3u; ci++) {
                    (void)qs_mem_read32(&h->mem, ctrl + 0x18u + ci * 4u, &c18[ci]);
                    (void)qs_mem_read32(&h->mem, ctrl + 0x24u + ci * 4u, &c24[ci]);
                    (void)qs_mem_read32(&h->mem, ctrl + 0x30u + ci * 4u, &c30[ci]);
                }
            }
            (void)qs_mem_read32(&h->mem, mc + 0xf4u, &cf4);
            (void)qs_mem_read32(&h->mem, mc + 0xf4u, &cf5);
            cf5 = (cf5 >> 8) & 0xffu;
            for (ci = 0u; ci < 6u; ci++) {
                (void)qs_mem_read32(&h->mem, mc + 0x1a8u + ci * 4u, &v1a8[ci]);
            }
            fprintf(stderr, "QS_CDIAG f=%lu cam=%08x ctrl=%08x cvt=%08x ctgt=%08x f4=%08x bf5=%02x c18=%08x,%08x,%08x c24=%08x,%08x,%08x c30=%08x,%08x,%08x v1a8=%08x,%08x,%08x,%08x,%08x,%08x\n",
                    fdiag_n, (unsigned)mc, (unsigned)ctrl, (unsigned)cvt2, (unsigned)ctgt2,
                    (unsigned)cf4, (unsigned)cf5,
                    (unsigned)c18[0], (unsigned)c18[1], (unsigned)c18[2],
                    (unsigned)c24[0], (unsigned)c24[1], (unsigned)c24[2],
                    (unsigned)c30[0], (unsigned)c30[1], (unsigned)c30[2],
                    (unsigned)v1a8[0], (unsigned)v1a8[1], (unsigned)v1a8[2],
                    (unsigned)v1a8[3], (unsigned)v1a8[4], (unsigned)v1a8[5]);
            {
                uint32_t me4 = 0u, me4vt = 0u, me4eye0 = 0u, me4eye1 = 0u, me4eye2 = 0u;
                uint32_t me4ctrl = 0u, me4f5 = 0u, me4nz = 0u, vi;
                (void)qs_mem_read32(&h->mem, 0x00ecd190u + 0xe4u, &me4);
                if (me4 >= 0x1000u && me4 < 0xf0000000u) {
                    (void)qs_mem_read32(&h->mem, me4 + 0u, &me4vt);
                    (void)qs_mem_read32(&h->mem, me4 + 0x10cu, &me4eye0);
                    (void)qs_mem_read32(&h->mem, me4 + 0x110u, &me4eye1);
                    (void)qs_mem_read32(&h->mem, me4 + 0x114u, &me4eye2);
                    (void)qs_mem_read32(&h->mem, me4 + 0x360u, &me4ctrl);
                    (void)qs_mem_read32(&h->mem, me4 + 0xf4u, &me4f5);
                    me4f5 = (me4f5 >> 8) & 0xffu;
                    for (vi = 0u; vi < 16u; vi++) {
                        uint32_t vv = 0u;
                        (void)qs_mem_read32(&h->mem, me4 + 0x200u + vi * 4u, &vv);
                        if (vv != 0u) me4nz++;
                    }
                }
                fprintf(stderr, "QS_CDIAG2 f=%lu me4=%08x me4vt=%08x me4f5=%02x me4eye=%08x,%08x,%08x me4ctrl=%08x me4vnz=%u\n",
                        fdiag_n, (unsigned)me4, (unsigned)me4vt, (unsigned)me4f5,
                        (unsigned)me4eye0, (unsigned)me4eye1, (unsigned)me4eye2,
                        (unsigned)me4ctrl, (unsigned)me4nz);
            }
            {
                uint32_t ce8 = 0u, ce8vt = 0u, cnode = 0u, cnvt = 0u;
                uint32_t cw[16] = {0}, cmw[16] = {0};
                unsigned wi;
                (void)qs_mem_read32(&h->mem, mc + 0xe8u, &ce8);
                if (ce8 >= 0x1000u && ce8 < 0xf0000000u) {
                    (void)qs_mem_read32(&h->mem, ce8 + 0u, &ce8vt);
                    (void)qs_mem_read32(&h->mem, ce8 + 0x10u, &cnode);
                    if (cnode >= 0x1000u && cnode < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, cnode + 0u, &cnvt);
                        for (wi = 0u; wi < 16u; wi++) {
                            (void)qs_mem_read32(&h->mem, cnode + wi * 4u, &cw[wi]);
                        }
                    }
                }
                for (wi = 0u; wi < 16u; wi++) {
                    (void)qs_mem_read32(&h->mem, mc + 0x10u + wi * 4u, &cmw[wi]);
                }
                fprintf(stderr, "QS_CDIAG3 f=%lu mc=%08x ce8=%08x ce8vt=%08x cnode=%08x cnvt=%08x cnode0..15=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x cmat=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
                        fdiag_n, (unsigned)mc, (unsigned)ce8, (unsigned)ce8vt,
                        (unsigned)cnode, (unsigned)cnvt,
                        (unsigned)cw[0], (unsigned)cw[1], (unsigned)cw[2], (unsigned)cw[3],
                        (unsigned)cw[4], (unsigned)cw[5], (unsigned)cw[6], (unsigned)cw[7],
                        (unsigned)cw[8], (unsigned)cw[9], (unsigned)cw[10], (unsigned)cw[11],
                        (unsigned)cw[12], (unsigned)cw[13], (unsigned)cw[14], (unsigned)cw[15],
                        (unsigned)cmw[0], (unsigned)cmw[1], (unsigned)cmw[2], (unsigned)cmw[3],
                        (unsigned)cmw[4], (unsigned)cmw[5], (unsigned)cmw[6], (unsigned)cmw[7],
                        (unsigned)cmw[8], (unsigned)cmw[9], (unsigned)cmw[10], (unsigned)cmw[11],
                        (unsigned)cmw[12], (unsigned)cmw[13], (unsigned)cmw[14], (unsigned)cmw[15]);
            }
        }
        {
            const char *cframes = getenv("QS_CAM_DUMP_FRAMES");
            if (cframes != NULL && cframes[0] != '\0' && mc != 0u) {
                const char *cs = cframes;
                int want = 0;
                while (*cs != '\0') {
                    char *ce = NULL;
                    unsigned long fv = strtoul(cs, &ce, 0);
                    if (ce != cs && fv == fdiag_n) {
                        want = 1;
                        break;
                    }
                    if (ce == cs) {
                        break;
                    }
                    cs = ce;
                    while (*cs == ',' || *cs == ' ') {
                        cs++;
                    }
                }
                if (want) {
                    uint32_t coff;
                    for (coff = 0u; coff < 0x600u; coff += 16u) {
                        uint32_t cw4[4] = {0u, 0u, 0u, 0u};
                        float cf4[4];
                        int ci;
                        for (ci = 0; ci < 4; ci++) {
                            (void)qs_mem_read32(&h->mem, mc + coff + (uint32_t)ci * 4u, &cw4[ci]);
                            memcpy(&cf4[ci], &cw4[ci], sizeof(float));
                        }
                        fprintf(stderr, "QS_CAMD f=%lu mc=%08x off=0x%03lx w=%08x,%08x,%08x,%08x f=%.7g,%.7g,%.7g,%.7g\n",
                                fdiag_n, (unsigned)mc, (unsigned long)coff,
                                (unsigned)cw4[0], (unsigned)cw4[1], (unsigned)cw4[2], (unsigned)cw4[3],
                                (double)cf4[0], (double)cf4[1], (double)cf4[2], (double)cf4[3]);
                    }
                    fflush(stderr);
                }
            }
        }
        fflush(stderr);
    }
    {
        const char *smg = getenv("QS_DUMP_SMGR");
        if (smg != NULL && smg[0] != '\0') {
            static unsigned long smn = 0ul;
            unsigned long sm_max = strtoul(smg, NULL, 0);
            const uint32_t smgr = 0x00ecc580u;
            smn++;
            if (sm_max == 0ul || smn <= sm_max) {
                uint32_t hdr[12];
                uint32_t t1l = 0u, t1r = 0u, cnt1 = 0u, ab = 0u, ae = 0u;
                uint32_t t2l = 0u, t2r = 0u, cnt2 = 0u, l0 = 0u, lflag = 0u;
                uint32_t eng = g_eng_seen, e365 = 0u, e366 = 0u, e367 = 0u, e344 = 0u;
                unsigned hi, ti = 0u;
                for (hi = 0u; hi < 12u; hi++) {
                    hdr[hi] = 0u;
                    (void)qs_mem_read32(&h->mem, smgr + 0x2cu + hi * 4u, &hdr[hi]);
                }
                (void)qs_mem_read32(&h->mem, smgr + 0x34u, &t1l);
                (void)qs_mem_read32(&h->mem, smgr + 0x30u, &t1r);
                (void)qs_mem_read32(&h->mem, smgr + 0x3cu, &cnt1);
                (void)qs_mem_read32(&h->mem, smgr + 0x40u, &ab);
                (void)qs_mem_read32(&h->mem, smgr + 0x44u, &ae);
                (void)qs_mem_read32(&h->mem, smgr + 0x5cu, &t2l);
                (void)qs_mem_read32(&h->mem, smgr + 0x58u, &t2r);
                (void)qs_mem_read32(&h->mem, smgr + 0x60u, &cnt2);
                (void)qs_mem_read32(&h->mem, smgr + 0x64u, &l0);
                (void)qs_mem_read8(&h->mem, smgr + 0x84u, &lflag);
                if (eng >= 0x1000u && eng < 0xf0000000u) {
                    (void)qs_mem_read8(&h->mem, eng + 0x365u, &e365);
                    (void)qs_mem_read8(&h->mem, eng + 0x366u, &e366);
                    (void)qs_mem_read8(&h->mem, eng + 0x367u, &e367);
                    (void)qs_mem_read32(&h->mem, eng + 0x344u, &e344);
                }
                fprintf(stderr, "QS_SMGR n=%lu eng=%08x e365=%u.%u.%u e344=%08x cnt1=%u l1=%08x r1=%08x arr=%08x,%08x cnt2=%u l2=%08x r2=%08x l0=%08x flag=%u hdr=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
                        smn, (unsigned)eng, (unsigned)e365, (unsigned)e366, (unsigned)e367, (unsigned)e344,
                        (unsigned)cnt1, (unsigned)t1l, (unsigned)t1r, (unsigned)ab, (unsigned)ae,
                        (unsigned)cnt2, (unsigned)t2l, (unsigned)t2r, (unsigned)l0,
                        (unsigned)lflag, (unsigned)hdr[0], (unsigned)hdr[1],
                        (unsigned)hdr[2], (unsigned)hdr[3], (unsigned)hdr[4],
                        (unsigned)hdr[5], (unsigned)hdr[6], (unsigned)hdr[7],
                        (unsigned)hdr[8], (unsigned)hdr[9], (unsigned)hdr[10],
                        (unsigned)hdr[11]);
                {
                    uint32_t ga = 0u, gb = 0u, gc = 0u, gd = 0u;
                    uint32_t ga_b = 0u, gb_b = 0u, gc_b = 0u, gd_b = 0u;
                    uint32_t p18 = 0u, q1c = 0u, p18_10 = 0u, p18_54 = 0u, q1c_54 = 0u;
                    uint32_t g220 = 0u, g1a4 = 0u, g220_v = 0u, gobj = 0u, gb158 = 0u;
                    uint32_t e3e4 = 0u, st48 = 0u;
                    uint32_t pvt = 0u, pvt8 = 0u, pvt2 = 0u, e360 = 0u, e367b = 0u;
                    uint32_t t332 = 0u, t332v = 0u, t332f = 0u, gbase_v = 0u;
                    (void)qs_mem_read32(&h->mem, 0x00e3c0e0u, &ga);
                    (void)qs_mem_read32(&h->mem, 0x00e3c0e4u, &gb);
                    (void)qs_mem_read32(&h->mem, 0x00e3c0dcu, &gc);
                    (void)qs_mem_read32(&h->mem, 0x00e3c0e8u, &gd);
                    if (ga >= 0x1000u && ga < 0xf0000000u) (void)qs_mem_read8(&h->mem, ga, &ga_b);
                    if (gb >= 0x1000u && gb < 0xf0000000u) (void)qs_mem_read8(&h->mem, gb, &gb_b);
                    if (gc >= 0x1000u && gc < 0xf0000000u) (void)qs_mem_read8(&h->mem, gc, &gc_b);
                    if (gd >= 0x1000u && gd < 0xf0000000u) (void)qs_mem_read8(&h->mem, gd, &gd_b);
                    (void)qs_mem_read32(&h->mem, 0x00eece18u, &p18);
                    if (p18 >= 0x1000u && p18 < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, p18 + 0x10u, &p18_10);
                        (void)qs_mem_read32(&h->mem, p18 + 0x54u, &p18_54);
                        (void)qs_mem_read32(&h->mem, p18, &pvt);
                        if (pvt >= 0x1000u && pvt < 0xf0000000u) {
                            (void)qs_mem_read32(&h->mem, pvt + 0x20u, &pvt8);
                            (void)qs_mem_read32(&h->mem, pvt + 0x08u, &pvt2);
                        }
                    }
                    (void)qs_mem_read32(&h->mem, 0x00eece1cu, &q1c);
                    if (q1c >= 0x1000u && q1c < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, q1c + 0x54u, &q1c_54);
                    }
                    (void)qs_mem_read32(&h->mem, 0x00e3c220u, &g220);
                    (void)qs_mem_read32(&h->mem, 0x00e3c1a4u, &g1a4);
                                        if (g220 >= 0x1000u && g220 < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, g220, &g220_v);
                    }
                    if (g1a4 >= 0x1000u && g1a4 < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, g1a4, &gbase_v);
                        gobj = (gbase_v + 0x1c8u * g220_v) & 0xffffffffu;
                    }
                    if (gobj >= 0x1000u && gobj < 0xf0000000u) {
                        (void)qs_mem_read8(&h->mem, gobj + 0x158u, &gb158);
                    }
                    if (eng >= 0x1000u && eng < 0xf0000000u) {
                        (void)qs_mem_read32(&h->mem, eng + 0x3e4u, &e3e4);
                        (void)qs_mem_read32(&h->mem, eng + 0x360u, &e360);
                        (void)qs_mem_read8(&h->mem, eng + 0x367u, &e367b);
                        (void)qs_mem_read32(&h->mem, eng + 0x32cu, &t332);
                        if (t332 >= 0x1000u && t332 < 0xf0000000u) {
                            (void)qs_mem_read32(&h->mem, t332 + 0x14u, &t332v);
                            if (t332v >= 0x1000u && t332v < 0xf0000000u) {
                                (void)qs_mem_read32(&h->mem, t332v, &t332f);
                                if (t332f >= 0x1000u && t332f < 0xf0000000u) {
                                    uint32_t tt = 0u;
                                    (void)qs_mem_read32(&h->mem, t332f + 0x0cu, &tt);
                                    t332f = tt;
                                }
                            }
                        }
                    }
                    (void)qs_mem_read32(&h->mem, 0x00eecf48u, &st48);
                    fprintf(stderr, "QS_GATE n=%lu a=%08x.%u b=%08x.%u c=%08x.%u d=%08x.%u p18=%08x f10=%08x f54=%08x pvt=%08x pvt8=%08x pvt2=%08x q1c=%08x q54=%08x g220=%08x.%08x g1a4=%08x.%08x obj=%08x gb=%u e3e4=%08x e360=%08x e367=%u st48=%u t332=%08x,%08x,%08x\n",
                            smn, (unsigned)ga, (unsigned)ga_b, (unsigned)gb, (unsigned)gb_b,
                            (unsigned)gc, (unsigned)gc_b, (unsigned)gd, (unsigned)gd_b,
                            (unsigned)p18, (unsigned)p18_10, (unsigned)p18_54,
                            (unsigned)pvt, (unsigned)pvt8, (unsigned)pvt2,
                            (unsigned)q1c, (unsigned)q1c_54,
                            (unsigned)g220, (unsigned)g220_v,
                            (unsigned)g1a4, (unsigned)gbase_v,
                            (unsigned)gobj, (unsigned)gb158,
                            (unsigned)e3e4, (unsigned)e360, (unsigned)e367b,
                            (unsigned)st48, (unsigned)t332, (unsigned)t332v, (unsigned)t332f);
                    {
                        uint32_t s_obj = 0x00ed0020u;
                        uint32_t s10 = 0u, s3c = 0u, s80 = 0u, s9c = 0u, sbc = 0u;
                        uint32_t sb1a = 0u, sbc0 = 0u, sbc1 = 0u, sbc2 = 0u;
                        uint32_t t48 = 0u, t8 = 0u;
                        uint32_t u828 = 0u, u820 = 0u, u824 = 0u, u80c = 0u, u810 = 0u, u814 = 0u, u818 = 0u;
                        uint32_t cf5c = 0u, cf50 = 0u, cf54 = 0u;
                        (void)qs_mem_read32(&h->mem, s_obj + 0x10u, &s10);
                        (void)qs_mem_read32(&h->mem, s_obj + 0x3cu, &s3c);
                        (void)qs_mem_read32(&h->mem, s_obj + 0x80u, &s80);
                        (void)qs_mem_read32(&h->mem, s_obj + 0x9cu, &s9c);
                        (void)qs_mem_read32(&h->mem, s_obj + 0xbcu, &sbc);
                        (void)qs_mem_read8(&h->mem, s_obj + 0x1au, &sb1a);
                        (void)qs_mem_read8(&h->mem, s_obj + 0xc0u, &sbc0);
                        (void)qs_mem_read8(&h->mem, s_obj + 0xc1u, &sbc1);
                        (void)qs_mem_read8(&h->mem, s_obj + 0xc2u, &sbc2);
                        if (s9c >= 0x1000u && s9c < 0xf0000000u) {
                            (void)qs_mem_read8(&h->mem, s9c + 0x48u, &t48);
                            (void)qs_mem_read32(&h->mem, s9c + 0x8u, &t8);
                        }
                        (void)qs_mem_read32(&h->mem, 0x00eeb828u, &u828);
                        (void)qs_mem_read32(&h->mem, 0x00eeb820u, &u820);
                        (void)qs_mem_read8(&h->mem, 0x00eeb824u, &u824);
                        (void)qs_mem_read32(&h->mem, 0x00eeb80cu, &u80c);
                        (void)qs_mem_read32(&h->mem, 0x00eeb810u, &u810);
                        (void)qs_mem_read8(&h->mem, 0x00eeb814u, &u814);
                        (void)qs_mem_read32(&h->mem, 0x00eeb818u, &u818);
                        (void)qs_mem_read8(&h->mem, 0x00eecf5cu, &cf5c);
                        (void)qs_mem_read32(&h->mem, 0x00eecf50u, &cf50);
                        (void)qs_mem_read32(&h->mem, 0x00eecf54u, &cf54);
                        fprintf(stderr, "QS_GATE2 n=%lu s10=%08x s3c=%08x s80=%08x s9c=%08x sbc=%08x sb=%u.%u.%u.%u t48=%u t8=%08x u828=%08x u820=%08x u824=%u u80c=%08x u810=%08x u814=%u u818=%08x cf5c=%u cf50=%08x cf54=%08x\n",
                            smn, (unsigned)s10, (unsigned)s3c, (unsigned)s80,
                            (unsigned)s9c, (unsigned)sbc,
                            (unsigned)sb1a, (unsigned)sbc0, (unsigned)sbc1, (unsigned)sbc2,
                            (unsigned)t48, (unsigned)t8,
                            (unsigned)u828, (unsigned)u820, (unsigned)u824,
                            (unsigned)u80c, (unsigned)u810, (unsigned)u814, (unsigned)u818,
                            (unsigned)cf5c, (unsigned)cf50, (unsigned)cf54);
                    }
                    if (smn >= 100ul && p18 >= 0x1000u && p18 < 0xf0000000u) {
                        uint32_t pw[24];
                        unsigned pwi;
                        for (pwi = 0u; pwi < 24u; pwi++) {
                            pw[pwi] = 0u;
                            (void)qs_mem_read32(&h->mem, p18 + pwi * 4u, &pw[pwi]);
                        }
                        fprintf(stderr, "QS_PDUMP n=%lu p=%08x w=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
                                smn, (unsigned)p18, (unsigned)pw[0], (unsigned)pw[1],
                                (unsigned)pw[2], (unsigned)pw[3], (unsigned)pw[4],
                                (unsigned)pw[5], (unsigned)pw[6], (unsigned)pw[7],
                                (unsigned)pw[8], (unsigned)pw[9], (unsigned)pw[10],
                                (unsigned)pw[11], (unsigned)pw[12], (unsigned)pw[13],
                                (unsigned)pw[14], (unsigned)pw[15], (unsigned)pw[16],
                                (unsigned)pw[17], (unsigned)pw[18], (unsigned)pw[19],
                                (unsigned)pw[20], (unsigned)pw[21], (unsigned)pw[22],
                                (unsigned)pw[23]);
                    }
                        {
                            uint32_t pw2[24];
                            unsigned pwi2;
                            for (pwi2 = 0u; pwi2 < 24u; pwi2++) {
                                pw2[pwi2] = 0u;
                                (void)qs_mem_read32(&h->mem, p18 + 0x60u + pwi2 * 4u, &pw2[pwi2]);
                            }
                            fprintf(stderr, "QS_PDUMP2 n=%lu w=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
                                    smn,
                                    (unsigned)pw2[0],
                                    (unsigned)pw2[1],
                                    (unsigned)pw2[2],
                                    (unsigned)pw2[3],
                                    (unsigned)pw2[4],
                                    (unsigned)pw2[5],
                                    (unsigned)pw2[6],
                                    (unsigned)pw2[7],
                                    (unsigned)pw2[8],
                                    (unsigned)pw2[9],
                                    (unsigned)pw2[10],
                                    (unsigned)pw2[11],
                                    (unsigned)pw2[12],
                                    (unsigned)pw2[13],
                                    (unsigned)pw2[14],
                                    (unsigned)pw2[15],
                                    (unsigned)pw2[16],
                                    (unsigned)pw2[17],
                                    (unsigned)pw2[18],
                                    (unsigned)pw2[19],
                                    (unsigned)pw2[20],
                                    (unsigned)pw2[21],
                                    (unsigned)pw2[22],
                                    (unsigned)pw2[23]);
                        }
                }
                {
                    uint32_t cur = t1l, guard = 0u;
                    while (cur >= 0x1000u && cur < 0xf0000000u && cur != smgr + 0x2cu && ti < 8u && guard++ < 16u) {
                        uint32_t pa = 0u, lc = 0u, rc = 0u, k0 = 0u, k1 = 0u, scr = 0u, vt = 0u;
                        uint32_t s8 = 0u, s10 = 0u, s14 = 0u, s18 = 0u, s1c = 0u, s34 = 0u, s38 = 0u;
                        uint32_t nx = 0u;
                        unsigned ti2 = ti;
                        (void)qs_mem_read32(&h->mem, cur + 4u, &pa);
                        (void)qs_mem_read32(&h->mem, cur + 8u, &lc);
                        (void)qs_mem_read32(&h->mem, cur + 0xcu, &rc);
                        (void)qs_mem_read32(&h->mem, cur + 0x10u, &k0);
                        (void)qs_mem_read32(&h->mem, cur + 0x14u, &k1);
                        (void)qs_mem_read32(&h->mem, cur + 0x18u, &scr);
                        if (scr >= 0x1000u && scr < 0xf0000000u) {
                            (void)qs_mem_read32(&h->mem, scr, &vt);
                            (void)qs_mem_read32(&h->mem, scr + 8u, &s8);
                            (void)qs_mem_read32(&h->mem, scr + 0x10u, &s10);
                            (void)qs_mem_read32(&h->mem, scr + 0x14u, &s14);
                            (void)qs_mem_read32(&h->mem, scr + 0x18u, &s18);
                            (void)qs_mem_read32(&h->mem, scr + 0x1cu, &s1c);
                            (void)qs_mem_read32(&h->mem, scr + 0x34u, &s34);
                            (void)qs_mem_read32(&h->mem, scr + 0x38u, &s38);
                        }
                        fprintf(stderr, "QS_SMGR_T1 n=%lu i=%u node=%08x k=%08x:%08x scr=%08x vt=%08x s8=%08x s10=%08x s14=%08x s18=%08x s1c=%08x s34=%02x.%02x s38=%08x\n",
                                smn, ti2, (unsigned)cur, (unsigned)k0, (unsigned)k1,
                                (unsigned)scr, (unsigned)vt, (unsigned)s8,
                                (unsigned)s10, (unsigned)s14, (unsigned)s18, (unsigned)s1c,
                                (unsigned)(s34 & 0xffu), (unsigned)((s34 >> 8) & 0xffu), (unsigned)s38);
                        ti++;
                        if (rc >= 0x1000u && rc < 0xf0000000u) {
                            uint32_t x = rc;
                            unsigned g2 = 0u;
                            while (g2++ < 16u) {
                                uint32_t l2 = 0u;
                                (void)qs_mem_read32(&h->mem, x + 8u, &l2);
                                if (l2 < 0x1000u || l2 >= 0xf0000000u) break;
                                x = l2;
                            }
                            nx = x;
                        } else {
                            uint32_t x = cur;
                            unsigned g2 = 0u;
                            nx = pa;
                            while (nx >= 0x1000u && nx < 0xf0000000u && nx != smgr + 0x2cu && g2++ < 16u) {
                                uint32_t pr = 0u;
                                (void)qs_mem_read32(&h->mem, nx + 0xcu, &pr);
                                if (pr != x) break;
                                x = nx;
                                (void)qs_mem_read32(&h->mem, x + 4u, &nx);
                            }
                        }
                        cur = nx;
                    }
                }
                if (ab >= 0x1000u && ae >= ab && ae < 0xf0000000u && ae - ab <= 0x2000u) {
                    uint32_t an = (ae - ab) / 12u, ai;
                    if (an > 8u) an = 8u;
                    for (ai = 0u; ai < an; ai++) {
                        uint32_t ea = ab + ai * 12u, w0 = 0u, w1 = 0u, w2 = 0u, vt = 0u, w8 = 0u;
                        (void)qs_mem_read32(&h->mem, ea, &w0);
                        (void)qs_mem_read32(&h->mem, ea + 4u, &w1);
                        (void)qs_mem_read32(&h->mem, ea + 8u, &w2);
                        if (w0 >= 0x1000u && w0 < 0xf0000000u) {
                            (void)qs_mem_read32(&h->mem, w0, &vt);
                            (void)qs_mem_read32(&h->mem, w0 + 8u, &w8);
                        }
                        fprintf(stderr, "QS_SMGR_ARR n=%lu i=%u ea=%08x w=%08x,%08x,%08x vt=%08x s8=%08x\n",
                                smn, (unsigned)ai, (unsigned)ea, (unsigned)w0,
                                (unsigned)w1, (unsigned)w2, (unsigned)vt, (unsigned)w8);
                    }
                }
                {
                    uint32_t cur = t2l, guard = 0u;
                    unsigned ti2 = 0u;
                    while (cur >= 0x1000u && cur < 0xf0000000u && cur != smgr + 0x50u && ti2 < 8u && guard++ < 16u) {
                        uint32_t lc = 0u, rc = 0u, w10 = 0u, w14 = 0u, w18 = 0u, w1c = 0u, nx = 0u;
                        (void)qs_mem_read32(&h->mem, cur + 8u, &lc);
                        (void)qs_mem_read32(&h->mem, cur + 0xcu, &rc);
                        (void)qs_mem_read32(&h->mem, cur + 0x10u, &w10);
                        (void)qs_mem_read32(&h->mem, cur + 0x14u, &w14);
                        (void)qs_mem_read32(&h->mem, cur + 0x18u, &w18);
                        (void)qs_mem_read32(&h->mem, cur + 0x1cu, &w1c);
                        fprintf(stderr, "QS_SMGR_T2 n=%lu i=%u node=%08x w10=%08x w14=%08x w18=%08x w1c=%08x\n",
                                smn, ti2, (unsigned)cur, (unsigned)w10,
                                (unsigned)w14, (unsigned)w18, (unsigned)w1c);
                        ti2++;
                        if (rc >= 0x1000u && rc < 0xf0000000u) {
                            nx = rc;
                            while (nx >= 0x1000u && nx < 0xf0000000u) {
                                uint32_t l2 = 0u;
                                (void)qs_mem_read32(&h->mem, nx + 8u, &l2);
                                if (l2 < 0x1000u || l2 >= 0xf0000000u) break;
                                nx = l2;
                            }
                        } else {
                            uint32_t pa = 0u;
                            nx = 0u;
                            (void)qs_mem_read32(&h->mem, cur + 4u, &nx);
                            while (nx >= 0x1000u && nx < 0xf0000000u && nx != smgr + 0x50u) {
                                uint32_t pr = 0u;
                                (void)qs_mem_read32(&h->mem, nx + 0xcu, &pr);
                                if (pr != cur) break;
                                cur = nx;
                                (void)qs_mem_read32(&h->mem, cur + 4u, &nx);
                            }
                            (void)pa;
                        }
                        cur = nx;
                    }
                }
                {
                    uint32_t cur = l0;
                    unsigned li = 0u;
                    while (cur >= 0x1000u && cur < 0xf0000000u && cur != smgr + 0x64u && li < 8u) {
                        uint32_t nx = 0u, pv = 0u, v0 = 0u, v1 = 0u, v2 = 0u;
                        (void)qs_mem_read32(&h->mem, cur, &nx);
                        (void)qs_mem_read32(&h->mem, cur + 4u, &pv);
                        (void)qs_mem_read32(&h->mem, cur + 8u, &v0);
                        (void)qs_mem_read32(&h->mem, cur + 0xcu, &v1);
                        (void)qs_mem_read32(&h->mem, cur + 0x10u, &v2);
                        fprintf(stderr, "QS_SMGR_L n=%lu i=%u node=%08x next=%08x prev=%08x v=%08x,%08x,%08x\n",
                                smn, li, (unsigned)cur, (unsigned)nx,
                                (unsigned)pv, (unsigned)v0, (unsigned)v1, (unsigned)v2);
                        if (nx == cur) break;
                        cur = nx;
                        li++;
                    }
                }
            }
            fflush(stderr);
        }
    }
    if (getenv("QS_STATE_DIAG") != NULL) {
        static unsigned long st_n = 0ul;
        int nt = qs_threads_count(), ti;
        uint32_t g1 = 0u, g0 = 0u, cam = 0u, act = 0u, camtgt = 0u, cvt = 0u;
        uint32_t act8 = 0u, actc = 0u, act10 = 0u, tgtvt = 0u, tg0 = 0u, tg4 = 0u, tgt8 = 0u;
        uint32_t acttgt = 0u, atvt = 0u, at0 = 0u, at4 = 0u;
        st_n++;
        (void)qs_mem_read32(&h->mem, 0x00eecb64u, &g1);
        (void)qs_mem_read32(&h->mem, 0x00eecb60u, &g0);
        (void)qs_mem_read32(&h->mem, 0x00ecd190u + 0x0cu, &cam);
        (void)qs_mem_read32(&h->mem, 0x00ecd190u + 0x14u, &act);
        if (cam >= 0x1000u && cam < 0xf0000000u) {
            (void)qs_mem_read32(&h->mem, cam + 0x27cu, &camtgt);
        }
        if (act >= 0x1000u && act < 0xf0000000u) {
            (void)qs_mem_read32(&h->mem, act, &cvt);
            (void)qs_mem_read32(&h->mem, act + 8u, &act8);
            (void)qs_mem_read32(&h->mem, act + 0xcu, &actc);
            (void)qs_mem_read32(&h->mem, act + 0x10u, &act10);
            (void)qs_mem_read32(&h->mem, act + 0x27cu, &acttgt);
        }
        if (acttgt >= 0x1000u && acttgt < 0xf0000000u) {
            (void)qs_mem_read32(&h->mem, acttgt, &atvt);
            (void)qs_mem_read32(&h->mem, acttgt + 0u, &at0);
            (void)qs_mem_read32(&h->mem, acttgt + 4u, &at4);
        }
        if (camtgt >= 0x1000u && camtgt < 0xf0000000u) {
            (void)qs_mem_read32(&h->mem, camtgt, &tgtvt);
            (void)qs_mem_read32(&h->mem, camtgt + 0u, &tg0);
            (void)qs_mem_read32(&h->mem, camtgt + 4u, &tg4);
            (void)qs_mem_read32(&h->mem, camtgt + 8u, &tgt8);
        }
        fprintf(stderr, "QS_STATE n=%lu ms=%llu thr=%d thr_active=%d rlsrc=%u gcdp=%u audio=[sess=%d/%d started=%d units=%u starts=%u stops=%u cb=%08x user=%08x prop_sets=%u render_calls=%u host_cb=%u] globals=[g1=%08x g0=%08x cam=%08x act=%08x cvt=%08x a8=%08x ac=%08x a10=%08x camtgt=%08x tvt=%08x t0=%08x t4=%08x t8=%08x acttgt=%08x atvt=%08x at0=%08x at4=%08x]\n",
                st_n, (unsigned long long)now_ms, nt, qs_threads_active(),
                (unsigned)qs_foundation_pending_runloop_sources(&h->foundation),
                (unsigned)qs_gcd_pending(&h->gcd),
                h->audio.session_initialized, h->audio.session_active,
                h->audio.started, (unsigned)h->audio.units_created,
                (unsigned)h->audio.output_starts, (unsigned)h->audio.output_stops,
                (unsigned)h->audio.render_callback, (unsigned)h->audio.render_user,
                (unsigned)h->audio.render_property_sets,
                (unsigned)h->audio.render_calls,
                (unsigned)h->audio_cb_calls,
                (unsigned)g1, (unsigned)g0, (unsigned)cam, (unsigned)act,
                (unsigned)cvt, (unsigned)act8, (unsigned)actc, (unsigned)act10,
                (unsigned)camtgt, (unsigned)tgtvt, (unsigned)tg0,
                (unsigned)tg4, (unsigned)tgt8,
                (unsigned)acttgt, (unsigned)atvt, (unsigned)at0, (unsigned)at4);
        for (ti = 0; ti < nt && ti < 32; ti++) {
            QsGuestThread *t = qs_threads_at(ti);
            if (t == NULL || !t->active) continue;
            fprintf(stderr, "QS_STHREAD n=%lu i=%d tid=%u start=%08x arg=%08x finished=%d started=%d pc=%08x lr=%08x sp=%08x wake=%llu yus=%u\n",
                    st_n, ti, (unsigned)t->tid, (unsigned)t->start_va,
                    (unsigned)t->arg, t->finished, t->started,
                    (unsigned)t->cpu.r[15], (unsigned)t->cpu.r[14],
                    (unsigned)t->cpu.r[13], (unsigned long long)t->wake_ms,
                    (unsigned)qs_threads_last_yield_us());
        }
        fflush(stderr);
    }
    {
        const char *sd = getenv("QS_DUMP_STACK");
        if (sd != NULL && sd[0] != '\0') {
            static unsigned long sd_n = 0ul;
            unsigned long sd_max = strtoul(sd, NULL, 0);
            sd_n++;
            if (sd_max == 0ul || sd_n <= sd_max) {
                uint32_t mgr = 0x00ed0210u;
                uint32_t vtmp = 0u, beg = 0u, end = 0u, m24 = 0u;
                uint32_t g186 = 0u, g18a = 0u, g18c = 0u, g18e = 0u;
                uint32_t count = 0u, ei;
                (void)qs_mem_read32(&h->mem, mgr, &vtmp);
                (void)qs_mem_read32(&h->mem, mgr + 0x18u, &beg);
                (void)qs_mem_read32(&h->mem, mgr + 0x1cu, &end);
                (void)qs_mem_read32(&h->mem, mgr + 0x24u, &m24);
                (void)qs_mem_read8(&h->mem, 0x00eed186u, &g186);
                (void)qs_mem_read8(&h->mem, 0x00eed18au, &g18a);
                (void)qs_mem_read8(&h->mem, 0x00eed18cu, &g18c);
                (void)qs_mem_read8(&h->mem, 0x00eed18eu, &g18e);
                fprintf(stderr, "QS_STK n=%lu mgr=%08x vt=%08x beg=%08x end=%08x m24=%08x g186=%u g18a=%u g18c=%u g18e=%u\n",
                        sd_n, (unsigned)mgr, (unsigned)vtmp, (unsigned)beg,
                        (unsigned)end, (unsigned)m24, (unsigned)g186,
                        (unsigned)g18a, (unsigned)g18c, (unsigned)g18e);
                if (beg >= 0x1000u && beg < 0xf0000000u && end > beg &&
                    end <= beg + 0x400u) {
                    count = (end - beg) / 4u;
                    if (count > 12u) count = 12u;
                    for (ei = 0u; ei < count; ei++) {
                        uint32_t ep = 0u, evt = 0u, ew[8] = {0};
                        uint32_t wi;
                        (void)qs_mem_read32(&h->mem, beg + ei * 4u, &ep);
                        if (ep >= 0x1000u && ep < 0xf0000000u) {
                            (void)qs_mem_read32(&h->mem, ep, &evt);
                            for (wi = 0u; wi < 8u; wi++)
                                (void)qs_mem_read32(&h->mem, ep + wi * 4u, &ew[wi]);
                        }
                        fprintf(stderr, "QS_STKE i=%u ptr=%08x vt=%08x w=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
                                (unsigned)ei, (unsigned)ep, (unsigned)evt,
                                (unsigned)ew[0], (unsigned)ew[1], (unsigned)ew[2],
                                (unsigned)ew[3], (unsigned)ew[4], (unsigned)ew[5],
                                (unsigned)ew[6], (unsigned)ew[7]);
                    }
                }
                fflush(stderr);
            }
        }
    }
    {
        const char *hp = getenv("QS_DUMP_HELPER");
        if (hp != NULL && hp[0] != '\0') {
            uint32_t base = (uint32_t)strtoul(hp, NULL, 0);
            uint32_t w[8];
            unsigned j;
            if (base == 0u) base = 0xED9358u;
            memset(w, 0, sizeof w);
            for (j = 0u; j < 8u; j++) {
                (void)qs_mem_read32(&h->mem, base + j * 4u, &w[j]);
            }
            fprintf(stderr,
                    "QS_HELP base=0x%08x b1=%02x w0..7=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
                    (unsigned)base, (unsigned)(w[0] >> 8),
                    (unsigned)w[0], (unsigned)w[1], (unsigned)w[2],
                    (unsigned)w[3], (unsigned)w[4], (unsigned)w[5],
                    (unsigned)w[6], (unsigned)w[7]);
            if (w[0] >= 0x60000000u && w[0] < 0xF0000000u) {
                uint32_t pw[8];
                memset(pw, 0, sizeof pw);
                for (j = 0u; j < 8u; j++) {
                    (void)qs_mem_read32(&h->mem, w[0] + j * 4u, &pw[j]);
                }
                fprintf(stderr,
                        "QS_HELPO ptr=0x%08x bytes=%02x,%02x,%02x,%02x w0..7=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
                        (unsigned)w[0], (unsigned)(pw[0] & 0xffu),
                        (unsigned)((pw[0] >> 8) & 0xffu),
                        (unsigned)((pw[0] >> 16) & 0xffu),
                        (unsigned)((pw[0] >> 24) & 0xffu),
                        (unsigned)pw[0], (unsigned)pw[1], (unsigned)pw[2],
                        (unsigned)pw[3], (unsigned)pw[4], (unsigned)pw[5],
                        (unsigned)pw[6], (unsigned)pw[7]);
            }
            fflush(stderr);
        }
    }
    {
        const char *sp = getenv("QS_SNS_PTR");
        if (sp != NULL && sp[0] != '\0') {
            uint32_t sns = (uint32_t)strtoul(sp, NULL, 0);
            uint32_t head = 0u, node = 0u;
            unsigned n;
            if (qs_mem_read32(&h->mem, sns + 0x1cu, &head) == QS_OK) {
                fprintf(stderr, "QS_SNS ptr=0x%08x head=0x%08x\n",
                        (unsigned)sns, (unsigned)head);
                node = head;
                for (n = 0u; n < 12u && node != 0u && node != sns + 0x1cu;
                     n++) {
                    uint32_t next = 0u, prev = 0u, val = 0u, w[10];
                    uint32_t c8 = 0u;
                    unsigned j;
                    (void)qs_mem_read32(&h->mem, node, &next);
                    (void)qs_mem_read32(&h->mem, node + 4u, &prev);
                    (void)qs_mem_read32(&h->mem, node + 8u, &val);
                    memset(w, 0, sizeof w);
                    if (val != 0u) {
                        for (j = 0u; j < 10u; j++) {
                            (void)qs_mem_read32(&h->mem, val + j * 4u, &w[j]);
                        }
                        (void)qs_mem_read32(&h->mem, val + 0xc8u, &c8);
                    }
                    fprintf(stderr,
                            "QS_SNSNODE n=%u node=0x%08x next=0x%08x prev=0x%08x "
                            "val=0x%08x w0..9=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x c8=%08x\n",
                            n, (unsigned)node, (unsigned)next, (unsigned)prev,
                            (unsigned)val, (unsigned)w[0], (unsigned)w[1],
                            (unsigned)w[2], (unsigned)w[3], (unsigned)w[4],
                            (unsigned)w[5], (unsigned)w[6], (unsigned)w[7],
                            (unsigned)w[8], (unsigned)w[9], (unsigned)c8);
                    node = next;
                }
            }
            fflush(stderr);
        }
    }
    if (getenv("QS_DUMP_TOUCHQ") != NULL) {
        static unsigned long tq_n = 0ul;
        uint32_t app = 0u, inp = 0u, ictx = 0u, s0 = 0u, q = 0u;
        uint32_t qw[12] = {0}, sw[12] = {0}, count = 0u, sw48 = 0u, sw4c = 0u, i;
        tq_n++;
        (void)qs_mem_read32(&h->mem, 0x00f04f48u, &app);
        if (app >= 0x1000u) {
            inp = app + 0x180u;
            (void)qs_mem_read32(&h->mem, inp + 0x24u, &ictx);
        }
        if (ictx >= 0x1000u) {
            s0 = ictx + 0x63cu;
            q = s0 + 0x1cu;
            for (i = 0u; i < 12u; i++) {
                (void)qs_mem_read32(&h->mem, q + i * 4u, &qw[i]);
                (void)qs_mem_read32(&h->mem, s0 + i * 4u, &sw[i]);
            }
            (void)qs_mem_read32(&h->mem, q + 0x28u, &count);
            (void)qs_mem_read32(&h->mem, s0 + 0x48u, &sw48);
            (void)qs_mem_read32(&h->mem, s0 + 0x4cu, &sw4c);
        }
        fprintf(stderr, "QS_TQ f=%lu app=%08x inp=%08x ctx=%08x s0=%08x qcount=%u s48=%08x s4c=%08x qw0..11=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x sw0..11=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
                tq_n, (unsigned)app, (unsigned)inp, (unsigned)ictx, (unsigned)s0,
                (unsigned)count, (unsigned)sw48, (unsigned)sw4c,
                (unsigned)qw[0], (unsigned)qw[1], (unsigned)qw[2], (unsigned)qw[3],
                (unsigned)qw[4], (unsigned)qw[5], (unsigned)qw[6], (unsigned)qw[7],
                (unsigned)qw[8], (unsigned)qw[9], (unsigned)qw[10], (unsigned)qw[11],
                (unsigned)sw[0], (unsigned)sw[1], (unsigned)sw[2], (unsigned)sw[3],
                (unsigned)sw[4], (unsigned)sw[5], (unsigned)sw[6], (unsigned)sw[7],
                (unsigned)sw[8], (unsigned)sw[9], (unsigned)sw[10], (unsigned)sw[11]);
        fflush(stderr);
    }
    host_watch_report();
    pcwatch_report_frame();
    glsum_report_frame();
    if (stats_out != NULL) {
        *stats_out = s;
    }
    return QS_OK;
}
