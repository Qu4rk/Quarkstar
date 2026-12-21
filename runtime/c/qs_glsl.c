/* Quarkstar GLSL ES 1.00 subset compiler/interpreter. Original code; no game
 * data. See qs_glsl.h for scope and limitations. */
#include "qs_glsl.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define G_MAX_UNIFORMS 48u
#define G_MAX_VARYINGS 24u
#define G_MAX_ATTRS 16u
#define G_MAX_GLOBALS 48u
#define G_MAX_FUNCS 16u
#define G_MAX_PARAMS 8u
#define G_MAX_LOCALS 128u
#define G_MAX_ALLOCS 8192u
#define G_MAX_TOKENS 8192u
#define G_MAX_ARGS 16u
#define G_MAX_DEPTH 48
#define G_LOOP_LIMIT 8192

enum {
    T_VOID = 0,
    T_FLOAT,
    T_INT,
    T_BOOL,
    T_VEC2,
    T_VEC3,
    T_VEC4,
    T_IVEC2,
    T_IVEC3,
    T_IVEC4,
    T_MAT2,
    T_MAT3,
    T_MAT4,
    T_SAMPLER2D
};

typedef struct GVal {
    int type;
    float f[16];
} GVal;

typedef struct QsGlslShader QsGlslShader;

typedef struct GUniform {
    char name[32];
    int type;
} GUniform;

typedef struct GVarying {
    char name[32];
    int type;
    int vs_def;
    int fs_def;
} GVarying;

typedef struct GAttr {
    char name[32];
    int type;
} GAttr;

struct QsGlslProgram {
    QsGlslShader *vs;
    QsGlslShader *fs;
    GUniform uniforms[G_MAX_UNIFORMS];
    uint32_t uniform_count;
    GVarying varyings[G_MAX_VARYINGS];
    uint32_t varying_count;
    GAttr attrs[G_MAX_ATTRS];
    uint32_t attr_count;
};

/* ------------------------------------------------------------------ */
/* Types                                                               */
/* ------------------------------------------------------------------ */

static int type_comps(int t) {
    switch (t) {
    case T_VOID:
        return 0;
    case T_FLOAT:
    case T_INT:
    case T_BOOL:
    case T_SAMPLER2D:
        return 1;
    case T_VEC2:
    case T_IVEC2:
        return 2;
    case T_VEC3:
    case T_IVEC3:
        return 3;
    case T_VEC4:
    case T_IVEC4:
        return 4;
    case T_MAT2:
        return 4;
    case T_MAT3:
        return 9;
    case T_MAT4:
        return 16;
    default:
        return 0;
    }
}

static int type_from_name(const char *s) {
    if (strcmp(s, "void") == 0) {
        return T_VOID;
    }
    if (strcmp(s, "float") == 0) {
        return T_FLOAT;
    }
    if (strcmp(s, "int") == 0) {
        return T_INT;
    }
    if (strcmp(s, "bool") == 0) {
        return T_BOOL;
    }
    if (strcmp(s, "vec2") == 0) {
        return T_VEC2;
    }
    if (strcmp(s, "vec3") == 0) {
        return T_VEC3;
    }
    if (strcmp(s, "vec4") == 0) {
        return T_VEC4;
    }
    if (strcmp(s, "ivec2") == 0) {
        return T_IVEC2;
    }
    if (strcmp(s, "ivec3") == 0) {
        return T_IVEC3;
    }
    if (strcmp(s, "ivec4") == 0) {
        return T_IVEC4;
    }
    if (strcmp(s, "mat2") == 0) {
        return T_MAT2;
    }
    if (strcmp(s, "mat3") == 0) {
        return T_MAT3;
    }
    if (strcmp(s, "mat4") == 0) {
        return T_MAT4;
    }
    if (strcmp(s, "sampler2D") == 0) {
        return T_SAMPLER2D;
    }
    return -1;
}

static int is_vector_type(int t) {
    return (t >= T_VEC2 && t <= T_VEC4) || (t >= T_IVEC2 && t <= T_IVEC4);
}

static int is_matrix_type(int t) {
    return t == T_MAT2 || t == T_MAT3 || t == T_MAT4;
}

static int matrix_dim(int t) {
    if (t == T_MAT2) {
        return 2;
    }
    if (t == T_MAT3) {
        return 3;
    }
    if (t == T_MAT4) {
        return 4;
    }
    return 0;
}

static GVal val_zero(int type) {
    GVal v;
    memset(&v, 0, sizeof v);
    v.type = type;
    return v;
}

static GVal val_scalar(float x, int type) {
    GVal v = val_zero(type);
    v.f[0] = x;
    return v;
}

static int val_true(const GVal *v) {
    if (v == NULL) {
        return 0;
    }
    if (v->type == T_BOOL || v->type == T_INT || v->type == T_FLOAT ||
        v->type == T_SAMPLER2D) {
        return v->f[0] != 0.0f;
    }
    return v->f[0] != 0.0f;
}

static GVal convert_val(const GVal *src, int type) {
    GVal out = val_zero(type);
    int n = type_comps(type), sc = type_comps(src->type), i;
    if (n <= 0) {
        return out;
    }
    if (sc == 1 && n > 1) {
        for (i = 0; i < n; i++) {
            out.f[i] = src->f[0];
        }
        return out;
    }
    for (i = 0; i < n && i < sc; i++) {
        out.f[i] = src->f[i];
    }
    return out;
}

/* ------------------------------------------------------------------ */
/* Tokens                                                              */
/* ------------------------------------------------------------------ */

enum { TK_EOF = 0, TK_ID, TK_NUM, TK_PUNCT };

typedef struct Tok {
    int kind;
    char text[48];
    float num;
    int line;
} Tok;

typedef struct Lexer {
    const char *src;
    uint32_t len;
    uint32_t pos;
    int line;
    Tok *out;
    int cap;
    int count;
    int error;
    char err[QS_GLSL_LOG_MAX];
} Lexer;

static void lex_error(Lexer *lx, const char *msg) {
    if (!lx->error) {
        lx->error = 1;
        snprintf(lx->err, sizeof lx->err, "line %d: %s", lx->line, msg);
    }
}

static void lex_push(Lexer *lx, int kind, const char *text, float num,
                     int line) {
    if (lx->count >= lx->cap) {
        lex_error(lx, "token limit exceeded");
        return;
    }
    lx->out[lx->count].kind = kind;
    snprintf(lx->out[lx->count].text, sizeof lx->out[lx->count].text, "%s",
             text);
    lx->out[lx->count].num = num;
    lx->out[lx->count].line = line;
    lx->count++;
}

static int lex_is_id_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int lex_is_id_char(char c) {
    return lex_is_id_start(c) || (c >= '0' && c <= '9');
}

static int lex_is_digit(char c) {
    return c >= '0' && c <= '9';
}

