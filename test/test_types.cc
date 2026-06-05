// Type system unit tests
// Build: g++ -std=c++0x -I.. test/test_types.cc ../types.o -o test_types
// Run:   ./test_types

#include "types.h"
#include "type_rules.h"
#include <cstdio>
#include <cassert>
#include <cstring>

using namespace lightc;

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

static TypeContext ctx;

// ── Basic types ────────────────────────────────────────────────────

TEST(void_type) {
    ASSERT_TRUE(ctx.void_ty->is_void());
    ASSERT_EQ(ctx.void_ty->size(), 0);
    ASSERT_FALSE(ctx.void_ty->is_complete());
    ASSERT_STREQ(ctx.void_ty->to_string().c_str(), "void");
}

TEST(int_type) {
    ASSERT_TRUE(ctx.int_ty->is_integer());
    ASSERT_EQ(ctx.int_ty->width(), 32);
    ASSERT_EQ(ctx.int_ty->size(), 4);
    ASSERT_EQ(ctx.int_ty->align(), 4);
    ASSERT_FALSE(ctx.int_ty->is_unsigned());
    ASSERT_TRUE(ctx.int_ty->is_signed_integer());
    ASSERT_TRUE(ctx.int_ty->is_arithmetic());
    ASSERT_TRUE(ctx.int_ty->is_scalar());
    ASSERT_TRUE(ctx.int_ty->is_complete());
}

TEST(char_type) {
    ASSERT_TRUE(ctx.char_ty->is_integer());
    ASSERT_EQ(ctx.char_ty->width(), 8);
    ASSERT_EQ(ctx.char_ty->size(), 1);
    ASSERT_EQ(ctx.char_ty->align(), 1);
    ASSERT_FALSE(ctx.char_ty->is_unsigned());
}

TEST(short_type) {
    ASSERT_EQ(ctx.short_ty->width(), 16);
    ASSERT_EQ(ctx.short_ty->size(), 2);
    ASSERT_FALSE(ctx.short_ty->is_unsigned());
}

TEST(long_type) {
    ASSERT_EQ(ctx.long_ty->width(), 64);
    ASSERT_EQ(ctx.long_ty->size(), 8);
    ASSERT_FALSE(ctx.long_ty->is_unsigned());
}

TEST(unsigned_types) {
    ASSERT_TRUE(ctx.uchar_ty->is_unsigned());
    ASSERT_TRUE(ctx.ushort_ty->is_unsigned());
    ASSERT_TRUE(ctx.uint_ty->is_unsigned());
    ASSERT_TRUE(ctx.ulong_ty->is_unsigned());
    ASSERT_EQ(ctx.uint_ty->width(), 32);
    ASSERT_EQ(ctx.ulong_ty->width(), 64);
}

TEST(size_t_type) {
    ASSERT_TRUE(ctx.size_t_ty->is_unsigned());
    ASSERT_EQ(ctx.size_t_ty->width(), 64);
    ASSERT_EQ(ctx.size_t_ty->size(), 8);
}

TEST(type_rules_return_conversion_plan) {
    TypeRules rules(&ctx);
    ConversionPlan plan = rules.return_conversion(ctx.long_ty, ctx.int_ty);

    ASSERT_TRUE(plan.needs_conversion);
    ASSERT_EQ(plan.source, ctx.int_ty);
    ASSERT_EQ(plan.target, ctx.long_ty);
}

TEST(type_rules_default_argument_promotes_char_to_int) {
    TypeRules rules(&ctx);
    ConversionPlan plan = rules.default_argument_promotion(ctx.char_ty);

    ASSERT_TRUE(plan.needs_conversion);
    ASSERT_EQ(plan.source, ctx.char_ty);
    ASSERT_EQ(plan.target, ctx.int_ty);
}

TEST(type_rules_default_argument_promotes_float_to_double) {
    TypeRules rules(&ctx);
    ConversionPlan plan = rules.default_argument_promotion(ctx.float_ty);

    ASSERT_TRUE(plan.needs_conversion);
    ASSERT_EQ(plan.source, ctx.float_ty);
    ASSERT_EQ(plan.target, ctx.double_ty);
}

TEST(bool_type) {
    ASSERT_TRUE(ctx.bool_ty->is_integer());
    ASSERT_EQ(ctx.bool_ty->width(), 1);
    ASSERT_EQ(ctx.bool_ty->size(), 1);
    ASSERT_EQ(ctx.bool_ty->align(), 1);
    ASSERT_TRUE(ctx.bool_ty->is_complete());
    ASSERT_FALSE(ctx.bool_ty->is_unsigned());
}

