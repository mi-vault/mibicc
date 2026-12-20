#!/bin/bash

# Optional TestBench reporting (Step 16): when TESTBENCH_URL +
# TESTBENCH_INGEST_TOKEN are set, each case is timed and reported best-effort
# (failures immediately, passes as one summary at flush). The suite's own
# behavior/exit codes are unchanged either way — see testbench_report.py.
TB_PY="python3"
command -v "$TB_PY" >/dev/null 2>&1 || TB_PY="python"
tb_report() {
  if [ -n "${TESTBENCH_URL:-}" ] && [ -n "${TESTBENCH_INGEST_TOKEN:-}" ]; then
    "$TB_PY" testbench_report.py "$@" >/dev/null 2>&1 || true
  fi
}
tb_report init

assert() {
  expected="$1"
  input="$2"
  _tb_start=$(date +%s%3N)

  ./mibicc -e "$input" -o tmp.s || exit 1
  gcc -static -z noexecstack -o tmp tmp.s test_helpers.o || exit 1
  ./tmp
  actual="$?"

  if [ "$actual" = "$expected" ]; then
    echo "$input => $actual"
    tb_report pass "assert:$input" "$(( $(date +%s%3N) - _tb_start ))"
  else
    echo "$input => $expected expected, but got $actual"
    tb_report fail "assert:$input" "$(( $(date +%s%3N) - _tb_start ))" "$expected" "$actual"
    tb_report flush
    exit 1
  fi
}

assert_main() {
  expected="$1"
  body="$2"
  assert "$expected" "int main(void) { $body }"
}

assert_target() {
  expected="$1"
  target="$2"
  input="$3"
  _tb_start=$(date +%s%3N)

  ./mibicc "--target=$target" -e "$input" -o tmp.s || exit 1
  gcc -static -z noexecstack -o tmp tmp.s test_helpers.o || exit 1
  ./tmp
  actual="$?"

  if [ "$actual" = "$expected" ]; then
    echo "[$target] $input => $actual"
    tb_report pass "assert_target[$target]:$input" "$(( $(date +%s%3N) - _tb_start ))"
  else
    echo "[$target] $input => $expected expected, but got $actual"
    tb_report fail "assert_target[$target]:$input" "$(( $(date +%s%3N) - _tb_start ))" "$expected" "$actual"
    tb_report flush
    exit 1
  fi
}

assert_target_main() {
  expected="$1"
  target="$2"
  body="$3"
  assert_target "$expected" "$target" "int main(void) { $body }"
}

assert_error() {
  input="$1"

  if ./mibicc -e "$input" -o tmp.s 2>/dev/null; then
    echo "$input => expected compile error, but succeeded"
    exit 1
  else
    echo "$input => compile error (as expected)"
  fi
}

# Basic constants (Step 1)
assert_main 0  "return 0;"
assert_main 42 "return 42;"

# Addition and subtraction (Step 2)
assert_main 21 "return 5+20-4;"
assert_main 41 "return 12+34-5;"

# Whitespace handling (Step 3)
assert_main 42  "return   42  ;"
assert_main 21  "return 5 + 20 - 4;"
assert_main 41  "return  12 + 34 - 5 ;"
assert_main 150 "return  100 +   200  -  150 ;"
assert_main 5   "return 1 + 2 + 3 + 4 - 5;"
assert_main 10  "return 0 + 10;"

# Operator precedence (*, /) and parentheses (Step 4)
assert_main 47  "return 5+6*7;"
assert_main 15  "return 5*(9-6);"
assert_main 4   "return (3+5)/2;"
assert_main 29  "return 10 + 20 / 2 * 2 - 1;"
assert_main 10  "return 2 * 5;"
assert_main 3   "return 12 / 4;"
assert_main 26  "return 2 * (3 + (4 * 2) + 2);"
assert_main 4   "return ((2 + 2));"
assert_main 2   "return (4 - 2) * (3 - 2);"
assert_main 100 "return (10 * 10);"
assert_main 1   "return 100 / 10 / 10;"

# Explicit target flags
assert_target_main 42 "linux"   "return 40 + 2;"
assert_target_main 42 "windows" "return 6 * 7;"

# Unary operators (+, -) (Step 5)
assert_main 10 "return -10 + 20;"
assert_main 10 "return - -10;"
assert_main 10 "return - - +10;"
assert_main 42 "return +42;"
assert_main 0  "return +0;"
assert_main 15 "return -3 * -5;"
assert_main 4  "return -(3 + 5) + 12;"
assert_main 20 "return -(-10 * 2);"
assert_main 5  "return - - -5 + 10;"
assert_main 15 "return - - - -5 + 10;"
assert_main 10 "return + +10;"
assert_main 1  "return (-10 + 20) / 10;"
assert_target_main 10 "linux"   "return -10 + 20;"
assert_target_main 15 "windows" "return -3 * -5;"

# Equality and relational operators (Step 6)
assert_main 0 "return 0 == 1;"
assert_main 1 "return 42 == 42;"
assert_main 1 "return 0 != 1;"
assert_main 0 "return 42 != 42;"

assert_main 1 "return 0 < 1;"
assert_main 0 "return 1 < 1;"
assert_main 0 "return 2 < 1;"
assert_main 1 "return 0 <= 1;"
assert_main 1 "return 1 <= 1;"
assert_main 0 "return 2 <= 1;"

assert_main 1 "return 1 > 0;"
assert_main 0 "return 1 > 1;"
assert_main 0 "return 1 > 2;"
assert_main 1 "return 1 >= 0;"
assert_main 1 "return 1 >= 1;"
assert_main 0 "return 1 >= 2;"

assert_main 1 "return 1 + 2 == 3;"
assert_main 0 "return 1 + 2 == 4;"
assert_main 1 "return 1 + 2 < 2 + 2;"
assert_main 0 "return 1 + 2 < 2 + 1;"
assert_main 1 "return 2 * 3 > 5;"
assert_main 0 "return 2 * 3 > 6;"
assert_main 2 "return (1 == 1) + 1;"
assert_main 5 "return (1 != 2) * 5;"
assert_main 1 "return 1 == 2 == 0;"

