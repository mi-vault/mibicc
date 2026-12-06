# mibicc Devlog & Lab Notebook

A collection of notes, architectural decisions, "aha!" moments, and tricky edge cases encountered while incrementally building `mibicc` from scratch.

---

## 1. Dual-Target ABI Architecture (Linux System V vs. Microsoft x64)

Most educational and hobby compilers hardcode the System V AMD64 ABI (Linux/macOS) and leave Windows as an afterthought. Because development happens on a Windows machine, supporting Windows natively from the start (`--target=windows` and `--target=linux`) was a deliberate design choice.

### Key ABI Differences on x86-64:
- **Integer Argument Registers**:
  - System V AMD64: `%rdi`, `%rsi`, `%rdx`, `%rcx`, `%r8`, `%r9`
  - Microsoft x64: `%rcx`, `%rdx`, `%r8`, `%r9`
- **Shadow Space (Home Space)**:
  - Windows requires callers to allocate 32 bytes of "shadow space" on the stack immediately before issuing a `call` instruction, even if the callee takes fewer than 4 arguments.
- **Stack Alignment**:
  - Both ABIs require `%rsp` to be 16-byte aligned before the `call` instruction.

---

## 2. Edge Case: The Leading Minus CLI Flag Conflict

When implementing Step 5 (unary operators), running `./mibicc "-10 + 20"` produced a surprising error:
```
unknown option: -10 + 20
```

### The Root Cause:
The CLI argument parser looped while `argv[i][0] == '-'`. It assumed any argument beginning with a hyphen was a compiler option flag. Because negative expressions like `"-10 + 20"` also begin with a hyphen, the option parser intercepted the expression argument.

### The Solution:
Restructured argument parsing to strictly check for known option prefixes (`--target=`, `-h`, `--help`, and standard `--` terminator) rather than treating any leading `-` as a flag.

---

## 3. Infix vs. Prefix Negation

Unary `-` shares the same character as binary `-` but has distinct precedence and semantics:
- Binary `-` is left-associative with low precedence (`expr = mul ("+" mul | "-" mul)*`).
- Unary `-` is right-associative with higher precedence (`unary = ("+" | "-") unary | primary`).

### Language Comparisons:
- **SML**: Sidesteps token ambiguity entirely by using `~` for unary negation and `-` exclusively for subtraction.
- **Haskell**: Tokenizes `-` uniformly, then converts prefix occurrences to a `negate` function in the parser.
- **mibicc**: Recursive descent cleanly separates precedence levels. Unary `-` recursively calls `unary()` to generate an `ND_NEG` AST node, emitting `neg %rax` in the stack machine. This naturally supports chaining like `- - -5 + 10`.

---

## 4. Test Suite Archive & Community Insights

### The "39" Block Scope Test (Saved for Steps 7 & 10)
Suggested on r/Compilers by the community to verify variable shadowing and scope restoration in a single assertion:

```c
// Step 7/10 target assertion
int x = 3;
int y = 0;
{
    int x = 9;
    y = x;
}
return 10 * x + y; // Evaluates to 39
```
- If inner scope lookup succeeds: `y` receives `9`.
- If outer scope is properly preserved and restored: `x` evaluates to `3`.
- Final result: `10 * 3 + 9 = 39`.

### Two-Stack vs. Standard Call Stack
Discussed the tradeoffs of dual-stack machines (one stack for expression evaluation, one for call frames/locals) vs. single hardware stack. While dual stacks simplify temporary bookkeeping, adhering to the single hardware stack with `%rbp` offsets is necessary for standard C library interoperability (`printf`, `malloc`, libc).

---

## 5. Boolean Comparison Sequence & The Operand Swap Trick

Step 6 introduced comparison and relational operators (`==`, `!=`, `<`, `<=`, `>`, `>=`).

### Two-Step Comparison Pattern:
In x86-64 assembly, comparison instructions (`cmp`) update condition flags (ZF, SF, OF, CF) rather than placing a boolean 0 or 1 directly in a general-purpose register. To produce a C-standard integer 0 or 1:
```assembly
cmp %rdi, %rax     # Compare operands
setl %al           # Set %al byte to 1 if less, else 0
movzb %al, %rax    # Zero-extend byte in %al to full 64-bit %rax
```

