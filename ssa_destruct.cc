#include "ssa_destruct.h"
#include "lower.h"
#include <cstdio>
#include <map>
#include <vector>
#include <set>
#include <string>

using namespace std;

// ── Helpers ──────────────────────────────────────────────────────────

// Find the last non-terminator statement in a block's entry chain.
// Returns the anode_list node before the terminator, or the last node
// if no terminator is found.
static anode find_insert_point(basic_block_t *block) {
    anode prev = NULL;
    anode last = NULL;
    for (anode s = block->entry; s; s = ANODE_CHAIN(s)) {
        anode stmt = ANODE_VALUE(s);
        if (stmt && (anode_code(stmt) == IR_JUMP || anode_code(stmt) == IR_GOTO)) {
            return prev; // insert before terminator
        }
        prev = s;
        last = s;
    }
    return last; // no terminator, insert at end
}

// Insert a MODIFY_EXPR copy (lhs = rhs) before the terminator in block.
static void insert_copy_before_terminator(basic_block_t *block, anode lhs, anode rhs) {
    anode copy_stmt = build_stmt(MODIFY_EXPR, lhs, rhs);
    anode copy_list = build_list(NULL, copy_stmt);

    anode insert_point = find_insert_point(block);
    if (insert_point == NULL) {
        // Block is empty or insert before first stmt — prepend
        ANODE_CHAIN(copy_list) = block->entry;
        block->entry = copy_list;
    } else {
        // Insert after insert_point
        anode next = ANODE_CHAIN(insert_point);
        ANODE_CHAIN(insert_point) = copy_list;
        ANODE_CHAIN(copy_list) = next;
    }
}

// ── Topological copy ordering for a single predecessor ───────────────
// Given a set of (lhs, rhs) copies for one predecessor, order them
// so that no copy overwrites a value still needed by a later copy.
// If a cycle exists, break it with a temporary variable.

struct Copy {
    anode lhs; // IR_SSA_NAME being defined (phi def_name)
    anode rhs; // IR_SSA_NAME source (phi target)
};

static void order_copies_for_pred(vector<Copy> &copies, basic_block_t *pred) {
    if (copies.size() <= 1)
        return;

    // Build dependency: copy i depends on copy j if copies[i].rhs == copies[j].lhs
    // and copies[i].rhs != copies[i].lhs (not a self-copy).
    // Simple approach: detect if any rhs is also a lhs in the set.
    // If so, we need to reorder. For small sets (typical phi counts), a simple
    // topological sort suffices.

    int n = copies.size();
    vector<bool> done(n, false);
    vector<Copy> ordered;
    ordered.reserve(n);

    // Repeatedly pick a copy whose rhs is not a lhs of any unfinished copy
    bool progress = true;
    while (progress && (int)ordered.size() < n) {
        progress = false;
        for (int i = 0; i < n; i++) {
            if (done[i])
                continue;
            // Check if copies[i].rhs is the lhs of any unfinished copy (other than self)
            bool blocked = false;
            for (int j = 0; j < n; j++) {
                if (done[j] || i == j)
                    continue;
                if (copies[j].lhs == copies[i].rhs) {
                    blocked = true;
                    break;
                }
            }
            if (!blocked) {
                ordered.push_back(copies[i]);
                done[i] = true;
                progress = true;
            }
        }
    }

    // If not all copies are ordered, there's a cycle.
    // Break the cycle by saving the first remaining copy's rhs to a temp.
    if ((int)ordered.size() < n) {
        // Find first unfinished copy
        int cycle_idx = -1;
        for (int i = 0; i < n; i++) {
            if (!done[i]) {
                cycle_idx = i;
                break;
            }
        }
        // Save its rhs to a temp, then do all remaining copies, then temp → lhs
        Copy &c = copies[cycle_idx];
        anode temp_var = create_tmp_var(c.rhs);
        anode temp_copy = build_stmt(MODIFY_EXPR, temp_var, c.rhs);
        anode temp_list = build_list(NULL, temp_copy);

        // Insert temp save before the terminator
        anode insert_point = find_insert_point(pred);
        if (insert_point == NULL) {
            ANODE_CHAIN(temp_list) = pred->entry;
            pred->entry = temp_list;
        } else {
            anode next = ANODE_CHAIN(insert_point);
            ANODE_CHAIN(insert_point) = temp_list;
            ANODE_CHAIN(temp_list) = next;
        }

        // Replace c.rhs with temp_var in the copy
        c.rhs = temp_var;
        ordered.push_back(c);
        done[cycle_idx] = true;

        // Process remaining copies with the temp substitution
        while ((int)ordered.size() < n) {
            for (int i = 0; i < n; i++) {
                if (done[i])
                    continue;
                bool blocked = false;
                for (int j = 0; j < n; j++) {
                    if (done[j] || i == j)
                        continue;
                    if (copies[j].lhs == copies[i].rhs) {
                        blocked = true;
                        break;
                    }
                }
                if (!blocked) {
                    ordered.push_back(copies[i]);
                    done[i] = true;
                    break;
                }
            }
        }
    }

    copies = ordered;
}

// ── eliminate_phis ───────────────────────────────────────────────────

