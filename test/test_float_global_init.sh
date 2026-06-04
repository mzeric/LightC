#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/float_global_init.c}
ASM=${ASM:-/tmp/lightc_float_global_init.s}
BIN=${BIN:-/tmp/lightc_float_global_init}
ERR=${ERR:-/tmp/lightc_float_global_init.err}

if ! "$LC" "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL float_global_init: compile error"
    cat "$ERR"
    exit 1
fi

if ! gcc -no-pie -o "$BIN" "$ASM" -lm 2> "$ERR"; then
    echo "FAIL float_global_init: assembler/linker error"
    cat "$ERR"
    exit 1
fi

set +e
timeout 3 "$BIN"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL float_global_init: expected exit 0, got $result"
    exit 1
fi

echo "PASS float_global_init"