### The Operand Swap Trick:
Instead of defining distinct AST nodes and code generation routines for greater-than (`>`) and greater-or-equal (`>=`), the parser swaps the left-hand and right-hand expressions:
- `a > b` is structurally identical to `b < a` (`ND_LT` with swapped children).
- `a >= b` is structurally identical to `b <= a` (`ND_LE` with swapped children).
This halves the required comparison node kinds and assembly instructions without altering semantics.

---

## 6. Lvalues, Variable Offsets, and Stack Frame Management

Step 7 added single-letter local variables (`a-z`), assignment (`=`), and multi-statement execution.

### Lvalue vs. Rvalue Resolution:
An lvalue represents a memory address that can be stored to, whereas an rvalue is a value computed by an expression:
- When compiling an identifier on the left of an assignment (`a = 3`), `gen_addr()` computes the variable's memory address using `lea -offset(%rbp), %rax`.
- When evaluating an identifier in an expression (`a + 2`), `gen()` calls `gen_addr()`, pops the address, and immediately dereferences it with `mov (%rax), %rax`.

### Stack Frame Alignment:
Every unique local variable allocates an 8-byte slot below the base pointer (`-8(%rbp)`, `-16(%rbp)`, etc.). To satisfy the 16-byte stack alignment mandated by both System V AMD64 and Windows x64 ABIs before potential function calls, the total local variable space is rounded up to the nearest multiple of 16:
```c
int stack_size = ((nlocals * 8) + 15) & ~15;
```

### Statement Discarding & Return Semantics:
In multi-statement programs (`stmt; stmt; ...`), every statement pushes its final result onto the stack. To prevent stack leakage across statements, all intermediate results are discarded with `pop %rax` except for the final statement, whose value remains in `%rax` as the program's exit code.

---

## 7. Architectural Models: Vertical Slicing vs. Horizontal Staging

Reflections prompted by technical discussions with fellow compiler authors in the community (notably Marc Jacob, author of `MarcJacob/C-Compiler`).

### The Two Methodologies:
- **Horizontal Staging**: Build the compiler phase-by-phase across the entire grammar before generating code (Full Tokenizer -> Full AST / Parser -> Semantic Analysis / Type Solver -> Code Generator).
  - *Advantage*: High architectural purity early on; data structures and module boundaries are designed with full foresight of standard requirements.
  - *Drawback*: Months of development before the first binary executes; codegen surprises (ABI quirks, register allocation bottlenecks) are deferred to the very end.
- **Vertical Slicing (mibicc approach)**: Build thin, end-to-end slices from source text directly to runnable machine code and execution verification, incrementally widening the supported grammar.
  - *Advantage*: Immediate feedback loop and psychological momentum; real-world ABI constraints (Windows 32-byte shadow space, System V vs MS x64 register passing) are confronted and solved at Step 1 rather than deferred.
  - *Drawback*: Refactoring tax. When fundamental abstractions evolve (e.g. adding static types or struct layouts), changes must ripple through every stage (lexer, AST, codegen) simultaneously.

### The C Declaration Grammar Revelation:
In standard C99, top-level grammar fundamentally reduces to object declarations:
```
[storage-class / typedef] [type-specifier] [declarator-list];
```
Because type definitions and object instantiations share the same declaration specifier grammar, C permits seemingly convoluted constructs where types are defined in-place during declarator evaluation:
```c
typedef enum { VAL_1, VAL_2 } array_of_anonymous_enum[25];

struct foo {
    int result;
    const char *str;
    array_of_anonymous_enum array;
} bar(int a, int b) {
    // Valid C function definition declaring return struct type simultaneously
    return (struct foo){ a + b, "valid C99", {0} };
}
```
Understanding that declarations always follow this pattern collapses what initially appears to be a fragmented parsing tree into a coherent state machine: identify the type specifier, then iterate through comma-separated declarators (pointers, identifiers, array bounds, parameter lists) until terminating at a semicolon or a function body `{`.

### The Modularity Threshold:
While keeping `mibicc` in a single translation unit (`src/main.c`) enabled rapid prototyping through Step 7, scaling past Step 10 (types, pointers, and structs) will necessitate modularizing into distinct files:
- `tokenize.c` (lexer and caret diagnostics)
- `parse.c` (recursive descent and AST construction)
- `type.c` (type checker and implicit promotions)
- `codegen.c` (ABI-specific assembly emission)

---

## 8. Return Statements, Multi-Letter Identifiers, and Epilogue Jump Optimization

Step 8 introduces explicit `return` statements (`ND_RETURN`), arbitrary-length local identifiers, and a unified function epilogue label.

