#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/main.c" <<'SRC'
struct D { double x; };

struct D make_struct_double(void);

int main(void) {
    struct D d = make_struct_double();
    return d.x == 1.5 ? 0 : 17;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/struct_double_reg_return.c" > "$TMP_DIR/make.s"
gcc -c -o "$TMP_DIR/main.o" "$TMP_DIR/main.c"
gcc -no-pie "$TMP_DIR/make.s" "$TMP_DIR/main.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL struct_double_reg_return: expected exit 0, got $result"
    exit 1
fi

cat > "$TMP_DIR/gcc_make.c" <<'SRC'
struct D { double x; };

struct D gcc_make_struct_double(void) {
    struct D d = { 1.5 };
    return d;
}
SRC

cat > "$TMP_DIR/lc_main.c" <<'SRC'
struct D { double x; };

struct D gcc_make_struct_double(void);

int main(void) {
    double clobber = 2.5;
    struct D d = gcc_make_struct_double();
    return (int)d.x + (int)clobber - 3;
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_main.c" > "$TMP_DIR/lc_main.s"
gcc -c -o "$TMP_DIR/gcc_make.o" "$TMP_DIR/gcc_make.c"
gcc -no-pie "$TMP_DIR/lc_main.s" "$TMP_DIR/gcc_make.o" -o "$TMP_DIR/lc_caller"

set +e
timeout 3 "$TMP_DIR/lc_caller"
caller_result=$?
set -e

if [ "$caller_result" -ne 0 ]; then
    echo "FAIL struct_double_reg_return caller: expected exit 0, got $caller_result"
    exit 1
fi

echo "PASS struct_double_reg_return"
