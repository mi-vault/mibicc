#ifndef MIBICC_H
#define MIBICC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

// Target operating system ABI
typedef enum {
    TARGET_LINUX,   // System V AMD64 ABI (Linux, BSD, macOS)
    TARGET_WINDOWS, // Microsoft x64 ABI (Windows)
} TargetOS;

// Token kinds
typedef enum {
    TK_RESERVED, // Keywords or punctuators (+, -, *, /, (, ), etc.)
    TK_IDENT,    // Identifiers
    TK_STR,      // String literals
    TK_NUM,      // Integer and character literals
    TK_EOF,      // End-of-file marker
} TokenKind;

typedef struct Token Token;
struct Token {
    TokenKind kind;
    Token *next;
    long val;        // Literal value when kind == TK_NUM
    char *loc;       // Slice pointer into current_input
    int len;         // Slice length in bytes
    struct Type *ty; // Used if TK_STR
    char *str;       // Decoded string contents including trailing '\0' if TK_STR
    bool at_bol;     // True if this token is at beginning of line
    bool has_space;  // True if this token follows a space character
    char *filename;  // Source file name for diagnostics
    char *file_input;// Source buffer start for diagnostics
};

// Type system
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
    int size;      // sizeof() value in bytes (-1 for incomplete struct/union)
    int align;     // Alignment in bytes
    bool is_unsigned;
    Type *base;    // Pointed-to / element type

    // Array
    int array_len;

    // Struct / Union
    Member *members;

    // Function
    Type *return_ty;
    Type *params;
    bool is_variadic;
    Type *next;    // Next parameter type in list
    Token *name;   // Parameter identifier token (optional in prototypes)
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

// Variables (local, parameter, or global/string-literal)
typedef struct Var Var;
struct Var {
    Var *next;
    char *name;    // Identifier slice (locals) or NUL-terminated label/name (globals)
    int len;
    Type *ty;
    bool is_local;

    // Local variable
    int offset;    // Offset from %rbp

    // Global variable or string literal
    char *init_data;      // Raw bytes when initialized as byte array (e.g. string literal)
    Relocation *rel;      // Pointer relocations within init_data
    bool has_init_val;    // True when initialized with a scalar constant or global label
    long init_val;        // Scalar initializer value
    char *init_label;     // Global symbol label when initialized with &label / string
    bool is_static;
    bool is_extern;
    bool is_static_label; // True for anonymous string literals (.L..N), omits .globl
};

// Top-level functions and declarations
typedef struct Function Function;
struct Function {
    Function *next;
    char *name;
    Type *ty;
    Var *params[6];    // Formal parameters in declaration order
    int nparams;
    Var *locals;       // All locals and params belonging to this function
    int stack_size;    // Total frame bytes (16-byte aligned)
    bool is_definition;
    bool is_static;
    bool is_variadic;
    Var *va_area;
    struct Node *body; // Compound statement body when is_definition is true
};

// Parsed program (globals + functions)
typedef struct Program Program;
struct Program {
    Var *globals;
    Function *fns;
};

// AST nodes
typedef enum {
    ND_ADD,       // +
    ND_SUB,       // -
    ND_MUL,       // *
    ND_DIV,       // /
    ND_MOD,       // %
    ND_BITAND,    // &
    ND_BITOR,     // |
    ND_BITXOR,    // ^
    ND_SHL,       // <<
    ND_SHR,       // >>
    ND_EQ,        // ==
    ND_NE,        // !=
    ND_LT,        // <
    ND_LE,        // <=
    ND_NEG,       // Unary -
    ND_BITNOT,    // ~
    ND_NOT,       // ! (logical negation)
    ND_LOGAND,    // &&
    ND_LOGOR,     // ||
    ND_COND,      // ?:
    ND_COMMA,     // ,
    ND_ASSIGN,    // =
    ND_VAR,       // Variable reference
    ND_NUM,       // Integer literal
    ND_RETURN,    // return statement
    ND_IF,        // if statement
    ND_WHILE,     // while statement
    ND_FOR,       // for statement
    ND_SWITCH,    // switch statement
    ND_CASE,      // case / default label
    ND_GOTO,      // break / continue jump
    ND_BLOCK,     // { ... } block or empty statement
    ND_EXPR_STMT, // Expression statement
    ND_FUNCALL,   // Function call
    ND_ADDR,      // Unary &
    ND_DEREF,     // Unary *
    ND_MEMBER,    // . (struct/union member access)
    ND_CAST,      // Type cast (type)expr
} NodeKind;

typedef struct Node Node;
struct Node {
    NodeKind kind;
    Type *ty;
    Token *tok; // Representative source token for diagnostics
    Node *lhs;
    Node *rhs;
    long val;       // ND_NUM / ND_CASE value
    Var *var;       // ND_VAR variable
    Member *member; // ND_MEMBER field

    // Control flow
    Node *cond;
    Node *then;
    Node *els;
    Node *init;
    Node *inc;

    // Labels and switch-case
    char *brk_label;
    char *cont_label;
    char *label;
    Node *case_next;
    Node *default_case;

    // Compound statement
    Node *body;
    Node *next;

    // Function call
    char *funcname;
    Type *func_ty; // Known function type if declared
    Node *args[6];
    int nargs;
};

// Shared compiler state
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

// tokenize.c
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

// preprocess.c
Token *preprocess(Token *tok);

// type.c
bool is_integer(Type *ty);
Type *copy_type(Type *ty);
Type *pointer_to(Type *base);
Type *array_of(Type *base, int len);
Type *func_type(Type *return_ty);
Type *struct_type(void);
void add_type(Node *node);

// parse.c
Program *parse(Token *tok);

// codegen.c
int align_to(int n, int align);
void codegen(Program *prog, FILE *out);

#endif
