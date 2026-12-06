#include "mibicc.h"
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static char *current_filename;
static char *current_input;

// Prints a fatal compiler error and aborts
void error(char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    exit(1);
}

// Prints a Clang-style source diagnostic pointing to loc with file/line/caret
static void verror_at_buf(const char *filename, const char *input, char *loc, char *fmt, va_list ap) {
    char *line = loc;
    while (input < line && line[-1] != '\n')
        line--;

    char *end = loc;
    while (*end && *end != '\n')
        end++;
    if (end > line && end[-1] == '\r')
        end--;

    int line_no = 1;
    for (const char *p = input; p < line; p++) {
        if (*p == '\n')
            line_no++;
    }

    int indent = fprintf(stderr, "%s:%d: ", filename, line_no);
    fprintf(stderr, "%.*s\n", (int)(end - line), line);

    int pos = (int)(loc - line) + indent;
    fprintf(stderr, "%*s", pos, "");
    fprintf(stderr, "^ ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
}

void error_at(char *loc, char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    verror_at_buf(current_filename, current_input, loc, fmt, ap);
    va_end(ap);
    exit(1);
}

void error_tok(Token *tok, char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const char *fname = tok->filename ? tok->filename : current_filename;
    const char *finput = tok->file_input ? tok->file_input : current_input;
    verror_at_buf(fname, finput, tok->loc, fmt, ap);
    va_end(ap);
    exit(1);
}

void *xcalloc(size_t nmemb, size_t size) {
    void *p = calloc(nmemb, size);
    if (!p)
        error("out of memory");
    return p;
}

char *strndup_len(const char *s, int len) {
    char *p = malloc((size_t)len + 1);
    if (!p)
        error("out of memory");
    memcpy(p, s, (size_t)len);
    p[len] = '\0';
    return p;
}

static bool startswith(const char *p, const char *q) {
    return strncmp(p, q, strlen(q)) == 0;
}

bool equal(Token *tok, char *op) {
    return (int)strlen(op) == tok->len && memcmp(tok->loc, op, (size_t)tok->len) == 0;
}

bool consume(Token **rest, Token *tok, char *op) {
    if (equal(tok, op)) {
        *rest = tok->next;
        return true;
    }
    *rest = tok;
    return false;
}

Token *skip(Token *tok, char *op) {
    if (!equal(tok, op))
        error_tok(tok, "expected '%s'", op);
    return tok->next;
}

static Token *new_token(TokenKind kind, Token *cur, char *loc, int len) {
    Token *tok = xcalloc(1, sizeof(Token));
    tok->kind = kind;
    tok->loc = loc;
    tok->len = len;
    tok->filename = current_filename;
    tok->file_input = current_input;
    cur->next = tok;
    return tok;
}

static bool is_ident1(unsigned char c) {
    return ('a' <= c && c <= 'z') || ('A' <= c && c <= 'Z') || c == '_';
}

static bool is_ident2(unsigned char c) {
    return is_ident1(c) || ('0' <= c && c <= '9');
}

static bool is_keyword(Token *tok) {
    static const char *const kw[] = {
        "return", "if", "else", "while", "do", "for", "int", "char", "short", "long",
        "signed", "unsigned", "_Bool", "void",
        "sizeof", "struct", "union", "typedef", "enum",
        "static", "extern", "const", "goto",
        "switch", "case", "default", "break", "continue",
    };
    for (size_t i = 0; i < sizeof(kw) / sizeof(*kw); i++) {
        if (equal(tok, (char *)kw[i]))
            return true;
    }
    return false;
}

static int from_hex(unsigned char c) {
    if ('0' <= c && c <= '9')
        return c - '0';
    if ('a' <= c && c <= 'f')
        return c - 'a' + 10;
    return c - 'A' + 10;
}

static int read_escaped_char(char **new_pos, char *p) {
    if ('0' <= *p && *p <= '7') {
        int c = *p++ - '0';
        if ('0' <= *p && *p <= '7') {
            c = (c << 3) + (*p++ - '0');
            if ('0' <= *p && *p <= '7')
                c = (c << 3) + (*p++ - '0');
        }
        *new_pos = p;
        return c;
    }

    if (*p == 'x') {
        p++;
        if (!isxdigit((unsigned char)*p))
            error_at(p, "invalid hex escape sequence");
        int c = 0;
        for (; isxdigit((unsigned char)*p); p++)
            c = (c << 4) + from_hex((unsigned char)*p);
        *new_pos = p;
        return c;
    }

    *new_pos = p + 1;
    switch (*p) {
    case 'a': return '\a';
    case 'b': return '\b';
    case 't': return '\t';
    case 'n': return '\n';
    case 'v': return '\v';
    case 'f': return '\f';
    case 'r': return '\r';
    case '\0':
        error_at(p, "unclosed escape sequence");
        return 0;
    default: return (unsigned char)*p;
    }
}

static char *string_literal_end(char *p) {
    char *start = p;
    for (; *p != '"'; p++) {
        if (*p == '\n' || *p == '\0')
            error_at(start, "unclosed string literal");
        if (*p == '\\') {
            p++;
            if (*p == '\0' || *p == '\n')
                error_at(start, "unclosed string literal");
        }
    }
    return p;
}

static Token *read_string_literal(Token *cur, char *start) {
    char *end = string_literal_end(start + 1);
    size_t max_len = (size_t)(end - start) + 1;
    char *buf = xcalloc(1, max_len);
    int len = 0;

    for (char *p = start + 1; p < end;) {
        if (*p == '\\')
            buf[len++] = (char)read_escaped_char(&p, p + 1);
        else
            buf[len++] = *p++;
    }
    buf[len++] = '\0';

    Token *tok = new_token(TK_STR, cur, start, (int)(end - start) + 1);
    tok->ty = array_of(ty_char, len);
    tok->str = buf;
    return tok;
}

static Token *read_char_literal(Token *cur, char *start) {
    char *p = start + 1;
    if (*p == '\0' || *p == '\n')
        error_at(start, "unclosed char literal");
    if (*p == '\'')
        error_at(start, "empty character constant");

    int c;
    if (*p == '\\')
        c = read_escaped_char(&p, p + 1);
    else
        c = (unsigned char)*p++;

    if (*p != '\'')
        error_at(p, "unclosed or multi-character constant");

    Token *tok = new_token(TK_NUM, cur, start, (int)(p - start) + 1);
    tok->val = (signed char)c;
    return tok;
}

static int read_punct(const char *p) {
    if (startswith(p, "...") || startswith(p, "<<=") || startswith(p, ">>="))
        return 3;
    static const char *const ops2[] = {
        "==", "!=", "<=", ">=", "->", "++", "--", "&&", "||", "##",
        "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>",
    };
    for (size_t i = 0; i < sizeof(ops2) / sizeof(*ops2); i++) {
        if (startswith(p, ops2[i]))
            return 2;
    }
    if (strchr("+-*/%()<>=;{},&[].!?:~|^#", *p))
        return 1;
    return 0;
}

// Assigns 1-based line numbers to every token in monotonic source order
static void add_line_numbers(Token *tok, const char *p) {
    int n = 1;
    do {
        while (tok && p == tok->loc) {
            tok->line_no = n;
            tok = tok->next;
        }
        if (*p == '\n')
            n++;
    } while (*p++);
}

Token *tokenize(char *filename, char *input) {
    current_filename = filename;
    current_input = input;

    char *p = input;
    Token head;
    head.next = NULL;
    Token *cur = &head;
    bool at_bol = true;
    bool has_space = false;

    while (*p) {
        if (startswith(p, "//")) {
            p += 2;
            while (*p && *p != '\n')
                p++;
            has_space = true;
            continue;
        }

        if (startswith(p, "/*")) {
            char *q = strstr(p + 2, "*/");
            if (!q)
                error_at(p, "unclosed block comment");
            p = q + 2;
            has_space = true;
            continue;
        }

        if (*p == '\n') {
            p++;
            at_bol = true;
            has_space = false;
            continue;
        }

        if (isspace((unsigned char)*p)) {
            p++;
            has_space = true;
            continue;
        }

        if (*p == '"') {
            cur = read_string_literal(cur, p);
            cur->at_bol = at_bol;
            cur->has_space = has_space;
            at_bol = false;
            has_space = false;
            p += cur->len;
            continue;
        }

        if (*p == '\'') {
            cur = read_char_literal(cur, p);
            cur->at_bol = at_bol;
            cur->has_space = has_space;
            at_bol = false;
            has_space = false;
            p += cur->len;
            continue;
        }

        if (isdigit((unsigned char)*p)) {
            char *q = p;
            errno = 0;
            unsigned long val = strtoul(p, &p, 0);
            if (errno == ERANGE)
                error_at(q, "integer literal out of range");
            while (*p == 'u' || *p == 'U' || *p == 'l' || *p == 'L')
                p++;
            if (is_ident2((unsigned char)*p))
                error_at(p, "invalid suffix on integer constant");
            cur = new_token(TK_NUM, cur, q, (int)(p - q));
            cur->val = (long)val;
            cur->at_bol = at_bol;
            cur->has_space = has_space;
            at_bol = false;
            has_space = false;
            continue;
        }

        if (is_ident1((unsigned char)*p)) {
            char *q = p++;
            while (is_ident2((unsigned char)*p))
                p++;
            cur = new_token(TK_IDENT, cur, q, (int)(p - q));
            if (is_keyword(cur))
                cur->kind = TK_RESERVED;
            cur->at_bol = at_bol;
            cur->has_space = has_space;
            at_bol = false;
            has_space = false;
            continue;
        }

        int punct_len = read_punct(p);
        if (punct_len > 0) {
            cur = new_token(TK_RESERVED, cur, p, punct_len);
            cur->at_bol = at_bol;
            cur->has_space = has_space;
            at_bol = false;
            has_space = false;
            p += punct_len;
            continue;
        }

        error_at(p, "invalid token");
    }

    new_token(TK_EOF, cur, p, 0);
    cur->next->at_bol = at_bol;
    add_line_numbers(head.next, input);
    return head.next;
}
