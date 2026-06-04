#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/memref_addr_direct.c}
ASM=${ASM:-/tmp/lightc_memref_addr_direct.s}
BIN=${BIN:-/tmp/lightc_memref_addr_direct}
ERR=${ERR:-/tmp/lightc_memref_addr_direct.err}

if ! "$LC" "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL memref_addr_direct: compile error"
    cat "$ERR"
    exit 1
fi

if rg -n 'leaq[[:space:]].*\(%rbp\)' "$ASM"; then
    echo "FAIL memref_addr_direct: fixed-offset MEM_REF used address arithmetic"
    exit 1
fi

if ! gcc -w -O0 -no-pie -o "$BIN" "$ASM" 2> "$ERR"; then
    echo "FAIL memref_addr_direct: assembler/linker error"
    cat "$ERR"
    exit 1
fi

if ! timeout 3 "$BIN"; then
    echo "FAIL memref_addr_direct: runtime mismatch"
    exit 1
fi

echo "PASS memref_addr_direct"
