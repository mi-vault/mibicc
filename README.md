# mibicc

A tiny C99 compiler written in C, targeting both x86-64 Linux (System V AMD64 ABI) and Windows (Microsoft x64 ABI).

[![CI](https://github.com/mi-vault/mibicc/actions/workflows/ci.yml/badge.svg)](https://github.com/mi-vault/mibicc/actions/workflows/ci.yml)
![Target](https://img.shields.io/badge/target-x86--64%20Linux%20%7C%20Windows-blue)
![Standard](https://img.shields.io/badge/C%20Standard-C99-orange)
![License](https://img.shields.io/badge/license-MIT-green)

`mibicc` is an educational, dependency-free C compiler designed to be clean, readable, and incrementally verifiable. Unlike many hobby compilers that are hardcoded to the Linux System V ABI, `mibicc` supports target selection for both Linux and Windows environments.

Detailed architectural decisions, edge cases, and learnings are documented in the [Lab Notebook](DEVLOG.md). For a beginner-friendly walkthrough of how tokens, ASTs, memory, and assembly work together inside `mibicc`, see [How `mibicc` Works](HOW_IT_WORKS.md).

## Architecture

```
[ Source C File / stdin / -e ]
        │
        ▼
   [ tokenize.c ]  (Lexing, comments, multi-line caret diagnostics)
        │
        ▼
   [ preprocess.c ] (#include, #define macros, #if/#ifdef conditionals)
        │
        ▼
   [ parse.c ]     (Recursive descent AST, lexical scopes, function defs)
        │
        ▼
   [ type.c ]      (Bottom-up type propagation & pointer scaling)
        │
        ▼
   [ codegen.c ]   (Stack-machine x86-64 emission)
        │
        ├──> x86-64 Linux (System V ABI)
        └──> x86-64 Windows (Microsoft x64 ABI)
        │
        ▼
   [ as / gcc / clang ] -> Native Executable
```

## Features

- **Dependency-Free**: Pure C99 using only standard headers (`stdio.h`, `stdlib.h`, `string.h`, `ctype.h`, `errno.h`, `limits.h`).
- **Modular Codebase**: Split cleanly across `src/mibicc.h`, `tokenize.c`, `preprocess.c`, `parse.c`, `type.c`, `codegen.c`, and `main.c`.
- **Full C Function Definitions & Calls**: Recursive functions, `void`, forward declarations, pointer returns, and up to 6 parameters on both Linux and Windows ABIs.
- **Lexical Block Scoping**: Nested `{ ... }` shadowing and loop-scoped `for (int i = 0; ...)` variables.
- **File & CLI Input**: Compile `.c` files (`./mibicc file.c -o out.s`), `stdin` (`-`), or inline snippets (`-e "..."`).
- **Visual Diagnostics**: File, line-number, and `^` caret error pointers across multi-line files.

## Usage

```bash
# Compile a C source file to x86-64 assembly
./mibicc program.c -o out.s

# Compile an inline multi-function C snippet
./mibicc -e "int fib(int n) { if (n <= 1) return n; return fib(n-1) + fib(n-2); } int main(void) { return fib(10); }" -o out.s

# Compile from stdin
echo "int main(void) { return 42; }" | ./mibicc - -o out.s

# Specify a target ABI explicitly
./mibicc --target=linux program.c -o out.s
./mibicc --target=windows program.c -o out.s

# Assemble and link with GCC or Clang
gcc -static -o out out.s
./out
echo $?  # Outputs the evaluated result
```

## Roadmap

- [x] **Step 1:** Integer constants and process exit codes (`mov $N, %rax; ret`)
- [x] **Step 2:** Basic arithmetic (`+`, `-`)
- [x] **Step 3:** Tokenizer with whitespace handling and visual caret diagnostics
- [x] **Step 4:** Operator precedence (`*`, `/`, nested parentheses) & cross-platform targets
- [x] **Step 5:** Unary operators (`+`, `-`)
- [x] **Step 6:** Equality and relational comparisons (`==`, `!=`, `<`, `<=`, `>`, `>=`)
- [x] **Step 7:** Local variables and assignment
- [x] **Step 8:** Statements and semicolons (`return`, multi-letter identifiers)
- [x] **Step 9:** Control flow (`if`/`else`, `while`, `for`)
- [x] **Step 10:** Block statements `{ ... }`
- [x] **Step 11:** Function calls with System V and Windows x64 calling conventions
- [x] **Step 12:** Pointer operations and dereferencing (`&`, `*`)
- [x] **Step 13:** Pointer arithmetic and arrays (`int`, `[]`, `sizeof`)
- [x] **Step 14:** Function definitions, lexical scoping, file I/O, and modularization
- [x] **Step 15:** Global variables, `char` type, and string literals
- [x] **Step 16:** Structs, unions, and typedefs
- [x] **Step 17:** Logical operators (`!`, `&&`, `||`), `switch`/`break`/`continue`, `enum`, `++`/`--`, `+=`, `?:`
- [x] **Step 18a:** Preprocessor (`#include`, `#define`, `#if`/`#ifdef`), explicit casts, and integer widths (`_Bool`, `short`, `long`, `unsigned`)
- [x] **Step 18b:** Self-hosting (`mibicc` compiling `mibicc` to a byte-identical Stage 3 fixed point)
- [x] **Step 19:** `do-while`, local aggregate & designated initializers, function pointers, and C99 preprocessor upgrades (`#`, `##`, `__VA_ARGS__`, `__FILE__`, `__LINE__`, `#pragma once`)

## Building and Testing

Prerequisites: A standard C compiler (`gcc` or `clang`) and `make`.

```bash
# Build mibicc
make

# Run the test suite
make test

# Verify self-hosting (Stage 2 vs Stage 3 identical assembly)
make selfhost
```

### Optional: report results to TestBench

With [TestBench](https://github.com/mi-vault/testbench) running, the suite can
report every run there (`testbench_report.py`, stdlib-only, best-effort — it
can never break or slow down `make test`). Failures are sent immediately
(each enqueues a `test.failed` alert); passes are sent as one summary record
at flush.

```bash
export TESTBENCH_URL=http://127.0.0.1:8080        # or your deployed instance
export TESTBENCH_INGEST_TOKEN=tb_ing_...           # from TestBench admin API
make test
```

Unset both variables and the suite behaves exactly as before. Note: inside
WSL, `127.0.0.1` on the Windows side is usually unreachable (NAT mode) —
point `TESTBENCH_URL` at the gateway IP (`ip route show default`) or run
TestBench inside WSL.

## Contributing & Feedback

Ideas, bug reports, forks, and pull requests are welcome! See [CONTRIBUTING.md](CONTRIBUTING.md) for how to get started, or open a suggestion using the GitHub issue templates.

## PowerShell Quick Runner (Windows + WSL)

To compile and run C code directly from PowerShell in one command (using `mibicc` + `gcc` inside WSL):

```powershell
# Quick one-liner (auto-wraps statements inside main if omitted)
.\mibicc.ps1 -e 'printf("hello %d\n", 20 + 22); return 0;'

# Compile and run a .c file
.\mibicc.ps1 program.c

# Interactive mode (type C code, press Enter on an empty line to run)
.\mibicc.ps1

# Inspect generated assembly instead of running
.\mibicc.ps1 -Target windows -Asm -e 'int add(int a, int b) { return a + b; }'
```

## License

MIT
