#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/unsigned_bitfield_promotion_cmp.c}
ASM=${ASM:-/tmp/lightc_unsigned_bitfield_promotion_cmp.s}
BIN=${BIN:-/tmp/lightc_unsigned_bitfield_promotion_cmp}
ERR=${ERR:-/tmp/lightc_unsigned_bitfield_promotion_cmp.err}

if ! "$LC" "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL unsigned_bitfield_promotion_cmp: compile error"
    cat "$ERR"
    exit 1
fi

if ! gcc -w -O0 -no-pie -o "$BIN" "$ASM" 2> "$ERR"; then
    echo "FAIL unsigned_bitfield_promotion_cmp: assembler/linker error"
    cat "$ERR"
    exit 1
fi

if ! timeout 3 "$BIN"; then
    echo "FAIL unsigned_bitfield_promotion_cmp: unsigned bitfield was not promoted to signed int for comparison"
    exit 1
fi

echo "PASS unsigned_bitfield_promotion_cmp"
