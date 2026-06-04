#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

"$ROOT_DIR/lc" "$ROOT_DIR/test/csmith_safe_unsigned_widen_signed_arg.c" > "$TMP_DIR/out.s"
gcc -no-pie "$TMP_DIR/out.s" -o "$TMP_DIR/out"
"$TMP_DIR/out"
