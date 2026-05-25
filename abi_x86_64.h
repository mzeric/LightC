#pragma once

#include "abi.h"

// x86-64 System V ABI implementation.
//
// GP argument registers:  %rdi  %rsi  %rdx  %rcx  %r8   %r9
// SSE argument registers: %xmm0 %xmm1 %xmm2 %xmm3 %xmm4 %xmm5 %xmm6 %xmm7
// Return:                 %rax (int), %xmm0 (float)
// Callee-saved:           %rbx %r12 %r13 %r14 %r15
// Stack alignment:        16 bytes
// Red zone:               128 bytes (can be disabled for kernel)

class X86_64ABI : public TargetABI {
public:
    void init_cumulative(ABICumulative &cum, bool vararg, bool caller) const override;
    ArgLoc assign_arg(ABICumulative &cum, const lightc::Type *type) const override;
    ArgLoc assign_return(const lightc::Type *type) const override;

    int gp_arg_reg(int index) const override;
    int sse_arg_reg(int index) const override;
    int return_gp_reg() const override;
    int return_sse_reg() const override;

    const std::vector<int>& callee_saved_regs() const override;
    int red_zone_size() const override { return 128; }
    int stack_align() const override { return 16; }
    int max_gp_args() const override { return 6; }
    int max_sse_args() const override { return 8; }
    const char* name() const override { return "x86-64-sysv"; }

private:
    // Physical register ids (matching ra.cc MFRegisterAllocator numbering)
    // GPR: eax=0, ebx=1, ecx=2, edx=3, esi=4, edi=5,
    //       r8d=6, r9d=7, r10d=8, r11d=9, r12d=10, r13d=11, r14d=12, r15d=13
    // XMM: xmm0=14 .. xmm15=29

    static constexpr int REG_RAX = 0;
    static constexpr int REG_RBX = 1;
    static constexpr int REG_RCX = 2;
    static constexpr int REG_RDX = 3;
    static constexpr int REG_RSI = 4;
    static constexpr int REG_RDI = 5;
    static constexpr int REG_R8  = 6;
    static constexpr int REG_R9  = 7;
    static constexpr int REG_R10 = 8;
    static constexpr int REG_R11 = 9;
    static constexpr int REG_R12 = 10;
    static constexpr int REG_R13 = 11;
    static constexpr int REG_R14 = 12;
    static constexpr int REG_R15 = 13;
    static constexpr int REG_XMM0 = 14;

    static constexpr int GP_ARG_REGS[6] = { REG_RDI, REG_RSI, REG_RDX, REG_RCX, REG_R8, REG_R9 };
    static constexpr int SSE_ARG_REGS[8] = { REG_XMM0, REG_XMM0+1, REG_XMM0+2, REG_XMM0+3,
                                              REG_XMM0+4, REG_XMM0+5, REG_XMM0+6, REG_XMM0+7 };
};
