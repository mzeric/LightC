#include "anode.h"
#include "lower.h"
#include "types.h"

static size_t tmp_name_id = 0;

// ── Classification Functions ─────────────────────────────────────────

bool is_ir_variable(anode t) {
    return (ANODE_CODE(t) == VAR_DECL
            || ANODE_CODE(t) == PARM_DECL
            || ANODE_CODE(t) == RESULT_DECL
            || ANODE_CODE(t) == IR_SSA_NAME);
}

bool is_ir_id(anode t) {
    return (is_ir_variable(t)
            || ANODE_CODE(t) == FUNCTION_DECL
            || ANODE_CODE(t) == LABEL_DECL
            || ANODE_CODE(t) == STRING_CST
            || ANODE_CODE(t) == CONST_DECL);
}

bool is_ir_addressable(anode t) {
    return is_ir_id(t);
}

bool is_ir_constant(anode t) {
    switch (ANODE_CODE(t)) {
    case INTEGER_CST:
    case VECTOR_CST:
    case STRING_CST:
        return true;
    default:
        return false;
    }
}

// is_ir_atom: can be used as an operand of a binary/unary op in lowered IR
bool is_ir_atom(anode t) {
    if (!t) return false;
    switch (ANODE_CODE(t)) {
    case INTEGER_CST:
    case STRING_CST:
    case VAR_DECL:
    case PARM_DECL:
    case RESULT_DECL:
    case IR_SSA_NAME:
    case MEM_REF:
    case ADDR_EXPR:
        return true;
    default:
        return false;
    }
}

// is_ir_val: any valid RHS expression in lowered IR
bool is_ir_val(anode t) {
    if (!t) return false;
    if (is_ir_atom(t)) return true;
    switch (ANODE_CODE(t)) {
    case PLUS_EXPR:
    case MINUS_EXPR:
    case MULT_EXPR:
    case TRUNC_DIV_EXPR:
    case TRUNC_MOD_EXPR:
    case NEGATE_EXPR:
    case CONVERT_EXPR:
    case NOP_EXPR:
    case NON_LVALUE_EXPR:
    case CALL_EXPR:
        return true;
    default:
        return false;
    }
}

// is_ir_lvalue: can appear on the LHS of an assignment in lowered IR
bool is_ir_lvalue(anode t) {
    if (!t) return false;
    return (ANODE_CODE(t) == VAR_DECL
            || ANODE_CODE(t) == PARM_DECL
            || ANODE_CODE(t) == RESULT_DECL
            || ANODE_CODE(t) == MEM_REF);
}

// is_ir_stmt: a complete statement in lowered IR
bool is_ir_stmt(anode t) {
    if (!t) return false;
    int code = ANODE_CODE(t);
    switch (code) {
    case MODIFY_EXPR:
    case INIT_EXPR:
    case RETURN_EXPR:
    case RETURN_STMT:
    case IR_BRANCH:
    case IR_GOTO:
    case IR_LABEL:
    case IR_JUMP:
    case CALL_EXPR:
    case COND_EXPR:
    case GOTO_EXPR:
    case LABEL_EXPR:
    case CASE_LABEL:
        return true;
    default:
        return false;
    }
}

bool is_ins_rhs(anode t) {
    return (is_ir_id(t) || is_ir_constant(t));
}

// ── Temporary Variable Creation ──────────────────────────────────────

anode create_tmp_var_name(const char *prefix) {
    char *name = NULL;
    asprintf(&name, "%s.%lu", prefix ? prefix : "T", tmp_name_id++);
    anode var = new anode_identifier(name);
    free(name);
    return var;
}

anode create_tmp_var_raw(anode type, const char *prefix) {
    return build_decl(VAR_DECL, create_tmp_var_name(prefix), type);
}

anode create_tmp_var(anode val) {
    anode type = ANODE_TYPE(val);
    if (anode_code(val) == IR_SSA_NAME)
        val = ((anode_ssa_name*)val)->var;
    const char *name = "T";
    if (anode_code_class(anode_code(val)) == 'd')
        name = IDENTIFIER_POINTER(decl_name(val));
    return create_tmp_var_raw(type, name);
}