assert_target_main 1 "linux"   "return 5 <= 10;"
assert_target_main 1 "windows" "return 10 >= 5;"

# Local variables, assignment, and multi-letter identifiers (Steps 7 & 8)
assert_main 3  "int a; a=3; return a;"
assert_main 42 "int a=42; return a;"
assert_main 5  "int a=5; return a;"
assert_main 7  "int a=3, b=4; return a+b;"
assert_main 15 "int a=3, b=5; return a*b;"
assert_main 1  "int a=10, b=10; return a==b;"
assert_main 0  "int a=10, b=20; return a==b;"
assert_main 42 "int a=6, b=7; return a*b;"
assert_main 2  "int a=10; a=a/5; return a;"
assert_main 10 "int a=3; int b=a+7; return b;"
assert_main 5  "int a, b; a=b=5; return a;"
assert_main 5  "int a, b; a=b=5; return b;"
assert_main 3  "1+1; 2+2; return 1+2;"
assert_main 39 "int x=3; int y=x; x=9; x=y; y=9; return 10*x+y;"

assert_main 42 "int foo=6, bar=7; return foo * bar;"
assert_main 14 "int foo=3, bar=4; return foo + bar * 2 + 3;"
assert_main 50 "int result_val=25; return result_val * 2;"
assert_main 2  "int x1=1, x2=2; return x2;"
assert_main 3  "int foo_bar=3; return foo_bar;"
assert_main 1  "return 1; return 2;"
assert_main 10 "int a=10; return a; a=20; return a;"
assert_main 0  ""
assert_main 0  "42;"
assert_target_main 33  "linux"   "int val=11; return val * 3;"
assert_target_main 100 "windows" "int hundred=10; return hundred * hundred;"

# Control flow: if, else, while, for, blocks (Steps 9 & 10)
assert_main 3  "if (0) return 2; return 3;"
assert_main 3  "if (1-1) return 2; return 3;"
assert_main 2  "if (1) return 2; return 3;"
assert_main 2  "if (2 > 1) return 2; return 3;"
assert_main 3  "if (0) return 2; else return 3;"
assert_main 2  "if (1) return 2; else return 3;"
assert_main 2  "if (1 > 0) return 2; else return 3;"
assert_main 3  "if (1 < 0) return 2; else return 3;"
assert_main 42 "int val=10; if (val == 10) val=42; else val=0; return val;"
assert_main 2  "if (1) if (0) return 1; else return 2;"
assert_main 3  "if (0) if (1) return 1; else return 2; else return 3;"

assert_main 10 "int i=0; while (i < 10) i=i+1; return i;"
assert_main 55 "int i=1, sum=0; while (i <= 10) { sum=sum+i; i=i+1; } return sum;"

assert_main 55 "int sum=0, i=0; for (i=1; i <= 10; i=i+1) sum=sum+i; return sum;"
assert_main 45 "int sum=0; for (int i=0; i < 10; i=i+1) sum=sum+i; return sum;"
assert_main 10 "int i=0; for (; i < 10; i=i+1) ; return i;"
assert_main 10 "int i=0; for (; i < 10;) i=i+1; return i;"
assert_main 5  "int i=0; for (;;) { i=i+1; if (i == 5) return i; }"

assert_main 3  "{ 1; { 2; } return 3; }"
assert_main 30 "int a=10; { int b=20; a=a+b; } return a;"
assert_main 15 "int x=0; if (1) { x=10; x=x+5; } return x;"
assert_main 20 "int x=0; if (0) { x=10; } else { x=20; } return x;"
assert_main 42 ";;; return 42;"

assert_target_main 55 "linux"   "int sum=0; for (int i=1; i <= 10; i=i+1) sum=sum+i; return sum;"
assert_target_main 55 "windows" "int sum=0; for (int i=1; i <= 10; i=i+1) sum=sum+i; return sum;"
assert_target_main 1  "linux"   "if (1) return 1; else return 2;"
assert_target_main 2  "windows" "if (0) return 1; else return 2;"

# External function calls (Step 11)
assert_main 42  "return ret42();"
assert_main 42  "return abs(-42);"
assert_main 10  "return abs(10);"
assert_main 0   "return abs(0);"
assert_main 42  "return add(20, 22);"
assert_main 10  "return sub(20, 10);"
assert_main 30  "return mul(5, 6);"
assert_main 4   "return div2(20, 5);"
assert_main 21  "return sum6(1, 2, 3, 4, 5, 6);"
assert_main 60  "return sum6(10, 10, 10, 10, 10, 10);"
assert_main 42  "return add(add(10, 20), add(5, 7));"
assert_main 50  "return add(20, mul(5, 6));"
assert_main 42  "int x=20, y=22; return add(x, y);"
assert_main 100 "int x=add(10, 40); return x * 2;"
assert_main 15  "int sum=0; for (int i=1; i <= 5; i=i+1) sum=add(sum, i); return sum;"
assert_main 42  "if (abs(-10) == 10) return add(20, 22); else return 0;"

assert_target_main 42 "windows" "return win_ret42();"
assert_target_main 42 "windows" "return win_add(20, 22);"
assert_target_main 10 "windows" "return win_sub(20, 10);"
assert_target_main 10 "windows" "return win_sum4(1, 2, 3, 4);"
assert_target_main 21 "windows" "return win_sum6(1, 2, 3, 4, 5, 6);"
assert_target_main 42 "windows" "return win_add(win_add(10, 20), win_add(5, 7));"
assert_target_main 15 "windows" "int sum=0; for (int i=1; i <= 5; i=i+1) sum=win_add(sum, i); return sum;"

