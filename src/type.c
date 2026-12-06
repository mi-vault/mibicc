#include "mibicc.h"
#include <limits.h>

static Type ty_void_obj   = {.kind = TY_VOID,  .size = 1, .align = 1};
static Type ty_bool_obj   = {.kind = TY_BOOL,  .size = 1, .align = 1, .is_unsigned = true};
static Type ty_char_obj   = {.kind = TY_CHAR,  .size = 1, .align = 1};
static Type ty_short_obj  = {.kind = TY_SHORT, .size = 2, .align = 2};
static Type ty_int_obj    = {.kind = TY_INT,   .size = 8, .align = 8};
static Type ty_long_obj   = {.kind = TY_LONG,  .size = 8, .align = 8};

static Type ty_uchar_obj  = {.kind = TY_CHAR,  .size = 1, .align = 1, .is_unsigned = true};
static Type ty_ushort_obj = {.kind = TY_SHORT, .size = 2, .align = 2, .is_unsigned = true};
static Type ty_uint_obj   = {.kind = TY_INT,   .size = 8, .align = 8, .is_unsigned = true};
static Type ty_ulong_obj  = {.kind = TY_LONG,  .size = 8, .align = 8, .is_unsigned = true};

Type *ty_void   = &ty_void_obj;
Type *ty_bool   = &ty_bool_obj;
Type *ty_char   = &ty_char_obj;
Type *ty_short  = &ty_short_obj;
Type *ty_int    = &ty_int_obj;
Type *ty_long   = &ty_long_obj;
Type *ty_uchar  = &ty_uchar_obj;
Type *ty_ushort = &ty_ushort_obj;
Type *ty_uint   = &ty_uint_obj;
Type *ty_ulong  = &ty_ulong_obj;

bool is_integer(Type *ty) {
    return ty->kind == TY_BOOL || ty->kind == TY_CHAR || ty->kind == TY_SHORT ||
           ty->kind == TY_INT  || ty->kind == TY_LONG;
}

Type *copy_type(Type *ty) {
    Type *ret = xcalloc(1, sizeof(Type));
    *ret = *ty;
    return ret;
}

Type *pointer_to(Type *base) {
    Type *ty = xcalloc(1, sizeof(Type));
    ty->kind = TY_PTR;
    ty->size = 8;
    ty->align = 8;
    ty->base = base;
    return ty;
}

Type *array_of(Type *base, int len) {
    if (base->kind == TY_VOID)
        error("array of void is invalid");
    if (len < -1 || len == 0)
        error("array size must be positive");
    if (len > 0 && base->size > 0 && len > INT_MAX / base->size)
        error("array size overflow");

    Type *ty = xcalloc(1, sizeof(Type));
    ty->kind = TY_ARRAY;
    ty->size = (len < 0) ? -1 : base->size * len;
    ty->align = base->align;
    ty->base = base;
    ty->array_len = len;
    return ty;
}

Type *func_type(Type *return_ty) {
    Type *ty = xcalloc(1, sizeof(Type));
    ty->kind = TY_FUNC;
    ty->size = 1;
    ty->align = 1;
    ty->return_ty = return_ty;
    return ty;
}

Type *struct_type(void) {
    Type *ty = xcalloc(1, sizeof(Type));
    ty->kind = TY_STRUCT;
    ty->size = -1;
    ty->align = 1;
    return ty;
}

