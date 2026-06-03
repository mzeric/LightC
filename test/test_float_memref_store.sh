#!/bin/bash
set -u

LC=${LC:-./lc}
SRC=${SRC:-test/float_memref_store.c}
ASM=${ASM:-/tmp/lightc_float_memref_store.s}
BIN=${BIN:-/tmp/lightc_float_memref_store}
ERR=${ERR:-/tmp/lightc_float_memref_store.err}

if ! "$LC" < "$SRC" > "$ASM" 2>"$ERR"; then
    echo "FAIL float_memref_store: compile error"
    sed -n '1,40p' "$ERR"
    exit 1
fi

if grep -q '?' "$ASM"; then
    echo "FAIL float_memref_store: invalid register marker in assembly"
    rg -n '\?' "$ASM" | head -20
    exit 1
fi

if ! gcc -no-pie -o "$BIN" "$ASM" 2>"$ERR"; then
    echo "FAIL float_memref_store: assembler/linker error"
    sed -n '1,40p' "$ERR"
    exit 1
fi

result=$(timeout 3 "$BIN" 2>/dev/null; echo $?)
if [ "$result" != "0" ]; then
    echo "FAIL float_memref_store: expected exit 0, got $result"
    exit 1
fi

echo "PASS float_memref_store"
