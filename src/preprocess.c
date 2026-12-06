#include "mibicc.h"
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct MacroParam MacroParam;
struct MacroParam {
    MacroParam *next;
    char *name;
};

typedef struct MacroArg MacroArg;
struct MacroArg {
    MacroArg *next;
    char *name;
    bool is_va_args;
    Token *tok;
};

typedef struct Macro Macro;
struct Macro {
    Macro *next;
    char *name;
    bool is_objlike;
    bool is_builtin;
    MacroParam *params;
    char *va_args_name;
    Token *body;
};

typedef struct PragmaOnce PragmaOnce;
struct PragmaOnce {
    PragmaOnce *next;
    char *path;
};

typedef struct CondIncl CondIncl;
struct CondIncl {
    CondIncl *next;
    enum { IN_THEN, IN_ELIF, IN_ELSE } ctx;
    Token *tok;
    bool included;
};

typedef struct HideSet HideSet;
struct HideSet {
    HideSet *next;
    char *name;
};

static Macro *macros;
static CondIncl *cond_incl;
static PragmaOnce *pragma_once;
static int include_depth;

static Token *preprocess2(Token *tok);

static bool is_hash(Token *tok) {
    return tok->at_bol && equal(tok, "#");
}

static Token *copy_token(Token *tok) {
    Token *t = xcalloc(1, sizeof(Token));
    *t = *tok;
    t->next = NULL;
    return t;
}

static Token *new_eof(Token *tok) {
    Token *t = copy_token(tok);
    t->kind = TK_EOF;
    t->len = 0;
    return t;
}

static Token *skip_line(Token *tok) {
    if (tok->at_bol || tok->kind == TK_EOF)
        return tok;
    error_tok(tok, "extra token at end of preprocessor directive");
    return tok;
}

static Token *copy_line(Token **rest, Token *tok) {
    Token head;
    head.next = NULL;
    Token *cur = &head;

    for (; !tok->at_bol && tok->kind != TK_EOF; tok = tok->next) {
        cur->next = copy_token(tok);
        cur = cur->next;
    }
    cur->next = new_eof(tok);
    *rest = tok;
    return head.next;
}

static Token *append_tokens(Token *tok1, Token *tok2) {
    if (tok1->kind == TK_EOF)
        return tok2;

    Token head;
    head.next = NULL;
    Token *cur = &head;
    for (; tok1->kind != TK_EOF; tok1 = tok1->next) {
        cur->next = copy_token(tok1);
        cur = cur->next;
    }
    cur->next = tok2;
    return head.next;
}

static Macro *find_macro(Token *tok) {
    if (tok->kind != TK_IDENT && tok->kind != TK_RESERVED)
        return NULL;
    for (Macro *m = macros; m; m = m->next) {
        if ((int)strlen(m->name) == tok->len && memcmp(m->name, tok->loc, (size_t)tok->len) == 0)
            return m;
    }
    return NULL;
}

static Macro *add_macro(char *name, bool is_objlike, Token *body) {
    Macro *m = xcalloc(1, sizeof(Macro));
    m->name = name;
    m->is_objlike = is_objlike;
    m->body = body;
    m->next = macros;
    macros = m;
    return m;
}

static void undef_macro(const char *name, int len) {
    Macro **pp = &macros;
    while (*pp) {
        Macro *m = *pp;
        if ((int)strlen(m->name) == len && memcmp(m->name, name, (size_t)len) == 0) {
            *pp = m->next;
            return;
        }
        pp = &m->next;
    }
}

static HideSet *new_hideset(char *name) {
    HideSet *hs = xcalloc(1, sizeof(HideSet));
    hs->name = name;
    return hs;
}

static HideSet *hideset_union(HideSet *hs1, HideSet *hs2) {
    HideSet head;
    head.next = NULL;
    HideSet *cur = &head;

    for (HideSet *h = hs1; h; h = h->next) {
        cur->next = new_hideset(h->name);
        cur = cur->next;
    }
    cur->next = hs2;
    return head.next;
}

static bool hideset_contains(HideSet *hs, const char *s, int len) {
    for (; hs; hs = hs->next) {
        if ((int)strlen(hs->name) == len && memcmp(hs->name, s, (size_t)len) == 0)
            return true;
    }
    return false;
}

static MacroParam *read_macro_params(Token **rest, Token *tok, char **va_args_name) {
    MacroParam head;
    head.next = NULL;
    MacroParam *cur = &head;

    while (!equal(tok, ")")) {
        if (cur != &head)
            tok = skip(tok, ",");

        if (equal(tok, "...")) {
            *va_args_name = "__VA_ARGS__";
            *rest = skip(tok->next, ")");
            return head.next;
        }

        if (tok->kind != TK_IDENT)
            error_tok(tok, "expected macro parameter name");
        MacroParam *mp = xcalloc(1, sizeof(MacroParam));
        mp->name = strndup_len(tok->loc, tok->len);
        cur->next = mp;
        cur = mp;
        tok = tok->next;
    }

    *rest = tok->next;
    return head.next;
}