static int lex_source(const char *src, uint32_t len, Tok *out, int cap,
                      int *count_out, char *err, uint32_t err_cap) {
    Lexer lx;
    memset(&lx, 0, sizeof lx);
    lx.src = src;
    lx.len = len;
    lx.line = 1;
    lx.out = out;
    lx.cap = cap;
    while (lx.pos < lx.len && !lx.error) {
        char c = src[lx.pos];
        if (c == '\n') {
            lx.line++;
            lx.pos++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
            lx.pos++;
            continue;
        }
        if (c == '/' && lx.pos + 1u < lx.len && src[lx.pos + 1u] == '/') {
            lx.pos += 2u;
            while (lx.pos < lx.len && src[lx.pos] != '\n') {
                lx.pos++;
            }
            continue;
        }
        if (c == '/' && lx.pos + 1u < lx.len && src[lx.pos + 1u] == '*') {
            lx.pos += 2u;
            while (lx.pos + 1u < lx.len &&
                   !(src[lx.pos] == '*' && src[lx.pos + 1u] == '/')) {
                if (src[lx.pos] == '\n') {
                    lx.line++;
                }
                lx.pos++;
            }
            if (lx.pos + 1u >= lx.len) {
                lex_error(&lx, "unterminated block comment");
                break;
            }
            lx.pos += 2u;
            continue;
        }
        if (c == '#') {
            /* Version/extension/pragma/preprocessor lines are skipped; defines
             * are not preprocessed by this subset interpreter. */
            while (lx.pos < lx.len && src[lx.pos] != '\n') {
                lx.pos++;
            }
            continue;
        }
        if (lex_is_id_start(c)) {
            uint32_t start = lx.pos;
            char buf[48];
            size_t n;
            while (lx.pos < lx.len && lex_is_id_char(src[lx.pos])) {
                lx.pos++;
            }
            n = lx.pos - start;
            if (n >= sizeof buf) {
                n = sizeof buf - 1u;
            }
            memcpy(buf, src + start, n);
            buf[n] = '\0';
            lex_push(&lx, TK_ID, buf, 0.0f, lx.line);
            continue;
        }
        if (lex_is_digit(c) ||
            (c == '.' && lx.pos + 1u < lx.len &&
             lex_is_digit(src[lx.pos + 1u]))) {
            uint32_t start = lx.pos;
            char buf[64];
            char *endp = NULL;
            float value;
            size_t n;
            while (lx.pos < lx.len && lex_is_digit(src[lx.pos])) {
                lx.pos++;
            }
            if (lx.pos < lx.len && src[lx.pos] == '.') {
                lx.pos++;
                while (lx.pos < lx.len && lex_is_digit(src[lx.pos])) {
                    lx.pos++;
                }
            }
            if (lx.pos < lx.len && (src[lx.pos] == 'e' || src[lx.pos] == 'E')) {
                uint32_t save = lx.pos;
                lx.pos++;
                if (lx.pos < lx.len &&
                    (src[lx.pos] == '+' || src[lx.pos] == '-')) {
                    lx.pos++;
                }
                if (lx.pos < lx.len && lex_is_digit(src[lx.pos])) {
                    while (lx.pos < lx.len && lex_is_digit(src[lx.pos])) {
                        lx.pos++;
                    }
                } else {
                    lx.pos = save;
                }
            }
            if (lx.pos < lx.len &&
                (src[lx.pos] == 'f' || src[lx.pos] == 'F')) {
                lx.pos++;
            }
            n = lx.pos - start;
            if (n >= sizeof buf) {
                n = sizeof buf - 1u;
            }
            memcpy(buf, src + start, n);
            buf[n] = '\0';
            value = strtof(buf, &endp);
            if (endp == buf || (endp != NULL && *endp != '\0' &&
                                *endp != 'f' && *endp != 'F')) {
                lex_error(&lx, "bad numeric literal");
                break;
            }
            lex_push(&lx, TK_NUM, buf, value, lx.line);
            continue;
        }
        {
            static const char *two[] = {
                "<=", ">=", "==", "!=", "&&", "||", "+=", "-=", "*=", "/=",
                "++", "--"};
            size_t i;
            int matched = 0;
            if (lx.pos + 1u < lx.len) {
                char pair[3];
                pair[0] = src[lx.pos];
                pair[1] = src[lx.pos + 1u];
                pair[2] = '\0';
                for (i = 0u; i < sizeof two / sizeof two[0]; i++) {
                    if (strcmp(pair, two[i]) == 0) {
                        lex_push(&lx, TK_PUNCT, pair, 0.0f, lx.line);
                        lx.pos += 2u;
                        matched = 1;
                        break;
                    }
                }
            }
            if (matched) {
                continue;
            }
        }
        if (strchr("{}()[];,+-*/%<>=!?:.", c) != NULL) {
            char one[2];
            one[0] = c;
            one[1] = '\0';
            lex_push(&lx, TK_PUNCT, one, 0.0f, lx.line);
            lx.pos++;
            continue;
        }
        lex_error(&lx, "unexpected character");
    }
    if (!lx.error) {
        lex_push(&lx, TK_EOF, "", 0.0f, lx.line);
    }
    if (lx.error) {
        if (err != NULL && err_cap > 0u) {
            snprintf(err, err_cap, "glsl: %s", lx.err);
        }
        return 0;
    }
    if (count_out != NULL) {
        *count_out = lx.count;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* AST                                                                 */
/* ------------------------------------------------------------------ */

typedef enum {
    E_NUM = 0,
    E_VAR,
    E_SWIZZLE,
    E_UNARY,
    E_BINARY,
    E_ASSIGN,
    E_TERNARY,
    E_CALL
} EKind;

typedef struct GExpr {
    EKind kind;
    int type_hint;
    char text[48]; /* variable/function/operator/swizzle mask */
    float num;
    struct GExpr *a;
    struct GExpr *b;
    struct GExpr *c;
    struct GExpr **args;
    uint32_t nargs;
} GExpr;

typedef enum {
    S_BLOCK = 0,
    S_DECL,
    S_EXPR,
    S_IF,
    S_RETURN,
    S_WHILE,
    S_FOR
} SKind;

typedef struct GStmt {
    SKind kind;
    struct GStmt *next;
    struct GStmt *body;
    struct GStmt *else_body;
    struct GStmt *init;
    GExpr *expr;
    GExpr *cond;
    GExpr *step;
    char name[32];
    int vtype;
} GStmt;

typedef struct GVar {
    char name[32];
    int kind; /* 0=global, 1=attribute, 2=uniform, 3=varying */
    int type;
    int slot;
    int has_init;
    GExpr *init;
} GVar;

typedef struct GFunc {
    char name[32];
    int ret_type;
    int nparams;
    int param_type[G_MAX_PARAMS];
    char param_name[G_MAX_PARAMS][32];
    GStmt *body;
} GFunc;

struct QsGlslShader {
    QsGlslProgram *prog;
    int is_vertex;
    GVar globals[G_MAX_GLOBALS];
    uint32_t nglobals;
    GFunc funcs[G_MAX_FUNCS];
    uint32_t nfuncs;
    void *allocs[G_MAX_ALLOCS];
    uint32_t nallocs;
};

/* ------------------------------------------------------------------ */
/* Parser                                                              */
/* ------------------------------------------------------------------ */

typedef struct Parser {
    Tok *toks;
    int nt;
    int pos;
    QsGlslProgram *prog;
    QsGlslShader *sh;
    int is_vertex;
    int depth;
    int error;
    int last_type;
    char err[QS_GLSL_LOG_MAX];
} Parser;

static void p_error(Parser *p, const char *fmt, const char *a, int b) {
    if (!p->error) {
        p->error = 1;
        if (a != NULL && b > 0) {
            snprintf(p->err, sizeof p->err, "line %d: ", b);
            {
                size_t n = strlen(p->err);
                snprintf(p->err + n, sizeof p->err - n, fmt, a);
            }
        } else {
            snprintf(p->err, sizeof p->err, "line %d: %s", b, fmt);
        }
    }
}

static void *sh_alloc(QsGlslShader *sh, size_t size) {
    void *ptr;
    if (sh == NULL || sh->nallocs >= G_MAX_ALLOCS) {
        return NULL;
    }
    ptr = calloc(1u, size);
    if (ptr == NULL) {
        return NULL;
    }
    sh->allocs[sh->nallocs++] = ptr;
    return ptr;
}

static Tok *peek(Parser *p) {
    if (p->pos < 0) {
        p->pos = 0;
    }
    if (p->pos >= p->nt) {
        return &p->toks[p->nt - 1];
    }
    return &p->toks[p->pos];
}

static Tok *peek_at(Parser *p, int off) {
    int idx = p->pos + off;
    if (idx < 0) {
        idx = 0;
    }
    if (idx >= p->nt) {
        idx = p->nt - 1;
    }
    return &p->toks[idx];
}

static int tok_is(Parser *p, const char *s) {
    return strcmp(peek(p)->text, s) == 0;
}

static int accept(Parser *p, const char *s) {
    if (tok_is(p, s)) {
        p->pos++;
        return 1;
    }
    return 0;
}

static int expect(Parser *p, const char *s) {
    if (accept(p, s)) {
        return 1;
    }
    p_error(p, "expected '%s'", s, peek(p)->line);
    return 0;
}

static int is_qualifier(const char *s) {
    return strcmp(s, "const") == 0 || strcmp(s, "attribute") == 0 ||
           strcmp(s, "uniform") == 0 || strcmp(s, "varying") == 0 ||
           strcmp(s, "invariant") == 0 || strcmp(s, "highp") == 0 ||
           strcmp(s, "mediump") == 0 || strcmp(s, "lowp") == 0 ||
           strcmp(s, "precision") == 0 || strcmp(s, "in") == 0 ||
           strcmp(s, "out") == 0 || strcmp(s, "inout") == 0;
}

static int is_type_token(const char *s) {
    return type_from_name(s) >= 0;
}

static int intern_uniform(QsGlslProgram *prog, const char *name, int type) {
    uint32_t i;
    for (i = 0u; i < prog->uniform_count; i++) {
        if (strcmp(prog->uniforms[i].name, name) == 0) {
            if (prog->uniforms[i].type != type) {
                return -1;
            }
            return (int)i;
        }
    }
    if (prog->uniform_count >= G_MAX_UNIFORMS) {
        return -1;
    }
    snprintf(prog->uniforms[prog->uniform_count].name,
             sizeof prog->uniforms[prog->uniform_count].name, "%s", name);
    prog->uniforms[prog->uniform_count].type = type;
    return (int)prog->uniform_count++;
}

static int intern_varying(QsGlslProgram *prog, const char *name, int type,
                          int is_vertex) {
    uint32_t i;
    for (i = 0u; i < prog->varying_count; i++) {
        if (strcmp(prog->varyings[i].name, name) == 0) {
            if (prog->varyings[i].type != type) {
                return -1;
            }
            if (is_vertex) {
                prog->varyings[i].vs_def = 1;
            } else {
                prog->varyings[i].fs_def = 1;
            }
            return (int)i;
        }
    }
    if (prog->varying_count >= G_MAX_VARYINGS) {
        return -1;
    }
    snprintf(prog->varyings[prog->varying_count].name,
             sizeof prog->varyings[prog->varying_count].name, "%s", name);
    prog->varyings[prog->varying_count].type = type;
    prog->varyings[prog->varying_count].vs_def = is_vertex ? 1 : 0;
    prog->varyings[prog->varying_count].fs_def = is_vertex ? 0 : 1;
    return (int)prog->varying_count++;
}

static int intern_attr(QsGlslProgram *prog, const char *name, int type) {
    uint32_t i;
    for (i = 0u; i < prog->attr_count; i++) {
        if (strcmp(prog->attrs[i].name, name) == 0) {
            return prog->attrs[i].type == type ? (int)i : -1;
        }
    }
    if (prog->attr_count >= G_MAX_ATTRS) {
        return -1;
    }
    snprintf(prog->attrs[prog->attr_count].name,
             sizeof prog->attrs[prog->attr_count].name, "%s", name);
    prog->attrs[prog->attr_count].type = type;
    return (int)prog->attr_count++;
}

static GExpr *parse_expression(Parser *p);

static GExpr *expr_new(Parser *p, EKind kind) {
    GExpr *e = (GExpr *)sh_alloc(p->sh, sizeof *e);
    if (e == NULL) {
        p_error(p, "expression node limit", NULL, peek(p)->line);
        return NULL;
    }
    e->kind = kind;
    return e;
}

static int is_swizzle_mask(const char *s) {
    size_t n = strlen(s), i;
    if (n == 0u || n > 4u) {
        return 0;
    }
    for (i = 0u; i < n; i++) {
        if (strchr("xyzwrgba_stpq", s[i]) == NULL) {
            return 0;
        }
    }
    return 1;
}

static GExpr *parse_primary(Parser *p) {
    Tok *t = peek(p);
    if (t->kind == TK_NUM) {
        GExpr *e = expr_new(p, E_NUM);
        if (e == NULL) {
            return NULL;
        }
        e->num = t->num;
        p->pos++;
        return e;
    }
    if (t->kind == TK_ID) {
        char name[48];
        GExpr *e;
        snprintf(name, sizeof name, "%s", t->text);
        p->pos++;
        if (strcmp(name, "true") == 0) {
            e = expr_new(p, E_NUM);
            if (e != NULL) {
                e->num = 1.0f;
            }
            return e;
        }
        if (strcmp(name, "false") == 0) {
            e = expr_new(p, E_NUM);
            if (e != NULL) {
                e->num = 0.0f;
            }
            return e;
        }
        if (accept(p, "(")) {
            GExpr **args = NULL;
            uint32_t nargs = 0u, cap = 0u;
            if (!accept(p, ")")) {
                for (;;) {
                    GExpr *arg;
                    if (p->depth >= G_MAX_DEPTH) {
                        p_error(p, "expression nesting limit", NULL,
                                peek(p)->line);
                        return NULL;
                    }
                    p->depth++;
                    arg = parse_expression(p);
                    p->depth--;
                    if (p->error || arg == NULL) {
                        return NULL;
                    }
                    if (nargs == cap) {
                        uint32_t ncap = cap == 0u ? 4u : cap * 2u;
                        GExpr **na;
                        if (ncap > G_MAX_ARGS) {
                            ncap = G_MAX_ARGS;
                        }
                        if (ncap <= nargs) {
                            p_error(p, "too many call arguments", NULL,
                                    peek(p)->line);
                            return NULL;
                        }
                        na = (GExpr **)sh_alloc(
                            p->sh, sizeof(GExpr *) * (size_t)ncap);
                        if (na == NULL) {
                            p_error(p, "call argument limit", NULL,
                                    peek(p)->line);
                            return NULL;
                        }
                        if (nargs > 0u) {
                            memcpy(na, args, sizeof(GExpr *) * (size_t)nargs);
                        }
                        args = na;
                        cap = ncap;
                    }
                    args[nargs++] = arg;
                    if (accept(p, ",")) {
                        continue;
                    }
                    if (!expect(p, ")")) {
                        return NULL;
                    }
                    break;
                }
            }
            e = expr_new(p, E_CALL);
            if (e == NULL) {
                return NULL;
            }
            snprintf(e->text, sizeof e->text, "%s", name);
            e->args = args;
            e->nargs = nargs;
            return e;
        }
        e = expr_new(p, E_VAR);
        if (e == NULL) {
            return NULL;
        }
        snprintf(e->text, sizeof e->text, "%s", name);
        return e;
    }
    if (accept(p, "(")) {
        GExpr *e;
        if (p->depth >= G_MAX_DEPTH) {
            p_error(p, "expression nesting limit", NULL, t->line);
            return NULL;
        }
        p->depth++;
        e = parse_expression(p);
        p->depth--;
        if (!expect(p, ")")) {
            return NULL;
        }
        return e;
    }
    p_error(p, "unexpected token in expression", t->text, t->line);
    return NULL;
}

static GExpr *parse_postfix(Parser *p) {
    GExpr *e = parse_primary(p);
    if (e == NULL) {
        return NULL;
    }
    while (accept(p, ".")) {
        Tok *t = peek(p);
        GExpr *sw;
        if (t->kind != TK_ID || !is_swizzle_mask(t->text)) {
            p_error(p, "bad swizzle '%s'", t->text, t->line);
            return NULL;
        }
        sw = expr_new(p, E_SWIZZLE);
        if (sw == NULL) {
            return NULL;
        }
        sw->a = e;
        snprintf(sw->text, sizeof sw->text, "%s", t->text);
        p->pos++;
        e = sw;
    }
    if (accept(p, "[")) {
        p_error(p, "array indexing is not supported by this GLSL subset",
                NULL, peek(p)->line);
        return NULL;
    }
    return e;
}

static GExpr *parse_unary(Parser *p) {
    if (tok_is(p, "-") || tok_is(p, "!") || tok_is(p, "+")) {
        char op[8];
        GExpr *e;
        GExpr *a;
        snprintf(op, sizeof op, "%.7s", peek(p)->text);
        p->pos++;
        if (p->depth >= G_MAX_DEPTH) {
            p_error(p, "expression nesting limit", NULL, peek(p)->line);
            return NULL;
        }
        p->depth++;
        a = parse_unary(p);
        p->depth--;
        if (a == NULL) {
            return NULL;
        }
        e = expr_new(p, E_UNARY);
        if (e == NULL) {
            return NULL;
        }
        snprintf(e->text, sizeof e->text, "%s", op);
        e->a = a;
        return e;
    }
    if (tok_is(p, "++") || tok_is(p, "--")) {
        p_error(p, "increment/decrement is not supported by this subset", NULL,
                peek(p)->line);
        return NULL;
    }
    return parse_postfix(p);
}

static GExpr *make_binary(Parser *p, const char *op, GExpr *a, GExpr *b) {
    GExpr *e = expr_new(p, E_BINARY);
    if (e == NULL) {
        return NULL;
    }
    snprintf(e->text, sizeof e->text, "%s", op);
    e->a = a;
    e->b = b;
    return e;
}

static GExpr *parse_mul(Parser *p) {
    GExpr *e = parse_unary(p);
    while (e != NULL && (tok_is(p, "*") || tok_is(p, "/") || tok_is(p, "%"))) {
        char op[8];
        GExpr *b;
        snprintf(op, sizeof op, "%.7s", peek(p)->text);
        p->pos++;
        b = parse_unary(p);
        if (b == NULL) {
            return NULL;
        }
        e = make_binary(p, op, e, b);
    }
    return e;
}

static GExpr *parse_add(Parser *p) {
    GExpr *e = parse_mul(p);
    while (e != NULL && (tok_is(p, "+") || tok_is(p, "-"))) {
        char op[8];
        GExpr *b;
        snprintf(op, sizeof op, "%.7s", peek(p)->text);
        p->pos++;
        b = parse_mul(p);
        if (b == NULL) {
            return NULL;
        }
        e = make_binary(p, op, e, b);
    }
    return e;
}

static GExpr *parse_rel(Parser *p) {
    GExpr *e = parse_add(p);
    while (e != NULL && (tok_is(p, "<") || tok_is(p, ">") ||
                         tok_is(p, "<=") || tok_is(p, ">="))) {
        char op[8];
        GExpr *b;
        snprintf(op, sizeof op, "%.7s", peek(p)->text);
        p->pos++;
        b = parse_add(p);
        if (b == NULL) {
            return NULL;
        }
        e = make_binary(p, op, e, b);
    }
    return e;
}

static GExpr *parse_eq(Parser *p) {
    GExpr *e = parse_rel(p);
    while (e != NULL && (tok_is(p, "==") || tok_is(p, "!="))) {
        char op[8];
        GExpr *b;
        snprintf(op, sizeof op, "%.7s", peek(p)->text);
        p->pos++;
        b = parse_rel(p);
        if (b == NULL) {
            return NULL;
        }
        e = make_binary(p, op, e, b);
    }
    return e;
}

static GExpr *parse_and(Parser *p) {
    GExpr *e = parse_eq(p);
    while (e != NULL && accept(p, "&&")) {
        GExpr *b = parse_eq(p);
        if (b == NULL) {
            return NULL;
        }
        e = make_binary(p, "&&", e, b);
    }
    return e;
}

static GExpr *parse_or(Parser *p) {
    GExpr *e = parse_and(p);
    while (e != NULL && accept(p, "||")) {
        GExpr *b = parse_and(p);
        if (b == NULL) {
            return NULL;
        }
        e = make_binary(p, "||", e, b);
    }
    return e;
}

static GExpr *parse_ternary(Parser *p) {
    GExpr *e = parse_or(p);
    if (e != NULL && accept(p, "?")) {
        GExpr *b;
        GExpr *c;
        GExpr *t;
        if (p->depth >= G_MAX_DEPTH) {
            p_error(p, "expression nesting limit", NULL, peek(p)->line);
            return NULL;
        }
        p->depth++;
        b = parse_expression(p);
        p->depth--;
        if (b == NULL || !expect(p, ":")) {
            return NULL;
        }
        c = parse_ternary(p);
        if (c == NULL) {
            return NULL;
        }
        t = expr_new(p, E_TERNARY);
        if (t == NULL) {
            return NULL;
        }
        t->a = e;
        t->b = b;
        t->c = c;
        e = t;
    }
    return e;
}

static GExpr *parse_expression(Parser *p) {
    GExpr *lhs = parse_ternary(p);
    if (lhs == NULL) {
        return NULL;
    }
    if (tok_is(p, "=") || tok_is(p, "+=") || tok_is(p, "-=") ||
        tok_is(p, "*=") || tok_is(p, "/=")) {
        char op[8];
        GExpr *rhs;
        GExpr *e;
        snprintf(op, sizeof op, "%.7s", peek(p)->text);
        p->pos++;
        rhs = parse_expression(p);
        if (rhs == NULL) {
            return NULL;
        }
        e = expr_new(p, E_ASSIGN);
        if (e == NULL) {
            return NULL;
        }
        snprintf(e->text, sizeof e->text, "%s", op);
        e->a = lhs;
        e->b = rhs;
        return e;
    }
    return lhs;
}

static GStmt *stmt_new(Parser *p, SKind kind) {
    GStmt *s = (GStmt *)sh_alloc(p->sh, sizeof *s);
    if (s == NULL) {
        p_error(p, "statement node limit", NULL, peek(p)->line);
        return NULL;
    }
    s->kind = kind;
    return s;
}

static void append_stmt(GStmt **head, GStmt **tail, GStmt *s) {
    GStmt *end = s;
    if (s == NULL) {
        return;
    }
    while (end->next != NULL) {
        end = end->next;
    }
    if (*head == NULL) {
        *head = s;
    } else {
        (*tail)->next = s;
    }
    *tail = end;
}

static int parse_type_and_quals(Parser *p, int *kind_out, int allow_local);

static GStmt *parse_statement(Parser *p) {
    if (p->depth >= G_MAX_DEPTH) {
        p_error(p, "statement nesting limit", NULL, peek(p)->line);
        return NULL;
    }
    if (accept(p, ";")) {
        return stmt_new(p, S_BLOCK);
    }
    if (accept(p, "{")) {
        GStmt *blk = stmt_new(p, S_BLOCK);
        GStmt *head = NULL;
        GStmt *tail = NULL;
        if (blk == NULL) {
            return NULL;
        }
        p->depth++;
        while (!p->error && !accept(p, "}")) {
            GStmt *s;
            if (peek(p)->kind == TK_EOF) {
                p_error(p, "unterminated block", NULL, peek(p)->line);
                break;
            }
            s = parse_statement(p);
            if (s != NULL) {
                append_stmt(&head, &tail, s);
            }
        }
        p->depth--;
        blk->body = head;
        return blk;
    }
    if (accept(p, "if")) {
        GStmt *s = stmt_new(p, S_IF);
        if (s == NULL || !expect(p, "(")) {
            return NULL;
        }
        p->depth++;
        s->cond = parse_expression(p);
        p->depth--;
        if (s->cond == NULL || !expect(p, ")")) {
            return NULL;
        }
        s->body = parse_statement(p);
        if (s->body == NULL) {
            return NULL;
        }
        if (accept(p, "else")) {
            s->else_body = parse_statement(p);
            if (s->else_body == NULL) {
                return NULL;
            }
        }
        return s;
    }
    if (accept(p, "while")) {
        GStmt *s = stmt_new(p, S_WHILE);
        if (s == NULL || !expect(p, "(")) {
            return NULL;
        }
        p->depth++;
        s->cond = parse_expression(p);
        p->depth--;
        if (s->cond == NULL || !expect(p, ")")) {
            return NULL;
        }
        s->body = parse_statement(p);
        return s;
    }
    if (accept(p, "for")) {
        GStmt *s = stmt_new(p, S_FOR);
        GStmt *init = NULL;
        if (s == NULL || !expect(p, "(")) {
            return NULL;
        }
        p->depth++;
        if (!tok_is(p, ";")) {
            if (is_qualifier(peek(p)->text) || is_type_token(peek(p)->text)) {
                int kind = 0;
                GStmt *tail = NULL;
                if (!parse_type_and_quals(p, &kind, 1)) {
                    p->depth--;
                    return NULL;
                }
                (void)kind;
                for (;;) {
                    GStmt *d = stmt_new(p, S_DECL);
                    Tok *nt = peek(p);
                    if (d == NULL || nt->kind != TK_ID) {
                        p_error(p, "expected variable name in for-init", NULL,
                                nt->line);
                        p->depth--;
                        return NULL;
                    }
                    snprintf(d->name, sizeof d->name, "%.31s", nt->text);
                    p->pos++;
                    d->vtype = p->last_type;
                    if (accept(p, "=")) {
                        d->expr = parse_expression(p);
                        if (d->expr == NULL) {
                            p->depth--;
                            return NULL;
                        }
                    }
                    append_stmt(&init, &tail, d);
                    if (!accept(p, ",")) {
                        break;
                    }
                }
            } else {
                GStmt *e = stmt_new(p, S_EXPR);
                if (e == NULL) {
                    p->depth--;
                    return NULL;
                }
                e->expr = parse_expression(p);
                if (e->expr == NULL) {
                    p->depth--;
                    return NULL;
                }
                init = e;
            }
        }
        if (!expect(p, ";")) {
            p->depth--;
            return NULL;
        }
        if (!tok_is(p, ";")) {
            s->cond = parse_expression(p);
            if (s->cond == NULL) {
                p->depth--;
                return NULL;
            }
        }
        if (!expect(p, ";")) {
            p->depth--;
            return NULL;
        }
        if (!tok_is(p, ")")) {
            s->step = parse_expression(p);
            if (s->step == NULL) {
                p->depth--;
                return NULL;
            }
        }
        p->depth--;
        if (!expect(p, ")")) {
            return NULL;
        }
        s->init = init;
        s->body = parse_statement(p);
        return s;
    }
    if (accept(p, "return")) {
        GStmt *s = stmt_new(p, S_RETURN);
        if (s == NULL) {
            return NULL;
        }
        if (!tok_is(p, ";")) {
            s->expr = parse_expression(p);
            if (s->expr == NULL) {
                return NULL;
            }
        }
        if (!expect(p, ";")) {
            return NULL;
        }
        return s;
    }
    if (tok_is(p, "discard")) {
        p_error(p, "discard is not supported by this GLSL subset", NULL,
                peek(p)->line);
        return NULL;
    }
    if (is_qualifier(peek(p)->text) || is_type_token(peek(p)->text)) {
        int kind = 0;
        int vtype;
        GStmt *head = NULL;
        GStmt *tail = NULL;
        if (!parse_type_and_quals(p, &kind, 1)) {
            return NULL;
        }
        (void)kind;
        vtype = p->last_type;
        for (;;) {
            GStmt *d = stmt_new(p, S_DECL);
            Tok *nt = peek(p);
            if (d == NULL || nt->kind != TK_ID) {
                p_error(p, "expected variable name", NULL, nt->line);
                return NULL;
            }
            snprintf(d->name, sizeof d->name, "%.31s", nt->text);
            p->pos++;
            d->vtype = vtype;
            if (accept(p, "=")) {
                d->expr = parse_expression(p);
                if (d->expr == NULL) {
                    return NULL;
                }
            }
            append_stmt(&head, &tail, d);
            if (!accept(p, ",")) {
                break;
            }
        }
        if (!expect(p, ";")) {
            return NULL;
        }
        return head;
    }
    {
        GStmt *s = stmt_new(p, S_EXPR);
        if (s == NULL) {
            return NULL;
        }
        s->expr = parse_expression(p);
        if (s->expr == NULL || !expect(p, ";")) {
            return NULL;
        }
        return s;
    }
}

static int parse_type_and_quals(Parser *p, int *kind_out, int allow_local) {
    int kind = 0;
    int t;
    while (peek(p)->kind == TK_ID && is_qualifier(peek(p)->text)) {
        const char *q = peek(p)->text;
        if (strcmp(q, "attribute") == 0) {
            kind = 1;
        } else if (strcmp(q, "uniform") == 0) {
            kind = 2;
        } else if (strcmp(q, "varying") == 0) {
            kind = 3;
        } else if (strcmp(q, "precision") == 0) {
            /* precision statement handled at top level */
            return 0;
        }
        p->pos++;
    }
    if (!is_type_token(peek(p)->text)) {
        p_error(p, "expected type name", peek(p)->text, peek(p)->line);
        return 0;
    }
    t = type_from_name(peek(p)->text);
    p->pos++;
    if (kind != 0 && allow_local) {
        p_error(p, "qualifier is only valid at global scope", NULL,
                peek(p)->line);
        return 0;
    }
    if (kind_out != NULL) {
        *kind_out = kind;
    }
    p->last_type = t;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Top-level parser                                                    */
/* ------------------------------------------------------------------ */

static int parse_function_params(Parser *p, GFunc *fn) {
    fn->nparams = 0;
    if (accept(p, ")")) {
        return 1;
    }
    if (tok_is(p, "void") && strcmp(peek_at(p, 1)->text, ")") == 0) {
        p->pos += 2;
        return 1;
    }
    for (;;) {
        int t;
        Tok *nt;
        while (peek(p)->kind == TK_ID && is_qualifier(peek(p)->text)) {
            if (strcmp(peek(p)->text, "precision") == 0) {
                p_error(p, "bad parameter qualifier", NULL, peek(p)->line);
                return 0;
            }
            p->pos++;
        }
        if (!is_type_token(peek(p)->text)) {
            p_error(p, "expected parameter type", peek(p)->text,
                    peek(p)->line);
            return 0;
        }
        t = type_from_name(peek(p)->text);
        p->pos++;
        nt = peek(p);
        if (nt->kind != TK_ID) {
            p_error(p, "expected parameter name", NULL, nt->line);
            return 0;
        }
        if ((uint32_t)fn->nparams >= G_MAX_PARAMS) {
            p_error(p, "too many parameters", NULL, nt->line);
            return 0;
        }
        fn->param_type[fn->nparams] = t;
        snprintf(fn->param_name[fn->nparams], sizeof fn->param_name[0], "%.31s",
                 nt->text);
        fn->nparams++;
        p->pos++;
        if (accept(p, ",")) {
            continue;
        }
        if (!expect(p, ")")) {
            return 0;
        }
        return 1;
    }
}

static int parse_global_decl(Parser *p, int kind, int type) {
    for (;;) {
        Tok *nt = peek(p);
        GExpr *init = NULL;
        int slot = -1;
        if (nt->kind != TK_ID) {
            p_error(p, "expected global variable name", NULL, nt->line);
            return 0;
        }
        if (kind == 1) {
            if (!p->is_vertex) {
                p_error(p, "attribute declared in fragment shader", NULL,
                        nt->line);
                return 0;
            }
            slot = intern_attr(p->prog, nt->text, type);
            if (slot < 0) {
                p_error(p, "attribute table full or type mismatch", NULL,
                        nt->line);
                return 0;
            }
        } else if (kind == 2) {
            slot = intern_uniform(p->prog, nt->text, type);
            if (slot < 0) {
                p_error(p, "uniform table full or type mismatch", NULL,
                        nt->line);
                return 0;
            }
        } else if (kind == 3) {
            slot = intern_varying(p->prog, nt->text, type, p->is_vertex);
            if (slot < 0) {
                p_error(p, "varying table full or type mismatch", NULL,
                        nt->line);
                return 0;
            }
        } else if (kind == 0 && p->sh->nglobals >= G_MAX_GLOBALS) {
            p_error(p, "global variable limit", NULL, nt->line);
            return 0;
        }
        p->pos++;
        if (accept(p, "=")) {
            init = parse_expression(p);
            if (init == NULL) {
                return 0;
            }
        }
        {
            GVar *g = &p->sh->globals[p->sh->nglobals];
            if (p->sh->nglobals >= G_MAX_GLOBALS) {
                p_error(p, "global variable limit", NULL, nt->line);
                return 0;
            }
            memset(g, 0, sizeof *g);
            snprintf(g->name, sizeof g->name, "%.31s", nt->text);
            g->kind = kind;
            g->type = type;
            g->slot = slot;
            g->has_init = init != NULL ? 1 : 0;
            g->init = init;
            p->sh->nglobals++;
        }
        if (accept(p, ",")) {
            continue;
        }
        if (!expect(p, ";")) {
            return 0;
        }
        return 1;
    }
}

static int parse_shader(Parser *p, const char *src, uint32_t len,
                        int is_vertex) {
    Tok toks[G_MAX_TOKENS];
    int nt = 0;
    char lexerr[QS_GLSL_LOG_MAX];
    p->toks = toks;
    p->nt = 0;
    p->pos = 0;
    p->is_vertex = is_vertex;
    p->sh->is_vertex = is_vertex;
    if (!lex_source(src, len, toks, (int)G_MAX_TOKENS, &nt, lexerr,
                    sizeof lexerr)) {
        p_error(p, "%s", lexerr, 1);
        return 0;
    }
    p->nt = nt;
    while (!p->error && peek(p)->kind != TK_EOF) {
        int kind = 0;
        int type;
        Tok *name_tok;
        if (accept(p, ";")) {
            continue;
        }
        if (tok_is(p, "precision")) {
            while (!p->error && peek(p)->kind != TK_EOF && !accept(p, ";")) {
                p->pos++;
            }
            continue;
        }
        {
            int q;
            while (peek(p)->kind == TK_ID && is_qualifier(peek(p)->text)) {
                const char *s = peek(p)->text;
                if (strcmp(s, "precision") == 0) {
                    /* standalone precision handled above */
                    break;
                }
                if (strcmp(s, "attribute") == 0) {
                    kind = 1;
                } else if (strcmp(s, "uniform") == 0) {
                    kind = 2;
                } else if (strcmp(s, "varying") == 0) {
                    kind = 3;
                }
                p->pos++;
            }
            q = 0;
            (void)q;
            while (peek(p)->kind == TK_ID && is_qualifier(peek(p)->text)) {
                p->pos++;
            }
        }
        if (!is_type_token(peek(p)->text)) {
            p_error(p, "expected declaration type", peek(p)->text,
                    peek(p)->line);
            return 0;
        }
        type = type_from_name(peek(p)->text);
        p->pos++;
        name_tok = peek(p);
        if (name_tok->kind != TK_ID) {
            p_error(p, "expected declaration name", NULL, name_tok->line);
            return 0;
        }
        p->pos++;
        if (accept(p, "(")) {
            GFunc *fn;
            if (kind != 0) {
                p_error(p, "qualified function declaration", NULL,
                        name_tok->line);
                return 0;
            }
            if (p->sh->nfuncs >= G_MAX_FUNCS) {
                p_error(p, "function limit", NULL, name_tok->line);
                return 0;
            }
            fn = &p->sh->funcs[p->sh->nfuncs];
            memset(fn, 0, sizeof *fn);
            snprintf(fn->name, sizeof fn->name, "%.31s", name_tok->text);
            fn->ret_type = type;
            if (!parse_function_params(p, fn)) {
                return 0;
            }
            if (accept(p, ";")) {
                /* prototype: skip; call resolves against the later body if any */
                continue;
            }
            p->depth++;
            fn->body = parse_statement(p);
            p->depth--;
            if (fn->body == NULL) {
                return 0;
            }
            p->sh->nfuncs++;
            continue;
        }
        /* Put the name token back for parse_global_decl. */
        p->pos--;
        if (!parse_global_decl(p, kind, type)) {
            return 0;
        }
    }
    return !p->error;
}

/* ------------------------------------------------------------------ */
/* Evaluator                                                           */
/* ------------------------------------------------------------------ */

typedef struct LocalVar {
    char name[32];
    int type;
    int depth;
    GVal val;
} LocalVar;

typedef struct EvalState {
    QsGlslProgram *prog;
    QsGlslShader *sh;
    const QsGlslExec *ex;
    LocalVar locals[G_MAX_LOCALS];
    uint32_t nlocals;
    int depth;
    GVal globals[G_MAX_GLOBALS];
    int globals_init;
    GVal ret_val;
    int call_depth;
    int loop_budget;
    int error;
    float frag_coord[4];
    int is_fragment;
} EvalState;

static int exec_stmt(EvalState *st, GStmt *s);

static int find_local(EvalState *st, const char *name) {
    int i;
    for (i = (int)st->nlocals - 1; i >= 0; i--) {
        if (strcmp(st->locals[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int find_global(QsGlslShader *sh, const char *name) {
    uint32_t i;
    for (i = 0u; i < sh->nglobals; i++) {
        if (strcmp(sh->globals[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static GFunc *find_func(QsGlslShader *sh, const char *name) {
    uint32_t i;
    for (i = 0u; i < sh->nfuncs; i++) {
        if (strcmp(sh->funcs[i].name, name) == 0 &&
            sh->funcs[i].body != NULL) {
            return &sh->funcs[i];
        }
    }
    return NULL;
}

static void add_local(EvalState *st, const char *name, int type,
                      const GVal *val) {
    LocalVar *lv;
    if (st->nlocals >= G_MAX_LOCALS) {
        st->error = 1;
        return;
    }
    lv = &st->locals[st->nlocals++];
    memset(lv, 0, sizeof *lv);
    snprintf(lv->name, sizeof lv->name, "%s", name);
    lv->type = type;
    lv->depth = st->depth;
    lv->val = val != NULL ? *val : val_zero(type);
    lv->val.type = type;
}

static void pop_scope(EvalState *st) {
    while (st->nlocals > 0u &&
           st->locals[st->nlocals - 1u].depth > st->depth) {
        st->nlocals--;
    }
    st->depth--;
}

static GVal eval_expr(EvalState *st, GExpr *e);

static GVal lookup_var(EvalState *st, const char *name) {
    int li = find_local(st, name);
    int gi;
    if (li >= 0) {
        return st->locals[li].val;
    }
    gi = find_global(st->sh, name);
    if (gi < 0) {
        st->error = 1;
        return val_zero(T_FLOAT);
    }
    {
        GVar *g = &st->sh->globals[gi];
        if (g->kind == 0) {
            return st->globals[gi];
        }
        if (g->kind == 1) {
            GVal v = val_zero(g->type);
            int n = type_comps(g->type), i;
            if (st->ex == NULL || st->ex->attrib_values == NULL ||
                g->slot < 0 || (uint32_t)g->slot >= st->prog->attr_count) {
                return v;
            }
            for (i = 0; i < n && i < 4; i++) {
                v.f[i] = st->ex->attrib_values[g->slot * 4 + i];
            }
            return v;
        }
        if (g->kind == 2) {
            GVal v = val_zero(g->type);
            int n = type_comps(g->type), i;
            if (st->ex == NULL || st->ex->uniform_values == NULL ||
                g->slot < 0 || (uint32_t)g->slot >= st->prog->uniform_count) {
                return v;
            }
            for (i = 0; i < n && i < 16; i++) {
                v.f[i] = st->ex->uniform_values[g->slot * 16 + i];
            }
            return v;
        }
        {
            GVal v = val_zero(g->type);
            int n = type_comps(g->type), i;
            if (st->ex == NULL || st->ex->varyings == NULL ||
                g->slot < 0 || (uint32_t)g->slot >= st->prog->varying_count) {
                return v;
            }
            for (i = 0; i < n && i < 4; i++) {
                v.f[i] = st->ex->varyings[g->slot * 4 + i];
            }
            return v;
        }
    }
}

static int store_var(EvalState *st, const char *name, const GVal *val) {
    int li = find_local(st, name);
    if (li >= 0) {
        int t = st->locals[li].type;
        st->locals[li].val = convert_val(val, t);
        return 0;
    }
    {
        int gi = find_global(st->sh, name);
        if (gi < 0) {
            st->error = 1;
            return -1;
        }
        {
            GVar *g = &st->sh->globals[gi];
            if (g->kind == 0) {
                st->globals[gi] = convert_val(val, g->type);
                return 0;
            }
            if (g->kind == 3) {
                int n = type_comps(g->type), i;
                GVal cv = convert_val(val, g->type);
                if (st->ex == NULL || st->ex->varyings == NULL ||
                    g->slot < 0 || (uint32_t)g->slot >= st->prog->varying_count) {
                    return 0;
                }
                for (i = 0; i < 4; i++) {
                    st->ex->varyings[g->slot * 4 + i] = i < n ? cv.f[i] : 0.0f;
                }
                return 0;
            }
        }
    }
    st->error = 1;
    return -1;
}

static int swizzle_index(char c) {
    switch (c) {
    case 'x':
    case 'r':
    case 's':
        return 0;
    case 'y':
    case 'g':
    case 't':
        return 1;
    case 'z':
    case 'b':
    case 'p':
        return 2;
    case 'w':
    case 'a':
    case 'q':
        return 3;
    default:
        return -1;
    }
}

static GVal apply_binary(EvalState *st, const char *op, const GVal *a,
                         const GVal *b) {
    int ca = type_comps(a->type), cb = type_comps(b->type), i;
    if (ca <= 0 || cb <= 0) {
        st->error = 1;
        return val_zero(T_FLOAT);
    }
    if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0) {
        int eq = 1;
        if (ca == 1 && cb == 1) {
            eq = a->f[0] == b->f[0];
        } else if (ca == cb) {
            for (i = 0; i < ca; i++) {
                if (a->f[i] != b->f[i]) {
                    eq = 0;
                    break;
                }
            }
        } else {
            eq = 0;
        }
        if (strcmp(op, "!=") == 0) {
            eq = !eq;
        }
        return val_scalar(eq ? 1.0f : 0.0f, T_BOOL);
    }
    if (strcmp(op, "<") == 0 || strcmp(op, ">") == 0 ||
        strcmp(op, "<=") == 0 || strcmp(op, ">=") == 0) {
        float x = a->f[0], y = b->f[0];
        int r = 0;
        if (strcmp(op, "<") == 0) {
            r = x < y;
        } else if (strcmp(op, ">") == 0) {
            r = x > y;
        } else if (strcmp(op, "<=") == 0) {
            r = x <= y;
        } else {
            r = x >= y;
        }
        return val_scalar(r ? 1.0f : 0.0f, T_BOOL);
    }
    if (strcmp(op, "+") == 0 || strcmp(op, "-") == 0 ||
        strcmp(op, "/") == 0 || strcmp(op, "%") == 0) {
        int rt;
        GVal out;
        if (is_matrix_type(a->type) || is_matrix_type(b->type)) {
            if (a->type != b->type) {
                st->error = 1;
                return val_zero(T_FLOAT);
            }
            rt = a->type;
        } else if (is_vector_type(a->type) && is_vector_type(b->type)) {
            if (ca != cb) {
                st->error = 1;
                return val_zero(T_FLOAT);
            }
            rt = a->type;
        } else if (is_vector_type(a->type)) {
            rt = a->type;
        } else if (is_vector_type(b->type)) {
            rt = b->type;
        } else {
            rt = T_FLOAT;
        }
        out = val_zero(rt);
        {
            int n = type_comps(rt);
            for (i = 0; i < n; i++) {
                float x = ca == 1 ? a->f[0] : a->f[i % ca];
                float y = cb == 1 ? b->f[0] : b->f[i % cb];
                float r = 0.0f;
                if (strcmp(op, "+") == 0) {
                    r = x + y;
                } else if (strcmp(op, "-") == 0) {
                    r = x - y;
                } else if (strcmp(op, "/") == 0) {
                    r = y == 0.0f ? 0.0f : x / y;
                } else {
                    r = y == 0.0f ? 0.0f : fmodf(x, y);
                }
                out.f[i] = r;
            }
        }
        return out;
    }
    if (strcmp(op, "*") == 0) {
        if (is_matrix_type(a->type) && is_matrix_type(b->type)) {
            int n = matrix_dim(a->type), row, col, k;
            GVal out;
            if (a->type != b->type) {
                st->error = 1;
                return val_zero(T_FLOAT);
            }
            out = val_zero(a->type);
            for (col = 0; col < n; col++) {
                for (row = 0; row < n; row++) {
                    float sum = 0.0f;
                    for (k = 0; k < n; k++) {
                        sum += a->f[col * n + k] * b->f[k * n + row];
                    }
                    out.f[col * n + row] = sum;
                }
            }
            return out;
        }
        if (is_matrix_type(a->type) && is_vector_type(b->type)) {
            int n = matrix_dim(a->type), row, col;
            GVal out;
            if (type_comps(b->type) != n) {
                st->error = 1;
                return val_zero(T_FLOAT);
            }
            out = val_zero(b->type);
            for (row = 0; row < n; row++) {
                float sum = 0.0f;
                for (col = 0; col < n; col++) {
                    sum += a->f[col * n + row] * b->f[col];
                }
                out.f[row] = sum;
            }
            return out;
        }
        if (is_vector_type(a->type) && is_matrix_type(b->type)) {
            int n = matrix_dim(b->type), row, col;
            GVal out;
            if (type_comps(a->type) != n) {
                st->error = 1;
                return val_zero(T_FLOAT);
            }
            out = val_zero(a->type);
            for (col = 0; col < n; col++) {
                float sum = 0.0f;
                for (row = 0; row < n; row++) {
                    sum += a->f[row] * b->f[col * n + row];
                }
                out.f[col] = sum;
            }
            return out;
        }
        if (is_matrix_type(a->type) || is_matrix_type(b->type)) {
            int rt = is_matrix_type(a->type) ? a->type : b->type;
            float s = is_matrix_type(a->type) ? b->f[0] : a->f[0];
            GVal out = val_zero(rt);
            int n = type_comps(rt);
            for (i = 0; i < n; i++) {
                out.f[i] = (is_matrix_type(a->type) ? a->f[i] : b->f[i]) * s;
            }
            return out;
        }
        {
            int rt = is_vector_type(a->type) ? a->type
                     : is_vector_type(b->type) ? b->type
                                               : T_FLOAT;
            int n = type_comps(rt);
            GVal out = val_zero(rt);
            if (is_vector_type(a->type) && is_vector_type(b->type) &&
                ca != cb) {
                st->error = 1;
                return val_zero(T_FLOAT);
            }
            for (i = 0; i < n; i++) {
                float x = ca == 1 ? a->f[0] : a->f[i % ca];
                float y = cb == 1 ? b->f[0] : b->f[i % cb];
                out.f[i] = x * y;
            }
            return out;
        }
    }
    st->error = 1;
    return val_zero(T_FLOAT);
}

static GVal make_constructor(EvalState *st, const char *name, GExpr **args,
                             uint32_t nargs) {
    int t = type_from_name(name);
    int n, i;
    GVal out;
    if (t < 0 || nargs == 0u) {
        st->error = 1;
        return val_zero(T_FLOAT);
    }
    if (t == T_SAMPLER2D) {
        st->error = 1;
        return val_zero(T_FLOAT);
    }
    n = type_comps(t);
    out = val_zero(t);
    if (t == T_FLOAT || t == T_INT || t == T_BOOL) {
        GVal v = eval_expr(st, args[0]);
        float x = v.f[0];
        if (t == T_BOOL) {
            x = x != 0.0f ? 1.0f : 0.0f;
        } else if (t == T_INT) {
            x = (float)(int)x;
        }
        out.f[0] = x;
        return out;
    }
    if (is_matrix_type(t) && nargs == 1u) {
        GVal v = eval_expr(st, args[0]);
        if (type_comps(v.type) == 1) {
            int d = matrix_dim(t);
            for (i = 0; i < d; i++) {
                out.f[i * d + i] = v.f[0];
            }
            return out;
        }
    }
    if (nargs == 1u && !is_matrix_type(t)) {
        GVal v = eval_expr(st, args[0]);
        if (type_comps(v.type) == 1) {
            for (i = 0; i < n; i++) {
                out.f[i] = v.f[0];
            }
            return out;
        }
    }
    {
        int comp = 0;
        for (i = 0; (uint32_t)i < nargs && comp < n; i++) {
            GVal v = eval_expr(st, args[i]);
            int vc = type_comps(v.type), k;
            if (st->error) {
                return val_zero(t);
            }
            for (k = 0; k < vc && comp < n; k++) {
                out.f[comp++] = v.f[k];
            }
        }
        return out;
    }
}

static GVal eval_builtin(EvalState *st, const char *name, GExpr **args,
                         uint32_t nargs, int *handled) {
    GVal a, b, c;
    int i, n;
    *handled = 1;
    if (strcmp(name, "texture2D") == 0) {
        GVal out = val_zero(T_VEC4);
        if (nargs != 2u) {
            st->error = 1;
            return out;
        }
        a = eval_expr(st, args[0]);
        b = eval_expr(st, args[1]);
        if (st->ex != NULL && st->ex->sample_texture != NULL) {
            float rgba[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            int unit = (int)(a.f[0] + 0.5f);
            if (st->ex->sample_texture(st->ex->texture_ctx, unit, b.f[0],
                                       b.f[1], rgba) == 0) {
                for (i = 0; i < 4; i++) {
                    out.f[i] = rgba[i];
                }
            }
        }
        return out;
    }
    if (strcmp(name, "dot") == 0) {
        if (nargs != 2u) {
            st->error = 1;
            return val_scalar(0.0f, T_FLOAT);
        }
        a = eval_expr(st, args[0]);
        b = eval_expr(st, args[1]);
        n = type_comps(a.type);
        if (n != type_comps(b.type)) {
            st->error = 1;
            return val_scalar(0.0f, T_FLOAT);
        }
        {
            float s = 0.0f;
            for (i = 0; i < n; i++) {
                s += a.f[i] * b.f[i];
            }
            return val_scalar(s, T_FLOAT);
        }
    }
    if (strcmp(name, "cross") == 0) {
        GVal out = val_zero(T_VEC3);
        if (nargs != 2u) {
            st->error = 1;
            return out;
        }
        a = eval_expr(st, args[0]);
        b = eval_expr(st, args[1]);
        if (type_comps(a.type) != 3 || type_comps(b.type) != 3) {
            st->error = 1;
            return out;
        }
        out.f[0] = a.f[1] * b.f[2] - a.f[2] * b.f[1];
        out.f[1] = a.f[2] * b.f[0] - a.f[0] * b.f[2];
        out.f[2] = a.f[0] * b.f[1] - a.f[1] * b.f[0];
        return out;
    }
    if (strcmp(name, "length") == 0) {
        float s = 0.0f;
        if (nargs != 1u) {
            st->error = 1;
            return val_scalar(0.0f, T_FLOAT);
        }
        a = eval_expr(st, args[0]);
        n = type_comps(a.type);
        for (i = 0; i < n; i++) {
            s += a.f[i] * a.f[i];
        }
        return val_scalar(sqrtf(s), T_FLOAT);
    }
    if (strcmp(name, "distance") == 0) {
        float s = 0.0f;
        if (nargs != 2u) {
            st->error = 1;
            return val_scalar(0.0f, T_FLOAT);
        }
        a = eval_expr(st, args[0]);
        b = eval_expr(st, args[1]);
        n = type_comps(a.type);
        for (i = 0; i < n; i++) {
            float d = a.f[i] - b.f[i];
            s += d * d;
        }
        return val_scalar(sqrtf(s), T_FLOAT);
    }
    if (strcmp(name, "normalize") == 0) {
        if (nargs != 1u) {
            st->error = 1;
            return val_zero(T_FLOAT);
        }
        a = eval_expr(st, args[0]);
        n = type_comps(a.type);
        {
            float s = 0.0f;
            GVal out = val_zero(a.type);
            for (i = 0; i < n; i++) {
                s += a.f[i] * a.f[i];
            }
            s = sqrtf(s);
            if (s <= 0.0f) {
                return out;
            }
            for (i = 0; i < n; i++) {
                out.f[i] = a.f[i] / s;
            }
            return out;
        }
    }
    if (strcmp(name, "mix") == 0) {
        GVal out;
        if (nargs != 3u) {
            st->error = 1;
            return val_zero(T_FLOAT);
        }
        a = eval_expr(st, args[0]);
        b = eval_expr(st, args[1]);
        c = eval_expr(st, args[2]);
        out = val_zero(a.type);
        n = type_comps(a.type);
        for (i = 0; i < n; i++) {
            float t = type_comps(c.type) == 1 ? c.f[0] : c.f[i % type_comps(c.type)];
            out.f[i] = a.f[i] * (1.0f - t) + b.f[i] * t;
        }
        return out;
    }
    if (strcmp(name, "clamp") == 0 || strcmp(name, "min") == 0 ||
        strcmp(name, "max") == 0) {
        GVal out;
        if (nargs != 3u && (strcmp(name, "clamp") == 0 || nargs != 2u)) {
            st->error = 1;
            return val_zero(T_FLOAT);
        }
        a = eval_expr(st, args[0]);
        b = eval_expr(st, args[1]);
        if (strcmp(name, "clamp") == 0) {
            c = eval_expr(st, args[2]);
        } else {
            c = b;
        }
        out = val_zero(a.type);
        n = type_comps(a.type);
        for (i = 0; i < n; i++) {
            float x = a.f[i];
            float y = type_comps(b.type) == 1 ? b.f[0] : b.f[i % type_comps(b.type)];
            float z = type_comps(c.type) == 1 ? c.f[0] : c.f[i % type_comps(c.type)];
            if (strcmp(name, "clamp") == 0) {
                out.f[i] = x < y ? y : (x > z ? z : x);
            } else if (strcmp(name, "min") == 0) {
                out.f[i] = x < y ? x : y;
            } else {
                out.f[i] = x > y ? x : y;
            }
        }
        return out;
    }
    if (strcmp(name, "abs") == 0 || strcmp(name, "sign") == 0 ||
        strcmp(name, "floor") == 0 || strcmp(name, "ceil") == 0 ||
        strcmp(name, "fract") == 0 || strcmp(name, "sin") == 0 ||
        strcmp(name, "cos") == 0 || strcmp(name, "tan") == 0 ||
        strcmp(name, "asin") == 0 || strcmp(name, "acos") == 0 ||
        strcmp(name, "exp") == 0 || strcmp(name, "exp2") == 0 ||
        strcmp(name, "log") == 0 || strcmp(name, "log2") == 0 ||
        strcmp(name, "sqrt") == 0 || strcmp(name, "inversesqrt") == 0 ||
        strcmp(name, "radians") == 0 || strcmp(name, "degrees") == 0) {
        GVal out;
        if (nargs != 1u) {
            st->error = 1;
            return val_zero(T_FLOAT);
        }
        a = eval_expr(st, args[0]);
        out = val_zero(a.type);
        n = type_comps(a.type);
        for (i = 0; i < n; i++) {
            float x = a.f[i], r = 0.0f;
            if (strcmp(name, "abs") == 0) {
                r = fabsf(x);
            } else if (strcmp(name, "sign") == 0) {
                r = x > 0.0f ? 1.0f : (x < 0.0f ? -1.0f : 0.0f);
            } else if (strcmp(name, "floor") == 0) {
                r = floorf(x);
            } else if (strcmp(name, "ceil") == 0) {
                r = ceilf(x);
            } else if (strcmp(name, "fract") == 0) {
                r = x - floorf(x);
            } else if (strcmp(name, "sin") == 0) {
                r = sinf(x);
            } else if (strcmp(name, "cos") == 0) {
                r = cosf(x);
            } else if (strcmp(name, "tan") == 0) {
                r = tanf(x);
            } else if (strcmp(name, "asin") == 0) {
                r = asinf(x);
            } else if (strcmp(name, "acos") == 0) {
                r = acosf(x);
            } else if (strcmp(name, "exp") == 0) {
                r = expf(x);
            } else if (strcmp(name, "exp2") == 0) {
                r = exp2f(x);
            } else if (strcmp(name, "log") == 0) {
                r = logf(x);
            } else if (strcmp(name, "log2") == 0) {
                r = log2f(x);
            } else if (strcmp(name, "sqrt") == 0) {
                r = x > 0.0f ? sqrtf(x) : 0.0f;
            } else if (strcmp(name, "inversesqrt") == 0) {
                r = x > 0.0f ? 1.0f / sqrtf(x) : 0.0f;
            } else if (strcmp(name, "radians") == 0) {
                r = x * 0.017453292519943295f;
            } else {
                r = x * 57.29577951308232f;
            }
            out.f[i] = r;
        }
        return out;
    }
    if (strcmp(name, "pow") == 0 || strcmp(name, "mod") == 0 ||
        strcmp(name, "step") == 0 || strcmp(name, "atan") == 0) {
        GVal out;
        if (nargs != 2u) {
            st->error = 1;
            return val_zero(T_FLOAT);
        }
        a = eval_expr(st, args[0]);
        b = eval_expr(st, args[1]);
        out = val_zero(a.type);
        n = type_comps(a.type);
        for (i = 0; i < n; i++) {
            float x = a.f[i];
            float y = type_comps(b.type) == 1 ? b.f[0] : b.f[i % type_comps(b.type)];
            if (strcmp(name, "pow") == 0) {
                out.f[i] = powf(x, y);
            } else if (strcmp(name, "mod") == 0) {
                out.f[i] = y == 0.0f ? 0.0f : x - y * floorf(x / y);
            } else if (strcmp(name, "step") == 0) {
                out.f[i] = y >= x ? 1.0f : 0.0f;
            } else {
                out.f[i] = atan2f(x, y);
            }
        }
        return out;
    }
    if (strcmp(name, "smoothstep") == 0) {
        GVal out;
        if (nargs != 3u) {
            st->error = 1;
            return val_zero(T_FLOAT);
        }
        a = eval_expr(st, args[0]);
        b = eval_expr(st, args[1]);
        c = eval_expr(st, args[2]);
        out = val_zero(c.type);
        n = type_comps(c.type);
        for (i = 0; i < n; i++) {
            float x = c.f[i];
            float e0 = type_comps(a.type) == 1 ? a.f[0] : a.f[i % type_comps(a.type)];
            float e1 = type_comps(b.type) == 1 ? b.f[0] : b.f[i % type_comps(b.type)];
            float t = e1 == e0 ? 0.0f : (x - e0) / (e1 - e0);
            if (t < 0.0f) {
                t = 0.0f;
            } else if (t > 1.0f) {
                t = 1.0f;
            }
            out.f[i] = t * t * (3.0f - 2.0f * t);
        }
        return out;
    }
    if (strcmp(name, "reflect") == 0) {
        GVal out;
        if (nargs != 2u) {
            st->error = 1;
            return val_zero(T_FLOAT);
        }
        a = eval_expr(st, args[0]);
        b = eval_expr(st, args[1]);
        n = type_comps(a.type);
        out = val_zero(a.type);
        {
            float d = 0.0f;
            for (i = 0; i < n; i++) {
                d += a.f[i] * b.f[i];
            }
            for (i = 0; i < n; i++) {
                out.f[i] = a.f[i] - 2.0f * d * b.f[i];
            }
        }
        return out;
    }
    *handled = 0;
    return val_zero(T_FLOAT);
}

static GVal call_user(EvalState *st, GFunc *fn, GExpr **args, uint32_t nargs) {
    uint32_t saved_nlocals = st->nlocals;
    int saved_depth = st->depth;
    int saved_loop = st->loop_budget;
    int rc;
    GVal ret;
    uint32_t i;
    if (nargs != (uint32_t)fn->nparams || st->call_depth > 24) {
        st->error = 1;
        return val_zero(fn->ret_type);
    }
    st->call_depth++;
    st->nlocals = 0u;
    st->depth = 0;
    st->loop_budget = G_LOOP_LIMIT;
    for (i = 0u; i < nargs; i++) {
        GVal v = eval_expr(st, args[i]);
        if (st->error) {
            st->nlocals = saved_nlocals;
            st->depth = saved_depth;
            st->loop_budget = saved_loop;
            st->call_depth--;
            return val_zero(fn->ret_type);
        }
        v = convert_val(&v, fn->param_type[i]);
        add_local(st, fn->param_name[i], fn->param_type[i], &v);
    }
    st->ret_val = val_zero(fn->ret_type);
    st->depth++;
    rc = exec_stmt(st, fn->body);
    st->depth--;
    (void)rc;
    ret = st->ret_val;
    ret.type = fn->ret_type;
    st->nlocals = saved_nlocals;
    st->depth = saved_depth;
    st->loop_budget = saved_loop;
    st->call_depth--;
    return ret;
}

static GVal eval_call(EvalState *st, GExpr *e) {
    int t = type_from_name(e->text);
    int handled = 0;
    GVal v;
    if (t >= 0) {
        return make_constructor(st, e->text, e->args, e->nargs);
    }
    v = eval_builtin(st, e->text, e->args, e->nargs, &handled);
    if (handled) {
        return v;
    }
    {
        GFunc *fn = find_func(st->sh, e->text);
        if (fn != NULL) {
            return call_user(st, fn, e->args, e->nargs);
        }
    }
    st->error = 1;
    return val_zero(T_FLOAT);
}

static GVal eval_assign(EvalState *st, GExpr *e) {
    GExpr *lhs = e->a;
    GVal rhs;
    const char *name;
    int swizzle = 0;
    const char *mask = NULL;
    GVal cur;
    GExpr *target = lhs;
    if (lhs->kind == E_SWIZZLE && lhs->a != NULL &&
        lhs->a->kind == E_VAR) {
        swizzle = 1;
        mask = lhs->text;
        target = lhs->a;
    }
    if (target->kind != E_VAR) {
        st->error = 1;
        return val_zero(T_FLOAT);
    }
    name = target->text;
    rhs = eval_expr(st, e->b);
    if (st->error) {
        return val_zero(T_FLOAT);
    }
    if (strcmp(e->text, "=") != 0) {
        char op[4];
        int li = find_local(st, name);
        cur = li >= 0 ? st->locals[li].val
                      : find_global(st->sh, name) >= 0 ? lookup_var(st, name)
                                                       : val_zero(T_FLOAT);
        snprintf(op, sizeof op, "%.1s", e->text);
        rhs = apply_binary(st, op, &cur, &rhs);
        if (st->error) {
            return val_zero(T_FLOAT);
        }
    }
    if (!swizzle) {
        if (store_var(st, name, &rhs) != 0) {
            return val_zero(T_FLOAT);
        }
        return rhs;
    }
    cur = lookup_var(st, name);
    {
        size_t n = strlen(mask), i;
        for (i = 0u; i < n; i++) {
            int idx = swizzle_index(mask[i]);
            int sc = type_comps(cur.type);
            if (idx < 0 || idx >= sc) {
                st->error = 1;
                return val_zero(T_FLOAT);
            }
            if (i < (size_t)type_comps(rhs.type)) {
                cur.f[idx] = rhs.f[i];
            }
        }
    }
    if (store_var(st, name, &cur) != 0) {
        return val_zero(T_FLOAT);
    }
    return cur;
}

static GVal eval_expr(EvalState *st, GExpr *e) {
    GVal v;
    if (e == NULL || st->error) {
        return val_zero(T_FLOAT);
    }
    switch (e->kind) {
    case E_NUM:
        return val_scalar(e->num, T_FLOAT);
    case E_VAR:
        return lookup_var(st, e->text);
    case E_SWIZZLE: {
        GVal src = eval_expr(st, e->a);
        size_t n = strlen(e->text), i;
        GVal out = val_zero(n == 1u ? T_FLOAT : n == 2u ? T_VEC2
                                    : n == 3u ? T_VEC3 : T_VEC4);
        int sc = type_comps(src.type);
        if (st->error) {
            return out;
        }
        for (i = 0u; i < n; i++) {
            int idx = swizzle_index(e->text[i]);
            if (idx < 0 || idx >= sc) {
                st->error = 1;
                return out;
            }
            out.f[i] = src.f[idx];
        }
        return out;
    }
    case E_UNARY: {
        GVal a = eval_expr(st, e->a);
        int n, i;
        if (st->error) {
            return val_zero(T_FLOAT);
        }
        if (strcmp(e->text, "!") == 0) {
            return val_scalar(val_true(&a) ? 0.0f : 1.0f, T_BOOL);
        }
        if (strcmp(e->text, "+") == 0) {
            return a;
        }
        n = type_comps(a.type);
        v = val_zero(a.type);
        for (i = 0; i < n; i++) {
            v.f[i] = -a.f[i];
        }
        return v;
    }
    case E_BINARY: {
        if (strcmp(e->text, "&&") == 0 || strcmp(e->text, "||") == 0) {
            GVal a = eval_expr(st, e->a);
            int ta;
            if (st->error) {
                return val_zero(T_BOOL);
            }
            ta = val_true(&a);
            if (strcmp(e->text, "&&") == 0 && !ta) {
                return val_scalar(0.0f, T_BOOL);
            }
            if (strcmp(e->text, "||") == 0 && ta) {
                return val_scalar(1.0f, T_BOOL);
            }
            v = eval_expr(st, e->b);
            return val_scalar(val_true(&v) ? 1.0f : 0.0f, T_BOOL);
        }
        {
            GVal a = eval_expr(st, e->a);
            GVal b = eval_expr(st, e->b);
            if (st->error) {
                return val_zero(T_FLOAT);
            }
            return apply_binary(st, e->text, &a, &b);
        }
    }
    case E_ASSIGN:
        return eval_assign(st, e);
    case E_TERNARY: {
        GVal cond = eval_expr(st, e->a);
        if (st->error) {
            return val_zero(T_FLOAT);
        }
        return val_true(&cond) ? eval_expr(st, e->b) : eval_expr(st, e->c);
    }
    case E_CALL:
        return eval_call(st, e);
    default:
        st->error = 1;
        return val_zero(T_FLOAT);
    }
}

static int exec_stmt(EvalState *st, GStmt *s) {
    GVal v;
    if (s == NULL || st->error) {
        return st->error ? -1 : 0;
    }
    switch (s->kind) {
    case S_BLOCK: {
        GStmt *cur = s->body;
        int rc = 0;
        st->depth++;
        while (cur != NULL && !st->error) {
            rc = exec_stmt(st, cur);
            if (rc != 0) {
                break;
            }
            cur = cur->next;
        }
        pop_scope(st);
        return rc;
    }
    case S_DECL:
        if (s->expr != NULL) {
            v = eval_expr(st, s->expr);
            if (st->error) {
                return -1;
            }
            v = convert_val(&v, s->vtype);
        } else {
            v = val_zero(s->vtype);
        }
        add_local(st, s->name, s->vtype, &v);
        return st->error ? -1 : 0;
    case S_EXPR:
        (void)eval_expr(st, s->expr);
        return st->error ? -1 : 0;
    case S_IF:
        v = eval_expr(st, s->cond);
        if (st->error) {
            return -1;
        }
        if (val_true(&v)) {
            return exec_stmt(st, s->body);
        }
        if (s->else_body != NULL) {
            return exec_stmt(st, s->else_body);
        }
        return 0;
    case S_RETURN:
        if (s->expr != NULL) {
            st->ret_val = eval_expr(st, s->expr);
        } else {
            st->ret_val = val_zero(T_VOID);
        }
        return st->error ? -1 : 1;
    case S_WHILE:
        for (;;) {
            int rc;
            v = eval_expr(st, s->cond);
            if (st->error) {
                return -1;
            }
            if (!val_true(&v)) {
                break;
            }
            if (st->loop_budget-- <= 0) {
                st->error = 1;
                return -1;
            }
            rc = exec_stmt(st, s->body);
            if (rc < 0) {
                return -1;
            }
            if (rc > 0) {
                return rc;
            }
        }
        return 0;
    case S_FOR:
        if (s->init != NULL) {
            int rc = exec_stmt(st, s->init);
            if (rc < 0) {
                return -1;
            }
        }
        for (;;) {
            int rc;
            if (s->cond != NULL) {
                v = eval_expr(st, s->cond);
                if (st->error) {
                    return -1;
                }
                if (!val_true(&v)) {
                    break;
                }
            }
            if (st->loop_budget-- <= 0) {
                st->error = 1;
                return -1;
            }
            rc = exec_stmt(st, s->body);
            if (rc < 0) {
                return -1;
            }
            if (rc > 0) {
                return rc;
            }
            if (s->step != NULL) {
                (void)eval_expr(st, s->step);
                if (st->error) {
                    return -1;
                }
            }
        }
        return 0;
    default:
        st->error = 1;
        return -1;
    }
}

static void init_globals(EvalState *st) {
    uint32_t i;
    st->globals_init = 1;
    for (i = 0u; i < st->sh->nglobals; i++) {
        GVar *g = &st->sh->globals[i];
        if (g->kind != 0) {
            continue;
        }
        if (g->has_init && g->init != NULL) {
            GVal v = eval_expr(st, g->init);
            st->globals[i] = convert_val(&v, g->type);
        } else {
            st->globals[i] = val_zero(g->type);
        }
    }
}

static int run_main(EvalState *st) {
    GFunc *main_fn = find_func(st->sh, "main");
    int rc;
    if (main_fn == NULL || main_fn->nparams != 0 || main_fn->ret_type != T_VOID) {
        st->error = 1;
        return -1;
    }
    st->depth = 0;
    st->loop_budget = G_LOOP_LIMIT;
    st->call_depth = 1;
    rc = exec_stmt(st, main_fn->body);
    return (rc < 0 || st->error) ? -1 : 0;
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

void qs_glsl_destroy(QsGlslProgram *p) {
    uint32_t i;
    if (p == NULL) {
        return;
    }
    if (p->vs != NULL) {
        for (i = 0u; i < p->vs->nallocs; i++) {
            free(p->vs->allocs[i]);
        }
        free(p->vs);
    }
    if (p->fs != NULL) {
        for (i = 0u; i < p->fs->nallocs; i++) {
            free(p->fs->allocs[i]);
        }
        free(p->fs);
    }
    free(p);
}

QsGlslProgram *qs_glsl_link(const char *vs, uint32_t vs_len, const char *fs,
                            uint32_t fs_len, char *log, uint32_t log_cap,
                            uint32_t *log_len) {
    QsGlslProgram *prog;
    Parser pv, pf;
    int okv, okf;
    if (log_len != NULL) {
        *log_len = 0u;
    }
    if (log != NULL && log_cap > 0u) {
        log[0] = '\0';
    }
    if (vs == NULL || fs == NULL || vs_len == 0u || fs_len == 0u) {
        if (log != NULL && log_cap > 0u) {
            snprintf(log, log_cap, "glsl: empty shader source");
        }
        if (log_len != NULL) {
            *log_len = (uint32_t)strlen(log != NULL ? log : "");
        }
        return NULL;
    }
    prog = (QsGlslProgram *)calloc(1u, sizeof *prog);
    if (prog == NULL) {
        return NULL;
    }
    prog->vs = (QsGlslShader *)calloc(1u, sizeof *prog->vs);
    prog->fs = (QsGlslShader *)calloc(1u, sizeof *prog->fs);
    if (prog->vs == NULL || prog->fs == NULL) {
        qs_glsl_destroy(prog);
        return NULL;
    }
    prog->vs->prog = prog;
    prog->fs->prog = prog;
    memset(&pv, 0, sizeof pv);
    memset(&pf, 0, sizeof pf);
    pv.prog = prog;
    pv.sh = prog->vs;
    pf.prog = prog;
    pf.sh = prog->fs;
    okv = parse_shader(&pv, vs, vs_len, 1);
    if (!okv) {
        if (log != NULL && log_cap > 0u) {
            snprintf(log, log_cap, "vertex %s", pv.err);
        }
        if (log_len != NULL) {
            *log_len = (uint32_t)strlen(log != NULL ? log : "");
        }
        qs_glsl_destroy(prog);
        return NULL;
    }
    okf = parse_shader(&pf, fs, fs_len, 0);
    if (!okf) {
        if (log != NULL && log_cap > 0u) {
            snprintf(log, log_cap, "fragment %s", pf.err);
        }
        if (log_len != NULL) {
            *log_len = (uint32_t)strlen(log != NULL ? log : "");
        }
        qs_glsl_destroy(prog);
        return NULL;
    }
    {
        uint32_t i;
        int linked = 1;
        if (find_func(prog->vs, "main") == NULL) {
            linked = 0;
            if (log != NULL && log_cap > 0u) {
                snprintf(log, log_cap, "glsl: vertex shader has no main()");
            }
        } else if (find_func(prog->fs, "main") == NULL) {
            linked = 0;
            if (log != NULL && log_cap > 0u) {
                snprintf(log, log_cap, "glsl: fragment shader has no main()");
            }
        }
        for (i = 0u; i < prog->varying_count && linked; i++) {
            if (!prog->varyings[i].vs_def || !prog->varyings[i].fs_def) {
                linked = 0;
                if (log != NULL && log_cap > 0u) {
                    snprintf(log, log_cap,
                             "glsl: varying %s is not declared in both stages",
                             prog->varyings[i].name);
                }
            }
        }
        if (!linked) {
            if (log_len != NULL) {
                *log_len = (uint32_t)strlen(log != NULL ? log : "");
            }
            qs_glsl_destroy(prog);
            return NULL;
        }
    }
    return prog;
}

uint32_t qs_glsl_uniform_count(const QsGlslProgram *p) {
    return p == NULL ? 0u : p->uniform_count;
}

const char *qs_glsl_uniform_name(const QsGlslProgram *p, uint32_t index) {
    if (p == NULL || index >= p->uniform_count) {
        return NULL;
    }
    return p->uniforms[index].name;
}

int qs_glsl_uniform_index(const QsGlslProgram *p, const char *name) {
    uint32_t i;
    if (p == NULL || name == NULL) {
        return -1;
    }
    for (i = 0u; i < p->uniform_count; i++) {
        if (strcmp(p->uniforms[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int qs_glsl_uniform_type(const QsGlslProgram *p, uint32_t index) {
    if (p == NULL || index >= p->uniform_count) {
        return T_VOID;
    }
    return p->uniforms[index].type;
}

uint32_t qs_glsl_attrib_count(const QsGlslProgram *p) {
    return p == NULL ? 0u : p->attr_count;
}

const char *qs_glsl_attrib_name(const QsGlslProgram *p, uint32_t index) {
    if (p == NULL || index >= p->attr_count) {
        return NULL;
    }
    return p->attrs[index].name;
}

int qs_glsl_attrib_index(const QsGlslProgram *p, const char *name) {
    uint32_t i;
    if (p == NULL || name == NULL) {
        return -1;
    }
    for (i = 0u; i < p->attr_count; i++) {
        if (strcmp(p->attrs[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int qs_glsl_attrib_type(const QsGlslProgram *p, uint32_t index) {
    if (p == NULL || index >= p->attr_count) {
        return T_VOID;
    }
    return p->attrs[index].type;
}

uint32_t qs_glsl_varying_count(const QsGlslProgram *p) {
    return p == NULL ? 0u : p->varying_count;
}

const char *qs_glsl_varying_name(const QsGlslProgram *p, uint32_t index) {
    if (p == NULL || index >= p->varying_count) {
        return NULL;
    }
    return p->varyings[index].name;
}

int qs_glsl_varying_components(const QsGlslProgram *p, uint32_t index) {
    if (p == NULL || index >= p->varying_count) {
        return 0;
    }
    return type_comps(p->varyings[index].type);
}

int qs_glsl_run_vertex(const QsGlslProgram *p, const QsGlslExec *ex,
                       float pos_out[4]) {
    EvalState st;
    int li;
    if (p == NULL || ex == NULL || pos_out == NULL || p->vs == NULL) {
        return -1;
    }
    memset(&st, 0, sizeof st);
    st.prog = (QsGlslProgram *)p;
    st.sh = p->vs;
    st.ex = ex;
    init_globals(&st);
    if (st.error) {
        return -1;
    }
    {
        GVal pos = val_zero(T_VEC4);
        pos.f[0] = 0.0f;
        pos.f[1] = 0.0f;
        pos.f[2] = 0.0f;
        pos.f[3] = 1.0f;
        st.nlocals = 0u;
        st.depth = 0;
        add_local(&st, "gl_Position", T_VEC4, &pos);
        {
            GVal ps = val_scalar(1.0f, T_FLOAT);
            add_local(&st, "gl_PointSize", T_FLOAT, &ps);
        }
        st.depth = 0;
        if (run_main(&st) != 0) {
            return -1;
        }
    }
    li = find_local(&st, "gl_Position");
    if (li < 0) {
        pos_out[0] = 0.0f;
        pos_out[1] = 0.0f;
        pos_out[2] = 0.0f;
        pos_out[3] = 1.0f;
    } else {
        int i;
        for (i = 0; i < 4; i++) {
            pos_out[i] = st.locals[li].val.f[i];
        }
    }
    return 0;
}

int qs_glsl_run_fragment(const QsGlslProgram *p, const QsGlslExec *ex,
                         const float *varyings, const float frag_coord[4],
                         float rgba[4]) {
    EvalState st;
    int li;
    if (p == NULL || ex == NULL || rgba == NULL || p->fs == NULL) {
        return -1;
    }
    memset(&st, 0, sizeof st);
    st.prog = (QsGlslProgram *)p;
    st.sh = p->fs;
    st.ex = ex;
    st.is_fragment = 1;
    if (frag_coord != NULL) {
        memcpy(st.frag_coord, frag_coord, sizeof st.frag_coord);
    }
    (void)varyings;
    init_globals(&st);
    if (st.error) {
        return -1;
    }
    {
        GVal fc = val_zero(T_VEC4);
        GVal color = val_zero(T_VEC4);
        GVal facing = val_scalar(1.0f, T_BOOL);
        int i;
        for (i = 0; i < 4; i++) {
            fc.f[i] = frag_coord != NULL ? frag_coord[i] : 0.0f;
        }
        color.f[3] = 1.0f;
        st.nlocals = 0u;
        st.depth = 0;
        add_local(&st, "gl_FragCoord", T_VEC4, &fc);
        add_local(&st, "gl_FragColor", T_VEC4, &color);
        add_local(&st, "gl_FrontFacing", T_BOOL, &facing);
        st.depth = 0;
        if (run_main(&st) != 0) {
            return -1;
        }
    }
    li = find_local(&st, "gl_FragColor");
    if (li < 0) {
        rgba[0] = 0.0f;
        rgba[1] = 0.0f;
        rgba[2] = 0.0f;
        rgba[3] = 1.0f;
    } else {
        int i;
        for (i = 0; i < 4; i++) {
            float x = st.locals[li].val.f[i];
            if (!(x == x)) {
                x = 0.0f;
            }
            rgba[i] = x;
        }
    }
    return 0;
}
