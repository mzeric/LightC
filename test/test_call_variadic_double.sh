#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

"$ROOT_DIR/lc" "$ROOT_DIR/test/call_variadic_double.c" > "$TMP_DIR/out.s"
gcc -no-pie "$TMP_DIR/out.s" -o "$TMP_DIR/out"

output=$(timeout 3 "$TMP_DIR/out")
if [ "$output" != "1.5" ]; then
    echo "FAIL call_variadic_double: expected output 1.5, got '$output'"
    exit 1
fi

echo "PASS call_variadic_double"
