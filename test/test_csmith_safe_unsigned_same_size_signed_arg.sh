#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TMPDIR="$(mktemp -d)"
trap 'rm -rf "$TMPDIR"' EXIT

"$ROOT/lc" "$ROOT/test/csmith_safe_unsigned_same_size_signed_arg.c" > "$TMPDIR/out.s"
gcc -no-pie "$TMPDIR/out.s" -o "$TMPDIR/out"
"$TMPDIR/out"
