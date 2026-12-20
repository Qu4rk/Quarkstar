/* Quarkstar guest SJLJ exception manager implementation. */
#include "qs_sjlj.h"

#include <stdlib.h>
#include <string.h>

void qs_sjlj_init(QsSjLjManager *m) {
    if (m != NULL) {
        memset(m, 0, sizeof *m);
    }
}

void qs_sjlj_context_init(QsSjLjContext *ctx) {
    if (ctx != NULL) {
        memset(ctx, 0, sizeof *ctx);
    }
}

void qs_sjlj_context_destroy(QsSjLjContext *ctx) {
    QsSjLjPad *pad;
    if (ctx == NULL) {
        return;
    }
    pad = ctx->pads;
    while (pad != NULL) {
        QsSjLjPad *next = pad->next;
        free(pad);
        pad = next;
    }
    memset(ctx, 0, sizeof *ctx);
}

int qs_sjlj_register(QsSjLjManager *m, QsSjLjContext *ctx) {
    QsSjLjContext *it;
    if (m == NULL || ctx == NULL || ctx->registered) {
        return QS_ERR_ARG;
    }
    for (it = m->head; it != NULL; it = it->prev) {
        if (it == ctx) {
            return QS_ERR_ARG;
        }
    }
    ctx->prev = m->head;
    m->head = ctx;
    ctx->registered = 1;
    return QS_OK;
}

int qs_sjlj_unregister(QsSjLjManager *m, QsSjLjContext *ctx) {
    if (m == NULL || ctx == NULL || m->head != ctx || !ctx->registered) {
        return QS_ERR_ARG;
    }
    m->head = ctx->prev;
    ctx->prev = NULL;
    ctx->registered = 0;
    return QS_OK;
}

int qs_sjlj_setjmp(QsSjLjManager *m, QsSjLjContext *ctx, QsCpu *cpu) {
    uint32_t i;
    if (m == NULL || ctx == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0; i < 8u; i++) {
        ctx->saved_r[i] = cpu->r[4u + i];
    }
    ctx->saved_sp = cpu->r[13];
    ctx->saved_lr = cpu->r[14];
    ctx->saved_valid = 1;
    return 0;
}

int qs_sjlj_longjmp(QsSjLjManager *m, QsSjLjContext *ctx, QsCpu *cpu,
                    uint32_t value, uint32_t *resume_pc) {
    uint32_t i;
    if (m == NULL || ctx == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    if (!ctx->saved_valid) {
        return QS_ERR_ARG;
    }
    for (i = 0; i < 8u; i++) {
        cpu->r[4u + i] = ctx->saved_r[i];
    }
    cpu->r[13] = ctx->saved_sp;
    cpu->r[14] = ctx->saved_lr;
    cpu->r[0] = value;
    cpu->r[15] = ctx->saved_lr;
    if (resume_pc != NULL) {
        *resume_pc = ctx->saved_lr & ~1u;
    }
    return (int)value;
}

int qs_sjlj_add_landing_pad(QsSjLjContext *ctx, uint32_t exc_id,
                            uint32_t landing_pad) {
    QsSjLjPad *pad;
    if (ctx == NULL) {
        return QS_ERR_ARG;
    }
    for (pad = ctx->pads; pad != NULL; pad = pad->next) {
        if (pad->exc_id == exc_id) {
            pad->landing_pad = landing_pad;
            return QS_OK;
        }
    }
    pad = (QsSjLjPad *)malloc(sizeof *pad);
    if (pad == NULL) {
        return QS_ERR_NOMEM;
    }
    pad->exc_id = exc_id;
    pad->landing_pad = landing_pad;
    pad->next = ctx->pads;
    ctx->pads = pad;
    return QS_OK;
}

int qs_sjlj_throw(QsSjLjManager *m, QsCpu *cpu, uint32_t exc_id,
                  uint32_t *landing_pad_out) {
    QsSjLjContext *ctx;
    if (m == NULL || cpu == NULL) {
        return QS_ERR_ARG;
    }
    for (ctx = m->head; ctx != NULL; ctx = ctx->prev) {
        QsSjLjPad *pad;
        for (pad = ctx->pads; pad != NULL; pad = pad->next) {
            if (pad->exc_id == exc_id && ctx->saved_valid) {
                uint32_t i;
                for (i = 0; i < 8u; i++) {
                    cpu->r[4u + i] = ctx->saved_r[i];
                }
                cpu->r[13] = ctx->saved_sp;
                cpu->r[14] = ctx->saved_lr;
                cpu->r[0] = exc_id;
                cpu->r[15] = pad->landing_pad;
                if (landing_pad_out != NULL) {
                    *landing_pad_out = pad->landing_pad & ~1u;
                }
                m->unwind_count++;
                return QS_OK;
            }
        }
    }
    return QS_ERR_NOT_FOUND;
}
