#include "abi_x86_64.h"
#include "types.h"

// Out-of-line definitions for constexpr static arrays (required by C++11 linker)
constexpr int X86_64ABI::GP_ARG_REGS[6];
constexpr int X86_64ABI::SSE_ARG_REGS[8];

static const lightc::FloatType *single_sse_field_aggregate(const lightc::Type *type) {
    if (!type || !type->is_aggregate())
        return nullptr;
    auto *st = static_cast<const lightc::StructType*>(type);
    if (st->is_union() || st->fields().size() != 1)
        return nullptr;

    const lightc::FieldDecl &field = st->fields()[0];
    if (field.offset != 0 || field.bit_width >= 0 || !field.type ||
        !field.type->is_float())
        return nullptr;
    if (field.type->size() != type->size())
        return nullptr;
    return static_cast<const lightc::FloatType*>(field.type);
}

static void merge_eightbyte_class(ArgLoc::RegClass &dst,
                                  ArgLoc::RegClass src) {
    if (dst == ArgLoc::CLASS_NONE) {
        dst = src;
    } else if (dst != src) {
        dst = ArgLoc::CLASS_INTEGER;
    }
}

static bool classify_scalar_aggregate_leaf(const lightc::Type *type, int byte_offset,
                                           ArgLoc::RegClass classes[8],
                                           bool reg_is_double[8],
                                           int reg_size[8],
                                           int sse_field_count[8],
                                           int num_eightbytes) {
    if (!type)
        return false;

    int field_size = type->size();
    if (field_size <= 0)
        return false;
    int start = byte_offset / 8;
    int end = (byte_offset + field_size - 1) / 8;
    if (start != end || start < 0 || start >= num_eightbytes)
        return false;

    if (type->is_float()) {
        merge_eightbyte_class(classes[start], ArgLoc::CLASS_SSE);
        if (classes[start] == ArgLoc::CLASS_SSE) {
            sse_field_count[start]++;
            int field_end_in_eightbyte = (byte_offset % 8) + field_size;
            if (field_end_in_eightbyte > reg_size[start])
                reg_size[start] = field_end_in_eightbyte;
            reg_is_double[start] = (sse_field_count[start] == 1 &&
                                    byte_offset % 8 == 0 &&
                                    type->size() == 8);
        }
    } else if (type->is_integer() || type->is_pointer()) {
        merge_eightbyte_class(classes[start], ArgLoc::CLASS_INTEGER);
        reg_is_double[start] = false;
    } else {
        return false;
    }
    return true;
}

static bool classify_aggregate_member(const lightc::Type *type, int byte_offset,
                                      ArgLoc::RegClass classes[8],
                                      bool reg_is_double[8],
                                      int reg_size[8],
                                      int sse_field_count[8],
                                      int num_eightbytes) {
    if (!type)
        return false;

    if (type->is_array()) {
        auto *arr = static_cast<const lightc::ArrayType*>(type);
        if (!arr->is_complete() || !arr->element() || arr->length() < 0)
            return false;
        int elem_size = arr->element()->size();
        if (elem_size <= 0)
            return false;
        for (int i = 0; i < arr->length(); i++) {
            if (!classify_aggregate_member(arr->element(), byte_offset + i * elem_size,
                                           classes, reg_is_double, reg_size,
                                           sse_field_count, num_eightbytes))
                return false;
        }
        return true;
    }

    if (type->is_aggregate()) {
        auto *st = static_cast<const lightc::StructType*>(type);
        if (st->is_union())
            return false;
        for (const lightc::FieldDecl &field : st->fields()) {
            if (!field.type || field.bit_width >= 0)
                return false;
            if (!classify_aggregate_member(field.type, byte_offset + field.offset,
                                           classes, reg_is_double, reg_size,
                                           sse_field_count, num_eightbytes))
                return false;
        }
        return true;
    }

    return classify_scalar_aggregate_leaf(type, byte_offset, classes,
                                          reg_is_double, reg_size,
                                          sse_field_count, num_eightbytes);
}

