#!/bin/bash
# Run C99 testsuite against LightC compiler (compile-only check)
# Usage: ./test/run_c99_tests.sh [filter]

LC=./lc
TESTDIR=testsuite/c99
TMPDIR=/tmp/lc_c99_tests
PASS=0
FAIL=0
SKIP=0
FILTER="${1:-}"

mkdir -p "$TMPDIR"

for f in "$TESTDIR"/c99-*.c; do
    name=$(basename "$f" .c)

    # Apply filter if given
    if [ -n "$FILTER" ] && [[ "$name" != *"$FILTER"* ]]; then
        continue
    fi

    # Preprocess with gcc
    gcc -E -std=c99 -P "$f" > "$TMPDIR/${name}.i" 2>/dev/null
    if [ $? -ne 0 ]; then
        SKIP=$((SKIP + 1))
        continue
    fi

    # Compile with our compiler
    timeout 5 $LC < "$TMPDIR/${name}.i" > "$TMPDIR/${name}.s" 2>/dev/null
    compile_rc=$?

    if [ $compile_rc -eq 0 ] && [ -s "$TMPDIR/${name}.s" ]; then
        PASS=$((PASS + 1))
        echo "PASS $name"
    elif [ $compile_rc -eq 124 ]; then
        FAIL=$((FAIL + 1))
        echo "FAIL $name (timeout)"
    else
        FAIL=$((FAIL + 1))
        echo "FAIL $name"
    fi
done

echo ""
echo "=== C99 Testsuite Results ==="
echo "PASS: $PASS"
echo "FAIL: $FAIL"
echo "SKIP: $SKIP"
echo "TOTAL: $((PASS + FAIL + SKIP))"
echo "Rate: $((PASS * 100 / (PASS + FAIL)))%"