### Statement Discarding vs. Explicit Return:
In C, an expression followed by a semicolon is an expression statement (`expr;`). Its evaluation produces a value that must be discarded to keep the hardware stack balanced across statements:
- For expression statements, codegen emits `pop %rax` immediately after evaluating the expression.
- For `return expr;`, codegen evaluates the expression into `%rax` and emits `jmp .L.return`.
- This ensures any subsequent statements are cleanly skipped when an early `return` executes.
- Because `%rax` is only modified when evaluating expressions, programs without explicit `return` (legacy Step 1-7 tests) naturally preserve the value of the last statement in `%rax` as the exit code.

### Generalizing Identifiers from Single Chars to Length-Bounded Strings:
Previous iterations stored local variables using a single `char name`. To support realistic code, identifiers now point to their source slice (`char *name; int len`):
- `is_ident1()` checks for `[a-zA-Z_]` to start an identifier.
- `is_ident2()` allows alphanumeric characters plus underscores for continuation.
- Keyword recognition for `"return"` verifies that the trailing character is not an identifier character (`!is_ident2(p[6])`), avoiding false positives for identifiers like `return_code` or `returnval`.
- Local variable lookup uses `memcmp` against existing slice lengths, allocating slots below `%rbp` (`-8`, `-16`, etc.) with 16-byte stack frame alignment maintained for downstream ABI compliance.

---

## 9. Control Flow Statements and Compound Blocks

Step 9 expands the statement grammar beyond linear sequences into structured control flow: conditional branching (`if`/`else`), bounded and unbounded iteration (`while`, `for`), compound statement blocks (`{ ... }`), and empty statements (`;`).

### Separating Expressions and Statements in Codegen:
A critical architectural milestone reached in Step 9 is the formal decoupling of expression evaluation (`gen_expr`) from statement execution (`gen_stmt`):
- `gen_expr(Node *node)` computes a value and leaves exactly one 64-bit integer on the hardware stack.
- `gen_stmt(Node *node)` executes for side effects and flow control, guaranteeing that the stack depth is completely neutral (net change of zero) across every statement.
- An expression statement (`ND_EXPR_STMT`) simply evaluates `node->lhs` with `gen_expr` and immediately executes `pop %rax`.
- This clean separation eliminates stack leakage inside loops and complex nested branches without requiring ad-hoc stack depth tracking.

### Dangling Else and Recursive Descent:
In standard C, an `else` binds to the innermost open `if`. In a recursive descent parser, greedy consumption handles this naturally without extra lookahead:
```c
if (consume("if")) {
    ...
    node->then = stmt();
    if (consume("else"))
        node->els = stmt();
    return node;
}
```
Because the inner `stmt()` call parses the nested `if` and eagerly tests for `else` before returning, `else` automatically associates with the closest preceding `if`.

### Loop Labels and Sequence Monotonicity:
Loops (`while`, `for`) and conditionals (`if`) require local branch targets for jump instructions (`je`, `jmp`). Using a monotonic integer counter (`label_seq++`) ensures every generated label (`.L.begin.N`, `.L.else.N`, `.L.end.N`) is globally unique across the translation unit. This cleanly supports arbitrarily deep loop nesting and multi-level branching.

---

## 10. Function Calls and Cross-Platform Calling Conventions (System V AMD64 vs. Microsoft x64)

Step 11 introduces function calls (`ND_FUNCALL`), parsing comma-separated argument lists, and handling x86-64 calling conventions and stack alignment rules for both Linux and Windows target ABIs.

### Parsing Function Calls Without Variable Pollution:
In the lexer and parser, an identifier can represent either a variable reference (`x`) or a function call (`foo(...)`):
- When `token->kind == TK_IDENT`, the parser inspects the immediately following token.
- If followed by `(`, it is parsed as a function call without invoking `find_or_create_var()`, preventing function names from polluting the local variable table or allocating stack frame slots.
- Arguments are parsed as a comma-separated list of general expressions (`expr()`), allowing arbitrary nesting (e.g. `add(add(10, 20), mul(3, 4))`), variable arguments, and control flow integration.

### System V AMD64 Calling Convention (Linux, macOS, BSD):
Under the System V AMD64 ABI:
1. **Argument Registers**: The first 6 integer or pointer arguments are passed in registers in exact order:
   `%rdi`, `%rsi`, `%rdx`, `%rcx`, `%r8`, `%r9`.
