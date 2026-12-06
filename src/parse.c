#include "mibicc.h"
#include <limits.h>
#include <string.h>

typedef struct VarScope VarScope;
struct VarScope {
    VarScope *next;
    char *name;
    int len;
    Var *var;
    Type *type_def;
    bool has_enum;
    long enum_val;
};

typedef struct TagScope TagScope;
struct TagScope {
    TagScope *next;
    char *name;
    int len;
    Type *ty;
};

typedef struct Scope Scope;
struct Scope {
    Scope *next;
    VarScope *vars;
    TagScope *tags;
};

typedef struct {
    bool is_typedef;
    bool is_static;
    bool is_extern;
} VarAttr;
static Var *locals;
static Var **locals_tail;
static Var *globals;
static Var **globals_tail;
static Scope *scope;
static Function *functions;
static int parse_depth;
static int str_seq;
static int label_id;
static char *brk_label;
static char *cont_label;
static Node *current_switch;
static char *current_fn_name;

static void enter_depth(Token *tok) {
    if (++parse_depth > 256)
        error_tok(tok, "syntax nesting exceeds compiler limit");
}

static void leave_depth(void) {
    parse_depth--;
}

static char *new_unique_label(const char *prefix) {
    char buf[64];
    int len = snprintf(buf, sizeof(buf), ".L.%s.%d", prefix, label_id++);
    return strndup_len(buf, len);
}

static void enter_scope(void) {
    Scope *sc = xcalloc(1, sizeof(Scope));
    sc->next = scope;
    scope = sc;
}

static void leave_scope(void) {
    scope = scope->next;
}

static VarScope *find_var_scope(Token *tok) {
    for (Scope *sc = scope; sc; sc = sc->next) {
        for (VarScope *vs = sc->vars; vs; vs = vs->next) {
            if (vs->len == tok->len && memcmp(vs->name, tok->loc, (size_t)tok->len) == 0)
                return vs;
        }
    }
    return NULL;
}

static VarScope *find_var_scope_current(Token *tok) {
    for (VarScope *vs = scope->vars; vs; vs = vs->next) {
        if (vs->len == tok->len && memcmp(vs->name, tok->loc, (size_t)tok->len) == 0)
            return vs;
    }
    return NULL;
}

static VarScope *push_scope(char *name, int len) {
    VarScope *vs = xcalloc(1, sizeof(VarScope));
    vs->name = name;
    vs->len = len;
    vs->next = scope->vars;
    scope->vars = vs;
    return vs;
}

static Type *find_tag(Token *tok) {
    for (Scope *sc = scope; sc; sc = sc->next) {
        for (TagScope *ts = sc->tags; ts; ts = ts->next) {
            if (ts->len == tok->len && memcmp(ts->name, tok->loc, (size_t)tok->len) == 0)
                return ts->ty;
        }
    }
    return NULL;
}

static Type *find_tag_current(Token *tok) {
    for (TagScope *ts = scope->tags; ts; ts = ts->next) {
        if (ts->len == tok->len && memcmp(ts->name, tok->loc, (size_t)tok->len) == 0)
            return ts->ty;
    }
    return NULL;
}

static void push_tag_scope(Token *tok, Type *ty) {
    TagScope *ts = xcalloc(1, sizeof(TagScope));
    ts->name = tok->loc;
    ts->len = tok->len;
    ts->ty = ty;
    ts->next = scope->tags;
    scope->tags = ts;
}

static Type *find_typedef(Token *tok) {
    if (tok->kind != TK_IDENT)
        return NULL;
    VarScope *vs = find_var_scope(tok);
    return vs ? vs->type_def : NULL;
}

static Function *find_func(const char *name) {
    for (Function *fn = functions; fn; fn = fn->next) {
        if (strcmp(fn->name, name) == 0)
            return fn;
    }
    return NULL;
}

static Function *register_func_decl(Token *name_tok, Type *ty) {
    char *name = strndup_len(name_tok->loc, name_tok->len);
    Function *existing = find_func(name);
    if (existing) {
        existing->ty = ty;
        return existing;
    }
    Function *fn = xcalloc(1, sizeof(Function));
    fn->name = name;
    fn->ty = ty;
    fn->next = functions;
    functions = fn;
    return fn;
}

static Var *new_anon_lvar(Type *ty) {
    Var *v = xcalloc(1, sizeof(Var));
    v->ty = ty;
    v->is_local = true;
    *locals_tail = v;
    locals_tail = &v->next;
    return v;
}

static Var *new_lvar(Token *tok, Type *ty) {
    if (find_var_scope_current(tok))
        error_tok(tok, "redeclaration of variable");

    Var *v = new_anon_lvar(ty);
    v->name = tok->loc;
    v->len = tok->len;
    push_scope(v->name, v->len)->var = v;
    return v;
}

static Var *new_gvar(Token *tok, char *name, int len, Type *ty, bool is_static_label) {
    if (!is_static_label) {
        if (find_var_scope_current(tok))
            error_tok(tok, "redeclaration of global variable");
        if (find_func(name))
            error_tok(tok, "symbol '%s' already declared as function", name);
    }

    Var *v = xcalloc(1, sizeof(Var));
    v->name = name;
    v->len = len;
    v->ty = ty;
    v->is_local = false;
    v->is_static_label = is_static_label;
    *globals_tail = v;
    globals_tail = &v->next;
    if (!is_static_label)
        push_scope(v->name, v->len)->var = v;
    return v;
}

static Var *new_string_literal(char *str, Type *ty) {
    char buf[32];
    int len = snprintf(buf, sizeof(buf), ".L..%d", str_seq++);
    char *label = strndup_len(buf, len);
    Var *v = new_gvar(NULL, label, len, ty, true);
    v->init_data = str;
    return v;
}

static bool is_typename(Token *tok) {
    return equal(tok, "int") || equal(tok, "char") || equal(tok, "short") ||
           equal(tok, "long") || equal(tok, "signed") || equal(tok, "unsigned") ||
           equal(tok, "_Bool") || equal(tok, "void") ||
           equal(tok, "struct") || equal(tok, "union") || equal(tok, "enum") ||
           equal(tok, "typedef") || equal(tok, "static") || equal(tok, "extern") ||
           equal(tok, "const") || find_typedef(tok);
}

// Allocate a new AST node
static Node *new_node(NodeKind kind, Token *tok) {
    Node *node = xcalloc(1, sizeof(Node));
    node->kind = kind;
    node->tok = tok;
    return node;
}

static Node *new_num(long val, Token *tok) {
    Node *node = new_node(ND_NUM, tok);
    node->val = val;
    return node;
}

static Node *new_unary(NodeKind kind, Node *expr, Token *tok) {
    if (expr->kind == ND_NUM) {
        if (kind == ND_NEG && expr->val != LONG_MIN)
            return new_num(-expr->val, tok);
        if (kind == ND_NOT)
            return new_num(!expr->val, tok);
    }
    Node *node = new_node(kind, tok);
    node->lhs = expr;
    return node;
}

static Node *new_cast(Node *expr, Type *ty) {
    add_type(expr);
    Node *node = new_node(ND_CAST, expr->tok);
    node->lhs = expr;
    node->ty = copy_type(ty);
    return node;
}

// Build a binary node, folding integer constants when safe
static Node *new_binary(NodeKind kind, Node *lhs, Node *rhs, Token *tok) {
    if (lhs->kind == ND_NUM && rhs->kind == ND_NUM) {
        unsigned long a = (unsigned long)lhs->val;
        unsigned long b = (unsigned long)rhs->val;
        switch (kind) {
        case ND_ADD: return new_num((long)(a + b), tok);
        case ND_SUB: return new_num((long)(a - b), tok);
        case ND_MUL: return new_num((long)(a * b), tok);
        case ND_DIV:
            if (rhs->val != 0 && !(lhs->val == LONG_MIN && rhs->val == -1))
                return new_num(lhs->val / rhs->val, tok);
            break;
        case ND_EQ: return new_num(lhs->val == rhs->val, tok);
        case ND_NE: return new_num(lhs->val != rhs->val, tok);
        case ND_LT: return new_num(lhs->val < rhs->val, tok);
        case ND_LE: return new_num(lhs->val <= rhs->val, tok);
        default: break;
        }
    }

    Node *node = new_node(kind, tok);
    node->lhs = lhs;
    node->rhs = rhs;
    return node;
}

static Node *new_var_node(Var *var, Token *tok) {
    Node *node = new_node(ND_VAR, tok);
    node->var = var;
    return node;
}

