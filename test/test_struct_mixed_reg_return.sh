#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/main.c" <<'SRC'
struct M { int i; double d; };

struct M make_mixed(void);

int main(void) {
    struct M m = make_mixed();
    return (m.i == 7 && m.d == 1.5) ? 0 : 23;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/struct_mixed_reg_return.c" > "$TMP_DIR/make.s"
gcc -c -o "$TMP_DIR/main.o" "$TMP_DIR/main.c"
gcc -no-pie "$TMP_DIR/make.s" "$TMP_DIR/main.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL struct_mixed_reg_return: expected exit 0, got $result"
    exit 1
fi

cat > "$TMP_DIR/gcc_make.c" <<'SRC'
struct M { int i; double d; };

struct M gcc_make_mixed(void) {
    struct M m = { 7, 1.5 };
    return m;
}
SRC

cat > "$TMP_DIR/lc_main.c" <<'SRC'
struct M { int i; double d; };

struct M gcc_make_mixed(void);

int main(void) {
    double clobber = 2.5;
    struct M m = gcc_make_mixed();
    return m.i + (int)m.d + (int)clobber - 10;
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
    echo "FAIL struct_mixed_reg_return caller: expected exit 0, got $caller_result"
    exit 1
fi

echo "PASS struct_mixed_reg_return"
