#include "mibicc.h"

static int label_seq = 0;
static Function *current_fn;

static const char *argreg64_linux[] = {"%rdi", "%rsi", "%rdx", "%rcx", "%r8", "%r9"};
static const char *argreg64_win[] = {"%rcx", "%rdx", "%r8", "%r9"};

int align_to(int n, int align) {
    return (n + align - 1) / align * align;
}

static void gen_expr(Node *node, FILE *out);
static void gen_stmt(Node *node, FILE *out);

// Pushes the memory address of an lvalue onto the hardware stack
static void gen_addr(Node *node, FILE *out) {
    switch (node->kind) {
    case ND_VAR:
        fprintf(out, "  lea %d(%%rbp), %%rax\n", node->var->offset);
        fprintf(out, "  push %%rax\n");
        return;
    case ND_DEREF:
        gen_expr(node->lhs, out);
        return;
    default:
        error_tok(node->tok, "not an lvalue");
    }
}

// Dereferences top-of-stack address unless ty is an array (array-to-pointer decay)
static void load(Type *ty, FILE *out) {
    if (ty->kind == TY_ARRAY)
        return;
    fprintf(out, "  pop %%rax\n");
    fprintf(out, "  mov (%%rax), %%rax\n");
    fprintf(out, "  push %%rax\n");
}

// Pops RHS value and LHS address, stores value, and leaves value on stack
static void store(FILE *out) {
    fprintf(out, "  pop %%rdi\n");
    fprintf(out, "  pop %%rax\n");
    fprintf(out, "  mov %%rdi, (%%rax)\n");
    fprintf(out, "  push %%rdi\n");
}

static void emit_win_call(Node *node, int alloc_bytes, FILE *out) {
    fprintf(out, "  sub $%d, %%rsp\n", alloc_bytes);
    if (node->nargs >= 5)
        fprintf(out, "  mov %%r10, 32(%%rsp)\n");
    if (node->nargs == 6)
        fprintf(out, "  mov %%r11, 40(%%rsp)\n");
    fprintf(out, "  call %s\n", node->funcname);
    fprintf(out, "  add $%d, %%rsp\n", alloc_bytes);
}

static void gen_expr(Node *node, FILE *out) {
    switch (node->kind) {
    case ND_NUM:
        fprintf(out, "  push $%ld\n", node->val);
        return;

    case ND_VAR:
        gen_addr(node, out);
        load(node->ty, out);
        return;

    case ND_ASSIGN:
        gen_addr(node->lhs, out);
        gen_expr(node->rhs, out);
        store(out);
        return;

    case ND_NEG:
        gen_expr(node->lhs, out);
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  neg %%rax\n");
        fprintf(out, "  push %%rax\n");
        return;

    case ND_ADDR:
        gen_addr(node->lhs, out);
        return;

    case ND_DEREF:
        gen_expr(node->lhs, out);
        load(node->ty, out);
        return;

    case ND_FUNCALL: {
        for (int i = 0; i < node->nargs; i++)
            gen_expr(node->args[i], out);

        int seq = label_seq++;

        if (target_os == TARGET_LINUX) {
            for (int i = node->nargs - 1; i >= 0; i--)
                fprintf(out, "  pop %s\n", argreg64_linux[i]);

            fprintf(out, "  test $15, %%rsp\n");
            fprintf(out, "  jnz .L.call.align.%d\n", seq);
            fprintf(out, "  mov $0, %%al\n");
            fprintf(out, "  call %s\n", node->funcname);
            fprintf(out, "  jmp .L.call.end.%d\n", seq);
            fprintf(out, ".L.call.align.%d:\n", seq);
            fprintf(out, "  sub $8, %%rsp\n");
            fprintf(out, "  mov $0, %%al\n");
            fprintf(out, "  call %s\n", node->funcname);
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
        fprintf(out, "  cqo\n");
        fprintf(out, "  idiv %%rdi\n");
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
        fprintf(out, "  setl %%al\n");
        fprintf(out, "  movzb %%al, %%rax\n");
        break;
    case ND_LE:
        fprintf(out, "  cmp %%rdi, %%rax\n");
        fprintf(out, "  setle %%al\n");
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
        int seq = label_seq++;
        fprintf(out, ".L.begin.%d:\n", seq);
        gen_expr(node->cond, out);
        fprintf(out, "  pop %%rax\n");
        fprintf(out, "  cmp $0, %%rax\n");
        fprintf(out, "  je .L.end.%d\n", seq);
        gen_stmt(node->then, out);
        fprintf(out, "  jmp .L.begin.%d\n", seq);
        fprintf(out, ".L.end.%d:\n", seq);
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
            fprintf(out, "  je .L.end.%d\n", seq);
        }
        gen_stmt(node->then, out);
        if (node->inc) {
            gen_expr(node->inc, out);
            fprintf(out, "  pop %%rax\n");
        }
        fprintf(out, "  jmp .L.begin.%d\n", seq);
        fprintf(out, ".L.end.%d:\n", seq);
        return;
    }

    default:
        error("unknown statement kind");
    }
}

static void store_params(Function *fn, FILE *out) {
    for (int i = 0; i < fn->nparams; i++) {
        Var *param = fn->params[i];
        if (target_os == TARGET_LINUX) {
            fprintf(out, "  mov %s, %d(%%rbp)\n", argreg64_linux[i], param->offset);
        } else if (target_os == TARGET_WINDOWS) {
            if (i < 4) {
                fprintf(out, "  mov %s, %d(%%rbp)\n", argreg64_win[i], param->offset);
            } else {
                int caller_offset = (i == 4) ? 48 : 56;
                fprintf(out, "  mov %d(%%rbp), %%rax\n", caller_offset);
                fprintf(out, "  mov %%rax, %d(%%rbp)\n", param->offset);
            }
        }
    }
}

void codegen(Function *prog, FILE *out) {
    for (Function *fn = prog; fn; fn = fn->next) {
        if (!fn->is_definition)
            continue;

        current_fn = fn;

        fprintf(out, "  .globl %s\n", fn->name);
        fprintf(out, "%s:\n", fn->name);

        // Prologue
        fprintf(out, "  push %%rbp\n");
        fprintf(out, "  mov %%rsp, %%rbp\n");
        if (fn->stack_size > 0)
            fprintf(out, "  sub $%d, %%rsp\n", fn->stack_size);

        // Copy incoming register / stack parameters to local slots
        store_params(fn, out);

        // Emit body
        gen_stmt(fn->body, out);

        // Default return value (0) if control reaches end of function
        fprintf(out, "  mov $0, %%rax\n");

        // Epilogue
        fprintf(out, ".L.return.%s:\n", fn->name);
        fprintf(out, "  mov %%rbp, %%rsp\n");
        fprintf(out, "  pop %%rbp\n");
        fprintf(out, "  ret\n\n");
    }

    if (target_os == TARGET_LINUX)
        fprintf(out, ".section .note.GNU-stack,\"\",@progbits\n");
}
