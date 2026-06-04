#include "semantic.h"
#include "builtin_registry.h"
#include <cstdarg>
#include <cstdio>

extern "C" const char *progname;

SemanticAnalyzer::SemanticAnalyzer(lightc::TypeContext *ctx)
    : ctx_(ctx), type_rules_(ctx), current_return_type_(nullptr), error_count_(0) {}

void SemanticAnalyzer::analyze(anode ast) {
    for (anode stmt = ast; stmt; stmt = ANODE_CHAIN(stmt)) {
        analyze_stmt(stmt);
    }
}

// ── Statements ─────────────────────────────────────────────────────

void SemanticAnalyzer::analyze_stmt(anode stmt) {
    if (!stmt) return;

    switch (ANODE_CODE(stmt)) {
    case DECL_STMT:
        analyze_decl(stmt);
        break;
    case COMPOUND_STMT:
        analyze_compound(stmt);
        break;
    case IF_STMT:
        analyze_if(stmt);
        break;
    case WHILE_STMT:
        analyze_while(stmt);
        break;
    case FOR_STMT:
        analyze_for(stmt);
        break;
    case RETURN_EXPR:
    case RETURN_STMT:
        analyze_return(stmt);
        break;
    case EXPR_STMT:
        if (ANODE_OPERAND(stmt, 0))
            analyze_expr(ANODE_OPERAND(stmt, 0));
        break;
    case GOTO_EXPR:
    case LABEL_EXPR:
    case LABEL_STMT:
    case BREAK_STMT:
    case CONTINUE_STMT:
        // No type analysis needed
        break;
    default: {
        // Expression, constant, or declaration — analyze as expression
        char cls = anode_code_class(ANODE_CODE(stmt));
        if (strchr("<12erscd", cls))
            analyze_expr(stmt);
        break;
    }
    }
}

void SemanticAnalyzer::analyze_compound(anode stmt) {
    const lightc::Type *saved_return_type = current_return_type_;
    auto *compound = static_cast<anode_expr *>(stmt);
    if (compound->func_ret_type_)
        current_return_type_ = compound->func_ret_type_;

    anode body = ANODE_OPERAND(stmt, 0);
    for (anode s = body; s; s = ANODE_CHAIN(s)) {
        analyze_stmt(s);
    }

    current_return_type_ = saved_return_type;
}

void SemanticAnalyzer::analyze_if(anode stmt) {
    anode cond = ANODE_OPERAND(stmt, 0);
    anode then_clause = ANODE_OPERAND(stmt, 1);
    anode else_clause = ANODE_OPERAND(stmt, 2);

    if (cond) analyze_expr(cond);
    if (then_clause) analyze_stmt(then_clause);
    if (else_clause) analyze_stmt(else_clause);
}

void SemanticAnalyzer::analyze_while(anode stmt) {
    anode cond = ANODE_OPERAND(stmt, 0);
    anode body = ANODE_OPERAND(stmt, 1);

    if (cond) analyze_expr(cond);
    if (body) analyze_stmt(body);
}

void SemanticAnalyzer::analyze_for(anode stmt) {
    anode init = ANODE_OPERAND(stmt, 0);
    anode cond = ANODE_OPERAND(stmt, 1);
    anode incr = ANODE_OPERAND(stmt, 2);
    anode body = ANODE_OPERAND(stmt, 3);

    if (init) analyze_stmt(init);
    if (cond) analyze_expr(cond);
    if (incr) analyze_expr(incr);
    if (body) analyze_stmt(body);
}

void SemanticAnalyzer::analyze_return(anode stmt) {
    anode val = ANODE_OPERAND(stmt, 0);
    if (val) {
        const lightc::Type *t = analyze_expr(val);
        if (current_return_type_ && t &&
            !lightc::TypeContext::types_equal(t, current_return_type_)) {
            lightc::ConversionPlan plan =
                type_rules_.return_conversion(current_return_type_, t);
            if (plan.is_valid) {
                if (plan.needs_conversion)
                    insert_conversion(&ANODE_OPERAND(stmt, 0), plan.target);
            } else {
                error("incompatible return type: cannot convert %s to %s",
                      t->to_string().c_str(),
                      current_return_type_->to_string().c_str());
            }
        }
    }
}

// ── Declarations ───────────────────────────────────────────────────

