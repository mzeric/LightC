#!/bin/bash
set -u

LC=${LC:-./lc}
SRC=${SRC:-test/builtin_bitops.c}
ASM=${ASM:-/tmp/lightc_builtin_bitops.s}
BIN=${BIN:-/tmp/lightc_builtin_bitops}
ERR=${ERR:-/tmp/lightc_builtin_bitops.err}

if ! "$LC" < "$SRC" > "$ASM" 2>"$ERR"; then
    echo "FAIL builtin_bitops: compile error"
    sed -n '1,80p' "$ERR"
    exit 1
fi

if rg -q 'call[[:space:]]+__builtin_(ffs|ffsl|ffsll|parity|parityl|parityll|popcount|popcountl|popcountll|ia32_crc32qi)' "$ASM"; then
    echo "FAIL builtin_bitops: unresolved builtin call emitted"
    rg -n 'call[[:space:]]+__builtin_' "$ASM"
    exit 1
fi

if ! gcc -no-pie -o "$BIN" "$ASM" 2>"$ERR"; then
    echo "FAIL builtin_bitops: assembler/linker error"
    sed -n '1,80p' "$ERR"
    exit 1
fi

result=$(timeout 3 "$BIN" 2>/dev/null; echo $?)
if [ "$result" != "0" ]; then
    echo "FAIL builtin_bitops: expected exit 0, got $result"
    exit 1
fi

echo "PASS builtin_bitops"
