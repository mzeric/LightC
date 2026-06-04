#!/usr/bin/env bash
set -euo pipefail

SRC=${SRC:-test/array_index_scale_narrow.c}
ASM=${ASM:-/tmp/lightc_array_index_scale_narrow.s}
BIN=${BIN:-/tmp/lightc_array_index_scale_narrow}
ERR=${ERR:-/tmp/lightc_array_index_scale_narrow.err}

if ! ./lc "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL array_index_scale_narrow: compile error"
    cat "$ERR"
    exit 1
fi

if ! gcc -w -O0 -o "$BIN" "$ASM" -lm 2> "$ERR"; then
    echo "FAIL array_index_scale_narrow: assembler/linker error"
    cat "$ERR"
    exit 1
fi

set +e
"$BIN"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL array_index_scale_narrow: expected exit 0, got $result"
    exit 1
fi

echo "PASS array_index_scale_narrow"
