// Semantic analysis unit tests
// Build: g++ -std=c++0x -I.. test/test_semantic.cc semantic.o types.o anode.o decl.o -o test_semantic
// Run:   ./test_semantic

#include "semantic.h"
#include "anode.h"
#include "symbol_table.h"
#include <cstdio>
#include <cassert>
#include <cstring>

// Globals defined in parse.y — provide stubs for unit tests
anode global_space;
anode top_ast_node;

// Initialize symbol table at file scope (before global test constructors)
static SymbolTable _test_symbol_table;
static bool _init_st = []() {
    g_symbol_table = &_test_symbol_table;
    g_symbol_table->push_scope();
    return true;
}();

// Stubs
void c_parse_init(void) {}

static int tests_run = 0;
static int tests_passed = 0;

#define TEST(name) \
    static void test_##name(); \
    struct Register_##name { \
        Register_##name() { test_##name(); } \
    } register_##name; \
    static void test_##name()

#define ASSERT(expr) do { \
    tests_run++; \
    if (!(expr)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
    } else { \
        tests_passed++; \
    } \
} while(0)

#define ASSERT_EQ(a, b) ASSERT((a) == (b))
#define ASSERT_NE(a, b) ASSERT((a) != (b))
#define ASSERT_TRUE(expr) ASSERT(expr)
#define ASSERT_FALSE(expr) ASSERT(!(expr))
#define ASSERT_STREQ(a, b) ASSERT(strcmp((a), (b)) == 0)

using namespace lightc;

static TypeContext ctx;

// Helper: create an int variable declaration
static anode make_int_var(const char *name) {
    anode_decl *d = new anode_decl();
    d->name = new anode_identifier(name);
    d->code = VAR_DECL;
    d->type = ctx.int_ty;
    return d;
}

// Helper: create a char variable declaration
static anode make_char_var(const char *name) {
    anode_decl *d = new anode_decl();
    d->name = new anode_identifier(name);
    d->code = VAR_DECL;
    d->type = ctx.char_ty;
    return d;
}

// Helper: create a float variable declaration
static anode make_float_var(const char *name) {
    anode_decl *d = new anode_decl();
    d->name = new anode_identifier(name);
    d->code = VAR_DECL;
    d->type = ctx.float_ty;
    return d;
}

// Helper: create a pointer variable declaration
static anode make_ptr_var(const char *name, const Type *pointee) {
    anode_decl *d = new anode_decl();
    d->name = new anode_identifier(name);
    d->code = VAR_DECL;
    d->type = ctx.get_pointer_type(pointee);
    return d;
}

// Helper: create an integer constant
static anode make_int_cst(int val) {
    return new anode_int_cst(val);
}

// Helper: create a string constant
static anode make_str_cst(const char *s) {
    return new anode_string_cst(const_cast<char *>(s));
}

// Helper: create a binary expression
static anode make_binary(int code, anode lhs, anode rhs) {
    return build_stmt(code, lhs, rhs);
}

// Helper: create a comparison expression
static anode make_cmp(int code, anode lhs, anode rhs) {
    return build_stmt(code, lhs, rhs);
}

// ── Integer constant type inference ────────────────────────────────

TEST(integer_cst_inference) {
    anode cst = make_int_cst(42);
    ASSERT_EQ(cst->type, nullptr); // not yet analyzed

    SemanticAnalyzer sema(&ctx);
    sema.analyze(cst);

    ASSERT_NE(cst->type, nullptr);
    ASSERT_TRUE(cst->type->is_integer());
    ASSERT_EQ(cst->type, ctx.int_ty);
}

TEST(integer_cst_zero) {
    anode cst = make_int_cst(0);
    SemanticAnalyzer sema(&ctx);
    sema.analyze(cst);

    ASSERT_EQ(cst->type, ctx.int_ty);
}

// ── String constant type inference ─────────────────────────────────

TEST(string_cst_inference) {
    anode str = make_str_cst("hello");
    ASSERT_EQ(str->type, nullptr);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(str);

    ASSERT_NE(str->type, nullptr);
    ASSERT_TRUE(str->type->is_pointer());
    auto *pt = static_cast<const PointerType*>(str->type);
    ASSERT_EQ(pt->pointee(), ctx.char_ty);
}