// ── Pointer types ──────────────────────────────────────────────────

TEST(pointer_type) {
    auto *p = ctx.get_pointer_type(ctx.int_ty);
    ASSERT_TRUE(p->is_pointer());
    ASSERT_EQ(p->size(), 8);
    ASSERT_EQ(p->align(), 8);
    ASSERT_EQ(p->pointee(), ctx.int_ty);
    ASSERT_TRUE(p->is_scalar());
    ASSERT_FALSE(p->is_arithmetic());
}

TEST(pointer_caching) {
    auto *p1 = ctx.get_pointer_type(ctx.int_ty);
    auto *p2 = ctx.get_pointer_type(ctx.int_ty);
    ASSERT_EQ(p1, p2);  // same pointer = same type

    auto *p3 = ctx.get_pointer_type(ctx.char_ty);
    ASSERT_NE(p1, p3);  // different pointee = different type
}

TEST(pointer_to_pointer) {
    auto *pp = ctx.get_pointer_type(ctx.get_pointer_type(ctx.int_ty));
    ASSERT_TRUE(pp->is_pointer());
    ASSERT_TRUE(pp->pointee()->is_pointer());
    ASSERT_EQ(static_cast<const PointerType*>(pp->pointee())->pointee(), ctx.int_ty);
    ASSERT_EQ(pp->size(), 8);
}

TEST(pointer_to_void) {
    auto *pv = ctx.get_pointer_type(ctx.void_ty);
    ASSERT_TRUE(pv->is_pointer());
    ASSERT_TRUE(pv->pointee()->is_void());
}

// ── Array types ────────────────────────────────────────────────────

TEST(array_type) {
    auto *a = ctx.get_array_type(ctx.int_ty, 10);
    ASSERT_TRUE(a->is_array());
    ASSERT_EQ(a->element(), ctx.int_ty);
    ASSERT_EQ(a->length(), 10);
    ASSERT_EQ(a->size(), 40);    // 4 * 10
    ASSERT_EQ(a->align(), 4);    // same as int
    ASSERT_TRUE(a->is_complete());
}

TEST(array_caching) {
    auto *a1 = ctx.get_array_type(ctx.int_ty, 10);
    auto *a2 = ctx.get_array_type(ctx.int_ty, 10);
    ASSERT_EQ(a1, a2);

    auto *a3 = ctx.get_array_type(ctx.int_ty, 5);
    ASSERT_NE(a1, a3);

    auto *a4 = ctx.get_array_type(ctx.char_ty, 10);
    ASSERT_NE(a1, a4);
}

TEST(incomplete_array) {
    auto *a = ctx.get_array_type(ctx.int_ty, -1);
    ASSERT_FALSE(a->is_complete());
    ASSERT_EQ(a->size(), 0);
}

TEST(array_of_array) {
    auto *inner = ctx.get_array_type(ctx.int_ty, 5);
    auto *outer = ctx.get_array_type(inner, 3);
    ASSERT_EQ(outer->size(), 60);  // 4 * 5 * 3
    ASSERT_EQ(outer->align(), 4);
}

TEST(array_of_chars) {
    auto *a = ctx.get_array_type(ctx.char_ty, 80);
    ASSERT_EQ(a->size(), 80);
    ASSERT_EQ(a->align(), 1);
}

// ── Function types ─────────────────────────────────────────────────

TEST(function_type) {
    std::vector<const Type*> params = {ctx.int_ty, ctx.int_ty};
    auto *f = ctx.get_function_type(ctx.int_ty, params);
    ASSERT_TRUE(f->is_function());
    ASSERT_EQ(f->return_type(), ctx.int_ty);
    ASSERT_EQ(f->num_params(), 2);
    ASSERT_EQ(f->param_types()[0], ctx.int_ty);
    ASSERT_EQ(f->param_types()[1], ctx.int_ty);
    ASSERT_FALSE(f->is_variadic());
    ASSERT_EQ(f->size(), 0);
    ASSERT_EQ(f->align(), 0);
}

TEST(function_variadic) {
    std::vector<const Type*> params = {ctx.char_ty};
    auto *f = ctx.get_function_type(ctx.int_ty, params, true);
    ASSERT_TRUE(f->is_variadic());
}