// ── Sequence Utilities ───────────────────────────────────────────────

void lower_add_ir(anode_seq *dst, anode_seq src) {
    anode last;
    assert(ANODE_CODE(*dst) == ANODE_LIST);
    if (src == NULL) return;
    last = chain_last(*dst);
    if (ANODE_CODE(src) == ANODE_LIST) {
        chain_cat(last, src);
    } else {
        anode n = build_list(NULL, src);
        ANODE_CHAIN(last) = n;
    }
}

void lower_seq_add(anode_seq *dst, anode_seq src) {
    if (src == NULL) return;
    if (*dst == NULL)
        *dst = new anode_list();
    chain_cat(*dst, src);
}

// ── Helper: make constants ───────────────────────────────────────────

static anode make_zero() {
    anode_int_cst *zero = new anode_int_cst(0);
    ANODE_TYPE(zero) = new anode_type(INTEGER_TYPE);
    return zero;
}

static anode make_int_cst(int val) {
    anode_int_cst *cst = new anode_int_cst(val);
    ANODE_TYPE(cst) = new anode_type(INTEGER_TYPE);
    return cst;
}

// ── Type Helpers ─────────────────────────────────────────────────────

int get_elem_size(anode base) {
    int elem_size = 4; // default: int
    if (base->type_info && base->type_info->is_array()) {
        auto *arr = static_cast<const lightc::ArrayType*>(base->type_info);
        if (arr->element())
            elem_size = arr->element()->size();
    } else if (base->type_info && base->type_info->is_pointer()) {
        auto *pt = static_cast<const lightc::PointerType*>(base->type_info);
        if (pt->pointee())
            elem_size = pt->pointee()->size();
    }
    if (elem_size <= 0) elem_size = 4;
    return elem_size;
}

int get_field_offset(anode base, anode field_name) {
    const char *fname = nullptr;
    if (field_name && ANODE_CODE(field_name) == IDENTIFIER_NODE)
        fname = IDENTIFIER_POINTER(field_name);
    if (!fname) return 0;
    if (base->type_info && base->type_info->is_struct()) {
        auto *st = static_cast<const lightc::StructType*>(base->type_info);
        auto *fd = st->find_field(fname);
        if (fd) return fd->offset;
    }
    return 0;
}

int get_arrow_offset(anode expr) {
    anode base = ANODE_OPERAND(expr, 0);
    anode field_name = ANODE_OPERAND(expr, 1);
    const char *fname = nullptr;
    if (field_name && ANODE_CODE(field_name) == IDENTIFIER_NODE)
        fname = IDENTIFIER_POINTER(field_name);
    if (!fname) return 0;
    if (base->type_info && base->type_info->is_pointer()) {
        auto *pt = static_cast<const lightc::PointerType*>(base->type_info);
        if (pt->pointee() && pt->pointee()->is_struct()) {
            auto *st = static_cast<const lightc::StructType*>(pt->pointee());
            auto *fd = st->find_field(fname);
            if (fd) return fd->offset;
        }
    }
    return 0;
}

// ── emit_tmp: create temp, assign, return temp ───────────────────────

anode emit_tmp(anode value, anode_seq *pre) {
    anode tmp = create_tmp_var(value);
    anode init = build_stmt(INIT_EXPR, tmp, value);
    ANODE_TYPE(init) = ANODE_TYPE(tmp);
    lower_and_add(init, pre);
    return tmp;
}

// ── lower_and_add ────────────────────────────────────────────────────

enum lower_status lower_and_add(anode stmt, anode_seq *pre) {
    if (*pre == NULL)
        *pre = new anode_list();
    anode list = build_list(NULL, stmt);
    chain_cat(*pre, list);
    return LS_DONE;
}

// ── lower_address: get the address of a base for MEM_REF ─────────────

anode lower_address(anode base, anode_seq *pre) {
    if (ANODE_CODE(base) == VAR_DECL || ANODE_CODE(base) == PARM_DECL) {
        return build_addr_expr(base);
    }
    return lower_rvalue(base, pre);
}

// ── build_scaled_addr: base + index * elem_size ──────────────────────