static void read_macro_definition(Token **rest, Token *tok) {
    if (tok->kind != TK_IDENT && tok->kind != TK_RESERVED)
        error_tok(tok, "macro name must be an identifier");
    char *name = strndup_len(tok->loc, tok->len);
    tok = tok->next;

    if (!tok->has_space && equal(tok, "(")) {
        char *va_args_name = NULL;
        MacroParam *params = read_macro_params(&tok, tok->next, &va_args_name);
        Macro *m = add_macro(name, false, copy_line(rest, tok));
        m->params = params;
        m->va_args_name = va_args_name;
    } else {
        add_macro(name, true, copy_line(rest, tok));
    }
}

static MacroArg *read_macro_arg_one(Token **rest, Token *tok, bool read_rest) {
    Token head;
    head.next = NULL;
    Token *cur = &head;
    int level = 0;

    for (;;) {
        if (level == 0 && equal(tok, ")"))
            break;
        if (!read_rest && level == 0 && equal(tok, ","))
            break;
        if (tok->kind == TK_EOF)
            error_tok(tok, "premature end of macro arguments");
        if (equal(tok, "("))
            level++;
        else if (equal(tok, ")"))
            level--;
        cur->next = copy_token(tok);
        cur = cur->next;
        tok = tok->next;
    }

    cur->next = new_eof(tok);
    MacroArg *arg = xcalloc(1, sizeof(MacroArg));
    arg->tok = head.next;
    *rest = tok;
    return arg;
}

static MacroArg *read_macro_args(Token **rest, Token *tok, MacroParam *params, char *va_args_name) {
    Token *start = tok;
    tok = tok->next->next;

    MacroArg head;
    head.next = NULL;
    MacroArg *cur = &head;

    for (MacroParam *pp = params; pp; pp = pp->next) {
        if (cur != &head)
            tok = skip(tok, ",");
        cur->next = read_macro_arg_one(&tok, tok, false);
        cur = cur->next;
        cur->name = pp->name;
    }

    if (va_args_name) {
        MacroArg *arg;
        if (equal(tok, ")")) {
            arg = xcalloc(1, sizeof(MacroArg));
            arg->tok = new_eof(tok);
        } else {
            if (cur != &head)
                tok = skip(tok, ",");
            arg = read_macro_arg_one(&tok, tok, true);
        }
        arg->name = va_args_name;
        arg->is_va_args = true;
        cur->next = arg;
    }

    if (!equal(tok, ")"))
        error_tok(start, "too many arguments in macro invocation");
    *rest = tok->next;
    return head.next;
}

static MacroArg *find_arg(MacroArg *args, Token *tok) {
    for (MacroArg *ap = args; ap; ap = ap->next) {
        if ((int)strlen(ap->name) == tok->len && memcmp(ap->name, tok->loc, (size_t)tok->len) == 0)
            return ap;
    }
    return NULL;
}

// Formats a token list into a double-quoted C string literal token
static Token *stringize(Token *hash, Token *arg_tok) {
    int cap = 16;
    for (Token *t = arg_tok; t->kind != TK_EOF; t = t->next)
        cap += t->len + 2;

    char *raw = xcalloc(1, (size_t)cap);
    int len = 0;
    for (Token *t = arg_tok; t->kind != TK_EOF; t = t->next) {
        if (t != arg_tok && t->has_space)
            raw[len++] = ' ';
        memcpy(raw + len, t->loc, (size_t)t->len);
        len += t->len;
    }
    raw[len] = '\0';

    int esc_cap = len * 2 + 4;
    char *q = xcalloc(1, (size_t)esc_cap);
    int ql = 0;
    q[ql++] = '"';
    for (int i = 0; i < len; i++) {
        if (raw[i] == '"' || raw[i] == '\\')
            q[ql++] = '\\';
        q[ql++] = raw[i];
    }
    q[ql++] = '"';
    q[ql] = '\0';

    Token *tok = copy_token(hash);
    tok->kind = TK_STR;
    tok->loc = q;
    tok->len = ql;
    tok->str = raw;
    tok->ty = array_of(ty_char, len + 1);
    return tok;
}

// Builds a string literal token from a plain C string
static Token *new_str_token(const char *s, Token *tmpl) {
    int len = (int)strlen(s);
    int esc_cap = len * 2 + 4;
    char *q = xcalloc(1, (size_t)esc_cap);
    int ql = 0;
    q[ql++] = '"';
    for (int i = 0; i < len; i++) {
        if (s[i] == '"' || s[i] == '\\')
            q[ql++] = '\\';
        q[ql++] = s[i];
    }
    q[ql++] = '"';
    q[ql] = '\0';

    Token *tok = copy_token(tmpl);
    tok->kind = TK_STR;
    tok->loc = q;
    tok->len = ql;
    tok->str = strndup_len(s, len);
    tok->ty = array_of(ty_char, len + 1);
    return tok;
}