static Type *declspec(Token **rest, Token *tok, VarAttr *attr);
static Type *declarator(Token **rest, Token *tok, Type *ty, Token **name_tok, bool allow_abstract);
static Type *typename_spec(Token **rest, Token *tok);
static Type *struct_union_decl(Token **rest, Token *tok, TypeKind kind);
static Type *enum_specifier(Token **rest, Token *tok);
static Node *declaration(Token **rest, Token *tok, Type *basety);
static Node *compound_stmt(Token **rest, Token *tok);
static Node *stmt(Token **rest, Token *tok);
static Node *expr(Token **rest, Token *tok);
static Node *assign(Token **rest, Token *tok);
static Node *conditional(Token **rest, Token *tok);
static Node *logor(Token **rest, Token *tok);
static Node *logand(Token **rest, Token *tok);
static Node *bitor(Token **rest, Token *tok);
static Node *bitxor(Token **rest, Token *tok);
static Node *bitand(Token **rest, Token *tok);
static Node *equality(Token **rest, Token *tok);
static Node *relational(Token **rest, Token *tok);
static Node *shift(Token **rest, Token *tok);
static Node *add(Token **rest, Token *tok);
static Node *mul(Token **rest, Token *tok);
static Node *cast(Token **rest, Token *tok);
static Node *unary(Token **rest, Token *tok);
static Node *postfix(Token **rest, Token *tok);
static Node *primary(Token **rest, Token *tok);
static void gvar_initializer(Token **rest, Token *tok, Var *v);

static long eval(Node *node) {
    switch (node->kind) {
    case ND_ADD: return eval(node->lhs) + eval(node->rhs);
    case ND_SUB: return eval(node->lhs) - eval(node->rhs);
    case ND_MUL: return eval(node->lhs) * eval(node->rhs);
    case ND_DIV: {
        long r = eval(node->rhs);
        if (r == 0) error_tok(node->tok, "division by zero in constant expression");
        return eval(node->lhs) / r;
    }
    case ND_MOD: {
        long r = eval(node->rhs);
        if (r == 0) error_tok(node->tok, "modulo by zero in constant expression");
        return eval(node->lhs) % r;
    }
    case ND_BITAND: return eval(node->lhs) & eval(node->rhs);
    case ND_BITOR:  return eval(node->lhs) | eval(node->rhs);
    case ND_BITXOR: return eval(node->lhs) ^ eval(node->rhs);
    case ND_SHL:    return eval(node->lhs) << eval(node->rhs);
    case ND_SHR:    return eval(node->lhs) >> eval(node->rhs);
    case ND_EQ:     return eval(node->lhs) == eval(node->rhs);
    case ND_NE:     return eval(node->lhs) != eval(node->rhs);
    case ND_LT:     return eval(node->lhs) < eval(node->rhs);
    case ND_LE:     return eval(node->lhs) <= eval(node->rhs);
    case ND_NEG:    return -eval(node->lhs);
    case ND_BITNOT: return ~eval(node->lhs);
    case ND_NOT:    return !eval(node->lhs);
    case ND_LOGAND: return eval(node->lhs) && eval(node->rhs);
    case ND_LOGOR:  return eval(node->lhs) || eval(node->rhs);
    case ND_COND:   return eval(node->cond) ? eval(node->then) : eval(node->els);
    case ND_COMMA:  return eval(node->rhs);
    case ND_CAST:   return eval(node->lhs);
    case ND_NUM:    return node->val;
    default:
        error_tok(node->tok, "expected constant integer expression");
        return 0;
    }
}

static long const_expr(Token **rest, Token *tok) {
    Node *node = conditional(rest, tok);
    return eval(node);
}

// Build addition with integer/pointer scaling
static Node *new_add(Node *lhs, Node *rhs, Token *tok) {
    add_type(lhs);
    add_type(rhs);

    if (is_integer(lhs->ty) && is_integer(rhs->ty))
        return new_binary(ND_ADD, lhs, rhs, tok);

    if (lhs->ty->base && rhs->ty->base)
        error_tok(tok, "invalid operands");

    if (!lhs->ty->base && rhs->ty->base) {
        Node *tmp = lhs;
        lhs = rhs;
        rhs = tmp;
    }

    rhs = new_binary(ND_MUL, rhs, new_num(lhs->ty->base->size, tok), tok);
    Node *node = new_binary(ND_ADD, lhs, rhs, tok);
    node->ty = lhs->ty->kind == TY_ARRAY ? pointer_to(lhs->ty->base) : lhs->ty;
    return node;
}

static Node *new_sub(Node *lhs, Node *rhs, Token *tok) {
    add_type(lhs);
    add_type(rhs);

    if (is_integer(lhs->ty) && is_integer(rhs->ty))
        return new_binary(ND_SUB, lhs, rhs, tok);

    if (lhs->ty->base && is_integer(rhs->ty)) {
        rhs = new_binary(ND_MUL, rhs, new_num(lhs->ty->base->size, tok), tok);
        Node *node = new_binary(ND_SUB, lhs, rhs, tok);
        node->ty = lhs->ty->kind == TY_ARRAY ? pointer_to(lhs->ty->base) : lhs->ty;
        return node;
    }

    if (lhs->ty->base && rhs->ty->base) {
        Node *node = new_binary(ND_SUB, lhs, rhs, tok);
        node->ty = ty_int;
        return new_binary(ND_DIV, node, new_num(lhs->ty->base->size, tok), tok);
    }

    error_tok(tok, "invalid operands");
    return NULL;
}

// Rewrite compound assignment lhs op= rhs evaluating lhs once
static Node *to_assign(Node *lhs, Node *rhs, NodeKind op, Token *tok) {
    add_type(lhs);
    if (lhs->ty->kind == TY_ARRAY || lhs->ty->kind == TY_STRUCT || lhs->ty->kind == TY_UNION)
        error_tok(tok, "invalid lvalue for compound assignment");

    Var *var = new_anon_lvar(pointer_to(lhs->ty));
    Node *addr = new_binary(ND_ASSIGN, new_var_node(var, tok), new_unary(ND_ADDR, lhs, tok), tok);
    Node *deref1 = new_unary(ND_DEREF, new_var_node(var, tok), tok);
    Node *deref2 = new_unary(ND_DEREF, new_var_node(var, tok), tok);

    Node *val;
    if (op == ND_ADD)
        val = new_add(deref2, rhs, tok);
    else if (op == ND_SUB)
        val = new_sub(deref2, rhs, tok);
    else
        val = new_binary(op, deref2, rhs, tok);

    Node *assign_node = new_binary(ND_ASSIGN, deref1, val, tok);
    return new_binary(ND_COMMA, addr, assign_node, tok);
}

static Node *new_inc_dec(Node *node, int addend, Token *tok) {
    Node *inc = to_assign(node, new_num(addend, tok), ND_ADD, tok);
    return new_sub(inc, new_num(addend, tok), tok);
}

// Parse declaration specifiers and storage-class attributes
static Type *declspec(Token **rest, Token *tok, VarAttr *attr) {
    enum {
        VOID     = 1 << 0,
        BOOL     = 1 << 2,
        CHAR     = 1 << 4,
        SHORT    = 1 << 6,
        INT      = 1 << 8,
        LONG     = 1 << 10,
        OTHER    = 1 << 12,
        SIGNED   = 1 << 13,
        UNSIGNED = 1 << 14,
    };

    if (attr) {
        attr->is_typedef = false;
        attr->is_static = false;
        attr->is_extern = false;
    }

    Type *ty = ty_int;
    int counter = 0;

    while (is_typename(tok)) {
        if (equal(tok, "typedef") || equal(tok, "static") || equal(tok, "extern")) {
            if (!attr)
                error_tok(tok, "storage class specifier is not allowed here");
            if (equal(tok, "typedef"))
                attr->is_typedef = true;
            else if (equal(tok, "static"))
                attr->is_static = true;
            else
                attr->is_extern = true;
            if ((attr->is_typedef && attr->is_static) ||
                (attr->is_typedef && attr->is_extern) ||
                (attr->is_static && attr->is_extern))
                error_tok(tok, "multiple storage classes in declaration");
            tok = tok->next;
            continue;
        }

        if (equal(tok, "const")) {
            tok = tok->next;
            continue;
        }

        Type *td = find_typedef(tok);
        if (equal(tok, "struct") || equal(tok, "union") || equal(tok, "enum") || td) {
            if (counter)
                break;

            if (equal(tok, "struct")) {
                ty = struct_union_decl(&tok, tok->next, TY_STRUCT);
            } else if (equal(tok, "union")) {
                ty = struct_union_decl(&tok, tok->next, TY_UNION);
            } else if (equal(tok, "enum")) {
                ty = enum_specifier(&tok, tok->next);
            } else {
                ty = td;
                tok = tok->next;
            }
            counter += OTHER;
            continue;
        }

        if (equal(tok, "void"))
            counter += VOID;
        else if (equal(tok, "_Bool"))
            counter += BOOL;
        else if (equal(tok, "char"))
            counter += CHAR;
        else if (equal(tok, "short"))
            counter += SHORT;
        else if (equal(tok, "int"))
            counter += INT;
        else if (equal(tok, "long"))
            counter += LONG;
        else if (equal(tok, "signed"))
            counter |= SIGNED;
        else if (equal(tok, "unsigned"))
            counter |= UNSIGNED;
        else
            error_tok(tok, "expected type name");

        switch (counter) {
        case VOID:
            ty = ty_void;
            break;
        case BOOL:
            ty = ty_bool;
            break;
        case CHAR:
        case SIGNED + CHAR:
            ty = ty_char;
            break;
        case UNSIGNED + CHAR:
            ty = ty_uchar;
            break;
        case SHORT:
        case SHORT + INT:
        case SIGNED + SHORT:
        case SIGNED + SHORT + INT:
            ty = ty_short;
            break;
        case UNSIGNED + SHORT:
        case UNSIGNED + SHORT + INT:
            ty = ty_ushort;
            break;
        case INT:
        case SIGNED:
        case SIGNED + INT:
            ty = ty_int;
            break;
        case UNSIGNED:
        case UNSIGNED + INT:
            ty = ty_uint;
            break;
        case LONG:
        case LONG + INT:
        case LONG + LONG:
        case LONG + LONG + INT:
        case SIGNED + LONG:
        case SIGNED + LONG + INT:
        case SIGNED + LONG + LONG:
        case SIGNED + LONG + LONG + INT:
            ty = ty_long;
            break;
        case UNSIGNED + LONG:
        case UNSIGNED + LONG + INT:
        case UNSIGNED + LONG + LONG:
        case UNSIGNED + LONG + LONG + INT:
            ty = ty_ulong;
            break;
        default:
            error_tok(tok, "invalid type");
        }

        tok = tok->next;
    }

    if (counter == 0 && (!attr || !attr->is_typedef))
        error_tok(tok, "expected type name");

    *rest = tok;
    return ty;
}

