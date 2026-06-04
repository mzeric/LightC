#pragma once

#include "types.h"

namespace lightc {

class BuiltinRegistry {
public:
    static const FunctionType *function_type_for_name(TypeContext *ctx,
                                                      const char *name);
};

} // namespace lightc