// Builds a numeric token from an integer value
static Token *new_num_token(int val, Token *tmpl) {
    char buf[32];
    int len = snprintf(buf, sizeof(buf), "%d", val);
    Token *tok = copy_token(tmpl);
    tok->kind = TK_NUM;
    tok->val = val;
    tok->loc = strndup_len(buf, len);
    tok->len = len;
    return tok;
}

// Concatenates two adjacent tokens into one token
static Token *paste_tokens(Token *lhs, Token *rhs) {
    char *buf = xcalloc(1, (size_t)(lhs->len + rhs->len + 3));
    memcpy(buf, lhs->loc, (size_t)lhs->len);
    memcpy(buf + lhs->len, rhs->loc, (size_t)rhs->len);
    buf[lhs->len + rhs->len] = '\n';

    Token *tok = tokenize(lhs->filename, buf);
    if (tok->kind == TK_EOF || tok->next->kind != TK_EOF)
        error_tok(lhs, "pasting tokens formed an invalid token");

    Token *res = copy_token(tok);
    res->at_bol = lhs->at_bol;
    res->has_space = lhs->has_space;
    res->filename = lhs->filename;
    res->line_no = lhs->line_no;
    return res;
}

static Token *subst(Token *tok, MacroArg *args, Token *inv) {
    Token head;
    head.next = NULL;
    Token *cur = &head;

    while (tok->kind != TK_EOF) {
        if (equal(tok, "#") && tok->next->kind != TK_EOF) {
            MacroArg *arg = find_arg(args, tok->next);
            if (arg) {
                cur->next = stringize(inv ? inv : tok, arg->tok);
                cur = cur->next;
                tok = tok->next->next;
                continue;
            }
        }

        if (equal(tok, ",") && equal(tok->next, "##") && tok->next->next->kind != TK_EOF) {
            MacroArg *arg = find_arg(args, tok->next->next);
            if (arg && arg->is_va_args) {
                if (arg->tok->kind != TK_EOF) {
                    cur->next = copy_token(tok);
                    cur = cur->next;
                    for (Token *t = arg->tok; t->kind != TK_EOF; t = t->next) {
                        cur->next = copy_token(t);
                        cur = cur->next;
                    }
                }
                tok = tok->next->next->next;
                continue;
            }
        }

        if (equal(tok, "##") && tok->next->kind != TK_EOF) {
            tok = tok->next;
            MacroArg *arg = find_arg(args, tok);
            Token *rhs_list = arg ? arg->tok : tok;
            if (rhs_list->kind != TK_EOF) {
                if (cur != &head) {
                    Token *next_link = cur->next;
                    *cur = *paste_tokens(cur, rhs_list);
                    cur->next = next_link;
                } else {
                    cur->next = copy_token(rhs_list);
                    cur = cur->next;
                }
                if (arg) {
                    for (Token *t = rhs_list->next; t->kind != TK_EOF; t = t->next) {
                        cur->next = copy_token(t);
                        cur = cur->next;
                    }
                }
            }
            tok = tok->next;
            continue;
        }

        MacroArg *arg = find_arg(args, tok);
        if (arg) {
            for (Token *t = arg->tok; t->kind != TK_EOF; t = t->next) {
                cur->next = copy_token(t);
                cur = cur->next;
            }
            tok = tok->next;
            continue;
        }
        cur->next = copy_token(tok);
        cur = cur->next;
        if (inv) {
            cur->filename = inv->filename;
            cur->line_no = inv->line_no;
        }
        tok = tok->next;
    }

    cur->next = new_eof(tok);
    return head.next;
}

static Token *expand_macro_with_hs(Token **rest, Token *tok, HideSet *hs) {
    if (hideset_contains(hs, tok->loc, tok->len))
        return NULL;

    Macro *m = find_macro(tok);
    if (!m)
        return NULL;

    if (m->is_builtin) {
        Token *res = NULL;
        if (strcmp(m->name, "__FILE__") == 0)
            res = new_str_token(tok->filename ? tok->filename : "", tok);
        else if (strcmp(m->name, "__LINE__") == 0)
            res = new_num_token(tok->line_no, tok);
        if (res) {
            res->next = new_eof(tok);
            *rest = tok->next;
            return res;
        }
    }

    if (m->is_objlike) {
        HideSet *next_hs = hideset_union(hs, new_hideset(m->name));
        Token *raw_body = append_tokens(m->body, new_eof(tok));
        Token *body = subst(raw_body, NULL, tok);
        Token *expanded = NULL;
        Token head;
        head.next = NULL;
        Token *cur = &head;

        for (Token *t = body; t->kind != TK_EOF;) {
            Token *sub = expand_macro_with_hs(&t, t, next_hs);
            if (sub) {
                for (Token *s = sub; s->kind != TK_EOF; s = s->next) {
                    cur->next = copy_token(s);
                    cur = cur->next;
                }
            } else {
                cur->next = copy_token(t);
                cur = cur->next;
                t = t->next;
            }
        }
        cur->next = new_eof(tok);
        expanded = head.next;
        if (expanded->kind != TK_EOF) {
            expanded->at_bol = tok->at_bol;
            expanded->has_space = tok->has_space;
        }
        *rest = tok->next;
        return expanded;
    }

    if (!equal(tok->next, "("))
        return NULL;

    Token *rparen = tok;
    MacroArg *args = read_macro_args(&rparen, tok, m->params, m->va_args_name);
    Token *body = subst(m->body, args, tok);
    HideSet *next_hs = hideset_union(hs, new_hideset(m->name));

    Token head;
    head.next = NULL;
    Token *cur = &head;
    for (Token *t = body; t->kind != TK_EOF;) {
        Token *sub = expand_macro_with_hs(&t, t, next_hs);
        if (sub) {
            for (Token *s = sub; s->kind != TK_EOF; s = s->next) {
                cur->next = copy_token(s);
                cur = cur->next;
            }
        } else {
            cur->next = copy_token(t);
            cur = cur->next;
            t = t->next;
        }
    }
    cur->next = new_eof(rparen);
    if (head.next->kind != TK_EOF) {
        head.next->at_bol = tok->at_bol;
        head.next->has_space = tok->has_space;
    }
    *rest = rparen;
    return head.next;
}

