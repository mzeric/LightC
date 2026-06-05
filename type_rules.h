#pragma once

#include "types.h"

namespace lightc {

struct ConversionPlan {
    const Type *source = nullptr;
    const Type *target = nullptr;
    bool needs_conversion = false;
    bool is_valid = false;
};

class TypeRules {
public:
    explicit TypeRules(TypeContext *ctx);

    const Type *integer_promotion(const Type *type) const;
    const Type *usual_arithmetic_conversion(const Type *lhs_type,
                                            const Type *rhs_type) const;
    ConversionPlan assignment_conversion(const Type *lhs_type,
                                         const Type *rhs_type) const;
    ConversionPlan return_conversion(const Type *return_type,
                                     const Type *value_type) const;
    ConversionPlan argument_conversion(const Type *param_type,
                                       const Type *arg_type) const;
    ConversionPlan default_argument_promotion(const Type *arg_type) const;

private:
    TypeContext *ctx_;

    ConversionPlan conversion_to(const Type *source,
                                 const Type *target,
                                 bool is_valid) const;
};

} // namespace lightc
