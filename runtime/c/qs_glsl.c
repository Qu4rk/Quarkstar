/* Quarkstar GLSL ES 1.00 subset compiler/interpreter. Original code; no game
 * data. See qs_glsl.h for scope and limitations. */
#include "qs_glsl.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define G_MAX_UNIFORMS 192u
#define G_MAX_VARYINGS 48u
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
    T_SAMPLER2D,
    T_SAMPLERCUBE
};

typedef struct GVal {
    int type;
    float f[16];
} GVal;

#define G_NAME_CAP 64

typedef struct QsGlslShader QsGlslShader;

typedef struct GUniform {
    char name[G_NAME_CAP];
    int type;
    int array_size; /* >0 on the base element of a uniform array */
    int hidden;     /* 1 for array elements after [0] */
} GUniform;

typedef struct GVarying {
    char name[G_NAME_CAP];
    int type;
    int vs_def;
    int fs_def;
} GVarying;

typedef struct GAttr {
    char name[G_NAME_CAP];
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
    case T_SAMPLERCUBE:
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
    if (strcmp(s, "samplerCube") == 0) {
        return T_SAMPLERCUBE;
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
        v->type == T_SAMPLER2D || v->type == T_SAMPLERCUBE) {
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
    char text[G_NAME_CAP];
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
            char buf[G_NAME_CAP];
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
    E_CALL,
    E_INDEX,
    E_INCDEC
} EKind;

typedef struct GExpr {
    EKind kind;
    int type_hint;
    char text[G_NAME_CAP]; /* variable/function/operator/swizzle mask */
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
    S_FOR,
    S_DISCARD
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
    char name[G_NAME_CAP];
    int vtype;
} GStmt;

typedef struct GVar {
    char name[G_NAME_CAP];
    int kind; /* 0=global, 1=attribute, 2=uniform, 3=varying */
    int type;
    int slot;
    int array_size; /* >0 for uniform arrays */
    int has_init;
    GExpr *init;
} GVar;

typedef struct GFunc {
    char name[G_NAME_CAP];
    int ret_type;
    int nparams;
    int param_type[G_MAX_PARAMS];
    char param_name[G_MAX_PARAMS][G_NAME_CAP];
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

static void p_raw_error(Parser *p, const char *msg) {
    if (!p->error) {
        p->error = 1;
        snprintf(p->err, sizeof p->err, "%s", msg != NULL ? msg : "");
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
    prog->uniforms[prog->uniform_count].array_size = 0;
    prog->uniforms[prog->uniform_count].hidden = 0;
    return (int)prog->uniform_count++;
}

static int intern_uniform_array(QsGlslProgram *prog, const char *name,
                                int type, int count) {
    int base;
    int i;
    char elem[G_NAME_CAP];
    if (count <= 0) {
        return -1;
    }
    snprintf(elem, sizeof elem, "%s[0]", name);
    for (base = 0; base < (int)prog->uniform_count; base++) {
        if (prog->uniforms[base].hidden == 0 &&
            strcmp(prog->uniforms[base].name, elem) == 0) {
            return base;
        }
    }
    if ((uint32_t)count > G_MAX_UNIFORMS - prog->uniform_count) {
        return -1;
    }
    base = (int)prog->uniform_count;
    for (i = 0; i < count; i++) {
        snprintf(elem, sizeof elem, "%s[%d]", name, i);
        snprintf(prog->uniforms[prog->uniform_count].name,
                 sizeof prog->uniforms[prog->uniform_count].name, "%s", elem);
        prog->uniforms[prog->uniform_count].type = type;
        prog->uniforms[prog->uniform_count].array_size = i == 0 ? count : 0;
        prog->uniforms[prog->uniform_count].hidden = i == 0 ? 0 : 1;
        prog->uniform_count++;
    }
    return base;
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

static int intern_varying_array(QsGlslProgram *prog, const char *name,
                                int type, int count, int is_vertex) {
    int base;
    int i;
    char elem[G_NAME_CAP];
    if (count <= 0) {
        return -1;
    }
    snprintf(elem, sizeof elem, "%s[0]", name);
    for (base = 0; base < (int)prog->varying_count; base++) {
        if (strcmp(prog->varyings[base].name, elem) == 0) {
            for (i = 0; i < count; i++) {
                uint32_t idx = (uint32_t)(base + i);
                if (idx >= prog->varying_count ||
                    prog->varyings[idx].type != type) {
                    return -1;
                }
                if (is_vertex) {
                    prog->varyings[idx].vs_def = 1;
                } else {
                    prog->varyings[idx].fs_def = 1;
                }
            }
            return base;
        }
    }
    if ((uint32_t)count > G_MAX_VARYINGS - prog->varying_count) {
        return -1;
    }
    base = (int)prog->varying_count;
    for (i = 0; i < count; i++) {
        snprintf(elem, sizeof elem, "%s[%d]", name, i);
        snprintf(prog->varyings[prog->varying_count].name,
                 sizeof prog->varyings[prog->varying_count].name, "%s", elem);
        prog->varyings[prog->varying_count].type = type;
        prog->varyings[prog->varying_count].vs_def = is_vertex ? 1 : 0;
        prog->varyings[prog->varying_count].fs_def = is_vertex ? 0 : 1;
        prog->varying_count++;
    }
    return base;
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
        char name[G_NAME_CAP];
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
    for (;;) {
        if (accept(p, ".")) {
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
        } else if (accept(p, "[")) {
            GExpr *idx;
            GExpr *ix;
            if (p->depth >= G_MAX_DEPTH) {
                p_error(p, "expression nesting limit", NULL, peek(p)->line);
                return NULL;
            }
            p->depth++;
            idx = parse_expression(p);
            p->depth--;
            if (idx == NULL || !expect(p, "]")) {
                return NULL;
            }
            ix = expr_new(p, E_INDEX);
            if (ix == NULL) {
                return NULL;
            }
            ix->a = e;
            ix->b = idx;
            e = ix;
        } else {
            break;
        }
    }
    if (tok_is(p, "++") || tok_is(p, "--")) {
        char op[8];
        GExpr *u;
        snprintf(op, sizeof op, "%.7s", peek(p)->text);
        p->pos++;
        u = expr_new(p, E_INCDEC);
        if (u == NULL) {
            return NULL;
        }
        snprintf(u->text, sizeof u->text, "%s", op);
        u->a = e;
        u->num = 1.0f; /* postfix: yields the previous value */
        e = u;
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
        e = expr_new(p, E_INCDEC);
        if (e == NULL) {
            return NULL;
        }
        snprintf(e->text, sizeof e->text, "%s", op);
        e->a = a;
        e->num = 0.0f; /* prefix: yields the new value */
        return e;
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
                    snprintf(d->name, sizeof d->name, "%s", nt->text);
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
    if (accept(p, "discard")) {
        GStmt *s = stmt_new(p, S_DISCARD);
        if (s == NULL) {
            return NULL;
        }
        if (!expect(p, ";")) {
            return NULL;
        }
        return s;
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
            snprintf(d->name, sizeof d->name, "%s", nt->text);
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
        snprintf(fn->param_name[fn->nparams], sizeof fn->param_name[0], "%s",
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
        int array_size = 0;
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
        } else if (kind == 0 && p->sh->nglobals >= G_MAX_GLOBALS) {
            p_error(p, "global variable limit", NULL, nt->line);
            return 0;
        }
        p->pos++;
        if (accept(p, "[")) {
            Tok *sz = peek(p);
            if (sz->kind != TK_NUM || sz->num < 1.0f || sz->num > 128.0f) {
                p_error(p, "expected array size", sz->text, sz->line);
                return 0;
            }
            array_size = (int)sz->num;
            p->pos++;
            if (!expect(p, "]")) {
                return 0;
            }
            if (kind != 2 && kind != 3) {
                p_error(p, "unsupported array qualifier", NULL, nt->line);
                return 0;
            }
        }
        if (kind == 1) {
            slot = intern_attr(p->prog, nt->text, type);
            if (slot < 0) {
                p_error(p, "attribute table full or type mismatch", NULL,
                        nt->line);
                return 0;
            }
        } else if (kind == 2) {
            slot = array_size > 0
                       ? intern_uniform_array(p->prog, nt->text, type,
                                              array_size)
                       : intern_uniform(p->prog, nt->text, type);
            if (slot < 0) {
                p_error(p, "uniform table full or type mismatch", NULL,
                        nt->line);
                return 0;
            }
        } else if (kind == 3) {
            slot = array_size > 0
                       ? intern_varying_array(p->prog, nt->text, type,
                                              array_size, p->is_vertex)
                       : intern_varying(p->prog, nt->text, type, p->is_vertex);
            if (slot < 0) {
                p_error(p, "varying table full or type mismatch", NULL,
                        nt->line);
                return 0;
            }
        }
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
            snprintf(g->name, sizeof g->name, "%s", nt->text);
            g->kind = kind;
            g->type = type;
            g->slot = slot;
            g->array_size = array_size;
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

/* ------------------------------------------------------------------ */
/* GLSL ES preprocessor (subset)                                       */
/* ------------------------------------------------------------------ */

#define G_MAX_MACROS 96u
#define G_MAX_MACRO_NAME 64u
#define G_MAX_MACRO_BODY 256u
#define G_MAX_MACRO_PARAMS 8u
#define G_MAX_COND 24
#define G_MAX_PRE_DEPTH 32
#define G_MAX_PRE_OUT (512u * 1024u)

typedef struct GPreMacro {
    char name[G_MAX_MACRO_NAME];
    char body[G_MAX_MACRO_BODY];
    int nparams; /* -1 = object-like, >= 0 = function-like */
    char params[G_MAX_MACRO_PARAMS][24];
} GPreMacro;

typedef struct GPreCond {
    int parent_active;
    int active;
    int taken;
    int else_seen;
} GPreCond;

typedef struct GPre {
    GPreMacro macros[G_MAX_MACROS];
    uint32_t nmacros;
    GPreCond cond[G_MAX_COND];
    int ncond;
    int error;
    char err[QS_GLSL_LOG_MAX];
} GPre;

typedef struct GStr {
    char *data;
    uint32_t len;
    uint32_t cap;
    int oom;
} GStr;

static void gstr_init(GStr *s) {
    s->data = NULL;
    s->len = 0u;
    s->cap = 0u;
    s->oom = 0;
}

static void gstr_free(GStr *s) {
    free(s->data);
    s->data = NULL;
    s->len = 0u;
    s->cap = 0u;
    s->oom = 0;
}

static int gstr_reserve(GStr *s, uint32_t need) {
    uint32_t cap;
    char *nd;
    if (s->oom) {
        return 0;
    }
    if (need > G_MAX_PRE_OUT) {
        s->oom = 1;
        return 0;
    }
    if (need <= s->cap) {
        return 1;
    }
    cap = s->cap == 0u ? 256u : s->cap;
    while (cap < need) {
        cap *= 2u;
    }
    if (cap > G_MAX_PRE_OUT) {
        cap = G_MAX_PRE_OUT;
    }
    if (need > cap) {
        s->oom = 1;
        return 0;
    }
    nd = (char *)realloc(s->data, cap);
    if (nd == NULL) {
        s->oom = 1;
        return 0;
    }
    s->data = nd;
    s->cap = cap;
    return 1;
}

static int gstr_add(GStr *s, const char *p, uint32_t n) {
    if (n == 0u) {
        return 1;
    }
    if (!gstr_reserve(s, s->len + n)) {
        return 0;
    }
    memcpy(s->data + s->len, p, n);
    s->len += n;
    return 1;
}

static int gstr_addc(GStr *s, char c) {
    return gstr_add(s, &c, 1u);
}

static int gstr_terminate(GStr *s) {
    if (!gstr_reserve(s, s->len + 1u)) {
        return 0;
    }
    s->data[s->len] = '\0';
    return 1;
}

static int pre_id_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int pre_id_char(char c) {
    return pre_id_start(c) || (c >= '0' && c <= '9');
}

static int pre_fail(GPre *p, int line, const char *msg, const char *arg) {
    if (!p->error) {
        p->error = 1;
        if (arg != NULL) {
            snprintf(p->err, sizeof p->err, "preprocessor line %d: %s %s",
                     line, msg, arg);
        } else {
            snprintf(p->err, sizeof p->err, "preprocessor line %d: %s", line,
                     msg);
        }
    }
    return 0;
}

static int pre_macro_find(GPre *p, const char *name) {
    uint32_t i;
    for (i = 0u; i < p->nmacros; i++) {
        if (p->macros[i].name[0] != '\0' &&
            strcmp(p->macros[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int pre_macro_store(GPre *p, const GPreMacro *src, int line) {
    int idx = pre_macro_find(p, src->name);
    if (idx < 0) {
        if (p->nmacros >= G_MAX_MACROS) {
            return pre_fail(p, line, "macro table full", NULL);
        }
        idx = (int)p->nmacros++;
    }
    p->macros[idx] = *src;
    return 1;
}

static void pre_macro_add(GPre *p, const char *name, const char *body) {
    GPreMacro m;
    memset(&m, 0, sizeof m);
    snprintf(m.name, sizeof m.name, "%s", name);
    snprintf(m.body, sizeof m.body, "%s", body);
    m.nparams = -1;
    (void)pre_macro_store(p, &m, 0);
}

static int pre_is_disabled(const char **dis, int ndis, const char *name) {
    int i;
    for (i = 0; i < ndis; i++) {
        if (strcmp(dis[i], name) == 0) {
            return 1;
        }
    }
    return 0;
}

static int pre_expand(GPre *p, const char *in, uint32_t in_len,
                      const char **dis, int ndis, int depth, GStr *out,
                      int line) {
    uint32_t i = 0u;
    if (depth > G_MAX_PRE_DEPTH) {
        return pre_fail(p, line, "macro expansion depth limit", NULL);
    }
    while (i < in_len && !p->error) {
        char c = in[i];
        if (pre_id_start(c)) {
            uint32_t st = i;
            char id[G_MAX_MACRO_NAME];
            uint32_t n;
            int mi;
            i++;
            while (i < in_len && pre_id_char(in[i])) {
                i++;
            }
            n = i - st;
            if (n >= sizeof id) {
                gstr_add(out, in + st, n);
                continue;
            }
            memcpy(id, in + st, n);
            id[n] = '\0';
            mi = pre_macro_find(p, id);
            if (mi >= 0 && !pre_is_disabled(dis, ndis, id)) {
                GPreMacro *m = &p->macros[mi];
                if (m->nparams < 0) {
                    const char *nd[G_MAX_PRE_DEPTH + 2];
                    int k;
                    if (ndis >= G_MAX_PRE_DEPTH + 1) {
                        return pre_fail(p, line, "macro expansion depth limit",
                                        NULL);
                    }
                    for (k = 0; k < ndis; k++) {
                        nd[k] = dis[k];
                    }
                    nd[ndis] = m->name;
                    if (!pre_expand(p, m->body,
                                    (uint32_t)strlen(m->body), nd, ndis + 1,
                                    depth + 1, out, line)) {
                        return 0;
                    }
                } else {
                    uint32_t j = i;
                    while (j < in_len && (in[j] == ' ' || in[j] == '\t')) {
                        j++;
                    }
                    if (j < in_len && in[j] == '(') {
                        const char *args[G_MAX_MACRO_PARAMS];
                        uint32_t alen[G_MAX_MACRO_PARAMS];
                        int nargs = 0;
                        uint32_t k = j + 1u;
                        int closed = 0;
                        while (k < in_len &&
                               (in[k] == ' ' || in[k] == '\t')) {
                            k++;
                        }
                        if (k < in_len && in[k] == ')') {
                            k++;
                            closed = 1;
                            if (m->nparams == 1) {
                                args[0] = in + k;
                                alen[0] = 0u;
                                nargs = 1;
                            }
                        } else {
                            for (;;) {
                                uint32_t ast, aend;
                                int pdepth = 0;
                                if (nargs >= m->nparams) {
                                    return pre_fail(p, line,
                                                    "too many macro arguments",
                                                    id);
                                }
                                ast = k;
                                while (k < in_len) {
                                    char ch = in[k];
                                    if (ch == '(') {
                                        pdepth++;
                                        k++;
                                        continue;
                                    }
                                    if (ch == ')') {
                                        if (pdepth == 0) {
                                            break;
                                        }
                                        pdepth--;
                                        k++;
                                        continue;
                                    }
                                    if (ch == ',' && pdepth == 0) {
                                        break;
                                    }
                                    k++;
                                }
                                if (k >= in_len) {
                                    return pre_fail(p, line,
                                                    "unterminated macro arguments",
                                                    id);
                                }
                                aend = k;
                                while (ast < aend &&
                                       (in[ast] == ' ' || in[ast] == '\t' ||
                                        in[ast] == '\r' || in[ast] == '\n')) {
                                    ast++;
                                }
                                while (aend > ast &&
                                       (in[aend - 1u] == ' ' ||
                                        in[aend - 1u] == '\t' ||
                                        in[aend - 1u] == '\r' ||
                                        in[aend - 1u] == '\n')) {
                                    aend--;
                                }
                                args[nargs] = in + ast;
                                alen[nargs] = aend - ast;
                                nargs++;
                                if (in[k] == ',') {
                                    k++;
                                    continue;
                                }
                                k++;
                                closed = 1;
                                break;
                            }
                        }
                        if (!closed) {
                            return pre_fail(p, line,
                                            "unterminated macro invocation", id);
                        }
                        if (nargs != m->nparams) {
                            return pre_fail(p, line,
                                            "macro argument count mismatch", id);
                        }
                        {
                            GStr sub;
                            const char *nd[G_MAX_PRE_DEPTH + 2];
                            const char *body = m->body;
                            uint32_t blen = (uint32_t)strlen(body);
                            uint32_t bi = 0u;
                            int kk;
                            gstr_init(&sub);
                            while (bi < blen) {
                                char bc = body[bi];
                                if (pre_id_start(bc)) {
                                    uint32_t bs = bi;
                                    char pid[24];
                                    int pi;
                                    bi++;
                                    while (bi < blen && pre_id_char(body[bi])) {
                                        bi++;
                                    }
                                    if (bi - bs < sizeof pid) {
                                        memcpy(pid, body + bs, bi - bs);
                                        pid[bi - bs] = '\0';
                                        for (pi = 0; pi < m->nparams; pi++) {
                                            if (strcmp(pid, m->params[pi]) == 0) {
                                                gstr_add(&sub, args[pi],
                                                         alen[pi]);
                                                break;
                                            }
                                        }
                                    } else {
                                        pi = m->nparams;
                                    }
                                    if (pi >= m->nparams) {
                                        gstr_add(&sub, body + bs, bi - bs);
                                    }
                                } else {
                                    gstr_addc(&sub, bc);
                                    bi++;
                                }
                            }
                            i = k;
                            if (sub.oom || ndis >= G_MAX_PRE_DEPTH + 1) {
                                gstr_free(&sub);
                                return pre_fail(p, line,
                                                sub.oom
                                                    ? "preprocessor output limit"
                                                    : "macro expansion depth limit",
                                                NULL);
                            }
                            for (kk = 0; kk < ndis; kk++) {
                                nd[kk] = dis[kk];
                            }
                            nd[ndis] = m->name;
                            {
                                int ok = pre_expand(
                                    p, sub.data != NULL ? sub.data : "",
                                    sub.len, nd, ndis + 1, depth + 1, out,
                                    line);
                                gstr_free(&sub);
                                if (!ok) {
                                    return 0;
                                }
                            }
                            continue;
                        }
                    } else {
                        gstr_add(out, id, n);
                    }
                }
            } else {
                gstr_add(out, id, n);
            }
        } else {
            gstr_addc(out, c);
            i++;
        }
    }
    if (out->oom) {
        return pre_fail(p, line, "preprocessor output limit", NULL);
    }
    return !p->error;
}

static int pre_defined_subst(GPre *p, const char *e, uint32_t len, GStr *out,
                             int line) {
    uint32_t i = 0u;
    while (i < len) {
        char c = e[i];
        if (pre_id_start(c)) {
            uint32_t st = i;
            uint32_t n;
            i++;
            while (i < len && pre_id_char(e[i])) {
                i++;
            }
            n = i - st;
            if (n == 7u && memcmp(e + st, "defined", 7u) == 0) {
                uint32_t j = i;
                char nm[G_MAX_MACRO_NAME];
                uint32_t nn = 0u;
                int paren = 0;
                while (j < len && (e[j] == ' ' || e[j] == '\t')) {
                    j++;
                }
                if (j < len && e[j] == '(') {
                    paren = 1;
                    j++;
                    while (j < len && (e[j] == ' ' || e[j] == '\t')) {
                        j++;
                    }
                }
                while (j < len && pre_id_char(e[j]) &&
                       nn + 1u < sizeof nm) {
                    nm[nn++] = e[j++];
                }
                nm[nn] = '\0';
                if (paren) {
                    while (j < len && (e[j] == ' ' || e[j] == '\t')) {
                        j++;
                    }
                    if (j < len && e[j] == ')') {
                        j++;
                    }
                }
                if (nn == 0u) {
                    return pre_fail(p, line, "bad defined() in #if", NULL);
                }
                i = j;
                gstr_addc(out, pre_macro_find(p, nm) >= 0 ? '1' : '0');
            } else {
                gstr_add(out, e + st, n);
            }
        } else {
            gstr_addc(out, c);
            i++;
        }
    }
    if (out->oom) {
        return pre_fail(p, line, "preprocessor output limit", NULL);
    }
    return 1;
}

typedef struct CondP {
    const char *s;
    uint32_t len;
    uint32_t pos;
    int err;
} CondP;

static void cond_skip(CondP *c) {
    while (c->pos < c->len &&
           (c->s[c->pos] == ' ' || c->s[c->pos] == '\t' ||
            c->s[c->pos] == '\r' || c->s[c->pos] == '\n')) {
        c->pos++;
    }
}

static long long cond_expr(CondP *c);

static long long cond_primary(CondP *c) {
    cond_skip(c);
    if (c->pos >= c->len) {
        c->err = 1;
        return 0;
    }
    if (c->s[c->pos] == '(') {
        long long v;
        c->pos++;
        v = cond_expr(c);
        cond_skip(c);
        if (c->pos < c->len && c->s[c->pos] == ')') {
            c->pos++;
        } else {
            c->err = 1;
        }
        return v;
    }
    if (c->s[c->pos] == '-' || c->s[c->pos] == '+' ||
        c->s[c->pos] == '!' || c->s[c->pos] == '~') {
        char op = c->s[c->pos++];
        long long v = cond_primary(c);
        if (op == '-') {
            return -v;
        }
        if (op == '!') {
            return !v;
        }
        if (op == '~') {
            return ~v;
        }
        return v;
    }
    if (c->s[c->pos] >= '0' && c->s[c->pos] <= '9') {
        char *endp = NULL;
        long long v = strtoll(c->s + c->pos, &endp, 0);
        if (endp == c->s + c->pos) {
            c->err = 1;
            return 0;
        }
        c->pos = (uint32_t)(endp - c->s);
        while (c->pos < c->len &&
               (c->s[c->pos] == 'u' || c->s[c->pos] == 'U' ||
                c->s[c->pos] == 'l' || c->s[c->pos] == 'L')) {
            c->pos++;
        }
        return v;
    }
    if (pre_id_start(c->s[c->pos])) {
        while (c->pos < c->len && pre_id_char(c->s[c->pos])) {
            c->pos++;
        }
        return 0;
    }
    c->err = 1;
    return 0;
}

static long long cond_mul(CondP *c) {
    long long v = cond_primary(c);
    for (;;) {
        char op;
        cond_skip(c);
        if (c->pos >= c->len) {
            return v;
        }
        op = c->s[c->pos];
        if (op != '*' && op != '/' && op != '%') {
            return v;
        }
        c->pos++;
        {
            long long r = cond_primary(c);
            if (op == '*') {
                v = v * r;
            } else if (r == 0) {
                v = 0;
            } else if (op == '/') {
                v = v / r;
            } else {
                v = v % r;
            }
        }
    }
}

static long long cond_add(CondP *c) {
    long long v = cond_mul(c);
    for (;;) {
        char op;
        cond_skip(c);
        if (c->pos >= c->len) {
            return v;
        }
        op = c->s[c->pos];
        if (op != '+' && op != '-') {
            return v;
        }
        c->pos++;
        {
            long long r = cond_mul(c);
            v = op == '+' ? v + r : v - r;
        }
    }
}

static long long cond_shift(CondP *c) {
    long long v = cond_add(c);
    for (;;) {
        cond_skip(c);
        if (c->pos + 1u < c->len && c->s[c->pos] == '<' &&
            c->s[c->pos + 1u] == '<') {
            long long r;
            c->pos += 2u;
            r = cond_add(c);
            v = (r >= 0 && r < 63) ? (v << r) : 0;
        } else if (c->pos + 1u < c->len && c->s[c->pos] == '>' &&
                   c->s[c->pos + 1u] == '>') {
            long long r;
            c->pos += 2u;
            r = cond_add(c);
            v = (r >= 0 && r < 63) ? (v >> r) : 0;
        } else {
            return v;
        }
    }
}

static long long cond_rel(CondP *c) {
    long long v = cond_shift(c);
    for (;;) {
        cond_skip(c);
        if (c->pos + 1u < c->len &&
            ((c->s[c->pos] == '<' && c->s[c->pos + 1u] == '=') ||
             (c->s[c->pos] == '>' && c->s[c->pos + 1u] == '='))) {
            char op = c->s[c->pos];
            long long r;
            c->pos += 2u;
            r = cond_shift(c);
            v = op == '<' ? v <= r : v >= r;
        } else if (c->pos < c->len &&
                   (c->s[c->pos] == '<' || c->s[c->pos] == '>')) {
            char op = c->s[c->pos];
            long long r;
            c->pos++;
            r = cond_shift(c);
            v = op == '<' ? v < r : v > r;
        } else {
            return v;
        }
    }
}

static long long cond_eq(CondP *c) {
    long long v = cond_rel(c);
    for (;;) {
        cond_skip(c);
        if (c->pos + 1u < c->len &&
            (c->s[c->pos] == '=' || c->s[c->pos] == '!') &&
            c->s[c->pos + 1u] == '=') {
            char op = c->s[c->pos];
            long long r;
            c->pos += 2u;
            r = cond_rel(c);
            v = op == '=' ? v == r : v != r;
        } else {
            return v;
        }
    }
}

static long long cond_band(CondP *c) {
    long long v = cond_eq(c);
    for (;;) {
        cond_skip(c);
        if (c->pos < c->len && c->s[c->pos] == '&' &&
            !(c->pos + 1u < c->len && c->s[c->pos + 1u] == '&')) {
            c->pos++;
            v = v & cond_eq(c);
        } else {
            return v;
        }
    }
}

static long long cond_bxor(CondP *c) {
    long long v = cond_band(c);
    for (;;) {
        cond_skip(c);
        if (c->pos < c->len && c->s[c->pos] == '^') {
            c->pos++;
            v = v ^ cond_band(c);
        } else {
            return v;
        }
    }
}

static long long cond_bor(CondP *c) {
    long long v = cond_bxor(c);
    for (;;) {
        cond_skip(c);
        if (c->pos < c->len && c->s[c->pos] == '|' &&
            !(c->pos + 1u < c->len && c->s[c->pos + 1u] == '|')) {
            c->pos++;
            v = v | cond_bxor(c);
        } else {
            return v;
        }
    }
}

static long long cond_and(CondP *c) {
    long long v = cond_bor(c);
    for (;;) {
        cond_skip(c);
        if (c->pos + 1u < c->len && c->s[c->pos] == '&' &&
            c->s[c->pos + 1u] == '&') {
            long long r;
            c->pos += 2u;
            r = cond_bor(c);
            v = (v != 0) && (r != 0);
        } else {
            return v;
        }
    }
}

static long long cond_expr(CondP *c) {
    long long v = cond_and(c);
    for (;;) {
        cond_skip(c);
        if (c->pos + 1u < c->len && c->s[c->pos] == '|' &&
            c->s[c->pos + 1u] == '|') {
            long long r;
            c->pos += 2u;
            r = cond_and(c);
            v = (v != 0) || (r != 0);
        } else {
            return v;
        }
    }
}

static int pre_eval_if(GPre *p, const char *expr, uint32_t len, int line,
                       int *out) {
    GStr d, ex;
    CondP cp;
    long long v;
    gstr_init(&d);
    gstr_init(&ex);
    if (!pre_defined_subst(p, expr, len, &d, line)) {
        gstr_free(&d);
        gstr_free(&ex);
        return 0;
    }
    if (!pre_expand(p, d.data != NULL ? d.data : "", d.len, NULL, 0, 0, &ex,
                    line)) {
        gstr_free(&d);
        gstr_free(&ex);
        return 0;
    }
    gstr_free(&d);
    if (ex.oom || !gstr_terminate(&ex)) {
        gstr_free(&ex);
        return pre_fail(p, line, "preprocessor output limit", NULL);
    }
    memset(&cp, 0, sizeof cp);
    cp.s = ex.data;
    cp.len = ex.len;
    v = cond_expr(&cp);
    cond_skip(&cp);
    if (cp.err || cp.pos != cp.len) {
        gstr_free(&ex);
        return pre_fail(p, line, "bad #if expression", NULL);
    }
    gstr_free(&ex);
    *out = v != 0;
    return 1;
}

static int pre_active(GPre *p) {
    return p->ncond == 0 ? 1 : p->cond[p->ncond - 1].active;
}

static int pre_handle_directive(GPre *p, const char *s, uint32_t len,
                                int line) {
    uint32_t i = 0u;
    char word[32];
    uint32_t wn = 0u;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) {
        i++;
    }
    while (i < len && pre_id_char(s[i]) && wn + 1u < sizeof word) {
        word[wn++] = s[i++];
    }
    word[wn] = '\0';
    while (i < len && (s[i] == ' ' || s[i] == '\t')) {
        i++;
    }
    if (strcmp(word, "if") == 0 || strcmp(word, "ifdef") == 0 ||
        strcmp(word, "ifndef") == 0) {
        int parent = pre_active(p);
        int cval = 0;
        GPreCond *c;
        if (p->ncond >= G_MAX_COND) {
            return pre_fail(p, line, "conditional nesting limit", NULL);
        }
        if (parent) {
            if (strcmp(word, "if") == 0) {
                int v = 0;
                if (!pre_eval_if(p, s + i, len - i, line, &v)) {
                    return 0;
                }
                cval = v;
            } else {
                char nm[G_MAX_MACRO_NAME];
                uint32_t nn = 0u;
                uint32_t j = i;
                while (j < len && pre_id_char(s[j]) &&
                       nn + 1u < sizeof nm) {
                    nm[nn++] = s[j++];
                }
                nm[nn] = '\0';
                if (nn == 0u) {
                    return pre_fail(p, line, "missing macro name", NULL);
                }
                cval = pre_macro_find(p, nm) >= 0;
                if (strcmp(word, "ifndef") == 0) {
                    cval = !cval;
                }
            }
        }
        c = &p->cond[p->ncond++];
        c->parent_active = parent;
        c->active = parent && cval;
        c->taken = c->active;
        c->else_seen = 0;
        return 1;
    }
    if (strcmp(word, "elif") == 0) {
        GPreCond *c;
        int v = 0;
        if (p->ncond <= 0) {
            return pre_fail(p, line, "#elif without #if", NULL);
        }
        c = &p->cond[p->ncond - 1];
        if (c->else_seen) {
            return pre_fail(p, line, "#elif after #else", NULL);
        }
        if (c->parent_active && !c->taken) {
            if (!pre_eval_if(p, s + i, len - i, line, &v)) {
                return 0;
            }
            c->active = v;
            c->taken = v;
        } else {
            c->active = 0;
        }
        return 1;
    }
    if (strcmp(word, "else") == 0) {
        GPreCond *c;
        if (p->ncond <= 0) {
            return pre_fail(p, line, "#else without #if", NULL);
        }
        c = &p->cond[p->ncond - 1];
        if (c->else_seen) {
            return pre_fail(p, line, "duplicate #else", NULL);
        }
        c->else_seen = 1;
        c->active = c->parent_active && !c->taken;
        c->taken = 1;
        return 1;
    }
    if (strcmp(word, "endif") == 0) {
        if (p->ncond <= 0) {
            return pre_fail(p, line, "#endif without #if", NULL);
        }
        p->ncond--;
        return 1;
    }
    if (!pre_active(p)) {
        return 1;
    }
    if (strcmp(word, "define") == 0) {
        const char *d = s + i;
        uint32_t dl = len - i;
        uint32_t k = 0u;
        GPreMacro m;
        memset(&m, 0, sizeof m);
        if (k >= dl || !pre_id_start(d[k])) {
            return pre_fail(p, line, "bad #define name", NULL);
        }
        {
            uint32_t ns = k;
            while (k < dl && pre_id_char(d[k])) {
                k++;
            }
            if (k - ns >= sizeof m.name) {
                return pre_fail(p, line, "macro name too long", NULL);
            }
            memcpy(m.name, d + ns, k - ns);
            m.name[k - ns] = '\0';
        }
        m.nparams = -1;
        if (k < dl && d[k] == '(') {
            k++;
            m.nparams = 0;
            while (k < dl && (d[k] == ' ' || d[k] == '\t')) {
                k++;
            }
            if (k < dl && d[k] == ')') {
                k++;
            } else {
                for (;;) {
                    uint32_t ps;
                    while (k < dl && (d[k] == ' ' || d[k] == '\t')) {
                        k++;
                    }
                    if (k >= dl || !pre_id_start(d[k])) {
                        return pre_fail(p, line, "bad macro parameter", NULL);
                    }
                    ps = k;
                    while (k < dl && pre_id_char(d[k])) {
                        k++;
                    }
                    if (m.nparams >= (int)G_MAX_MACRO_PARAMS) {
                        return pre_fail(p, line, "too many macro parameters",
                                        NULL);
                    }
                    if (k - ps >= sizeof m.params[0]) {
                        return pre_fail(p, line, "macro parameter name too long",
                                        NULL);
                    }
                    memcpy(m.params[m.nparams], d + ps, k - ps);
                    m.params[m.nparams][k - ps] = '\0';
                    m.nparams++;
                    while (k < dl && (d[k] == ' ' || d[k] == '\t')) {
                        k++;
                    }
                    if (k < dl && d[k] == ',') {
                        k++;
                        continue;
                    }
                    if (k < dl && d[k] == ')') {
                        k++;
                        break;
                    }
                    return pre_fail(p, line, "bad macro parameter list", NULL);
                }
            }
        }
        while (k < dl && (d[k] == ' ' || d[k] == '\t')) {
            k++;
        }
        {
            uint32_t be = dl;
            while (be > k && (d[be - 1u] == ' ' || d[be - 1u] == '\t' ||
                              d[be - 1u] == '\r')) {
                be--;
            }
            if (be - k >= sizeof m.body) {
                return pre_fail(p, line, "macro body too long", NULL);
            }
            memcpy(m.body, d + k, be - k);
            m.body[be - k] = '\0';
        }
        return pre_macro_store(p, &m, line);
    }
    if (strcmp(word, "undef") == 0) {
        char nm[G_MAX_MACRO_NAME];
        uint32_t nn = 0u;
        uint32_t j = i;
        int idx;
        while (j < len && pre_id_char(s[j]) && nn + 1u < sizeof nm) {
            nm[nn++] = s[j++];
        }
        nm[nn] = '\0';
        if (nn == 0u) {
            return pre_fail(p, line, "missing #undef name", NULL);
        }
        idx = pre_macro_find(p, nm);
        if (idx >= 0) {
            p->macros[idx].name[0] = '\0';
        }
        return 1;
    }
    if (strcmp(word, "error") == 0) {
        char msg[80];
        uint32_t n = len - i;
        if (n >= sizeof msg) {
            n = sizeof msg - 1u;
        }
        memcpy(msg, s + i, n);
        msg[n] = '\0';
        return pre_fail(p, line, "#error", msg);
    }
    if (strcmp(word, "version") == 0 || strcmp(word, "extension") == 0 ||
        strcmp(word, "pragma") == 0 || strcmp(word, "line") == 0) {
        return 1;
    }
    return pre_fail(p, line, "unknown preprocessor directive", word);
}

static int preprocess_source(const char *src, uint32_t len, int is_vertex,
                             char **out_buf, uint32_t *out_len, char *err,
                             uint32_t err_cap) {
    GPre p;
    GStr clean, out;
    uint32_t i;
    int line = 0;
    memset(&p, 0, sizeof p);
    gstr_init(&clean);
    gstr_init(&out);
    pre_macro_add(&p, "GL_ES", "1");
    pre_macro_add(&p, "__VERSION__", "100");
    if (!is_vertex) {
        pre_macro_add(&p, "GL_FRAGMENT_PRECISION_HIGH", "1");
    }
    i = 0u;
    while (i < len) {
        char c = src[i];
        if (c == '\\' && i + 1u < len && src[i + 1u] == '\n') {
            i += 2u;
            continue;
        }
        if (c == '\\' && i + 2u < len && src[i + 1u] == '\r' &&
            src[i + 2u] == '\n') {
            i += 3u;
            continue;
        }
        if (c == '\r') {
            gstr_addc(&clean, ' ');
            i++;
            continue;
        }
        if (c == '/' && i + 1u < len && src[i + 1u] == '/') {
            i += 2u;
            while (i < len && src[i] != '\n') {
                i++;
            }
            continue;
        }
        if (c == '/' && i + 1u < len && src[i + 1u] == '*') {
            i += 2u;
            while (i + 1u < len &&
                   !(src[i] == '*' && src[i + 1u] == '/')) {
                if (src[i] == '\n') {
                    gstr_addc(&clean, '\n');
                }
                i++;
            }
            if (i + 1u >= len) {
                snprintf(err, err_cap, "unterminated block comment");
                gstr_free(&clean);
                gstr_free(&out);
                return 0;
            }
            gstr_addc(&clean, ' ');
            i += 2u;
            continue;
        }
        gstr_addc(&clean, c);
        i++;
    }
    if (clean.oom) {
        snprintf(err, err_cap, "preprocessor output limit");
        gstr_free(&clean);
        gstr_free(&out);
        return 0;
    }
    {
        uint32_t pos = 0u;
        uint32_t clen = clean.len;
        while (pos <= clen) {
            uint32_t end = pos;
            uint32_t ls;
            while (end < clen && clean.data[end] != '\n') {
                end++;
            }
            line++;
            ls = pos;
            while (ls < end &&
                   (clean.data[ls] == ' ' || clean.data[ls] == '\t')) {
                ls++;
            }
            if (ls < end && clean.data[ls] == '#') {
                if (!pre_handle_directive(&p, clean.data + ls + 1u,
                                          end - ls - 1u, line)) {
                    break;
                }
                gstr_addc(&out, '\n');
            } else if (pre_active(&p)) {
                const char *nodis = NULL;
                if (!pre_expand(&p, clean.data + pos, end - pos, &nodis, 0, 0,
                                &out, line)) {
                    break;
                }
                gstr_addc(&out, '\n');
            } else {
                gstr_addc(&out, '\n');
            }
            if (end >= clen) {
                break;
            }
            pos = end + 1u;
        }
        if (!p.error && p.ncond != 0) {
            pre_fail(&p, line, "unterminated #if", NULL);
        }
    }
    if (out.oom) {
        pre_fail(&p, line, "preprocessor output limit", NULL);
    }
    gstr_free(&clean);
    if (p.error) {
        snprintf(err, err_cap, "%s", p.err);
        gstr_free(&out);
        return 0;
    }
    if (out.data == NULL) {
        out.data = (char *)malloc(1u);
        if (out.data == NULL) {
            snprintf(err, err_cap, "out of memory");
            return 0;
        }
        out.data[0] = '\0';
    }
    *out_buf = out.data;
    *out_len = out.len;
    return 1;
}

static int parse_shader(Parser *p, const char *src, uint32_t len,
                        int is_vertex) {
    Tok toks[G_MAX_TOKENS];
    int nt = 0;
    char lexerr[QS_GLSL_LOG_MAX];
    char *pre = NULL;
    uint32_t pre_len = 0u;
    char preerr[QS_GLSL_LOG_MAX];
    p->toks = toks;
    p->nt = 0;
    p->pos = 0;
    p->is_vertex = is_vertex;
    p->sh->is_vertex = is_vertex;
    preerr[0] = '\0';
    if (!preprocess_source(src, len, is_vertex, &pre, &pre_len, preerr,
                           sizeof preerr)) {
        p_raw_error(p, preerr[0] != '\0' ? preerr : "preprocessor error");
        return 0;
    }
    if (!lex_source(pre, pre_len, toks, (int)G_MAX_TOKENS, &nt, lexerr,
                    sizeof lexerr)) {
        free(pre);
        p_error(p, "%s", lexerr, 1);
        return 0;
    }
    free(pre);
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
            snprintf(fn->name, sizeof fn->name, "%s", name_tok->text);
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
    char name[G_NAME_CAP];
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
    int discarded;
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

static GVal lookup_uniform_slot(EvalState *st, int slot, int type) {
    GVal v = val_zero(type);
    int n = type_comps(type), i;
    if (st->ex == NULL || st->ex->uniform_values == NULL || slot < 0 ||
        (uint32_t)slot >= st->prog->uniform_count) {
        return v;
    }
    for (i = 0; i < n && i < 16; i++) {
        v.f[i] = st->ex->uniform_values[(uint32_t)slot * 16u + (uint32_t)i];
    }
    return v;
}

static GVal lookup_varying_slot(EvalState *st, int slot, int type) {
    GVal v = val_zero(type);
    int n = type_comps(type), i;
    if (st->ex == NULL || st->ex->varyings == NULL || slot < 0 ||
        (uint32_t)slot >= st->prog->varying_count) {
        return v;
    }
    for (i = 0; i < n && i < 4; i++) {
        v.f[i] = st->ex->varyings[(uint32_t)slot * 4u + (uint32_t)i];
    }
    return v;
}

static void store_varying_slot(EvalState *st, int slot, int type,
                               const GVal *val) {
    int n = type_comps(type), i;
    GVal cv;
    if (st->ex == NULL || st->ex->varyings == NULL || slot < 0 ||
        (uint32_t)slot >= st->prog->varying_count) {
        return;
    }
    cv = convert_val(val, type);
    for (i = 0; i < 4; i++) {
        st->ex->varyings[(uint32_t)slot * 4u + (uint32_t)i] =
            i < n ? cv.f[i] : 0.0f;
    }
}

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
            return lookup_uniform_slot(st, g->slot, g->type);
        }
        return lookup_varying_slot(st, g->slot, g->type);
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
    if (t == T_SAMPLER2D || t == T_SAMPLERCUBE) {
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
    if (strcmp(name, "texture2D") == 0 || strcmp(name, "textureCube") == 0) {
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
    if (lhs->kind == E_INDEX && lhs->a != NULL &&
        lhs->a->kind == E_VAR) {
        int gi = find_global(st->sh, lhs->a->text);
        if (gi >= 0) {
            GVar *ag = &st->sh->globals[gi];
            if (ag->kind == 3 && ag->array_size > 0) {
                GVal iv = eval_expr(st, lhs->b);
                int k;
                if (st->error) {
                    return val_zero(T_FLOAT);
                }
                k = (int)iv.f[0];
                if (k < 0 || k >= ag->array_size) {
                    st->error = 1;
                    return val_zero(T_FLOAT);
                }
                rhs = eval_expr(st, e->b);
                if (st->error) {
                    return val_zero(T_FLOAT);
                }
                if (strcmp(e->text, "=") != 0) {
                    char op[4];
                    cur = lookup_varying_slot(st, ag->slot + k, ag->type);
                    snprintf(op, sizeof op, "%.1s", e->text);
                    rhs = apply_binary(st, op, &cur, &rhs);
                    if (st->error) {
                        return val_zero(T_FLOAT);
                    }
                }
                store_varying_slot(st, ag->slot + k, ag->type, &rhs);
                return convert_val(&rhs, ag->type);
            }
        }
    }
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

static GVal eval_incdec(EvalState *st, GExpr *e) {
    GExpr *target = e->a;
    const char *name = NULL;
    const char *mask = NULL;
    GVal cur;
    GVal next;
    int n, i;
    int delta = strcmp(e->text, "++") == 0 ? 1 : -1;
    if (target == NULL) {
        st->error = 1;
        return val_zero(T_FLOAT);
    }
    if (target->kind == E_SWIZZLE && target->a != NULL &&
        target->a->kind == E_VAR) {
        mask = target->text;
        name = target->a->text;
    } else if (target->kind == E_VAR) {
        name = target->text;
    } else {
        st->error = 1;
        return val_zero(T_FLOAT);
    }
    cur = lookup_var(st, name);
    if (st->error) {
        return val_zero(T_FLOAT);
    }
    next = cur;
    if (mask != NULL) {
        if (strlen(mask) != 1u) {
            st->error = 1;
            return val_zero(T_FLOAT);
        }
        i = swizzle_index(mask[0]);
        n = type_comps(cur.type);
        if (i < 0 || i >= n) {
            st->error = 1;
            return val_zero(T_FLOAT);
        }
        next.f[i] += (float)delta;
    } else {
        n = type_comps(cur.type);
        if (n < 1) {
            st->error = 1;
            return val_zero(T_FLOAT);
        }
        for (i = 0; i < n; i++) {
            next.f[i] += (float)delta;
        }
    }
    if (store_var(st, name, &next) != 0) {
        return val_zero(T_FLOAT);
    }
    next = lookup_var(st, name);
    return e->num != 0.0f ? cur : next;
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
    case E_INDEX: {
        GVal base;
        GVal iv;
        int comps;
        int k;
        if (e->a != NULL && e->a->kind == E_VAR) {
            int gi = find_global(st->sh, e->a->text);
            if (gi >= 0) {
                GVar *ag = &st->sh->globals[gi];
                if ((ag->kind == 2 || ag->kind == 3) &&
                    ag->array_size > 0) {
                    iv = eval_expr(st, e->b);
                    if (st->error) {
                        return val_zero(T_FLOAT);
                    }
                    k = (int)iv.f[0];
                    if (k < 0 || k >= ag->array_size) {
                        st->error = 1;
                        return val_zero(T_FLOAT);
                    }
                    return ag->kind == 2
                               ? lookup_uniform_slot(st, ag->slot + k,
                                                     ag->type)
                               : lookup_varying_slot(st, ag->slot + k,
                                                     ag->type);
                }
            }
        }
        base = eval_expr(st, e->a);
        iv = eval_expr(st, e->b);
        if (st->error) {
            return val_zero(T_FLOAT);
        }
        if (is_matrix_type(base.type)) {
            int dim = matrix_dim(base.type);
            GVal out;
            int j;
            k = (int)iv.f[0];
            if (k < 0 || k >= dim) {
                st->error = 1;
                return val_zero(T_FLOAT);
            }
            out = val_zero(dim == 2 ? T_VEC2 : dim == 3 ? T_VEC3 : T_VEC4);
            for (j = 0; j < dim; j++) {
                out.f[j] = base.f[k * dim + j];
            }
            return out;
        }
        if (!is_vector_type(base.type)) {
            st->error = 1;
            return val_zero(T_FLOAT);
        }
        comps = type_comps(base.type);
        k = (int)iv.f[0];
        if (k < 0 || k >= comps) {
            st->error = 1;
            return val_zero(T_FLOAT);
        }
        {
            int stype = T_FLOAT;
            if (base.type == T_IVEC2 || base.type == T_IVEC3 ||
                base.type == T_IVEC4) {
                stype = T_INT;
            }
            return val_scalar(base.f[k], stype);
        }
    }
    case E_INCDEC:
        return eval_incdec(st, e);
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
    case S_DISCARD:
        st->discarded = 1;
        return 1;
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
        /* A varying declared in only one stage links: the other stage simply
         * does not write or read it (its value stays zero). Type mismatches
         * between stages are rejected while parsing (intern_varying). */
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
    size_t n;
    if (p == NULL || name == NULL) {
        return -1;
    }
    for (i = 0u; i < p->uniform_count; i++) {
        if (strcmp(p->uniforms[i].name, name) == 0) {
            return (int)i;
        }
    }
    if (strchr(name, '[') == NULL) {
        n = strlen(name);
        for (i = 0u; i < p->uniform_count; i++) {
            if (p->uniforms[i].hidden == 0 &&
                p->uniforms[i].array_size > 0 &&
                strncmp(p->uniforms[i].name, name, n) == 0 &&
                p->uniforms[i].name[n] == '[') {
                return (int)i;
            }
        }
    }
    return -1;
}

uint32_t qs_glsl_active_uniform_count(const QsGlslProgram *p) {
    uint32_t i, n = 0u;
    if (p == NULL) {
        return 0u;
    }
    for (i = 0u; i < p->uniform_count; i++) {
        if (p->uniforms[i].hidden == 0) {
            n++;
        }
    }
    return n;
}

static uint32_t active_uniform_slot(const QsGlslProgram *p, uint32_t index) {
    uint32_t i, k = 0u;
    for (i = 0u; i < p->uniform_count; i++) {
        if (p->uniforms[i].hidden == 0) {
            if (k == index) {
                return i;
            }
            k++;
        }
    }
    return p->uniform_count;
}

const char *qs_glsl_active_uniform_name(const QsGlslProgram *p,
                                        uint32_t index) {
    uint32_t slot;
    if (p == NULL) {
        return NULL;
    }
    slot = active_uniform_slot(p, index);
    if (slot >= p->uniform_count) {
        return NULL;
    }
    return p->uniforms[slot].name;
}

int qs_glsl_active_uniform_type(const QsGlslProgram *p, uint32_t index) {
    uint32_t slot;
    if (p == NULL) {
        return T_VOID;
    }
    slot = active_uniform_slot(p, index);
    if (slot >= p->uniform_count) {
        return T_VOID;
    }
    return p->uniforms[slot].type;
}

int qs_glsl_active_uniform_size(const QsGlslProgram *p, uint32_t index) {
    uint32_t slot;
    if (p == NULL) {
        return 0;
    }
    slot = active_uniform_slot(p, index);
    if (slot >= p->uniform_count) {
        return 0;
    }
    return p->uniforms[slot].array_size > 0
               ? p->uniforms[slot].array_size
               : 1;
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
        if (st.discarded) {
            return 1;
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