// Constant expression evaluator for #if / #elif
static long pp_eval(Token **rest, Token *tok);

static long pp_primary(Token **rest, Token *tok) {
    if (equal(tok, "(")) {
        long val = pp_eval(&tok, tok->next);
        *rest = skip(tok, ")");
        return val;
    }
    if (tok->kind == TK_NUM) {
        *rest = tok->next;
        return tok->val;
    }
    if (equal(tok, "defined")) {
        tok = tok->next;
        bool has_paren = consume(&tok, tok, "(");
        if (tok->kind != TK_IDENT && tok->kind != TK_RESERVED)
            error_tok(tok, "expected macro name after defined");
        bool is_def = (find_macro(tok) != NULL);
        tok = tok->next;
        if (has_paren)
            tok = skip(tok, ")");
        *rest = tok;
        return is_def ? 1 : 0;
    }
    if (tok->kind == TK_IDENT || tok->kind == TK_RESERVED) {
        *rest = tok->next;
        return 0;
    }
    error_tok(tok, "expected constant expression in #if");
    return 0;
}

static long pp_unary(Token **rest, Token *tok) {
    if (equal(tok, "+"))
        return pp_unary(rest, tok->next);
    if (equal(tok, "-"))
        return -pp_unary(rest, tok->next);
    if (equal(tok, "!"))
        return !pp_unary(rest, tok->next);
    return pp_primary(rest, tok);
}

static long pp_mul(Token **rest, Token *tok) {
    long val = pp_unary(&tok, tok);
    for (;;) {
        if (equal(tok, "*"))
            val *= pp_unary(&tok, tok->next);
        else if (equal(tok, "/")) {
            long rhs = pp_unary(&tok, tok->next);
            if (rhs == 0)
                error_tok(tok, "division by zero in #if");
            val /= rhs;
        } else {
            *rest = tok;
            return val;
        }
    }
}

static long pp_add(Token **rest, Token *tok) {
    long val = pp_mul(&tok, tok);
    for (;;) {
        if (equal(tok, "+"))
            val += pp_mul(&tok, tok->next);
        else if (equal(tok, "-"))
            val -= pp_mul(&tok, tok->next);
        else {
            *rest = tok;
            return val;
        }
    }
}

static long pp_rel(Token **rest, Token *tok) {
    long val = pp_add(&tok, tok);
    for (;;) {
        if (equal(tok, "<"))
            val = val < pp_add(&tok, tok->next);
        else if (equal(tok, "<="))
            val = val <= pp_add(&tok, tok->next);
        else if (equal(tok, ">"))
            val = val > pp_add(&tok, tok->next);
        else if (equal(tok, ">="))
            val = val >= pp_add(&tok, tok->next);
        else {
            *rest = tok;
            return val;
        }
    }
}

static long pp_eq(Token **rest, Token *tok) {
    long val = pp_rel(&tok, tok);
    for (;;) {
        if (equal(tok, "=="))
            val = val == pp_rel(&tok, tok->next);
        else if (equal(tok, "!="))
            val = val != pp_rel(&tok, tok->next);
        else {
            *rest = tok;
            return val;
        }
    }
}

static long pp_logand(Token **rest, Token *tok) {
    long val = pp_eq(&tok, tok);
    while (equal(tok, "&&")) {
        long rhs = pp_eq(&tok, tok->next);
        val = val && rhs;
    }
    *rest = tok;
    return val;
}

static long pp_logor(Token **rest, Token *tok) {
    long val = pp_logand(&tok, tok);
    while (equal(tok, "||")) {
        long rhs = pp_logand(&tok, tok->next);
        val = val || rhs;
    }
    *rest = tok;
    return val;
}

static long pp_eval(Token **rest, Token *tok) {
    long val = pp_logor(&tok, tok);
    if (equal(tok, "?")) {
        long then_v = pp_eval(&tok, tok->next);
        tok = skip(tok, ":");
        long else_v = pp_eval(&tok, tok);
        *rest = tok;
        return val ? then_v : else_v;
    }
    *rest = tok;
    return val;
}

