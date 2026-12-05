# How `mibicc` Works: From C Text to Machine Code

If you want to understand what happens between typing C code in PowerShell and seeing `hello mibicc 42` print on screen, this notebook walks through every stage of `mibicc` in plain terms, tied directly to the files in `src/`.

Think of a compiler as an assembly line of four small specialists:

```text
  C source text
       │
       ▼
  1. tokenize.c    Breaks raw characters into words & symbols (Tokens)
       │
       ▼
  2. preprocess.c  Expands #include, #define macros, and #if/#ifdef conditionals
       │
       ▼
  3. parse.c       Organizes tokens into a tree of meaning (AST) + variable scopes
       │
       ▼
  4. type.c        Attaches data types (_Bool, char, short, int, long, ptr) & scales pointers
       │
       ▼
  5. codegen.c     Emits x86-64 assembly instructions (.s) for Linux or Windows
       │
       ▼
  gcc (assembler + linker only)  Turns .s into a runnable binary linked with libc
```

---

## Stage 1: The Tokenizer (`src/tokenize.c`)

When you pass C code into `mibicc`, the compiler just sees one long string of characters:

```c
int x = 40 + 2;
```

Computers cannot easily reason about raw characters, so `tokenize()` scans the string from left to right and chops it into a linked list of **Tokens**:

| Text | `TokenKind` | Meaning |
| :--- | :--- | :--- |
| `int` | `TK_RESERVED` | Type keyword |
| `x` | `TK_IDENT` | Variable name |
| `=` | `TK_RESERVED` | Punctuator |
| `40` | `TK_NUM` | Number (`val = 40`) |
| `+` | `TK_RESERVED` | Operator |
| `2` | `TK_NUM` | Number (`val = 2`) |
| `;` | `TK_RESERVED` | Statement terminator |
| *(end)* | `TK_EOF` | End of input |

### Why tokens keep `loc` and `len`
Instead of copying every word into a new string, each `Token` stores a pointer `loc` into the original source buffer and a byte length `len`. That gives `mibicc` two superpowers:
1. **Zero-copy speed:** checking if a token is `return` is just a length + `memcmp` check (`equal(tok, "return")`).
2. **Caret diagnostics:** if you make a syntax mistake, `error_tok(tok, ...)` walks backward from `tok->loc` to the start of the line, prints the line, and places a `^` right under the exact offending token.

String literals (`"hello\n"`) are the one exception: `read_string_literal()` decodes escape sequences (`\n`, `\t`, `\0`, hex `\x..`, octal `\...`) into a real byte buffer (`tok->str`) with a trailing `'\0'`.

---

## Stage 1.5: The Preprocessor (`src/preprocess.c`)

Before the parser ever sees your tokens, `preprocess()` runs a token-level pass over lines starting with `#`:
- **`#include <stdio.h>` / `#include "file.h"`:** pastes the tokens of the included header right into the stream. Standard headers like `<stdio.h>`, `<stdbool.h>`, `<stddef.h>`, `<limits.h>`, `<stdlib.h>`, and `<string.h>` are built in cleanly so they work out of the box without glibc GCC-specific extensions.
- **`#define` & `#undef`:** records object-like (`#define ANS 42`) and function-like (`#define ADD(a, b) ((a) + (b))`) macros, tracking a `HideSet` so recursive macros never loop forever.
- **`#if` / `#ifdef` / `#ifndef` / `#elif` / `#else` / `#endif`:** evaluates constant expressions (including `defined(NAME)`) and skips inactive branches.

---

## Stage 2: The Parser & AST (`src/parse.c`)

A flat list of tokens still doesn't tell us *order of operations*. In `1 + 2 * 3`, `2 * 3` has to happen before `+ 1`.