static anode build_scaled_addr(anode base, anode index, int elem_size, anode_seq *pre) {
    if (elem_size == 1) {
        anode addr = build_stmt(PLUS_EXPR, base, index);
        ANODE_TYPE(addr) = ANODE_TYPE(base);
        return emit_tmp(addr, pre);
    }
    anode scale = make_int_cst(elem_size);
    anode scaled = build_stmt(MULT_EXPR, index, scale);
    ANODE_TYPE(scaled) = ANODE_TYPE(index);
    scaled = emit_tmp(scaled, pre);

    anode addr = build_stmt(PLUS_EXPR, base, scaled);
    ANODE_TYPE(addr) = ANODE_TYPE(base);
    return emit_tmp(addr, pre);
}

// ── normalize_lhs: convert complex LHS to MEM_REF ────────────────────

anode normalize_lhs(anode lhs, anode_seq *pre) {
    if (!lhs) return lhs;
    switch (ANODE_CODE(lhs)) {
    case VAR_DECL:
    case PARM_DECL:
    case RESULT_DECL:
        return lhs;
    case INDIRECT_REF: {
        anode ptr = lower_rvalue(ANODE_OPERAND(lhs, 0), pre);
        anode mem = build_stmt(MEM_REF, ptr, make_zero());
        ANODE_TYPE(mem) = ANODE_TYPE(lhs);
        return mem;
    }
    case ARRAY_REF: {
        anode base = ANODE_OPERAND(lhs, 0);
        anode index = ANODE_OPERAND(lhs, 1);
        anode base_addr = lower_address(base, pre);
        anode idx_val = lower_rvalue(index, pre);
        int elem_size = get_elem_size(base);
        anode addr = build_scaled_addr(base_addr, idx_val, elem_size, pre);
        anode mem = build_stmt(MEM_REF, addr, make_zero());
        ANODE_TYPE(mem) = ANODE_TYPE(base);
        return mem;
    }
    case COMPONENT_REF: {
        anode base = ANODE_OPERAND(lhs, 0);
        anode addr = lower_address(base, pre);
        int offset = get_field_offset(base, ANODE_OPERAND(lhs, 1));
        anode mem = build_stmt(MEM_REF, addr, make_int_cst(offset));
        ANODE_TYPE(mem) = ANODE_TYPE(lhs);
        return mem;
    }
    case ARROW_EXPR: {
        anode ptr = lower_rvalue(ANODE_OPERAND(lhs, 0), pre);
        int offset = get_arrow_offset(lhs);
        anode mem = build_stmt(MEM_REF, ptr, make_int_cst(offset));
        ANODE_TYPE(mem) = ANODE_TYPE(lhs);
        return mem;
    }
    case MEM_REF:
        lower_rvalue(ANODE_OPERAND(lhs, 0), pre);
        return lhs;
    default:
        return lhs;
    }
}

// ── lower_rvalue: lower any expression to an atom ────────────────────

