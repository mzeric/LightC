#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/check_float_pair.c" <<'SRC'
struct F2 { float a; float b; };

int check_float_pair(struct F2 p) {
    return (p.a == 1.5f && p.b == 3.5f) ? 0 : 43;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/struct_float_pair_reg_param.c" > "$TMP_DIR/main.s"
gcc -c -o "$TMP_DIR/check_float_pair.o" "$TMP_DIR/check_float_pair.c"
gcc -no-pie "$TMP_DIR/main.s" "$TMP_DIR/check_float_pair.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL struct_float_pair_reg_param caller: expected exit 0, got $result"
    exit 1
fi

cat > "$TMP_DIR/lc_check_float_pair.c" <<'SRC'
struct F2 { float a; float b; };

int lc_check_float_pair(struct F2 p) {
    return ((int)p.a == 1 && (int)p.b == 3) ? 0 : 47;
}
SRC

cat > "$TMP_DIR/gcc_main.c" <<'SRC'
struct F2 { float a; float b; };

int lc_check_float_pair(struct F2 p);

int main(void) {
    struct F2 p = { 1.5f, 3.5f };
    return lc_check_float_pair(p);
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_check_float_pair.c" > "$TMP_DIR/lc_check_float_pair.s"
gcc -c -o "$TMP_DIR/gcc_main.o" "$TMP_DIR/gcc_main.c"
gcc -no-pie "$TMP_DIR/lc_check_float_pair.s" "$TMP_DIR/gcc_main.o" -o "$TMP_DIR/callee"

set +e
timeout 3 "$TMP_DIR/callee"
callee_result=$?
set -e

if [ "$callee_result" -ne 0 ]; then
    echo "FAIL struct_float_pair_reg_param callee: expected exit 0, got $callee_result"
    exit 1
fi

cat > "$TMP_DIR/lc_f4_main.c" <<'SRC'
struct F4 { float a; float b; float c; float d; };

int check_float_four(struct F4 p);

int main(void) {
    struct F4 p = { 1.5f, 3.5f, 5.5f, 7.5f };
    return check_float_four(p);
}
SRC

cat > "$TMP_DIR/check_float_four.c" <<'SRC'
struct F4 { float a; float b; float c; float d; };

int check_float_four(struct F4 p) {
    return (p.a == 1.5f && p.b == 3.5f &&
            p.c == 5.5f && p.d == 7.5f) ? 0 : 61;
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_f4_main.c" > "$TMP_DIR/lc_f4_main.s"
gcc -c -o "$TMP_DIR/check_float_four.o" "$TMP_DIR/check_float_four.c"
gcc -no-pie "$TMP_DIR/lc_f4_main.s" "$TMP_DIR/check_float_four.o" -o "$TMP_DIR/f4_caller"

set +e
timeout 3 "$TMP_DIR/f4_caller"
f4_result=$?
set -e

if [ "$f4_result" -ne 0 ]; then
    echo "FAIL struct_float_pair_reg_param f4 caller: expected exit 0, got $f4_result"
    exit 1
fi

echo "PASS struct_float_pair_reg_param"