`parse()` uses **recursive descent**: each grammar rule is a C function that calls higher-precedence rules below it:
- `expr()` calls `assign()`
- `assign()` calls `conditional()` (`?:`), `logor()` (`||`), `logand()` (`&&`), `equality()` (`==`, `!=`), `relational()` (`<`, `<=`, `>`, `>=`)
- `add()` (`+`, `-`) calls `mul()` (`*`, `/`)
- `mul()` calls `unary()` (`+`, `-`, `!`, `&`, `*`, `++`, `--`, `sizeof`)
- `unary()` calls `postfix()` (`[]`, `.`, `->`, `++`, `--`)
- `postfix()` calls `primary()` (numbers, strings, variables, function calls, `(expr)`)

Because `mul()` sits *below* `add()`, `1 + 2 * 3` automatically builds this **Abstract Syntax Tree (AST)**:

```text
      ND_ADD (+)
       /      \
  ND_NUM(1)  ND_MUL (*)
              /      \
         ND_NUM(2)  ND_NUM(3)
```

### How variable names & scopes work
While parsing statements and `{ ... }` blocks, `parse.c` maintains a stack of `Scope` objects (`enter_scope()` / `leave_scope()`).
- Each `Scope` holds `vars` (local variables, `typedef` names, `enum` constants) and `tags` (`struct`/`union`/`enum` tags).
- Looking up a variable searches from the innermost `{ ... }` block outward. That's how an inner `int x = 3;` shadows an outer `int x = 7;` without overwriting it.
- Each `Function` collects every local variable and parameter into `fn->locals` so `codegen.c` knows how many bytes of stack memory to reserve.

---

## Stage 3: The Type Checker (`src/type.c`)

Before generating assembly, `add_type(node)` walks the AST bottom-up and assigns a `Type *` to every expression node:
- **Integer promotion:** `char` promotes to `int` in arithmetic (`'a' + 1` has type `int`).
- **Pointer scaling:** in `parse.c` (`new_add` / `new_sub`), if you write `p + 1` where `p` is `int *`, `mibicc` scales `1` by `sizeof(*p)` (`8` bytes), so `p + 1` actually advances `p` by `8` bytes in memory. Subtracting two pointers `p - q` divides the byte difference by `sizeof(*p)`.
- **Struct & Union layout:** `struct` fields are laid out sequentially with padding (`align_to(offset, mem->ty->align)`), while `union` fields all start at offset `0` and the union's size is the largest field's size.
- **Safety checks:** dereferencing a `void *`, assigning to an array, or taking `sizeof` of an incomplete struct fails immediately with a source caret error.

---

## Stage 4: How `mibicc` Deals with Memory (`src/codegen.c`)

This is where C becomes real x86-64 machine instructions. `mibicc` uses three regions of memory:

### 1. Global variables & string literals (`.data`)
Globals and string literals live at fixed assembly labels emitted by `emit_data()`:
- A global `int g = 42;` emits:
  ```asm
    .data
    .globl g
  g:
    .quad 42
  ```
- A string `"hello\n"` gets an anonymous label like `.L..0:` with `.byte` values ending in `0`.
- Anywhere your code uses `g` or `"hello\n"`, `gen_addr()` finds it relative to the instruction pointer:
  ```asm
  lea g(%rip), %rax
  ```

### 2. Local variables & the Stack Frame (`%rbp` and `%rsp`)
Local variables don't have permanent addresses; they live on the **hardware stack**, which grows downward in memory.

When a function starts (`emit_text()`), it sets up a frame:
```asm
push %rbp            # Save caller's base pointer
mov %rsp, %rbp       # %rbp is now our fixed anchor for this function
sub $32, %rsp        # Reserve stack_size bytes (rounded up to a multiple of 16)
```

Every local variable gets a fixed negative offset from `%rbp`:
- First `int a` -> `-8(%rbp)`
- Second `int b` -> `-16(%rbp)`
- A `char a[3]` array -> packed byte-by-byte at its own offset

When the function hits `return`, it jumps to `.L.return.<fn>`, restores `%rsp` and `%rbp`, and executes `ret`. All local variables disappear instantly when `%rsp` moves back up.

