#!/bin/bash
# LightC SSA dump + GCC/Clang comparison
# Usage: ./test/dump_ssa.sh test/b8_ssa_if.c
#
# Outputs LightC's SSA form in GCC-like format, then optionally
# compares with GCC's -fdump-tree-ssa output.
#
# Requires: gcc (real GCC, not Apple clang) for -fdump-tree-ssa
# On macOS: brew install gcc, then use gcc-14 or gcc-15

set -e

LC=./lc
INPUT=${1:-test/b8_ssa_if.c}
BASENAME=$(basename "$INPUT" .c)
TMPDIR=/tmp/lc_ssa_dump

mkdir -p "$TMPDIR"

echo "========================================="
echo " LightC SSA Dump: $INPUT"
echo "========================================="
$LC < "$INPUT" 2>&1 | sed -n '/^;; === SSA Dump ===/,/^;; === End SSA Dump ===/p'

echo ""
echo "========================================="
echo " LightC SSA Verification"
echo "========================================="
$LC < "$INPUT" 2>&1 | grep -E "insert phi|populate|PASS|FAIL"

echo ""
echo "========================================="
echo " LightC Dominance & DF"
echo "========================================="
$LC < "$INPUT" 2>&1 | grep -E "idom\[|DF\["

# Try GCC SSA dump for comparison
GCC_BIN=""
for g in gcc-15 gcc-14 gcc-13 gcc; do
    if command -v "$g" &>/dev/null; then
        # Check if it's real GCC (not Apple clang)
        if "$g" --version 2>&1 | grep -qi "Free Software Foundation"; then
            GCC_BIN="$g"
            break
        fi
    fi
done

if [ -n "$GCC_BIN" ]; then
    echo ""
    echo "========================================="
    echo " GCC ($GCC_BIN) SSA Dump (for comparison)"
    echo "========================================="
    cd "$TMPDIR"
    "$GCC_BIN" -O1 -fdump-tree-ssa -c "$OLDPWD/$INPUT" -o /dev/null 2>/dev/null || true
    SSA_FILE=$(ls -t "${BASENAME}.c."*".ssa" 2>/dev/null | head -1)
    if [ -n "$SSA_FILE" ] && [ -f "$SSA_FILE" ]; then
        cat "$SSA_FILE"
    else
        echo "(No SSA dump produced — try: $GCC_BIN -O1 -fdump-tree-ssa-all -c $INPUT)"
    fi
    cd "$OLDPWD"
else
    echo ""
    echo "========================================="
    echo " GCC not available — showing LLVM IR instead"
    echo "========================================="
    echo "Install GCC for -fdump-tree-ssa comparison:"
    echo "  macOS:  brew install gcc && use gcc-14"
    echo "  Linux:  sudo apt install gcc"
    echo ""
    # Try LLVM as fallback — shows phi nodes in LLVM IR
    if command -v clang &>/dev/null; then
        echo "--- LLVM IR (with mem2reg to show SSA phis) ---"
        clang -O1 -Xclang -disable-O0-optnone -S -emit-llvm "$INPUT" -o - 2>/dev/null \
            | grep -E 'define|phi|br|ret|store|load|add|sub|icmp' | head -30 \
            || echo "(clang failed to produce IR)"
    fi
fi