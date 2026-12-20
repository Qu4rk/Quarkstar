/* Quarkstar guest SJLJ exception manager (C runtime).
 * Original code; no game data. Port of the reference model in runtime/sjlj.py.
 * A context is registered per try scope, setjmp saves r4-r11/SP/LR, longjmp
 * restores them and jumps to the saved LR, and throw walks the context chain
 * to the nearest matching landing pad.
 */
#ifndef QS_SJLJ_H
#define QS_SJLJ_H

#include <stdint.h>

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

typedef struct QsSjLjManager {
    QsSjLjContext *head;
    uint32_t unwind_count;
} QsSjLjManager;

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

#endif