// ── Variable type propagation ──────────────────────────────────────

TEST(var_type_propagation) {
    anode var = make_int_var("x");
    ASSERT_EQ(var->type, ctx.int_ty);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(var);

    // Type should still be int
    ASSERT_EQ(var->type, ctx.int_ty);
}

TEST(char_var_type) {
    anode var = make_char_var("c");
    SemanticAnalyzer sema(&ctx);
    sema.analyze(var);
    ASSERT_EQ(var->type, ctx.char_ty);
}

TEST(ptr_var_type) {
    anode var = make_ptr_var("p", ctx.int_ty);
    SemanticAnalyzer sema(&ctx);
    sema.analyze(var);
    ASSERT_TRUE(var->type->is_pointer());
    auto *pt = static_cast<const PointerType*>(var->type);
    ASSERT_EQ(pt->pointee(), ctx.int_ty);
}

// ── Binary arithmetic type inference ───────────────────────────────

TEST(binary_plus_ints) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode sum = make_binary(PLUS_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(sum);

    ASSERT_NE(sum->type, nullptr);
    ASSERT_EQ(sum->type, ctx.int_ty);
}

TEST(binary_minus_ints) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode diff = make_binary(MINUS_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(diff);

    ASSERT_EQ(diff->type, ctx.int_ty);
}

TEST(binary_mult_ints) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode prod = make_binary(MULT_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(prod);

    ASSERT_EQ(prod->type, ctx.int_ty);
}

TEST(binary_div_ints) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode quot = make_binary(TRUNC_DIV_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(quot);

    ASSERT_EQ(quot->type, ctx.int_ty);
}

TEST(binary_mod_ints) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode rem = make_binary(TRUNC_MOD_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(rem);

    ASSERT_EQ(rem->type, ctx.int_ty);
}

// ── Mixed type binary operations (usual arithmetic conversion) ─────

