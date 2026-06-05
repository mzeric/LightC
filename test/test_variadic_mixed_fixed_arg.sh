#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

"$ROOT_DIR/lc" "$ROOT_DIR/test/variadic_mixed_fixed_arg.c" > "$TMP_DIR/out.s"
gcc -no-pie "$TMP_DIR/out.s" -o "$TMP_DIR/out"

set +e
timeout 3 "$TMP_DIR/out"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL variadic_mixed_fixed_arg: expected exit 0, got $result"
    exit 1
fi

echo "PASS variadic_mixed_fixed_arg"
