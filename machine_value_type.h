#pragma once

#include "machine_insn.h"
#include "types.h"

class MachineValueTypeManager {
public:
    static MachineValueType from_type(const lightc::Type *type) {
        if (!type)
            return MachineValueType::unknown();

        int bytes = type->size();
        if (bytes <= 0)
            bytes = 1;
        int bits = bytes * 8;

        if (type->is_pointer() || type->is_array())
            return MachineValueType::pointer();
        if (type->is_float())
            return MachineValueType::floating(bits);
        if (type->is_integer())
            return MachineValueType::integer(bits, type->is_unsigned_integer());
        if (type->is_aggregate())
            return MachineValueType::aggregate(bits);

        return MachineValueType::unknown();
    }

    static void apply_value(MInsn &insn, const lightc::Type *type) {
        insn.set_value_type(from_type(type));
    }

    static void apply_source(MInsn &insn, const lightc::Type *type) {
        insn.set_source_type(from_type(type));
    }

    static void apply_pointer(MInsn &insn) {
        insn.set_value_type(MachineValueType::pointer());
    }

    static void apply_integer(MInsn &insn, int bytes, bool is_unsigned) {
        if (bytes <= 0)
            return;
        insn.set_value_type(MachineValueType::integer(bytes * 8, is_unsigned));
    }

    static void apply_float(MInsn &insn, int bytes) {
        if (bytes <= 0)
            return;
        insn.set_value_type(MachineValueType::floating(bytes * 8));
    }
};
