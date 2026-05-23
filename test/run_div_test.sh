#!/bin/bash
# Compile and run division test on remote machine
# Usage: ./run_div_test.sh

set -e

ASM="/tmp/div_test.s"
REMOTE="/tmp/div_test"

echo "=== Generating assembly ==="
./lc < test/div_test.c 2>/dev/null > "$ASM"
cat "$ASM"

echo ""
echo "=== Copying to 3060 ==="
scp "$ASM" 3060:"${REMOTE}.s"

echo ""
echo "=== Compiling on 3060 ==="
ssh 3060 "gcc -o ${REMOTE} ${REMOTE}.s -no-pie && echo 'Compile OK'"

echo ""
echo "=== Running on 3060 ==="
ssh 3060 "${REMOTE}; echo 'Exit code:' \$?"