2. **Evaluation & Pop Order**: Arguments are evaluated left-to-right using `gen_expr()`, pushing their 64-bit results onto the stack. They are then popped in reverse order into the designated registers.
3. **16-Byte Stack Alignment**: The AMD64 ABI requires `(%rsp + 8)` to be a multiple of 16 at function entry, which means `%rsp` must be 16-byte aligned (`%rsp % 16 == 0`) immediately prior to the `call` instruction. Because function calls can occur inside complex expressions where intermediate values reside on the stack, `mibicc` emits a dynamic alignment check:
   ```assembly
     test $15, %rsp
     jnz .L.call.align.N
     mov $0, %al
     call <funcname>
     jmp .L.call.end.N
   .L.call.align.N:
     sub $8, %rsp
     mov $0, %al
     call <funcname>
     add $8, %rsp
   .L.call.end.N:
     push %rax
   ```
4. **Variadic Register Guard (`%al = 0`)**: For variadic functions like `printf`, `%al` must denote the number of vector registers used (0 here) to prevent crashes in the callee.

### Microsoft x64 Calling Convention (Windows):
Under the Microsoft x64 ABI:
1. **Argument Registers**: The first 4 integer or pointer arguments are passed in:
   `%rcx`, `%rdx`, `%r8`, `%r9`.
2. **Shadow Space (Home Space)**: The caller is required to reserve at least 32 bytes (4 quadwords) of stack space directly above the return address, even if the function takes zero arguments.
3. **Stack Arguments (5th and 6th Arguments)**: If more than 4 arguments are passed, arguments 5 and 6 are placed on the stack at `32(%rsp)` and `40(%rsp)` above the shadow space. Frame allocation uses 48 bytes (`sub $48, %rsp`) to ensure strict 16-byte stack alignment.
4. **Caller Cleanup**: After the call returns, the caller cleans up the allocated shadow/argument area (`add $32, %rsp` or `add $48, %rsp`), and pushes the return value in `%rax` back onto the stack machine.

### Native Cross-ABI Verification:
To verify Windows ABI code generation on Linux in CI and local testing, helper functions in `test_helpers.c` are decorated with `__attribute__((ms_abi))`. This causes GCC/Clang on Linux to compile test routines with the exact Microsoft x64 register allocation and shadow space requirements, validating cross-platform compatibility without needing a Windows host.

---

## 11. Pointer Operations (`&`, `*`) and Windows Stack-Arg Alignment Edge Case

Step 12 adds unary address-of (`&`) and pointer dereference (`*`) operators (`ND_ADDR` and `ND_DEREF`), along with a subtle Windows x64 ABI alignment fix uncovered during regression testing.

### Untyped Pointers as 64-Bit Addresses:
Because `mibicc` has not yet introduced static type declarations (`int`, pointer types, `sizeof`), every local variable and pointer occupies a uniform 8-byte slot on the stack:
- **`&` in Lexer & Parser**: `&` is added to the single-character punctuator set, and `unary()` handles both `&` (`ND_ADDR`) and `*` (`ND_DEREF`) right-associatively (`unary = ("+" | "-" | "&" | "*") unary | primary`).
- **Precedence**: Unary `*` binds tighter than binary `*`, so `*p * *q` cleanly parses as `(*p) * (*q)`, and `-*p` parses as `-(*p)`.

### Generalizing `gen_addr()` for Dereference Lvalues:
Previously, `gen_addr()` only accepted `ND_VAR` and rejected every other node with `"not an lvalue"`. To support writing through pointers (`*p = 5`, `**q = 42`, `*identity_long(&x) = 77`):
- **`ND_VAR` in `gen_addr()`**: Emits `lea offset(%rbp), %rax` and pushes the variable's stack address.
- **`ND_DEREF` in `gen_addr()`**: Evaluates `node->lhs` via `gen_expr()`. Because a pointer expression already evaluates to a memory address on the stack, its rvalue *is* the target lvalue address.
- **`ND_ADDR` in `gen_expr()`**: Simply calls `gen_addr(node->lhs)` and leaves the address on the stack; invalid targets like `&3`, `&(x + 1)`, or `&&x` still trigger `"not an lvalue"`.
- **`ND_DEREF` in `gen_expr()`**: Evaluates `node->lhs` to get the address, pops it into `%rax`, loads the 64-bit value with `mov (%rax), %rax`, and pushes it back onto the stack.

Because `ND_ASSIGN` delegates LHS resolution to `gen_addr(node->lhs)`, assignments through arbitrarily nested pointers (`**q = 42`) and function return values (`*identity_long(&x) = 77`) work without special cases.

