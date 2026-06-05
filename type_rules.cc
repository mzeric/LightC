#include "type_rules.h"

namespace lightc {

TypeRules::TypeRules(TypeContext *ctx) : ctx_(ctx) {}

const Type *TypeRules::integer_promotion(const Type *type) const {
    if (!ctx_ || !type)
        return type;
    return ctx_->integer_promotion(type);
}

const Type *TypeRules::usual_arithmetic_conversion(const Type *lhs_type,
                                                   const Type *rhs_type) const {
    if (!ctx_ || !lhs_type || !rhs_type)
        return nullptr;
    return ctx_->usual_arithmetic_conversion(lhs_type, rhs_type);
}

ConversionPlan TypeRules::conversion_to(const Type *source,
                                        const Type *target,
                                        bool is_valid) const {
    ConversionPlan plan;
    plan.source = source;
    plan.target = target;

    if (!source || !target)
        return plan;

    if (TypeContext::types_equal(source, target)) {
        plan.is_valid = true;
        plan.needs_conversion = false;
        return plan;
    }

    plan.is_valid = is_valid;
    plan.needs_conversion = plan.is_valid;
    return plan;
}

ConversionPlan TypeRules::assignment_conversion(const Type *lhs_type,
                                                const Type *rhs_type) const {
    return conversion_to(rhs_type, lhs_type,
                         TypeContext::is_assignment_convertible(rhs_type, lhs_type));
}

ConversionPlan TypeRules::return_conversion(const Type *return_type,
                                            const Type *value_type) const {
    return conversion_to(value_type, return_type,
                         TypeContext::is_return_convertible(value_type, return_type));
}

ConversionPlan TypeRules::argument_conversion(const Type *param_type,
                                              const Type *arg_type) const {
    return conversion_to(arg_type, param_type,
                         TypeContext::is_argument_convertible(arg_type, param_type));
}

ConversionPlan TypeRules::default_argument_promotion(const Type *arg_type) const {
    if (!arg_type || !ctx_)
        return ConversionPlan{arg_type, arg_type, false, false};

    if (arg_type->is_integer()) {
        const Type *target = integer_promotion(arg_type);
        return conversion_to(arg_type, target,
                             TypeContext::is_argument_convertible(arg_type, target));
    }

    if (arg_type->is_float()) {
        const auto *ft = static_cast<const FloatType *>(arg_type);
        if (!ft->is_double())
            return conversion_to(arg_type, ctx_->double_ty,
                                 TypeContext::is_argument_convertible(arg_type, ctx_->double_ty));
    }

    return ConversionPlan{arg_type, arg_type, false, true};
}

} // namespace lightc
