#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/check_struct_double.c" <<'SRC'
struct D { double x; };

int check_struct_double(struct D d) {
    return d.x == 1.5 ? 0 : 13;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/struct_double_reg_param.c" > "$TMP_DIR/out.s"
gcc -c -o "$TMP_DIR/check_struct_double.o" "$TMP_DIR/check_struct_double.c"
gcc -no-pie "$TMP_DIR/out.s" "$TMP_DIR/check_struct_double.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL struct_double_reg_param: expected exit 0, got $result"
    exit 1
fi

cat > "$TMP_DIR/self.c" <<'SRC'
struct D { double x; };

int check_struct_double(struct D d) {
    return (int)d.x - 1;
}

int main(void) {
    struct D d = { 1.5 };
    double clobber = 2.5;
    return check_struct_double(d) + (int)clobber - 2;
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/self.c" > "$TMP_DIR/self.s"
gcc -no-pie "$TMP_DIR/self.s" -o "$TMP_DIR/self"

set +e
timeout 3 "$TMP_DIR/self"
self_result=$?
set -e

if [ "$self_result" -ne 0 ]; then
    echo "FAIL struct_double_reg_param self: expected exit 0, got $self_result"
    exit 1
fi

echo "PASS struct_double_reg_param"