void SemanticAnalyzer::analyze_decl(anode stmt) {
    anode chain = ANODE_OPERAND(stmt, 0);
    for (anode c = chain; c; c = ANODE_CHAIN(c)) {
        anode decl = ANODE_VALUE(c);
        if (!decl) continue;

        const lightc::Type *decl_type = get_type(decl);
        if (decl_type && !decl->type)
            decl->type = decl_type;

        // Analyze initializer if present
        if (anode_code(decl) == VAR_DECL || anode_code(decl) == PARM_DECL) {
            anode_decl *d = (anode_decl *)decl;
            if (d->initial) {
                const lightc::Type *init_type = analyze_expr(d->initial);
                if (decl_type && init_type &&
                    !lightc::TypeContext::types_equal(decl_type, init_type)) {
                    lightc::ConversionPlan plan =
                        type_rules_.assignment_conversion(decl_type, init_type);
                    if (plan.is_valid) {
                        if (plan.needs_conversion)
                            insert_conversion(&d->initial, plan.target);
                    } else {
                        error("incompatible types in initialization of '%s': "
                              "cannot convert %s to %s",
                              IDENTIFIER_POINTER(decl_name(decl)),
                              init_type->to_string().c_str(),
                              decl_type->to_string().c_str());
                    }
                }
            }
        }
    }
}

// ── Expressions ────────────────────────────────────────────────────

const lightc::Type *SemanticAnalyzer::analyze_expr(anode expr) {
    if (!expr) return nullptr;

    // Already analyzed — return cached type
    if (expr->type) {
        return expr->type;
    }

    switch (ANODE_CODE(expr)) {
    case INTEGER_CST: {
        int64_t val = (int64_t)((anode_int_cst*)expr)->int_cst;
        const lightc::Type *ty;
        if (val >= INT32_MIN && val <= INT32_MAX)
            ty = ctx_->int_ty;
        else if (val >= 0 && (uint64_t)val <= UINT32_MAX)
            ty = ctx_->uint_ty;
        else
            ty = ctx_->long_ty;
        set_type(expr, ty);
        return ty;
    }

    case REAL_CST: {
        anode_real_cst *rc = (anode_real_cst *)expr;
        const lightc::Type *ft = rc->is_double_ ? ctx_->double_ty : ctx_->float_ty;
        set_type(expr, ft);
        return ft;
    }

    case STRING_CST:
        // String literal → char*
        set_type(expr, ctx_->get_pointer_type(ctx_->char_ty));
        return expr->type;

    case VAR_DECL:
    case PARM_DECL: {
        const lightc::Type *t2 = get_type(expr);
        if (t2 && !expr->type) set_type(expr, t2);
        return t2;
    }

    case PLUS_EXPR:
    case MINUS_EXPR:
    case MULT_EXPR:
    case TRUNC_DIV_EXPR:
    case TRUNC_MOD_EXPR:
    case BIT_AND_EXPR:
    case BIT_XOR_EXPR:
    case BIT_IOR_EXPR:
    case LSHIFT_EXPR:
    case RSHIFT_EXPR:
        return analyze_binary(expr);

    case LT_EXPR:
    case LE_EXPR:
    case GT_EXPR:
    case GE_EXPR:
    case EQ_EXPR:
    case NE_EXPR:
        return analyze_comparison(expr);

    case TRUTH_ANDIF_EXPR:
    case TRUTH_ORIF_EXPR:
    case TRUTH_AND_EXPR:
    case TRUTH_OR_EXPR:
        return analyze_logical(expr);

    case MODIFY_EXPR:
        return analyze_assign(expr);

    case ADDR_EXPR:
        return analyze_addr(expr);

    case INDIRECT_REF:
        return analyze_indirect(expr);

    case POSTINCREMENT_EXPR:
    case POSTDECREMENT_EXPR:
    case PREINCREMENT_EXPR:
    case PREDECREMENT_EXPR:
        return analyze_postincdec(expr);

    case CONVERT_EXPR:
    case NOP_EXPR:
    case NON_LVALUE_EXPR: {
        const lightc::Type *inner = analyze_expr(ANODE_OPERAND(expr, 0));
        // Preserve explicitly set type (from insert_conversion)
        if (expr->type) return expr->type;
        return inner;
    }

    case CALL_EXPR:
        return analyze_call(expr);

    case COND_EXPR:
        return analyze_cond(expr);

    case SIZEOF_EXPR:
    case ALIGNOF_EXPR:
        set_type(expr, ctx_->size_t_ty);
        return ctx_->size_t_ty;

    case EXPR_STMT:
        if (ANODE_OPERAND(expr, 0))
            return analyze_expr(ANODE_OPERAND(expr, 0));
        return nullptr;

    case COMPOUND_STMT:
        analyze_compound(expr);
        return nullptr;

    case INIT_EXPR:
        return analyze_assign(expr);

    case NEGATE_EXPR:
    case BIT_NOT_EXPR: {
        const lightc::Type *inner = analyze_expr(ANODE_OPERAND(expr, 0));
        if (inner && inner->is_integer()) {
            const lightc::Type *promoted =
                arithmetic_conversion_input_type(ANODE_OPERAND(expr, 0), inner);
            if (!lightc::TypeContext::types_equal(inner, promoted))
                insert_conversion(&ANODE_OPERAND(expr, 0), promoted);
            set_type(expr, promoted);
            return promoted;
        }
        set_type(expr, inner);
        return inner;
    }

    case TRUTH_NOT_EXPR: {
        analyze_expr(ANODE_OPERAND(expr, 0));
        set_type(expr, ctx_->int_ty);
        return ctx_->int_ty;
    }

    case COMPOUND_EXPR: {
        analyze_expr(ANODE_OPERAND(expr, 0));
        const lightc::Type *rt = analyze_expr(ANODE_OPERAND(expr, 1));
        set_type(expr, rt);
        return rt;
    }

    case ARRAY_REF:
        return analyze_array_ref(expr);

    case MEM_REF:
        return analyze_mem_ref(expr);

    default: {
        char cls = anode_code_class(ANODE_CODE(expr));
        int len = anode_code_length(ANODE_CODE(expr));
        const lightc::Type *result = nullptr;
        for (int i = 0; i < len; i++) {
            anode op = ANODE_OPERAND(expr, i);
            if (op) {
                const lightc::Type *t = analyze_expr(op);
                if (!result && t) result = t;
            }
        }
        if (result) set_type(expr, result);
        return result;
    }
    }
}

