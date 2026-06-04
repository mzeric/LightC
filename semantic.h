#pragma once

#include "anode.h"
#include "types.h"
#include "type_rules.h"

// Semantic analysis pass: type inference + type checking
//
// Runs after parsing, before CFG construction.
// Walks the AST and:
//   1. Infers types for expression nodes (sets type)
//   2. Checks type compatibility
//   3. Inserts implicit conversions (CONVERT_EXPR)
//   4. Reports type errors

class SemanticAnalyzer {
public:
    explicit SemanticAnalyzer(lightc::TypeContext *ctx);

    // Entry point: analyze entire translation unit
    void analyze(anode ast);

    // Error count
    int error_count() const { return error_count_; }

private:
    lightc::TypeContext *ctx_;
    lightc::TypeRules type_rules_;
    const lightc::Type *current_return_type_;
    int error_count_;

    // Top-level
    void analyze_function(anode func);
    void analyze_decl(anode decl);

    // Statements
    void analyze_stmt(anode stmt);
    void analyze_compound(anode stmt);
    void analyze_if(anode stmt);
    void analyze_while(anode stmt);
    void analyze_for(anode stmt);
    void analyze_return(anode stmt);

    // Expressions — returns inferred type
    const lightc::Type* analyze_expr(anode expr);
    const lightc::Type* analyze_binary(anode expr);
    const lightc::Type* analyze_unary(anode expr);
    const lightc::Type* analyze_call(anode expr);
    const lightc::Type* analyze_call_with_function_type(
        anode expr, anode args, const lightc::FunctionType *fty);
    const lightc::Type* analyze_assign(anode expr);
    const lightc::Type* analyze_comparison(anode expr);
    const lightc::Type* analyze_modify(anode expr);
    const lightc::Type* analyze_addr(anode expr);
    const lightc::Type* analyze_indirect(anode expr);
    const lightc::Type* analyze_postincdec(anode expr);
    const lightc::Type* analyze_logical(anode expr);
    const lightc::Type* analyze_cond(anode expr);
    const lightc::Type* analyze_array_ref(anode expr);
    const lightc::Type* analyze_mem_ref(anode expr);

    // Helpers
    const lightc::Type* get_type(anode node) const;
    const lightc::FieldDecl* field_decl_for_member(anode expr) const;
    bool narrow_unsigned_bitfield_promotes_to_int(anode expr) const;
    const lightc::Type* arithmetic_conversion_input_type(anode expr,
                                                         const lightc::Type *t) const;
    void apply_default_argument_promotions(anode args);
    void set_type(anode node, const lightc::Type *t);
    void insert_conversion(anode *slot, const lightc::Type *target);
    bool check_arithmetic(anode expr, const char *op);
    void error(const char *fmt, ...);
    void warn(const char *fmt, ...);
};

// Entry point
void semantic_analyze(anode ast, lightc::TypeContext *ctx);
