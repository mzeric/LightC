#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/addr_const_array_ref.c}
ASM=${ASM:-/tmp/lightc_addr_const_array_ref.s}
BIN=${BIN:-/tmp/lightc_addr_const_array_ref}
ERR=${ERR:-/tmp/lightc_addr_const_array_ref.err}

if ! "$LC" "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL addr_const_array_ref: compile error"
    cat "$ERR"
    exit 1
fi

if rg -n '\bimul' "$ASM"; then
    echo "FAIL addr_const_array_ref: constant array-element address used runtime multiply"
    exit 1
fi

if ! gcc -w -O0 -no-pie -o "$BIN" "$ASM" 2> "$ERR"; then
    echo "FAIL addr_const_array_ref: assembler/linker error"
    cat "$ERR"
    exit 1
fi

if ! timeout 3 "$BIN"; then
    echo "FAIL addr_const_array_ref: runtime mismatch"
    exit 1
fi

echo "PASS addr_const_array_ref"