const lightc::Type *SemanticAnalyzer::analyze_binary(anode expr) {
    anode lhs = ANODE_OPERAND(expr, 0);
    anode rhs = ANODE_OPERAND(expr, 1);

    const lightc::Type *lt = analyze_expr(lhs);
    const lightc::Type *rt = analyze_expr(rhs);

    if (!lt || !rt) return nullptr;

    // Treat struct/union as int for arithmetic (GCC extension used by csmith)
    if (lt->is_aggregate()) lt = ctx_->int_ty;
    if (rt->is_aggregate()) rt = ctx_->int_ty;

    // Pointer arithmetic: ptr + int or ptr - int
    if (lt->is_pointer() && rt->is_arithmetic()) {
        set_type(expr, lt);
        return lt;
    }
    if (rt->is_pointer() && lt->is_arithmetic() &&
        ANODE_CODE(expr) == PLUS_EXPR) {
        set_type(expr, rt);
        return rt;
    }
    // Pointer subtraction: ptr - ptr → ptrdiff_t (long)
    if (lt->is_pointer() && rt->is_pointer() &&
        ANODE_CODE(expr) == MINUS_EXPR) {
        set_type(expr, ctx_->long_ty);
        return ctx_->long_ty;
    }

    if (!check_arithmetic(expr, anode_code_name(ANODE_CODE(expr))))
        return nullptr;

    const lightc::Type *conv_lt = arithmetic_conversion_input_type(lhs, lt);
    const lightc::Type *conv_rt = arithmetic_conversion_input_type(rhs, rt);
    const lightc::Type *result =
        ctx_->usual_arithmetic_conversion(conv_lt, conv_rt);
    if (!result) {
        error("invalid operands to %s (%s and %s)",
              anode_code_name(ANODE_CODE(expr)),
              lt->to_string().c_str(), rt->to_string().c_str());
        return nullptr;
    }

    // Insert conversions for operands
    const lightc::Type *orig_lt = get_type(ANODE_OPERAND(expr, 0));
    const lightc::Type *orig_rt = get_type(ANODE_OPERAND(expr, 1));
    if (orig_lt && !lightc::TypeContext::types_equal(orig_lt, result))
        insert_conversion(&ANODE_OPERAND(expr, 0), result);
    if (orig_rt && !lightc::TypeContext::types_equal(orig_rt, result))
        insert_conversion(&ANODE_OPERAND(expr, 1), result);

    set_type(expr, result);
    return result;
}