static Token *expand_const_line(Token *tok) {
    Token head;
    head.next = NULL;
    Token *cur = &head;

    while (tok->kind != TK_EOF) {
        if (equal(tok, "defined")) {
            cur->next = copy_token(tok);
            cur = cur->next;
            tok = tok->next;
            if (equal(tok, "(")) {
                cur->next = copy_token(tok);
                cur = cur->next;
                tok = tok->next;
                if (tok->kind != TK_EOF) {
                    cur->next = copy_token(tok);
                    cur = cur->next;
                    tok = tok->next;
                }
                if (equal(tok, ")")) {
                    cur->next = copy_token(tok);
                    cur = cur->next;
                    tok = tok->next;
                }
            } else if (tok->kind != TK_EOF) {
                cur->next = copy_token(tok);
                cur = cur->next;
                tok = tok->next;
            }
            continue;
        }

        Token *sub = expand_macro_with_hs(&tok, tok, NULL);
        if (sub) {
            for (Token *s = sub; s->kind != TK_EOF; s = s->next) {
                cur->next = copy_token(s);
                cur = cur->next;
            }
            continue;
        }

        cur->next = copy_token(tok);
        cur = cur->next;
        tok = tok->next;
    }

    cur->next = new_eof(tok);
    return head.next;
}

static long read_const_expr(Token **rest, Token *tok) {
    Token *line = copy_line(rest, tok);
    Token *expanded = expand_const_line(line);
    Token *end = NULL;
    long val = pp_eval(&end, expanded);
    if (end->kind != TK_EOF)
        error_tok(end, "extra token in #if expression");
    return val;
}

static Token *skip_cond_incl2(Token *tok) {
    while (tok->kind != TK_EOF) {
        if (is_hash(tok) &&
            (equal(tok->next, "if") || equal(tok->next, "ifdef") || equal(tok->next, "ifndef"))) {
            tok = skip_cond_incl2(tok->next->next);
            continue;
        }
        if (is_hash(tok) && equal(tok->next, "endif"))
            return tok->next->next;
        tok = tok->next;
    }
    return tok;
}

static Token *skip_cond_incl(Token *tok) {
    while (tok->kind != TK_EOF) {
        if (is_hash(tok) &&
            (equal(tok->next, "if") || equal(tok->next, "ifdef") || equal(tok->next, "ifndef"))) {
            tok = skip_cond_incl2(tok->next->next);
            continue;
        }
        if (is_hash(tok) &&
            (equal(tok->next, "elif") || equal(tok->next, "else") || equal(tok->next, "endif"))) {
            break;
        }
        tok = tok->next;
    }
    return tok;
}

static CondIncl *push_cond_incl(Token *tok, bool included) {
    CondIncl *ci = xcalloc(1, sizeof(CondIncl));
    ci->next = cond_incl;
    ci->ctx = IN_THEN;
    ci->tok = tok;
    ci->included = included;
    cond_incl = ci;
    return ci;
}

