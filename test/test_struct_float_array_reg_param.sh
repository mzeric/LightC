#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/check_float_array.c" <<'SRC'
struct AF2 { float a[2]; };

int check_float_array(struct AF2 p) {
    return (p.a[0] == 1.5f && p.a[1] == 3.5f) ? 0 : 71;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/struct_float_array_reg_param.c" > "$TMP_DIR/main.s"
gcc -c -o "$TMP_DIR/check_float_array.o" "$TMP_DIR/check_float_array.c"
gcc -no-pie "$TMP_DIR/main.s" "$TMP_DIR/check_float_array.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL struct_float_array_reg_param caller: expected exit 0, got $result"
    exit 1
fi

cat > "$TMP_DIR/lc_check_float_array.c" <<'SRC'
struct AF2 { float a[2]; };

int lc_check_float_array(struct AF2 p) {
    return ((int)p.a[0] == 1 && (int)p.a[1] == 3) ? 0 : 79;
}
SRC

cat > "$TMP_DIR/gcc_main.c" <<'SRC'
struct AF2 { float a[2]; };

int lc_check_float_array(struct AF2 p);

int main(void) {
    struct AF2 p = { { 1.5f, 3.5f } };
    return lc_check_float_array(p);
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_check_float_array.c" > "$TMP_DIR/lc_check_float_array.s"
gcc -c -o "$TMP_DIR/gcc_main.o" "$TMP_DIR/gcc_main.c"
gcc -no-pie "$TMP_DIR/lc_check_float_array.s" "$TMP_DIR/gcc_main.o" -o "$TMP_DIR/callee"

set +e
timeout 3 "$TMP_DIR/callee"
callee_result=$?
set -e

if [ "$callee_result" -ne 0 ]; then
    echo "FAIL struct_float_array_reg_param callee: expected exit 0, got $callee_result"
    exit 1
fi

cat > "$TMP_DIR/lc_nested_main.c" <<'SRC'
struct Inner { float a; float b; };
struct Outer { struct Inner inner; };

int check_nested_float_pair(struct Outer p);

int main(void) {
    struct Outer p = { { 1.5f, 3.5f } };
    return check_nested_float_pair(p);
}
SRC

cat > "$TMP_DIR/check_nested_float_pair.c" <<'SRC'
struct Inner { float a; float b; };
struct Outer { struct Inner inner; };

int check_nested_float_pair(struct Outer p) {
    return (p.inner.a == 1.5f && p.inner.b == 3.5f) ? 0 : 83;
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_nested_main.c" > "$TMP_DIR/lc_nested_main.s"
gcc -c -o "$TMP_DIR/check_nested_float_pair.o" "$TMP_DIR/check_nested_float_pair.c"
gcc -no-pie "$TMP_DIR/lc_nested_main.s" "$TMP_DIR/check_nested_float_pair.o" -o "$TMP_DIR/nested_caller"

set +e
timeout 3 "$TMP_DIR/nested_caller"
nested_result=$?
set -e

if [ "$nested_result" -ne 0 ]; then
    echo "FAIL struct_float_array_reg_param nested caller: expected exit 0, got $nested_result"
    exit 1
fi

echo "PASS struct_float_array_reg_param"
