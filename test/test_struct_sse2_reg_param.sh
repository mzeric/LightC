#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/check_pair.c" <<'SRC'
struct P { double a; double b; };

int check_pair(struct P p) {
    return (p.a == 1.5 && p.b == 3.5) ? 0 : 29;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/struct_sse2_reg_param.c" > "$TMP_DIR/main.s"
gcc -c -o "$TMP_DIR/check_pair.o" "$TMP_DIR/check_pair.c"
gcc -no-pie "$TMP_DIR/main.s" "$TMP_DIR/check_pair.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL struct_sse2_reg_param caller: expected exit 0, got $result"
    exit 1
fi

cat > "$TMP_DIR/lc_check_pair.c" <<'SRC'
struct P { double a; double b; };

int lc_check_pair(struct P p) {
    return ((int)p.a == 1 && (int)p.b == 3) ? 0 : 31;
}
SRC

cat > "$TMP_DIR/gcc_main.c" <<'SRC'
struct P { double a; double b; };

int lc_check_pair(struct P p);

int main(void) {
    struct P p = { 1.5, 3.5 };
    return lc_check_pair(p);
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_check_pair.c" > "$TMP_DIR/lc_check_pair.s"
gcc -c -o "$TMP_DIR/gcc_main.o" "$TMP_DIR/gcc_main.c"
gcc -no-pie "$TMP_DIR/lc_check_pair.s" "$TMP_DIR/gcc_main.o" -o "$TMP_DIR/callee"

set +e
timeout 3 "$TMP_DIR/callee"
callee_result=$?
set -e

if [ "$callee_result" -ne 0 ]; then
    echo "FAIL struct_sse2_reg_param callee: expected exit 0, got $callee_result"
    exit 1
fi

echo "PASS struct_sse2_reg_param"
