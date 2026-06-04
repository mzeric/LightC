#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

"$ROOT_DIR/lc" "$ROOT_DIR/test/unsigned_bitfield_promotion_compare.c" > "$TMP_DIR/out.s"
gcc -no-pie "$TMP_DIR/out.s" -o "$TMP_DIR/out"
"$TMP_DIR/out"
