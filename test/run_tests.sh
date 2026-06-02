#!/bin/bash
# Test harness for LightC compiler
# Usage: ./test/run_tests.sh [ssh_target]
#   No argument  → local execution (requires gcc on this machine)
#   ssh_target   → e.g. "3060" to compile remotely
set -e

LC=./lc
TEST_DIR=test
TMPDIR=/tmp
TARGET=${1:-}
PASS=0
FAIL=0
ERROR=0

# Test cases: name=expected_exit_code
TESTS="arith=8 div=5 sub=12 div_simple=14 div_test=16 for=45 ptr=42 ptr_simple=42 array=60 struct=7 zero_width_bitfield_init=0 compound_literal=0 restrict_typedef=0 aggregate_copy_tail=0 aggregate_memref_arg=0 packed_bitfield_zero_tail=0"

for entry in $TESTS; do
    name=${entry%=*}
    expect=${entry#*=}

    # Compile
    if ! $LC < $TEST_DIR/${name}.c 2>/dev/null > ${TMPDIR}/${name}.s; then
        echo "FAIL ${name}: compile error"
        ERROR=$((ERROR + 1))
        continue
    fi

    # Run
    if [ -n "$TARGET" ]; then
        scp -q ${TMPDIR}/${name}.s ${TARGET}:${TMPDIR}/${name}.s
        result=$(ssh ${TARGET} "gcc -no-pie -o ${TMPDIR}/${name} ${TMPDIR}/${name}.s 2>&1 && timeout 3 ${TMPDIR}/${name} 2>/dev/null; echo \$?")
    else
        gcc -no-pie -o ${TMPDIR}/${name} ${TMPDIR}/${name}.s 2>/dev/null
        result=$(timeout 3 ${TMPDIR}/${name} 2>/dev/null; echo $?)
    fi

    if [ "$result" = "$expect" ]; then
        echo "PASS ${name}: exit ${result}"
        PASS=$((PASS + 1))
    else
        echo "FAIL ${name}: expected ${expect}, got ${result}"
        FAIL=$((FAIL + 1))
    fi
done

echo "--- ${PASS} passed, ${FAIL} failed, ${ERROR} errors ---"
[ $FAIL -eq 0 ] && [ $ERROR -eq 0 ]
