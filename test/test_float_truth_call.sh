#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/float_truth_call.c}
ASM=${ASM:-/tmp/lightc_float_truth_call.s}
BIN=${BIN:-/tmp/lightc_float_truth_call}
ERR=${ERR:-/tmp/lightc_float_truth_call.err}

if ! "$LC" < "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL float_truth_call: compile error"
    sed -n '1,80p' "$ERR"
    exit 1
fi

if grep -q '?' "$ASM"; then
    echo "FAIL float_truth_call: invalid register marker in assembly"
    rg -n '\?' "$ASM" | head -20
    exit 1
fi

if ! gcc -no-pie -o "$BIN" "$ASM" -lm 2> "$ERR"; then
    echo "FAIL float_truth_call: assembler/linker error"
    sed -n '1,80p' "$ERR"
    exit 1
fi

set +e
timeout 3 "$BIN"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL float_truth_call: expected exit 0, got $result"
    exit 1
fi

echo "PASS float_truth_call"