static const char *builtin_header(const char *name) {
    if (strcmp(name, "stdbool.h") == 0) {
        return "#ifndef _STDBOOL_H\n"
               "#define _STDBOOL_H\n"
               "#define bool _Bool\n"
               "#define true 1\n"
               "#define false 0\n"
               "#endif\n";
    }
    if (strcmp(name, "stddef.h") == 0) {
        return "#ifndef _STDDEF_H\n"
               "#define _STDDEF_H\n"
               "#ifndef NULL\n#define NULL ((void *)0)\n#endif\n"
               "#ifndef _SIZE_T_DEFINED\n#define _SIZE_T_DEFINED\ntypedef unsigned long size_t;\n#endif\n"
               "typedef long ptrdiff_t;\n"
               "#endif\n";
    }
    if (strcmp(name, "limits.h") == 0) {
        return "#ifndef _LIMITS_H\n"
               "#define _LIMITS_H\n"
               "#define CHAR_MIN (-128)\n"
               "#define CHAR_MAX 127\n"
               "#define UCHAR_MAX 255\n"
               "#define SHRT_MIN (-32768)\n"
               "#define SHRT_MAX 32767\n"
               "#define INT_MAX 2147483647\n"
               "#define INT_MIN (-2147483647 - 1)\n"
               "#define LONG_MAX 9223372036854775807\n"
               "#define LONG_MIN (-9223372036854775807 - 1)\n"
               "#endif\n";
    }
    if (strcmp(name, "stdio.h") == 0) {
        return "#ifndef _STDIO_H\n"
               "#define _STDIO_H\n"
               "#ifndef NULL\n#define NULL ((void *)0)\n#endif\n"
               "#define EOF (-1)\n"
               "typedef struct FILE FILE;\n"
               "extern FILE *stdin;\n"
               "extern FILE *stdout;\n"
               "extern FILE *stderr;\n"
               "#ifndef _SIZE_T_DEFINED\n#define _SIZE_T_DEFINED\ntypedef unsigned long size_t;\n#endif\n"
               "#ifndef _VA_LIST_DEFINED\n#define _VA_LIST_DEFINED\n"
               "typedef struct { short gp_offset; short _pad1; short fp_offset; short _pad2; void *overflow_arg_area; void *reg_save_area; } __va_elem;\n"
               "typedef __va_elem va_list[1];\n"
               "#endif\n"
               "int printf(const char *fmt, ...);\n"
               "int fprintf(FILE *fp, const char *fmt, ...);\n"
               "int vfprintf(FILE *fp, const char *fmt, va_list ap);\n"
               "int sprintf(char *buf, const char *fmt, ...);\n"
               "int snprintf(char *buf, size_t n, const char *fmt, ...);\n"
               "int puts(const char *s);\n"
               "int putchar(int c);\n"
               "int getchar(void);\n"
               "FILE *fopen(const char *path, const char *mode);\n"
               "size_t fread(void *ptr, size_t size, size_t nmemb, FILE *fp);\n"
               "int ferror(FILE *fp);\n"
               "int fclose(FILE *fp);\n"
               "#endif\n";
    }
    if (strcmp(name, "stdlib.h") == 0) {
        return "#ifndef _STDLIB_H\n"
               "#define _STDLIB_H\n"
               "#ifndef NULL\n#define NULL ((void *)0)\n#endif\n"
               "#ifndef _SIZE_T_DEFINED\n#define _SIZE_T_DEFINED\ntypedef unsigned long size_t;\n#endif\n"
               "void *malloc(size_t size);\n"
               "void *calloc(size_t nmemb, size_t size);\n"
               "void *realloc(void *ptr, size_t size);\n"
               "void free(void *ptr);\n"
               "void exit(int status);\n"
               "int atoi(const char *s);\n"
               "long strtol(const char *nptr, char **endptr, int base);\n"
               "unsigned long strtoul(const char *nptr, char **endptr, int base);\n"
               "#endif\n";
    }
    if (strcmp(name, "string.h") == 0) {
        return "#ifndef _STRING_H\n"
               "#define _STRING_H\n"
               "#ifndef NULL\n#define NULL ((void *)0)\n#endif\n"
               "#ifndef _SIZE_T_DEFINED\n#define _SIZE_T_DEFINED\ntypedef unsigned long size_t;\n#endif\n"
               "void *memcpy(void *dst, const void *src, size_t n);\n"
               "int memcmp(const void *s1, const void *s2, size_t n);\n"
               "void *memset(void *s, int c, size_t n);\n"
               "size_t strlen(const char *s);\n"
               "int strcmp(const char *s1, const char *s2);\n"
               "int strncmp(const char *s1, const char *s2, size_t n);\n"
               "char *strstr(const char *haystack, const char *needle);\n"
               "char *strchr(const char *s, int c);\n"
               "char *strrchr(const char *s, int c);\n"
               "char *strerror(int errnum);\n"
               "#endif\n";
    }
    if (strcmp(name, "ctype.h") == 0) {
        return "#ifndef _CTYPE_H\n"
               "#define _CTYPE_H\n"
               "int isspace(int c);\n"
               "int isdigit(int c);\n"
               "int isalpha(int c);\n"
               "int isalnum(int c);\n"
               "int isxdigit(int c);\n"
               "int isprint(int c);\n"
               "int toupper(int c);\n"
               "int tolower(int c);\n"
               "#endif\n";
    }
    if (strcmp(name, "errno.h") == 0) {
        return "#ifndef _ERRNO_H\n"
               "#define _ERRNO_H\n"
               "#define ERANGE 34\n"
               "extern short *__errno_location(void);\n"
               "#define errno (*__errno_location())\n"
               "#endif\n";
    }
    if (strcmp(name, "stdarg.h") == 0) {
        return "#ifndef _STDARG_H\n"
               "#define _STDARG_H\n"
               "#ifndef _VA_LIST_DEFINED\n#define _VA_LIST_DEFINED\n"
               "typedef struct { short gp_offset; short _pad1; short fp_offset; short _pad2; void *overflow_arg_area; void *reg_save_area; } __va_elem;\n"
               "typedef __va_elem va_list[1];\n"
               "#endif\n"
               "void __builtin_va_start(__va_elem *ap);\n"
               "#define va_start(ap, last) __builtin_va_start(ap)\n"
               "#define va_end(ap)\n"
               "#endif\n";
    }
    return NULL;
}

static char *read_include_filename(Token **rest, Token *tok, bool *is_dquote) {
    if (tok->kind == TK_STR) {
        *is_dquote = true;
        *rest = skip_line(tok->next);
        return strndup_len(tok->loc + 1, tok->len - 2);
    }

    if (equal(tok, "<")) {
        Token *start = tok->next;
        Token *end = start;
        while (!equal(end, ">")) {
            if (end->at_bol || end->kind == TK_EOF)
                error_tok(tok, "expected '>' in #include");
            end = end->next;
        }
        *is_dquote = false;
        *rest = skip_line(end->next);

        size_t len = (size_t)(end->loc - start->loc);
        char *buf = xcalloc(1, len + 1);
        memcpy(buf, start->loc, len);
        buf[len] = '\0';
        return buf;
    }

    error_tok(tok, "expected filename in #include");
    return NULL;
}

