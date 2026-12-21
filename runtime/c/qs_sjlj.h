/* Quarkstar guest SJLJ exception manager (C runtime).
 * Original code; no game data. Port of the reference model in runtime/sjlj.py.
 * A context is registered per try scope, setjmp saves r4-r11/SP/LR, longjmp
 * restores them and jumps to the saved LR, and throw walks the context chain
 * to the nearest matching landing pad.
 */
#ifndef QS_SJLJ_H
#define QS_SJLJ_H

#include <stdint.h>

#include "qs_exec.h"
#include "qs_loader.h"
#include "qs_runtime.h"

typedef struct QsSjLjPad {
    uint32_t exc_id;
    uint32_t landing_pad;
    struct QsSjLjPad *next;
} QsSjLjPad;

typedef struct QsSjLjContext {
    struct QsSjLjContext *prev;
    int registered;
    int saved_valid;
    uint32_t saved_r[8]; /* r4..r11 */
    uint32_t saved_sp;
    uint32_t saved_lr;
    QsSjLjPad *pads;
} QsSjLjContext;

#define QS_SJLJ_MAX_ENVS 32u

typedef struct QsSjLjEnv {
    int used;
    uint32_t addr;
    uint32_t r[16];
    uint8_t n, z, c, v, ge, q;
    uint32_t fpscr;
    uint8_t vfp[256];
    uint32_t pc;
} QsSjLjEnv;

typedef struct QsSjLjManager {
    QsSjLjContext *head;
    uint32_t unwind_count;
    QsSjLjEnv envs[QS_SJLJ_MAX_ENVS];
    uint32_t setjmp_calls;
    uint32_t longjmp_calls;
    /* Guest ARM SjLj context list (fc layout from Apple/GCC ARM SjLj):
     * +0x00 prev, +0x04 call_site, +0x08 data[0], +0x0c data[1],
     * +0x18 personality, +0x1c LSDA, +0x20 jbuf r7, +0x24 resume, +0x28 sp. */
    uint32_t guest_head;
    uint32_t exception;
    uint32_t exception_type;
    uint32_t exception_destructor;
    uint32_t exception_selector;
    uint32_t resume_skip;
    uint32_t search_start; /* context to resume unwinding at after cleanup/catch */
    int exception_active;
    uint32_t guest_registers;
    uint32_t guest_unregisters;
    uint32_t guest_throws;
    uint32_t guest_resumes;
    uint32_t guest_unwinds;
    uint32_t guest_catches;
    uint32_t guest_cleanups;
} QsSjLjManager;

typedef struct QsGccLsda {
    uint32_t lsda;
    uint8_t ttype_encoding;
    uint32_t ttype_base;
    uint8_t call_site_encoding;
    uint32_t call_site_table;
    uint32_t call_site_len;
    uint32_t action_table;
} QsGccLsda;

#define QS_LSDA_CATCH 1
#define QS_LSDA_CLEANUP 2
#define QS_LSDA_TERMINATE 3

/* Parse the LSDA header at `lsda` in guest memory (GCC/Itanium layout with
 * SjLj ULEB128 call-site records). */
int qs_lsda_parse(QsGuestMemory *mem, uint32_t lsda, QsGccLsda *out);
/* Read 1-based call-site record `index` (landing pad value and action). */
int qs_lsda_call_site(QsGuestMemory *mem, const QsGccLsda *hdr,
                      uint32_t index, uint32_t *landing_pad, uint32_t *action);
/* Classify an action chain for exception_type: catches first, then cleanup,
 * then terminate (violated exception specification). */
int qs_lsda_classify(QsGuestMemory *mem, const QsGccLsda *hdr,
                     uint32_t action, uint32_t exception_type,
                     uint32_t *selector_out);

void qs_sjlj_init(QsSjLjManager *m);
void qs_sjlj_context_init(QsSjLjContext *ctx);
void qs_sjlj_context_destroy(QsSjLjContext *ctx);

/* Push a context on the active LIFO chain. */
int qs_sjlj_register(QsSjLjManager *m, QsSjLjContext *ctx);
/* Pop the head context; out-of-order unregister fails. */
int qs_sjlj_unregister(QsSjLjManager *m, QsSjLjContext *ctx);
/* Save r4-r11/SP/LR into ctx. Returns 0 (the initial setjmp return). */
int qs_sjlj_setjmp(QsSjLjManager *m, QsSjLjContext *ctx, QsCpu *cpu);
/* Restore callee-saved registers, set r0 = value, resume at saved LR. */
int qs_sjlj_longjmp(QsSjLjManager *m, QsSjLjContext *ctx, QsCpu *cpu,
                    uint32_t value, uint32_t *resume_pc);
/* Add or replace a landing-pad mapping for one exception id. */
int qs_sjlj_add_landing_pad(QsSjLjContext *ctx, uint32_t exc_id,
                            uint32_t landing_pad);
/* Unwind to the nearest context with a pad for exc_id; put exc_id in r0. */
int qs_sjlj_throw(QsSjLjManager *m, QsCpu *cpu, uint32_t exc_id,
                  uint32_t *landing_pad_out);
/* Guest ARM SjLj context operations (used by the import shims). */
int qs_sjlj_guest_register(QsSjLjManager *m, QsCpu *cpu, QsGuestMemory *mem);
int qs_sjlj_guest_unregister(QsSjLjManager *m, QsCpu *cpu, QsGuestMemory *mem);
int qs_sjlj_guest_throw(QsSjLjManager *m, QsCpu *cpu, QsGuestMemory *mem,
                        uint32_t exception, uint32_t typeinfo);
int qs_sjlj_guest_resume(QsSjLjManager *m, QsCpu *cpu, QsGuestMemory *mem);
int qs_sjlj_guest_begin_catch(QsSjLjManager *m, QsCpu *cpu);
void qs_sjlj_guest_end_catch(QsSjLjManager *m);
int qs_sjlj_guest_rethrow(QsSjLjManager *m, QsCpu *cpu, QsGuestMemory *mem);

/* Register setjmp/longjmp and __Unwind_SjLj_* import shims on b. */
int qs_sjlj_register_imports(QsImportBridge *b, QsSjLjManager *m);

#endif
