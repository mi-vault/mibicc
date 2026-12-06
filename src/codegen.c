#include "mibicc.h"
#include <limits.h>
#include <string.h>

static int label_seq = 0;
static Function *current_fn;

static const char *argreg8_linux[]  = {"%dil", "%sil", "%dl", "%cl", "%r8b", "%r9b"};
static const char *argreg16_linux[] = {"%di", "%si", "%dx", "%cx", "%r8w", "%r9w"};
static const char *argreg64_linux[] = {"%rdi", "%rsi", "%rdx", "%rcx", "%r8", "%r9"};
static const char *argreg8_win[]    = {"%cl", "%dl", "%r8b", "%r9b"};
static const char *argreg16_win[]   = {"%cx", "%dx", "%r8w", "%r9w"};
static const char *argreg64_win[]   = {"%rcx", "%rdx", "%r8", "%r9"};

int align_to(int n, int align) {
    return (n + align - 1) / align * align;
}

static void gen_expr(Node *node, FILE *out);
static void gen_stmt(Node *node, FILE *out);

// Pushes the memory address of an lvalue onto the hardware stack
static void gen_addr(Node *node, FILE *out) {
    switch (node->kind) {
    case ND_VAR:
        if (node->var->is_local)
            fprintf(out, "  lea %d(%%rbp), %%rax\n", node->var->offset);
        else
            fprintf(out, "  lea %s(%%rip), %%rax\n", node->var->name);
        fprintf(out, "  push %%rax\n");
        return;
    case ND_DEREF:
        gen_expr(node->lhs, out);
        return;
    case ND_MEMBER:
        gen_addr(node->lhs, out);
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  add $%d, %%rax\n", node->member->offset);
        fprintf(out, "  push %%rax\n");
        return;
    default:
        error_tok(node->tok, "not an lvalue");
    }
}

// Dereferences top-of-stack address unless ty is an aggregate (array/struct/union)
static void load(Type *ty, FILE *out) {
    if (ty->kind == TY_ARRAY || ty->kind == TY_STRUCT || ty->kind == TY_UNION || ty->kind == TY_FUNC)
        return;

    fprintf(out, "  pop %%rax\n");
    if (ty->size == 1)
        fprintf(out, "  %s (%%rax), %%rax\n", ty->is_unsigned ? "movzbq" : "movsbq");
    else if (ty->size == 2)
        fprintf(out, "  %s (%%rax), %%rax\n", ty->is_unsigned ? "movzwq" : "movswq");
    else
        fprintf(out, "  mov (%%rax), %%rax\n");
    fprintf(out, "  push %%rax\n");
}

// Pops RHS value and LHS address, stores value with width ty->size, and leaves result on stack
static void store(Type *ty, FILE *out) {
    if (ty->kind == TY_STRUCT || ty->kind == TY_UNION) {
        fprintf(out, "  pop %%rsi\n");
        fprintf(out, "  pop %%rdi\n");
        fprintf(out, "  push %%rdi\n");
        fprintf(out, "  mov $%d, %%rcx\n", ty->size);
        fprintf(out, "  rep movsb\n");
        return;
    }

    fprintf(out, "  pop %%rdi\n");
    fprintf(out, "  pop %%rax\n");
    if (ty->kind == TY_BOOL) {
        fprintf(out, "  cmp $0, %%rdi\n");
        fprintf(out, "  setne %%dil\n");
        fprintf(out, "  movzbq %%dil, %%rdi\n");
        fprintf(out, "  mov %%dil, (%%rax)\n");
    } else if (ty->size == 1) {
        fprintf(out, "  mov %%dil, (%%rax)\n");
        fprintf(out, "  %s %%dil, %%rdi\n", ty->is_unsigned ? "movzbq" : "movsbq");
    } else if (ty->size == 2) {
        fprintf(out, "  mov %%di, (%%rax)\n");
        fprintf(out, "  %s %%di, %%rdi\n", ty->is_unsigned ? "movzwq" : "movswq");
    } else {
        fprintf(out, "  mov %%rdi, (%%rax)\n");
    }
    fprintf(out, "  push %%rdi\n");
}

