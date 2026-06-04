#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/caller_saved_live_across_call.c}
ASM=${ASM:-/tmp/lightc_caller_saved_live_across_call.s}
BIN=${BIN:-/tmp/lightc_caller_saved_live_across_call}
ERR=${ERR:-/tmp/lightc_caller_saved_live_across_call.err}

if ! "$LC" "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL caller_saved_live_across_call: compile error"
    cat "$ERR"
    exit 1
fi

if ! gcc -w -O0 -no-pie -o "$BIN" "$ASM" 2> "$ERR"; then
    echo "FAIL caller_saved_live_across_call: assembler/linker error"
    cat "$ERR"
    exit 1
fi

if ! timeout 3 "$BIN"; then
    echo "FAIL caller_saved_live_across_call: runtime mismatch"
    exit 1
fi

echo "PASS caller_saved_live_across_call"
