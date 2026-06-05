#pragma once

// ABI abstraction layer for calling conventions.
// Follows GCC's CUMULATIVE_ARGS style: lightweight struct + target hooks.
// Designed for x86-64 now, extensible to RISC-V later.

#include <vector>
#include <cstdint>

namespace lightc { class Type; }

// ── Argument allocation result ──────────────────────────────────────

struct ArgLoc {
    enum Kind {
        NONE,       // not assigned (void return)
        REG_GP,     // general-purpose register (index = physical reg id)
        REG_SSE,    // SSE/XMM register (index = physical reg id)
        REG_MIXED,  // aggregate split across register classes by eightbyte
        STACK,      // stack slot (index = 8-byte word offset from sp)
        HIDDEN_PTR  // hidden pointer arg for large return values
    };
    enum RegClass {
        CLASS_NONE,
        CLASS_INTEGER,
        CLASS_SSE
    };
    Kind kind = NONE;
    int  index = -1;       // register id or stack word offset (first reg for multi-reg)
    int  num_regs = 1;     // number of GP registers consumed (1..8 for struct eightbytes)
    int  regs[8] = {-1, -1, -1, -1, -1, -1, -1, -1}; // physical reg ids for up to 8 eightbytes
    RegClass classes[8] = {CLASS_NONE, CLASS_NONE, CLASS_NONE, CLASS_NONE,
                           CLASS_NONE, CLASS_NONE, CLASS_NONE, CLASS_NONE};
    bool reg_is_double[8] = {false, false, false, false, false, false, false, false};
    int  reg_size[8] = {0, 0, 0, 0, 0, 0, 0, 0}; // SSE move bytes for aggregate chunks
    bool is_fp = false;
    bool is_double = false;
};

// ── Cumulative argument state (GCC CUMULATIVE_ARGS style) ──────────

struct ABICumulative {
    int  gp_used = 0;
    int  sse_used = 0;
    int  stack_words = 0;
    bool is_vararg = false;
    bool is_caller = false;

    void init(bool vararg, bool caller) {
        gp_used = 0; sse_used = 0; stack_words = 0;
        is_vararg = vararg; is_caller = caller;
    }
};

// ── Target ABI interface ────────────────────────────────────────────

class TargetABI {
public:
    virtual ~TargetABI() = default;

    virtual void init_cumulative(ABICumulative &cum, bool vararg, bool caller) const = 0;
    virtual ArgLoc assign_arg(ABICumulative &cum, const lightc::Type *type) const = 0;
    virtual ArgLoc assign_return(const lightc::Type *type) const = 0;

    virtual int gp_arg_reg(int index) const = 0;
    virtual int sse_arg_reg(int index) const = 0;
    virtual int return_gp_reg() const = 0;
    virtual int return_sse_reg() const = 0;

    virtual const std::vector<int>& callee_saved_regs() const = 0;
    virtual int red_zone_size() const = 0;
    virtual int stack_align() const = 0;
    virtual int max_gp_args() const = 0;
    virtual int max_sse_args() const = 0;

    virtual const char* name() const = 0;

    static TargetABI* create_x86_64();
    // static TargetABI* create_riscv64();  // future
};
