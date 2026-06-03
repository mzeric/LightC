#!/bin/bash
set -u

LC=${LC:-./lc}
SRC=${SRC:-test/abi_narrow_params.c}
ASM=${ASM:-/tmp/lightc_abi_narrow_params.s}
BIN=${BIN:-/tmp/lightc_abi_narrow_params}
ERR=${ERR:-/tmp/lightc_abi_narrow_params.err}

if ! "$LC" < "$SRC" > "$ASM" 2>"$ERR"; then
    echo "FAIL abi_narrow_params: compile error"
    sed -n '1,80p' "$ERR"
    exit 1
fi

if rg -q 'mov[wb][[:space:]]+%e[a-z]{2},|mov[wb][[:space:]]+%r[0-9]+d,' "$ASM"; then
    echo "FAIL abi_narrow_params: narrow move uses a 32-bit source register"
    rg -n 'mov[wb][[:space:]]+%e[a-z]{2},|mov[wb][[:space:]]+%r[0-9]+d,' "$ASM"
    exit 1
fi

if ! gcc -no-pie -o "$BIN" "$ASM" 2>"$ERR"; then
    echo "FAIL abi_narrow_params: assembler/linker error"
    sed -n '1,80p' "$ERR"
    exit 1
fi

result=$(timeout 3 "$BIN" 2>/dev/null; echo $?)
if [ "$result" != "0" ]; then
    echo "FAIL abi_narrow_params: expected exit 0, got $result"
    exit 1
fi

echo "PASS abi_narrow_params"
