#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/packed_zero_width_bitfield_size.c}
ASM=${ASM:-/tmp/lightc_packed_zero_width_bitfield_size.s}
BIN=${BIN:-/tmp/lightc_packed_zero_width_bitfield_size}
ERR=${ERR:-/tmp/lightc_packed_zero_width_bitfield_size.err}

if ! "$LC" "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL packed_zero_width_bitfield_size: compile error"
    cat "$ERR"
    exit 1
fi

if ! gcc -no-pie -o "$BIN" "$ASM" -lm 2> "$ERR"; then
    echo "FAIL packed_zero_width_bitfield_size: assembler/linker error"
    cat "$ERR"
    exit 1
fi

set +e
timeout 3 "$BIN"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL packed_zero_width_bitfield_size: expected exit 0, got $result"
    exit 1
fi

echo "PASS packed_zero_width_bitfield_size"