static bool aggregate_contains_unaligned_member(const lightc::Type *type,
                                                int byte_offset) {
    if (!type)
        return false;

    if (type->is_array()) {
        auto *arr = static_cast<const lightc::ArrayType*>(type);
        if (!arr->is_complete() || !arr->element() || arr->length() < 0)
            return false;
        int elem_size = arr->element()->size();
        if (elem_size <= 0)
            return false;
        for (int i = 0; i < arr->length(); i++) {
            if (aggregate_contains_unaligned_member(arr->element(),
                                                    byte_offset + i * elem_size))
                return true;
        }
        return false;
    }

    if (type->is_aggregate()) {
        auto *st = static_cast<const lightc::StructType*>(type);
        if (st->is_union())
            return false;
        for (const lightc::FieldDecl &field : st->fields()) {
            if (!field.type || field.bit_width >= 0)
                continue;
            if (aggregate_contains_unaligned_member(field.type,
                                                    byte_offset + field.offset))
                return true;
        }
        return false;
    }

    int align = type->align();
    return align > 1 && (byte_offset % align) != 0;
}

static bool classify_simple_aggregate(const lightc::Type *type,
                                      ArgLoc::RegClass classes[8],
                                      bool reg_is_double[8],
                                      int reg_size[8],
                                      int &num_eightbytes) {
    if (!type || !type->is_aggregate())
        return false;
    int sz = type->size();
    if (sz <= 0 || sz > 16)
        return false;
    num_eightbytes = (sz + 7) / 8;

    auto *st = static_cast<const lightc::StructType*>(type);
    if (st->is_union())
        return false;

    for (int i = 0; i < 8; i++) {
        classes[i] = ArgLoc::CLASS_NONE;
        reg_is_double[i] = false;
        reg_size[i] = 0;
    }
    int sse_field_count[8] = {0, 0, 0, 0, 0, 0, 0, 0};

    if (!classify_aggregate_member(type, 0, classes, reg_is_double, reg_size,
                                   sse_field_count, num_eightbytes))
        return false;

    for (int i = 0; i < num_eightbytes; i++) {
        if (classes[i] == ArgLoc::CLASS_NONE)
            classes[i] = ArgLoc::CLASS_INTEGER;
        if (classes[i] == ArgLoc::CLASS_SSE && reg_size[i] == 0)
            reg_size[i] = reg_is_double[i] ? 8 : 4;
    }
    return true;
}

static void count_register_classes(const ArgLoc::RegClass classes[8], int num_eightbytes,
                                   int &gp_needed, int &sse_needed) {
    gp_needed = 0;
    sse_needed = 0;
    for (int i = 0; i < num_eightbytes; i++) {
        if (classes[i] == ArgLoc::CLASS_SSE)
            sse_needed++;
        else
            gp_needed++;
    }
}

// ── Factory ─────────────────────────────────────────────────────────

TargetABI* TargetABI::create_x86_64() {
    return new X86_64ABI();
}

// ── Cumulative init ─────────────────────────────────────────────────

void X86_64ABI::init_cumulative(ABICumulative &cum, bool vararg, bool caller) const {
    cum.init(vararg, caller);
}

// ── Argument assignment ─────────────────────────────────────────────

