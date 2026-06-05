#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/check_packed_unaligned.c" <<'SRC'
#pragma pack(push)
#pragma pack(1)
struct P { char c; double d; };
#pragma pack(pop)

int check_packed_unaligned(struct P p) {
    return (p.c == 7 && p.d == 1.5) ? 0 : 91;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/packed_unaligned_abi_param.c" > "$TMP_DIR/main.s"
gcc -c -o "$TMP_DIR/check_packed_unaligned.o" "$TMP_DIR/check_packed_unaligned.c"
gcc -no-pie "$TMP_DIR/main.s" "$TMP_DIR/check_packed_unaligned.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL packed_unaligned_abi_param caller: expected exit 0, got $result"
    exit 1
fi

cat > "$TMP_DIR/lc_check_packed_unaligned.c" <<'SRC'
#pragma pack(push)
#pragma pack(1)
struct P { char c; double d; };
#pragma pack(pop)

int lc_check_packed_unaligned(struct P p) {
    return (p.c == 7 && (int)p.d == 1) ? 0 : 97;
}
SRC

cat > "$TMP_DIR/gcc_main.c" <<'SRC'
#pragma pack(push)
#pragma pack(1)
struct P { char c; double d; };
#pragma pack(pop)

int lc_check_packed_unaligned(struct P p);

int main(void) {
    struct P p = { 7, 1.5 };
    return lc_check_packed_unaligned(p);
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_check_packed_unaligned.c" > "$TMP_DIR/lc_check_packed_unaligned.s"
gcc -c -o "$TMP_DIR/gcc_main.o" "$TMP_DIR/gcc_main.c"
gcc -no-pie "$TMP_DIR/lc_check_packed_unaligned.s" "$TMP_DIR/gcc_main.o" -o "$TMP_DIR/callee"

set +e
timeout 3 "$TMP_DIR/callee"
callee_result=$?
set -e

if [ "$callee_result" -ne 0 ]; then
    echo "FAIL packed_unaligned_abi_param callee: expected exit 0, got $callee_result"
    exit 1
fi

echo "PASS packed_unaligned_abi_param"