TEST(function_no_params) {
    std::vector<const Type*> params;
    auto *f = ctx.get_function_type(ctx.void_ty, params);
    ASSERT_EQ(f->num_params(), 0);
    ASSERT_EQ(f->return_type(), ctx.void_ty);
}

TEST(function_caching) {
    std::vector<const Type*> p1 = {ctx.int_ty};
    auto *f1 = ctx.get_function_type(ctx.int_ty, p1);
    auto *f2 = ctx.get_function_type(ctx.int_ty, p1);
    ASSERT_EQ(f1, f2);
}

// ── Struct types ───────────────────────────────────────────────────

TEST(struct_basic) {
    auto *s = ctx.get_struct_type("point");
    ASSERT_TRUE(s->is_struct());
    ASSERT_FALSE(s->is_union());
    ASSERT_FALSE(s->is_complete());  // no body yet
    ASSERT_STREQ(s->name().c_str(), "point");
}

TEST(struct_layout_simple) {
    auto *s = const_cast<StructType*>(ctx.get_struct_type("simple"));
    std::vector<FieldDecl> fields = {
        {"x", ctx.int_ty},
        {"y", ctx.int_ty},
    };
    s->set_body(fields);
    ASSERT_TRUE(s->is_complete());
    ASSERT_EQ(s->fields().size(), 2u);
    ASSERT_EQ(s->fields()[0].offset, 0);
    ASSERT_EQ(s->fields()[1].offset, 4);
    ASSERT_EQ(s->size(), 8);
    ASSERT_EQ(s->align(), 4);
}

TEST(struct_layout_padding) {
    // struct { char a; int b; }
    // a at offset 0, padding 3 bytes, b at offset 4
    auto *s = const_cast<StructType*>(ctx.get_struct_type("padded"));
    std::vector<FieldDecl> fields = {
        {"a", ctx.char_ty},
        {"b", ctx.int_ty},
    };
    s->set_body(fields);
    ASSERT_EQ(s->fields()[0].offset, 0);
    ASSERT_EQ(s->fields()[1].offset, 4);
    ASSERT_EQ(s->size(), 8);
    ASSERT_EQ(s->align(), 4);
}

TEST(struct_layout_nested_types) {
    // struct { int a; char b; short c; }
    auto *s = const_cast<StructType*>(ctx.get_struct_type("mixed"));
    std::vector<FieldDecl> fields = {
        {"a", ctx.int_ty},     // offset 0, size 4
        {"b", ctx.char_ty},    // offset 4, size 1
        {"c", ctx.short_ty},   // offset 6 (aligned to 2), size 2
    };
    s->set_body(fields);
    ASSERT_EQ(s->fields()[0].offset, 0);
    ASSERT_EQ(s->fields()[1].offset, 4);
    ASSERT_EQ(s->fields()[2].offset, 6);
    ASSERT_EQ(s->size(), 8);     // padded to align 4
    ASSERT_EQ(s->align(), 4);
}

TEST(struct_find_field) {
    auto *s = const_cast<StructType*>(ctx.get_struct_type("lookup"));
    std::vector<FieldDecl> fields = {
        {"x", ctx.int_ty},
        {"y", ctx.int_ty},
        {"z", ctx.char_ty},
    };
    s->set_body(fields);

    auto *f = s->find_field("y");
    ASSERT_NE(f, nullptr);
    ASSERT_EQ(f->type, ctx.int_ty);
    ASSERT_EQ(f->offset, 4);

    ASSERT_EQ(s->field_index("x"), 0);
    ASSERT_EQ(s->field_index("y"), 1);
    ASSERT_EQ(s->field_index("z"), 2);
    ASSERT_EQ(s->field_index("w"), -1);

    ASSERT_EQ(s->find_field("w"), nullptr);
}

TEST(union_layout) {
    auto *u = const_cast<StructType*>(ctx.get_struct_type("value", true));
    ASSERT_TRUE(u->is_union());
    std::vector<FieldDecl> fields = {
        {"i", ctx.int_ty},
        {"f", ctx.int_ty},   // pretending float is 4 bytes
        {"c", ctx.char_ty},
    };
    u->set_body(fields);
    ASSERT_EQ(u->size(), 4);   // max of field sizes
    ASSERT_EQ(u->align(), 4);  // max of field aligns
    ASSERT_EQ(u->fields()[0].offset, 0);
    ASSERT_EQ(u->fields()[1].offset, 0);
    ASSERT_EQ(u->fields()[2].offset, 0);
}