static void emit_cast(Type *to, FILE *out) {
    if (to->kind == TY_VOID)
        return;

    if (to->kind == TY_BOOL) {
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  cmp $0, %%rax\n");
        fprintf(out, "  setne %%al\n");
        fprintf(out, "  movzbq %%al, %%rax\n");
        fprintf(out, "  push %%rax\n");
        return;
    }

    if (to->size == 1) {
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  %s %%al, %%rax\n", to->is_unsigned ? "movzbq" : "movsbq");
        fprintf(out, "  push %%rax\n");
    } else if (to->size == 2) {
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  %s %%ax, %%rax\n", to->is_unsigned ? "movzwq" : "movswq");
        fprintf(out, "  push %%rax\n");
    }
}

static void emit_win_call(Node *node, int alloc_bytes, FILE *out) {
    fprintf(out, "  sub $%d, %%rsp\n", alloc_bytes);
    if (node->nargs >= 5)
        fprintf(out, "  mov %%r10, 32(%%rsp)\n");
    if (node->nargs == 6)
        fprintf(out, "  mov %%r11, 40(%%rsp)\n");
    if (node->funcname)
        fprintf(out, "  call %s\n", node->funcname);
    else
        fprintf(out, "  call *%%rax\n");
    fprintf(out, "  add $%d, %%rsp\n", alloc_bytes);
}

