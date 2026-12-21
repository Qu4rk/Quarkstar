/* Quarkstar GLSL ES preflight (C runtime, Phase 6).
 * Original code; no game data. */
#include "qs_shader.h"

#include <stdio.h>
#include <string.h>

static void set_log(QsShaderResult *r, const char *msg) {
    size_t n;
    r->ok = 0;
    if (msg == NULL) {
        msg = "";
    }
    n = strlen(msg);
    if (n >= sizeof r->log) {
        n = sizeof r->log - 1u;
    }
    memcpy(r->log, msg, n);
    r->log[n] = '\0';
    r->log_len = (uint32_t)n;
}

static int is_ident_start(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int is_ident_char(int c) {
    return is_ident_start(c) || (c >= '0' && c <= '9');
}

static int is_space(int c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' ||
           c == '\v';
}

int qs_shader_preflight(uint32_t type, const uint8_t *src, uint32_t len,
                        QsShaderResult *out) {
    uint32_t i;
    int brace = 0, paren = 0, bracket = 0;
    int if_depth = 0;
    int line = 1;
    int has_void_main = 0;
    int prev_was_void = 0;

    if (out == NULL) {
        return -1;
    }
    memset(out, 0, sizeof *out);
    out->ok = 1;
    if (type != QS_SHADER_VERTEX && type != QS_SHADER_FRAGMENT) {
        set_log(out, "preflight: unknown shader type");
        return 0;
    }
    if (src == NULL || len == 0u) {
        set_log(out, "preflight: shader source is empty");
        return 0;
    }
    i = 0u;
    while (i < len) {
        int c = src[i];
        if (c == '\n') {
            line++;
            i++;
            continue;
        }
        if (is_space(c) || c == '\0') {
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
            int start_line = line;
            i += 2u;
            while (i + 1u < len && !(src[i] == '*' && src[i + 1u] == '/')) {
                if (src[i] == '\n') {
                    line++;
                }
                i++;
            }
            if (i + 1u >= len) {
                char msg[QS_SHADER_LOG_MAX];
                snprintf(msg, sizeof msg,
                         "preflight: unterminated block comment at line %d",
                         start_line);
                set_log(out, msg);
                return 0;
            }
            i += 2u;
            continue;
        }
        if (c == '#') {
            char word[16];
            uint32_t wn = 0u;
            i++;
            while (i < len && (src[i] == ' ' || src[i] == '\t')) {
                i++;
            }
            while (i < len && is_ident_char(src[i]) &&
                   wn + 1u < (uint32_t)sizeof word) {
                word[wn++] = (char)src[i++];
            }
            word[wn] = '\0';
            if (strcmp(word, "if") == 0 || strcmp(word, "ifdef") == 0 ||
                strcmp(word, "ifndef") == 0) {
                if_depth++;
            } else if (strcmp(word, "endif") == 0) {
                if_depth--;
                if (if_depth < 0) {
                    char msg[QS_SHADER_LOG_MAX];
                    snprintf(msg, sizeof msg,
                             "preflight: unexpected #endif at line %d", line);
                    set_log(out, msg);
                    return 0;
                }
            }
            while (i < len && src[i] != '\n') {
                i++;
            }
            continue;
        }
        if (c == '{') {
            brace++;
            prev_was_void = 0;
            i++;
            continue;
        }
        if (c == '}') {
            brace--;
            prev_was_void = 0;
            if (brace < 0) {
                char msg[QS_SHADER_LOG_MAX];
                snprintf(msg, sizeof msg,
                         "preflight: unmatched '}' at line %d", line);
                set_log(out, msg);
                return 0;
            }
            i++;
            continue;
        }
        if (c == '(') {
            paren++;
            prev_was_void = 0;
            i++;
            continue;
        }
        if (c == ')') {
            paren--;
            prev_was_void = 0;
            if (paren < 0) {
                char msg[QS_SHADER_LOG_MAX];
                snprintf(msg, sizeof msg,
                         "preflight: unmatched ')' at line %d", line);
                set_log(out, msg);
                return 0;
            }
            i++;
            continue;
        }
        if (c == '[') {
            bracket++;
            prev_was_void = 0;
            i++;
            continue;
        }
        if (c == ']') {
            bracket--;
            prev_was_void = 0;
            if (bracket < 0) {
                char msg[QS_SHADER_LOG_MAX];
                snprintf(msg, sizeof msg,
                         "preflight: unmatched ']' at line %d", line);
                set_log(out, msg);
                return 0;
            }
            i++;
            continue;
        }
        if (is_ident_start(c)) {
            uint32_t start = i;
            uint32_t n = i;
            while (n < len && is_ident_char(src[n])) {
                n++;
            }
            if (n - start == 4u && memcmp(src + start, "void", 4u) == 0) {
                prev_was_void = 1;
                i = n;
                continue;
            }
            if (n - start == 4u && memcmp(src + start, "main", 4u) == 0 &&
                prev_was_void) {
                uint32_t k = n;
                while (k < len && is_space(src[k])) {
                    k++;
                }
                if (k < len && src[k] == '(') {
                    has_void_main = 1;
                }
            }
            prev_was_void = 0;
            i = n;
            continue;
        }
        if (c == '"') {
            i++;
            while (i < len && src[i] != '"') {
                if (src[i] == '\\' && i + 1u < len) {
                    i++;
                }
                i++;
            }
            if (i >= len) {
                set_log(out, "preflight: unterminated string literal");
                return 0;
            }
            i++;
            prev_was_void = 0;
            continue;
        }
        prev_was_void = 0;
        i++;
    }
    if (if_depth != 0) {
        set_log(out, "preflight: unterminated #if directive");
        return 0;
    }
    if (brace != 0) {
        set_log(out, "preflight: unbalanced braces");
        return 0;
    }
    if (paren != 0) {
        set_log(out, "preflight: unbalanced parentheses");
        return 0;
    }
    if (bracket != 0) {
        set_log(out, "preflight: unbalanced brackets");
        return 0;
    }
    if (!has_void_main) {
        set_log(out, "preflight: missing void main() entry point");
        return 0;
    }
    out->ok = 1;
    out->log[0] = '\0';
    out->log_len = 0u;
    return 1;
}

int qs_shader_link_check(const QsShaderResult *shaders, const uint32_t *types,
                         uint32_t count, char *log, uint32_t log_cap,
                         uint32_t *log_len) {
    uint32_t i, v = 0u, f = 0u;
    const char *msg = NULL;
    size_t n;

    if (log_len != NULL) {
        *log_len = 0u;
    }
    if (log != NULL && log_cap > 0u) {
        log[0] = '\0';
    }
    if (shaders == NULL && count > 0u) {
        msg = "link: missing shader list";
    } else {
        for (i = 0u; i < count; i++) {
            if (!shaders[i].ok) {
                msg = "link: attached shader failed to compile";
                break;
            }
            if (types != NULL) {
                if (types[i] == QS_SHADER_VERTEX) {
                    v++;
                } else if (types[i] == QS_SHADER_FRAGMENT) {
                    f++;
                }
            }
        }
    }
    if (msg == NULL && count == 0u) {
        msg = "link: program has no attached shaders";
    }
    if (msg == NULL) {
        if (v == 0u || f == 0u) {
            msg = "link: program needs one vertex and one fragment shader";
        }
    }
    if (msg != NULL) {
        if (log != NULL && log_cap > 0u) {
            n = strlen(msg);
            if (n >= log_cap) {
                n = log_cap - 1u;
            }
            memcpy(log, msg, n);
            log[n] = '\0';
            if (log_len != NULL) {
                *log_len = (uint32_t)n;
            }
        }
        return 0;
    }
    return 1;
}