void eliminate_phis(basic_block_t *start) {
    fprintf(stderr, "=== SSA Deconstruction: eliminate_phis ===\n");

    for (basic_block_t *b = start; b && b != EXIT_BLOCK_PTR; b = b->next) {
        if (!b->phi)
            continue;

        // Collect copies grouped by predecessor
        map<basic_block_t*, vector<Copy>> pred_copies;

        for (anode p = b->phi; p; p = ANODE_CHAIN(p)) {
            anode_phi *phi = (anode_phi*)p;
            anode lhs = (anode)phi->def_name; // the SSA name defined by phi

            int idx = 0;
            for (edge e = b->pred; e; e = e->pred_next, idx++) {
                if (idx < (int)phi->targets.size() && phi->targets[idx] != NULL) {
                    Copy c;
                    c.lhs = lhs;
                    c.rhs = phi->targets[idx];
                    pred_copies[e->src].push_back(c);
                }
            }
        }

        // For each predecessor, order copies topologically and insert them
        for (auto &kv : pred_copies) {
            basic_block_t *pred = kv.first;
            vector<Copy> &copies = kv.second;

            order_copies_for_pred(copies, pred);

            for (auto &c : copies) {
                insert_copy_before_terminator(pred, c.lhs, c.rhs);
                const char *lhs_name = "?";
                const char *rhs_name = "?";
                if (anode_code(c.lhs) == IR_SSA_NAME) {
                    anode dn = decl_name(((anode_ssa_name*)c.lhs)->var);
                    if (dn) lhs_name = IDENTIFIER_POINTER(dn);
                }
                if (anode_code(c.rhs) == IR_SSA_NAME) {
                    anode dn = decl_name(((anode_ssa_name*)c.rhs)->var);
                    if (dn) rhs_name = IDENTIFIER_POINTER(dn);
                }
                else if (anode_code(c.rhs) == VAR_DECL) {
                    anode dn = decl_name(c.rhs);
                    if (dn) rhs_name = IDENTIFIER_POINTER(dn);
                }
                fprintf(stderr, "  insert copy in BB%d: %s = %s (from BB%d)\n",
                        pred->index, lhs_name, rhs_name, pred->index);
            }
        }

        // Clear phi nodes
        b->phi = NULL;
    }

    fprintf(stderr, "=== eliminate_phis done ===\n");
}

// ── resolve_expr: recursively replace IR_SSA_NAME with VAR_DECL ──────

static void resolve_expr(anode *expr_ptr) {
    if (!expr_ptr || !*expr_ptr)
        return;

    anode node = *expr_ptr;

    if (anode_code(node) == IR_SSA_NAME) {
        anode_ssa_name *ssa = (anode_ssa_name*)node;
        *expr_ptr = ssa->var; // replace with underlying VAR_DECL
        return;
    }

    // Recurse into expression operands
    int len = anode_code_length(anode_code(node));
    if (len > 0 && EXPR_P(node)) {
        for (int i = 0; i < len; i++) {
            resolve_expr(&ANODE_OPERAND(node, i));
        }
    }
}

// ── resolve_ssa_names ────────────────────────────────────────────────

void resolve_ssa_names(basic_block_t *start) {
    fprintf(stderr, "=== Resolving SSA names ===\n");

    for (basic_block_t *b = start; b && b != EXIT_BLOCK_PTR; b = b->next) {
        for (anode s = b->entry; s; s = ANODE_CHAIN(s)) {
            anode stmt = ANODE_VALUE(s);
            if (!stmt)
                continue;

            // For MODIFY_EXPR, resolve both LHS and RHS
            // But LHS of MODIFY_EXPR could be IR_SSA_NAME
            if (anode_code(stmt) == MODIFY_EXPR) {
                resolve_expr(&ANODE_OPERAND(stmt, 0)); // LHS
                resolve_expr(&ANODE_OPERAND(stmt, 1)); // RHS
            } else if (anode_code(stmt) == IR_JUMP) {
                // IR_JUMP has condition and target
                resolve_expr(&ANODE_OPERAND(stmt, 0)); // condition
                // operand 1 is the label (IR_LABEL), skip
            } else if (EXPR_P(stmt)) {
                int len = anode_code_length(anode_code(stmt));
                for (int i = 0; i < len; i++) {
                    resolve_expr(&ANODE_OPERAND(stmt, i));
                }
            }
        }
    }

    fprintf(stderr, "=== resolve_ssa_names done ===\n");
}

// ── remove_dead_copies ───────────────────────────────────────────────

void remove_dead_copies(basic_block_t *start) {
    fprintf(stderr, "=== Removing dead copies (x = x) ===\n");

    int removed = 0;

    for (basic_block_t *b = start; b && b != EXIT_BLOCK_PTR; b = b->next) {
        anode prev = NULL;
        for (anode s = b->entry; s; s = ANODE_CHAIN(s)) {
            anode stmt = ANODE_VALUE(s);
            if (stmt && anode_code(stmt) == MODIFY_EXPR) {
                anode lhs = ANODE_OPERAND(stmt, 0);
                anode rhs = ANODE_OPERAND(stmt, 1);
                // Check if LHS and RHS are the same VAR_DECL
                if (lhs && rhs && lhs == rhs) {
                    // Remove this statement from the chain
                    if (prev) {
                        ANODE_CHAIN(prev) = ANODE_CHAIN(s);
                    } else {
                        b->entry = ANODE_CHAIN(s);
                    }
                    removed++;
                    continue;
                }
            }
            prev = s;
        }
    }

    fprintf(stderr, "  removed %d dead copies\n", removed);
    fprintf(stderr, "=== remove_dead_copies done ===\n");
}