static Type *enum_specifier(Token **rest, Token *tok) {
    Token *tag = NULL;
    if (tok->kind == TK_IDENT) {
        tag = tok;
        tok = tok->next;
    }

    if (tag && !equal(tok, "{")) {
        Type *ty = find_tag(tag);
        if (!ty)
            error_tok(tag, "unknown enum type");
        if (ty->kind != TY_INT)
            error_tok(tag, "tag is not an enum");
        *rest = tok;
        return ty;
    }

    tok = skip(tok, "{");
    if (tag) {
        if (find_tag_current(tag))
            error_tok(tag, "redefinition of enum tag");
        push_tag_scope(tag, ty_int);
    }

    long val = 0;
    int first = 1;
    while (!consume(rest, tok, "}")) {
        if (!first) {
            tok = skip(tok, ",");
            if (consume(rest, tok, "}"))
                break;
        }
        first = 0;

        if (tok->kind != TK_IDENT)
            error_tok(tok, "expected enumerator name");
        Token *name = tok;
        tok = tok->next;

        if (consume(&tok, tok, "="))
            val = const_expr(&tok, tok);

        if (find_var_scope_current(name))
            error_tok(name, "redeclaration of enumerator");

        VarScope *vs = push_scope(name->loc, name->len);
        vs->has_enum = true;
        vs->enum_val = val++;
    }

    return ty_int;
}

static void struct_members(Token **rest, Token *tok, Type *ty) {
    Member head;
    head.next = NULL;
    Member *cur = &head;

    while (!equal(tok, "}")) {
        if (tok->kind == TK_EOF)
            error_tok(tok, "unexpected end of file inside struct/union");

        Type *basety = declspec(&tok, tok, NULL);
        int first = 1;
        while (!consume(&tok, tok, ";")) {
            if (!first)
                tok = skip(tok, ",");
            first = 0;

            Token *mname = NULL;
            Type *mty = declarator(&tok, tok, basety, &mname, false);
            if (mty->kind == TY_VOID || mty->size < 0)
                error_tok(mname, "member has incomplete or void type");

            for (Member *prev = head.next; prev; prev = prev->next) {
                if (prev->name->len == mname->len &&
                    memcmp(prev->name->loc, mname->loc, (size_t)mname->len) == 0)
                    error_tok(mname, "duplicate member name");
            }

            Member *mem = xcalloc(1, sizeof(Member));
            mem->ty = mty;
            mem->name = mname;
            cur = cur->next = mem;
        }
    }

    *rest = tok->next;
    ty->members = head.next;
}

static Type *struct_union_decl(Token **rest, Token *tok, TypeKind kind) {
    Token *tag = NULL;
    if (tok->kind == TK_IDENT) {
        tag = tok;
        tok = tok->next;
    }

    if (tag && !equal(tok, "{")) {
        Type *ty = find_tag(tag);
        if (!ty) {
            ty = struct_type();
            ty->kind = kind;
            push_tag_scope(tag, ty);
        } else if (ty->kind != kind) {
            error_tok(tag, "tag kind mismatch (struct vs union)");
        }
        *rest = tok;
        return ty;
    }

    tok = skip(tok, "{");

    Type *ty = NULL;
    if (tag) {
        ty = find_tag_current(tag);
        if (ty) {
            if (ty->kind != kind)
                error_tok(tag, "tag kind mismatch (struct vs union)");
            if (ty->size >= 0)
                error_tok(tag, "redefinition of struct/union");
        }
    }

    if (!ty) {
        ty = struct_type();
        ty->kind = kind;
        if (tag)
            push_tag_scope(tag, ty);
    }

    struct_members(rest, tok, ty);

    int max_align = 1;
    if (kind == TY_STRUCT) {
        long offset = 0;
        for (Member *m = ty->members; m; m = m->next) {
            int m_align = m->ty->align > 0 ? m->ty->align : 1;
            long aligned = align_to((int)offset, m_align);
            if (aligned < offset || aligned > INT_MAX - m->ty->size)
                error("struct size overflow");
            m->offset = (int)aligned;
            offset = aligned + m->ty->size;
            if (m_align > max_align)
                max_align = m_align;
        }
        ty->align = max_align;
        ty->size = align_to((int)offset, max_align);
    } else {
        int max_size = 0;
        for (Member *m = ty->members; m; m = m->next) {
            m->offset = 0;
            int m_align = m->ty->align > 0 ? m->ty->align : 1;
            if (m_align > max_align)
                max_align = m_align;
            if (m->ty->size > max_size)
                max_size = m->ty->size;
        }
        ty->align = max_align;
        ty->size = align_to(max_size, max_align);
    }

    return ty;
}

// func-params = ( "void" | param ("," param)* )? ")"
static Type *func_params(Token **rest, Token *tok, Type *ty) {
    if (equal(tok, "void") && equal(tok->next, ")")) {
        *rest = tok->next->next;
        return func_type(ty);
    }

    Type head;
    head.next = NULL;
    Type *cur = &head;
    int nparams = 0;

    bool is_variadic = false;

    while (!equal(tok, ")")) {
        if (cur != &head)
            tok = skip(tok, ",");

        if (equal(tok, "...")) {
            is_variadic = true;
            tok = tok->next;
            break;
        }

        if (++nparams > 6)
            error_tok(tok, "too many function parameters (max 6)");

        Type *basety = declspec(&tok, tok, NULL);
        Token *param_name = NULL;
        Type *pty = declarator(&tok, tok, basety, &param_name, true);
        if (pty->kind == TY_VOID)
            error_tok(tok, "parameter cannot have void type");
        if (pty->kind == TY_STRUCT || pty->kind == TY_UNION)
            error_tok(tok, "passing struct/union by value is not supported yet");
        if (pty->kind == TY_ARRAY)
            pty = pointer_to(pty->base);
        else if (pty->kind == TY_FUNC)
            pty = pointer_to(pty);

        Type *copy = copy_type(pty);
        copy->name = param_name;
        cur = cur->next = copy;
    }

    *rest = skip(tok, ")");
    Type *fty = func_type(ty);
    fty->params = head.next;
    fty->is_variadic = is_variadic;
    return fty;
}

// type-suffix = "(" func-params | "[" const-expr "]" type-suffix | e
static Type *type_suffix(Token **rest, Token *tok, Type *ty) {
    if (equal(tok, "("))
        return func_params(rest, tok->next, ty);

    if (equal(tok, "[")) {
        enter_depth(tok);
        int sz = -1;
        if (!equal(tok->next, "]")) {
            Token *sz_tok = tok->next;
            long val = const_expr(&tok, sz_tok);
            if (val <= 0)
                error_tok(sz_tok, "array size must be positive");
            sz = (int)val;
        } else {
            tok = tok->next;
        }
        tok = skip(tok, "]");
        ty = type_suffix(rest, tok, ty);
        leave_depth();
        return array_of(ty, sz);
    }

    *rest = tok;
    return ty;
}

