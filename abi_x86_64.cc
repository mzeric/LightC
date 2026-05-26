#include "abi_x86_64.h"
#include "types.h"

// Out-of-line definitions for constexpr static arrays (required by C++11 linker)
constexpr int X86_64ABI::GP_ARG_REGS[6];
constexpr int X86_64ABI::SSE_ARG_REGS[8];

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

    // Struct → TODO: classify_argument. For now, treat as GP arg.
    if (type->is_aggregate()) {
        // TODO: proper struct classification per ABI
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

    // Integer, pointer, small struct → %rax
    // TODO: large struct → HIDDEN_PTR
    loc.kind = ArgLoc::REG_GP;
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
