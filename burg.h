#pragma once

#include "anode.h"
#include <map>
#include <string>
#include <vector>

// ── BURG DAG Node ───────────────────────────────────────────────────

struct BurgNode {
    int op;                     // IR node type code
    anode ir_node;              // original IR node
    BurgNode* kids[3];          // children
    int nkids;
    int rule;                   // matched rule (-1 = not matched)
    int cost;                   // cost of best subtree
    BurgNode* parent;

    BurgNode(int opcode) : op(opcode), ir_node(NULL), nkids(0), rule(-1), cost(0), parent(NULL) {
        kids[0] = kids[1] = kids[2] = NULL;
    }
};

// ── BURG Rule ───────────────────────────────────────────────────────

struct BurgRule {
    int lhs;                    // non-terminal
    const char* pattern;        // pattern name (e.g., "plus", "reg")
    int pattern_op;             // IR code for pattern
    const char* tmpl;           // assembly template
    int cost;                   // rule cost
    int nkids;                  // number of kids
};

// ── BURG Matcher ───────────────────────────────────────────────────

class BurgMatcher {
public:
    std::vector<BurgRule> rules;
    std::map<int, std::vector<int>> rules_by_op;  // op -> rule indices

    void add_rule(const BurgRule& r);
    void finalize();

    // Build DAG from IR expression
    BurgNode* build_dag(anode expr);

    // Find best rule for a node
    int match(BurgNode* node);

    // Emit code from matched DAG
    void emit(BurgNode* node);
};

// ── Built-in rules ─────────────────────────────────────────────────

void init_burg_rules(BurgMatcher& matcher);