// Parses pointer prefixes, parenthesized declarators, identifiers, and suffixes
static Type *declarator(Token **rest, Token *tok, Type *ty, Token **name_tok, bool allow_abstract) {
    while (consume(&tok, tok, "*")) {
        ty = pointer_to(ty);
        while (consume(&tok, tok, "const")) {}
    }

    if (equal(tok, "(") && !equal(tok->next, ")") &&
        !equal(tok->next, "...") && !is_typename(tok->next)) {
        Token *start = tok->next;
        Type dummy = {0};
        declarator(&tok, start, &dummy, NULL, allow_abstract);
        tok = skip(tok, ")");
        ty = type_suffix(rest, tok, ty);
        Token *unused = NULL;
        return declarator(&unused, start, ty, name_tok, allow_abstract);
    }

    if (tok->kind == TK_IDENT) {
        if (name_tok)
            *name_tok = tok;
        return type_suffix(rest, tok->next, ty);
    }

    if (allow_abstract) {
        if (name_tok)
            *name_tok = NULL;
        return type_suffix(rest, tok, ty);
    }

    error_tok(tok, "expected a variable name");
    return NULL;
}

// typename = declspec abstract-declarator
static Type *typename_spec(Token **rest, Token *tok) {
    Type *ty = declspec(&tok, tok, NULL);
    return declarator(rest, tok, ty, NULL, true);
}

static Token *parse_typedef(Token *tok, Type *basety) {
    int first = 1;
    while (!consume(&tok, tok, ";")) {
        if (!first)
            tok = skip(tok, ",");
        first = 0;

        Token *name_tok = NULL;
        Type *ty = declarator(&tok, tok, basety, &name_tok, false);
        if (equal(tok, "="))
            error_tok(tok, "cannot initialize a typedef");
        if (find_var_scope_current(name_tok))
            error_tok(name_tok, "redefinition of symbol in scope");
        push_scope(name_tok->loc, name_tok->len)->type_def = ty;
    }
    return tok;
}

typedef struct InitDesig InitDesig;
struct InitDesig {
    InitDesig *next;
    int idx;
    Member *member;
    Var *var;
};

// Builds an lvalue AST node from a chain of local initializer designators
static Node *init_desig_expr(InitDesig *desig, Token *tok) {
    if (desig->var)
        return new_var_node(desig->var, tok);

    Node *lhs = init_desig_expr(desig->next, tok);
    if (desig->member) {
        Node *node = new_unary(ND_MEMBER, lhs, tok);
        node->member = desig->member;
        return node;
    }

    lhs = new_add(lhs, new_num(desig->idx, tok), tok);
    return new_unary(ND_DEREF, lhs, tok);
}

// Emits assignment statements for a local variable initializer
static void emit_lvar_init(Token **rest, Token *tok, Type *ty, InitDesig *desig, Node ***cur) {
    if (ty->kind == TY_ARRAY && ty->base->kind == TY_CHAR && tok->kind == TK_STR) {
        if (ty->array_len < 0) {
            ty->array_len = tok->ty->array_len;
            ty->size = ty->array_len;
        }
        int limit = tok->ty->array_len < ty->array_len ? tok->ty->array_len : ty->array_len;
        for (int i = 0; i < limit; i++) {
            InitDesig sub = {desig, i, NULL, NULL};
            Node *lhs = init_desig_expr(&sub, tok);
            Node *rhs = new_num((signed char)tok->str[i], tok);
            Node *stmt_node = new_unary(ND_EXPR_STMT, new_binary(ND_ASSIGN, lhs, rhs, tok), tok);
            **cur = stmt_node;
            *cur = &stmt_node->next;
        }
        *rest = tok->next;
        return;
    }

    if (ty->kind == TY_ARRAY) {
        bool open_brace = consume(&tok, tok, "{");
        if (open_brace && ty->base->kind == TY_CHAR && tok->kind == TK_STR) {
            emit_lvar_init(&tok, tok, ty, desig, cur);
            consume(&tok, tok, ",");
            *rest = skip(tok, "}");
            return;
        }
        if (!open_brace)
            error_tok(tok, "expected '{' for array initializer");

        int idx = 0;
        while (!equal(tok, "}")) {
            if (idx > 0) {
                tok = skip(tok, ",");
                if (equal(tok, "}"))
                    break;
            }
            if (ty->array_len >= 0 && idx >= ty->array_len)
                error_tok(tok, "excess elements in array initializer");
            InitDesig sub = {desig, idx, NULL, NULL};
            emit_lvar_init(&tok, tok, ty->base, &sub, cur);
            idx++;
        }
        tok = skip(tok, "}");

        if (ty->array_len < 0) {
            if (idx == 0)
                error_tok(tok, "empty unsized array initializer");
            ty->array_len = idx;
            ty->size = idx * ty->base->size;
        }
        *rest = tok;
        return;
    }

    if (ty->kind == TY_STRUCT && equal(tok, "{")) {
        tok = skip(tok, "{");
        Member *mem = ty->members;
        bool first = true;

        while (!equal(tok, "}")) {
            if (!first) {
                tok = skip(tok, ",");
                if (equal(tok, "}"))
                    break;
            }
            first = false;

            if (equal(tok, ".")) {
                tok = tok->next;
                if (tok->kind != TK_IDENT)
                    error_tok(tok, "expected member name in designated initializer");
                Member *found = NULL;
                for (Member *m = ty->members; m; m = m->next) {
                    if (m->name->len == tok->len && memcmp(m->name->loc, tok->loc, (size_t)tok->len) == 0) {
                        found = m;
                        break;
                    }
                }
                if (!found)
                    error_tok(tok, "no such member in struct");
                mem = found;
                tok = skip(tok->next, "=");
            }

            if (!mem)
                error_tok(tok, "excess elements in struct initializer");

            InitDesig sub = {desig, 0, mem, NULL};
            emit_lvar_init(&tok, tok, mem->ty, &sub, cur);
            mem = mem->next;
        }
        *rest = skip(tok, "}");
        return;
    }

    if (ty->kind == TY_UNION && equal(tok, "{")) {
        tok = skip(tok, "{");
        Member *mem = ty->members;
        if (!equal(tok, "}")) {
            if (equal(tok, ".")) {
                tok = tok->next;
                if (tok->kind != TK_IDENT)
                    error_tok(tok, "expected member name in designated initializer");
                Member *found = NULL;
                for (Member *m = ty->members; m; m = m->next) {
                    if (m->name->len == tok->len && memcmp(m->name->loc, tok->loc, (size_t)tok->len) == 0) {
                        found = m;
                        break;
                    }
                }
                if (!found)
                    error_tok(tok, "no such member in union");
                mem = found;
                tok = skip(tok->next, "=");
            }
            if (!mem)
                error_tok(tok, "excess elements in union initializer");
            InitDesig sub = {desig, 0, mem, NULL};
            emit_lvar_init(&tok, tok, mem->ty, &sub, cur);
            consume(&tok, tok, ",");
        }
        *rest = skip(tok, "}");
        return;
    }

    bool wrapped = false;
    if (equal(tok, "{")) {
        wrapped = true;
        tok = tok->next;
    }
    Node *lhs = init_desig_expr(desig, tok);
    Node *rhs = assign(&tok, tok);
    Node *stmt_node = new_unary(ND_EXPR_STMT, new_binary(ND_ASSIGN, lhs, rhs, tok), tok);
    **cur = stmt_node;
    *cur = &stmt_node->next;
    if (wrapped) {
        consume(&tok, tok, ",");
        tok = skip(tok, "}");
    }
    *rest = tok;
}

static Node *declaration(Token **rest, Token *tok, Type *basety) {
    Token *start = tok;
    Node head;
    head.next = NULL;
    Node *cur = &head;

    int i = 0;
    while (!equal(tok, ";")) {
        if (i++ > 0)
            tok = skip(tok, ",");

        Token *name_tok = NULL;
        Type *ty = declarator(&tok, tok, basety, &name_tok, false);
        if (ty->kind == TY_VOID)
            error_tok(name_tok, "variable declared void");
        if (ty->kind == TY_FUNC) {
            register_func_decl(name_tok, ty);
            continue;
        }

        if (!equal(tok, "=")) {
            if (ty->size < 0)
                error_tok(name_tok, "variable has incomplete type");
            new_lvar(name_tok, ty);
            continue;
        }

        tok = tok->next;
        Var *var = new_lvar(name_tok, ty);

        if (equal(tok, "{") || (ty->kind == TY_ARRAY && ty->base->kind == TY_CHAR && tok->kind == TK_STR)) {
            Node *zero = new_node(ND_MEMZERO, name_tok);
            zero->var = var;
            cur = cur->next = zero;
        }

        InitDesig desig = {NULL, 0, NULL, var};
        Node **tail = &cur->next;
        emit_lvar_init(&tok, tok, ty, &desig, &tail);
        while (cur->next)
            cur = cur->next;

        if (ty->size < 0)
            error_tok(name_tok, "variable has incomplete type");
    }

    *rest = tok->next;
    Node *node = new_node(ND_BLOCK, start);
    node->body = head.next;
    return node;
}