### 3. Expressions as a Stack Machine
Instead of trying to juggle 16 CPU registers across deeply nested expressions, `codegen.c` treats the hardware stack as a scratchpad:
- Every `gen_expr(node)` evaluates its expression and **pushes the result onto the stack**.
- Binary operators (`+`, `-`, `*`, `/`) evaluate `lhs`, evaluate `rhs`, then pop both:
  ```asm
  pop %rdi             # Right-hand side
  pop %rax             # Left-hand side
  add %rdi, %rax       # Compute result in %rax
  push %rax            # Leave result on top of stack
  ```
It is simple, rock-solid, and handles arbitrary nesting without running out of registers.

### 4. Addresses vs Values (`gen_addr`, `load`, `store`)
In C, the same variable `x` means two different things depending on which side of `=` it sits on:
- **Left side (`x = 5;`):** we need `x`'s **address** (`gen_addr` -> `lea -8(%rbp), %rax; push %rax`), then `store()` pops the value `5` and address, and writes it to memory:
  - 1-byte (`char`, `_Bool`): `mov %dil, (%rax)` (with `_Bool` normalizing any non-zero value to `1`)
  - 2-byte (`short`): `mov %di, (%rax)`
  - 8-byte (`int`, `long`, pointer): `mov %rdi, (%rax)`
  - `struct` / `union`: `rep movsb` copies `ty->size` bytes
- **Right side (`return x;`):** we need `x`'s **value**, so `gen_addr()` pushes the address and `load()` dereferences it:
  - 1-byte (`char`, `_Bool`): `movsbq (%rax), %rax` (signed) or `movzbq (%rax), %rax` (unsigned)
  - 2-byte (`short`): `movswq (%rax), %rax` (signed) or `movzwq (%rax), %rax` (unsigned)
  - 8-byte (`int`, `long`, pointer): `mov (%rax), %rax`
  - Explicit casts `(type)expr` emit `ND_CAST`, truncating or sign/zero-extending `%rax` to the target width.
- **Self-hosting (`make selfhost`):** `mibicc` compiles its own C99 codebase (`src/*.c`) into `mibicc2`, which compiles `src/*.c` into `mibicc3` with byte-for-byte identical assembly output.
  - Arrays and structs stay as addresses (array-to-pointer decay).

### 5. Calling Conventions (`--target=linux` vs `--target=windows`)
Functions pass arguments in different registers depending on the OS:
- **Linux (System V AMD64 ABI):** first 6 args go in `%rdi`, `%rsi`, `%rdx`, `%rcx`, `%r8`, `%r9`. Before `call`, `mibicc` sets `mov $0, %al` (required by System V for variadic functions like `printf`) and ensures `%rsp` is 16-byte aligned.
- **Windows (Microsoft x64 ABI):** first 4 args go in `%rcx`, `%rdx`, `%r8`, `%r9`, args 5 and 6 go on the stack above a mandatory 32-byte shadow space (`sub $32, %rsp`).

---

## How `mibicc.ps1` Runs Your Code from PowerShell

When you run:
```powershell
.\mibicc.ps1 -e 'printf("hello mibicc %d\n", 40 + 2); return 7;'
```
`mibicc.ps1` does **not** ask GCC to compile your C code. Instead:
1. **PowerShell** writes your snippet (wrapped in `int main(void) { ... }` if needed) to `tmp_run_<id>.c`.
2. **`./mibicc`** compiles `tmp_run_<id>.c` into x86-64 assembly `tmp_run_<id>.s`.
3. **`gcc`** only assembles `tmp_run_<id>.s` and links it against `libc` (so `printf` is resolved) into `tmp_run_<id>`.
4. **WSL** executes `./tmp_run_<id>`, prints stdout (`hello mibicc 42`) and the exit code (`Exit code: 7`), and deletes the temp files.

You can inspect the raw assembly your compiler produced at any time with:
```powershell
.\mibicc.ps1 -Asm -e 'printf("hello mibicc %d\n", 40 + 2); return 7;'
```
