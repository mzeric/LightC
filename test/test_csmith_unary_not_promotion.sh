#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
CSMITH_INC=${CSMITH_INC:-/usr/include/csmith}
SRC=${SRC:-test/csmith_unary_not_promotion.c}
PI=${PI:-/tmp/lightc_csmith_unary_not_promotion.i}
ASM=${ASM:-/tmp/lightc_csmith_unary_not_promotion.s}
BIN=${BIN:-/tmp/lightc_csmith_unary_not_promotion}
ERR=${ERR:-/tmp/lightc_csmith_unary_not_promotion.err}

if ! gcc -E -I"$CSMITH_INC" "$SRC" -o "$PI" 2> "$ERR"; then
    echo "FAIL csmith_unary_not_promotion: preprocess error"
    cat "$ERR"
    exit 1
fi

if ! "$LC" "$PI" > "$ASM" 2> "$ERR"; then
    echo "FAIL csmith_unary_not_promotion: compile error"
    cat "$ERR"
    exit 1
fi

if ! gcc -no-pie -o "$BIN" "$ASM" -lm 2> "$ERR"; then
    echo "FAIL csmith_unary_not_promotion: assembler/linker error"
    cat "$ERR"
    exit 1
fi

set +e
timeout 3 "$BIN"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL csmith_unary_not_promotion: expected exit 0, got $result"
    exit 1
fi

echo "PASS csmith_unary_not_promotion"
