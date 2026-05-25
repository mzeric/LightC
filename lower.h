#ifndef _LOWER_H
#define _LOWER_H

// Status codes
enum lower_status {
    LS_ERROR     = -2,
    LS_UNHANDLED = -1,
    LS_OK        = 0,
    LS_DONE      = 1
};

// Entry point: lower all basic blocks (lower-pre, before SSA)
void lower_bb(bb_t *b);

// lower-a: SSA-preserving structural normalization (after SSA, before SSA deconstruct)
void lower_normalize(basic_block_t *start);

// Core lowering functions
anode lower_rvalue(anode expr, anode_seq *pre);
void lower_statement(anode stmt, anode_seq *pre);
void lower_assign(anode stmt, anode_seq *pre);

// Classification functions
bool is_ir_atom(anode t);      // can be an operand without lowering
bool is_ir_val(anode t);       // can be RHS of MODIFY_EXPR
bool is_ir_lvalue(anode t);    // can be LHS of MODIFY_EXPR
bool is_ir_stmt(anode t);      // is a complete statement

// Legacy helpers (kept for compatibility)
bool is_ir_variable(anode t);
bool is_ir_id(anode t);
bool is_ir_addressable(anode t);
bool is_ir_constant(anode t);
bool is_ins_rhs(anode t);

// Temporary variable creation
anode create_tmp_var(anode var);
anode create_tmp_var_raw(const lightc::Type *type, const char *prefix);
anode create_tmp_var_name(const char *prefix);

// Emit tmp = value; return tmp
anode emit_tmp(anode value, anode_seq *pre);

// Sequence operations
void lower_seq_add(anode_seq *dst, anode_seq src);
void lower_add_ir(anode_seq *dst, anode_seq src);
enum lower_status lower_and_add(anode expr, anode_seq *pre_p);

#endif
