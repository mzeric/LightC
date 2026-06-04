#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/local_array_const_init.c}
ASM=${ASM:-/tmp/lightc_local_array_const_init.s}
BIN=${BIN:-/tmp/lightc_local_array_const_init}
ERR=${ERR:-/tmp/lightc_local_array_const_init.err}

if ! "$LC" "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL local_array_const_init: compile error"
    cat "$ERR"
    exit 1
fi

if rg -q '\bimul[lq]?\b' "$ASM"; then
    echo "FAIL local_array_const_init: constant initializer emitted runtime multiply"
    rg -n '\bimul[lq]?\b' "$ASM"
    exit 1
fi

if ! gcc -w -O0 -no-pie -o "$BIN" "$ASM" 2> "$ERR"; then
    echo "FAIL local_array_const_init: assembler/linker error"
    cat "$ERR"
    exit 1
fi

"$BIN"
echo "PASS local_array_const_init"
