#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/check_mixed.c" <<'SRC'
struct M { int i; double d; };

int check_mixed(struct M m) {
    return (m.i == 7 && m.d == 1.5) ? 0 : 19;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/struct_mixed_reg_param.c" > "$TMP_DIR/out.s"
gcc -c -o "$TMP_DIR/check_mixed.o" "$TMP_DIR/check_mixed.c"
gcc -no-pie "$TMP_DIR/out.s" "$TMP_DIR/check_mixed.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL struct_mixed_reg_param: expected exit 0, got $result"
    exit 1
fi

cat > "$TMP_DIR/self.c" <<'SRC'
struct M { int i; double d; };

int check_mixed(struct M m) {
    return (m.i == 7 && (int)m.d == 1) ? 0 : 21;
}

int main(void) {
    struct M m = { 7, 1.5 };
    double clobber = 2.5;
    return check_mixed(m) + (int)clobber - 2;
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/self.c" > "$TMP_DIR/self.s"
gcc -no-pie "$TMP_DIR/self.s" -o "$TMP_DIR/self"

set +e
timeout 3 "$TMP_DIR/self"
self_result=$?
set -e

if [ "$self_result" -ne 0 ]; then
    echo "FAIL struct_mixed_reg_param self: expected exit 0, got $self_result"
    exit 1
fi

echo "PASS struct_mixed_reg_param"
