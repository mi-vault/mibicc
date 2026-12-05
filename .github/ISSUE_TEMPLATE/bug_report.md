---
name: Bug report
about: Report a compiler bug, wrong assembly output, or crash
title: "[bug] "
labels: bug
---

## What happened?
A clear and concise description of what `mibicc` did vs. what you expected.

## Minimal C reproducer
```c
#include <stdio.h>

int main(void) {
    return 0;
}
```

## Command & environment
- Command run (e.g. `.\mibicc.ps1 ...` or `./mibicc --target=linux ...`):
- Target ABI (`linux` / `windows`):
- OS / compiler used to build `mibicc`:
