#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/addr_expr_no_dead_load.c}
ASM=${ASM:-/tmp/lightc_addr_expr_no_dead_load.s}
BIN=${BIN:-/tmp/lightc_addr_expr_no_dead_load}
ERR=${ERR:-/tmp/lightc_addr_expr_no_dead_load.err}

if ! "$LC" "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL addr_expr_no_dead_load: compile error"
    cat "$ERR"
    exit 1
fi

if rg -n 'mov[a-z]*[[:space:]]+g_addr_expr_no_dead_load\(%rip\)' "$ASM"; then
    echo "FAIL addr_expr_no_dead_load: address-of global emitted a dead load"
    exit 1
fi

if ! gcc -w -O0 -no-pie -o "$BIN" "$ASM" 2> "$ERR"; then
    echo "FAIL addr_expr_no_dead_load: assembler/linker error"
    cat "$ERR"
    exit 1
fi

if ! timeout 3 "$BIN"; then
    echo "FAIL addr_expr_no_dead_load: runtime mismatch"
    exit 1
fi

echo "PASS addr_expr_no_dead_load"
