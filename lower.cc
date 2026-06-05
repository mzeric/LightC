#include "anode.h"
#include "lower.h"
#include "types.h"
#include "type_rules.h"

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
        return true;
    case ADDR_EXPR: {
        anode operand = ANODE_OPERAND(t, 0);
        if (!operand) return true;
        int oc = ANODE_CODE(operand);
        return (oc == VAR_DECL || oc == PARM_DECL || oc == STRING_CST ||
                oc == RESULT_DECL || oc == FUNCTION_DECL);
    }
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

anode create_tmp_var_raw(const lightc::Type *type, const char *prefix) {
    return build_decl(VAR_DECL, create_tmp_var_name(prefix), type);
}

static const lightc::Type *integer_promoted_expr_type(anode val) {
    if (!g_type_ctx || !val)
        return nullptr;
    lightc::TypeRules rules(g_type_ctx);
    int code = anode_code(val);
    if (code == BIT_NOT_EXPR || code == NEGATE_EXPR) {
        anode op = ANODE_OPERAND(val, 0);
        const lightc::Type *op_ty = op ? op->type : nullptr;
        if (!op_ty || !op_ty->is_integer())
            return nullptr;
        return rules.integer_promotion(op_ty);
    }

    if (code == LSHIFT_EXPR || code == RSHIFT_EXPR) {
        anode lhs = ANODE_OPERAND(val, 0);
        const lightc::Type *lhs_ty = lhs ? lhs->type : nullptr;
        if (!lhs_ty || !lhs_ty->is_integer())
            return nullptr;
        return rules.integer_promotion(lhs_ty);
    }

    if (code == BIT_AND_EXPR || code == BIT_IOR_EXPR || code == BIT_XOR_EXPR ||
        code == PLUS_EXPR || code == MINUS_EXPR || code == MULT_EXPR ||
        code == TRUNC_DIV_EXPR || code == TRUNC_MOD_EXPR) {
        anode lhs = ANODE_OPERAND(val, 0);
        anode rhs = ANODE_OPERAND(val, 1);
        const lightc::Type *lhs_ty = lhs ? lhs->type : nullptr;
        const lightc::Type *rhs_ty = rhs ? rhs->type : nullptr;
        if (!lhs_ty || !rhs_ty || !lhs_ty->is_arithmetic() || !rhs_ty->is_arithmetic())
            return nullptr;
        return rules.usual_arithmetic_conversion(lhs_ty, rhs_ty);
    }

    return nullptr;
}

anode create_tmp_var(anode val) {
    const lightc::Type *type = val->type;
    // Comparison and logical ops always produce int, regardless of operand types
    int vc = anode_code(val);
    if (vc == LT_EXPR || vc == LE_EXPR || vc == GT_EXPR ||
        vc == GE_EXPR || vc == EQ_EXPR || vc == NE_EXPR ||
        vc == TRUTH_AND_EXPR || vc == TRUTH_OR_EXPR ||
        vc == TRUTH_ANDIF_EXPR || vc == TRUTH_ORIF_EXPR ||
        vc == TRUTH_NOT_EXPR || vc == TRUTH_XOR_EXPR)
        type = g_type_ctx->int_ty;
    if (const lightc::Type *promoted = integer_promoted_expr_type(val))
        type = promoted;
    if (anode_code(val) == IR_SSA_NAME)
        val = ((anode_ssa_name*)val)->var;
    const char *name = "T";
    if (anode_code_class(anode_code(val)) == 'd')
        name = IDENTIFIER_POINTER(decl_name(val));
    return create_tmp_var_raw(type, name);
}

// ── Sequence Utilities ───────────────────────────────────────────────

static anode lower_seq_tail(anode_seq seq) {
    if (!seq)
        return NULL;
    anode tail = ANODE_PURPOSE(seq);
    if (!tail) {
        tail = chain_last(seq);
        ANODE_PURPOSE(seq) = tail;
    }
    return tail;
}

static void lower_append_seq(anode_seq *dst, anode src) {
    if (src == NULL)
        return;
    if (*dst == NULL)
        *dst = new anode_list();

    anode tail = lower_seq_tail(*dst);
    ANODE_CHAIN(tail) = src;
    ANODE_PURPOSE(*dst) = chain_last(src);
}

void lower_add_ir(anode_seq *dst, anode_seq src) {
    if (*dst == NULL)
        *dst = new anode_list();
    assert(ANODE_CODE(*dst) == ANODE_LIST);
    if (src == NULL) return;
    if (ANODE_CODE(src) == ANODE_LIST) {
        lower_append_seq(dst, src);
    } else {
        anode n = build_list(NULL, src);
        lower_append_seq(dst, n);
    }
}

void lower_seq_add(anode_seq *dst, anode_seq src) {
    lower_append_seq(dst, src);
}

// ── Helper: make constants ───────────────────────────────────────────

static anode make_zero() {
    anode_int_cst *zero = new anode_int_cst(0);
    zero->type = g_type_ctx ? g_type_ctx->int_ty : nullptr;
    return zero;
}

static int aggregate_zero_chunk_size(int remaining) {
    if (remaining >= 8) return 8;
    if (remaining >= 4) return 4;
    if (remaining >= 2) return 2;
    return 1;
}

static const lightc::Type *integer_type_for_size(int size) {
    if (!g_type_ctx) return nullptr;
    if (size == 8) return g_type_ctx->ulong_ty;
    if (size == 4) return g_type_ctx->uint_ty;
    if (size == 2) return g_type_ctx->ushort_ty;
    return g_type_ctx->uchar_ty;
}

static anode make_int_cst(int val) {
    anode_int_cst *cst = new anode_int_cst(val);
    cst->type = g_type_ctx ? g_type_ctx->int_ty : nullptr;
    return cst;
}

// Make a 64-bit integer constant. Used for bitfield mask/shift constants whose
// values can exceed 32 bits (e.g. uint64_t bitfields wider than 32 bits).
static anode make_long_cst(int64_t val) {
    anode_int_cst *cst = new anode_int_cst((size_t)val);
    cst->type = g_type_ctx ? g_type_ctx->long_ty : nullptr;
    return cst;
}

static const lightc::Type *pointer_offset_type() {
    return g_type_ctx ? g_type_ctx->long_ty : nullptr;
}

// ── Type Helpers ─────────────────────────────────────────────────────

int get_elem_size(anode base) {
    int elem_size = 4; // default: int
    const lightc::Type *ty = base->type;
    if (!ty && ANODE_CODE(base) == ARRAY_REF) {
        anode arr_base = ANODE_OPERAND(base, 0);
        if (arr_base && arr_base->type && arr_base->type->is_array()) {
            auto *outer = static_cast<const lightc::ArrayType*>(arr_base->type);
            ty = outer->element();
        }
    }
    if (ty && ty->is_array()) {
        auto *arr = static_cast<const lightc::ArrayType*>(ty);
        if (arr->element())
            elem_size = arr->element()->size();
    } else if (ty && ty->is_pointer()) {
        auto *pt = static_cast<const lightc::PointerType*>(ty);
        if (pt->pointee())
            elem_size = pt->pointee()->size();
    }
    if (elem_size <= 0) elem_size = 4;
    return elem_size;
}

static const lightc::Type *resolve_array_ref_type(anode node) {
    if (node->type) return node->type;
    if (ANODE_CODE(node) == ARRAY_REF) {
        anode arr_base = ANODE_OPERAND(node, 0);
        const lightc::Type *base_ty = arr_base->type;
        if (!base_ty && ANODE_CODE(arr_base) == ARRAY_REF)
            base_ty = resolve_array_ref_type(arr_base);
        if (base_ty && base_ty->is_array()) {
            auto *arr = static_cast<const lightc::ArrayType*>(base_ty);
            return arr->element();
        }
    }
    return nullptr;
}

static const lightc::Type *resolve_node_type(anode node) {
    if (!node) return nullptr;
    if (node->type) return node->type;
    if (ANODE_CODE(node) == COMPONENT_REF) {
        anode base = ANODE_OPERAND(node, 0);
        anode field = ANODE_OPERAND(node, 1);
        const lightc::Type *base_ty = resolve_node_type(base);
        if (base_ty && base_ty->is_aggregate()) {
            auto *st = static_cast<const lightc::StructType*>(base_ty);
            const char *fname = nullptr;
            if (field && ANODE_CODE(field) == IDENTIFIER_NODE)
                fname = IDENTIFIER_POINTER(field);
            if (fname) {
                auto *fd = st->find_field(fname);
                if (fd) return fd->type;
            }
        }
    }
    if (ANODE_CODE(node) == ARRAY_REF)
        return resolve_array_ref_type(node);
    return nullptr;
}