static void gen_expr(Node *node, FILE *out) {
    switch (node->kind) {
    case ND_NUM:
        if (node->val >= INT_MIN && node->val <= INT_MAX) {
            fprintf(out, "  push $%ld\n", node->val);
        } else {
            fprintf(out, "  movabs $%ld, %%rax\n", node->val);
            fprintf(out, "  push %%rax\n");
        }
        return;

    case ND_VAR:
    case ND_MEMBER:
        gen_addr(node, out);
        load(node->ty, out);
        return;

    case ND_ASSIGN:
        gen_addr(node->lhs, out);
        gen_expr(node->rhs, out);
        store(node->ty, out);
        return;

    case ND_NEG:
        gen_expr(node->lhs, out);
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  neg %%rax\n");
        fprintf(out, "  push %%rax\n");
        return;

    case ND_BITNOT:
        gen_expr(node->lhs, out);
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  not %%rax\n");
        fprintf(out, "  push %%rax\n");
        return;

    case ND_NOT:
        gen_expr(node->lhs, out);
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  cmp $0, %%rax\n");
        fprintf(out, "  sete %%al\n");
        fprintf(out, "  movzb %%al, %%rax\n");
        fprintf(out, "  push %%rax\n");
        return;

    case ND_LOGAND: {
        int seq = label_seq++;
        gen_expr(node->lhs, out);
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  cmp $0, %%rax\n");
        fprintf(out, "  je .L.false.%d\n", seq);
        gen_expr(node->rhs, out);
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  cmp $0, %%rax\n");
        fprintf(out, "  je .L.false.%d\n", seq);
        fprintf(out, "  push $1\n");
        fprintf(out, "  jmp .L.end.%d\n", seq);
        fprintf(out, ".L.false.%d:\n", seq);
        fprintf(out, "  push $0\n");
        fprintf(out, ".L.end.%d:\n", seq);
        return;
    }

    case ND_LOGOR: {
        int seq = label_seq++;
        gen_expr(node->lhs, out);
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  cmp $0, %%rax\n");
        fprintf(out, "  jne .L.true.%d\n", seq);
        gen_expr(node->rhs, out);
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  cmp $0, %%rax\n");
        fprintf(out, "  jne .L.true.%d\n", seq);
        fprintf(out, "  push $0\n");
        fprintf(out, "  jmp .L.end.%d\n", seq);
        fprintf(out, ".L.true.%d:\n", seq);
        fprintf(out, "  push $1\n");
        fprintf(out, ".L.end.%d:\n", seq);
        return;
    }

    case ND_COND: {
        int seq = label_seq++;
        gen_expr(node->cond, out);
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  cmp $0, %%rax\n");
        fprintf(out, "  je .L.else.%d\n", seq);
        gen_expr(node->then, out);
        fprintf(out, "  jmp .L.end.%d\n", seq);
        fprintf(out, ".L.else.%d:\n", seq);
        gen_expr(node->els, out);
        fprintf(out, ".L.end.%d:\n", seq);
        return;
    }

    case ND_COMMA:
        gen_expr(node->lhs, out);
        fprintf(out, "  pop %%rax\n");
        gen_expr(node->rhs, out);
        return;

    case ND_ADDR:
        gen_addr(node->lhs, out);
        return;

    case ND_DEREF:
        gen_expr(node->lhs, out);
        load(node->ty, out);
        return;

    case ND_CAST:
        gen_expr(node->lhs, out);
        emit_cast(node->ty, out);
        return;

    case ND_FUNCALL: {
        if (node->funcname && strcmp(node->funcname, "__builtin_va_start") == 0 && node->nargs == 1) {
            gen_expr(node->args[0], out);
            fprintf(out, "  pop %%rax\n");
            fprintf(out, "  movl $%d, (%%rax)\n", current_fn->nparams * 8);
            fprintf(out, "  movl $48, 4(%%rax)\n");
            fprintf(out, "  lea 16(%%rbp), %%rdx\n");
            fprintf(out, "  mov %%rdx, 8(%%rax)\n");
            if (current_fn->va_area) {
                fprintf(out, "  lea %d(%%rbp), %%rdx\n", current_fn->va_area->offset);
                fprintf(out, "  mov %%rdx, 16(%%rax)\n");
            }
            fprintf(out, "  push $0\n");
            return;
        }

        if (!node->funcname)
            gen_expr(node->lhs, out);

        for (int i = 0; i < node->nargs; i++)
            gen_expr(node->args[i], out);

        int seq = label_seq++;

        if (target_os == TARGET_LINUX) {
            for (int i = node->nargs - 1; i >= 0; i--)
                fprintf(out, "  pop %s\n", argreg64_linux[i]);
            if (!node->funcname)
                fprintf(out, "  pop %%r10\n");

            fprintf(out, "  test $15, %%rsp\n");
            fprintf(out, "  jnz .L.call.align.%d\n", seq);
            fprintf(out, "  mov $0, %%al\n");
            if (node->funcname)
                fprintf(out, "  call %s\n", node->funcname);
            else
                fprintf(out, "  call *%%r10\n");
            fprintf(out, "  jmp .L.call.end.%d\n", seq);
            fprintf(out, ".L.call.align.%d:\n", seq);
            fprintf(out, "  sub $8, %%rsp\n");
            fprintf(out, "  mov $0, %%al\n");
            if (node->funcname)
                fprintf(out, "  call %s\n", node->funcname);
            else
                fprintf(out, "  call *%%r10\n");
            fprintf(out, "  add $8, %%rsp\n");
            fprintf(out, ".L.call.end.%d:\n", seq);
            fprintf(out, "  push %%rax\n");
            return;
        }

        if (target_os == TARGET_WINDOWS) {
            if (node->nargs == 6) {
                fprintf(out, "  pop %%r11\n");
                fprintf(out, "  pop %%r10\n");
            } else if (node->nargs == 5) {
                fprintf(out, "  pop %%r10\n");
            }

            int reg_args = node->nargs < 4 ? node->nargs : 4;
            for (int i = reg_args - 1; i >= 0; i--)
                fprintf(out, "  pop %s\n", argreg64_win[i]);
            if (!node->funcname)
                fprintf(out, "  pop %%rax\n");

            int shadow_bytes = (node->nargs <= 4) ? 32 : 48;

            fprintf(out, "  test $15, %%rsp\n");
            fprintf(out, "  jnz .L.call.win.align.%d\n", seq);
            emit_win_call(node, shadow_bytes, out);
            fprintf(out, "  jmp .L.call.win.end.%d\n", seq);
            fprintf(out, ".L.call.win.align.%d:\n", seq);
            emit_win_call(node, shadow_bytes + 8, out);
            fprintf(out, ".L.call.win.end.%d:\n", seq);
            fprintf(out, "  push %%rax\n");
            return;
        }

        error("unsupported target for function call");
        return;
    }

    default:
        break;
    }

    gen_expr(node->lhs, out);
    gen_expr(node->rhs, out);

    fprintf(out, "  pop %%rdi\n");
    fprintf(out, "  pop %%rax\n");

    switch (node->kind) {
    case ND_ADD:
        fprintf(out, "  add %%rdi, %%rax\n");
        break;
    case ND_SUB:
        fprintf(out, "  sub %%rdi, %%rax\n");
        break;
    case ND_MUL:
        fprintf(out, "  imul %%rdi, %%rax\n");
        break;
    case ND_DIV:
        if (node->ty->is_unsigned) {
            fprintf(out, "  xor %%rdx, %%rdx\n");
            fprintf(out, "  div %%rdi\n");
        } else {
            fprintf(out, "  cqo\n");
            fprintf(out, "  idiv %%rdi\n");
        }
        break;
    case ND_MOD:
        if (node->ty->is_unsigned) {
            fprintf(out, "  xor %%rdx, %%rdx\n");
            fprintf(out, "  div %%rdi\n");
        } else {
            fprintf(out, "  cqo\n");
            fprintf(out, "  idiv %%rdi\n");
        }
        fprintf(out, "  mov %%rdx, %%rax\n");
        break;
    case ND_BITAND:
        fprintf(out, "  and %%rdi, %%rax\n");
        break;
    case ND_BITOR:
        fprintf(out, "  or %%rdi, %%rax\n");
        break;
    case ND_BITXOR:
        fprintf(out, "  xor %%rdi, %%rax\n");
        break;
    case ND_SHL:
        fprintf(out, "  mov %%dil, %%cl\n");
        fprintf(out, "  shl %%cl, %%rax\n");
        break;
    case ND_SHR:
        fprintf(out, "  mov %%dil, %%cl\n");
        fprintf(out, "  %s %%cl, %%rax\n", node->ty->is_unsigned ? "shr" : "sar");
        break;
    case ND_EQ:
        fprintf(out, "  cmp %%rdi, %%rax\n");
        fprintf(out, "  sete %%al\n");
        fprintf(out, "  movzb %%al, %%rax\n");
        break;
    case ND_NE:
        fprintf(out, "  cmp %%rdi, %%rax\n");
        fprintf(out, "  setne %%al\n");
        fprintf(out, "  movzb %%al, %%rax\n");
        break;
    case ND_LT:
        fprintf(out, "  cmp %%rdi, %%rax\n");
        fprintf(out, "  %s %%al\n", (node->lhs->ty->is_unsigned || node->rhs->ty->is_unsigned) ? "setb" : "setl");
        fprintf(out, "  movzb %%al, %%rax\n");
        break;
    case ND_LE:
        fprintf(out, "  cmp %%rdi, %%rax\n");
        fprintf(out, "  %s %%al\n", (node->lhs->ty->is_unsigned || node->rhs->ty->is_unsigned) ? "setbe" : "setle");
        fprintf(out, "  movzb %%al, %%rax\n");
        break;
    default:
        error("unknown expression kind");
    }

    fprintf(out, "  push %%rax\n");
}