assert_target_main 42 "linux"   "return ret42();"
assert_target_main 21 "linux"   "return sum6(1, 2, 3, 4, 5, 6);"
assert_main 5  "return 10 + -10 / 2;"
assert_main 5  "return -10 / -2;"
assert_main 42 "{ {} { return 42; } }"
assert_main 42 "int x=42;; return x;"
assert_main 16 "return 1 + sum5(1, 2, 3, 4, 5);"
assert_main 22 "return 1 + sum6(1, 2, 3, 4, 5, 6);"
assert_target_main 16 "windows" "return 1 + win_sum5(1, 2, 3, 4, 5);"
assert_target_main 22 "windows" "return 1 + win_sum6(1, 2, 3, 4, 5, 6);"
assert_target_main 22 "windows" "return 1 + win_sum6(1, 2, 3, 4, win_add(2, 3), win_sub(10, 4));"

# Pointer operations and external pointer helpers (Step 12)
assert_main 3  "int x=3; return *&x;"
assert_main 3  "int x=3; return *(&x);"
assert_main 3  "int x=3; int *p=&x; return *p;"
assert_main 5  "int x=3; int *p=&x; *p=5; return x;"
assert_main 7  "int x=3; *&x=7; return x;"
assert_main 3  "int x=3; int *p=&x; int **q=&p; return **q;"
assert_main 42 "int x=3; int *p=&x; int **q=&p; **q=42; return x;"
assert_main 12 "int x=9; int *p=&x; int **q=&p; int ***r=&q; ***r=12; return x;"
assert_main 10 "int x=10; int *p=&x; return -*p + 20;"
assert_main 35 "int x=5, y=7; int *p=&x, *q=&y; return *p * *q;"
assert_main 42 "int x=42; int *p=&x; return *&*p;"
assert_main 11 "int x=3; int *p=&x; int *q=&*p; *q=11; return x;"
assert_main 5  "int x=0; int *p=&x; while (*p < 5) *p=*p+1; return x;"
assert_main 20 "int x=10; int *p=&x; if (*p == 10) *p=20; return x;"

assert_main 42 "int x=42; return deref_long(&x);"
assert_main 55 "int x=10; write_long(&x, 55); return x;"
assert_main 42 "int *identity_long(int *p); int x=42; return *identity_long(&x);"
assert_main 77 "int *identity_long(int *p); int x=10; *identity_long(&x)=77; return x;"
assert_main 21 "int x=20; return 1 + deref_long(&x);"
assert_target_main 42 "windows" "int x=42; return win_deref_long(&x);"
assert_target_main 55 "windows" "int x=10; win_write_long(&x, 55); return x;"
assert_target_main 42 "windows" "int *win_identity_long(int *p); int x=42; return *win_identity_long(&x);"
assert_target_main 77 "windows" "int *win_identity_long(int *p); int x=10; *win_identity_long(&x)=77; return x;"
assert_target_main 21 "windows" "int x=20; return 1 + win_deref_long(&x);"

# Typed pointer arithmetic, arrays, and sizeof (Step 13)
assert_main 12 "int integer=7, sizeof_v=5; return integer + sizeof_v;"
assert_main 5  "int x=3; int y=5; int *p=&x; return *(p - 1);"
assert_main 3  "int x=3; int y=5; int *p=&y; return *(p + 1);"
assert_main 3  "int x=3; int y=5; int *p=&y; return *(1 + p);"
assert_main 42 "int x=3; int y=5; int *p=&y; *(p + 1)=42; return x;"
assert_main 2  "int a[4]; int *p=a + 3; int *q=a + 1; return p - q;"
assert_main 3  "int a[4]; return &a[3] - &a[0];"

assert_main 3  "int a[2]; *a=1; *(a + 1)=2; int *p; p=a; return *p + *(p + 1);"
assert_main 60 "int a[3]; a[0]=10; a[1]=20; a[2]=30; return a[0] + a[1] + a[2];"
assert_main 30 "int a[4]; for (int i=0; i < 4; i=i+1) a[i]=i*10; return a[3];"
assert_main 42 "int a[3]; a[2]=42; return 2[a];"
assert_main 99 "int a[3]; int *p=a; p[1]=99; return a[1];"
assert_main 33 "int x=11, y=22; int *ptrs[2]; ptrs[0]=&x; ptrs[1]=&y; return *ptrs[0] + *ptrs[1];"

assert_main 42 "int a[2][3]; int *p=a; *p=0; *(p + 5)=42; return a[1][2];"
assert_main 10 "int a[2][3]; a[0][0]=1; a[0][2]=2; a[1][0]=3; a[1][2]=4; return a[0][0] + a[0][2] + a[1][0] + a[1][2];"
assert_main 1  "int a[2][3]; return &a[1] - &a[0];"
assert_main 4  "int a[4]; int *p=&a + 1; return p - a;"

assert_main 8  "int x; return sizeof(x);"
assert_main 8  "int x; return sizeof x;"
assert_main 8  "int *p; return sizeof(p);"
assert_main 32 "int a[4]; return sizeof(a);"
assert_main 8  "int a[4]; return sizeof(a + 0);"
assert_main 48 "int a[2][3]; return sizeof(a);"
assert_main 24 "int a[2][3]; return sizeof(a[0]);"
assert_main 8  "int a[2][3]; return sizeof(a[0][0]);"
assert_main 8  "return sizeof(1 + 2);"

assert_main 10 "int a[4]; a[0]=1; a[1]=2; a[2]=3; a[3]=4; return sum_long_arr(a, 4);"
assert_main 27 "int a[4]; for (int i=0; i < 4; i=i+1) a[i]=i+5; return 1 + sum_long_arr(a, 4);"
assert_target_main 10 "windows" "int a[4]; a[0]=1; a[1]=2; a[2]=3; a[3]=4; return win_sum_long_arr(a, 4);"
assert_target_main 27 "windows" "int a[4]; for (int i=0; i < 4; i=i+1) a[i]=i+5; return 1 + win_sum_long_arr(a, 4);"