int get_field_offset(anode base, anode field_name) {
    const char *fname = nullptr;
    if (field_name && ANODE_CODE(field_name) == IDENTIFIER_NODE)
        fname = IDENTIFIER_POINTER(field_name);
    if (!fname) return 0;
    const lightc::Type *ty = base->type;
    if (!ty) ty = resolve_node_type(base);
    if (ty && ty->is_aggregate()) {
        auto *st = static_cast<const lightc::StructType*>(ty);
        auto *fd = st->find_field(fname);
        if (fd) return fd->offset;
    }
    return 0;
}

const lightc::Type *get_field_type(anode base, anode field_name) {
    const char *fname = nullptr;
    if (field_name && ANODE_CODE(field_name) == IDENTIFIER_NODE)
        fname = IDENTIFIER_POINTER(field_name);
    if (!fname) return nullptr;
    const lightc::Type *ty = base->type;
    if (!ty) ty = resolve_node_type(base);
    if (ty && ty->is_aggregate()) {
        auto *st = static_cast<const lightc::StructType*>(ty);
        auto *fd = st->find_field(fname);
        if (fd) return fd->type;
    }
    return nullptr;
}

// Get bitfield info for a field access. Returns bit_width (>0) if bitfield, 0 otherwise.
static int get_field_bitwidth(anode base, anode field_name, bool &is_signed,
                              int *out_bit_offset = nullptr,
                              int *out_storage_size = nullptr) {
    is_signed = false;
    if (out_bit_offset) *out_bit_offset = 0;
    if (out_storage_size) *out_storage_size = 4;
    const char *fname = nullptr;
    if (field_name && ANODE_CODE(field_name) == IDENTIFIER_NODE)
        fname = IDENTIFIER_POINTER(field_name);
    if (!fname) return 0;
    const lightc::Type *ty = base->type;
    if (!ty) ty = resolve_node_type(base);
    if (ty && ty->is_aggregate()) {
        auto *st = static_cast<const lightc::StructType*>(ty);
        auto *fd = st->find_field(fname);
        if (fd && fd->bit_width > 0) {
            if (fd->type && fd->type->is_integer())
                is_signed = !static_cast<const lightc::IntegerType*>(fd->type)->is_unsigned();
            if (out_bit_offset) *out_bit_offset = fd->bit_offset;
            if (out_storage_size && fd->type) {
                int sz = fd->type->size();
                if (sz > 0) *out_storage_size = sz;
            }
            return fd->bit_width;
        }
    }
    return 0;
}

static const lightc::Type *bitfield_rvalue_type(bool is_signed,
                                                int bit_width,
                                                int storage_size) {
    if (!g_type_ctx || bit_width <= 0)
        return nullptr;
    if (bit_width < 32 || (is_signed && bit_width == 32))
        return g_type_ctx->int_ty;
    if (storage_size == 8)
        return is_signed ? (const lightc::Type*)g_type_ctx->long_ty
                         : (const lightc::Type*)g_type_ctx->ulong_ty;
    return is_signed ? (const lightc::Type*)g_type_ctx->int_ty
                     : (const lightc::Type*)g_type_ctx->uint_ty;
}

int get_arrow_offset(anode expr) {
    anode base = ANODE_OPERAND(expr, 0);
    anode field_name = ANODE_OPERAND(expr, 1);
    const char *fname = nullptr;
    if (field_name && ANODE_CODE(field_name) == IDENTIFIER_NODE)
        fname = IDENTIFIER_POINTER(field_name);
    if (!fname) return 0;
    const lightc::Type *bty = base->type;
    if (!bty) bty = resolve_node_type(base);
    if (bty && bty->is_pointer()) {
        auto *pt = static_cast<const lightc::PointerType*>(bty);
        if (pt->pointee() && pt->pointee()->is_aggregate()) {
            auto *st = static_cast<const lightc::StructType*>(pt->pointee());
            auto *fd = st->find_field(fname);
            if (fd) return fd->offset;
        }
    }
    return 0;
}

// ── emit_bitfield_write: read-modify-write for bitfield store ────────
// Given address, byte_offset, bit_offset, bit_width, and new value,
// emit: old = load(addr+offset); merged = (old & ~mask) | (new << bit_offset); store(merged)
// `storage_size` is the size in bytes of the bitfield's storage unit
// (sizeof of the bitfield's declared type — e.g. 8 for uint64_t).
static void emit_bitfield_write(anode addr, int byte_offset, int bit_offset,
                                 int bit_width, anode new_val, anode_seq *pre,
                                 int storage_size = 4) {
    const lightc::Type *unit_ty =
        (storage_size == 8) ? (const lightc::Type*)g_type_ctx->long_ty
                            : (const lightc::Type*)g_type_ctx->int_ty;
    auto make_cst = [&](int64_t v) {
        return (storage_size == 8) ? make_long_cst(v) : make_int_cst((int)v);
    };

    // Load storage unit
    anode mem = build_stmt(MEM_REF, addr, make_int_cst(byte_offset));
    mem->type = unit_ty;
    anode old = emit_tmp(mem, pre);

    // Build field mask: ((1 << bw) - 1) << bit_offset (full 64-bit)
    int64_t value_mask = (bit_width >= 64) ? (int64_t)-1 : ((1LL << bit_width) - 1);
    int64_t field_mask = value_mask << bit_offset;

    // Clear old bits: old & ~field_mask
    anode clear_mask = make_cst(~field_mask);
    anode cleared = build_stmt(BIT_AND_EXPR, old, clear_mask);
    cleared->type = unit_ty;
    anode cleared_tmp = emit_tmp(cleared, pre);

    // Mask new value to bit_width bits
    anode val_mask = make_cst(value_mask);
    anode masked_val = build_stmt(BIT_AND_EXPR, new_val, val_mask);
    masked_val->type = unit_ty;
    anode masked_tmp = emit_tmp(masked_val, pre);

    // Shift new value to position
    anode shifted = masked_tmp;
    if (bit_offset > 0) {
        anode sh_amt = make_int_cst(bit_offset);
        anode lsh = build_stmt(LSHIFT_EXPR, masked_tmp, sh_amt);
        lsh->type = unit_ty;
        shifted = emit_tmp(lsh, pre);
    }

    // Merge: cleared | shifted
    anode merged = build_stmt(BIT_IOR_EXPR, cleared_tmp, shifted);
    merged->type = unit_ty;
    anode merged_tmp = emit_tmp(merged, pre);

    // Store back
    anode store_mem = build_stmt(MEM_REF, addr, make_int_cst(byte_offset));
    store_mem->type = unit_ty;
    anode store = build_stmt(MODIFY_EXPR, store_mem, merged_tmp);
    store->type = unit_ty;
    lower_and_add(store, pre);
}

// ── emit_tmp: create temp, assign, return temp ───────────────────────

anode emit_tmp(anode value, anode_seq *pre) {
    anode tmp = create_tmp_var(value);
    if (const lightc::Type *promoted = integer_promoted_expr_type(value))
        value->type = promoted;
    // Propagate type from value to temp if not already set
    if (!tmp->type && value->type)
        tmp->type = value->type;
    // Ensure value also has type
    if (!value->type && tmp->type)
        value->type = tmp->type;
    anode init = build_stmt(INIT_EXPR, tmp, value);
    init->type = tmp->type;
    lower_and_add(init, pre);
    return tmp;
}

static anode emit_convert_tmp(anode value, const lightc::Type *type, anode_seq *pre) {
    if (!value || !type)
        return value;
    if (value->type && lightc::TypeContext::types_equal(value->type, type)) {
        value->type = type;
        return value;
    }
    anode conv = build1(CONVERT_EXPR, type, value);
    return emit_tmp(conv, pre);
}

static anode lower_bitfield_stored_value(anode value, bool is_signed,
                                         int bit_width, int storage_size,
                                         anode_seq *pre) {
    if (!value || bit_width <= 0 || bit_width >= 64)
        return value;

    const lightc::Type *unit_ty =
        (storage_size == 8) ? (const lightc::Type*)g_type_ctx->long_ty
                            : (const lightc::Type*)g_type_ctx->int_ty;
    const lightc::Type *rvalue_ty =
        bitfield_rvalue_type(is_signed, bit_width, storage_size);
    int total_bits = storage_size * 8;

    anode unit_value = emit_convert_tmp(value, unit_ty, pre);
    uint64_t mask_bits = (1ULL << bit_width) - 1ULL;
    anode mask_val = (storage_size == 8)
        ? make_long_cst((int64_t)mask_bits)
        : make_int_cst((int)mask_bits);
    anode mask = build_stmt(BIT_AND_EXPR, unit_value, mask_val);
    mask->type = unit_ty;
    anode masked = emit_tmp(mask, pre);

    if (is_signed) {
        int shift = total_bits - bit_width;
        anode result = masked;
        if (shift > 0) {
            anode sh_amt = make_int_cst(shift);
            anode lsh = build_stmt(LSHIFT_EXPR, masked, sh_amt);
            lsh->type = unit_ty;
            anode lsh_result = emit_tmp(lsh, pre);

            anode rsh = build_stmt(RSHIFT_EXPR, lsh_result, sh_amt);
            rsh->type = unit_ty;
            result = emit_tmp(rsh, pre);
        }
        return emit_convert_tmp(result, rvalue_ty, pre);
    }

    return emit_convert_tmp(masked, rvalue_ty, pre);
}