const lightc::Type *SemanticAnalyzer::analyze_unary(anode expr) {
    anode op = ANODE_OPERAND(expr, 0);
    const lightc::Type *t = analyze_expr(op);
    if (!t) return nullptr;

    // Treat struct/union as int for unary arithmetic (GCC extension used by csmith)
    if (t->is_aggregate()) {
        insert_conversion(&ANODE_OPERAND(expr, 0), ctx_->int_ty);
        t = ctx_->int_ty;
    }

    if (!check_arithmetic(expr, anode_code_name(ANODE_CODE(expr))))
        return nullptr;

    const lightc::Type *promoted = arithmetic_conversion_input_type(op, t);
    if (!lightc::TypeContext::types_equal(t, promoted))
        insert_conversion(&ANODE_OPERAND(expr, 0), promoted);

    set_type(expr, promoted);
    return promoted;
}

const lightc::Type *SemanticAnalyzer::analyze_call(anode expr) {
    anode fn = ANODE_OPERAND(expr, 0);
    anode args = ANODE_OPERAND(expr, 1);

    const lightc::Type *fn_type = analyze_expr(fn);
    if (!fn_type) return nullptr;

    if (fn && ANODE_CODE(fn) == FUNCTION_DECL) {
        anode name_node = decl_name(fn);
        if (name_node && anode_code(name_node) == IDENTIFIER_NODE) {
            const char *name = IDENTIFIER_POINTER(name_node);
            const lightc::FunctionType *builtin_type =
                lightc::BuiltinRegistry::function_type_for_name(ctx_, name);
            if (builtin_type) {
                fn->type = builtin_type;
                fn_type = builtin_type;
            }
        }
    }

    // If fn is a variable, its type might be a function type
    if (fn_type->is_function()) {
        auto *fty = static_cast<const lightc::FunctionType *>(fn_type);

        // Check argument count
        int n_args = 0;
        for (anode a = args; a; a = ANODE_CHAIN(a)) n_args++;

        int n_params = fty->num_params();
        if (!fty->is_variadic() && n_args != n_params) {
            // Allow calling functions declared with unknown params (builtins)
            if (n_params > 0) {
                error("too %s arguments to function call "
                      "(expected %d, have %d)",
                      n_args < n_params ? "few" : "many", n_params, n_args);
            }
        }

        // Check argument types
        anode a = args;
        for (int i = 0; i < n_params && a; i++, a = ANODE_CHAIN(a)) {
            anode arg = ANODE_VALUE(a);
            const lightc::Type *at = analyze_expr(arg);
            const lightc::Type *pt = fty->param_types()[i];

            if (at && pt && !lightc::TypeContext::types_equal(at, pt)) {
                lightc::ConversionPlan plan =
                    type_rules_.argument_conversion(pt, at);
                if (plan.is_valid) {
                    if (plan.needs_conversion)
                        insert_conversion(&ANODE_VALUE(a), plan.target);
                } else {
                    error("incompatible type for argument %d of function call "
                          "(expected %s, have %s)",
                          i + 1, pt->to_string().c_str(),
                          at->to_string().c_str());
                }
            }
        }
        if (fty->is_variadic())
            apply_default_argument_promotions(a);

        set_type(expr, fty->return_type());
        return fty->return_type();
    }

    // If fn_type is a pointer to function, dereference it
    if (fn_type->is_pointer()) {
        auto *pt = static_cast<const lightc::PointerType *>(fn_type);
        if (pt->pointee()->is_function()) {
            auto *fty = static_cast<const lightc::FunctionType *>(pt->pointee());

            int n_args = 0;
            for (anode a = args; a; a = ANODE_CHAIN(a)) n_args++;

            int n_params = fty->num_params();
            if (!fty->is_variadic() && n_args != n_params) {
                // Allow calling functions declared with unknown params (builtins)
                if (n_params > 0) {
                    error("too %s arguments to function call "
                          "(expected %d, have %d)",
                          n_args < n_params ? "few" : "many", n_params, n_args);
                }
            }

            anode a = args;
            for (int i = 0; i < n_params && a; i++, a = ANODE_CHAIN(a)) {
                anode arg = ANODE_VALUE(a);
                const lightc::Type *at = analyze_expr(arg);
                const lightc::Type *pt2 = fty->param_types()[i];

                if (at && pt2 && !lightc::TypeContext::types_equal(at, pt2)) {
                    lightc::ConversionPlan plan =
                        type_rules_.argument_conversion(pt2, at);
                    if (plan.is_valid) {
                        if (plan.needs_conversion)
                            insert_conversion(&ANODE_VALUE(a), plan.target);
                    } else {
                        error("incompatible type for argument %d", i + 1);
                    }
                }
            }
            if (fty->is_variadic())
                apply_default_argument_promotions(a);

            set_type(expr, fty->return_type());
            return fty->return_type();
        }
    }

    error("called object is not a function or function pointer");
    return nullptr;
}