# Function definitions, parameters, recursion, void, prototypes (Step 14)
assert 32 "int ret32(void) { return 32; } int main(void) { return ret32(); }"
assert 7  "int my_add2(int a, int b) { return a + b; } int main(void) { return my_add2(3, 4); }"
assert 1  "int my_sub2(int a, int b) { return a - b; } int main(void) { return my_sub2(4, 3); }"
assert 21 "int my_sum6(int a, int b, int c, int d, int e, int f) { return a + b + c + d + e + f; } int main(void) { return my_sum6(1, 2, 3, 4, 5, 6); }"
assert 55 "int fib(int n) { if (n <= 1) return n; return fib(n - 1) + fib(n - 2); } int main(void) { return fib(10); }"
assert 120 "int fact(int n) { if (n <= 1) return 1; return n * fact(n - 1); } int main(void) { return fact(5); }"

# Mutual recursion and forward declarations
assert 1 "int is_odd(int n); int is_even(int n) { if (n == 0) return 1; return is_odd(n - 1); } int is_odd(int n) { if (n == 0) return 0; return is_even(n - 1); } int main(void) { return is_even(8); }"
assert 0 "int is_odd(int); int is_even(int n) { if (n == 0) return 1; return is_odd(n - 1); } int is_odd(int n) { if (n == 0) return 0; return is_even(n - 1); } int main(void) { return is_even(7); }"

# Pointer params, returning pointers, void functions, and array param decay
assert 99 "void set_val(int *p, int v) { *p = v; return; } int main(void) { int x = 10; set_val(&x, 99); return x; }"
assert 42 "void swap(int *a, int *b) { int tmp = *a; *a = *b; *b = tmp; } int main(void) { int x = 10, y = 42; swap(&x, &y); return x; }"
assert 30 "int *elem_ptr(int *base, int idx) { return base + idx; } int main(void) { int a[4]; a[2] = 30; return *elem_ptr(a, 2); }"
assert 42 "int *elem_ptr(int *base, int idx) { return base + idx; } int main(void) { int a[4]; *elem_ptr(a, 3) = 42; return a[3]; }"
assert 8  "int arr_param_size(int a[4]) { return sizeof(a); } int main(void) { int x[4]; return arr_param_size(x); }"
assert 10 "int arr_sum(int a[4], int n) { int s = 0; for (int i = 0; i < n; i = i + 1) s = s + a[i]; return s; } int main(void) { int a[4]; a[0]=1; a[1]=2; a[2]=3; a[3]=4; return arr_sum(a, 4); }"
assert 7  "int inc_param(int x) { int *p = &x; *p = *p + 2; return x; } int main(void) { int a = 5; return inc_param(a); }"

# Windows ABI callee + caller verification (6 args including 48(%rbp) and 56(%rbp))
assert_target 21 "windows" "int my_win6(int a, int b, int c, int d, int e, int f) { return a + b + c + d + e + f; } int main(void) { return my_win6(1, 2, 3, 4, 5, 6); }"
assert_target 22 "windows" "int my_win6(int a, int b, int c, int d, int e, int f) { return a + b + c + d + e + f; } int main(void) { return 1 + my_win6(1, 2, 3, 4, 5, 6); }"
assert_target 31 "windows" "int my_win6(int a, int b, int c, int d, int e, int f) { int z = 10; return a + b + c + d + e + f + z; } int main(void) { return my_win6(1, 2, 3, 4, 5, 6); }"

# GCC ms_abi caller directly invoking mibicc --target=windows callee
cat << 'EOF' > tmp_win_abi_harness.c
long __attribute__((ms_abi)) my_win_callee6(long a, long b, long c, long d, long e, long f);
int main(void) {
    long r = my_win_callee6(10, 20, 30, 40, 50, 60);
    return (int)(r == 210);
}
EOF
./mibicc --target=windows -e "int my_win_callee6(int a, int b, int c, int d, int e, int f) { int tmp = 100; return a + b + c + d + e + f + tmp - 100; }" -o tmp.s
gcc -static -z noexecstack -o tmp tmp.s tmp_win_abi_harness.c
./tmp
actual="$?"
if [ "$actual" = "1" ]; then
  echo "[windows cross-ABI GCC->mibicc 6-arg callee] => 1"
else
  echo "[windows cross-ABI GCC->mibicc 6-arg callee] => 1 expected, got $actual"
  exit 1
fi

# Lexical block scoping (including DEVLOG Section 4 "39" test & sequential for-loops)
assert_main 39 "int x = 3; int y = 0; { int x = 9; y = x; } return 10 * x + y;"
assert_main 3  "int x = 2; { x = 3; } return x;"
assert_main 2  "int x = 2; { int x = 3; } return x;"
assert 2       "int f(int x) { { int x = 99; } return x; } int main(void) { return f(2); }"
assert_main 12 "int s = 0; for (int i = 0; i < 3; i = i + 1) s = s + i; for (int i = 0; i < 3; i = i + 1) s = s + 3; return s;"
assert_main 55 "int i = 55; for (int i = 0; i < 3; i = i + 1) { int i = 99; } return i;"

# C comments (// and /* ... */)
assert 42 "// line comment
/* block comment
   spanning multiple lines */
int /* inline */ main(void) {
    int x = 40; // end-of-line
    return x + 2;
}"

# File input, -o output file, and stdin ('-') input tests
cat << 'EOF' > tmp_input.c
// Real file test
int add_three(int a, int b, int c) {
    return a + b + c;
}
int main(void) {
    return add_three(10, 20, 12);
}
EOF
./mibicc tmp_input.c -o tmp.s
gcc -static -z noexecstack -o tmp tmp.s test_helpers.o
./tmp
if [ "$?" = "42" ]; then
  echo "[file input + -o] => 42"
else
  echo "[file input + -o] failed"
  exit 1