// ── lower_and_add ────────────────────────────────────────────────────

enum lower_status lower_and_add(anode stmt, anode_seq *pre) {
    anode list = build_list(NULL, stmt);
    lower_append_seq(pre, list);
    return LS_DONE;
}

// forward declarations
static anode build_scaled_addr(anode base, anode index, int elem_size, anode_seq *pre);
static anode materialize_compound_literal(anode expr, anode_seq *pre);

static anode build_addr_plus_const(anode addr, int byte_offset) {
    if (byte_offset == 0)
        return addr;
    if (addr && ANODE_CODE(addr) == PLUS_EXPR) {
        anode lhs = ANODE_OPERAND(addr, 0);
        anode rhs = ANODE_OPERAND(addr, 1);
        if (rhs && ANODE_CODE(rhs) == INTEGER_CST) {
            int rhs_off = (int)((anode_int_cst*)rhs)->int_cst;
            return build_addr_plus_const(lhs, rhs_off + byte_offset);
        }
        if (lhs && ANODE_CODE(lhs) == INTEGER_CST) {
            int lhs_off = (int)((anode_int_cst*)lhs)->int_cst;
            return build_addr_plus_const(rhs, lhs_off + byte_offset);
        }
    }
    anode off = make_int_cst(byte_offset);
    anode sum = build_stmt(PLUS_EXPR, addr, off);
    sum->type = addr ? addr->type : pointer_offset_type();
    return sum;
}

// ── lower_address: get the address of a base for MEM_REF ─────────────

anode lower_address(anode base, anode_seq *pre) {
    if (ANODE_CODE(base) == VAR_DECL || ANODE_CODE(base) == PARM_DECL) {
        // For pointer-typed bases, the "address for array indexing" is the
        // pointer's value itself (it already points to the elements). For
        // non-pointer bases (true arrays / scalars on stack), take &base.
        if (base->type && base->type->is_pointer())
            return base;
        return build_addr_expr(base);
    }
    if (ANODE_CODE(base) == ARRAY_REF) {
        anode arr_base = ANODE_OPERAND(base, 0);
        anode index = ANODE_OPERAND(base, 1);
        anode base_addr = lower_address(arr_base, pre);
        if (index && ANODE_CODE(index) == INTEGER_CST) {
            long long idx = (long long)((anode_int_cst*)index)->int_cst;
            int elem_size = get_elem_size(arr_base);
            return build_addr_plus_const(base_addr, (int)(idx * elem_size));
        }
        anode idx_val = lower_rvalue(index, pre);
        int elem_size = get_elem_size(arr_base);
        return build_scaled_addr(base_addr, idx_val, elem_size, pre);
    }
    if (ANODE_CODE(base) == COMPONENT_REF) {
        anode struct_base = ANODE_OPERAND(base, 0);
        anode addr = lower_address(struct_base, pre);
        int offset = get_field_offset(struct_base, ANODE_OPERAND(base, 1));
        return build_addr_plus_const(addr, offset);
    }
    if (ANODE_CODE(base) == INDIRECT_REF) {
        // (*ptr) → address is the pointer value itself
        return lower_rvalue(ANODE_OPERAND(base, 0), pre);
    }
    if (ANODE_CODE(base) == ARROW_EXPR) {
        // ptr->field → address is the pointer value
        return lower_rvalue(ANODE_OPERAND(base, 0), pre);
    }
    if (ANODE_CODE(base) == COMPOUND_LITERAL_EXPR) {
        anode obj = materialize_compound_literal(base, pre);
        return build_addr_expr(obj);
    }
    return lower_rvalue(base, pre);
}

// ── build_scaled_addr: base + index * elem_size ──────────────────────

static anode build_scaled_addr(anode base, anode index, int elem_size, anode_seq *pre) {
    if (elem_size == 1) {
        anode addr = build_stmt(PLUS_EXPR, base, index);
        addr->type = base->type;
        return emit_tmp(addr, pre);
    }
    anode scale = make_int_cst(elem_size);
    anode scaled = build_stmt(MULT_EXPR, index, scale);
    scaled->type = pointer_offset_type();

    anode addr = build_stmt(PLUS_EXPR, base, scaled);
    addr->type = base->type;
    return emit_tmp(addr, pre);
}

// ── normalize_lhs: convert complex LHS to MEM_REF ────────────────────

anode normalize_lhs(anode lhs, anode_seq *pre) {
    if (!lhs) return lhs;
    switch (ANODE_CODE(lhs)) {
    case COMPOUND_LITERAL_EXPR:
        return materialize_compound_literal(lhs, pre);
    case VAR_DECL:
    case PARM_DECL:
    case RESULT_DECL:
        return lhs;
    case INDIRECT_REF: {
        anode ptr = lower_rvalue(ANODE_OPERAND(lhs, 0), pre);
        anode mem = build_stmt(MEM_REF, ptr, make_zero());
        mem->type = lhs->type;
        if (!mem->type && ptr->type && ptr->type->is_pointer()) {
            auto *pt = static_cast<const lightc::PointerType*>(ptr->type);
            if (pt->pointee())
                mem->type = pt->pointee();
        }
        return mem;
    }
    case ARRAY_REF: {
        anode base = ANODE_OPERAND(lhs, 0);
        anode index = ANODE_OPERAND(lhs, 1);
        anode base_addr = lower_address(base, pre);
        anode idx_val = lower_rvalue(index, pre);
        int elem_size = get_elem_size(base);
        anode mem = NULL;
        if (index && ANODE_CODE(index) == INTEGER_CST) {
            long long idx = (long long)((anode_int_cst*)index)->int_cst;
            mem = build_stmt(MEM_REF, base_addr, make_int_cst((int)(idx * elem_size)));
        } else {
            anode addr = build_scaled_addr(base_addr, idx_val, elem_size, pre);
            mem = build_stmt(MEM_REF, addr, make_zero());
        }
        const lightc::Type *base_ty = base->type;
        if (!base_ty) base_ty = resolve_array_ref_type(base);
        if (base_ty && base_ty->is_array()) {
            auto *arr = static_cast<const lightc::ArrayType*>(base_ty);
            mem->type = arr->element() ? arr->element() : base_ty;
        } else if (base_ty && base_ty->is_pointer()) {
            auto *pt = static_cast<const lightc::PointerType*>(base_ty);
            mem->type = pt->pointee() ? pt->pointee() : base_ty;
        } else {
            mem->type = base_ty;
        }
        return mem;
    }
    case COMPONENT_REF: {
        anode base = ANODE_OPERAND(lhs, 0);
        anode field_name = ANODE_OPERAND(lhs, 1);
        anode addr = lower_address(base, pre);
        int offset = get_field_offset(base, field_name);
        anode mem = build_stmt(MEM_REF, addr, make_int_cst(offset));
        mem->type = get_field_type(base, field_name);
        if (!mem->type) mem->type = lhs->type;
        return mem;
    }
    case ARROW_EXPR: {
        anode ptr = lower_rvalue(ANODE_OPERAND(lhs, 0), pre);
        int offset = get_arrow_offset(lhs);
        anode mem = build_stmt(MEM_REF, ptr, make_int_cst(offset));
        mem->type = lhs->type;
        return mem;
    }
    case MEM_REF:
        lower_rvalue(ANODE_OPERAND(lhs, 0), pre);
        return lhs;
    default:
        return lhs;
    }
}

void lower_self_mod_expr(anode expr, anode_seq *pre);
static void lower_constructor_init(anode var, anode ctor, anode_seq *pre);

static anode first_constructor_value(anode ctor) {
    if (!ctor || ANODE_CODE(ctor) != CONSTRUCTOR)
        return ctor;
    anode list = ANODE_OPERAND(ctor, 0);
    return list ? ANODE_VALUE(list) : make_zero();
}

static anode materialize_compound_literal(anode expr, anode_seq *pre) {
    const lightc::Type *ty = expr ? expr->type : nullptr;
    anode tmp = create_tmp_var_raw(ty, "compound");
    anode init = expr ? ANODE_OPERAND(expr, 0) : NULL;

    if (init && ANODE_CODE(init) == CONSTRUCTOR && ty &&
        (ty->is_array() || ty->is_aggregate())) {
        lower_constructor_init(tmp, init, pre);
    } else {
        anode val = lower_rvalue(first_constructor_value(init), pre);
        anode store = build_stmt(INIT_EXPR, tmp, val);
        store->type = ty;
        lower_and_add(store, pre);
    }
    return tmp;
}

