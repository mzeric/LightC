#!/usr/bin/env bash
set -euo pipefail

SRC=${SRC:-test/packed_small_struct_copy.c}
ASM=${ASM:-/tmp/lightc_packed_small_struct_copy.s}
BIN=${BIN:-/tmp/lightc_packed_small_struct_copy}
ERR=${ERR:-/tmp/lightc_packed_small_struct_copy.err}

if ! ./lc "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL packed_small_struct_copy: compile error"
    cat "$ERR"
    exit 1
fi

if ! gcc -w -O0 -o "$BIN" "$ASM" -lm 2> "$ERR"; then
    echo "FAIL packed_small_struct_copy: assembler/linker error"
    cat "$ERR"
    exit 1
fi

set +e
"$BIN"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL packed_small_struct_copy: expected exit 0, got $result"
    exit 1
fi

echo "PASS packed_small_struct_copy"