ArgLoc X86_64ABI::assign_arg(ABICumulative &cum, const lightc::Type *type) const {
    ArgLoc loc;
    int max_gp = max_gp_args();
    int max_sse = max_sse_args();

    if (!type) {
        // Unknown type → assume integer register
        if (cum.gp_used < max_gp) {
            loc.kind = ArgLoc::REG_GP;
            loc.index = GP_ARG_REGS[cum.gp_used];
            cum.gp_used++;
        } else {
            loc.kind = ArgLoc::STACK;
            loc.index = cum.stack_words;
            cum.stack_words++;
        }
        return loc;
    }

    // Float/double → SSE register
    if (type->is_float()) {
        const lightc::FloatType *ft = static_cast<const lightc::FloatType*>(type);
        loc.is_fp = true;
        loc.is_double = ft->is_double();
        if (cum.sse_used < max_sse) {
            loc.kind = ArgLoc::REG_SSE;
            loc.index = SSE_ARG_REGS[cum.sse_used];
            cum.sse_used++;
        } else {
            loc.kind = ArgLoc::STACK;
            loc.index = cum.stack_words;
            cum.stack_words++;
        }
        return loc;
    }

    // Pointer → GP register (8 bytes)
    if (type->is_pointer()) {
        if (cum.gp_used < max_gp) {
            loc.kind = ArgLoc::REG_GP;
            loc.index = GP_ARG_REGS[cum.gp_used];
            cum.gp_used++;
        } else {
            loc.kind = ArgLoc::STACK;
            loc.index = cum.stack_words;
            cum.stack_words++;
        }
        return loc;
    }

    // Struct/union → classify by size (x86-64 SysV: up to 2 eightbytes in GP regs)
    if (type->is_aggregate()) {
        int sz = type->size();
        if (const lightc::FloatType *sse_field = single_sse_field_aggregate(type)) {
            loc.is_fp = true;
            loc.is_double = sse_field->is_double();
            if (cum.sse_used < max_sse) {
                loc.kind = ArgLoc::REG_SSE;
                loc.index = SSE_ARG_REGS[cum.sse_used];
                cum.sse_used++;
            } else {
                loc.kind = ArgLoc::STACK;
                loc.index = cum.stack_words;
                cum.stack_words += (sz + 7) / 8;
            }
            return loc;
        }

        if (aggregate_contains_unaligned_member(type, 0)) {
            loc.kind = ArgLoc::STACK;
            loc.index = cum.stack_words;
            cum.stack_words += (sz + 7) / 8;
            return loc;
        }

        ArgLoc::RegClass classes[8];
        bool reg_is_double[8];
        int reg_size[8];
        int num_eb_classified = 0;
        int gp_needed = 0;
        int sse_needed = 0;
        if (classify_simple_aggregate(type, classes, reg_is_double, reg_size,
                                      num_eb_classified)) {
            count_register_classes(classes, num_eb_classified, gp_needed, sse_needed);
        }
        if (sse_needed > 0) {
            if (cum.gp_used + gp_needed <= max_gp && cum.sse_used + sse_needed <= max_sse) {
                loc.kind = ArgLoc::REG_MIXED;
                loc.num_regs = num_eb_classified;
                int gp_cursor = cum.gp_used;
                int sse_cursor = cum.sse_used;
                for (int i = 0; i < num_eb_classified; i++) {
                    loc.classes[i] = classes[i];
                    loc.reg_is_double[i] = reg_is_double[i];
                    loc.reg_size[i] = reg_size[i];
                    if (classes[i] == ArgLoc::CLASS_SSE)
                        loc.regs[i] = SSE_ARG_REGS[sse_cursor++];
                    else
                        loc.regs[i] = GP_ARG_REGS[gp_cursor++];
                }
                loc.index = loc.regs[0];
                cum.gp_used += gp_needed;
                cum.sse_used += sse_needed;
            } else {
                loc.kind = ArgLoc::STACK;
                loc.index = cum.stack_words;
                cum.stack_words += num_eb_classified;
            }
            return loc;
        }

        // Check for float fields (TODO: full eightbyte classification)
        bool has_float_field = false;
        // For now: all-integer structs ≤ 16 bytes → GP registers
        int num_eb = (sz + 7) / 8;  // number of eightbytes
        if (num_eb > 2 || has_float_field) {
            // Large struct or mixed → pass on stack
            loc.kind = ArgLoc::STACK;
            loc.index = cum.stack_words;
            cum.stack_words += num_eb;
            return loc;
        }
        // 1 or 2 GP registers
        if (cum.gp_used + num_eb <= max_gp) {
            loc.kind = ArgLoc::REG_GP;
            loc.num_regs = num_eb;
            for (int i = 0; i < num_eb; i++) {
                loc.regs[i] = GP_ARG_REGS[cum.gp_used + i];
            }
            loc.index = loc.regs[0];
            cum.gp_used += num_eb;
        } else {
            // Not enough GP regs → pass on stack
            loc.kind = ArgLoc::STACK;
            loc.index = cum.stack_words;
            cum.stack_words += num_eb;
        }
        return loc;
    }

    // Integer (char, short, int, long, bool, enum) → GP register
    if (cum.gp_used < max_gp) {
        loc.kind = ArgLoc::REG_GP;
        loc.index = GP_ARG_REGS[cum.gp_used];
        cum.gp_used++;
    } else {
        loc.kind = ArgLoc::STACK;
        loc.index = cum.stack_words;
        cum.stack_words++;
    }
    return loc;
}