// ── lower_rvalue: lower any expression to an atom ────────────────────

anode lower_rvalue(anode expr, anode_seq *pre) {
    if (!expr) return NULL;

    if (is_ir_atom(expr)) return expr;

    switch (ANODE_CODE(expr)) {
    case COMPOUND_LITERAL_EXPR: {
        anode obj = materialize_compound_literal(expr, pre);
        if (obj && obj->type && obj->type->is_array())
            return build_addr_expr(obj);
        return obj;
    }
    case ARRAY_REF: {
        anode base = ANODE_OPERAND(expr, 0);
        anode index = ANODE_OPERAND(expr, 1);
        anode base_addr = lower_address(base, pre);
        anode idx_val = lower_rvalue(index, pre);
        int elem_size = get_elem_size(base);
        anode mem = NULL;
        if (index && ANODE_CODE(index) == INTEGER_CST) {
            long long idx = (long long)((anode_int_cst*)index)->int_cst;
            mem = build_stmt(MEM_REF, base_addr, make_int_cst((int)(idx * elem_size)));
        } else {
            anode addr = build_scaled_addr(base_addr, idx_val, elem_size, pre);
            mem = build_stmt(MEM_REF, addr, make_zero());
        }
        const lightc::Type *base_ty = base->type;
        if (!base_ty) base_ty = resolve_array_ref_type(base);
        if (base_ty && base_ty->is_array()) {
            auto *arr = static_cast<const lightc::ArrayType*>(base_ty);
            if (arr->element())
                mem->type = arr->element();
            else
                mem->type = base_ty;
        } else if (base_ty && base_ty->is_pointer()) {
            auto *pt = static_cast<const lightc::PointerType*>(base_ty);
            if (pt->pointee())
                mem->type = pt->pointee();
            else
                mem->type = base_ty;
        } else {
            mem->type = base_ty;
        }
        return mem;
    }
    case INDIRECT_REF: {
        anode ptr = lower_rvalue(ANODE_OPERAND(expr, 0), pre);
        anode mem = build_stmt(MEM_REF, ptr, make_zero());
        if (expr->type)
            mem->type = expr->type;
        else if (ptr->type && ptr->type->is_pointer()) {
            auto *pt = static_cast<const lightc::PointerType*>(ptr->type);
            if (pt->pointee())
                mem->type = pt->pointee();
        }
        return mem;
    }
    case COMPONENT_REF: {
        anode base = ANODE_OPERAND(expr, 0);
        anode field_name = ANODE_OPERAND(expr, 1);
        anode addr = lower_address(base, pre);
        int offset = get_field_offset(base, field_name);
        bool bf_signed = false;
        int bf_bit_offset = 0;
        int bf_storage = 4;
        int bf_width = get_field_bitwidth(base, field_name, bf_signed, &bf_bit_offset, &bf_storage);
        anode mem = build_stmt(MEM_REF, addr, make_int_cst(offset));
        mem->type = get_field_type(base, field_name);
        if (!mem->type) mem->type = expr->type;

        if (bf_width > 0 && bf_width < 64) {
            const lightc::Type *unit_ty =
                (bf_storage == 8) ? (const lightc::Type*)g_type_ctx->long_ty
                                  : (const lightc::Type*)g_type_ctx->int_ty;
            const lightc::Type *rvalue_ty = bitfield_rvalue_type(bf_signed, bf_width, bf_storage);
            int total_bits = bf_storage * 8;
            auto make_cst = [&](int64_t v) {
                return (bf_storage == 8) ? make_long_cst(v) : make_int_cst((int)v);
            };
            // Load the storage unit
            mem->type = unit_ty;
            anode loaded = emit_tmp(mem, pre);

            // Shift right by bit_offset to position the field at bit 0
            anode shifted = loaded;
            if (bf_bit_offset > 0) {
                anode sh_amt = make_int_cst(bf_bit_offset);
                anode rsh = build_stmt(RSHIFT_EXPR, loaded, sh_amt);
                rsh->type = unit_ty;
                shifted = emit_tmp(rsh, pre);
            }

            // Mask to extract bitfield bits: value & ((1 << bw) - 1)
            anode mask_val = make_cst((1LL << bf_width) - 1);
            anode mask = build_stmt(BIT_AND_EXPR, shifted, mask_val);
            mask->type = unit_ty;
            anode masked = emit_tmp(mask, pre);

            if (bf_signed) {
                // Sign extend: (masked << (total_bits - bw)) >> (total_bits - bw)
                int shift = total_bits - bf_width;
                anode sh_amt = make_int_cst(shift);
                anode lsh = build_stmt(LSHIFT_EXPR, masked, sh_amt);
                lsh->type = unit_ty;
                anode lsh_result = emit_tmp(lsh, pre);

                anode rsh = build_stmt(RSHIFT_EXPR, lsh_result, sh_amt);
                rsh->type = unit_ty;
                anode result = emit_tmp(rsh, pre);
                return emit_convert_tmp(result, rvalue_ty, pre);
            }
            return emit_convert_tmp(masked, rvalue_ty, pre);
        }
        return mem;
    }
    case ARROW_EXPR: {
        anode ptr = lower_rvalue(ANODE_OPERAND(expr, 0), pre);
        anode field_name = ANODE_OPERAND(expr, 1);
        int offset = get_arrow_offset(expr);
        anode mem = build_stmt(MEM_REF, ptr, make_int_cst(offset));
        mem->type = expr->type;

        // Check for bitfield
        const char *fname = nullptr;
        if (field_name && ANODE_CODE(field_name) == IDENTIFIER_NODE)
            fname = IDENTIFIER_POINTER(field_name);
        if (fname) {
            const lightc::Type *bty = ANODE_OPERAND(expr, 0)->type;
            if (!bty) bty = resolve_node_type(ANODE_OPERAND(expr, 0));
            if (bty && bty->is_pointer()) {
                auto *pt = static_cast<const lightc::PointerType*>(bty);
                if (pt->pointee() && pt->pointee()->is_aggregate()) {
                    auto *st = static_cast<const lightc::StructType*>(pt->pointee());
                    auto *fd = st->find_field(fname);
                    if (fd && fd->bit_width > 0 && fd->bit_width < 64) {
                        bool bf_signed = fd->type && fd->type->is_integer()
                            && !static_cast<const lightc::IntegerType*>(fd->type)->is_unsigned();
                        int bf_storage = (fd->type && fd->type->size() > 0) ? fd->type->size() : 4;
                        const lightc::Type *unit_ty =
                            (bf_storage == 8) ? (const lightc::Type*)g_type_ctx->long_ty
                                              : (const lightc::Type*)g_type_ctx->int_ty;
                        const lightc::Type *rvalue_ty = bitfield_rvalue_type(
                            bf_signed, fd->bit_width, bf_storage);
                        int total_bits = bf_storage * 8;
                        auto make_cst = [&](int64_t v) {
                            return (bf_storage == 8) ? make_long_cst(v) : make_int_cst((int)v);
                        };
                        mem->type = unit_ty;
                        anode loaded = emit_tmp(mem, pre);

                        anode shifted = loaded;
                        if (fd->bit_offset > 0) {
                            anode sh_amt = make_int_cst(fd->bit_offset);
                            anode rsh = build_stmt(RSHIFT_EXPR, loaded, sh_amt);
                            rsh->type = unit_ty;
                            shifted = emit_tmp(rsh, pre);
                        }

                        anode mask_val = make_cst((1LL << fd->bit_width) - 1);
                        anode mask = build_stmt(BIT_AND_EXPR, shifted, mask_val);
                        mask->type = unit_ty;
                        anode masked = emit_tmp(mask, pre);

                        if (bf_signed) {
                            int shift = total_bits - fd->bit_width;
                            anode sh_amt = make_int_cst(shift);
                            anode lsh = build_stmt(LSHIFT_EXPR, masked, sh_amt);
                            lsh->type = unit_ty;
                            anode lsh_result = emit_tmp(lsh, pre);
                            anode rsh = build_stmt(RSHIFT_EXPR, lsh_result, sh_amt);
                            rsh->type = unit_ty;
                            anode result = emit_tmp(rsh, pre);
                            return emit_convert_tmp(result, rvalue_ty, pre);
                        }
                        return emit_convert_tmp(masked, rvalue_ty, pre);
                    }
                }
            }
        }
        return mem;
    }
    case ADDR_EXPR: {
        anode operand = ANODE_OPERAND(expr, 0);
        if (operand && (ANODE_CODE(operand) == VAR_DECL ||
                        ANODE_CODE(operand) == PARM_DECL)) {
            return expr;
        }
        anode lowered = normalize_lhs(operand, pre);
        // ADDR_EXPR(MEM_REF(addr, offset)) simplifies to addr + offset
        if (lowered && ANODE_CODE(lowered) == MEM_REF) {
            anode addr = ANODE_OPERAND(lowered, 0);
            anode off = ANODE_OPERAND(lowered, 1);
            if (off && anode_code(off) == INTEGER_CST) {
                long long off_val = (long long)((anode_int_cst*)off)->int_cst;
                if (off_val == 0) {
                    return addr; // just the address
                }
                anode add = build_addr_plus_const(addr, (int)off_val);
                add->type = expr->type;
                return add;
            }
        }
        ANODE_OPERAND(expr, 0) = lowered;
        return expr;
    }
    case NEGATE_EXPR: {
        anode val = lower_rvalue(ANODE_OPERAND(expr, 0), pre);
        ANODE_OPERAND(expr, 0) = val;
        // Propagate type from operand if expression doesn't have it
        if (!expr->type && val)
            expr->type = val->type;
        return emit_tmp(expr, pre);
    }
    case POSTINCREMENT_EXPR:
    case POSTDECREMENT_EXPR: {
        int arith_code = (ANODE_CODE(expr) == POSTDECREMENT_EXPR) ? MINUS_EXPR : PLUS_EXPR;
        anode lvalue = ANODE_OPERAND(expr, 0);
        anode rhs = ANODE_OPERAND(expr, 1);
        // Bitfield increment/decrement
        if (lvalue && ANODE_CODE(lvalue) == COMPONENT_REF) {
            anode base = ANODE_OPERAND(lvalue, 0);
            anode field_name = ANODE_OPERAND(lvalue, 1);
            bool bf_signed = false;
            int bf_bit_offset = 0;
            int bf_storage = 4;
            int bf_width = get_field_bitwidth(base, field_name, bf_signed, &bf_bit_offset, &bf_storage);
            if (bf_width > 0 && bf_width < 64) {
                // Read old value via COMPONENT_REF rvalue (handles bitfield extraction)
                anode old_rvalue = lower_rvalue(lvalue, pre);
                anode tmp = emit_tmp(old_rvalue, pre);
                anode new_val = build_stmt(arith_code, tmp, rhs);
                new_val->type = tmp->type;
                new_val = emit_tmp(new_val, pre);
                anode addr = lower_address(base, pre);
                int byte_offset = get_field_offset(base, field_name);
                emit_bitfield_write(addr, byte_offset, bf_bit_offset, bf_width, new_val, pre, bf_storage);
                return tmp;
            }
        }
        anode norm_lval = normalize_lhs(lvalue, pre);
        anode old_val = lower_rvalue(norm_lval, pre);
        anode tmp = emit_tmp(old_val, pre);
        anode new_val = build_stmt(arith_code, tmp, rhs);
        new_val->type = norm_lval->type;
        new_val = emit_tmp(new_val, pre);
        anode store = build_stmt(MODIFY_EXPR, norm_lval, new_val);
        store->type = norm_lval->type;
        lower_and_add(store, pre);
        return tmp;
    }
    case PREINCREMENT_EXPR:
    case PREDECREMENT_EXPR: {
        int arith_code = (ANODE_CODE(expr) == PREDECREMENT_EXPR) ? MINUS_EXPR : PLUS_EXPR;
        anode lvalue = ANODE_OPERAND(expr, 0);
        anode rhs = ANODE_OPERAND(expr, 1);
        // Bitfield increment/decrement
        if (lvalue && ANODE_CODE(lvalue) == COMPONENT_REF) {
            anode base = ANODE_OPERAND(lvalue, 0);
            anode field_name = ANODE_OPERAND(lvalue, 1);
            bool bf_signed = false;
            int bf_bit_offset = 0;
            int bf_storage = 4;
            int bf_width = get_field_bitwidth(base, field_name, bf_signed, &bf_bit_offset, &bf_storage);
            if (bf_width > 0 && bf_width < 64) {
                anode old_rvalue = lower_rvalue(lvalue, pre);
                anode new_val = build_stmt(arith_code, old_rvalue, rhs);
                new_val->type = old_rvalue->type;
                new_val = emit_tmp(new_val, pre);
                anode stored_val = lower_bitfield_stored_value(new_val, bf_signed,
                                                               bf_width, bf_storage, pre);
                anode addr = lower_address(base, pre);
                int byte_offset = get_field_offset(base, field_name);
                emit_bitfield_write(addr, byte_offset, bf_bit_offset, bf_width, stored_val, pre, bf_storage);
                return stored_val;
            }
        }
        anode norm_lval = normalize_lhs(lvalue, pre);
        anode old_val = lower_rvalue(norm_lval, pre);
        anode new_val = build_stmt(arith_code, old_val, rhs);
        new_val->type = norm_lval->type;
        new_val = emit_tmp(new_val, pre);
        anode store = build_stmt(MODIFY_EXPR, norm_lval, new_val);
        store->type = norm_lval->type;
        lower_and_add(store, pre);
        return new_val;
    }
    case MODIFY_EXPR: {
        anode lhs = ANODE_OPERAND(expr, 0);
        anode rhs = ANODE_OPERAND(expr, 1);
        // Check for bitfield write
        if (lhs && ANODE_CODE(lhs) == COMPONENT_REF) {
            anode base = ANODE_OPERAND(lhs, 0);
            anode field_name = ANODE_OPERAND(lhs, 1);
            bool bf_signed = false;
            int bf_bit_offset = 0;
            int bf_storage = 4;
            int bf_width = get_field_bitwidth(base, field_name, bf_signed, &bf_bit_offset, &bf_storage);
            if (bf_width > 0 && bf_width < 64) {
                anode addr = lower_address(base, pre);
                int byte_offset = get_field_offset(base, field_name);
                anode norm_rhs = lower_rvalue(rhs, pre);
                anode stored_val = lower_bitfield_stored_value(norm_rhs, bf_signed,
                                                               bf_width, bf_storage, pre);
                emit_bitfield_write(addr, byte_offset, bf_bit_offset, bf_width, stored_val, pre, bf_storage);
                return stored_val;
            }
        }
        anode norm_lhs = normalize_lhs(lhs, pre);
        anode norm_rhs = lower_rvalue(rhs, pre);
        int code = ANODE_CODE(expr);
        anode assign = build_stmt(code, norm_lhs, norm_rhs);
        assign->type = norm_lhs->type;
        lower_and_add(assign, pre);
        if (anode_code(norm_lhs) == VAR_DECL || anode_code(norm_lhs) == PARM_DECL)
            return norm_lhs;
        // C semantics: result of assignment has TYPE of LHS, with the stored
        // (truncated) value. If LHS type is narrower than RHS type, simply
        // returning norm_rhs gives the un-truncated value, which causes the
        // wrong sign/zero-extension when the result is used in a wider context
        // (csmith seed 79: `(*uint32_lvalue) = int64_expr` used in long XOR).
        // Wrap in CONVERT_EXPR to LHS type so downstream sees correct value.
        if (norm_lhs && norm_lhs->type && norm_rhs && norm_rhs->type &&
            !lightc::TypeContext::types_equal(norm_lhs->type, norm_rhs->type)) {
            anode conv = build1(CONVERT_EXPR, norm_lhs->type, norm_rhs);
            return conv;
        }
        return norm_rhs;
    }
    case CALL_EXPR: {
        anode args = ANODE_OPERAND(expr, 1);
        for (anode a = args; a; a = ANODE_CHAIN(a)) {
            anode arg = ANODE_VALUE(a);
            if (arg) {
                ANODE_VALUE(a) = lower_rvalue(arg, pre);
            }
        }
        if (!expr->type) {
            anode func = ANODE_OPERAND(expr, 0);
            if (func && func->type && func->type->is_function()) {
                auto *fty = static_cast<const lightc::FunctionType*>(func->type);
                expr->type = fty->return_type();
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
    case COND_EXPR: {
        anode cond = ANODE_OPERAND(expr, 0);
        anode true_val = ANODE_OPERAND(expr, 1);
        anode false_val = ANODE_OPERAND(expr, 2);
        const lightc::Type *ty = expr->type;
        if (!ty && true_val) ty = true_val->type;
        if (!ty && false_val) ty = false_val->type;
        anode result = create_tmp_var_raw(ty, "cond");
        anode cond_v = lower_rvalue(cond, pre);
        anode_label *l_true = new anode_label("cond_true");
        anode_label *l_false = new anode_label("cond_false");
        anode_label *l_end = new anode_label("cond_end");
        anode branch = new anode_expr(IR_JUMP);
        ANODE_OPERAND(branch, 0) = cond_v;
        ANODE_OPERAND(branch, 1) = l_true;
        lower_and_add(branch, pre);
        anode goto_false = new anode_expr(IR_GOTO);
        ANODE_OPERAND(goto_false, 0) = l_false;
        lower_and_add(goto_false, pre);
        lower_and_add(l_true, pre);
        anode tv = lower_rvalue(true_val, pre);
        anode store_t = build_stmt(INIT_EXPR, result, tv);
        store_t->type = ty;
        lower_and_add(store_t, pre);
        anode goto_end = new anode_expr(IR_GOTO);
        ANODE_OPERAND(goto_end, 0) = l_end;
        lower_and_add(goto_end, pre);
        lower_and_add(l_false, pre);
        anode fv = lower_rvalue(false_val, pre);
        anode store_f = build_stmt(INIT_EXPR, result, fv);
        store_f->type = ty;
        lower_and_add(store_f, pre);
        lower_and_add(l_end, pre);
        return result;
    }
    case EXPR_STMT: {
        anode inner = ANODE_OPERAND(expr, 0);
        if (inner) {
            lower_statement(inner, pre);
            return lower_rvalue(inner, pre);
        }
        return NULL;
    }
    case COMPOUND_EXPR: {
        anode left = ANODE_OPERAND(expr, 0);
        anode right = ANODE_OPERAND(expr, 1);
        if (left) lower_rvalue(left, pre);
        return lower_rvalue(right, pre);
    }
    case TRUTH_ORIF_EXPR: {
        // a || b  →  result=a; if (!result) result=b; result = (result!=0)
        const lightc::Type *ty = g_type_ctx ? g_type_ctx->int_ty : nullptr;
        anode result = create_tmp_var_raw(ty, "or");
        anode lhs_val = lower_rvalue(ANODE_OPERAND(expr, 0), pre);
        anode store_l = build_stmt(INIT_EXPR, result, lhs_val);
        store_l->type = ty;
        lower_and_add(store_l, pre);
        anode_label *l_true = new anode_label("or_skip");
        anode_label *l_end = new anode_label("or_end");
        anode branch = new anode_expr(IR_JUMP);
        ANODE_OPERAND(branch, 0) = result;
        ANODE_OPERAND(branch, 1) = l_true;
        lower_and_add(branch, pre);
        anode goto_eval = new anode_expr(IR_GOTO);
        anode_label *l_eval = new anode_label("or_eval");
        ANODE_OPERAND(goto_eval, 0) = l_eval;
        lower_and_add(goto_eval, pre);
        lower_and_add(l_true, pre);
        anode one = make_int_cst(1);
        anode store_one = build_stmt(INIT_EXPR, result, one);
        store_one->type = ty;
        lower_and_add(store_one, pre);
        anode goto_end = new anode_expr(IR_GOTO);
        ANODE_OPERAND(goto_end, 0) = l_end;
        lower_and_add(goto_end, pre);
        lower_and_add(l_eval, pre);
        anode rhs_val = lower_rvalue(ANODE_OPERAND(expr, 1), pre);
        anode cmp = build_stmt(NE_EXPR, rhs_val, make_zero());
        cmp->type = ty;
        anode store_r = build_stmt(INIT_EXPR, result, cmp);
        store_r->type = ty;
        lower_and_add(store_r, pre);
        lower_and_add(l_end, pre);
        return result;
    }
    case TRUTH_ANDIF_EXPR: {
        // a && b  →  result=0; if (a) result=(b!=0)
        const lightc::Type *ty = g_type_ctx ? g_type_ctx->int_ty : nullptr;
        anode result = create_tmp_var_raw(ty, "and");
        anode zero = make_zero();
        anode store_z = build_stmt(INIT_EXPR, result, zero);
        store_z->type = ty;
        lower_and_add(store_z, pre);
        anode lhs_val = lower_rvalue(ANODE_OPERAND(expr, 0), pre);
        anode_label *l_eval = new anode_label("and_eval");
        anode_label *l_end = new anode_label("and_end");
        anode branch = new anode_expr(IR_JUMP);
        ANODE_OPERAND(branch, 0) = lhs_val;
        ANODE_OPERAND(branch, 1) = l_eval;
        lower_and_add(branch, pre);
        anode goto_end = new anode_expr(IR_GOTO);
        ANODE_OPERAND(goto_end, 0) = l_end;
        lower_and_add(goto_end, pre);
        lower_and_add(l_eval, pre);
        anode rhs_val = lower_rvalue(ANODE_OPERAND(expr, 1), pre);
        anode cmp = build_stmt(NE_EXPR, rhs_val, make_zero());
        cmp->type = ty;
        anode store_r = build_stmt(INIT_EXPR, result, cmp);
        store_r->type = ty;
        lower_and_add(store_r, pre);
        lower_and_add(l_end, pre);
        return result;
    }
    case COMPOUND_STMT: {
        // GNU statement expression: ({ stmts; expr; }) — value is last expression
        anode body = ANODE_OPERAND(expr, 0);
        anode last_val = NULL;
        for (anode s = body; s; s = ANODE_CHAIN(s)) {
            if (!ANODE_CHAIN(s)) {
                // Last statement: if it's an expression, return its value
                int code = ANODE_CODE(s);
                if (code == EXPR_STMT) {
                    anode inner = ANODE_OPERAND(s, 0);
                    if (inner)
                        last_val = lower_rvalue(inner, pre);
                } else if (anode_code_class(code) == 'e' || anode_code_class(code) == '<' ||
                           anode_code_class(code) == '1' || anode_code_class(code) == '2' ||
                           anode_code_class(code) == 'c' || anode_code_class(code) == 'd') {
                    last_val = lower_rvalue(s, pre);
                } else {
                    lower_statement(s, pre);
                }
            } else {
                lower_statement(s, pre);
            }
        }
        return last_val ? last_val : make_zero();
    }
    default: {
        char cls = anode_code_class(ANODE_CODE(expr));
        if (cls == '1' || cls == '2' || cls == '<' || cls == 'e') {
            for (int i = 0; i < anode_code_length(ANODE_CODE(expr)); i++) {
                ANODE_OPERAND(expr, i) = lower_rvalue(ANODE_OPERAND(expr, i), pre);
            }
            // Propagate type from operands if expression doesn't have it
            // Use the largest operand type (C usual arithmetic conversions)
            if (!expr->type) {
                const lightc::Type *best = nullptr;
                int best_size = 0;
                for (int i = 0; i < anode_code_length(ANODE_CODE(expr)); i++) {
                    anode op = ANODE_OPERAND(expr, i);
                    if (op && op->type) {
                        int sz = op->type->size();
                        if (!best || sz > best_size) {
                            best = op->type;
                            best_size = sz;
                        }
                    }
                }
                if (best) expr->type = best;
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

    // Check for bitfield write: lhs is COMPONENT_REF with bitfield field
    if (lhs && ANODE_CODE(lhs) == COMPONENT_REF) {
        anode base = ANODE_OPERAND(lhs, 0);
        anode field_name = ANODE_OPERAND(lhs, 1);
        bool bf_signed = false;
        int bf_bit_offset = 0;
        int bf_storage = 4;
        int bf_width = get_field_bitwidth(base, field_name, bf_signed, &bf_bit_offset, &bf_storage);
        if (bf_width > 0 && bf_width < 64) {
            anode addr = lower_address(base, pre);
            int byte_offset = get_field_offset(base, field_name);
            anode norm_rhs = lower_rvalue(rhs, pre);
            emit_bitfield_write(addr, byte_offset, bf_bit_offset, bf_width, norm_rhs, pre, bf_storage);
            return;
        }
    }
    // Check for bitfield write via ARROW_EXPR (ptr->field)
    if (lhs && ANODE_CODE(lhs) == ARROW_EXPR) {
        anode ptr = ANODE_OPERAND(lhs, 0);
        anode field_name = ANODE_OPERAND(lhs, 1);
        const char *fname = nullptr;
        if (field_name && ANODE_CODE(field_name) == IDENTIFIER_NODE)
            fname = IDENTIFIER_POINTER(field_name);
        if (fname) {
            const lightc::Type *bty = ptr->type;
            if (!bty) bty = resolve_node_type(ptr);
            if (bty && bty->is_pointer()) {
                auto *pt = static_cast<const lightc::PointerType*>(bty);
                if (pt->pointee() && pt->pointee()->is_aggregate()) {
                    auto *st = static_cast<const lightc::StructType*>(pt->pointee());
                    auto *fd = st->find_field(fname);
                    if (fd && fd->bit_width > 0 && fd->bit_width < 64) {
                        int bf_storage = (fd->type && fd->type->size() > 0) ? fd->type->size() : 4;
                        anode addr = lower_rvalue(ptr, pre);
                        anode norm_rhs = lower_rvalue(rhs, pre);
                        emit_bitfield_write(addr, fd->offset, fd->bit_offset,
                                            fd->bit_width, norm_rhs, pre, bf_storage);
                        return;
                    }
                }
            }
        }
    }

    anode norm_lhs = normalize_lhs(lhs, pre);
    anode norm_rhs = lower_rvalue(rhs, pre);

    int code = ANODE_CODE(stmt);
    anode assign = build_stmt(code, norm_lhs, norm_rhs);
    assign->type = norm_lhs->type;
    lower_and_add(assign, pre);
}

// ── lower_constructor_init: expand {init1, init2, ...} into stores ──

static void lower_constructor_init(anode var, anode ctor, anode_seq *pre) {
    anode init_list = ANODE_OPERAND(ctor, 0);
    const lightc::Type *var_type = var->type;

    auto constructor_base_addr = [](anode v, int *base_offset) -> anode {
        *base_offset = 0;
        if (v && ANODE_CODE(v) == MEM_REF) {
            anode off = ANODE_OPERAND(v, 1);
            if (off && ANODE_CODE(off) == INTEGER_CST) {
                *base_offset = (int)((anode_int_cst*)off)->int_cst;
                return ANODE_OPERAND(v, 0);
            }
        }
        return build_addr_expr(v);
    };

    if (var_type && var_type->is_array()) {
        auto *arr_ty = static_cast<const lightc::ArrayType*>(var_type);
        const lightc::Type *elem_ty = arr_ty->element();
        int elem_size = elem_ty ? elem_ty->size() : 4;
        if (elem_size <= 0) elem_size = 4;

        int base_offset = 0;
        anode base_addr = constructor_base_addr(var, &base_offset);
        int idx = 0;
        for (anode el = init_list; el; el = ANODE_CHAIN(el), idx++) {
            anode val = ANODE_VALUE(el);
            if (!val) continue;
            int byte_off = base_offset + idx * elem_size;

            if (ANODE_CODE(val) == CONSTRUCTOR && elem_ty &&
                (elem_ty->is_array() || elem_ty->is_aggregate())) {
                anode sub_var = build_stmt(MEM_REF, base_addr, make_int_cst(byte_off));
                sub_var->type = elem_ty;

                lower_constructor_init(sub_var, val, pre);
            } else {
                anode rval = lower_rvalue(val, pre);
                anode mem = build_stmt(MEM_REF, base_addr, make_int_cst(byte_off));
                mem->type = elem_ty;

                anode store = build_stmt(INIT_EXPR, mem, rval);
                store->type = elem_ty;
                lower_and_add(store, pre);
            }
        }

        int arr_len = arr_ty->length();
        if (arr_len > 0) {
            for (int i = idx; i < arr_len; i++) {
                anode zero_val = make_zero();
                if (elem_ty && elem_ty->size() == 8) {
                    zero_val->type = g_type_ctx ? g_type_ctx->long_ty : nullptr;
                }
                anode mem = build_stmt(MEM_REF, base_addr, make_int_cst(base_offset + i * elem_size));
                mem->type = elem_ty;

                anode store = build_stmt(INIT_EXPR, mem, zero_val);
                store->type = elem_ty;
                lower_and_add(store, pre);
            }
        }
    } else if (var_type && var_type->is_aggregate()) {
        auto *st = static_cast<const lightc::StructType*>(var_type);
        int base_offset = 0;
        anode base_addr = constructor_base_addr(var, &base_offset);

        // Check if struct has any bitfield fields — if so, zero-initialize
        // the struct storage first so RMW init doesn't read garbage
        bool has_bitfield = false;
        for (auto &f : st->fields()) {
            if (f.bit_width > 0) { has_bitfield = true; break; }
        }
        if (has_bitfield) {
            int sz = st->size();
            if (sz <= 0) sz = 4;
            for (int off = 0; off < sz; ) {
                int chunk = aggregate_zero_chunk_size(sz - off);
                const lightc::Type *chunk_ty = integer_type_for_size(chunk);
                anode mem = build_stmt(MEM_REF, base_addr, make_int_cst(base_offset + off));
                mem->type = chunk_ty;
                anode zero_val = make_zero();
                zero_val->type = chunk_ty;
                anode zero_store = build_stmt(INIT_EXPR, mem, zero_val);
                zero_store->type = chunk_ty;
                lower_and_add(zero_store, pre);
                off += chunk;
            }
        }

        int idx = 0;
        for (anode el = init_list; el && idx < (int)st->fields().size(); idx++) {
            auto &fld = st->fields()[idx];
            if (fld.bit_width >= 0 && fld.name.empty())
                continue;

            anode val = ANODE_VALUE(el);
            el = ANODE_CHAIN(el);
            if (!val) continue;

            int fld_offset = fld.offset;
            const lightc::Type *fld_ty = fld.type;
            int fld_size = fld_ty ? fld_ty->size() : 4;

            if (ANODE_CODE(val) == CONSTRUCTOR && fld_ty &&
                (fld_ty->is_array() || fld_ty->is_aggregate())) {
                anode sub_var = build_stmt(MEM_REF, base_addr, make_int_cst(base_offset + fld_offset));
                sub_var->type = fld_ty;
                lower_constructor_init(sub_var, val, pre);
            } else if (fld.bit_width > 0 && fld.bit_width < 64) {
                // Bitfield initializer: use RMW
                int bf_storage = (fld.type && fld.type->size() > 0) ? fld.type->size() : 4;
                anode rval = lower_rvalue(val, pre);
                emit_bitfield_write(base_addr, base_offset + fld_offset, fld.bit_offset,
                                    fld.bit_width, rval, pre, bf_storage);
            } else {
                anode rval = lower_rvalue(val, pre);
                anode mem = build_stmt(MEM_REF, base_addr, make_int_cst(base_offset + fld_offset));
                mem->type = fld_ty;

                anode store = build_stmt(INIT_EXPR, mem, rval);
                store->type = fld_ty;
                lower_and_add(store, pre);
            }
        }
    }
}

// ── lower_statement: lower any statement ─────────────────────────────

void lower_statement(anode stmt, anode_seq *pre) {
    if (!stmt) return;

    switch (ANODE_CODE(stmt)) {
    case DECL_STMT: {
        anode decl_list = ANODE_OPERAND(stmt, 0);
        for (anode tl = decl_list; tl; tl = ANODE_CHAIN(tl)) {
            anode d = ANODE_VALUE(tl);
            if (!d) continue;
            anode var = d;
            if (anode_code(d) == IR_SSA_NAME)
                var = ((anode_ssa_name*)d)->var;
            if (anode_code(var) == VAR_DECL) {
                anode_decl *vd = (anode_decl*)var;
                if (vd->initial && ANODE_CODE(vd->initial) == CONSTRUCTOR) {
                    lower_constructor_init(var, vd->initial, pre);
                    vd->initial = NULL;
                } else if (vd->initial) {
                    vd->initial = lower_rvalue(vd->initial, pre);
                }
            }
        }
        lower_and_add(stmt, pre);
        break;
    }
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
            int ic = ANODE_CODE(inner);
            if (ic == MODIFY_EXPR || ic == INIT_EXPR) {
                lower_assign(inner, pre);
            } else if (ic == POSTINCREMENT_EXPR || ic == POSTDECREMENT_EXPR ||
                       ic == PREINCREMENT_EXPR || ic == PREDECREMENT_EXPR) {
                lower_self_mod_expr(inner, pre);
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
    case IR_JUMP: {
        anode cond = ANODE_OPERAND(stmt, 0);
        anode lowered = lower_rvalue(cond, pre);
        ANODE_OPERAND(stmt, 0) = lowered;
        lower_and_add(stmt, pre);
        break;
    }
    case IF_STMT:
    case WHILE_STMT:
    case FOR_STMT:
    case COND_EXPR:
    case IR_BRANCH:
    case IR_GOTO:
    case IR_LABEL:
    case GOTO_EXPR:
    case LABEL_EXPR:
    case BREAK_STMT:
    case CONTINUE_STMT:
    case SWITCH_STMT:
    case CASE_LABEL:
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

    // Bitfield increment/decrement
    if (lvalue && ANODE_CODE(lvalue) == COMPONENT_REF) {
        anode base = ANODE_OPERAND(lvalue, 0);
        anode field_name = ANODE_OPERAND(lvalue, 1);
        bool bf_signed = false;
        int bf_bit_offset = 0;
        int bf_storage = 4;
        int bf_width = get_field_bitwidth(base, field_name, bf_signed, &bf_bit_offset, &bf_storage);
        if (bf_width > 0 && bf_width < 64) {
            anode addr = lower_address(base, pre);
            int byte_offset = get_field_offset(base, field_name);
            anode old_rvalue = lower_rvalue(lvalue, pre);
            anode tmp = emit_tmp(old_rvalue, pre);
            anode new_val = build_stmt(arith_code, tmp, rhs);
            new_val->type = tmp->type;
            new_val = emit_tmp(new_val, pre);
            emit_bitfield_write(addr, byte_offset, bf_bit_offset, bf_width, new_val, pre, bf_storage);
            return;
        }
    }

    anode norm_lval = normalize_lhs(lvalue, pre);

    if (code == POSTINCREMENT_EXPR || code == POSTDECREMENT_EXPR) {
        anode old_val = lower_rvalue(norm_lval, pre);
        anode tmp = emit_tmp(old_val, pre);

        anode new_val = build_stmt(arith_code, tmp, rhs);
        new_val->type = norm_lval->type;
        new_val = emit_tmp(new_val, pre);

        anode store = build_stmt(MODIFY_EXPR, norm_lval, new_val);
        store->type = norm_lval->type;
        lower_and_add(store, pre);
    } else {
        anode old_val = lower_rvalue(norm_lval, pre);
        anode new_val = build_stmt(arith_code, old_val, rhs);
        new_val->type = norm_lval->type;
        new_val = emit_tmp(new_val, pre);

        anode store = build_stmt(MODIFY_EXPR, norm_lval, new_val);
        store->type = norm_lval->type;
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
    // lower-pre: runs before SSA. Linearizes nested expressions,
    // expands self-modifying ops (i++), creates temporaries.
    // Output replaces b->entry so SSA processes the lowered IR.
    basic_block_t *t;
    for (t = b; t != EXIT_BLOCK_PTR; t = t->next) {
        anode_seq ret = NULL;
        lower_block(t, &ret);
        t->entry = ret;
    }
}

// ════════════════════════════════════════════════════════════════════════
//  lower-a: SSA-preserving structural normalization
//  Runs after SSA construction, before SSA deconstruction.
//  Converts ARRAY_REF, INDIRECT_REF, COMPONENT_REF, ARROW_EXPR → MEM_REF.
//  Does NOT create temporaries — preserves SSA invariants.
// ════════════════════════════════════════════════════════════════════════

// build_mem_ref_from_array: ARRAY_REF[base, index] → MEM_REF[addr + index*elem_size, 0]
// For arrays: addr = &base (address of array start)
// For pointers: addr = base (load pointer value, then index into pointee)
static anode build_mem_ref_from_array(anode array_ref) {
    anode base = ANODE_OPERAND(array_ref, 0);
    anode index = ANODE_OPERAND(array_ref, 1);
    int elem_size = get_elem_size(base);

    anode addr;
    bool base_is_pointer = base->type && base->type->is_pointer();
    bool base_is_mem_ref = (ANODE_CODE(base) == MEM_REF);
    if (base_is_pointer && !base_is_mem_ref &&
        (ANODE_CODE(base) == VAR_DECL || ANODE_CODE(base) == PARM_DECL ||
         ANODE_CODE(base) == IR_SSA_NAME)) {
        addr = base;
        if (!addr->type || !addr->type->is_pointer()) {
            addr = build_addr_expr(base);
        }
    } else {
        addr = build_addr_expr(base);
    }

    const lightc::Type *ptr_ty = addr->type;
    if (!ptr_ty || !ptr_ty->is_pointer())
        ptr_ty = build_pointer_type(array_ref->type);

    if (index && ANODE_CODE(index) == INTEGER_CST) {
        long long idx = (long long)((anode_int_cst*)index)->int_cst;
        anode mem = build_stmt(MEM_REF, addr, make_int_cst((int)(idx * elem_size)));
        mem->type = array_ref->type;
        return mem;
    }

    if (elem_size != 1) {
        anode scale = make_int_cst(elem_size);
        anode scaled = build_stmt(MULT_EXPR, index, scale);
        scaled->type = pointer_offset_type();
        anode sum = build_stmt(PLUS_EXPR, addr, scaled);
        sum->type = ptr_ty;
        addr = sum;
    } else {
        anode sum = build_stmt(PLUS_EXPR, addr, index);
        sum->type = ptr_ty;
        addr = sum;
    }

    anode mem = build_stmt(MEM_REF, addr, make_zero());
    mem->type = array_ref->type;
    return mem;
}

// normalize_expr: recursively normalize an expression tree (no temporaries)
static anode normalize_expr(anode expr) {
    if (!expr) return NULL;

    switch (ANODE_CODE(expr)) {
    case ARRAY_REF: {
        ANODE_OPERAND(expr, 0) = normalize_expr(ANODE_OPERAND(expr, 0));
        ANODE_OPERAND(expr, 1) = normalize_expr(ANODE_OPERAND(expr, 1));
        return build_mem_ref_from_array(expr);
    }
    case INDIRECT_REF: {
        anode ptr = normalize_expr(ANODE_OPERAND(expr, 0));
        anode mem = build_stmt(MEM_REF, ptr, make_zero());
        if (expr->type)
            mem->type = expr->type;
        return mem;
    }
    case COMPONENT_REF: {
        anode base = ANODE_OPERAND(expr, 0);
        int offset = get_field_offset(base, ANODE_OPERAND(expr, 1));
        anode norm_base = normalize_expr(base);
        anode addr = build_addr_expr(norm_base);
        anode mem = build_stmt(MEM_REF, addr, make_int_cst(offset));
        mem->type = expr->type;
        return mem;
    }
    case ARROW_EXPR: {
        anode ptr = normalize_expr(ANODE_OPERAND(expr, 0));
        int offset = get_arrow_offset(expr);
        anode mem = build_stmt(MEM_REF, ptr, make_int_cst(offset));
        mem->type = expr->type;
        return mem;
    }
    case NEGATE_EXPR: {
        ANODE_OPERAND(expr, 0) = normalize_expr(ANODE_OPERAND(expr, 0));
        return expr;
    }
    case ADDR_EXPR: {
        ANODE_OPERAND(expr, 0) = normalize_expr(ANODE_OPERAND(expr, 0));
        // ADDR_EXPR(MEM_REF(addr, offset)) -> addr + offset
        anode child = ANODE_OPERAND(expr, 0);
        if (child && ANODE_CODE(child) == MEM_REF) {
            anode addr = ANODE_OPERAND(child, 0);
            anode off = ANODE_OPERAND(child, 1);
            if (off && anode_code(off) == INTEGER_CST) {
                int off_val = (int)((anode_int_cst*)off)->int_cst;
                anode add = build_addr_plus_const(addr, off_val);
                add->type = expr->type;
                return add;
            }
        }
        return expr;
    }
    default: {
        int len = anode_code_length(ANODE_CODE(expr));
        for (int i = 0; i < len; i++) {
            ANODE_OPERAND(expr, i) = normalize_expr(ANODE_OPERAND(expr, i));
        }
        return expr;
    }
    }
}

// normalize_stmt: normalize a single statement in-place
static void normalize_stmt(anode stmt) {
    if (!stmt) return;
    switch (ANODE_CODE(stmt)) {
    case MODIFY_EXPR:
    case INIT_EXPR:
        ANODE_OPERAND(stmt, 1) = normalize_expr(ANODE_OPERAND(stmt, 1));
        break;
    case DECL_STMT: {
        // Normalize initializers in each VAR_DECL
        anode decl_list = ANODE_OPERAND(stmt, 0);
        for (anode tl = decl_list; tl; tl = ANODE_CHAIN(tl)) {
            anode d = ANODE_VALUE(tl);
            if (!d) continue;
            anode var = d;
            if (anode_code(d) == IR_SSA_NAME)
                var = ((anode_ssa_name*)d)->var;
            if (anode_code(var) == VAR_DECL) {
                anode_decl *vd = (anode_decl*)var;
                if (vd->initial)
                    vd->initial = normalize_expr(vd->initial);
            }
        }
        break;
    }
    case RETURN_EXPR:
    case RETURN_STMT:
        if (ANODE_OPERAND(stmt, 0))
            ANODE_OPERAND(stmt, 0) = normalize_expr(ANODE_OPERAND(stmt, 0));
        break;
    default:
        break;
    }
}

// lower_normalize: lower-a entry point — normalize all BBs after SSA
void lower_normalize(basic_block_t *start) {
    bool trace_lower = getenv("LC_TRACE_LOWER") != NULL;
    for (basic_block_t *bb = start; bb != EXIT_BLOCK_PTR; bb = bb->next) {
        for (anode expr = bb->entry; expr; expr = ANODE_CHAIN(expr)) {
            anode stmt = ANODE_VALUE(expr);
            if (trace_lower && stmt)
                fprintf(stderr, "[lower-a] bb=%s stmt=%s\n",
                        bb->comment ? bb->comment : "?",
                        anode_code_name(ANODE_CODE(stmt)));
            normalize_stmt(stmt);
        }
    }
}