const lightc::Type *SemanticAnalyzer::analyze_assign(anode expr) {
    anode lhs = ANODE_OPERAND(expr, 0);
    anode rhs = ANODE_OPERAND(expr, 1);

    const lightc::Type *lt = analyze_expr(lhs);
    const lightc::Type *rt = analyze_expr(rhs);

    if (!lt) return rt;
    if (!rt) return lt;

    if (!lightc::TypeContext::types_equal(lt, rt)) {
        lightc::ConversionPlan plan = type_rules_.assignment_conversion(lt, rt);
        if (plan.is_valid) {
            if (plan.needs_conversion)
                insert_conversion(&ANODE_OPERAND(expr, 1), plan.target);
        } else {
            error("incompatible types in assignment "
                  "(cannot convert %s to %s)",
                  rt->to_string().c_str(), lt->to_string().c_str());
        }
    }

    set_type(expr, lt);
    return lt;
}

const lightc::Type *SemanticAnalyzer::analyze_comparison(anode expr) {
    anode lhs = ANODE_OPERAND(expr, 0);
    anode rhs = ANODE_OPERAND(expr, 1);

    const lightc::Type *lt = analyze_expr(lhs);
    const lightc::Type *rt = analyze_expr(rhs);

    if (!lt || !rt) return nullptr;

    // Treat struct/union as int for comparison (GCC extension used by csmith)
    if (lt->is_aggregate()) { insert_conversion(&ANODE_OPERAND(expr, 0), ctx_->int_ty); lt = ctx_->int_ty; }
    if (rt->is_aggregate()) { insert_conversion(&ANODE_OPERAND(expr, 1), ctx_->int_ty); rt = ctx_->int_ty; }

    // Pointer comparisons are valid
    if (lt->is_pointer() && rt->is_pointer()) {
        set_type(expr, ctx_->int_ty);
        return ctx_->int_ty;
    }

    // Arithmetic comparisons
    if (lt->is_arithmetic() && rt->is_arithmetic()) {
        const lightc::Type *conv_lt = arithmetic_conversion_input_type(lhs, lt);
        const lightc::Type *conv_rt = arithmetic_conversion_input_type(rhs, rt);
        const lightc::Type *common =
            ctx_->usual_arithmetic_conversion(conv_lt, conv_rt);
        if (!lightc::TypeContext::types_equal(lt, common))
            insert_conversion(&ANODE_OPERAND(expr, 0), common);
        if (!lightc::TypeContext::types_equal(rt, common))
            insert_conversion(&ANODE_OPERAND(expr, 1), common);
    }

    // In C, comparison result is always int
    set_type(expr, ctx_->int_ty);
    return ctx_->int_ty;
}

const lightc::Type *SemanticAnalyzer::analyze_logical(anode expr) {
    anode lhs = ANODE_OPERAND(expr, 0);
    anode rhs = ANODE_OPERAND(expr, 1);

    if (lhs) analyze_expr(lhs);
    if (rhs) analyze_expr(rhs);

    // Logical operators return int in C
    set_type(expr, ctx_->int_ty);
    return ctx_->int_ty;
}

