#!/bin/bash
# LightC test runner
# Usage: ./test/run.sh          (run all tests)
#        ./test/run.sh b3.c     (run specific test)

set -e
LC=./lc
TEST_DIR=test
PASS=0
FAIL=0

run_test() {
    local t=$1
    local name=$(basename "$t")
    local expected="${TEST_DIR}/${name%.c}.expected"
    local got=$($LC < "$t" 2>&1) || true

    if [ -f "$expected" ]; then
        if echo "$got" | diff -q "$expected" - > /dev/null 2>&1; then
            echo "  PASS  $name"
            PASS=$((PASS + 1))
        else
            echo "  FAIL  $name (output differs from expected)"
            FAIL=$((FAIL + 1))
        fi
    else
        # No expected file — just check it doesn't crash
        if echo "$got" | grep -q "Segmentation\|Abort\|BUS ERROR"; then
            echo "  CRASH $name"
            FAIL=$((FAIL + 1))
        else
            echo "  OK    $name (no expected file, no crash)"
            PASS=$((PASS + 1))
        fi
    fi
}

if [ ! -x "$LC" ]; then
    echo "Error: $LC not found. Run 'make' first."
    exit 1
fi

if [ $# -gt 0 ]; then
    for t in "$@"; do
        run_test "$t"
    done
else
    for t in ${TEST_DIR}/b*.c; do
        run_test "$t"
    done
fi

echo ""
echo "Results: $PASS passed, $FAIL failed"
[ $FAIL -eq 0 ] && exit 0 || exit 1