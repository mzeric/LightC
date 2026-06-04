#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

jobs="${JOBS:-$(nproc 2>/dev/null || echo 2)}"
make -j"$jobs" >/dev/null

tmpdir="$(mktemp -d)"
trap 'rm -rf "$tmpdir"' EXIT

cat >"$tmpdir/label_goto.c" <<'C'
int main(void) {
  int x = 0;
abcdefghijklmnopqrstuvwx:
  x = x + 1;
  if (x < 2)
    goto abcdefghijklmnopqrstuvwx;
  return x;
}
C

timeout "${LABEL_GOTO_TIMEOUT:-5}" ./lc < "$tmpdir/label_goto.c" > "$tmpdir/label_goto.s"