const lightc::Type *SemanticAnalyzer::analyze_cond(anode expr) {
    anode cond = ANODE_OPERAND(expr, 0);
    anode then_e = ANODE_OPERAND(expr, 1);
    anode else_e = ANODE_OPERAND(expr, 2);

    if (cond) analyze_expr(cond);
    const lightc::Type *tt = then_e ? analyze_expr(then_e) : nullptr;
    const lightc::Type *et = else_e ? analyze_expr(else_e) : nullptr;

    if (tt && et) {
        if (lightc::TypeContext::types_equal(tt, et)) {
            set_type(expr, tt);
            return tt;
        }
        if (tt->is_arithmetic() && et->is_arithmetic()) {
            const lightc::Type *conv_tt = arithmetic_conversion_input_type(then_e, tt);
            const lightc::Type *conv_et = arithmetic_conversion_input_type(else_e, et);
            const lightc::Type *common =
                ctx_->usual_arithmetic_conversion(conv_tt, conv_et);
            if (!lightc::TypeContext::types_equal(tt, common))
                insert_conversion(&ANODE_OPERAND(expr, 1), common);
            if (!lightc::TypeContext::types_equal(et, common))
                insert_conversion(&ANODE_OPERAND(expr, 2), common);
            set_type(expr, common);
            return common;
        }
    }
    return tt ? tt : et;
}

const lightc::Type *SemanticAnalyzer::analyze_addr(anode expr) {
    anode op = ANODE_OPERAND(expr, 0);
    const lightc::Type *t = analyze_expr(op);
    if (!t) return nullptr;

    const lightc::Type *pt = ctx_->get_pointer_type(t);
    set_type(expr, pt);
    return pt;
}

const lightc::Type *SemanticAnalyzer::analyze_indirect(anode expr) {
    anode op = ANODE_OPERAND(expr, 0);
    const lightc::Type *t = analyze_expr(op);
    if (!t) return nullptr;

    if (t->is_pointer()) {
        auto *pt = static_cast<const lightc::PointerType *>(t);
        set_type(expr, pt->pointee());
        return pt->pointee();
    }

    error("dereference of non-pointer type (%s)",
          t->to_string().c_str());
    return nullptr;
}

const lightc::Type *SemanticAnalyzer::analyze_postincdec(anode expr) {
    anode op = ANODE_OPERAND(expr, 0);
    const lightc::Type *t = analyze_expr(op);
    if (!t) return nullptr;

    if (!t->is_scalar() && !t->is_aggregate()) {
        error("invalid type argument for %s (%s)",
              anode_code_name(ANODE_CODE(expr)),
              t->to_string().c_str());
        return nullptr;
    }

    // Treat struct/union as int for inc/dec (GCC extension used by csmith)
    if (t->is_aggregate()) {
        set_type(expr, ctx_->int_ty);
        return ctx_->int_ty;
    }

    set_type(expr, t);
    return t;
}

const lightc::Type *SemanticAnalyzer::analyze_array_ref(anode expr) {
    anode array = ANODE_OPERAND(expr, 0);
    anode index = ANODE_OPERAND(expr, 1);

    const lightc::Type *at = analyze_expr(array);
    const lightc::Type *it = analyze_expr(index);

    if (at && at->is_array()) {
        auto *arr = static_cast<const lightc::ArrayType *>(at);
        set_type(expr, arr->element());
        return arr->element();
    }
    if (at && at->is_pointer()) {
        auto *pt = static_cast<const lightc::PointerType *>(at);
        set_type(expr, pt->pointee());
        return pt->pointee();
    }

    error("subscripted value is not an array or pointer");
    return nullptr;
}

const lightc::Type *SemanticAnalyzer::analyze_mem_ref(anode expr) {
    // MEM_REF[ptr, offset]
    anode base = ANODE_OPERAND(expr, 0);
    const lightc::Type *bt = analyze_expr(base);
    if (!bt) return nullptr;

    if (bt->is_pointer()) {
        auto *pt = static_cast<const lightc::PointerType *>(bt);
        set_type(expr, pt->pointee());
        return pt->pointee();
    }
    return nullptr;
}

// ── Helpers ────────────────────────────────────────────────────────

const lightc::Type *SemanticAnalyzer::get_type(anode node) const {
    if (!node) return nullptr;
    if (node->type) return node->type;

    // Infer types for constants
    switch (ANODE_CODE(node)) {
    case INTEGER_CST:
        return ctx_->int_ty;
    case REAL_CST: {
        anode_real_cst *rc = (anode_real_cst *)node;
        return rc->is_double_ ? ctx_->double_ty : ctx_->float_ty;
    }
    case STRING_CST:
        return ctx_->get_pointer_type(ctx_->char_ty);
    default:
        break;
    }
    return nullptr;
}