fi

echo "int main(void) { return 77; }" | ./mibicc - -o tmp.s
gcc -static -z noexecstack -o tmp tmp.s test_helpers.o
./tmp
if [ "$?" = "77" ]; then
  echo "[stdin input] => 77"
else
  echo "[stdin input] failed"
  exit 1
fi

# Safe runtime div by zero must NOT crash compiler at compile time (constant folding guard)
./mibicc -e "int main(void) { int x = 1 / 0; return 0; }" -o tmp.s
echo "[compile-time 1/0 guard] => compiled cleanly without SIGFPE"

# Error and security edge cases
assert_error "int main(void) { return &3; }"
assert_error "int main(void) { int x = 1; return &(x + 1); }"
assert_error "int main(void) { int x = 1; &x = 5; }"
assert_error "int main(void) { 3 = 5; }"
assert_error "int main(void) { int x = 1; return &&x; }"
assert_error "int main(void) { return *42; }"
assert_error "int main(void) { int x = 42; return *x; }"
assert_error "int main(void) { int a[2]; a = 0; }"
assert_error "int main(void) { int x; int x; }"
assert_error "int f(int x) { int x = 1; return x; } int main(void) { return 0; }"
assert_error "int f(int x, int x) { return x; } int main(void) { return 0; }"
assert_error "int main(void) { x = 3; return x; }"
assert_error "int main(void) { int a[0]; }"
assert_error "int main(void) { int a[1000000][1000000]; return 0; }"
assert_error "int main(void) { return 99999999999999999999999; }"
assert_error "int main(void) { return 123abc; }"
assert_error "int main(void) { /* unclosed"
assert_error "int main(void) { int x; int y; return &x + &y; }"
assert_error "int main(void) { int x; return 1 - &x; }"
assert_error "int main(void) { void x; return 0; }"
assert_error "void f(void) { return; } int main(void) { int x = f(); return 0; }"
assert_error "int f(void) { return 1; } int f(void) { return 2; } int main(void) { return f(); }"

# Missing file error check
if ./mibicc nonexistent_file_12345.c -o tmp.s 2>/dev/null; then
  echo "nonexistent_file_12345.c => expected error, but succeeded"
  exit 1
else
  echo "[missing file error] => error (as expected)"
fi

# Deep nesting crash protection (DoS test: 400 nested parens must fail cleanly, not SIGSEGV)
deep_parens=$(python3 -c 'print("int main(void) { return " + "(" * 400 + "1" + ")" * 400 + "; }")')
./mibicc -e "$deep_parens" -o tmp.s 2>/dev/null
rc="$?"
if [ "$rc" -ne 1 ]; then
  echo "[deep paren DoS guard] => expected exit 1, got $rc"
  exit 1
else
  echo "[deep paren DoS guard] => rejected cleanly (exit 1, no crash)"
fi

# Global variables, char type, and string/char literals (Step 15)
assert 0  "int g1; int g2[4]; int main(void) { return g1; }"
assert 20 "int g1; int g2[4]; int main(void) { g1=5; g2[0]=1; g2[3]=14; return g1 + g2[0] + g2[3]; }"
assert 42 "int g = 42; int main(void) { return g; }"
assert 15 "int g = 10 + 5; int main(void) { return g; }"
assert 7  "int g = 7; int main(void) { int g = 3; return g + 4; }"
assert 10 "int g = 7; int main(void) { { int g = 3; } return g + 3; }"
assert 55 "int g = 10; int *gp = &g; int main(void) { *gp = 55; return g; }"

# char type, 1-byte loads/stores, sign extension, and promotions
assert_main 1   "char x = 1; return x;"
assert_main 3   "char x = 1; char y = 2; return x + y;"
assert_main 1   "char x = -1; return x == -1;"
assert_main 1   "char x; return (x = 257);"
assert_main 1   "char a[3]; a[0] = -1; a[1] = 2; a[2] = 3; int y = 4; return a[0] + y == 3;"
assert_main 6   "char a[3]; a[0] = 1; a[1] = 2; a[2] = 3; return a[0] + a[1] + a[2];"
assert_main 1   "char x; return sizeof(x);"
assert_main 1   "return sizeof(char);"
assert_main 8   "return sizeof(int);"
assert_main 8   "char x = 1; return sizeof(x + 1);"
assert_main 10  "char a[10]; return sizeof(a);"

# char parameters on Linux and Windows ABIs
assert 15 "int sum_char(char a, char b, char c, char d, char e, char f) { return a + b + c + d + e + f; } int main(void) { return sum_char(1, 2, 3, 4, 5, 0); }"
assert 4  "int sub_char(char a, char b, char c) { return a - b - c; } int main(void) { return sub_char(7, 2, 1); }"
assert_target 21 "windows" "int win_sum_char6(char a, char b, char c, char d, char e, char f) { return a + b + c + d + e + f; } int main(void) { return win_sum_char6(1, 2, 3, 4, 5, 6); }"

# String literals and escapes
assert_main 0   'return ""[0];'
assert_main 1   'return sizeof("");'
assert_main 97  'return "abc"[0];'
assert_main 98  'return "abc"[1];'
assert_main 99  'return "abc"[2];'
assert_main 0   'return "abc"[3];'
assert_main 4   'return sizeof("abc");'
assert_main 98  'char *p = "abc"; return p[1];'
assert_main 99  'char *p = "abc" + 2; return *p;'
assert_main 7   'return "\a"[0];'
assert_main 8   'return "\b"[0];'
assert_main 9   'return "\t"[0];'
assert_main 10  'return "\n"[0];'
assert_main 11  'return "\v"[0];'
assert_main 12  'return "\f"[0];'
assert_main 13  'return "\r"[0];'
assert_main 0   'return "\0"[0];'
assert_main 97  'return "\x61"[0];'
assert_main 97  'return "\141"[0];'
assert 104 'char *g_msg = "hello"; int main(void) { return g_msg[0]; }'
assert 101 'char g_buf[6] = "hello"; int main(void) { return g_buf[1]; }'

