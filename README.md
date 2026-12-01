# mibicc

A tiny C99 compiler written in C, targeting both x86-64 Linux (System V AMD64 ABI) and Windows (Microsoft x64 ABI).

[![CI](https://github.com/mi-vault/mibicc/actions/workflows/ci.yml/badge.svg)](https://github.com/mi-vault/mibicc/actions/workflows/ci.yml)
![Target](https://img.shields.io/badge/target-x86--64%20Linux%20%7C%20Windows-blue)
![Standard](https://img.shields.io/badge/C%20Standard-C99-orange)
![License](https://img.shields.io/badge/license-MIT-green)

`mibicc` is an educational, dependency-free C compiler designed to be clean, readable, and incrementally verifiable. Unlike many hobby compilers that are hardcoded to the Linux System V ABI, `mibicc` supports target selection for both Linux and Windows environments.

Detailed architectural decisions, edge cases, and learnings are documented in the [Lab Notebook](DEVLOG.md).

## Architecture

```
[ Source C File / stdin / -e ]
        │
        ▼
   [ tokenize.c ]  (Lexing, comments, multi-line caret diagnostics)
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
- **Modular Codebase**: Split cleanly across `src/mibicc.h`, `tokenize.c`, `parse.c`, `type.c`, `codegen.c`, and `main.c`.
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
- [ ] **Step 18:** Preprocessor, casts, integer widths, and self-hosting

## Building and Testing

Prerequisites: A standard C compiler (`gcc` or `clang`) and `make`.

```bash
# Build mibicc
make

# Run the test suite
make test
```

## Live GUI

`mibicc` includes a 100% client-side web inspector in `site/` (bundled into a single standalone [`dist/index.html`](dist/index.html) that works straight from disk with zero server or npm dependencies).

```bash
# Rebuild dist/index.html after editing site/ (requires Node.js)
node scripts/build-site.mjs
```

Open `dist/index.html` in any browser to write C99 (or drop a `.c` file) and inspect tokens, typed AST nodes, stack-frame offsets, CLI flags, and Linux/Windows x64 assembly side by side.

## License

MIT
