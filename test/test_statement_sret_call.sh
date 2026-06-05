#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/gcc_make_big.c" <<'SRC'
struct Big { long a; long b; long c; };

struct Big gcc_make_big(int *unused) {
    (void)unused;
    struct Big value = { 0x1122334455667788L, 0x2233445566778899L, 0x33445566778899aaL };
    return value;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/statement_sret_call.c" > "$TMP_DIR/lc_main.s"
gcc -c -o "$TMP_DIR/gcc_make_big.o" "$TMP_DIR/gcc_make_big.c"
gcc -no-pie "$TMP_DIR/lc_main.s" "$TMP_DIR/gcc_make_big.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL statement_sret_call: expected exit 0, got $result"
    exit 1
fi

echo "PASS statement_sret_call"