# Character literals
assert_main 97  "return 'a';"
assert_main 10  "return '\n';"
assert_main 39  "return '\'';"
assert_main 92  "return '\\\\';"
assert_main 8   "return sizeof('a');"

# Step 15 error checks
assert_error 'int main(void) { char *s = "unclosed; return 0; }'
assert_error 'int main(void) { return "\x"[0]; }'
assert_error "int main(void) { return ''; }"
assert_error "int main(void) { return 'ab'; }"
assert_error "int a = 1; int b = a; int main(void) { return 0; }"
assert_error "int g; int g; int main(void) { return 0; }"
assert_error "int f; int f(void) { return 0; } int main(void) { return 0; }"
assert_error "int f(void) { return 0; } int f; int main(void) { return 0; }"

# Structs, unions, and typedefs (Step 16)
assert_main 1  "struct { int a; int b; } x; x.a = 1; x.b = 2; return x.a;"
assert_main 2  "struct { int a; int b; } x; x.a = 1; x.b = 2; return x.b;"
assert_main 16 "struct { char a; int b; } x; return sizeof(x);"
assert_main 16 "struct { int a; char b; } x; return sizeof(x);"
assert_main 3  "struct { char a; char b; char c; } x; return sizeof(x);"
assert_main 32 "struct { char a; int b; } x[2]; return sizeof(x);"
assert_main 12 "struct { int a; int b; } x; int *p = &x.a; *p = 12; return x.a;"
assert_main 6  "struct { char a[3]; int b; } x; x.a[0] = 1; x.a[1] = 2; x.a[2] = 3; return x.a[0] + x.a[1] + x.a[2];"

# Tagged structs, nested structs, and arrow (->) operator
assert_main 7  "struct S { int a; int b; }; struct S x; x.a = 3; x.b = 4; return x.a + x.b;"
assert_main 42 "struct S { int a; int b; } x; struct S *p = &x; p->a = 10; p->b = 32; return x.a + x.b;"
assert_main 99 "struct Inner { int v; }; struct Outer { int k; struct Inner in; }; struct Outer o; o.in.v = 99; struct Outer *p = &o; return p->in.v;"
assert_main 10 "struct S { int a; int b; }; struct S x; x.a = 3; x.b = 7; struct S y; y = x; return y.a + y.b;"
assert_main 24 "struct S { char a; int b; char c; }; struct S x; x.a = 1; x.b = 20; x.c = 3; struct S y = x; return y.a + y.b + y.c;"
assert 30 "struct Node { int val; struct Node *next; }; int sum_list(struct Node *n) { int s = 0; while (n) { s = s + n->val; n = n->next; } return s; } int main(void) { struct Node a, b, c; a.val = 5; b.val = 10; c.val = 15; a.next = &b; b.next = &c; c.next = 0; return sum_list(&a); }"
assert 42 "struct Point { int x; int y; }; struct Point g_pt; int main(void) { g_pt.x = 20; g_pt.y = 22; return g_pt.x + g_pt.y; }"

# Unions (shared offset 0, size = max member aligned)
assert_main 8  "union { int a; char b; } u; return sizeof(u);"
assert_main 42 "union { int a; char b; } u; u.a = 0; u.b = 42; return u.a;"
assert_main 2  "union U { int a; char b[4]; }; union U u; u.a = 258; return (u.b[0] == 2) + (u.b[1] == 1);"

# Typedefs (file scope, block scope, forward struct typedefs, tag vs var namespace)
assert 42 "typedef int MyInt; MyInt main(void) { MyInt x = 40; return x + 2; }"
assert 32 "typedef int Arr4[4]; int main(void) { Arr4 a; return sizeof(a); }"
assert 15 "typedef struct Node Node; struct Node { int v; Node *next; }; int main(void) { Node a, b; a.v = 5; b.v = 10; a.next = &b; return a.v + a.next->v; }"
assert 11 "typedef struct { int a; char b; } Pair; int main(void) { Pair p; p.a = 10; p.b = 1; return p.a + p.b; }"
assert_main 9  "typedef int T; int a = sizeof(T); { typedef char T; a = a + sizeof(T); } return a;"
assert_main 15 "struct Foo { int x; }; int Foo = 10; struct Foo f; f.x = 5; return Foo + f.x;"

# Step 16 error checks
assert_error "struct Foo x; int main(void) { return 0; }"
assert_error "typedef struct Foo Foo; Foo x; int main(void) { return 0; }"
assert_error "struct S { int a; int a; }; int main(void) { return 0; }"
assert_error "struct S { int a; }; int main(void) { struct S x; return x.b; }"
assert_error "int main(void) { int x = 1; return x.a; }"
assert_error "struct S { int a; }; struct S { int a; }; int main(void) { return 0; }"
assert_error "struct S { int a; }; union S x; int main(void) { return 0; }"
assert_error "typedef int T = 5; int main(void) { return 0; }"

# Logical operators, ternary, comma, compound assignment, and ++/-- (Step 17)
assert_main 1  "return !0;"
assert_main 0  "return !1;"
assert_main 0  "return !42;"
assert_main 1  "return !!42;"
assert_main 1  "return 1 && 2;"
assert_main 0  "return 1 && 0;"
assert_main 0  "return 0 && 1;"
assert_main 1  "return 0 || 2;"
assert_main 0  "return 0 || 0;"
assert_main 0  "int x = 0; if (0 && (x = 1)) return 99; return x;"
assert_main 0  "int x = 0; if (1 || (x = 1)) return x; return 99;"
assert_main 42 "int *p = 0; if (p && *p) return 1; return 42;"

assert_main 10 "return 1 ? 10 : 20;"
assert_main 20 "return 0 ? 10 : 20;"
assert_main 2  "return 0 ? 1 : 1 ? 2 : 3;"
assert_main 3  "return (1, 2, 3);"