anode lower_rvalue(anode expr, anode_seq *pre) {
    if (!expr) return NULL;

    if (is_ir_atom(expr)) return expr;

    switch (ANODE_CODE(expr)) {
    case ARRAY_REF: {
        anode base = ANODE_OPERAND(expr, 0);
        anode index = ANODE_OPERAND(expr, 1);
        anode base_addr = lower_address(base, pre);
        anode idx_val = lower_rvalue(index, pre);
        int elem_size = get_elem_size(base);
        anode addr = build_scaled_addr(base_addr, idx_val, elem_size, pre);
        anode mem = build_stmt(MEM_REF, addr, make_zero());
        ANODE_TYPE(mem) = ANODE_TYPE(base);
        return mem;
    }
    case INDIRECT_REF: {
        anode ptr = lower_rvalue(ANODE_OPERAND(expr, 0), pre);
        anode mem = build_stmt(MEM_REF, ptr, make_zero());
        if (ANODE_TYPE(expr))
            ANODE_TYPE(mem) = ANODE_TYPE(expr);
        return mem;
    }
    case COMPONENT_REF: {
        anode base = ANODE_OPERAND(expr, 0);
        anode addr = lower_address(base, pre);
        int offset = get_field_offset(base, ANODE_OPERAND(expr, 1));
        anode mem = build_stmt(MEM_REF, addr, make_int_cst(offset));
        ANODE_TYPE(mem) = ANODE_TYPE(expr);
        return mem;
    }
    case ARROW_EXPR: {
        anode ptr = lower_rvalue(ANODE_OPERAND(expr, 0), pre);
        int offset = get_arrow_offset(expr);
        anode mem = build_stmt(MEM_REF, ptr, make_int_cst(offset));
        ANODE_TYPE(mem) = ANODE_TYPE(expr);
        return mem;
    }
    case ADDR_EXPR: {
        anode operand = ANODE_OPERAND(expr, 0);
        if (operand && (ANODE_CODE(operand) == VAR_DECL ||
                        ANODE_CODE(operand) == PARM_DECL)) {
            return expr;
        }
        anode lowered = normalize_lhs(operand, pre);
        ANODE_OPERAND(expr, 0) = lowered;
        return expr;
    }
    case NEGATE_EXPR: {
        anode val = lower_rvalue(ANODE_OPERAND(expr, 0), pre);
        anode zero = make_zero();
        ANODE_TYPE(zero) = ANODE_TYPE(val);
        anode sub = build_stmt(MINUS_EXPR, zero, val);
        ANODE_TYPE(sub) = ANODE_TYPE(expr);
        return emit_tmp(sub, pre);
    }
    case MODIFY_EXPR: {
        lower_assign(expr, pre);
        return ANODE_OPERAND(expr, 0);
    }
    case CALL_EXPR: {
        anode args = ANODE_OPERAND(expr, 1);
        for (anode a = args; a; a = ANODE_CHAIN(a)) {
            anode arg = ANODE_VALUE(a);
            if (arg) {
                ANODE_VALUE(a) = lower_rvalue(arg, pre);
            }
        }
        return emit_tmp(expr, pre);
    }
    case CONVERT_EXPR:
    case NOP_EXPR:
    case NON_LVALUE_EXPR: {
        ANODE_OPERAND(expr, 0) = lower_rvalue(ANODE_OPERAND(expr, 0), pre);
        return emit_tmp(expr, pre);
    }
    case EXPR_STMT: {
        anode inner = ANODE_OPERAND(expr, 0);
        if (inner) {
            lower_statement(inner, pre);
            return lower_rvalue(inner, pre);
        }
        return NULL;
    }
    default: {
        char cls = anode_code_class(ANODE_CODE(expr));
        if (cls == '1' || cls == '2' || cls == '<') {
            for (int i = 0; i < anode_code_length(ANODE_CODE(expr)); i++) {
                ANODE_OPERAND(expr, i) = lower_rvalue(ANODE_OPERAND(expr, i), pre);
            }
            return emit_tmp(expr, pre);
        }
        return expr;
    }
    }
}

// ── lower_assign: lower a MODIFY_EXPR / INIT_EXPR ────────────────────

void lower_assign(anode stmt, anode_seq *pre) {
    anode lhs = ANODE_OPERAND(stmt, 0);
    anode rhs = ANODE_OPERAND(stmt, 1);

    anode norm_lhs = normalize_lhs(lhs, pre);
    anode norm_rhs = lower_rvalue(rhs, pre);

    int code = ANODE_CODE(stmt);
    anode assign = build_stmt(code, norm_lhs, norm_rhs);
    ANODE_TYPE(assign) = ANODE_TYPE(norm_lhs);
    lower_and_add(assign, pre);
}

// ── lower_statement: lower any statement ─────────────────────────────