### Edge Case Fix: Misaligned Stack on Windows 5/6-Argument Calls:
Regression testing `1 + win_sum6(1, 2, 3, 4, 5, 6)` exposed a bug in Step 11's Windows x64 `ND_FUNCALL` emission:
- Evaluating `1` before the call pushes one 8-byte value, leaving `%rsp` at `8 (mod 16)` when `win_sum6` prepares its call frame.
- Previously, `mibicc` subtracted `shadow_bytes` (`48`), stored arguments 5 and 6 at `32(%rsp)` and `40(%rsp)`, and *then* ran `test $15, %rsp` / `sub $8, %rsp` to align the stack.
- That post-hoc `sub $8, %rsp` shifted the previously written 5th and 6th arguments to `40(%rsp)` and `48(%rsp)` right before `call`, causing the callee to read garbage from `32(%rsp)`!
- **Fix**: Check `test $15, %rsp` *before* allocating the shadow space + stack argument area (`emit_win_call`), subtracting either `shadow_bytes` (aligned) or `shadow_bytes + 8` (misaligned) so `32(%rsp)` and `40(%rsp)` always match the exact ABI offsets immediately before `call`.

---

## 12. Type System, Pointer Arithmetic, Arrays, and `sizeof`

Step 13 introduces explicit `int` declarations, pointer and array types (`TY_INT`, `TY_PTR`, `TY_ARRAY`), scaled pointer arithmetic (`ptr + n`, `ptr - n`, `ptr - ptr`), subscripting (`a[i]`), multi-dimensional arrays, and `sizeof`.

### Typed Declarations With Legacy Untyped Compatibility:
- `declaration()` parses `"int" declarator ("=" assign)? ("," declarator ("=" assign)?)* ";"` where each declarator supports arbitrary pointer indirection (`*`) and right-recursive multi-dimensional bounds (`type_suffix` for `[N]`).
- For `int a[2][3]`, right-associative suffix construction builds `TY_ARRAY(TY_ARRAY(TY_INT, 3), 2)` (`size = 48`), matching C row-major memory layout so `a[1]` evaluates to a `TY_ARRAY(TY_INT, 3)` (`size = 24`) and `&a[1] - &a[0] == 1`.
- Previously untyped identifier references still auto-allocate `TY_INT` via `find_or_create_var()`, preserving backward compatibility across all Step 1–12 tests.

### Scaled Pointer Arithmetic (`new_add` & `new_sub`):
- `add_type()` propagates `Type` bottom-up across the AST so binary `+` and `-` know whether operands are integers, pointers, or arrays.
- `new_add()` scales the integer operand by `lhs->ty->base->size` (and canonicalizes `n + ptr` to `ptr + n`), while rejecting `ptr + ptr`.
- `new_sub()` handles `ptr - n` by scaling `n` by `lhs->ty->base->size`, and handles `ptr - ptr` by dividing the raw byte difference by `lhs->ty->base->size`.

### Array Subscripting & Decay-on-Evaluation:
- `postfix()` parses `primary ("[" expr "]")*` and desugars `x[y]` directly into `ND_DEREF(new_add(x, y))`, automatically supporting commutative `2[a]` and chained `a[1][2]`.
- In `gen_expr()`, `ND_VAR` and `ND_DEREF` check `node->ty->kind != TY_ARRAY` before emitting `mov (%rax), %rax`. When an array is evaluated as an expression (e.g., `a + 1`, `sum_long_arr(a, 4)`, or intermediate `a[1]` in `a[1][2]`), codegen stops after pushing the base address so the array decays cleanly to a pointer rather than attempting to load an array by value.
- Stack frame allocation tracks `locals_stack_bytes` cumulatively per variable size (`ty->size`) so multi-byte arrays fit cleanly below `%rbp` (`[offset .. offset + size - 1]`) without changing the relative downward order of earlier scalar locals.





---

## 13. Modularization, Function Definitions, Lexical Scoping, and Security Hardening

Step 14 transitions `mibicc` from an expression-snippet compiler with an implicit `main()` into a modular, multi-function C99 compiler with lexical block scoping, `.c` file input, C comments, and compiler-safety fixes.

### Modularizing `src/` With a Shared Header:
- Split the growing ~1,160-line `src/main.c` into `src/mibicc.h` plus `tokenize.c`, `parse.c`, `type.c`, `codegen.c`, and `main.c`.
- `src/mibicc.h` acts as the shared interface contract (structs, enums, and function prototypes) so each `.c` translation unit compiles independently to `.o` before linking.
- `Makefile` tracks `$(OBJS): src/mibicc.h` so header edits trigger clean rebuilds across all modules.