// ── Return value assignment ─────────────────────────────────────────

ArgLoc X86_64ABI::assign_return(const lightc::Type *type) const {
    ArgLoc loc;

    if (!type || type->is_void()) {
        loc.kind = ArgLoc::NONE;
        return loc;
    }

    if (type->is_float()) {
        const lightc::FloatType *ft = static_cast<const lightc::FloatType*>(type);
        loc.kind = ArgLoc::REG_SSE;
        loc.index = REG_XMM0;
        loc.is_fp = true;
        loc.is_double = ft->is_double();
        return loc;
    }

    // Struct/union return: ≤16 bytes in %rax (+ %rdx), >16 bytes via sret
    if (type->is_aggregate()) {
        if (const lightc::FloatType *sse_field = single_sse_field_aggregate(type)) {
            loc.kind = ArgLoc::REG_SSE;
            loc.index = REG_XMM0;
            loc.is_fp = true;
            loc.is_double = sse_field->is_double();
            return loc;
        }

        if (aggregate_contains_unaligned_member(type, 0)) {
            loc.kind = ArgLoc::HIDDEN_PTR;
            loc.num_regs = 1;
            loc.index = REG_RAX;
            return loc;
        }

        ArgLoc::RegClass classes[8];
        bool reg_is_double[8];
        int reg_size[8];
        int num_eb_classified = 0;
        int gp_needed = 0;
        int sse_needed = 0;
        if (classify_simple_aggregate(type, classes, reg_is_double, reg_size,
                                      num_eb_classified)) {
            count_register_classes(classes, num_eb_classified, gp_needed, sse_needed);
        }
        if (sse_needed > 0) {
            loc.kind = ArgLoc::REG_MIXED;
            loc.num_regs = num_eb_classified;
            int gp_cursor = 0;
            int sse_cursor = 0;
            for (int i = 0; i < num_eb_classified; i++) {
                loc.classes[i] = classes[i];
                loc.reg_is_double[i] = reg_is_double[i];
                loc.reg_size[i] = reg_size[i];
                if (classes[i] == ArgLoc::CLASS_SSE)
                    loc.regs[i] = REG_XMM0 + sse_cursor++;
                else
                    loc.regs[i] = (gp_cursor++ == 0) ? REG_RAX : REG_RDX;
            }
            loc.index = loc.regs[0];
            return loc;
        }

        int sz = type->size();
        int num_eb = (sz + 7) / 8;
        if (num_eb > 2) {
            // Large struct: caller passes hidden pointer as first arg
            loc.kind = ArgLoc::HIDDEN_PTR;
            loc.num_regs = 1;
            loc.index = REG_RAX;  // callee returns pointer in %rax
            return loc;
        }
        // ≤16 bytes: return in %rax (and %rdx if 2 eightbytes)
        loc.kind = ArgLoc::REG_GP;
        loc.num_regs = num_eb;
        loc.regs[0] = REG_RAX;
        if (num_eb > 1) loc.regs[1] = REG_RDX;
        loc.index = REG_RAX;
        return loc;
    }

    // Integer, pointer → %rax
    loc.kind = ArgLoc::REG_GP;
    loc.num_regs = 1;
    loc.index = REG_RAX;
    return loc;
}

// ── Register queries ────────────────────────────────────────────────

int X86_64ABI::gp_arg_reg(int index) const {
    if (index >= 0 && index < max_gp_args()) return GP_ARG_REGS[index];
    return -1;
}

int X86_64ABI::sse_arg_reg(int index) const {
    if (index >= 0 && index < max_sse_args()) return SSE_ARG_REGS[index];
    return -1;
}

int X86_64ABI::return_gp_reg() const { return REG_RAX; }
int X86_64ABI::return_sse_reg() const { return REG_XMM0; }

const std::vector<int>& X86_64ABI::callee_saved_regs() const {
    static std::vector<int> regs = { REG_RBX, REG_R12, REG_R13, REG_R14, REG_R15 };
    return regs;
}
