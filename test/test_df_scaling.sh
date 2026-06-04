#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

jobs="${JOBS:-$(nproc 2>/dev/null || echo 2)}"
make -j"$jobs" >/dev/null

tmpdir="$(mktemp -d)"
trap 'rm -rf "$tmpdir"' EXIT

cat >"$tmpdir/df_scaling.cc" <<'CPP'
#include "anode.h"
#include "dfa.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <vector>

std::set<anode> g_global_vars;
extern std::map<basic_block_t*, std::set<basic_block_t*> > ssa_DF;

static basic_block_t *make_block(unsigned index) {
    basic_block_t *b = (basic_block_t*)std::calloc(1, sizeof(basic_block_t));
    b->index = index;
    return b;
}

static void link_blocks(std::vector<basic_block_t*> &blocks) {
    for (size_t i = 0; i < blocks.size(); ++i) {
        blocks[i]->prev = i ? blocks[i - 1] : NULL;
        blocks[i]->next = i + 1 < blocks.size() ? blocks[i + 1] : NULL;
    }
}

static void add_edge(basic_block_t *src, basic_block_t *dst) {
    edge e = (edge)std::calloc(1, sizeof(edge_t));
    e->src = src;
    e->dst = dst;
    e->succ_next = src->succ;
    e->pred_next = dst->pred;
    src->succ = e;
    dst->pred = e;
}

int main(int argc, char **argv) {
    int n = argc > 1 ? std::atoi(argv[1]) : 1800;
    if (n < 4)
        n = 4;

    std::vector<basic_block_t*> blocks;
    blocks.reserve(n + 1);
    for (int i = 0; i <= n; ++i)
        blocks.push_back(make_block((unsigned)i));
    link_blocks(blocks);

    for (int i = 0; i < n; ++i)
        add_edge(blocks[i], blocks[i + 1]);

    basic_block_t *pseudo_entry = make_block((unsigned)n + 1);
    add_edge(pseudo_entry, blocks[0]);
    add_edge(blocks[n], blocks[0]);

    for (int i = 1; i < n; ++i)
        add_edge(blocks[n], blocks[i]);

    compute_dominance(blocks[0]);
    compute_dominance_frontier(blocks[0]);

    assert(ssa_DF[blocks[n]].count(blocks[0]) != 0);
    assert(ssa_DF[blocks[n]].count(blocks[1]) != 0);
    assert(ssa_DF[blocks[n / 2 + 1]].count(blocks[n / 2]) != 0);
    assert(ssa_DF[blocks[n / 2]].count(blocks[n / 2]) == 0);
    std::printf("blocks=%d df_tail=%zu df_mid=%zu\n",
                n + 1, ssa_DF[blocks[n]].size(), ssa_DF[blocks[n / 2]].size());
    return 0;
}
CPP

objs=(
    token.o anode.o decl.o ssa_cons2.o parse.o dfa.o ra.o lower.o
    ssa_cons.o ssa_destruct.o emit.o isel.o burg.o codegen_burg.o
    emit_final.o backend_pipeline.o types.o semantic.o symbol_table.o
    type_builder.o abi_x86_64.o
)

g++ -std=c++0x -I. "$tmpdir/df_scaling.cc" "${objs[@]}" -o "$tmpdir/df_scaling"

stress_n="${DF_SCALING_N:-1800}"
timeout_s="${DF_SCALING_TIMEOUT:-10}"
timeout "$timeout_s" "$tmpdir/df_scaling" "$stress_n"
