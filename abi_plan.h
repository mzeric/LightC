#pragma once

#include "abi.h"
#include "types.h"

#include <vector>

struct ABIArgPlan {
    const lightc::Type *source_type = nullptr;
    const lightc::Type *passed_type = nullptr;
    ArgLoc location;
    int size_bytes = 0;
};

struct ABICallPlan {
    std::vector<ABIArgPlan> args;
    ArgLoc return_location;
    bool uses_sret = false;
    int sret_gp_reg = -1;
    int stack_bytes = 0;
    int vararg_xmm_count = 0;
};

struct ABIFunctionPlan {
    std::vector<ABIArgPlan> params;
    ArgLoc return_location;
    bool uses_sret = false;
    int sret_gp_reg = -1;
    int fixed_gp_reg_count = 0;
    int fixed_sse_reg_count = 0;
};

class ABICallPlanManager {
public:
    explicit ABICallPlanManager(const TargetABI &abi) : abi_(abi) {}

    ABICallPlan build(const std::vector<const lightc::Type*> &arg_types,
                      const lightc::Type *return_type) const {
        ABICallPlan plan;
        ABICumulative cum;
        abi_.init_cumulative(cum, false, true);

        plan.return_location = abi_.assign_return(return_type);
        plan.uses_sret = (plan.return_location.kind == ArgLoc::HIDDEN_PTR);
        if (plan.uses_sret) {
            plan.sret_gp_reg = abi_.gp_arg_reg(0);
            abi_.assign_arg(cum, nullptr);
        }

        int stack_area_bytes = 0;
        for (const lightc::Type *arg_type : arg_types) {
            ABIArgPlan arg_plan;
            arg_plan.source_type = arg_type;
            arg_plan.passed_type = arg_type;
            arg_plan.size_bytes = type_size(arg_type);
            arg_plan.location = abi_.assign_arg(cum, arg_type);

            if (arg_plan.location.kind == ArgLoc::STACK) {
                int slot_bytes = round_up(arg_plan.size_bytes, 8);
                int arg_start = arg_plan.location.index * 8;
                int arg_end = arg_start + slot_bytes;
                if (arg_end > stack_area_bytes)
                    stack_area_bytes = arg_end;
            }

            plan.args.push_back(arg_plan);
        }

        plan.stack_bytes = round_up(stack_area_bytes, abi_.stack_align());
        plan.vararg_xmm_count = cum.sse_used;
        return plan;
    }

private:
    static int type_size(const lightc::Type *type) {
        return type ? type->size() : 8;
    }

    static int round_up(int value, int align) {
        if (align <= 0)
            return value;
        return (value + align - 1) / align * align;
    }

    const TargetABI &abi_;
};

class ABIFunctionPlanManager {
public:
    explicit ABIFunctionPlanManager(const TargetABI &abi) : abi_(abi) {}

    ABIFunctionPlan build(const std::vector<const lightc::Type*> &param_types,
                          const lightc::Type *return_type) const {
        ABIFunctionPlan plan;
        ABICumulative cum;
        abi_.init_cumulative(cum, false, false);

        plan.return_location = abi_.assign_return(return_type);
        plan.uses_sret = (plan.return_location.kind == ArgLoc::HIDDEN_PTR);
        if (plan.uses_sret) {
            plan.sret_gp_reg = abi_.gp_arg_reg(0);
            abi_.assign_arg(cum, nullptr);
        }

        for (const lightc::Type *param_type : param_types) {
            ABIArgPlan param_plan;
            param_plan.source_type = param_type;
            param_plan.passed_type = param_type;
            param_plan.size_bytes = type_size(param_type);
            param_plan.location = abi_.assign_arg(cum, param_type);
            plan.params.push_back(param_plan);
        }

        plan.fixed_gp_reg_count = cum.gp_used;
        plan.fixed_sse_reg_count = cum.sse_used;
        return plan;
    }

private:
    static int type_size(const lightc::Type *type) {
        return type ? type->size() : 8;
    }

    const TargetABI &abi_;
};
