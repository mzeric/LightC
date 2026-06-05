#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/gcc_main.c" <<'SRC'
struct AF2 { float a[2]; };

struct AF2 make_float_array(void);

int main(void) {
    struct AF2 p = make_float_array();
    return (p.a[0] == 1.5f && p.a[1] == 3.5f) ? 0 : 73;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/struct_float_array_reg_return.c" > "$TMP_DIR/make_float_array.s"
gcc -c -o "$TMP_DIR/gcc_main.o" "$TMP_DIR/gcc_main.c"
gcc -no-pie "$TMP_DIR/make_float_array.s" "$TMP_DIR/gcc_main.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL struct_float_array_reg_return callee: expected exit 0, got $result"
    exit 1
fi

cat > "$TMP_DIR/gcc_make_float_array.c" <<'SRC'
struct AF2 { float a[2]; };

struct AF2 gcc_make_float_array(void) {
    struct AF2 p = { { 1.5f, 3.5f } };
    return p;
}
SRC

cat > "$TMP_DIR/lc_main.c" <<'SRC'
struct AF2 { float a[2]; };

struct AF2 gcc_make_float_array(void);

int main(void) {
    struct AF2 p = gcc_make_float_array();
    return (int)p.a[0] + (int)p.a[1] - 4;
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_main.c" > "$TMP_DIR/lc_main.s"
gcc -c -o "$TMP_DIR/gcc_make_float_array.o" "$TMP_DIR/gcc_make_float_array.c"
gcc -no-pie "$TMP_DIR/lc_main.s" "$TMP_DIR/gcc_make_float_array.o" -o "$TMP_DIR/caller"

set +e
timeout 3 "$TMP_DIR/caller"
caller_result=$?
set -e

if [ "$caller_result" -ne 0 ]; then
    echo "FAIL struct_float_array_reg_return caller: expected exit 0, got $caller_result"
    exit 1
fi

cat > "$TMP_DIR/lc_make_nested_float_pair.c" <<'SRC'
struct Inner { float a; float b; };
struct Outer { struct Inner inner; };

struct Outer make_nested_float_pair(void) {
    struct Outer p = { { 1.5f, 3.5f } };
    return p;
}
SRC

cat > "$TMP_DIR/gcc_nested_main.c" <<'SRC'
struct Inner { float a; float b; };
struct Outer { struct Inner inner; };

struct Outer make_nested_float_pair(void);

int main(void) {
    struct Outer p = make_nested_float_pair();
    return (p.inner.a == 1.5f && p.inner.b == 3.5f) ? 0 : 89;
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_make_nested_float_pair.c" > "$TMP_DIR/lc_make_nested_float_pair.s"
gcc -c -o "$TMP_DIR/gcc_nested_main.o" "$TMP_DIR/gcc_nested_main.c"
gcc -no-pie "$TMP_DIR/lc_make_nested_float_pair.s" "$TMP_DIR/gcc_nested_main.o" -o "$TMP_DIR/nested_return"

set +e
timeout 3 "$TMP_DIR/nested_return"
nested_result=$?
set -e

if [ "$nested_result" -ne 0 ]; then
    echo "FAIL struct_float_array_reg_return nested callee: expected exit 0, got $nested_result"
    exit 1
fi

echo "PASS struct_float_array_reg_return"