assert_main 15 "int i = 10; i += 5; return i;"
assert_main 5  "int i = 10; i -= 5; return i;"
assert_main 50 "int i = 10; i *= 5; return i;"
assert_main 2  "int i = 10; i /= 5; return i;"
assert_main 30 "int a[3]; a[0] = 1; a[1] = 20; a[2] = 3; int i = 1; a[i++] += 10; return a[1] + (i == 2 ? 0 : 99);"
assert_main 99 "char *p = \"abc\"; p += 2; return *p;"
assert_main 15 "char c = 10; c += 5; return c;"

assert_main 6  "int i = 5; return ++i;"
assert_main 5  "int i = 5; return i++;"
assert_main 6  "int i = 5; i++; return i;"
assert_main 4  "int i = 5; return --i;"
assert_main 5  "int i = 5; return i--;"
assert_main 4  "int i = 5; i--; return i;"
assert_main 97 "char *p = \"abc\"; return *p++;"
assert_main 98 "char *p = \"abc\"; p++; return *p;"
assert_main 11 "int x = 10; int *p = &x; (*p)++; return x;"

# break, continue, switch, case, default, and enum
assert_main 3  "int i = 0; for (; i < 10; i++) { if (i == 3) break; } return i;"
assert_main 4  "int i = 0; while (i < 10) { i++; if (i == 4) break; } return i;"
assert_main 25 "int s = 0; for (int i = 0; i < 10; i++) { if (i / 2 * 2 == i) continue; s += i; } return s;"
assert_main 18 "int i = 0, s = 0; while (i < 6) { i++; if (i == 3) continue; s += i; } return s;"
assert_main 6  "int x = 2, y = 0; switch (x) { case 1: y = 10; break; case 2: y = 6; break; default: y = 99; } return y;"
assert_main 30 "int x = 1, y = 0; switch (x) { case 1: y += 10; case 2: y += 20; break; case 3: y += 40; } return y;"
assert_main 99 "int x = 50, y = 0; switch (x) { case 1: y = 1; break; default: y = 99; } return y;"
assert_main 12 "int x = -1, y = 0; switch (x) { case -1: y = 12; break; case 1 + 2: y = 3; break; } return y;"
assert_main 8  "int s = 0; for (int i = 0; i < 5; i++) { switch (i) { case 2: continue; default: s += i; } } return s;"

assert_main 11 "enum { E_A, E_B = 10, E_C, }; return E_A + E_C;"
assert_main 20 "enum Kind { K_ONE = 1, K_TWO }; enum Kind k = K_TWO; switch (k) { case K_ONE: return 10; case K_TWO: return 20; } return 0;"

# Step 17 error checks
assert_error "int main(void) { break; return 0; }"
assert_error "int main(void) { continue; return 0; }"
assert_error "int main(void) { case 1: return 0; }"
assert_error "int main(void) { default: return 0; }"
assert_error "int main(void) { switch (1) { case 1: break; case 1: break; } return 0; }"
assert_error "int main(void) { switch (1) { default: break; default: break; } return 0; }"
assert_error "int main(void) { int x = 1; switch (1) { case x: break; } return 0; }"
assert_error "int main(void) { enum { A, A }; return 0; }"
assert_error "int main(void) { enum { A }; A = 5; return 0; }"

# Step 18: Integer widths, casts, and preprocessor
assert_main 2   "return sizeof(short);"
assert_main 8   "return sizeof(long);"
assert_main 1   "return sizeof(_Bool);"
assert_main 255 "return (unsigned char)-1;"
assert_main 1   "return (char)257;"
assert_main 1   "_Bool b = 42; return b;"
assert_main 0   "_Bool b = 0; return b;"
assert_main 1   "short s = -1; unsigned short us = (unsigned short)s; return us == 65535;"
assert_main 42  "long x = 40; int y = 2; return (int)(x + y);"
assert_main 1   "unsigned int a = -1; return a > 1;"
assert_main 98  'char *p = "abc"; void *vp = p; return *((char *)vp + 1);'