// compound-stmt = (typedef | declaration | stmt)* "}"
static Node *compound_stmt(Token **rest, Token *tok) {
    Token *start = tok;
    Node head;
    head.next = NULL;
    Node *cur = &head;

    enter_scope();
    while (!equal(tok, "}")) {
        if (tok->kind == TK_EOF)
            error_tok(tok, "unexpected end of file before '}'");
        if (is_typename(tok)) {
            VarAttr attr;
            Type *basety = declspec(&tok, tok, &attr);
            if (attr.is_typedef) {
                tok = parse_typedef(tok, basety);
                continue;
            }
            if (consume(&tok, tok, ";"))
                continue;
            if (attr.is_static) {
                Token *name_tok = NULL;
                Type *ty = declarator(&tok, tok, basety, &name_tok, false);
                char *label = new_unique_label("static");
                Var *v = new_gvar(NULL, label, (int)strlen(label), ty, true);
                v->is_static = true;
                push_scope(name_tok->loc, name_tok->len)->var = v;
                if (consume(&tok, tok, "="))
                    gvar_initializer(&tok, tok, v);
                if (v->ty->size < 0)
                    error_tok(name_tok, "variable has incomplete type");
                tok = skip(tok, ";");
                continue;
            }
            cur = cur->next = declaration(&tok, tok, basety);
        } else {
            cur = cur->next = stmt(&tok, tok);
        }
        add_type(cur);
    }
    leave_scope();

    *rest = tok->next;
    Node *node = new_node(ND_BLOCK, start);
    node->body = head.next;
    return node;
}

// Parse a statement
static Node *stmt(Token **rest, Token *tok) {
    enter_depth(tok);
    Node *res = NULL;

    if (equal(tok, "return")) {
        Node *node = new_node(ND_RETURN, tok);
        if (consume(&tok, tok->next, ";")) {
            *rest = tok;
            res = node;
            goto done;
        }
        node->lhs = expr(&tok, tok);
        *rest = skip(tok, ";");
        res = node;
        goto done;
    }

    if (equal(tok, "if")) {
        Node *node = new_node(ND_IF, tok);
        tok = skip(tok->next, "(");
        node->cond = expr(&tok, tok);
        tok = skip(tok, ")");
        node->then = stmt(&tok, tok);
        if (equal(tok, "else"))
            node->els = stmt(&tok, tok->next);
        *rest = tok;
        res = node;
        goto done;
    }

    if (equal(tok, "while")) {
        Node *node = new_node(ND_WHILE, tok);
        tok = skip(tok->next, "(");
        node->cond = expr(&tok, tok);
        tok = skip(tok, ")");

        char *saved_brk = brk_label;
        char *saved_cont = cont_label;
        brk_label = node->brk_label = new_unique_label("brk");
        cont_label = node->cont_label = new_unique_label("cont");

        node->then = stmt(&tok, tok);

        brk_label = saved_brk;
        cont_label = saved_cont;
        *rest = tok;
        res = node;
        goto done;
    }

    if (equal(tok, "do")) {
        Node *node = new_node(ND_DO, tok);
        char *saved_brk = brk_label;
        char *saved_cont = cont_label;
        brk_label = node->brk_label = new_unique_label("brk");
        cont_label = node->cont_label = new_unique_label("cont");

        node->then = stmt(&tok, tok->next);

        brk_label = saved_brk;
        cont_label = saved_cont;

        tok = skip(tok, "while");
        tok = skip(tok, "(");
        node->cond = expr(&tok, tok);
        tok = skip(tok, ")");
        *rest = skip(tok, ";");
        res = node;
        goto done;
    }

    if (equal(tok, "for")) {
        Node *node = new_node(ND_FOR, tok);
        tok = skip(tok->next, "(");

        enter_scope();
        if (is_typename(tok)) {
            Type *basety = declspec(&tok, tok, NULL);
            node->init = declaration(&tok, tok, basety);
        } else if (!consume(&tok, tok, ";")) {
            node->init = expr(&tok, tok);
            tok = skip(tok, ";");
        }

        if (!consume(&tok, tok, ";")) {
            node->cond = expr(&tok, tok);
            tok = skip(tok, ";");
        }

        if (!consume(&tok, tok, ")")) {
            node->inc = expr(&tok, tok);
            tok = skip(tok, ")");
        }

        char *saved_brk = brk_label;
        char *saved_cont = cont_label;
        brk_label = node->brk_label = new_unique_label("brk");
        cont_label = node->cont_label = new_unique_label("cont");

        node->then = stmt(&tok, tok);

        brk_label = saved_brk;
        cont_label = saved_cont;
        leave_scope();
        *rest = tok;
        res = node;
        goto done;
    }

    if (equal(tok, "switch")) {
        Node *node = new_node(ND_SWITCH, tok);
        tok = skip(tok->next, "(");
        node->cond = expr(&tok, tok);
        tok = skip(tok, ")");

        Node *saved_sw = current_switch;
        char *saved_brk = brk_label;
        current_switch = node;
        brk_label = node->brk_label = new_unique_label("brk");

        node->then = stmt(&tok, tok);

        current_switch = saved_sw;
        brk_label = saved_brk;
        *rest = tok;
        res = node;
        goto done;
    }

    if (equal(tok, "case")) {
        if (!current_switch)
            error_tok(tok, "stray case");

        long val = const_expr(&tok, tok->next);
        for (Node *c = current_switch->case_next; c; c = c->case_next) {
            if (c->val == val)
                error_tok(tok, "duplicate case value");
        }

        Node *node = new_node(ND_CASE, tok);
        tok = skip(tok, ":");
        node->val = val;
        node->label = new_unique_label("case");
        node->case_next = current_switch->case_next;
        current_switch->case_next = node;
        node->lhs = stmt(rest, tok);
        res = node;
        goto done;
    }

    if (equal(tok, "default")) {
        if (!current_switch)
            error_tok(tok, "stray default");
        if (current_switch->default_case)
            error_tok(tok, "multiple default labels in switch");

        Node *node = new_node(ND_CASE, tok);
        tok = skip(tok->next, ":");
        node->label = new_unique_label("default");
        current_switch->default_case = node;
        node->lhs = stmt(rest, tok);
        res = node;
        goto done;
    }

    if (equal(tok, "break")) {
        if (!brk_label)
            error_tok(tok, "stray break");
        Node *node = new_node(ND_GOTO, tok);
        node->label = brk_label;
        *rest = skip(tok->next, ";");
        res = node;
        goto done;
    }

    if (equal(tok, "continue")) {
        if (!cont_label)
            error_tok(tok, "stray continue");
        Node *node = new_node(ND_GOTO, tok);
        node->label = cont_label;
        *rest = skip(tok->next, ";");
        res = node;
        goto done;
    }

    if (equal(tok, "goto")) {
        Node *node = new_node(ND_GOTO, tok);
        tok = tok->next;
        if (tok->kind != TK_IDENT)
            error_tok(tok, "expected label name after goto");
        char buf[128];
        int n = snprintf(buf, sizeof(buf), ".L.user.%s.%.*s", current_fn_name ? current_fn_name : "", tok->len, tok->loc);
        node->label = strndup_len(buf, n);
        *rest = skip(tok->next, ";");
        res = node;
        goto done;
    }

    if (tok->kind == TK_IDENT && equal(tok->next, ":")) {
        Node *node = new_node(ND_CASE, tok);
        char buf[128];
        int n = snprintf(buf, sizeof(buf), ".L.user.%s.%.*s", current_fn_name ? current_fn_name : "", tok->len, tok->loc);
        node->label = strndup_len(buf, n);
        node->lhs = stmt(rest, tok->next->next);
        res = node;
        goto done;
    }

    if (equal(tok, "{")) {
        res = compound_stmt(rest, tok->next);
        goto done;
    }

    if (equal(tok, ";")) {
        *rest = tok->next;
        res = new_node(ND_BLOCK, tok);
        goto done;
    }

    Node *expr_node = expr(&tok, tok);
    *rest = skip(tok, ";");
    res = new_unary(ND_EXPR_STMT, expr_node, expr_node->tok);

done:
    leave_depth();
    return res;
}

// expr = assign ("," assign)*
static Node *expr(Token **rest, Token *tok) {
    enter_depth(tok);
    Node *node = assign(&tok, tok);
    while (equal(tok, ",")) {
        Token *comma = tok;
        node = new_binary(ND_COMMA, node, assign(&tok, tok->next), comma);
    }
    leave_depth();
    *rest = tok;
    return node;
}

