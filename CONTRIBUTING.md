# Contributing to `mibicc`

Thanks for checking out `mibicc`! This project is built to stay small, readable, and easy to understand from top to bottom. Suggestions, bug reports, forks, and pull requests are all welcome.

## Getting Started

1. Clone and build:
   ```bash
   git clone https://github.com/mi-vault/mibicc.git
   cd mibicc
   make
   make test
   ```
2. Read [HOW_IT_WORKS.md](HOW_IT_WORKS.md) for a walkthrough of the 5 compiler stages (`tokenize.c` -> `preprocess.c` -> `parse.c` -> `type.c` -> `codegen.c`).

## Good Ways to Contribute or Fork

If you want to experiment or suggest improvements, here are great areas to explore:
- **More C99 features:** `do...while`, function pointers, `float`/`double` (SSE2), bitfields, variadic user functions, or `#` / `##` macro stringification and token pasting.
- **Diagnostics & developer experience:** warning flags (`-Wall`), unused variable notices, or richer type mismatch messages.
- **Codegen & optimizations:** constant folding, dead-code elimination, or register allocation instead of pure stack-machine push/pop.
- **More targets:** ARM64 (`aarch64`) backend alongside x86-64 Linux and Windows.

## Pull Request Guidelines

- Keep changes focused and readable; avoid external dependencies outside standard C99.
- Ensure `make` compiles with zero warnings under `-std=c99 -Wall -Wextra -pedantic`.
- Add test coverage in `test.sh` and verify `make test` prints `OK`.
