#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/gcc_main.c" <<'SRC'
struct F2 { float a; float b; };

struct F2 make_float_pair(void);

int main(void) {
    struct F2 p = make_float_pair();
    return (p.a == 1.5f && p.b == 3.5f) ? 0 : 53;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/struct_float_pair_reg_return.c" > "$TMP_DIR/make_float_pair.s"
gcc -c -o "$TMP_DIR/gcc_main.o" "$TMP_DIR/gcc_main.c"
gcc -no-pie "$TMP_DIR/make_float_pair.s" "$TMP_DIR/gcc_main.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL struct_float_pair_reg_return callee: expected exit 0, got $result"
    exit 1
fi

cat > "$TMP_DIR/gcc_make_float_pair.c" <<'SRC'
struct F2 { float a; float b; };

struct F2 gcc_make_float_pair(void) {
    struct F2 p = { 1.5f, 3.5f };
    return p;
}
SRC

cat > "$TMP_DIR/lc_main.c" <<'SRC'
struct F2 { float a; float b; };

struct F2 gcc_make_float_pair(void);

int main(void) {
    struct F2 p = gcc_make_float_pair();
    return (int)p.a + (int)p.b - 4;
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_main.c" > "$TMP_DIR/lc_main.s"
gcc -c -o "$TMP_DIR/gcc_make_float_pair.o" "$TMP_DIR/gcc_make_float_pair.c"
gcc -no-pie "$TMP_DIR/lc_main.s" "$TMP_DIR/gcc_make_float_pair.o" -o "$TMP_DIR/caller"

set +e
timeout 3 "$TMP_DIR/caller"
caller_result=$?
set -e

if [ "$caller_result" -ne 0 ]; then
    echo "FAIL struct_float_pair_reg_return caller: expected exit 0, got $caller_result"
    exit 1
fi

cat > "$TMP_DIR/lc_make_float_four.c" <<'SRC'
struct F4 { float a; float b; float c; float d; };

struct F4 make_float_four(void) {
    struct F4 p = { 1.5f, 3.5f, 5.5f, 7.5f };
    return p;
}
SRC

cat > "$TMP_DIR/gcc_f4_main.c" <<'SRC'
struct F4 { float a; float b; float c; float d; };

struct F4 make_float_four(void);

int main(void) {
    struct F4 p = make_float_four();
    return (p.a == 1.5f && p.b == 3.5f &&
            p.c == 5.5f && p.d == 7.5f) ? 0 : 67;
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_make_float_four.c" > "$TMP_DIR/lc_make_float_four.s"
gcc -c -o "$TMP_DIR/gcc_f4_main.o" "$TMP_DIR/gcc_f4_main.c"
gcc -no-pie "$TMP_DIR/lc_make_float_four.s" "$TMP_DIR/gcc_f4_main.o" -o "$TMP_DIR/f4_return"

set +e
timeout 3 "$TMP_DIR/f4_return"
f4_result=$?
set -e

if [ "$f4_result" -ne 0 ]; then
    echo "FAIL struct_float_pair_reg_return f4 callee: expected exit 0, got $f4_result"
    exit 1
fi

echo "PASS struct_float_pair_reg_return"