const lightc::FieldDecl *SemanticAnalyzer::field_decl_for_member(anode expr) const {
    if (!expr) return nullptr;

    while (expr) {
        int wrapper_code = ANODE_CODE(expr);
        if (wrapper_code == NON_LVALUE_EXPR) {
            expr = ANODE_OPERAND(expr, 0);
        } else if (wrapper_code == COMPOUND_EXPR) {
            expr = ANODE_OPERAND(expr, 1);
        } else {
            break;
        }
    }
    if (!expr) return nullptr;

    int code = ANODE_CODE(expr);
    if (code != COMPONENT_REF && code != ARROW_EXPR) return nullptr;

    anode base = ANODE_OPERAND(expr, 0);
    anode field = ANODE_OPERAND(expr, 1);
    if (!field || ANODE_CODE(field) != IDENTIFIER_NODE) return nullptr;

    const lightc::Type *base_ty = get_type(base);
    if (!base_ty) return nullptr;
    if (code == ARROW_EXPR) {
        if (!base_ty->is_pointer()) return nullptr;
        auto *pt = static_cast<const lightc::PointerType*>(base_ty);
        base_ty = pt->pointee();
    }
    if (!base_ty || !base_ty->is_aggregate()) return nullptr;

    auto *st = static_cast<const lightc::StructType*>(base_ty);
    return st->find_field(IDENTIFIER_POINTER(field));
}

void SemanticAnalyzer::apply_default_argument_promotions(anode args) {
    for (anode a = args; a; a = ANODE_CHAIN(a)) {
        anode arg = ANODE_VALUE(a);
        const lightc::Type *arg_type = analyze_expr(arg);
        lightc::ConversionPlan plan =
            type_rules_.default_argument_promotion(arg_type);
        if (plan.is_valid && plan.needs_conversion)
            insert_conversion(&ANODE_VALUE(a), plan.target);
    }
}

bool SemanticAnalyzer::narrow_unsigned_bitfield_promotes_to_int(anode expr) const {
    const lightc::FieldDecl *fd = field_decl_for_member(expr);
    if (!fd || fd->bit_width <= 0 || fd->bit_width >= 32) return false;
    if (!fd->type || !fd->type->is_integer()) return false;
    auto *it = static_cast<const lightc::IntegerType*>(fd->type);
    return it->is_unsigned();
}

const lightc::Type *SemanticAnalyzer::arithmetic_conversion_input_type(
    anode expr, const lightc::Type *t) const {
    if (!t) return nullptr;
    if (narrow_unsigned_bitfield_promotes_to_int(expr))
        return ctx_->int_ty;
    return ctx_->integer_promotion(t);
}

void SemanticAnalyzer::set_type(anode node, const lightc::Type *t) {
    if (node) node->type = t;
}

void SemanticAnalyzer::insert_conversion(anode *slot,
                                          const lightc::Type *target) {
    anode expr = *slot;
    if (!expr) return;

    const lightc::Type *src = get_type(expr);
    if (!src) return;
    if (lightc::TypeContext::types_equal(src, target)) return;



    // Create a CONVERT_EXPR wrapping the original expression
    anode conv = build1(CONVERT_EXPR, target, expr);
    *slot = conv;
}

bool SemanticAnalyzer::check_arithmetic(anode expr, const char *op) {
    anode lhs = ANODE_OPERAND(expr, 0);
    anode rhs = ANODE_OPERAND(expr, 1);

    const lightc::Type *lt = get_type(lhs);
    const lightc::Type *rt = get_type(rhs);

    if (lt && !lt->is_arithmetic() && !lt->is_pointer() && !lt->is_aggregate()) {
        error("invalid type (%s) for %s", lt->to_string().c_str(), op);
        return false;
    }
    if (rt && !rt->is_arithmetic() && !rt->is_pointer() && !rt->is_aggregate()) {
        error("invalid type (%s) for %s", rt->to_string().c_str(), op);
        return false;
    }
    return true;
}

void SemanticAnalyzer::error(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%s: error: ", progname);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    error_count_++;
}

void SemanticAnalyzer::warn(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%s: warning: ", progname);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

// ── Entry point ────────────────────────────────────────────────────

void semantic_analyze(anode ast, lightc::TypeContext *ctx) {
    SemanticAnalyzer sema(ctx);
    sema.analyze(ast);
    if (sema.error_count() > 0) {
        fprintf(stderr, "%s: %d semantic error(s)\n",
                progname, sema.error_count());
    }
}
