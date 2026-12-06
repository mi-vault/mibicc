#ifndef MIBICC_H
#define MIBICC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

typedef enum {
    TARGET_LINUX,
    TARGET_WINDOWS,
} TargetOS;

typedef enum {
    TK_RESERVED,
    TK_IDENT,
    TK_STR,
    TK_NUM,
    TK_EOF,
} TokenKind;

typedef struct Token Token;
struct Token {
    TokenKind kind;
    Token *next;
    long val;
    char *loc;
    int len;
    struct Type *ty;
    char *str;
    bool at_bol;
    bool has_space;
    char *filename;
    char *file_input;
    int line_no;
};

typedef enum {
    TY_VOID,
    TY_BOOL,
    TY_CHAR,
    TY_SHORT,
    TY_INT,
    TY_LONG,
    TY_PTR,
    TY_ARRAY,
    TY_STRUCT,
    TY_UNION,
    TY_FUNC,
} TypeKind;

typedef struct Member Member;

typedef struct Type Type;
struct Type {
    TypeKind kind;
    int size;
    int align;
    bool is_unsigned;
    Type *base;

    int array_len;

    Member *members;

    Type *return_ty;
    Type *params;
    bool is_variadic;
    Type *next;
    Token *name;
};

struct Member {
    Member *next;
    Type *ty;
    Token *name;
    int offset;
};

typedef struct Relocation Relocation;
struct Relocation {
    Relocation *next;
    int offset;
    char *label;
    long addend;
};

typedef struct Var Var;
struct Var {
    Var *next;
    char *name;
    int len;
    Type *ty;
    bool is_local;

    int offset;

    char *init_data;
    Relocation *rel;
    bool has_init_val;
    long init_val;
    char *init_label;
    bool is_static;
    bool is_extern;
    bool is_static_label;
};

typedef struct Function Function;
struct Function {
    Function *next;
    char *name;
    Type *ty;
    Var *params[6];
    int nparams;
    Var *locals;
    int stack_size;
    bool is_definition;
    bool is_static;
    bool is_variadic;
    Var *va_area;
    struct Node *body;
};

typedef struct Program Program;
struct Program {
    Var *globals;
    Function *fns;
};

typedef enum {
    ND_ADD,
    ND_SUB,
    ND_MUL,
    ND_DIV,
    ND_MOD,
    ND_BITAND,
    ND_BITOR,
    ND_BITXOR,
    ND_SHL,
    ND_SHR,
    ND_EQ,
    ND_NE,
    ND_LT,
    ND_LE,
    ND_NEG,
    ND_BITNOT,
    ND_NOT,
    ND_LOGAND,
    ND_LOGOR,
    ND_COND,
    ND_COMMA,
    ND_ASSIGN,
    ND_VAR,
    ND_NUM,
    ND_RETURN,
    ND_IF,
    ND_WHILE,
    ND_DO,
    ND_FOR,
    ND_SWITCH,
    ND_CASE,
    ND_GOTO,
    ND_BLOCK,
    ND_EXPR_STMT,
    ND_FUNCALL,
    ND_ADDR,
    ND_DEREF,
    ND_MEMBER,
    ND_CAST,
    ND_MEMZERO,
} NodeKind;

typedef struct Node Node;
struct Node {
    NodeKind kind;
    Type *ty;
    Token *tok;
    Node *lhs;
    Node *rhs;
    long val;
    Var *var;
    Member *member;

    Node *cond;
    Node *then;
    Node *els;
    Node *init;
    Node *inc;

    char *brk_label;
    char *cont_label;
    char *label;
    Node *case_next;
    Node *default_case;

    Node *body;
    Node *next;

    char *funcname;
    Type *func_ty;
    Node *args[6];
    int nargs;
};

extern TargetOS target_os;
extern Type *ty_void;
extern Type *ty_bool;
extern Type *ty_char;
extern Type *ty_short;
extern Type *ty_int;
extern Type *ty_long;
extern Type *ty_uchar;
extern Type *ty_ushort;
extern Type *ty_uint;
extern Type *ty_ulong;

void error(char *fmt, ...);
void error_at(char *loc, char *fmt, ...);
void error_tok(Token *tok, char *fmt, ...);
void *xcalloc(size_t nmemb, size_t size);
char *strndup_len(const char *s, int len);
bool equal(Token *tok, char *op);
bool consume(Token **rest, Token *tok, char *op);
Token *skip(Token *tok, char *op);
Token *tokenize(char *filename, char *input);
Token *tokenize_file(const char *path);

Token *preprocess(Token *tok);

bool is_integer(Type *ty);
Type *copy_type(Type *ty);
Type *pointer_to(Type *base);
Type *array_of(Type *base, int len);
Type *func_type(Type *return_ty);
Type *struct_type(void);
void add_type(Node *node);

Program *parse(Token *tok);

int align_to(int n, int align);
void codegen(Program *prog, FILE *out);

#endif