// assign = conditional (("=" | "+=" | "-=" | "*=" | "/=") assign)?
static Node *assign(Token **rest, Token *tok) {
    enter_depth(tok);
    Node *node = conditional(&tok, tok);

    if (equal(tok, "=")) {
        node = new_binary(ND_ASSIGN, node, assign(&tok, tok->next), tok);
    } else if (equal(tok, "+=")) {
        node = to_assign(node, assign(&tok, tok->next), ND_ADD, tok);
    } else if (equal(tok, "-=")) {
        node = to_assign(node, assign(&tok, tok->next), ND_SUB, tok);
    } else if (equal(tok, "*=")) {
        node = to_assign(node, assign(&tok, tok->next), ND_MUL, tok);
    } else if (equal(tok, "/=")) {
        node = to_assign(node, assign(&tok, tok->next), ND_DIV, tok);
    } else if (equal(tok, "%=")) {
        node = to_assign(node, assign(&tok, tok->next), ND_MOD, tok);
    } else if (equal(tok, "&=")) {
        node = to_assign(node, assign(&tok, tok->next), ND_BITAND, tok);
    } else if (equal(tok, "|=")) {
        node = to_assign(node, assign(&tok, tok->next), ND_BITOR, tok);
    } else if (equal(tok, "^=")) {
        node = to_assign(node, assign(&tok, tok->next), ND_BITXOR, tok);
    } else if (equal(tok, "<<=")) {
        node = to_assign(node, assign(&tok, tok->next), ND_SHL, tok);
    } else if (equal(tok, ">>=")) {
        node = to_assign(node, assign(&tok, tok->next), ND_SHR, tok);
    }

    leave_depth();
    *rest = tok;
    return node;
}

// conditional = logor ("?" expr ":" conditional)?
static Node *conditional(Token **rest, Token *tok) {
    Node *cond = logor(&tok, tok);
    if (!equal(tok, "?")) {
        *rest = tok;
        return cond;
    }

    Node *node = new_node(ND_COND, tok);
    node->cond = cond;
    node->then = expr(&tok, tok->next);
    tok = skip(tok, ":");
    node->els = conditional(rest, tok);
    return node;
}

// logor = logand ("||" logand)*
static Node *logor(Token **rest, Token *tok) {
    Node *node = logand(&tok, tok);
    while (equal(tok, "||")) {
        Token *op = tok;
        node = new_binary(ND_LOGOR, node, logand(&tok, tok->next), op);
    }
    *rest = tok;
    return node;
}

// logand = bitor ("&&" bitor)*
static Node *logand(Token **rest, Token *tok) {
    Node *node = bitor(&tok, tok);
    while (equal(tok, "&&")) {
        Token *op = tok;
        node = new_binary(ND_LOGAND, node, bitor(&tok, tok->next), op);
    }
    *rest = tok;
    return node;
}

// bitor = bitxor ("|" bitxor)*
static Node *bitor(Token **rest, Token *tok) {
    Node *node = bitxor(&tok, tok);
    while (equal(tok, "|")) {
        Token *op = tok;
        node = new_binary(ND_BITOR, node, bitxor(&tok, tok->next), op);
    }
    *rest = tok;
    return node;
}

// bitxor = bitand ("^" bitand)*
static Node *bitxor(Token **rest, Token *tok) {
    Node *node = bitand(&tok, tok);
    while (equal(tok, "^")) {
        Token *op = tok;
        node = new_binary(ND_BITXOR, node, bitand(&tok, tok->next), op);
    }
    *rest = tok;
    return node;
}

// bitand = equality ("&" equality)*
static Node *bitand(Token **rest, Token *tok) {
    Node *node = equality(&tok, tok);
    while (equal(tok, "&")) {
        Token *op = tok;
        node = new_binary(ND_BITAND, node, equality(&tok, tok->next), op);
    }
    *rest = tok;
    return node;
}

