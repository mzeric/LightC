#!/usr/bin/env bash
set -euo pipefail

LC=${LC:-./lc}
SRC=${SRC:-test/callee_saved_epilogue_stack.c}
ASM=${ASM:-/tmp/lightc_callee_saved_epilogue_stack.s}
BIN=${BIN:-/tmp/lightc_callee_saved_epilogue_stack}
ERR=${ERR:-/tmp/lightc_callee_saved_epilogue_stack.err}

if ! "$LC" "$SRC" > "$ASM" 2> "$ERR"; then
    echo "FAIL callee_saved_epilogue_stack: compile error"
    cat "$ERR"
    exit 1
fi

if awk '
    /^callee:/ { in_callee = 1 }
    in_callee && /addq \$[0-9]+, %rsp/ { saw_add = 1 }
    in_callee && /popq %r15/ && !saw_add { bad = 1 }
    in_callee && /ret/ { in_callee = 0 }
    END { exit bad ? 0 : 1 }
' "$ASM"; then
    echo "FAIL callee_saved_epilogue_stack: callee-saved registers popped before locals are released"
    exit 1
fi

if ! gcc -w -O0 -no-pie -o "$BIN" "$ASM" 2> "$ERR"; then
    echo "FAIL callee_saved_epilogue_stack: assembler/linker error"
    cat "$ERR"
    exit 1
fi

if ! timeout 3 "$BIN"; then
    echo "FAIL callee_saved_epilogue_stack: runtime mismatch"
    exit 1
fi

echo "PASS callee_saved_epilogue_stack"