static char *resolve_local_include(const char *from_file, const char *inc_name) {
    if (from_file) {
        const char *slash = strrchr(from_file, '/');
        const char *bslash = strrchr(from_file, '\\');
        const char *sep = slash > bslash ? slash : bslash;
        if (sep) {
            size_t dir_len = (size_t)(sep - from_file + 1);
            size_t inc_len = strlen(inc_name);
            char *path = xcalloc(1, dir_len + inc_len + 1);
            memcpy(path, from_file, dir_len);
            memcpy(path + dir_len, inc_name, inc_len);
            FILE *fp = fopen(path, "rb");
            if (fp) {
                fclose(fp);
                return path;
            }
            free(path);
        }
    }
    return strndup_len(inc_name, (int)strlen(inc_name));
}

// Normalizes a header path so #pragma once matches equivalent relative paths
static char *normalize_path(const char *path) {
    int n = (int)strlen(path);
    char **segs = xcalloc((size_t)(n + 1), sizeof(char *));
    int nsegs = 0;
    bool is_abs = (path[0] == '/');

    int i = 0;
    while (i < n) {
        while (i < n && path[i] == '/')
            i++;
        if (i >= n)
            break;
        int start = i;
        while (i < n && path[i] != '/')
            i++;
        int slen = i - start;
        if (slen == 1 && path[start] == '.')
            continue;
        if (slen == 2 && path[start] == '.' && path[start + 1] == '.') {
            if (nsegs > 0 && strcmp(segs[nsegs - 1], "..") != 0)
                nsegs--;
            else if (!is_abs)
                segs[nsegs++] = "..";
            continue;
        }
        segs[nsegs++] = strndup_len(path + start, slen);
    }

    int out_cap = n + 4;
    char *out = xcalloc(1, (size_t)out_cap);
    int pos = 0;
    if (is_abs)
        out[pos++] = '/';
    for (int j = 0; j < nsegs; j++) {
        if (j > 0)
            out[pos++] = '/';
        int sl = (int)strlen(segs[j]);
        memcpy(out + pos, segs[j], (size_t)sl);
        pos += sl;
    }
    if (pos == 0)
        out[pos++] = '.';
    out[pos] = '\0';
    return out;
}

static bool has_pragma_once(const char *path) {
    char *norm = normalize_path(path);
    for (PragmaOnce *p = pragma_once; p; p = p->next) {
        if (strcmp(p->path, norm) == 0)
            return true;
    }
    return false;
}

static void add_pragma_once(const char *path) {
    char *norm = normalize_path(path);
    if (has_pragma_once(norm))
        return;
    PragmaOnce *p = xcalloc(1, sizeof(PragmaOnce));
    p->path = norm;
    p->next = pragma_once;
    pragma_once = p;
}