// equality = relational ("==" relational | "!=" relational)*
static Node *equality(Token **rest, Token *tok) {
    Node *node = relational(&tok, tok);

    for (;;) {
        Token *op = tok;
        if (equal(tok, "==")) {
            node = new_binary(ND_EQ, node, relational(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, "!=")) {
            node = new_binary(ND_NE, node, relational(&tok, tok->next), op);
            continue;
        }
        *rest = tok;
        return node;
    }
}

// relational = shift ("<" shift | "<=" shift | ">" shift | ">=" shift)*
static Node *relational(Token **rest, Token *tok) {
    Node *node = shift(&tok, tok);

    for (;;) {
        Token *op = tok;
        if (equal(tok, "<=")) {
            node = new_binary(ND_LE, node, shift(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, "<")) {
            node = new_binary(ND_LT, node, shift(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, ">=")) {
            node = new_binary(ND_LE, shift(&tok, tok->next), node, op);
            continue;
        }
        if (equal(tok, ">")) {
            node = new_binary(ND_LT, shift(&tok, tok->next), node, op);
            continue;
        }
        *rest = tok;
        return node;
    }
}

// shift = add ("<<" add | ">>" add)*
static Node *shift(Token **rest, Token *tok) {
    Node *node = add(&tok, tok);

    for (;;) {
        Token *op = tok;
        if (equal(tok, "<<")) {
            node = new_binary(ND_SHL, node, add(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, ">>")) {
            node = new_binary(ND_SHR, node, add(&tok, tok->next), op);
            continue;
        }
        *rest = tok;
        return node;
    }
}

// add = mul ("+" mul | "-" mul)*
static Node *add(Token **rest, Token *tok) {
    Node *node = mul(&tok, tok);

    for (;;) {
        Token *op = tok;
        if (equal(tok, "+")) {
            node = new_add(node, mul(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, "-")) {
            node = new_sub(node, mul(&tok, tok->next), op);
            continue;
        }
        *rest = tok;
        return node;
    }
}

// mul = cast ("*" cast | "/" cast | "%" cast)*
static Node *mul(Token **rest, Token *tok) {
    Node *node = cast(&tok, tok);

    for (;;) {
        Token *op = tok;
        if (equal(tok, "*")) {
            node = new_binary(ND_MUL, node, cast(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, "/")) {
            node = new_binary(ND_DIV, node, cast(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, "%")) {
            node = new_binary(ND_MOD, node, cast(&tok, tok->next), op);
            continue;
        }
        *rest = tok;
        return node;
    }
}

// cast = "(" type-name ")" cast | unary
static Node *cast(Token **rest, Token *tok) {
    if (equal(tok, "(") && is_typename(tok->next)) {
        Token *start = tok;
        Type *ty = typename_spec(&tok, tok->next);
        tok = skip(tok, ")");
        Node *node = new_cast(cast(rest, tok), ty);
        node->tok = start;
        return node;
    }
    return unary(rest, tok);
}

// Parse unary prefix expressions and sizeof
static Node *unary(Token **rest, Token *tok) {
    enter_depth(tok);
    Node *res = NULL;

    if (equal(tok, "+")) {
        res = cast(rest, tok->next);
        goto done;
    }
    if (equal(tok, "-")) {
        res = new_unary(ND_NEG, cast(rest, tok->next), tok);
        goto done;
    }
    if (equal(tok, "!")) {
        res = new_unary(ND_NOT, cast(rest, tok->next), tok);
        goto done;
    }
    if (equal(tok, "~")) {
        res = new_unary(ND_BITNOT, cast(rest, tok->next), tok);
        goto done;
    }
    if (equal(tok, "&")) {
        res = new_unary(ND_ADDR, cast(rest, tok->next), tok);
        goto done;
    }
    if (equal(tok, "*")) {
        res = new_unary(ND_DEREF, cast(rest, tok->next), tok);
        goto done;
    }
    if (equal(tok, "++")) {
        res = to_assign(unary(rest, tok->next), new_num(1, tok), ND_ADD, tok);
        goto done;
    }
    if (equal(tok, "--")) {
        res = to_assign(unary(rest, tok->next), new_num(1, tok), ND_SUB, tok);
        goto done;
    }
    if (equal(tok, "sizeof") && equal(tok->next, "(") && is_typename(tok->next->next)) {
        Type *ty = typename_spec(&tok, tok->next->next);
        if (ty->size < 0)
            error_tok(tok, "sizeof applied to incomplete type");
        *rest = skip(tok, ")");
        res = new_num(ty->size, tok);
        goto done;
    }
    if (equal(tok, "sizeof")) {
        Node *node = unary(rest, tok->next);
        add_type(node);
        res = new_num(node->ty->size, tok);
        goto done;
    }

    res = postfix(rest, tok);

done:
    leave_depth();
    return res;
}

static Member *get_struct_member(Type *ty, Token *tok) {
    for (Member *m = ty->members; m; m = m->next) {
        if (m->name->len == tok->len && memcmp(m->name->loc, tok->loc, (size_t)tok->len) == 0)
            return m;
    }
    error_tok(tok, "no such member");
    return NULL;
}

static Node *struct_ref(Node *lhs, Token *tok) {
    add_type(lhs);
    if (lhs->ty->kind != TY_STRUCT && lhs->ty->kind != TY_UNION)
        error_tok(lhs->tok, "not a struct or union");

    Node *node = new_unary(ND_MEMBER, lhs, tok);
    node->member = get_struct_member(lhs->ty, tok);
    return node;
}

static Node *funcall_expr(Token **rest, Token *tok, Node *fn_node);

// Parses array indexing, member access, function calls, and postfix increment/decrement
static Node *postfix(Token **rest, Token *tok) {
    Node *node = primary(&tok, tok);

    for (;;) {
        if (equal(tok, "(")) {
            node = funcall_expr(&tok, tok, node);
            continue;
        }

        if (equal(tok, "[")) {
            Token *bracket = tok;
            Node *idx = expr(&tok, tok->next);
            tok = skip(tok, "]");
            node = new_unary(ND_DEREF, new_add(node, idx, bracket), bracket);
            continue;
        }

        if (equal(tok, ".")) {
            Token *member_tok = tok->next;
            if (member_tok->kind != TK_IDENT)
                error_tok(member_tok, "expected member name after '.'");
            node = struct_ref(node, member_tok);
            tok = member_tok->next;
            continue;
        }

        if (equal(tok, "->")) {
            Token *arrow = tok;
            Token *member_tok = tok->next;
            if (member_tok->kind != TK_IDENT)
                error_tok(member_tok, "expected member name after '->'");
            node = struct_ref(new_unary(ND_DEREF, node, arrow), member_tok);
            tok = member_tok->next;
            continue;
        }

        if (equal(tok, "++")) {
            node = new_inc_dec(node, 1, tok);
            tok = tok->next;
            continue;
        }

        if (equal(tok, "--")) {
            node = new_inc_dec(node, -1, tok);
            tok = tok->next;
            continue;
        }

        break;
    }

    *rest = tok;
    return node;
}

// Creates a synthetic non-local Var symbol representing a declared function
static Var *func_to_var(Function *fn) {
    Var *v = xcalloc(1, sizeof(Var));
    v->name = fn->name;
    v->len = (int)strlen(fn->name);
    v->ty = fn->ty;
    v->is_local = false;
    return v;
}

// Parses a call argument list given an already-parsed callee expression
static Node *funcall_expr(Token **rest, Token *tok, Node *fn_node) {
    Token *lparen = tok;
    tok = skip(tok, "(");

    Node *node = new_node(ND_FUNCALL, lparen);
    if (fn_node->kind == ND_VAR && !fn_node->var->is_local && fn_node->var->ty &&
        fn_node->var->ty->kind == TY_FUNC) {
        node->funcname = fn_node->var->name;
        node->func_ty = fn_node->var->ty;
    } else {
        node->lhs = fn_node;
    }

    int nargs = 0;
    while (!equal(tok, ")")) {
        if (nargs > 0)
            tok = skip(tok, ",");
        if (nargs >= 6)
            error_tok(tok, "too many arguments to function call (max 6)");
        node->args[nargs++] = assign(&tok, tok);
    }
    node->nargs = nargs;
    *rest = tok->next;
    return node;
}

// Parses a fallback direct call expression for undeclared or builtin identifiers
static Node *funcall(Token **rest, Token *tok) {
    Token *name_tok = tok;
    char *name = strndup_len(tok->loc, tok->len);
    Function *fn = find_func(name);

    Node *node = funcall_expr(rest, tok->next, new_node(ND_NUM, name_tok));
    node->lhs = NULL;
    node->funcname = name;
    node->func_ty = fn ? fn->ty : NULL;
    return node;
}

// Parses parenthesized expressions, identifiers, function symbols, strings, and numbers
static Node *primary(Token **rest, Token *tok) {
    if (equal(tok, "(")) {
        Node *node = expr(&tok, tok->next);
        *rest = skip(tok, ")");
        return node;
    }

    if (tok->kind == TK_IDENT) {
        VarScope *vs = find_var_scope(tok);
        if (vs && vs->has_enum) {
            *rest = tok->next;
            return new_num(vs->enum_val, tok);
        }
        if (vs && vs->var) {
            *rest = tok->next;
            return new_var_node(vs->var, tok);
        }

        char *name = strndup_len(tok->loc, tok->len);
        Function *fn = find_func(name);
        if (fn) {
            *rest = tok->next;
            return new_var_node(func_to_var(fn), tok);
        }

        if (equal(tok->next, "("))
            return funcall(rest, tok);

        error_tok(tok, "undefined variable");
        return NULL;
    }

    if (tok->kind == TK_STR) {
        Var *var = new_string_literal(tok->str, tok->ty);
        *rest = tok->next;
        return new_var_node(var, tok);
    }

    if (tok->kind == TK_NUM) {
        Node *node = new_num(tok->val, tok);
        *rest = tok->next;
        return node;
    }

    error_tok(tok, "expected an expression");
    return NULL;
}

// Allocates local variables for each parameter in exact declaration order
static void create_param_lvars(Function *fn, Type *param_ty) {
    int i = 0;
    for (Type *ty = param_ty; ty; ty = ty->next) {
        if (!ty->name)
            error("omitted parameter name in function definition");
        if (i >= 6)
            error_tok(ty->name, "too many function parameters (max 6)");
        fn->params[i++] = new_lvar(ty->name, ty);
    }
    fn->nparams = i;
}

// Assigns negative %rbp stack offsets to all locals and parameters in fn
static void assign_lvar_offsets(Function *fn) {
    long offset = 0;
    for (Var *v = fn->locals; v; v = v->next) {
        int align = v->ty->align > 0 ? v->ty->align : 1;
        long aligned = align_to((int)offset, align);
        if (aligned < offset || aligned > INT_MAX - v->ty->size)
            error("stack frame size overflow in function %s", fn->name);
        offset = aligned + v->ty->size;
        v->offset = -(int)offset;
    }
    fn->stack_size = align_to((int)offset, 16);
}

// compound-body = (typedef | declaration | stmt)* "}"
static Node *compound_body(Token **rest, Token *tok, Token *start) {
    Node head;
    head.next = NULL;
    Node *cur = &head;

    while (!equal(tok, "}")) {
        if (tok->kind == TK_EOF)
            error_tok(tok, "unexpected end of file before '}'");
        if (is_typename(tok)) {
            VarAttr attr;
            Type *basety = declspec(&tok, tok, &attr);
            if (attr.is_typedef) {
                tok = parse_typedef(tok, basety);
                continue;
            }
            if (consume(&tok, tok, ";"))
                continue;
            if (attr.is_static) {
                Token *name_tok = NULL;
                Type *ty = declarator(&tok, tok, basety, &name_tok, false);
                char *label = new_unique_label("static");
                Var *v = new_gvar(NULL, label, (int)strlen(label), ty, true);
                v->is_static = true;
                push_scope(name_tok->loc, name_tok->len)->var = v;
                if (consume(&tok, tok, "="))
                    gvar_initializer(&tok, tok, v);
                if (v->ty->size < 0)
                    error_tok(name_tok, "variable has incomplete type");
                tok = skip(tok, ";");
                continue;
            }
            cur = cur->next = declaration(&tok, tok, basety);
        } else {
            cur = cur->next = stmt(&tok, tok);
        }
        add_type(cur);
    }

    *rest = tok->next;
    Node *node = new_node(ND_BLOCK, start);
    node->body = head.next;
    return node;
}

static Function *parse_function(Token **rest, Token *tok, Token *name_tok, Type *ty, VarAttr *attr) {
    if (ty->return_ty->kind == TY_STRUCT || ty->return_ty->kind == TY_UNION)
        error_tok(name_tok, "returning struct/union by value is not supported yet");

    char *name = strndup_len(name_tok->loc, name_tok->len);
    if (find_var_scope_current(name_tok))
        error_tok(name_tok, "symbol '%s' already declared in file scope", name);

    Function *existing = find_func(name);
    bool is_def = !consume(&tok, tok, ";");

    if (existing && is_def && existing->is_definition)
        error_tok(name_tok, "redefinition of function '%s'", name);

    Function *fn;
    if (existing) {
        fn = existing;
        fn->ty = ty;
        if (attr && attr->is_static)
            fn->is_static = true;
    } else {
        fn = xcalloc(1, sizeof(Function));
        fn->name = name;
        fn->ty = ty;
        fn->is_static = attr ? attr->is_static : false;
        fn->next = functions;
        functions = fn;
    }

    if (!is_def) {
        *rest = tok;
        return fn;
    }

    for (Type *p = ty->params; p; p = p->next) {
        if (!p->name)
            error_tok(tok, "omitted parameter name in function definition");
    }

    fn->is_definition = true;
    fn->is_variadic = ty->is_variadic;
    locals = NULL;
    locals_tail = &locals;

    enter_scope();
    create_param_lvars(fn, ty->params);
    if (fn->is_variadic)
        fn->va_area = new_anon_lvar(array_of(ty_char, 48));

    char *prev_fn_name = current_fn_name;
    current_fn_name = fn->name;

    Token *lbrace = tok;
    tok = skip(tok, "{");
    fn->body = compound_body(rest, tok, lbrace);
    leave_scope();

    current_fn_name = prev_fn_name;
    fn->locals = locals;
    add_type(fn->body);
    assign_lvar_offsets(fn);
    return fn;
}

static void apply_global_init(Var *v, Node *init) {
    add_type(init);

    if (is_integer(v->ty)) {
        if (init->kind != ND_NUM)
            error_tok(init->tok, "global initializer is not a compile-time constant");
        v->has_init_val = true;
        v->init_val = init->val;
        return;
    }

    if (v->ty->kind == TY_PTR) {
        if (init->kind == ND_NUM && init->val == 0) {
            v->has_init_val = true;
            v->init_val = 0;
            return;
        }
        if (init->kind == ND_VAR && !init->var->is_local &&
            (init->var->ty->kind == TY_ARRAY || init->var->ty->kind == TY_FUNC)) {
            v->has_init_val = true;
            v->init_label = init->var->name;
            return;
        }
        if (init->kind == ND_ADDR && init->lhs->kind == ND_VAR && !init->lhs->var->is_local) {
            v->has_init_val = true;
            v->init_label = init->lhs->var->name;
            return;
        }
        error_tok(init->tok, "unsupported global pointer initializer");
    }

    if (v->ty->kind == TY_ARRAY && v->ty->base->kind == TY_CHAR &&
        init->kind == ND_VAR && init->var->init_data) {
        v->init_data = xcalloc(1, (size_t)v->ty->size);
        int copy_len = init->var->ty->size < v->ty->size ? init->var->ty->size : v->ty->size;
        memcpy(v->init_data, init->var->init_data, (size_t)copy_len);
        return;
    }

    error_tok(init->tok, "unsupported global initializer");
}

static void write_buf(char *buf, long val, int sz) {
    if (sz == 1) {
        buf[0] = (char)(val & 0xff);
    } else if (sz == 2) {
        buf[0] = (char)(val & 0xff);
        buf[1] = (char)((val >> 8) & 0xff);
    } else {
        for (int i = 0; i < sz; i++)
            buf[i] = (char)((val >> (i * 8)) & 0xff);
    }
}

static void gvar_init_val(char *buf, Relocation **rel_tail, int offset, Type *ty, Node *init) {
    add_type(init);
    while (init->kind == ND_CAST)
        init = init->lhs;

    if (is_integer(ty)) {
        if (init->kind != ND_NUM)
            error_tok(init->tok, "global initializer is not a compile-time constant");
        write_buf(buf + offset, init->val, ty->size);
        return;
    }

    if (ty->kind == TY_PTR) {
        if (init->kind == ND_NUM && init->val == 0)
            return;
        char *label = NULL;
        if (init->kind == ND_VAR && !init->var->is_local &&
            (init->var->ty->kind == TY_ARRAY || init->var->ty->kind == TY_FUNC))
            label = init->var->name;
        else if (init->kind == ND_ADDR && init->lhs->kind == ND_VAR && !init->lhs->var->is_local)
            label = init->lhs->var->name;
        else
            error_tok(init->tok, "unsupported global pointer initializer");

        Relocation *r = xcalloc(1, sizeof(Relocation));
        r->offset = offset;
        r->label = label;
        r->addend = 0;
        *rel_tail = r;
        return;
    }

    error_tok(init->tok, "unsupported global initializer");
}

static void gvar_initializer(Token **rest, Token *tok, Var *v) {
    if (!equal(tok, "{")) {
        Node *init = assign(rest, tok);
        while (init->kind == ND_CAST)
            init = init->lhs;
        apply_global_init(v, init);
        return;
    }

    tok = skip(tok, "{");

    if (v->ty->kind == TY_ARRAY) {
        typedef struct InitElem InitElem;
        struct InitElem {
            InitElem *next;
            Node *node;
        };
        InitElem head;
        head.next = NULL;
        InitElem *cur = &head;
        int count = 0;

        while (!equal(tok, "}")) {
            if (count > 0) {
                tok = skip(tok, ",");
                if (equal(tok, "}"))
                    break;
            }
            InitElem *el = xcalloc(1, sizeof(InitElem));
            el->node = assign(&tok, tok);
            cur = cur->next = el;
            count++;
        }
        tok = skip(tok, "}");

        if (v->ty->array_len < 0) {
            if (count == 0)
                error_tok(tok, "empty unsized array initializer");
            v->ty->array_len = count;
            v->ty->size = count * v->ty->base->size;
        }
        if (count > v->ty->array_len)
            error_tok(tok, "excess elements in array initializer");

        v->init_data = xcalloc(1, (size_t)v->ty->size);
        Relocation *rel_head = NULL;
        Relocation **rel_tail = &rel_head;
        int idx = 0;
        for (InitElem *el = head.next; el; el = el->next, idx++) {
            gvar_init_val(v->init_data, rel_tail, idx * v->ty->base->size, v->ty->base, el->node);
            while (*rel_tail)
                rel_tail = &(*rel_tail)->next;
        }
        v->rel = rel_head;
        *rest = tok;
        return;
    }

    if (v->ty->kind == TY_STRUCT) {
        v->init_data = xcalloc(1, (size_t)v->ty->size);
        Relocation *rel_head = NULL;
        Relocation **rel_tail = &rel_head;
        Member *mem = v->ty->members;
        bool first = true;

        while (!equal(tok, "}")) {
            if (!first) {
                tok = skip(tok, ",");
                if (equal(tok, "}"))
                    break;
            }
            first = false;

            if (equal(tok, ".")) {
                tok = tok->next;
                if (tok->kind != TK_IDENT)
                    error_tok(tok, "expected member name in designated initializer");
                Member *found = NULL;
                for (Member *m = v->ty->members; m; m = m->next) {
                    if (m->name->len == tok->len && memcmp(m->name->loc, tok->loc, (size_t)tok->len) == 0) {
                        found = m;
                        break;
                    }
                }
                if (!found)
                    error_tok(tok, "no such member in struct");
                mem = found;
                tok = skip(tok->next, "=");
            }

            if (!mem)
                error_tok(tok, "excess elements in struct initializer");

            Node *val = assign(&tok, tok);
            gvar_init_val(v->init_data, rel_tail, mem->offset, mem->ty, val);
            while (*rel_tail)
                rel_tail = &(*rel_tail)->next;
            mem = mem->next;
        }
        v->rel = rel_head;
        *rest = skip(tok, "}");
        return;
    }

    error_tok(tok, "unsupported brace initializer");
}

static void parse_global_var(Token **rest, Token *tok, Type *basety, Token *first_name, Type *first_ty, VarAttr *attr) {
    Token *name_tok = first_name;
    Type *ty = first_ty;

    for (int i = 0;; i++) {
        if (i > 0) {
            tok = skip(tok, ",");
            ty = declarator(&tok, tok, basety, &name_tok, false);
        }
        if (ty->kind == TY_VOID)
            error_tok(name_tok, "global variable declared void");
        if (ty->kind == TY_FUNC)
            error_tok(name_tok, "unexpected function declarator in variable list");

        char *name = strndup_len(name_tok->loc, name_tok->len);
        VarScope *existing_vs = find_var_scope_current(name_tok);
        Var *v;
        if (existing_vs && existing_vs->var && (existing_vs->var->is_extern || (attr && attr->is_extern))) {
            v = existing_vs->var;
            if (!attr || !attr->is_extern)
                v->is_extern = false;
            if (attr && attr->is_static)
                v->is_static = true;
        } else {
            v = new_gvar(name_tok, name, name_tok->len, ty, false);
            v->is_static = attr ? attr->is_static : false;
            v->is_extern = attr ? attr->is_extern : false;
        }

        if (consume(&tok, tok, "=")) {
            gvar_initializer(&tok, tok, v);
        }

        if (v->ty->size < 0)
            error_tok(name_tok, "global variable has incomplete type");

        if (consume(&tok, tok, ";"))
            break;
    }

    *rest = tok;
}

// Parse an entire translation unit into globals and functions
Program *parse(Token *tok) {
    globals = NULL;
    globals_tail = &globals;
    functions = NULL;
    parse_depth = 0;
    str_seq = 0;
    label_id = 0;
    brk_label = NULL;
    cont_label = NULL;
    current_switch = NULL;

    scope = xcalloc(1, sizeof(Scope));

    Function head;
    head.next = NULL;
    Function *cur = &head;

    while (tok->kind != TK_EOF) {
        VarAttr attr;
        Type *basety = declspec(&tok, tok, &attr);

        if (attr.is_typedef) {
            tok = parse_typedef(tok, basety);
            continue;
        }

        if (consume(&tok, tok, ";"))
            continue;

        Token *name_tok = NULL;
        Type *ty = declarator(&tok, tok, basety, &name_tok, false);

        if (ty->kind == TY_FUNC) {
            Function *fn = parse_function(&tok, tok, name_tok, ty, &attr);
            if (fn->is_definition) {
                Function *copy = xcalloc(1, sizeof(Function));
                *copy = *fn;
                copy->next = NULL;
                cur = cur->next = copy;
            }
        } else {
            parse_global_var(&tok, tok, basety, name_tok, ty, &attr);
        }
    }

    Program *prog = xcalloc(1, sizeof(Program));
    prog->globals = globals;
    prog->fns = head.next;
    return prog;
}