TEST(binary_int_plus_char) {
    anode a = make_int_var("a");
    anode b = make_char_var("b");
    anode sum = make_binary(PLUS_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(sum);

    // Result should be int (char promoted to int)
    ASSERT_EQ(sum->type, ctx.int_ty);
    // The char operand should have a conversion inserted
    ASSERT_EQ(ANODE_CODE(ANODE_OPERAND(sum, 1)), CONVERT_EXPR);
}

TEST(binary_char_plus_char) {
    anode a = make_char_var("a");
    anode b = make_char_var("b");
    anode sum = make_binary(PLUS_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(sum);

    // Both chars promoted to int, result is int
    ASSERT_EQ(sum->type, ctx.int_ty);
}

// ── Comparison type inference ──────────────────────────────────────

TEST(comparison_lt) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode cmp = make_cmp(LT_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(cmp);

    // Comparisons always return int in C
    ASSERT_EQ(cmp->type, ctx.int_ty);
}

TEST(comparison_eq) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode cmp = make_cmp(EQ_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(cmp);

    ASSERT_EQ(cmp->type, ctx.int_ty);
}

TEST(comparison_ne) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode cmp = make_cmp(NE_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(cmp);

    ASSERT_EQ(cmp->type, ctx.int_ty);
}

TEST(comparison_gt) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode cmp = make_cmp(GT_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(cmp);

    ASSERT_EQ(cmp->type, ctx.int_ty);
}

// ── Pointer arithmetic ─────────────────────────────────────────────

TEST(pointer_plus_int) {
    anode p = make_ptr_var("p", ctx.int_ty);
    anode i = make_int_var("i");
    anode sum = make_binary(PLUS_EXPR, p, i);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(sum);

    // pointer + int → pointer
    ASSERT_TRUE(sum->type->is_pointer());
}

TEST(pointer_minus_int) {
    anode p = make_ptr_var("p", ctx.char_ty);
    anode i = make_int_var("i");
    anode diff = make_binary(MINUS_EXPR, p, i);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(diff);

    ASSERT_TRUE(diff->type->is_pointer());
}

TEST(pointer_minus_pointer) {
    anode p = make_ptr_var("p", ctx.int_ty);
    anode q = make_ptr_var("q", ctx.int_ty);
    anode diff = make_binary(MINUS_EXPR, p, q);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(diff);

    // pointer - pointer → long (ptrdiff_t)
    ASSERT_EQ(diff->type, ctx.long_ty);
}

// ── Assignment type checking ───────────────────────────────────────

TEST(assign_same_type) {
    anode lhs = make_int_var("x");
    anode rhs = make_int_var("y");
    anode assign = build_stmt(MODIFY_EXPR, lhs, rhs);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(assign);

    ASSERT_EQ(assign->type, ctx.int_ty);
    ASSERT_EQ(sema.error_count(), 0);
}

TEST(assign_int_to_char_inserts_conversion) {
    anode lhs = make_char_var("c");
    anode rhs = make_int_var("i");
    anode assign = build_stmt(MODIFY_EXPR, lhs, rhs);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(assign);

    // Should insert a conversion for the RHS
    ASSERT_EQ(assign->type, ctx.char_ty);
    ASSERT_EQ(ANODE_CODE(ANODE_OPERAND(assign, 1)), CONVERT_EXPR);
    ASSERT_EQ(sema.error_count(), 0);
}

TEST(assign_char_to_int_inserts_conversion) {
    anode lhs = make_int_var("i");
    anode rhs = make_char_var("c");
    anode assign = build_stmt(MODIFY_EXPR, lhs, rhs);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(assign);

    ASSERT_EQ(assign->type, ctx.int_ty);
    ASSERT_EQ(ANODE_CODE(ANODE_OPERAND(assign, 1)), CONVERT_EXPR);
    ASSERT_EQ(sema.error_count(), 0);
}

TEST(assign_constant_to_var) {
    anode lhs = make_int_var("x");
    anode rhs = make_int_cst(42);
    anode assign = build_stmt(MODIFY_EXPR, lhs, rhs);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(assign);

    ASSERT_EQ(assign->type, ctx.int_ty);
    ASSERT_EQ(sema.error_count(), 0);
}

// ── ADDR and DEREF ─────────────────────────────────────────────────

TEST(addr_expr) {
    anode var = make_int_var("x");
    anode addr = build_stmt(ADDR_EXPR, var);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(addr);

    ASSERT_TRUE(addr->type->is_pointer());
    auto *pt = static_cast<const PointerType*>(addr->type);
    ASSERT_EQ(pt->pointee(), ctx.int_ty);
}

TEST(indirect_ref) {
    anode p = make_ptr_var("p", ctx.int_ty);
    anode deref = build_stmt(INDIRECT_REF, p);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(deref);

    ASSERT_EQ(deref->type, ctx.int_ty);
}

TEST(indirect_ref_non_pointer_error) {
    anode x = make_int_var("x");
    anode deref = build_stmt(INDIRECT_REF, x);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(deref);

    ASSERT_TRUE(sema.error_count() > 0);
}

// ── Post-increment/decrement ───────────────────────────────────────

TEST(postincrement) {
    anode var = make_int_var("x");
    anode one = make_int_cst(1);
    anode post = build_stmt(POSTINCREMENT_EXPR, var, one);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(post);

    ASSERT_EQ(post->type, ctx.int_ty);
}

TEST(postdecrement) {
    anode var = make_int_var("x");
    anode one = make_int_cst(1);
    anode post = build_stmt(POSTDECREMENT_EXPR, var, one);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(post);

    ASSERT_EQ(post->type, ctx.int_ty);
}

TEST(preincrement) {
    anode var = make_int_var("x");
    anode one = make_int_cst(1);
    anode pre = build_stmt(PREINCREMENT_EXPR, var, one);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(pre);

    ASSERT_EQ(pre->type, ctx.int_ty);
}

// ── Bitwise operations ─────────────────────────────────────────────

TEST(bit_and) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode expr = make_binary(BIT_AND_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(expr);

    ASSERT_EQ(expr->type, ctx.int_ty);
}

TEST(bit_or) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode expr = make_binary(BIT_IOR_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(expr);

    ASSERT_EQ(expr->type, ctx.int_ty);
}

TEST(bit_xor) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode expr = make_binary(BIT_XOR_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(expr);

    ASSERT_EQ(expr->type, ctx.int_ty);
}

// ── Logical operations ─────────────────────────────────────────────

TEST(logical_and) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode expr = make_binary(TRUTH_ANDIF_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(expr);

    ASSERT_EQ(expr->type, ctx.int_ty);
}

TEST(logical_or) {
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode expr = make_binary(TRUTH_ORIF_EXPR, a, b);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(expr);

    ASSERT_EQ(expr->type, ctx.int_ty);
}

TEST(cond_expr_converts_arithmetic_branches) {
    anode cond = make_int_var("cond");
    anode then_e = make_char_var("c");
    anode else_e = make_int_var("i");
    anode expr = build_stmt(COND_EXPR, cond, then_e, else_e);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(expr);

    ASSERT_EQ(expr->type, ctx.int_ty);
    ASSERT_EQ(ANODE_CODE(ANODE_OPERAND(expr, 1)), CONVERT_EXPR);
    ASSERT_EQ(ANODE_OPERAND(expr, 1)->type, ctx.int_ty);
    ASSERT_EQ(ANODE_OPERAND(ANODE_OPERAND(expr, 1), 0), then_e);
    ASSERT_EQ(ANODE_OPERAND(expr, 2), else_e);
    ASSERT_EQ(sema.error_count(), 0);
}

TEST(variadic_call_promotes_tail_arguments) {
    std::vector<const Type *> params = {ctx.int_ty};
    anode_decl *fn = new anode_decl();
    fn->name = new anode_identifier("f");
    fn->code = FUNCTION_DECL;
    fn->type = ctx.get_function_type(ctx.int_ty, params, true);

    anode fixed = make_int_var("fixed");
    anode narrow = make_char_var("narrow");
    anode flt = make_float_var("flt");
    anode args = build_list(NULL, fixed);
    args = chain_cat(args, build_list(NULL, narrow));
    args = chain_cat(args, build_list(NULL, flt));
    anode call = build_stmt(CALL_EXPR, fn, args);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(call);

    anode second = ANODE_VALUE(ANODE_CHAIN(args));
    anode third = ANODE_VALUE(ANODE_CHAIN(ANODE_CHAIN(args)));
    ASSERT_EQ(ANODE_CODE(second), CONVERT_EXPR);
    ASSERT_EQ(second->type, ctx.int_ty);
    ASSERT_EQ(ANODE_OPERAND(second, 0), narrow);
    ASSERT_EQ(ANODE_CODE(third), CONVERT_EXPR);
    ASSERT_EQ(third->type, ctx.double_ty);
    ASSERT_EQ(ANODE_OPERAND(third, 0), flt);
    ASSERT_EQ(call->type, ctx.int_ty);
    ASSERT_EQ(sema.error_count(), 0);
}

TEST(no_prototype_call_promotes_arguments) {
    std::vector<const Type *> params;
    anode_decl *fn = new anode_decl();
    fn->name = new anode_identifier("g");
    fn->code = FUNCTION_DECL;
    fn->type = ctx.get_function_type(ctx.int_ty, params, true);

    anode narrow = make_char_var("narrow");
    anode args = build_list(NULL, narrow);
    anode call = build_stmt(CALL_EXPR, fn, args);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(call);

    anode first = ANODE_VALUE(args);
    ASSERT_EQ(ANODE_CODE(first), CONVERT_EXPR);
    ASSERT_EQ(first->type, ctx.int_ty);
    ASSERT_EQ(ANODE_OPERAND(first, 0), narrow);
    ASSERT_EQ(call->type, ctx.int_ty);
    ASSERT_EQ(sema.error_count(), 0);
}

TEST(empty_param_function_call_analyzes_double_argument) {
    std::vector<const Type *> params;
    anode_decl *fn = new anode_decl();
    fn->name = new anode_identifier("h");
    fn->code = FUNCTION_DECL;
    fn->type = ctx.get_function_type(ctx.int_ty, params, false);

    anode dbl = new anode_real_cst(1.5, true);
    anode args = build_list(NULL, dbl);
    anode call = build_stmt(CALL_EXPR, fn, args);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(call);

    ASSERT_EQ(ANODE_VALUE(args), dbl);
    ASSERT_EQ(dbl->type, ctx.double_ty);
    ASSERT_EQ(call->type, ctx.int_ty);
    ASSERT_EQ(sema.error_count(), 0);
}

TEST(csmith_safe_helper_uses_typed_builtin_signature) {
    std::vector<const Type *> params;
    anode_decl *fn = new anode_decl();
    fn->name = new anode_identifier("safe_add_func_uint16_t_u_u");
    fn->code = FUNCTION_DECL;
    fn->type = ctx.get_function_type(ctx.int_ty, params, true);

    anode lhs = make_int_var("lhs");
    anode rhs = make_char_var("rhs");
    anode args = build_list(NULL, lhs);
    args = chain_cat(args, build_list(NULL, rhs));
    anode call = build_stmt(CALL_EXPR, fn, args);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(call);

    anode first = ANODE_VALUE(args);
    anode second = ANODE_VALUE(ANODE_CHAIN(args));
    ASSERT_EQ(call->type, ctx.ushort_ty);
    ASSERT_EQ(ANODE_CODE(first), CONVERT_EXPR);
    ASSERT_EQ(first->type, ctx.ushort_ty);
    ASSERT_EQ(ANODE_OPERAND(first, 0), lhs);
    ASSERT_EQ(ANODE_CODE(second), CONVERT_EXPR);
    ASSERT_EQ(second->type, ctx.ushort_ty);
    ASSERT_EQ(ANODE_OPERAND(second, 0), rhs);
    ASSERT_EQ(sema.error_count(), 0);
}

TEST(fixed_builtin_uses_registry_signature) {
    std::vector<const Type *> params;
    anode_decl *fn = new anode_decl();
    fn->name = new anode_identifier("__builtin_bswap16");
    fn->code = FUNCTION_DECL;
    fn->type = ctx.get_function_type(ctx.ushort_ty, params, true);

    anode value = make_int_var("value");
    anode args = build_list(NULL, value);
    anode call = build_stmt(CALL_EXPR, fn, args);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(call);

    anode first = ANODE_VALUE(args);
    ASSERT_EQ(call->type, ctx.ushort_ty);
    ASSERT_EQ(ANODE_CODE(first), CONVERT_EXPR);
    ASSERT_EQ(first->type, ctx.ushort_ty);
    ASSERT_EQ(ANODE_OPERAND(first, 0), value);
    ASSERT_EQ(sema.error_count(), 0);
}

// ── CONVERT_EXPR passthrough ───────────────────────────────────────

TEST(convert_passthrough) {
    anode inner = make_int_var("x");
    anode conv = build1(CONVERT_EXPR, NULL, inner);
    conv->type = ctx.long_ty;

    SemanticAnalyzer sema(&ctx);
    sema.analyze(conv);

    ASSERT_EQ(conv->type, ctx.long_ty);
}

// ── Nested expressions ─────────────────────────────────────────────

TEST(nested_arithmetic) {
    // (a + b) * c
    anode a = make_int_var("a");
    anode b = make_int_var("b");
    anode c = make_int_var("c");
    anode sum = make_binary(PLUS_EXPR, a, b);
    anode prod = make_binary(MULT_EXPR, sum, c);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(prod);

    ASSERT_EQ(prod->type, ctx.int_ty);
    ASSERT_EQ(sum->type, ctx.int_ty);
}

TEST(nested_mixed) {
    // (int + char) * char → int
    anode a = make_int_var("a");
    anode b = make_char_var("b");
    anode c = make_char_var("c");
    anode sum = make_binary(PLUS_EXPR, a, b);
    anode prod = make_binary(MULT_EXPR, sum, c);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(prod);

    ASSERT_EQ(prod->type, ctx.int_ty);
}

// ── Null/empty handling ────────────────────────────────────────────

TEST(analyze_null) {
    SemanticAnalyzer sema(&ctx);
    sema.analyze(NULL);
    ASSERT_EQ(sema.error_count(), 0);
}

TEST(analyze_expr_null) {
    SemanticAnalyzer sema(&ctx);
    sema.analyze(NULL);
    ASSERT_EQ(sema.error_count(), 0);
}

// ── Statement analysis ─────────────────────────────────────────────

TEST(if_stmt) {
    anode cond = make_cmp(LT_EXPR, make_int_var("a"), make_int_var("b"));
    anode body = build_stmt(MODIFY_EXPR, make_int_var("x"), make_int_cst(0));
    anode if_stmt = build_stmt(IF_STMT, cond, body, NULL);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(if_stmt);

    ASSERT_EQ(cond->type, ctx.int_ty);
    ASSERT_EQ(sema.error_count(), 0);
}

TEST(while_stmt) {
    anode cond = make_cmp(GT_EXPR, make_int_var("a"), make_int_cst(0));
    anode body = build_stmt(POSTINCREMENT_EXPR, make_int_var("a"), make_int_cst(1));
    anode while_stmt = build_stmt(WHILE_STMT, cond, body);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(while_stmt);

    ASSERT_EQ(cond->type, ctx.int_ty);
    ASSERT_EQ(sema.error_count(), 0);
}

TEST(return_stmt) {
    anode val = make_int_var("x");
    anode ret = build_stmt(RETURN_EXPR, val);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(ret);

    ASSERT_EQ(val->type, ctx.int_ty);
}

TEST(return_stmt_converts_to_function_return_type) {
    anode val = make_int_var("x");
    anode ret = build_stmt(RETURN_EXPR, val);
    anode body = build_stmt(COMPOUND_STMT, ret);
    ((anode_expr *)body)->func_ret_type_ = ctx.long_ty;

    SemanticAnalyzer sema(&ctx);
    sema.analyze(body);

    anode converted = ANODE_OPERAND(ret, 0);
    ASSERT_EQ(ANODE_CODE(converted), CONVERT_EXPR);
    ASSERT_EQ(converted->type, ctx.long_ty);
    ASSERT_EQ(ANODE_OPERAND(converted, 0), val);
    ASSERT_EQ(sema.error_count(), 0);
}

TEST(return_null) {
    anode ret = build_stmt(RETURN_EXPR, NULL);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(ret);

    ASSERT_EQ(sema.error_count(), 0);
}

// ── Expression statement ───────────────────────────────────────────

TEST(expr_stmt) {
    anode expr = make_binary(PLUS_EXPR, make_int_var("a"), make_int_var("b"));
    anode stmt = build_stmt(EXPR_STMT, expr);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(stmt);

    ASSERT_EQ(expr->type, ctx.int_ty);
}

// ── Declaration with initializer ───────────────────────────────────

TEST(decl_with_init) {
    // int x = 42;
    anode_decl *var = new anode_decl();
    var->name = new anode_identifier("x");
    var->code = VAR_DECL;
    var->type = ctx.int_ty;
    var->initial = make_int_cst(42);

    anode decl_list = build_list(NULL, var);
    anode decl_stmt = build_stmt(DECL_STMT, decl_list);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(decl_stmt);

    ASSERT_EQ(var->type, ctx.int_ty);
    ASSERT_EQ(var->initial->type, ctx.int_ty);
    ASSERT_EQ(sema.error_count(), 0);
}

TEST(decl_char_with_int_init) {
    // char c = 65;  (should insert conversion)
    anode_decl *var = new anode_decl();
    var->name = new anode_identifier("c");
    var->code = VAR_DECL;
    var->type = ctx.char_ty;
    var->initial = make_int_cst(65);

    anode decl_list = build_list(NULL, var);
    anode decl_stmt = build_stmt(DECL_STMT, decl_list);

    SemanticAnalyzer sema(&ctx);
    sema.analyze(decl_stmt);

    // Initializer should have conversion inserted
    ASSERT_EQ(ANODE_CODE(var->initial), CONVERT_EXPR);
    ASSERT_EQ(var->initial->type, ctx.char_ty);
}

// ── Main ───────────────────────────────────────────────────────────

int main() {
    printf("Semantic analysis tests: %d passed, %d failed out of %d\n",
           tests_passed, tests_run - tests_passed, tests_run);
    return (tests_passed == tests_run) ? 0 : 1;
}