static Token *preprocess2(Token *tok) {
    Token head;
    head.next = NULL;
    Token *cur = &head;

    while (tok->kind != TK_EOF) {
        Token *sub = expand_macro_with_hs(&tok, tok, NULL);
        if (sub) {
            for (Token *s = sub; s->kind != TK_EOF; s = s->next) {
                cur->next = copy_token(s);
                cur = cur->next;
            }
            continue;
        }

        if (!is_hash(tok)) {
            cur->next = copy_token(tok);
            cur = cur->next;
            tok = tok->next;
            continue;
        }

        Token *start = tok;
        tok = tok->next;

        if (tok->at_bol || tok->kind == TK_EOF)
            continue;

        if (equal(tok, "include")) {
            if (include_depth >= 64)
                error_tok(tok, "#include nesting too deep");
            bool is_dquote = false;
            char *inc_name = read_include_filename(&tok, tok->next, &is_dquote);
            Token *inc_tok = NULL;
            char *key_path = inc_name;

            if (!is_dquote) {
                const char *vhdr = builtin_header(inc_name);
                if (vhdr) {
                    if (has_pragma_once(inc_name))
                        continue;
                    char *copy = strndup_len(vhdr, (int)strlen(vhdr));
                    inc_tok = tokenize(inc_name, copy);
                }
            }
            if (!inc_tok) {
                key_path = resolve_local_include(start->filename, inc_name);
                if (has_pragma_once(key_path))
                    continue;
                inc_tok = tokenize_file(key_path);
            }

            include_depth++;
            Token *pp_inc = preprocess2(inc_tok);
            include_depth--;

            for (Token *t = pp_inc; t->kind != TK_EOF; t = t->next) {
                cur->next = copy_token(t);
                cur = cur->next;
            }
            continue;
        }

        if (equal(tok, "define")) {
            read_macro_definition(&tok, tok->next);
            continue;
        }

        if (equal(tok, "undef")) {
            tok = tok->next;
            if (tok->kind != TK_IDENT && tok->kind != TK_RESERVED)
                error_tok(tok, "macro name must be an identifier");
            undef_macro(tok->loc, tok->len);
            tok = skip_line(tok->next);
            continue;
        }

        if (equal(tok, "if")) {
            long val = read_const_expr(&tok, tok->next);
            push_cond_incl(start, val != 0);
            if (!val)
                tok = skip_cond_incl(tok);
            continue;
        }

        if (equal(tok, "ifdef")) {
            tok = tok->next;
            if (tok->kind != TK_IDENT && tok->kind != TK_RESERVED)
                error_tok(tok, "expected macro name after #ifdef");
            bool defined = (find_macro(tok) != NULL);
            tok = skip_line(tok->next);
            push_cond_incl(start, defined);
            if (!defined)
                tok = skip_cond_incl(tok);
            continue;
        }

        if (equal(tok, "ifndef")) {
            tok = tok->next;
            if (tok->kind != TK_IDENT && tok->kind != TK_RESERVED)
                error_tok(tok, "expected macro name after #ifndef");
            bool not_defined = (find_macro(tok) == NULL);
            tok = skip_line(tok->next);
            push_cond_incl(start, not_defined);
            if (!not_defined)
                tok = skip_cond_incl(tok);
            continue;
        }

        if (equal(tok, "elif")) {
            if (!cond_incl || cond_incl->ctx == IN_ELSE)
                error_tok(start, "stray #elif");
            cond_incl->ctx = IN_ELIF;
            if (!cond_incl->included && read_const_expr(&tok, tok->next))
                cond_incl->included = true;
            else {
                if (cond_incl->included)
                    copy_line(&tok, tok->next);
                tok = skip_cond_incl(tok);
            }
            continue;
        }

        if (equal(tok, "else")) {
            if (!cond_incl || cond_incl->ctx == IN_ELSE)
                error_tok(start, "stray #else");
            cond_incl->ctx = IN_ELSE;
            tok = skip_line(tok->next);
            if (cond_incl->included)
                tok = skip_cond_incl(tok);
            continue;
        }

        if (equal(tok, "endif")) {
            if (!cond_incl)
                error_tok(start, "stray #endif");
            cond_incl = cond_incl->next;
            tok = skip_line(tok->next);
            continue;
        }

        if (equal(tok, "pragma")) {
            tok = tok->next;
            if (equal(tok, "once")) {
                add_pragma_once(start->filename ? start->filename : "");
                tok = skip_line(tok->next);
            } else {
                copy_line(&tok, tok);
            }
            continue;
        }

        if (equal(tok, "error")) {
            Token *msg = copy_line(&tok, tok->next);
            char buf[512];
            int pos = 0;
            for (Token *t = msg; t->kind != TK_EOF && pos < (int)sizeof(buf) - 2; t = t->next) {
                if (t != msg && t->has_space && pos < (int)sizeof(buf) - 2)
                    buf[pos++] = ' ';
                int n = t->len;
                if (pos + n > (int)sizeof(buf) - 1)
                    n = (int)sizeof(buf) - 1 - pos;
                memcpy(buf + pos, t->loc, (size_t)n);
                pos += n;
            }
            buf[pos] = '\0';
            error_tok(start, "#error %s", buf);
        }

        error_tok(tok, "invalid preprocessor directive");
    }

    cur->next = tok;
    return head.next;
}

static void join_adjacent_string_literals(Token *tok) {
    while (tok->kind != TK_EOF) {
        if (tok->kind != TK_STR || tok->next->kind != TK_STR) {
            tok = tok->next;
            continue;
        }

        Token *tok2 = tok->next;
        while (tok2->kind == TK_STR)
            tok2 = tok2->next;

        int len = tok->ty->array_len - 1;
        for (Token *t = tok->next; t != tok2; t = t->next)
            len += t->ty->array_len - 1;

        char *buf = xcalloc(1, (size_t)len + 1);
        int pos = 0;
        for (Token *t = tok; t != tok2; t = t->next) {
            int n = t->ty->array_len - 1;
            memcpy(buf + pos, t->str, (size_t)n);
            pos += n;
        }
        buf[pos] = '\0';

        Token *joined = copy_token(tok);
        joined->str = buf;
        joined->ty = array_of(ty_char, len + 1);
        joined->next = tok2;
        *tok = *joined;
        tok = tok2;
    }
}

Token *preprocess(Token *tok) {
    macros = NULL;
    cond_incl = NULL;
    pragma_once = NULL;
    include_depth = 0;

    if (target_os == TARGET_WINDOWS)
        add_macro("_WIN32", true, tokenize("<builtin>", "1\n"));
    else
        add_macro("__linux__", true, tokenize("<builtin>", "1\n"));

    add_macro("__FILE__", true, NULL)->is_builtin = true;
    add_macro("__LINE__", true, NULL)->is_builtin = true;

    Token *res = preprocess2(tok);
    if (cond_incl)
        error_tok(cond_incl->tok, "unterminated conditional directive");
    join_adjacent_string_literals(res);
    return res;
}
