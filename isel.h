#pragma once

#include "anode.h"
#include "emit.h"
#include "machine_insn.h"
#include <string>
#include <vector>
#include <map>

struct Rule {
    int node_code;
    const char *pattern;
    const char *template_;
    int num_kids;
    int cost;
};

class ISelContext {
public:
    ISelContext(LocationManager &locs, MachineFunction &mf);

    // New interface: returns vreg id
    int emit_expr(anode expr);
    void emit_statement(anode stmt);
    std::string get_label(anode label_node);
    std::string new_label();

    // Old interface (kept for backward compat during transition)
    std::string emit_expr_asm(anode expr);
    void emit_statement_asm(anode stmt);

private:
    LocationManager &locs_;
    MachineFunction &mf_;
    int label_counter_;
    int string_label_counter_;
    std::map<std::string, std::string> label_map_;

    int emit_binary_add(anode a, anode b);
    int emit_binary_sub(anode a, anode b);
    int emit_binary_mul(anode a, anode b);
    int emit_binary_div(anode a, anode b);
    void emit_comparison(anode a, anode b);

    // Old helpers
    std::string emit_binary_op(anode a, anode b, const char* op, bool swap_sub);
};

// Old entry point (printf-based, kept for transition)
void select_instructions(basic_block_t *start, LocationManager &locs);

// New entry point (MachineFunction-based)
void select_instructions_mf(basic_block_t *start, LocationManager &locs, MachineFunction &mf);
