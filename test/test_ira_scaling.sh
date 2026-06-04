#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

jobs="${JOBS:-$(nproc 2>/dev/null || echo 2)}"
make -j"$jobs" >/dev/null

tmpdir="$(mktemp -d)"
trap 'rm -rf "$tmpdir"' EXIT

cat >"$tmpdir/ira_scaling.cc" <<'CPP'
#include "ra.h"
#include "anode.h"

#include <cstdio>
#include <cstdlib>
#include <set>

std::set<anode> g_global_vars;

int main(int argc, char **argv) {
    int n = argc > 1 ? std::atoi(argv[1]) : 80000;
    MachineFunction mf;

    for (int i = 0; i < n; ++i) {
        int a = mf.new_vreg();
        MInsn ma;
        ma.op = MOP_MOV_IMM;
        ma.vd = a;
        ma.imm = i;
        mf.emit(ma);

        int b = mf.new_vreg();
        MInsn mb;
        mb.op = MOP_MOV_IMM;
        mb.vd = b;
        mb.imm = i + 1;
        mf.emit(mb);

        int c = mf.new_vreg();
        MInsn add;
        add.op = MOP_ADD;
        add.vd = c;
        add.vs[0] = a;
        add.vs[1] = b;
        mf.emit(add);
    }

    MFRegisterAllocator *ra = create_mf_ra(RA_IRA);
    ra->allocate(mf);
    std::printf("slots=%d insns=%zu vregs=%d\n",
                ra->stack_slots(), mf.insns.size(), mf.next_vreg);
    delete ra;
    return 0;
}
CPP

objs=(
    token.o anode.o decl.o ssa_cons2.o parse.o dfa.o ra.o lower.o
    ssa_cons.o ssa_destruct.o emit.o isel.o burg.o codegen_burg.o
    emit_final.o backend_pipeline.o types.o semantic.o symbol_table.o
    type_builder.o abi_x86_64.o
)

g++ -std=c++0x -I. "$tmpdir/ira_scaling.cc" "${objs[@]}" -o "$tmpdir/ira_scaling"

stress_n="${IRA_SCALING_N:-80000}"
timeout_s="${IRA_SCALING_TIMEOUT:-10}"
timeout "$timeout_s" "$tmpdir/ira_scaling" "$stress_n"
