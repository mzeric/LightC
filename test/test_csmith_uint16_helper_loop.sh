#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/csmith_uint16_helper_loop.c}
ASM=${ASM:-/tmp/lightc_csmith_uint16_helper_loop.s}
BIN=${BIN:-/tmp/lightc_csmith_uint16_helper_loop}
ERR=${ERR:-/tmp/lightc_csmith_uint16_helper_loop.err}

if ! "$LC" "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL csmith_uint16_helper_loop: compile error"
    cat "$ERR"
    exit 1
fi

if ! gcc -w -O0 -no-pie -o "$BIN" "$ASM" 2> "$ERR"; then
    echo "FAIL csmith_uint16_helper_loop: assembler/linker error"
    cat "$ERR"
    exit 1
fi

set +e
timeout 3 "$BIN"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL csmith_uint16_helper_loop: expected exit 0, got $result"
    exit 1
fi

echo "PASS csmith_uint16_helper_loop"