static void gen_stmt(Node *node, FILE *out) {
    switch (node->kind) {
    case ND_EXPR_STMT:
        gen_expr(node->lhs, out);
        fprintf(out, "  pop %%rax\n");
        return;

    case ND_MEMZERO:
        fprintf(out, "  lea %d(%%rbp), %%rdi\n", node->var->offset);
        fprintf(out, "  xor %%eax, %%eax\n");
        fprintf(out, "  mov $%d, %%rcx\n", node->var->ty->size);
        fprintf(out, "  rep stosb\n");
        return;

    case ND_RETURN:
        if (node->lhs) {
            gen_expr(node->lhs, out);
            fprintf(out, "  pop %%rax\n");
        }
        fprintf(out, "  jmp .L.return.%s\n", current_fn->name);
        return;

    case ND_BLOCK:
        for (Node *s = node->body; s; s = s->next)
            gen_stmt(s, out);
        return;

    case ND_IF: {
        int seq = label_seq++;
        if (node->els) {
            gen_expr(node->cond, out);
            fprintf(out, "  pop %%rax\n");
            fprintf(out, "  cmp $0, %%rax\n");
            fprintf(out, "  je .L.else.%d\n", seq);
            gen_stmt(node->then, out);
            fprintf(out, "  jmp .L.end.%d\n", seq);
            fprintf(out, ".L.else.%d:\n", seq);
            gen_stmt(node->els, out);
            fprintf(out, ".L.end.%d:\n", seq);
        } else {
            gen_expr(node->cond, out);
            fprintf(out, "  pop %%rax\n");
            fprintf(out, "  cmp $0, %%rax\n");
            fprintf(out, "  je .L.end.%d\n", seq);
            gen_stmt(node->then, out);
            fprintf(out, ".L.end.%d:\n", seq);
        }
        return;
    }

    case ND_WHILE: {
        fprintf(out, "%s:\n", node->cont_label);
        gen_expr(node->cond, out);
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  cmp $0, %%rax\n");
        fprintf(out, "  je %s\n", node->brk_label);
        gen_stmt(node->then, out);
        fprintf(out, "  jmp %s\n", node->cont_label);
        fprintf(out, "%s:\n", node->brk_label);
        return;
    }

    case ND_DO: {
        int seq = label_seq++;
        fprintf(out, ".L.begin.%d:\n", seq);
        gen_stmt(node->then, out);
        fprintf(out, "%s:\n", node->cont_label);
        gen_expr(node->cond, out);
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  cmp $0, %%rax\n");
        fprintf(out, "  jne .L.begin.%d\n", seq);
        fprintf(out, "%s:\n", node->brk_label);
        return;
    }

    case ND_FOR: {
        int seq = label_seq++;
        if (node->init) {
            if (node->init->kind == ND_BLOCK) {
                gen_stmt(node->init, out);
            } else {
                gen_expr(node->init, out);
                fprintf(out, "  pop %%rax\n");
            }
        }
        fprintf(out, ".L.begin.%d:\n", seq);
        if (node->cond) {
            gen_expr(node->cond, out);
            fprintf(out, "  pop %%rax\n");
            fprintf(out, "  cmp $0, %%rax\n");
            fprintf(out, "  je %s\n", node->brk_label);
        }
        gen_stmt(node->then, out);
        fprintf(out, "%s:\n", node->cont_label);
        if (node->inc) {
            gen_expr(node->inc, out);
            fprintf(out, "  pop %%rax\n");
        }
        fprintf(out, "  jmp .L.begin.%d\n", seq);
        fprintf(out, "%s:\n", node->brk_label);
        return;
    }

    case ND_SWITCH:
        gen_expr(node->cond, out);
        fprintf(out, "  pop %%rax\n");
        for (Node *n = node->case_next; n; n = n->case_next) {
            fprintf(out, "  mov $%ld, %%rdi\n", n->val);
            fprintf(out, "  cmp %%rdi, %%rax\n");
            fprintf(out, "  je %s\n", n->label);
        }
        if (node->default_case)
            fprintf(out, "  jmp %s\n", node->default_case->label);
        else
            fprintf(out, "  jmp %s\n", node->brk_label);
        gen_stmt(node->then, out);
        fprintf(out, "%s:\n", node->brk_label);
        return;

    case ND_CASE:
        fprintf(out, "%s:\n", node->label);
        gen_stmt(node->lhs, out);
        return;

    case ND_GOTO:
        fprintf(out, "  jmp %s\n", node->label);
        return;

    default:
        error("unknown statement kind");
    }
}