TEST(struct_with_pointer) {
    // struct Node { int val; struct Node *next; }
    auto *node = const_cast<StructType*>(ctx.get_struct_type("Node"));
    auto *node_ptr = ctx.get_pointer_type(node);  // forward ref OK
    std::vector<FieldDecl> fields = {
        {"val", ctx.int_ty},
        {"next", node_ptr},
    };
    node->set_body(fields);
    ASSERT_EQ(node->size(), 16);    // 4 + pad + 8
    ASSERT_EQ(node->align(), 8);    // pointer align
}

TEST(struct_caching) {
    auto *s1 = ctx.get_struct_type("cached");
    auto *s2 = ctx.get_struct_type("cached");
    ASSERT_EQ(s1, s2);

    auto *s3 = ctx.get_struct_type("other");
    ASSERT_NE(s1, s3);
}

// ── Enum types ─────────────────────────────────────────────────────

TEST(enum_type) {
    auto *e = ctx.get_enum_type("color");
    ASSERT_TRUE(e->is_enum());
    ASSERT_EQ(e->size(), ctx.int_ty->size());  // underlying is int
    ASSERT_EQ(e->align(), ctx.int_ty->align());
    // enum is its own kind, not integer
    ASSERT_FALSE(e->is_integer());
    ASSERT_FALSE(e->is_arithmetic());
    ASSERT_FALSE(e->is_scalar());
}

// ── Type predicates ────────────────────────────────────────────────

TEST(predicates) {
    ASSERT_TRUE(ctx.int_ty->is_arithmetic());
    ASSERT_FALSE(ctx.int_ty->is_pointer());
    ASSERT_FALSE(ctx.int_ty->is_void());

    auto *p = ctx.get_pointer_type(ctx.int_ty);
    ASSERT_TRUE(p->is_scalar());
    ASSERT_FALSE(p->is_arithmetic());

    auto *a = ctx.get_array_type(ctx.int_ty, 5);
    ASSERT_FALSE(a->is_scalar());
    ASSERT_FALSE(a->is_arithmetic());

    auto *s = ctx.get_struct_type("test_pred");
    ASSERT_FALSE(s->is_scalar());
}

// ── Type equality ──────────────────────────────────────────────────

TEST(types_equal_basic) {
    ASSERT_TRUE(TypeContext::types_equal(ctx.int_ty, ctx.int_ty));
    ASSERT_FALSE(TypeContext::types_equal(ctx.int_ty, ctx.char_ty));
    ASSERT_FALSE(TypeContext::types_equal(ctx.int_ty, ctx.void_ty));
    ASSERT_FALSE(TypeContext::types_equal(ctx.int_ty, nullptr));
}

TEST(types_equal_pointer) {
    auto *p1 = ctx.get_pointer_type(ctx.int_ty);
    auto *p2 = ctx.get_pointer_type(ctx.int_ty);
    auto *p3 = ctx.get_pointer_type(ctx.char_ty);
    ASSERT_TRUE(TypeContext::types_equal(p1, p2));
    ASSERT_FALSE(TypeContext::types_equal(p1, p3));
}

TEST(types_equal_array) {
    auto *a1 = ctx.get_array_type(ctx.int_ty, 10);
    auto *a2 = ctx.get_array_type(ctx.int_ty, 10);
    auto *a3 = ctx.get_array_type(ctx.int_ty, 5);
    ASSERT_TRUE(TypeContext::types_equal(a1, a2));
    ASSERT_FALSE(TypeContext::types_equal(a1, a3));
}

TEST(types_equal_function) {
    std::vector<const Type*> p1 = {ctx.int_ty, ctx.int_ty};
    std::vector<const Type*> p2 = {ctx.int_ty};
    auto *f1 = ctx.get_function_type(ctx.int_ty, p1);
    auto *f2 = ctx.get_function_type(ctx.int_ty, p1);
    auto *f3 = ctx.get_function_type(ctx.int_ty, p2);
    ASSERT_TRUE(TypeContext::types_equal(f1, f2));
    ASSERT_FALSE(TypeContext::types_equal(f1, f3));
}

// ── Type conversion ────────────────────────────────────────────────

TEST(convertible_integers) {
    ASSERT_TRUE(TypeContext::is_convertible(ctx.int_ty, ctx.long_ty));
    ASSERT_TRUE(TypeContext::is_convertible(ctx.char_ty, ctx.int_ty));
    ASSERT_TRUE(TypeContext::is_convertible(ctx.int_ty, ctx.uint_ty));
}

