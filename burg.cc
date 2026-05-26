#include "burg.h"
#include "anode.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace std;

// ── BURG Matcher Implementation ─────────────────────────────────────

void BurgMatcher::add_rule(const BurgRule& r) {
    rules.push_back(r);
    rules_by_op[r.pattern_op].push_back(rules.size() - 1);
}

void BurgMatcher::finalize() {
    // Sort rules by cost (lower is better)
    // In a real BURG, this would do more sophisticated ordering
}

BurgNode* BurgMatcher::build_dag(anode expr) {
    if (!expr) return NULL;

    BurgNode* node = new BurgNode(anode_code(expr));
    node->ir_node = expr;

    // Build kids based on node type
    int code = anode_code(expr);
    node->nkids = 0;

    switch (code) {
    case INTEGER_CST:
    case STRING_CST:
    case REAL_CST:
    case VAR_DECL:
    case PARM_DECL:
        // Leaf nodes - no kids
        break;
    case PLUS_EXPR:
    case MINUS_EXPR:
    case MULT_EXPR:
    case TRUNC_DIV_EXPR:
    case TRUNC_MOD_EXPR:
    case BIT_AND_EXPR:
    case BIT_IOR_EXPR:
    case BIT_XOR_EXPR:
    case LSHIFT_EXPR:
    case RSHIFT_EXPR:
    case TRUTH_AND_EXPR:
    case TRUTH_OR_EXPR:
    case TRUTH_ANDIF_EXPR:
    case TRUTH_ORIF_EXPR:
    case LT_EXPR:
    case LE_EXPR:
    case GT_EXPR:
    case GE_EXPR:
    case EQ_EXPR:
    case NE_EXPR:
        // Binary ops - 2 kids
        node->kids[0] = build_dag(ANODE_OPERAND(expr, 0));
        node->kids[1] = build_dag(ANODE_OPERAND(expr, 1));
        node->nkids = 2;
        if (node->kids[0]) node->kids[0]->parent = node;
        if (node->kids[1]) node->kids[1]->parent = node;
        break;
    case MODIFY_EXPR:
        // Assignment: kid 0 is lhs (var), kid 1 is rhs (value)
        node->kids[0] = build_dag(ANODE_OPERAND(expr, 0));
        node->kids[1] = build_dag(ANODE_OPERAND(expr, 1));
        node->nkids = 2;
        if (node->kids[0]) node->kids[0]->parent = node;
        if (node->kids[1]) node->kids[1]->parent = node;
        break;
    case MEM_REF:
        // MEM_REF[base, offset] — kid 0 is the base address
        node->kids[0] = build_dag(ANODE_OPERAND(expr, 0));
        node->nkids = 1;
        if (node->kids[0]) node->kids[0]->parent = node;
        break;
    case ADDR_EXPR:
        // &x — kid 0 is the operand
        node->kids[0] = build_dag(ANODE_OPERAND(expr, 0));
        node->nkids = 1;
        if (node->kids[0]) node->kids[0]->parent = node;
        break;
    case NEGATE_EXPR:
    case TRUTH_NOT_EXPR:
    case BIT_NOT_EXPR:
        // Unary ops — kid 0 is the operand
        node->kids[0] = build_dag(ANODE_OPERAND(expr, 0));
        node->nkids = 1;
        if (node->kids[0]) node->kids[0]->parent = node;
        break;
    case CONVERT_EXPR:
    case NOP_EXPR:
    case NON_LVALUE_EXPR:
        // Type conversion — kid 0 is the operand
        node->kids[0] = build_dag(ANODE_OPERAND(expr, 0));
        node->nkids = 1;
        if (node->kids[0]) node->kids[0]->parent = node;
        break;
    case CALL_EXPR:
        // Call: no DAG kids (arguments handled at emission time).
        // Keep the ir_node for func/args access.
        node->nkids = 0;
        break;
    default:
        // Unsupported node type — let emit_direct handle it
        delete node;
        return NULL;
    }

    return node;
}

int BurgMatcher::match(BurgNode* node) {
    if (!node) return -1;

    // If already matched, return
    if (node->rule >= 0) return node->rule;

    // Find applicable rules for this op
    int best_rule = -1;
    int best_cost = 999999;

    // Look up rules by op
    if (rules_by_op.count(node->op)) {
        const vector<int>& rule_indices = rules_by_op[node->op];

        for (size_t i = 0; i < rule_indices.size(); i++) {
            const BurgRule& r = rules[rule_indices[i]];

            // Check if we have enough kids
            if (r.nkids != node->nkids) continue;

            // Check if kids match (in real BURG, this is recursive)
            bool kids_match = true;
            for (int k = 0; k < node->nkids; k++) {
                if (node->kids[k]) {
                    match(node->kids[k]);  // Recursively match kids
                }
            }

            // Calculate total cost: rule cost + kids costs
            int total_cost = r.cost;
            for (int k = 0; k < node->nkids; k++) {
                if (node->kids[k]) {
                    total_cost += node->kids[k]->cost;
                }
            }

            // Pick best (lowest cost)
            if (total_cost < best_cost) {
                best_cost = total_cost;
                best_rule = rule_indices[i];
            }
        }
    }

    node->rule = best_rule;
    node->cost = best_cost;
    return best_rule;
}

void BurgMatcher::emit(BurgNode* node) {
    if (!node || node->rule < 0) return;

    const BurgRule& r = rules[node->rule];

    // Emit kids first (post-order)
    for (int k = 0; k < node->nkids; k++) {
        if (node->kids[k]) {
            emit(node->kids[k]);
        }
    }

    // Then emit this node's template
    // For now, just print the template
    // In real BURG, would do template substitution
    printf("    ; rule %d: %s -> %s\n", node->rule, r.pattern, r.tmpl);
}

// ── Built-in x86 Rules ─────────────────────────────────────────────

void init_burg_rules(BurgMatcher& matcher) {
    // Leaf nodes
    matcher.add_rule({0, "reg", INTEGER_CST, "movl $%%d, %%eax", 1, 0});
    matcher.add_rule({0, "iconst", INTEGER_CST, "movl $%%d, %%eax", 1, 0});
    matcher.add_rule({0, "var", VAR_DECL, "movl %%s, %%eax", 2, 0});

    // Binary operations
    matcher.add_rule({0, "plus", PLUS_EXPR, "addl %%ecx, %%eax", 3, 2});
    matcher.add_rule({0, "minus", MINUS_EXPR, "subl %%eax, %%ecx\n    movl %%ecx, %%eax", 4, 2});
    matcher.add_rule({0, "mul", MULT_EXPR, "imull %%ecx, %%eax", 5, 2});
    matcher.add_rule({0, "div", TRUNC_DIV_EXPR, "cdq\n    idivl %%ecx", 10, 2});

    // Comparisons
    matcher.add_rule({0, "lt", LT_EXPR, "cmpl %%eax, %%ecx", 2, 2});
    matcher.add_rule({0, "le", LE_EXPR, "cmpl %%eax, %%ecx", 2, 2});
    matcher.add_rule({0, "gt", GT_EXPR, "cmpl %%eax, %%ecx", 2, 2});
    matcher.add_rule({0, "ge", GE_EXPR, "cmpl %%eax, %%ecx", 2, 2});
    matcher.add_rule({0, "eq", EQ_EXPR, "cmpl %%eax, %%ecx", 2, 2});
    matcher.add_rule({0, "ne", NE_EXPR, "cmpl %%eax, %%ecx", 2, 2});

    matcher.finalize();
}