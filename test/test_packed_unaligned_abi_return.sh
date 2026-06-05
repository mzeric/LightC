#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/gcc_main.c" <<'SRC'
#pragma pack(push)
#pragma pack(1)
struct P { char c; double d; };
#pragma pack(pop)

struct P make_packed_unaligned(void);

int main(void) {
    struct P p = make_packed_unaligned();
    return (p.c == 7 && p.d == 1.5) ? 0 : 93;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/packed_unaligned_abi_return.c" > "$TMP_DIR/make_packed_unaligned.s"
gcc -c -o "$TMP_DIR/gcc_main.o" "$TMP_DIR/gcc_main.c"
gcc -no-pie "$TMP_DIR/make_packed_unaligned.s" "$TMP_DIR/gcc_main.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL packed_unaligned_abi_return callee: expected exit 0, got $result"
    exit 1
fi

cat > "$TMP_DIR/gcc_make_packed_unaligned.c" <<'SRC'
#pragma pack(push)
#pragma pack(1)
struct P { char c; double d; };
#pragma pack(pop)

struct P gcc_make_packed_unaligned(void) {
    struct P p = { 7, 1.5 };
    return p;
}
SRC

cat > "$TMP_DIR/lc_main.c" <<'SRC'
#pragma pack(push)
#pragma pack(1)
struct P { char c; double d; };
#pragma pack(pop)

struct P gcc_make_packed_unaligned(void);

int main(void) {
    struct P p = gcc_make_packed_unaligned();
    return p.c + (int)p.d - 8;
}
SRC

"$ROOT_DIR/lc" "$TMP_DIR/lc_main.c" > "$TMP_DIR/lc_main.s"
gcc -c -o "$TMP_DIR/gcc_make_packed_unaligned.o" "$TMP_DIR/gcc_make_packed_unaligned.c"
gcc -no-pie "$TMP_DIR/lc_main.s" "$TMP_DIR/gcc_make_packed_unaligned.o" -o "$TMP_DIR/caller"

set +e
timeout 3 "$TMP_DIR/caller"
caller_result=$?
set -e

if [ "$caller_result" -ne 0 ]; then
    echo "FAIL packed_unaligned_abi_return caller: expected exit 0, got $caller_result"
    exit 1
fi

echo "PASS packed_unaligned_abi_return"
