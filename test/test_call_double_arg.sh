#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

cat > "$TMP_DIR/check_double.c" <<'SRC'
int check_double(double x) {
    return x == 1.5 ? 0 : 11;
}
SRC

"$ROOT_DIR/lc" "$ROOT_DIR/test/call_double_arg.c" > "$TMP_DIR/out.s"
gcc -c -o "$TMP_DIR/check_double.o" "$TMP_DIR/check_double.c"
gcc -no-pie "$TMP_DIR/out.s" "$TMP_DIR/check_double.o" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL call_double_arg: expected exit 0, got $result"
    exit 1
fi

echo "PASS call_double_arg"