static void store_params(Function *fn, FILE *out) {
    for (int i = 0; i < fn->nparams; i++) {
        Var *param = fn->params[i];
        int sz = param->ty->size;

        if (target_os == TARGET_LINUX) {
            const char *reg = (sz == 1) ? argreg8_linux[i]
                            : (sz == 2) ? argreg16_linux[i]
                                        : argreg64_linux[i];
            fprintf(out, "  mov %s, %d(%%rbp)\n", reg, param->offset);
        } else if (target_os == TARGET_WINDOWS) {
            if (i < 4) {
                const char *reg = (sz == 1) ? argreg8_win[i]
                                : (sz == 2) ? argreg16_win[i]
                                            : argreg64_win[i];
                fprintf(out, "  mov %s, %d(%%rbp)\n", reg, param->offset);
            } else {
                int caller_offset = (i == 4) ? 48 : 56;
                fprintf(out, "  mov %d(%%rbp), %%rax\n", caller_offset);
                if (sz == 1)
                    fprintf(out, "  mov %%al, %d(%%rbp)\n", param->offset);
                else if (sz == 2)
                    fprintf(out, "  mov %%ax, %d(%%rbp)\n", param->offset);
                else
                    fprintf(out, "  mov %%rax, %d(%%rbp)\n", param->offset);
            }
        }
    }
}

