#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/csmith_safe_unsigned_helpers.c}
ASM=${ASM:-/tmp/lightc_csmith_safe_unsigned_helpers.s}
BIN=${BIN:-/tmp/lightc_csmith_safe_unsigned_helpers}
ERR=${ERR:-/tmp/lightc_csmith_safe_unsigned_helpers.err}

if ! "$LC" "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL csmith_safe_unsigned_helpers: compile error"
    cat "$ERR"
    exit 1
fi

if rg -q 'call[[:space:]]+safe_(add|sub|mul|mod|div|lshift|rshift)_func_[u]?int(8|16|32|64)_t_[su]_[su]|call[[:space:]]+safe_unary_minus_func_[u]?int(8|16|32|64)_t_[su]' "$ASM"; then
    echo "FAIL csmith_safe_unsigned_helpers: unresolved unsigned safe helper call emitted"
    rg -n 'call[[:space:]]+safe_(add|sub|mul|mod|div|lshift|rshift)_func_[u]?int(8|16|32|64)_t_[su]_[su]|call[[:space:]]+safe_unary_minus_func_[u]?int(8|16|32|64)_t_[su]' "$ASM"
    exit 1
fi

if ! gcc -w -O0 -no-pie -o "$BIN" "$ASM" 2> "$ERR"; then
    echo "FAIL csmith_safe_unsigned_helpers: assembler/linker error"
    cat "$ERR"
    exit 1
fi

set +e
timeout 3 "$BIN"
result=$?
set -e

if [ "$result" -ne 0 ]; then
    echo "FAIL csmith_safe_unsigned_helpers: expected exit 0, got $result"
    exit 1
fi

echo "PASS csmith_safe_unsigned_helpers"