TEST(convertible_pointer_void) {
    auto *pv = ctx.get_pointer_type(ctx.void_ty);
    auto *pi = ctx.get_pointer_type(ctx.int_ty);
    ASSERT_TRUE(TypeContext::is_convertible(pi, pv));
    ASSERT_TRUE(TypeContext::is_convertible(pv, pi));
}

TEST(convertible_array_decay) {
    auto *a = ctx.get_array_type(ctx.int_ty, 10);
    auto *p = ctx.get_pointer_type(ctx.int_ty);
    ASSERT_TRUE(TypeContext::is_convertible(a, p));
}

TEST(convertible_same) {
    ASSERT_TRUE(TypeContext::is_convertible(ctx.int_ty, ctx.int_ty));
}

TEST(context_specific_convertible) {
    auto *pv = ctx.get_pointer_type(ctx.void_ty);
    auto *pi = ctx.get_pointer_type(ctx.int_ty);
    auto *arr = ctx.get_array_type(ctx.int_ty, 4);

    ASSERT_TRUE(TypeContext::is_scalar_convertible(ctx.char_ty, ctx.int_ty));
    ASSERT_TRUE(TypeContext::is_scalar_convertible(pi, pv));
    ASSERT_TRUE(TypeContext::is_assignment_convertible(arr, pi));
    ASSERT_TRUE(TypeContext::is_return_convertible(ctx.int_ty, ctx.long_ty));
    ASSERT_TRUE(TypeContext::is_argument_convertible(ctx.float_ty, ctx.double_ty));
    ASSERT_FALSE(TypeContext::is_scalar_convertible(ctx.void_ty, ctx.int_ty));
}

// ── Integer promotion ──────────────────────────────────────────────

TEST(integer_promotion) {
    // char → int
    ASSERT_EQ(ctx.integer_promotion(ctx.char_ty), ctx.int_ty);
    ASSERT_EQ(ctx.integer_promotion(ctx.short_ty), ctx.int_ty);
    ASSERT_EQ(ctx.integer_promotion(ctx.int_ty), ctx.int_ty);
    ASSERT_EQ(ctx.integer_promotion(ctx.long_ty), ctx.long_ty);
}

// ── Usual arithmetic conversion ────────────────────────────────────

TEST(usual_arithmetic_same) {
    auto *r = ctx.usual_arithmetic_conversion(ctx.int_ty, ctx.int_ty);
    ASSERT_EQ(r, ctx.int_ty);
}

TEST(usual_arithmetic_widen) {
    // int + long → long
    auto *r = ctx.usual_arithmetic_conversion(ctx.int_ty, ctx.long_ty);
    ASSERT_EQ(r, ctx.long_ty);
}

TEST(usual_arithmetic_mixed_sign) {
    // int + unsigned int → unsigned int
    auto *r = ctx.usual_arithmetic_conversion(ctx.int_ty, ctx.uint_ty);
    ASSERT_EQ(r, ctx.uint_ty);
}

// ── to_string ──────────────────────────────────────────────────────

TEST(to_string_basic) {
    ASSERT_STREQ(ctx.int_ty->to_string().c_str(), "int");
    ASSERT_STREQ(ctx.char_ty->to_string().c_str(), "char");
    ASSERT_STREQ(ctx.ulong_ty->to_string().c_str(), "unsigned long");
}

TEST(to_string_pointer) {
    auto *p = ctx.get_pointer_type(ctx.int_ty);
    ASSERT_STREQ(p->to_string().c_str(), "int *");
}

TEST(to_string_array) {
    auto *a = ctx.get_array_type(ctx.int_ty, 10);
    ASSERT_STREQ(a->to_string().c_str(), "int[10]");
}

TEST(to_string_function) {
    std::vector<const Type*> params = {ctx.int_ty, ctx.char_ty};
    auto *f = ctx.get_function_type(ctx.int_ty, params, true);
    std::string s = f->to_string();
    ASSERT_TRUE(s.find("int") != std::string::npos);
    ASSERT_TRUE(s.find("char") != std::string::npos);
    ASSERT_TRUE(s.find("...") != std::string::npos);
}

// ── Main ───────────────────────────────────────────────────────────

int main() {
    printf("Type system tests: %d passed, %d failed out of %d\n",
           tests_passed, tests_run - tests_passed, tests_run);
    return (tests_passed == tests_run) ? 0 : 1;
}
