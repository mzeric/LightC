#!/bin/bash
# Batch csmith test for LightC compiler
# Usage: ./test/run_csmith_batch.sh [start_seed] [end_seed] [flags_level]
#   flags_level: 0 = scalar only, 1 = +pointers, 2 = +arrays, 3 = +structs (default)

LC=./lc
CSMITH_INC=/usr/include/csmith
START=${1:-1}
END=${2:-200}
LEVEL=${3:-3}
TIMEOUT_SEC=10

TMPDIR=/tmp/csmith_batch
mkdir -p $TMPDIR

# Feature flags by level
case $LEVEL in
0) CSMITH_FLAGS="--concise --no-packed-struct --no-unions --no-bitfields --no-volatiles --no-volatile-pointers --no-arrays --no-structs --no-pointers --max-funcs 2 --max-block-depth 2 --max-expr-complexity 3"
   LABEL="scalar-only" ;;
1) CSMITH_FLAGS="--concise --no-packed-struct --no-unions --no-bitfields --no-volatiles --no-volatile-pointers --no-arrays --no-structs --max-funcs 3 --max-block-depth 3 --max-expr-complexity 4"
   LABEL="ptr" ;;
2) CSMITH_FLAGS="--concise --no-packed-struct --no-unions --no-bitfields --no-volatiles --no-volatile-pointers --no-structs --max-funcs 3 --max-block-depth 3 --max-expr-complexity 4"
   LABEL="ptr+array" ;;
3) CSMITH_FLAGS="--concise --no-packed-struct --no-unions --no-bitfields --no-volatiles --no-volatile-pointers --max-funcs 3 --max-block-depth 3 --max-expr-complexity 4"
   LABEL="ptr+array+struct" ;;
*) echo "Unknown level $LEVEL"; exit 1 ;;
esac

PASS=0; FAIL=0; CRASH=0; ASM_ERR=0; GCC_ERR=0; TIMEOUT=0
WRONG_LIST=""

RESULTS=$TMPDIR/results_${LABEL}_${START}-${END}.txt
FAILED_LIST=$TMPDIR/failed_${LABEL}_${START}-${END}.txt
> $RESULTS
> $FAILED_LIST

echo "=== csmith $LABEL: seeds $START..$END ==="

for s in $(seq $START $END); do
    SRC=$TMPDIR/s_${s}.c; PI=$TMPDIR/s_${s}.i; ASM=$TMPDIR/s_${s}.s
    GCC_BIN=$TMPDIR/s_${s}_gcc; LC_BIN=$TMPDIR/s_${s}_lc

    csmith -s $s $CSMITH_FLAGS > $SRC 2>/dev/null || continue
    gcc -w -O0 -o $GCC_BIN $SRC -I$CSMITH_INC -lm 2>/dev/null || { GCC_ERR=$((GCC_ERR+1)); continue; }
    GCC_CK=$(timeout $TIMEOUT_SEC $GCC_BIN 2>/dev/null | grep checksum | head -1)
    [ -z "$GCC_CK" ] && { GCC_ERR=$((GCC_ERR+1)); continue; }

    gcc -E -I$CSMITH_INC $SRC -o $PI 2>/dev/null || continue

    timeout $TIMEOUT_SEC $LC $PI > $ASM 2>/dev/null
    [ $? -ne 0 ] && { CRASH=$((CRASH+1)); echo "$s LC_CRASH" >> $FAILED_LIST; continue; }

    gcc -no-pie -o $LC_BIN $ASM -lm 2>/dev/null || { ASM_ERR=$((ASM_ERR+1)); echo "$s ASM_ERR" >> $FAILED_LIST; continue; }

    LC_OUT=$(timeout $TIMEOUT_SEC $LC_BIN 2>/dev/null)
    [ $? -eq 124 ] && { TIMEOUT=$((TIMEOUT+1)); echo "$s TIMEOUT" >> $FAILED_LIST; continue; }

    LC_CK=$(echo "$LC_OUT" | grep checksum | head -1)
    if [ "$GCC_CK" = "$LC_CK" ] && [ -n "$LC_CK" ]; then
        PASS=$((PASS+1))
    else
        FAIL=$((FAIL+1))
        echo "seed $s: gcc=$GCC_CK lc=$LC_CK" >> $RESULTS
        echo "$s WRONG" >> $FAILED_LIST
    fi

    total=$((PASS + FAIL + CRASH + TIMEOUT + ASM_ERR))
    if [ $((total % 50)) -eq 0 ] && [ $total -gt 0 ]; then
        echo "  ... $total tested: $PASS pass, $FAIL wrong, $CRASH crash, $TIMEOUT timeout"
    fi
done

TESTABLE=$((PASS + FAIL + CRASH + TIMEOUT + ASM_ERR))
echo ""
echo "=== Results: $LABEL, seeds $START..$END ==="
echo "  Pass:         $PASS"
echo "  Wrong:        $FAIL"
echo "  LC crash:     $CRASH"
echo "  Timeout:      $TIMEOUT"
echo "  Asm/link err: $ASM_ERR"
echo "  GCC error:    $GCC_ERR"
echo "  Total seeds:  $((END - START + 1))"
if [ $TESTABLE -gt 0 ]; then
    echo "  Pass rate:    $(awk "BEGIN{printf \"%.1f\", $PASS*100/$TESTABLE}")% ($PASS/$TESTABLE)"
fi
echo ""
echo "Failed: $FAILED_LIST"