### Function Definitions & Cross-ABI Parameter Homing:
- `parse()` now parses top-level function declarations (`;`) and definitions (`{ ... }`), supporting `void` returns, pointer returns (`int *`), array-to-pointer decay in parameters (`int a[4]` -> `int *a`), recursion, and mutual recursion (by registering `Function` before parsing its body).
- On **Linux (System V AMD64)**, callee prologues store incoming registers `%rdi`, `%rsi`, `%rdx`, `%rcx`, `%r8`, `%r9` into negative `%rbp` local slots.
- On **Windows (Microsoft x64)**, callee prologues store the first 4 register args (`%rcx`, `%rdx`, `%r8`, `%r9`) into local slots and load the 5th and 6th stack arguments from caller-allocated stack offsets `48(%rbp)` and `56(%rbp)` (located above saved `%rbp`, return address, and the 32-byte shadow space). Verified directly against GCC `__attribute__((ms_abi))` callers.
- Each function emits a unique epilogue label `.L.return.<name>` and defaults to returning `0` if execution reaches the closing brace.

### Lexical Block Scoping & Stack Offset Order:
- Replaced the global flat `locals` lookup and implicit `find_or_create_var()` shim with a `Scope` stack (`enter_scope()`, `leave_scope()`, `find_var_current_scope()`).
- Nested `{ ... }` blocks and `for (int i = 0; ...)` headers now scope variables properly, resolving Section 4's `"39"` shadowing test (`int x = 3; int y = 0; { int x = 9; y = x; } return 10 * x + y;`).
- Local variable appending uses a tail pointer (`locals_tail`) so variables retain exact declaration order on the stack.

### Security & Robustness Hardening:
- **Safe `ctype.h` calls**: Cast `*p` to `(unsigned char)` before calling `isspace()` and `isdigit()`, preventing signed-char Undefined Behavior on non-ASCII bytes.
- **Integer overflow & literal range checks**: Added `errno == ERANGE` validation on `strtol`, trailing suffix checks (`123abc`), `INT_MAX` bounds checks in `array_of()` and `assign_lvar_offsets()`, and safe two's complement constant folding that skips `/ 0`.
- **Deep recursion guard**: Bounded parser and `add_type` nesting depth so deeply nested inputs (`((((...`) fail cleanly instead of overflowing the host stack.
- **Stricter type checks**: Rejected invalid pointer dereferences (`*42;`), `void` variable declarations, and `void` value assignments; deduplicated `gen_expr` loads into `load()`/`store()` helpers; updated CI workflow with `permissions: contents: read` and SHA-pinned `actions/checkout`.

---

## 14. Global Variables, `char` Type, and String Literals

Step 15 adds top-level global variables (`.data` emission with `.zero`, `.byte`, `.quad`, and RIP-relative addressing), the 1-byte `char` type with C integer promotion, character literals (`'a'`, `'\n'`), and string literals (`"hello"`).

### `char` (1-Byte) vs `int` (8-Byte) Load/Store Widths:
- Previously, every scalar variable was 8 bytes wide and `load()`/`store()` always issued 64-bit `mov` instructions.
- Writing 8 bytes to a 1-byte `char` slot would overwrite 7 neighboring bytes on the stack, and reading 1 byte without sign extension would fail negative comparisons like `char x = -1; x == -1`.
- `load()` now emits `movsbq (%rax), %rax` for `ty->size == 1` (sign-extending the byte to full 64-bit `%rax`), and `store()` emits `mov %dil, (%rax)` followed by `movsbq %dil, %rdi`.
- Function parameter homing (`store_params`) uses 8-bit register halves (`%dil`, `%sil`, `%dl`, `%cl`, `%r8b`, `%r9b` on Linux; `%cl`, `%dl`, `%r8b`, `%r9b` on Windows) for `char` parameters.

### Global Variables & RIP-Relative Addressing:
- `parse()` maintains a persistent base `Scope` for file-level symbols so locals and parameters shadow globals cleanly while global arrays/scalars remain accessible across functions.
- In `gen_addr()`, local variables emit `lea offset(%rbp), %rax` while globals and string literals emit position-independent `lea symbol(%rip), %rax`.
- String literals tokenize into decoded byte arrays (handling `\n`, `\t`, `\0`, octal `\NNN`, and hex `\xHH` escapes) and lower to anonymous static `char[N]` globals emitted as `.byte` directives in `.data`, making `sizeof("abc") == 4`, `"abc"[1]`, and `char *p = "abc"` work uniformly.

