#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/array_scaled_addr.c}
ASM=${ASM:-/tmp/lightc_array_scaled_addr.s}
BIN=${BIN:-/tmp/lightc_array_scaled_addr}
ERR=${ERR:-/tmp/lightc_array_scaled_addr.err}

if ! "$LC" "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL array_scaled_addr: compile error"
    cat "$ERR"
    exit 1
fi

if rg -q '\bimul[lq]?\b' "$ASM"; then
    echo "FAIL array_scaled_addr: dynamic scaled address emitted runtime multiply"
    rg -n '\bimul[lq]?\b' "$ASM"
    exit 1
fi

if ! gcc -w -O0 -no-pie -o "$BIN" "$ASM" 2> "$ERR"; then
    echo "FAIL array_scaled_addr: assembler/linker error"
    cat "$ERR"
    exit 1
fi

set +e
"$BIN"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL array_scaled_addr: expected exit 0, got $result"
    exit 1
fi

echo "PASS array_scaled_addr"
