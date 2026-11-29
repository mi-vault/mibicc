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
static void verror_at(char *loc, char *fmt, va_list ap) {
    char *line = loc;
    while (current_input < line && line[-1] != '\n')
        line--;

    char *end = loc;
    while (*end && *end != '\n')
        end++;
    if (end > line && end[-1] == '\r')
        end--;

    int line_no = 1;
    for (char *p = current_input; p < line; p++) {
        if (*p == '\n')
            line_no++;
    }

    int indent = fprintf(stderr, "%s:%d: ", current_filename, line_no);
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
    verror_at(loc, fmt, ap);
    va_end(ap);
    exit(1);
}

void error_tok(Token *tok, char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    verror_at(tok->loc, fmt, ap);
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
        "return", "if", "else", "while", "for", "int", "void", "sizeof",
    };
    for (size_t i = 0; i < sizeof(kw) / sizeof(*kw); i++) {
        if (equal(tok, (char *)kw[i]))
            return true;
    }
    return false;
}

static int read_punct(const char *p) {
    if (startswith(p, "==") || startswith(p, "!=") ||
        startswith(p, "<=") || startswith(p, ">="))
        return 2;
    if (strchr("+-*/()<>=;{},&[]", *p))
        return 1;
    return 0;
}

Token *tokenize(char *filename, char *input) {
    current_filename = filename;
    current_input = input;

    char *p = input;
    Token head;
    head.next = NULL;
    Token *cur = &head;

    while (*p) {
        // Line comments
        if (startswith(p, "//")) {
            p += 2;
            while (*p && *p != '\n')
                p++;
            continue;
        }

        // Block comments
        if (startswith(p, "/*")) {
            char *q = strstr(p + 2, "*/");
            if (!q)
                error_at(p, "unclosed block comment");
            p = q + 2;
            continue;
        }

        // Whitespace
        if (isspace((unsigned char)*p)) {
            p++;
            continue;
        }

        // Integer literal
        if (isdigit((unsigned char)*p)) {
            char *q = p;
            errno = 0;
            long val = strtol(p, &p, 10);
            if (errno == ERANGE)
                error_at(q, "integer literal out of range");
            if (is_ident2((unsigned char)*p))
                error_at(p, "invalid suffix on integer constant");
            cur = new_token(TK_NUM, cur, q, (int)(p - q));
            cur->val = val;
            continue;
        }

        // Identifier or keyword
        if (is_ident1((unsigned char)*p)) {
            char *q = p++;
            while (is_ident2((unsigned char)*p))
                p++;
            cur = new_token(TK_IDENT, cur, q, (int)(p - q));
            if (is_keyword(cur))
                cur->kind = TK_RESERVED;
            continue;
        }

        // Punctuators
        int punct_len = read_punct(p);
        if (punct_len > 0) {
            cur = new_token(TK_RESERVED, cur, p, punct_len);
            p += punct_len;
            continue;
        }

        error_at(p, "invalid token");
    }

    new_token(TK_EOF, cur, p, 0);
    return head.next;
}