---

## 15. Structs, Unions, and Typedefs

Step 16 adds `struct`, `union`, member access (`.` and `->`), aggregate struct/union assignment, and `typedef` type aliases.

### Struct & Union Memory Layout:
- `struct_members()` parses member declarators and checks for duplicate member names or incomplete/void member types.
- `TY_STRUCT` aligns each member offset to `m->ty->align` and rounds total struct size up to the maximum member alignment (`align_to(offset, max_align)`), matching C ABI padding rules.
- `TY_UNION` assigns offset `0` to every member and sets size/alignment to the aligned maximum across all fields.

### Separate Tag Namespace & Forward Struct Typedefs:
- Added `TagScope` alongside `VarScope` inside `Scope` so struct/union tags (`struct Node`) live in a separate namespace from variables and typedefs, allowing `struct Foo` and `int Foo` in the same scope.
- Forward references like `typedef struct Node Node;` create an incomplete `Type` (`size = -1`) that gets populated in-place when `struct Node { int val; Node *next; };` is defined, supporting self-referential linked structures needed for self-hosting.

### Member Access & Aggregate Copy Codegen:
- `a.x` lowers to `ND_MEMBER` (`gen_addr()` adds `member->offset` to the base address), and `p->x` desugars cleanly to `(*p).x`.
- `load()` leaves aggregate types (`TY_ARRAY`, `TY_STRUCT`, `TY_UNION`) as addresses on the stack, and `store()` uses `rep movsb` to copy struct/union values byte-for-byte on assignment.

---

## 16. Logical Operators, Jump Control Flow, `enum`, and Compound Assignment

Step 17 adds the remaining core C operators and control-flow statements needed before preprocessor/self-hosting: `!`, `&&`, `||`, `?:`, `,`, `+=`/`-=`/`*=`/`/=`, prefix/postfix `++`/`--`, `switch`/`case`/`default`, `break`/`continue`, and `enum`.

### Short-Circuit Logical Operators (`&&`, `||`):
- `&&` and `||` branch immediately after evaluating `lhs` when the result is already determined (`0` for `&&`, non-zero for `||`), preventing unsafe evaluation of `rhs` in guards like `if (p && *p)`.

### `switch`/`case`/`default`, `break`, and `continue`:
- `while` and `for` save and restore both `brk_label` and `cont_label`; in `for` loops, `cont_label` sits directly before the `inc` expression so `continue;` runs the loop update cleanly.
- `switch` saves only `brk_label` and `current_switch` without touching `cont_label`, so `continue;` inside a `switch` targets the enclosing loop while `break;` exits the `switch`.
- `case` validates compile-time constant expressions via `const_expr()` and rejects duplicate case values or multiple `default:` labels.

### Single-Evaluation Compound Assignment (`to_assign`):
- Compound assignments (`+=`, `-=`, `*=`, `/=`) and `++`/`--` lower through `to_assign()`, storing `&lhs` in a hidden local temporary pointer so expressions with side effects like `a[i++] += 10` evaluate `lhs` exactly once while preserving pointer scaling and `char` store widths.

---

## 17. Integer Widths, Explicit Casts, and Preprocessor

Step 18a adds C99 integer widths (`_Bool`, `short`, `long`, `signed`, `unsigned`), explicit casts `(type)expr`, variadic `...` parameter syntax in declarations, and a token-level C preprocessor (`src/preprocess.c`).

### Integer Widths & Explicit Casts:
- `declspec()` now uses a specifier bitmask so multi-keyword types (`unsigned char`, `unsigned short`, `long int`, `unsigned long`, `_Bool`) compose cleanly in any order.
- `cast()` sits between `mul()` and `unary()` (`(type)expr`), producing `ND_CAST` nodes that truncate or sign/zero-extend `%rax` via `movsbq`/`movzbq`/`movswq`/`movzwq` and normalize `_Bool` values to `0` or `1`.
- `load()`, `store()`, and `store_params()` handle 1-byte (`_Bool`, `char`), 2-byte (`short`), and 8-byte (`int`, `long`, pointer) widths, while `ND_DIV`, `ND_LT`, and `ND_LE` select unsigned `div`/`setb`/`setbe` when operands are unsigned.