assert 42 "#define ANS 42
int main(void) { return ANS; }"
assert 15 "#define ADD(a, b) ((a) + (b))
int main(void) { return ADD(7, 8); }"
assert 10 "#define X 10
#undef X
#define X 10
int main(void) { return X; }"
assert 1 "#ifdef __linux__
int main(void) { return 1; }
#else
int main(void) { return 2; }
#endif"
assert 3 "#define A 1
#if defined(B)
int main(void) { return 1; }
#elif A == 1
int main(void) { return 3; }
#else
int main(void) { return 4; }
#endif"
assert 1 "#include <stdbool.h>
#include <stddef.h>
int main(void) { bool ok = true; void *p = NULL; size_t sz = sizeof(int); return ok && p == 0 && sz == 8; }"
assert 3 "#include <stdio.h>
#include <string.h>
int main(void) { return (int)strlen(\"abc\"); }"

assert_error "#if 1
int main(void) { return 0; }"
assert_error "#else
int main(void) { return 0; }
#endif"
assert_error "#unknown_directive
int main(void) { return 0; }"

# Step 18b: Self-hosting features (bitwise, shifts, modulo, static/extern/const, goto, initializers)
assert_main 1  "return 7 % 3;"
assert_main 13 "return 5 | 8 | 4;"
assert_main 6  "return 5 ^ 3;"
assert_main 4  "return 12 & 5;"
assert_main 20 "return 5 << 2;"
assert_main 5  "return 20 >> 2;"
assert_main 1  "return (~0) == -1;"
assert_main 14 "int x = 10; x |= 4; return x;"
assert_main 3  "int x = 15; x &= 3; return x;"
assert_main 42 "int x = 0; goto target; x = 99; target: x = 42; return x;"
assert 42 "static const int G = 42; static int helper(void) { return G; } int main(void) { return helper(); }"
assert 10 "int main(void) { static int arr[] = {1, 2, 3, 4}; return arr[0] + arr[1] + arr[2] + arr[3]; }"
assert 15 "struct P { int a; int b; }; struct P gp = {.b = 10, .a = 5}; int main(void) { return gp.a + gp.b; }"

# Step 19: do-while loops
assert_main 1  "int i = 0; do { i++; } while (0); return i;"
assert_main 10 "int i = 0, s = 0; do { s += i; i++; } while (i < 5); return s;"
assert_main 6  "int i = 0; do { i++; if (i == 6) break; } while (i < 20); return i;"
assert_main 18 "int i = 0, s = 0; do { i++; if (i == 3) continue; s += i; } while (i < 6); return s;"
assert_main 12 "int a = 0, c = 0; do { int b = 0; do { b++; c++; } while (b < 4); a++; } while (a < 3); return c;"

# Step 19: local aggregate, string-array, and designated initializers
assert_main 6   "int a[] = {1, 2, 3}; return a[0] + a[1] + a[2];"
assert_main 10  "int a[5] = {4, 6}; return a[0] + a[1] + a[2] + a[3] + a[4];"
assert_main 10  "int m[2][2] = {{1, 2}, {3, 4}}; return m[0][0] + m[0][1] + m[1][0] + m[1][1];"
assert_main 6   'char s[] = "hello"; return sizeof(s);'
assert_main 108 'char s[] = "hello"; return s[2] + s[5];'
assert_main 104 'char s[8] = "hi"; return s[0] + s[2] + s[7];'
assert_main 15  "struct P { int a; int b; }; struct P p = {5, 10}; return p.a + p.b;"
assert_main 20  "struct P { int a; int b; int c; }; struct P p = {.c = 15, .a = 5}; return p.a + p.b + p.c;"
assert_main 14  "struct P { int a; int b; }; struct P pts[] = {{1, 2}, {.b = 8, .a = 3}}; return pts[0].a + pts[0].b + pts[1].a + pts[1].b;"
assert_main 11  "int x = 5; int a[2] = {x + 1, x}; return a[0] + a[1];"
assert_main 42  "union U { int a; char b; }; union U u = {.b = 42}; return u.b;"

# Step 19: function pointers & indirect calls
assert 5  "int fp_add(int a, int b) { return a + b; } int main(void) { int (*fp)(int, int) = fp_add; return fp(2, 3); }"
assert 9  "int fp_mul(int a, int b) { return a * b; } int main(void) { int (*fp)(int, int) = &fp_mul; return (*fp)(3, 3); }"
assert 11 "int fp_add(int a, int b) { return a + b; } int fp_apply(int (*op)(int, int), int x, int y) { return op(x, y); } int main(void) { return fp_apply(fp_add, 5, 6); }"
assert 25 "int fp_sq(int x) { return x * x; } typedef int (*fn1)(int); int main(void) { fn1 f = fp_sq; return f(5); }"
assert 14 "int fp_add(int a, int b) { return a + b; } int fp_sub(int a, int b) { return a - b; } int main(void) { int (*ops[2])(int, int) = {fp_add, fp_sub}; return ops[0](10, 2) + ops[1](5, 3); }"
assert 21 "int fp_add6(int a, int b, int c, int d, int e, int f) { return a+b+c+d+e+f; } int main(void) { int (*fp)(int,int,int,int,int,int) = fp_add6; return fp(1,2,3,4,5,6); }"
assert 7  "int fp_add(int a, int b) { return a + b; } int (*gfp)(int, int) = fp_add; int main(void) { return gfp(3, 4); }"
assert 13 "struct S { int (*cb)(int, int); }; int fp_add(int a, int b) { return a + b; } int main(void) { struct S s = {.cb = fp_add}; return s.cb(6, 7); }"
./mibicc --target=windows -e "int fp_add(int a, int b) { return a + b; } int main(void) { int (*fp)(int, int) = fp_add; return fp(2, 3); }" -o tmp.s && grep -q 'call \*%rax' tmp.s && echo "[windows] indirect call asm => OK" || exit 1

# Step 19: preprocessor (#, ##, __VA_ARGS__, __FILE__, __LINE__, #pragma once, #error)
assert 250 '#define STR(x) #x
int main(void) { char *s = STR(hello   world); return s[0] + s[5] + s[8]; }'
assert 42  '#define CAT(a, b) a ## b
int main(void) { int xy = 42; return CAT(x, y); }'
assert 30  '#define SUM3(a, b, c) ((a)+(b)+(c))
#define CALL(fn, ...) fn(__VA_ARGS__)
int main(void) { return CALL(SUM3, 5, 10, 15); }'
assert 15  '#define PICK(a, ...) sum_pair(a, ##__VA_ARGS__)
int sum_pair(int a, int b) { return a + b; }
int main(void) { return PICK(5, 10); }'
assert 1   '#define _L __LINE__
int main(void) { int ln = _L; return ln == 2 && __FILE__[0] != 0; }'
assert 0   '#pragma once
int main(void) { return 0; }'
cat << 'EOF' > /tmp/mibicc_once_test.h
#pragma once
int once_val = 42;
EOF
cat << 'EOF' > /tmp/mibicc_once_main.c
#include "/tmp/mibicc_once_test.h"
#include "/tmp/mibicc_once_test.h"
int main(void) { return once_val; }
EOF
./mibicc /tmp/mibicc_once_main.c -o tmp.s || exit 1
gcc -static -z noexecstack -o tmp tmp.s test_helpers.o || exit 1
./tmp; actual="$?"; rm -f /tmp/mibicc_once_test.h /tmp/mibicc_once_main.c
if [ "$actual" != "42" ]; then echo "#pragma once => 42 expected, got $actual"; exit 1; fi
echo "#pragma once => 42"
assert_error '#error "boom"
int main(void) { return 0; }'

tb_report flush
echo OK
