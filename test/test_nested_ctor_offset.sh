#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/nested_ctor_offset.c}
ASM=${ASM:-/tmp/lightc_nested_ctor_offset.s}
BIN=${BIN:-/tmp/lightc_nested_ctor_offset}
ERR=${ERR:-/tmp/lightc_nested_ctor_offset.err}

if ! "$LC" "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL nested_ctor_offset: compile error"
    cat "$ERR"
    exit 1
fi

if ! gcc -w -O0 -no-pie -o "$BIN" "$ASM" 2> "$ERR"; then
    echo "FAIL nested_ctor_offset: assembler/linker error"
    cat "$ERR"
    exit 1
fi

set +e
"$BIN"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL nested_ctor_offset: expected exit 0, got $result"
    exit 1
fi

echo "PASS nested_ctor_offset"