void lower_statement(anode stmt, anode_seq *pre) {
    if (!stmt) return;

    switch (ANODE_CODE(stmt)) {
    case DECL_STMT:
        // Emit declaration as-is (codegen handles alloc + initializer)
        lower_and_add(stmt, pre);
        break;
    case MODIFY_EXPR:
    case INIT_EXPR:
        lower_assign(stmt, pre);
        break;
    case RETURN_EXPR:
    case RETURN_STMT: {
        anode retval = ANODE_OPERAND(stmt, 0);
        if (retval) {
            anode val = lower_rvalue(retval, pre);
            ANODE_OPERAND(stmt, 0) = val;
        }
        lower_and_add(stmt, pre);
        break;
    }
    case EXPR_STMT: {
        anode inner = ANODE_OPERAND(stmt, 0);
        if (inner) {
            if (ANODE_CODE(inner) == MODIFY_EXPR ||
                ANODE_CODE(inner) == INIT_EXPR) {
                lower_assign(inner, pre);
            } else {
                lower_rvalue(inner, pre);
            }
        }
        break;
    }
    case CALL_EXPR:
        lower_rvalue(stmt, pre);
        break;
    case POSTDECREMENT_EXPR:
    case POSTINCREMENT_EXPR:
    case PREDECREMENT_EXPR:
    case PREINCREMENT_EXPR:
        lower_rvalue(stmt, pre);
        break;
    case IF_STMT:
    case WHILE_STMT:
    case FOR_STMT:
    case COND_EXPR:
    case IR_BRANCH:
    case IR_JUMP:
    case IR_GOTO:
    case IR_LABEL:
    case GOTO_EXPR:
    case LABEL_EXPR:
    case BREAK_STMT:
    case CONTINUE_STMT:
        lower_and_add(stmt, pre);
        break;
    case COMPOUND_STMT: {
        anode body = ANODE_OPERAND(stmt, 0);
        for (anode s = body; s; s = ANODE_CHAIN(s)) {
            lower_statement(s, pre);
        }
        break;
    }
    default:
        lower_and_add(stmt, pre);
        break;
    }
}

// ── lower_self_mod_expr: handle i++, ++i, i--, --i ───────────────────

void lower_self_mod_expr(anode expr, anode_seq *pre) {
    int code = ANODE_CODE(expr);
    int arith_code;

    if (code == POSTDECREMENT_EXPR || code == PREDECREMENT_EXPR)
        arith_code = MINUS_EXPR;
    else
        arith_code = PLUS_EXPR;

    anode lvalue = ANODE_OPERAND(expr, 0);
    anode rhs = ANODE_OPERAND(expr, 1);

    anode norm_lval = normalize_lhs(lvalue, pre);

    if (code == POSTINCREMENT_EXPR || code == POSTDECREMENT_EXPR) {
        anode old_val = lower_rvalue(norm_lval, pre);
        anode tmp = emit_tmp(old_val, pre);

        anode new_val = build_stmt(arith_code, tmp, rhs);
        ANODE_TYPE(new_val) = ANODE_TYPE(norm_lval);
        new_val = emit_tmp(new_val, pre);

        anode store = build_stmt(MODIFY_EXPR, norm_lval, new_val);
        ANODE_TYPE(store) = ANODE_TYPE(norm_lval);
        lower_and_add(store, pre);
    } else {
        anode old_val = lower_rvalue(norm_lval, pre);
        anode new_val = build_stmt(arith_code, old_val, rhs);
        ANODE_TYPE(new_val) = ANODE_TYPE(norm_lval);
        new_val = emit_tmp(new_val, pre);

        anode store = build_stmt(MODIFY_EXPR, norm_lval, new_val);
        ANODE_TYPE(store) = ANODE_TYPE(norm_lval);
        lower_and_add(store, pre);
    }
}

// ── lower_block / lower_bb: entry points ─────────────────────────────

void lower_block(basic_block_t *block, anode_seq *ret_seq) {
    for (anode expr = block->entry; expr; expr = ANODE_CHAIN(expr)) {
        anode stmt = ANODE_VALUE(expr);
        if (!stmt) continue;

        int code = ANODE_CODE(stmt);
        if (code == POSTDECREMENT_EXPR || code == POSTINCREMENT_EXPR ||
            code == PREDECREMENT_EXPR || code == PREINCREMENT_EXPR) {
            lower_self_mod_expr(stmt, ret_seq);
        } else {
            lower_statement(stmt, ret_seq);
        }
    }
}

void lower_bb(basic_block_t *b) {
    basic_block_t *t;
    for (t = b; t != EXIT_BLOCK_PTR; t = t->next) {
        anode_seq ret = NULL;
        lower_block(t, &ret);
        t->lower_ir = ret;
    }
}