static void add_type_depth(Node *node, int depth) {
    if (!node || node->ty)
        return;
    if (depth > 512)
        error_tok(node->tok, "expression nesting exceeds compiler limit");

    add_type_depth(node->lhs, depth + 1);
    add_type_depth(node->rhs, depth + 1);
    add_type_depth(node->cond, depth + 1);
    add_type_depth(node->then, depth + 1);
    add_type_depth(node->els, depth + 1);
    add_type_depth(node->init, depth + 1);
    add_type_depth(node->inc, depth + 1);

    for (Node *n = node->body; n; n = n->next)
        add_type_depth(n, depth + 1);
    for (int i = 0; i < node->nargs; i++)
        add_type_depth(node->args[i], depth + 1);

    switch (node->kind) {
    case ND_ADD:
    case ND_SUB:
    case ND_MUL:
    case ND_DIV:
    case ND_MOD:
    case ND_BITAND:
    case ND_BITOR:
    case ND_BITXOR:
    case ND_SHL:
    case ND_SHR:
    case ND_BITNOT:
    case ND_NEG: {
        if (node->lhs->ty->kind == TY_VOID || (node->rhs && node->rhs->ty->kind == TY_VOID))
            error_tok(node->tok, "invalid void operand");
        Type *lhs_ty = node->lhs->ty;
        if (lhs_ty->kind == TY_BOOL || lhs_ty->kind == TY_CHAR || lhs_ty->kind == TY_SHORT)
            lhs_ty = ty_int;
        if (node->rhs) {
            Type *rhs_ty = node->rhs->ty;
            if (rhs_ty->kind == TY_BOOL || rhs_ty->kind == TY_CHAR || rhs_ty->kind == TY_SHORT)
                rhs_ty = ty_int;
            if (lhs_ty->kind == TY_PTR || lhs_ty->kind == TY_ARRAY) {
                node->ty = lhs_ty;
                return;
            }
            bool is_unsigned = lhs_ty->is_unsigned || rhs_ty->is_unsigned;
            if (lhs_ty->kind == TY_LONG || rhs_ty->kind == TY_LONG) {
                node->ty = is_unsigned ? ty_ulong : ty_long;
                return;
            }
            node->ty = is_unsigned ? ty_uint : ty_int;
            return;
        }
        node->ty = lhs_ty;
        return;
    }

    case ND_ASSIGN:
        if (node->lhs->ty->kind == TY_ARRAY)
            error_tok(node->tok, "not an lvalue");
        if (node->rhs->ty->kind == TY_VOID)
            error_tok(node->tok, "cannot assign void value");
        node->ty = node->lhs->ty;
        return;

    case ND_EQ:
    case ND_NE:
    case ND_LT:
    case ND_LE:
    case ND_NOT:
    case ND_LOGAND:
    case ND_LOGOR:
        if (node->lhs->ty->kind == TY_VOID || (node->rhs && node->rhs->ty->kind == TY_VOID))
            error_tok(node->tok, "invalid void operand in logical/comparison op");
        node->ty = ty_int;
        return;

    case ND_COND:
        if (node->then->ty->kind == TY_VOID || node->els->ty->kind == TY_VOID)
            node->ty = ty_void;
        else if (node->then->ty->kind == TY_ARRAY)
            node->ty = pointer_to(node->then->ty->base);
        else
            node->ty = node->then->ty;
        return;

    case ND_COMMA:
        node->ty = node->rhs->ty;
        return;

    case ND_NUM:
        node->ty = ty_int;
        return;

    case ND_FUNCALL:
        if (node->lhs) {
            Type *ty = node->lhs->ty;
            if (ty->kind == TY_PTR && ty->base->kind == TY_FUNC)
                node->func_ty = ty->base;
            else if (ty->kind == TY_FUNC)
                node->func_ty = ty;
            else
                error_tok(node->tok, "called object is not a function or function pointer");
        }
        node->ty = node->func_ty ? node->func_ty->return_ty : ty_int;
        return;

    case ND_VAR:
        node->ty = node->var->ty;
        return;

    case ND_ADDR:
        node->ty = pointer_to(node->lhs->ty);
        return;

    case ND_DEREF:
        if (!node->lhs->ty->base)
            error_tok(node->tok, "invalid pointer dereference");
        if (node->lhs->ty->base->kind == TY_VOID)
            error_tok(node->tok, "dereferencing a void pointer");
        node->ty = node->lhs->ty->base;
        return;

    case ND_MEMBER:
        node->ty = node->member->ty;
        return;

    case ND_RETURN:
        if (node->lhs && node->lhs->ty->kind == TY_VOID)
            error_tok(node->tok, "returning void expression value");
        return;

    default:
        return;
    }
}

void add_type(Node *node) {
    add_type_depth(node, 0);
}
