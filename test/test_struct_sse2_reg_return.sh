#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/gcc_main.c" <<'SRC'
struct P { double a; double b; };

struct P make_pair(void);

int main(void) {
    struct P p = make_pair();
    return (p.a == 1.5 && p.b == 3.5) ? 0 : 37;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/struct_sse2_reg_return.c" > "$TMP_DIR/make_pair.s"
gcc -c -o "$TMP_DIR/gcc_main.o" "$TMP_DIR/gcc_main.c"
gcc -no-pie "$TMP_DIR/make_pair.s" "$TMP_DIR/gcc_main.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL struct_sse2_reg_return callee: expected exit 0, got $result"
    exit 1
fi

cat > "$TMP_DIR/lc_ptr_return.c" <<'SRC'
struct P { double a; double b; };

static struct P g = { 1.5, 3.5 };
static struct P *gp = &g;

struct P ret_pair_from_ptr(void) {
    return *gp;
}
SRC

cat > "$TMP_DIR/gcc_ptr_main.c" <<'SRC'
struct P { double a; double b; };

struct P ret_pair_from_ptr(void);

int main(void) {
    struct P p = ret_pair_from_ptr();
    return (p.a == 1.5 && p.b == 3.5) ? 0 : 41;
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_ptr_return.c" > "$TMP_DIR/lc_ptr_return.s"
gcc -c -o "$TMP_DIR/gcc_ptr_main.o" "$TMP_DIR/gcc_ptr_main.c"
gcc -no-pie "$TMP_DIR/lc_ptr_return.s" "$TMP_DIR/gcc_ptr_main.o" -o "$TMP_DIR/ptr_return"

set +e
timeout 3 "$TMP_DIR/ptr_return"
ptr_result=$?
set -e

if [ "$ptr_result" -ne 0 ]; then
    echo "FAIL struct_sse2_reg_return pointer callee: expected exit 0, got $ptr_result"
    exit 1
fi

cat > "$TMP_DIR/gcc_make_pair.c" <<'SRC'
struct P { double a; double b; };

struct P gcc_make_pair(void) {
    struct P p = { 1.5, 3.5 };
    return p;
}
SRC

cat > "$TMP_DIR/lc_main.c" <<'SRC'
struct P { double a; double b; };

struct P gcc_make_pair(void);

int main(void) {
    double clobber = 2.5;
    struct P p = gcc_make_pair();
    return (int)p.a + (int)p.b + (int)clobber - 6;
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_main.c" > "$TMP_DIR/lc_main.s"
gcc -c -o "$TMP_DIR/gcc_make_pair.o" "$TMP_DIR/gcc_make_pair.c"
gcc -no-pie "$TMP_DIR/lc_main.s" "$TMP_DIR/gcc_make_pair.o" -o "$TMP_DIR/caller"

set +e
timeout 3 "$TMP_DIR/caller"
caller_result=$?
set -e

if [ "$caller_result" -ne 0 ]; then
    echo "FAIL struct_sse2_reg_return caller: expected exit 0, got $caller_result"
    exit 1
fi

echo "PASS struct_sse2_reg_return"