### Token-Level Preprocessor (`src/preprocess.c`):
- `tokenize()` tracks `at_bol`, `has_space`, `filename`, and `file_input` on every token so preprocessor directives work cleanly and error carets point to the exact included file and line.
- Supports `#define` (object-like and function-like macros with `HideSet` recursion prevention), `#undef`, `#ifdef`/`#ifndef`/`#if`/`#elif`/`#else`/`#endif` with `defined(...)` constant expression evaluation, `#include "local.h"`, and built-in C99 standard headers (`<stdio.h>`, `<stdlib.h>`, `<string.h>`, `<stdbool.h>`, `<stddef.h>`, `<limits.h>`).

---

## 18. Self-Hosting (`mibicc` Compiles `mibicc`)

Step 18b completes the self-hosting milestone: `mibicc` now compiles all 6 of its own C99 source files (`src/*.c`) into `mibicc2`, and `mibicc2` compiles `src/*.c` into `mibicc3` with byte-for-byte identical x86-64 assembly (`make selfhost`).

### C99 Features Added for Self-Hosting:
- **Bitwise, shift, and modulo operators:** `%`, `~`, `&`, `|`, `^`, `<<`, `>>`, plus compound assignments `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`, and constant folding in `eval()` for expressions like `1 << 0`.
- **Storage classes & qualifiers:** `static`, `extern`, and `const` (including `static` local variables and `extern` global declarations without duplicate `.data` emission).
- **Control flow & literals:** `goto label;` / `label:`, hex/octal/unsigned integer suffixes (`0xff`, `0xffff`, `U`/`L`), and adjacent string literal concatenation in `preprocess.c`.
- **Aggregate initializers & relocations:** Unsized arrays (`kw[]`), positional array/struct brace initializers, and `.member = expr` designated struct initializers backed by `Relocation` entries in `emit_data()`.
- **64-bit immediates & variadics:** `movabs` for immediates outside signed 32-bit range (`LONG_MAX`/`LONG_MIN`), plus System V `va_list` / `__builtin_va_start` register-save area support so `vfprintf(stderr, fmt, ap)` works natively with glibc.
- **Additional built-in headers:** `<ctype.h>`, `<errno.h>`, and `<stdarg.h>`, alongside `stdin`/`stdout`/`stderr` and `strtol`/`strtoul`/`strerror`.

---

## 19. `do-while`, Local Aggregate Initializers, Function Pointers, and Preprocessor Upgrades

Step 19 closes major remaining C99 gaps across control flow, local initialization, indirect calls, and macro preprocessing while maintaining byte-identical Stage 3 self-hosting (`make selfhost`).

### `do-while` & Local Aggregate Initializers:
- **`do { ... } while (cond);`:** Added the `do` keyword, `ND_DO` AST node, and post-condition loop codegen (`cont_label` placed before the `cond` check so `continue;` evaluates the loop condition cleanly).
- **Local initializers:** Added `ND_MEMZERO` (`rep stosb`) and recursive `InitDesig`-based assignment lowering (`emit_lvar_init()`) for local arrays (including unsized `a[] = {1, 2, 3}`, multi-dimensional arrays, and string initializers `char s[] = "hello"`), local `struct`/`union` brace initializers, and `.member = expr` designated initializers.

### Function Pointers & Indirect Calls:
- **Parenthesized declarators:** Extended `declarator()` to parse parenthesized declarators like `int (*fp)(int, int)` and abstract casts `(int (*)(int))`, plus automatic parameter `TY_FUNC` -> pointer decay in `func_params()`.
- **Postfix calls & ABI codegen:** Moved call parsing into `postfix()` (`funcall_expr()`) and resolved declared function designators via `func_to_var()`, skipping pointer dereference in `load()` for `TY_FUNC`. `gen_expr()` emits indirect calls cleanly across both ABIs (`call *%r10` on System V Linux and `call *%rax` on Windows x64), and global pointer initializers also accept function addresses.

### C99 Preprocessor Completeness:
- Added token `line_no` tracking in `tokenize()` (`add_line_numbers()`) and built-in dynamic macros `__FILE__` and `__LINE__`.
- Added `#` stringizing (`stringize()`), `##` token pasting (`paste_tokens()`, lexed with `"##"`), variadic macros (`...`, `__VA_ARGS__`, and `, ##__VA_ARGS__` empty-argument comma elision), path-normalized `#pragma once`, and full message reporting for `#error`.