static void emit_data(Program *prog, FILE *out) {
    for (Var *v = prog->globals; v; v = v->next) {
        if (v->is_extern)
            continue;
        fprintf(out, "  .data\n");
        if (!v->is_static_label && !v->is_static)
            fprintf(out, "  .globl %s\n", v->name);
        fprintf(out, "%s:\n", v->name);

        if (v->init_data) {
            Relocation *rel = v->rel;
            int pos = 0;
            while (pos < v->ty->size) {
                if (rel && rel->offset == pos) {
                    if (rel->addend)
                        fprintf(out, "  .quad %s+%ld\n", rel->label, rel->addend);
                    else
                        fprintf(out, "  .quad %s\n", rel->label);
                    rel = rel->next;
                    pos += 8;
                } else {
                    fprintf(out, "  .byte %d\n", (unsigned char)v->init_data[pos]);
                    pos++;
                }
            }
        } else if (v->has_init_val) {
            if (v->init_label)
                fprintf(out, "  .quad %s\n", v->init_label);
            else if (v->ty->size == 1)
                fprintf(out, "  .byte %ld\n", v->init_val & 0xff);
            else if (v->ty->size == 2)
                fprintf(out, "  .short %ld\n", v->init_val & 0xffff);
            else
                fprintf(out, "  .quad %ld\n", v->init_val);
        } else {
            fprintf(out, "  .zero %d\n", v->ty->size);
        }
    }
}

static void emit_text(Program *prog, FILE *out) {
    for (Function *fn = prog->fns; fn; fn = fn->next) {
        if (!fn->is_definition)
            continue;

        current_fn = fn;

        if (!fn->is_static)
            fprintf(out, "  .globl %s\n", fn->name);
        fprintf(out, "  .text\n");
        fprintf(out, "%s:\n", fn->name);

        fprintf(out, "  push %%rbp\n");
        fprintf(out, "  mov %%rsp, %%rbp\n");
        if (fn->stack_size > 0)
            fprintf(out, "  sub $%d, %%rsp\n", fn->stack_size);

        if (fn->is_variadic && fn->va_area) {
            int off = fn->va_area->offset;
            fprintf(out, "  mov %%rdi, %d(%%rbp)\n", off);
            fprintf(out, "  mov %%rsi, %d(%%rbp)\n", off + 8);
            fprintf(out, "  mov %%rdx, %d(%%rbp)\n", off + 16);
            fprintf(out, "  mov %%rcx, %d(%%rbp)\n", off + 24);
            fprintf(out, "  mov %%r8, %d(%%rbp)\n", off + 32);
            fprintf(out, "  mov %%r9, %d(%%rbp)\n", off + 40);
        }

        store_params(fn, out);

        gen_stmt(fn->body, out);

        fprintf(out, "  mov $0, %%rax\n");

        fprintf(out, ".L.return.%s:\n", fn->name);
        fprintf(out, "  mov %%rbp, %%rsp\n");
        fprintf(out, "  pop %%rbp\n");
        fprintf(out, "  ret\n\n");
    }
}

void codegen(Program *prog, FILE *out) {
    emit_data(prog, out);
    emit_text(prog, out);

    if (target_os == TARGET_LINUX)
        fprintf(out, ".section .note.GNU-stack,\"\",@progbits\n");
}
