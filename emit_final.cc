#include "emit_final.h"
#include "backend_pipeline.h"
#include "abi.h"
#include <cstdio>
#include <cstring>
#include <vector>
#include <map>
#include <set>

// Map physical register ID (from MFRegisterAllocator) → 64-bit assembly name
static const char* preg_name_64_by_id(int id) {
    static const char* names[] = {
        "%rax", "%rbx", "%rcx", "%rdx", "%rsi", "%rdi",
        "%r8",  "%r9",  "%r10", "%r11", "%r12", "%r13", "%r14", "%r15",
        "%xmm0", "%xmm1", "%xmm2", "%xmm3", "%xmm4", "%xmm5",
        "%xmm6", "%xmm7", "%xmm8", "%xmm9", "%xmm10", "%xmm11",
        "%xmm12", "%xmm13", "%xmm14", "%xmm15"
    };
    if (id >= 0 && id < 30) return names[id];
    return "%rax";
}

// Map physical register ID → 32-bit assembly name
static const char* preg_name_32_by_id(int id) {
    static const char* names[] = {
        "%eax", "%ebx", "%ecx", "%edx", "%esi", "%edi",
        "%r8d", "%r9d", "%r10d", "%r11d", "%r12d", "%r13d", "%r14d", "%r15d",
        "%xmm0", "%xmm1", "%xmm2", "%xmm3", "%xmm4", "%xmm5",
        "%xmm6", "%xmm7", "%xmm8", "%xmm9", "%xmm10", "%xmm11",
        "%xmm12", "%xmm13", "%xmm14", "%xmm15"
    };
    if (id >= 0 && id < 30) return names[id];
    return "%eax";
}

static const char* jcc_name(CC cc) {
    switch (cc) {
    case CC_LT: return "jl";
    case CC_LE: return "jle";
    case CC_GT: return "jg";
    case CC_GE: return "jge";
    case CC_EQ: return "je";
    case CC_NE: return "jne";
    }
    return "je";
}

// Unsigned condition codes for float comparisons (after ucomiss/ucomisd)
static const char* jcc_name_unsigned(CC cc) {
    switch (cc) {
    case CC_LT: return "jb";   // CF=1
    case CC_LE: return "jbe";  // CF=1 or ZF=1
    case CC_GT: return "ja";   // CF=0 and ZF=0
    case CC_GE: return "jae";  // CF=0
    case CC_EQ: return "je";   // ZF=1
    case CC_NE: return "jne";  // ZF=0
    }
    return "je";
}

// SETcc instruction names
static const char* setcc_name(CC cc) {
    switch (cc) {
    case CC_LT: return "setl";
    case CC_LE: return "setle";
    case CC_GT: return "setg";
    case CC_GE: return "setge";
    case CC_EQ: return "sete";
    case CC_NE: return "setne";
    }
    return "sete";
}

static const char* preg_name(int r) {
    if (r < 0) return "?";
    static const char* names[] = {
        "%eax", "%ebx", "%ecx", "%edx",
        "%esi", "%edi", "%r8d", "%r9d", "%r10d", "%r11d",
        "%r12d", "%r13d", "%r14d", "%r15d"
    };
    if (r < 14) return names[r];
    return "?";
}

static const char* preg_name_64(int r) {
    if (r < 0) return "?";
    static const char* names[] = {
        "%rax", "%rbx", "%rcx", "%rdx",
        "%rsi", "%rdi", "%r8", "%r9", "%r10", "%r11",
        "%r12", "%r13", "%r14", "%r15"
    };
    if (r < 14) return names[r];
    return "?";
}

static const char* xmm_name(int r) {
    // XMM registers are at indices 14-29
    static const char* names[] = {
        "%xmm0", "%xmm1", "%xmm2", "%xmm3",
        "%xmm4", "%xmm5", "%xmm6", "%xmm7",
        "%xmm8", "%xmm9", "%xmm10", "%xmm11",
        "%xmm12", "%xmm13", "%xmm14", "%xmm15"
    };
    if (r >= 14 && r < 30) return names[r - 14];
    return "%xmm0";
}

static bool is_xmm_reg(int r) {
    return r >= 14 && r < 30;
}

// Spill slot offset: 8 bytes per slot to accommodate 64-bit pointers
static int spill_offset(int slot, int var_stack) {
    return -(var_stack + (slot + 1) * 8);
}

void emit_final_assembly(MachineFunction &mf, MFRegisterAllocator *ra, TargetABI *abi) {
    // Find variable stack size from prologue
    int var_stack = 0;
    for (size_t i = 0; i < mf.insns.size(); i++) {
        if (mf.insns[i].op == MOP_PROLOGUE) {
            var_stack = (int)mf.insns[i].imm;
            break;
        }
    }

    // Pre-pass: identify pointer-sized virtual registers
    // LEA and ADD_SCALED produce 64-bit pointer values.
    // Propagate through MOV_REG chains.
    std::set<int> ptr_vregs;
    for (size_t i = 0; i < mf.insns.size(); i++) {
        MInsn &insn = mf.insns[i];
        if (insn.op == MOP_LEA || insn.op == MOP_ADD_SCALED) {
            if (insn.vd >= 0) ptr_vregs.insert(insn.vd);
        }
    }
    // Propagate: if any src is pointer-sized, dst is too.
    // Runs multiple rounds until fixedpoint.
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn &insn = mf.insns[i];
            if (insn.vd >= 0 && !ptr_vregs.count(insn.vd)) {
                bool src_is_ptr = false;
                // vs[0] of indirect ops is always a pointer
                if ((insn.op == MOP_LOAD_IND || insn.op == MOP_STORE_IND) && insn.vs[0] >= 0) {
                    ptr_vregs.insert(insn.vs[0]);
                    src_is_ptr = true;
                }
                // Any op with pointer-sized source produces pointer-sized result
                if (insn.op == MOP_MOV_REG || insn.op == MOP_ADD || insn.op == MOP_SUB
                    || insn.op == MOP_MUL || insn.op == MOP_LOAD || insn.op == MOP_LEA
                    || insn.op == MOP_ADD_SCALED) {
                    if (insn.vs[0] >= 0 && ptr_vregs.count(insn.vs[0])) src_is_ptr = true;
                    if (insn.vs[1] >= 0 && ptr_vregs.count(insn.vs[1])) src_is_ptr = true;
                }
                if (src_is_ptr) {
                    ptr_vregs.insert(insn.vd);
                    changed = true;
                }
            }
            // Also: if dst is pointer-sized, propagate to src via MOV_REG
            // (handles coalesced MOV_REG where STORE sees original src vreg)
            if (insn.op == MOP_MOV_REG && insn.vd >= 0 && ptr_vregs.count(insn.vd)) {
                if (insn.vs[0] >= 0 && !ptr_vregs.count(insn.vs[0])) {
                    ptr_vregs.insert(insn.vs[0]);
                    changed = true;
                }
            }
        }
    }
    // Set ptr_sz flag on ALL insns that touch pointer-sized vregs
    for (size_t i = 0; i < mf.insns.size(); i++) {
        MInsn &insn = mf.insns[i];
        if (insn.vd >= 0 && ptr_vregs.count(insn.vd)) insn.ptr_sz = true;
        if (insn.vs[0] >= 0 && ptr_vregs.count(insn.vs[0])) insn.ptr_sz = true;
        if (insn.vs[1] >= 0 && ptr_vregs.count(insn.vs[1])) insn.ptr_sz = true;
    }
    // Track stack slots that hold pointer-sized values
    // A STORE with ptr_sz or from a pointer vreg marks its fp_offset as pointer-sized
    std::set<int> ptr_slots;
    for (size_t i = 0; i < mf.insns.size(); i++) {
        MInsn &insn = mf.insns[i];
        if (insn.op == MOP_STORE && insn.fp_offset != 0) {
            if (insn.ptr_sz || (insn.vs[0] >= 0 && ptr_vregs.count(insn.vs[0])))
                ptr_slots.insert(insn.fp_offset);
        }
    }
    // Mark LOAD/MOP_STORE from pointer slots as ptr_sz
    for (size_t i = 0; i < mf.insns.size(); i++) {
        MInsn &insn = mf.insns[i];
        if ((insn.op == MOP_LOAD || insn.op == MOP_STORE) && insn.fp_offset != 0) {
            if (ptr_slots.count(insn.fp_offset))
                insn.ptr_sz = true;
        }
    }

    // If RA ran and assigned physical registers, use them.
    // Otherwise fall back to stack-slot-per-vreg mode.
    bool use_ra = false;
    for (size_t i = 0; i < mf.insns.size(); i++) {
        if (mf.insns[i].pd >= 0) { use_ra = true; break; }
    }

    if (use_ra && ra) {
        // RA mode: use physical registers assigned by RA
        // Spilled vregs use spill slots above variable area

        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn &insn = mf.insns[i];

            // Helper: load vreg to %eax (handles spill)
            auto load_eax = [&](int vreg) {
                if (insn.ps[0] >= 0 && vreg == insn.vs[0]) {
                    if (ra->is_spilled(vreg)) {
                        printf("    movl %d(%%rbp), %%eax\n",
                               spill_offset(ra->get_spill_slot(vreg), var_stack));
                    } else if (ra->get_preg(vreg) != 0) { // 0 = %eax
                        printf("    movl %s, %%eax\n", preg_name(ra->get_preg(vreg)));
                    }
                } else if (insn.ps[1] >= 0 && vreg == insn.vs[1]) {
                    if (ra->is_spilled(vreg)) {
                        printf("    movl %d(%%rbp), %%eax\n",
                               spill_offset(ra->get_spill_slot(vreg), var_stack));
                    } else if (ra->get_preg(vreg) != 0) {
                        printf("    movl %s, %%eax\n", preg_name(ra->get_preg(vreg)));
                    }
                } else {
                    // No physical reg info, use spill slot
                    if (ra->is_spilled(vreg)) {
                        printf("    movl %d(%%rbp), %%eax\n",
                               spill_offset(ra->get_spill_slot(vreg), var_stack));
                    }
                }
            };

            switch (insn.op) {
            case MOP_PROLOGUE: {
                int total = var_stack + ra->stack_slots() * 8;
                const auto &cs_regs = abi ? abi->callee_saved_regs() : std::vector<int>();
                int callee_save = (int)cs_regs.size() * 8;
                total = total + callee_save;
                total = (total + 15) & ~15;
                printf("    .text\n");
                printf("    .globl %s\n", mf.func_name.c_str());
                printf("%s:\n", mf.func_name.c_str());
                printf("    pushq %%rbp\n");
                printf("    movq %%rsp, %%rbp\n");
                for (int reg : cs_regs)
                    printf("    pushq %s\n", preg_name_64_by_id(reg));
                if (total > 0)
                    printf("    subq $%d, %%rsp\n", total);
                break;
            }

            case MOP_MOV_IMM:
                printf("    movl $%lld, %s\n", (long long)insn.imm,
                       preg_name(insn.pd >= 0 ? insn.pd : 0));
                // Spill if needed
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movl %s, %d(%%rbp)\n",
                           preg_name(insn.pd >= 0 ? insn.pd : 0),
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;

            case MOP_MOV_REG: {
                bool sz64 = insn.ptr_sz;
                const char* mn = sz64 ? "movq" : "movl";
                auto pn = [&](int r) -> const char* { return sz64 ? preg_name_64(r) : preg_name(r); };
                if (insn.abi_reg == ABI_GP_ARG) {
                    // Callee loads param from ABI GP register to vreg
                    const char* src = sz64 ? preg_name_64_by_id(insn.abi_index)
                                           : preg_name_32_by_id(insn.abi_index);
                    const char* dst = pn(insn.pd >= 0 ? insn.pd : 0);
                    printf("    %s %s, %s\n", mn, src, dst);
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    %s %s, %d(%%rbp)\n", mn, dst,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                } else if (insn.abi_reg == ABI_RETURN_GP) {
                    if (insn.vs[0] >= 0) {
                        // Return: move source into return register (%rax)
                        const char* ret = pn(0);
                        if (ra->is_spilled(insn.vs[0])) {
                            printf("    %s %d(%%rbp), %s\n", mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), ret);
                        } else if (insn.ps[0] >= 0 && insn.ps[0] != 0) {
                            printf("    %s %s, %s\n", mn, pn(insn.ps[0]), ret);
                        }
                    } else {
                        // Capture return: move %rax to assigned register
                        if (insn.pd >= 0 && insn.pd != 0)
                            printf("    %s %s, %s\n", mn, pn(0), pn(insn.pd));
                        if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                            printf("    %s %s, %d(%%rbp)\n", mn,
                                   pn(insn.pd >= 0 ? insn.pd : 0),
                                   spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                        }
                    }
                } else {
                    // Regular move
                    const char* src = pn(insn.ps[0] >= 0 ? insn.ps[0] : 0);
                    const char* dst = pn(insn.pd >= 0 ? insn.pd : 0);
                    if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                        printf("    %s %d(%%rbp), %s\n", mn,
                               spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                    } else if (strcmp(src, dst) != 0) {
                        printf("    %s %s, %s\n", mn, src, dst);
                    }
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    %s %s, %d(%%rbp)\n", mn,
                               dst, spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                }
                break;
            }

            case MOP_LOAD: {
                bool sz64 = insn.ptr_sz;
                const char* mn = sz64 ? "movq" : "movl";
                if (insn.pd >= 0) {
                    const char* dst = sz64 ? preg_name_64(insn.pd) : preg_name(insn.pd);
                    printf("    %s %d(%%rbp), %s\n", mn, insn.fp_offset, dst);
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    %s %s, %d(%%rbp)\n", mn, dst,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                } else {
                    const char* dst = sz64 ? "%rax" : "%eax";
                    printf("    %s %d(%%rbp), %s\n", mn, insn.fp_offset, dst);
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    %s %s, %d(%%rbp)\n", mn, dst,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                }
                break;
            }

            case MOP_STORE: {
                bool sz64 = insn.ptr_sz;
                const char* mn = sz64 ? "movq" : "movl";
                const char* eax = sz64 ? "%rax" : "%eax";
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), eax);
                    printf("    %s %s, %d(%%rbp)\n", mn, eax, insn.fp_offset);
                } else if (insn.ps[0] >= 0) {
                    const char* src = sz64 ? preg_name_64(insn.ps[0]) : preg_name(insn.ps[0]);
                    printf("    %s %s, %d(%%rbp)\n", mn, src, insn.fp_offset);
                } else {
                    printf("    %s %s, %d(%%rbp)\n", mn, eax, insn.fp_offset);
                }
                break;
            }

            case MOP_ADD: {
                bool sz64 = insn.ptr_sz;
                const char* mn = sz64 ? "addq" : "addl";
                const char* dst = sz64 ? preg_name_64(insn.pd >= 0 ? insn.pd : 0)
                                       : preg_name(insn.pd >= 0 ? insn.pd : 0);
                auto pn = [&](int r) -> const char* {
                    return sz64 ? preg_name_64(r) : preg_name(r);
                };
                // Load vs[0] into dst
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", sz64 ? "movq" : "movl",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    %s %s, %s\n", sz64 ? "movq" : "movl", pn(insn.ps[0]), dst);
                }
                // Add vs[1]
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0 && insn.ps[1] != insn.pd) {
                    printf("    %s %s, %s\n", mn, pn(insn.ps[1]), dst);
                } else if (insn.ps[1] >= 0 && insn.ps[1] == insn.pd) {
                    printf("    %s %s, %s\n", mn, pn(insn.ps[1]), dst);
                }
                // Spill result if needed
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", sz64 ? "movq" : "movl", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_SUB: {
                bool sz64 = insn.ptr_sz;
                const char* mn = sz64 ? "subq" : "subl";
                const char* dst = sz64 ? preg_name_64(insn.pd >= 0 ? insn.pd : 0)
                                       : preg_name(insn.pd >= 0 ? insn.pd : 0);
                auto pn = [&](int r) -> const char* {
                    return sz64 ? preg_name_64(r) : preg_name(r);
                };
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", sz64 ? "movq" : "movl",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    %s %s, %s\n", sz64 ? "movq" : "movl", pn(insn.ps[0]), dst);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0) {
                    printf("    %s %s, %s\n", mn, pn(insn.ps[1]), dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", sz64 ? "movq" : "movl", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_MUL: {
                bool sz64 = insn.ptr_sz;
                const char* mn = sz64 ? "imulq" : "imull";
                const char* dst = sz64 ? preg_name_64(insn.pd >= 0 ? insn.pd : 0)
                                       : preg_name(insn.pd >= 0 ? insn.pd : 0);
                auto pn = [&](int r) -> const char* {
                    return sz64 ? preg_name_64(r) : preg_name(r);
                };
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", sz64 ? "movq" : "movl",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    %s %s, %s\n", sz64 ? "movq" : "movl", pn(insn.ps[0]), dst);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0) {
                    printf("    %s %s, %s\n", mn, pn(insn.ps[1]), dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", sz64 ? "movq" : "movl", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_DIV: {
                // idivl always uses %eax/%edx/%ecx
                // Load dividend (vs[0]) into %eax
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movl %d(%%rbp), %%eax\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                } else if (insn.ps[0] >= 0 && insn.ps[0] != 0) {
                    printf("    movl %s, %%eax\n", preg_name(insn.ps[0]));
                }
                printf("    cdq\n");
                // Load divisor (vs[1]) into %ecx
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    movl %d(%%rbp), %%ecx\n",
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack));
                } else if (insn.ps[1] >= 0 && insn.ps[1] != 2) { // 2=%ecx
                    printf("    movl %s, %%ecx\n", preg_name(insn.ps[1]));
                }
                printf("    idivl %%ecx\n");
                // Result in %eax, move to assigned reg
                if (insn.pd >= 0 && insn.pd != 0) {
                    printf("    movl %%eax, %s\n", preg_name(insn.pd));
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movl %%eax, %d(%%rbp)\n",
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_AND:
            case MOP_OR:
            case MOP_XOR: {
                const char *op_mn = (insn.op == MOP_AND) ? "andl" :
                                    (insn.op == MOP_OR) ? "orl" : "xorl";
                const char *dst = preg_name(insn.pd >= 0 ? insn.pd : 0);
                const char *src0 = preg_name(insn.ps[0] >= 0 ? insn.ps[0] : 0);
                const char *src1 = preg_name(insn.ps[1] >= 0 ? insn.ps[1] : 0);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movl %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0) {
                    if (strcmp(src0, dst) != 0)
                        printf("    movl %s, %s\n", src0, dst);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n", op_mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0) {
                    printf("    %s %s, %s\n", op_mn, src1, dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movl %s, %d(%%rbp)\n", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_SHL:
            case MOP_SHR: {
                const char *op_mn = (insn.op == MOP_SHL) ? "shll" : "shrl";
                int dst_preg = insn.pd >= 0 ? insn.pd : 0;
                // When dst is %ecx, use %eax as temp to avoid clobbering shift amount
                if (dst_preg == 2) {
                    // Load value into %eax
                    if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                        printf("    movl %d(%%rbp), %%eax\n",
                               spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                    } else if (insn.ps[0] >= 0 && insn.ps[0] != 0) {
                        printf("    movl %s, %%eax\n", preg_name(insn.ps[0]));
                    }
                    // Load shift amount into %ecx
                    if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                        printf("    movl %d(%%rbp), %%ecx\n",
                               spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack));
                    } else if (insn.ps[1] >= 0 && insn.ps[1] != 2) {
                        printf("    movl %s, %%ecx\n", preg_name(insn.ps[1]));
                    }
                    // Shift %eax by %cl
                    printf("    %s %%cl, %%eax\n", op_mn);
                    // Move result to %ecx (destination)
                    printf("    movl %%eax, %%ecx\n");
                } else {
                    // Load shift amount into %ecx FIRST
                    if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                        printf("    movl %d(%%rbp), %%ecx\n",
                               spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack));
                    } else if (insn.ps[1] >= 0 && insn.ps[1] != 2) {
                        printf("    movl %s, %%ecx\n", preg_name(insn.ps[1]));
                    }
                    // Then load value into destination
                    const char *dst = preg_name(dst_preg);
                    if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                        printf("    movl %d(%%rbp), %s\n",
                               spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                    } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                        printf("    movl %s, %s\n", preg_name(insn.ps[0]), dst);
                    }
                    printf("    %s %%cl, %s\n", op_mn, dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movl %s, %d(%%rbp)\n", preg_name(dst_preg),
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_NOT: {
                const char *dst = preg_name(insn.pd >= 0 ? insn.pd : 0);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movl %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    movl %s, %s\n", preg_name(insn.ps[0]), dst);
                }
                printf("    notl %s\n", dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movl %s, %d(%%rbp)\n", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_CMP: {
                bool sz64 = insn.ptr_sz;
                const char* mn = sz64 ? "movq" : "movl";
                auto pn = [&](int r) -> const char* {
                    return sz64 ? preg_name_64(r) : preg_name(r);
                };
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), pn(2));
                } else if (insn.ps[0] >= 0) {
                    printf("    %s %s, %s\n", mn, pn(insn.ps[0]), pn(2));
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), pn(0));
                } else if (insn.ps[1] >= 0) {
                    printf("    %s %s, %s\n", mn, pn(insn.ps[1]), pn(0));
                }
                printf("    %s %s, %s\n", sz64 ? "cmpq" : "cmpl", pn(0), pn(2));
                break;
            }

            case MOP_SETCC: {
                // SETcc: set byte to 0/1 based on flags, then zero-extend
                const char *dst = preg_name(insn.pd >= 0 ? insn.pd : 0);
                printf("    %s %%al\n", setcc_name(insn.cc));
                printf("    movzbl %%al, %s\n", dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movl %s, %d(%%rbp)\n", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_JCC:
                printf("    %s %s\n", insn.is_fp ? jcc_name_unsigned(insn.cc) : jcc_name(insn.cc),
                       insn.label ? insn.label : "?");
                break;

            case MOP_JMP:
                printf("    jmp %s\n", insn.label ? insn.label : "?");
                break;

            case MOP_LABEL:
                printf("%s:\n", insn.label ? insn.label : "?");
                break;

            case MOP_CDQ:
                printf("    cdq\n");
                break;

            case MOP_CALL:
                printf("    call %s\n", insn.label ? insn.label : "?");
                break;

            case MOP_SET_ARG: {
                // Move vreg to ABI integer argument register
                // insn.imm = physical register ID (from TargetABI::assign_arg)
                const char *dst = preg_name_64_by_id((int)insn.imm);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movq %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0) {
                    const char *src = preg_name_64(insn.ps[0]);
                    if (strcmp(src, dst) != 0)
                        printf("    movq %s, %s\n", src, dst);
                }
                break;
            }

            case MOP_SET_FARG: {
                // Move vreg to ABI float argument register
                // insn.imm = physical register ID (from TargetABI::assign_arg)
                const char *dst = preg_name_64_by_id((int)insn.imm);
                const char *mn = insn.is_double ? "movsd" : "movss";
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0) {
                    const char *src = xmm_name(insn.ps[0]);
                    if (strcmp(src, dst) != 0)
                        printf("    %s %s, %s\n", mn, src, dst);
                }
                break;
            }

            case MOP_LEAVE: {
                const auto &cs_regs = abi ? abi->callee_saved_regs() : std::vector<int>();
                for (int i = (int)cs_regs.size() - 1; i >= 0; i--)
                    printf("    popq %s\n", preg_name_64_by_id(cs_regs[i]));
                printf("    leave\n");
                printf("    ret\n");
                break;
            }

            case MOP_NEG:
            case MOP_PUSH:
            case MOP_RET:
            case MOP_NOP:
                break;

            case MOP_ASM:
                if (insn.label) {
                    // Strip surrounding quotes from template string
                    const char *s = insn.label;
                    int len = strlen(s);
                    if (len >= 2 && s[0] == '"' && s[len-1] == '"') {
                        s++;
                        len -= 2;
                    }
                    printf("    %.*s\n", len, s);
                }
                break;

            case MOP_LOAD_IND: {
                // Indirect load: vd = [vs[0]]
                // Base pointer is always 64-bit; loaded value may be 32 or 64 bit
                const char *src = preg_name_64(insn.ps[0] >= 0 ? insn.ps[0] : 0);
                bool dst64 = insn.vd >= 0 && ptr_vregs.count(insn.vd);
                const char *dst = dst64 ? preg_name_64(insn.pd >= 0 ? insn.pd : 0)
                                        : preg_name(insn.pd >= 0 ? insn.pd : 0);
                const char *ld = dst64 ? "movq" : "movl";
                // Load base pointer (always 64-bit) if spilled
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movq %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), src);
                }
                printf("    %s (%s), %s\n", ld, src, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", ld, dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_STORE_IND: {
                // Indirect store: [vs[0]] = vs[1]
                // Base pointer is always 64-bit; stored value may be 32 or 64 bit
                const char *base = preg_name_64(insn.ps[0] >= 0 ? insn.ps[0] : 0);
                bool val64 = insn.vs[1] >= 0 && ptr_vregs.count(insn.vs[1]);
                const char *val = val64 ? preg_name_64(insn.ps[1] >= 0 ? insn.ps[1] : 0)
                                        : preg_name(insn.ps[1] >= 0 ? insn.ps[1] : 0);
                const char *st = val64 ? "movq" : "movl";
                // Load base pointer (always 64-bit) if spilled
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movq %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), base);
                }
                // Load value to store if spilled
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    const char *tmp = val64 ? "%rcx" : "%ecx";
                    printf("    %s %d(%%rbp), %s\n", st,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), tmp);
                    val = tmp;
                }
                printf("    %s %s, (%s)\n", st, val, base);
                break;
            }

            case MOP_LEA: {
                // leaq offset(%rbp), %dst
                const char *dst = preg_name_64(insn.pd >= 0 ? insn.pd : 0);
                printf("    leaq %d(%%rbp), %s\n", insn.fp_offset, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movq %s, %d(%%rbp)\n",
                           dst, spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_ADD_SCALED: {
                // vd = vs[0] + vs[1] * scale
                const char *base = preg_name_64(insn.ps[0] >= 0 ? insn.ps[0] : 0);
                const char *idx = preg_name_64(insn.ps[1] >= 0 ? insn.ps[1] : 0);
                const char *dst = preg_name_64(insn.pd >= 0 ? insn.pd : 0);
                int sc = insn.scale > 0 ? insn.scale : 1;
                printf("    leaq (%s,%s,%d), %s\n", base, idx, sc, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movq %s, %d(%%rbp)\n",
                           dst, spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_LOAD_GLOBAL: {
                // vd = [global_label] — RIP-relative load
                bool sz64 = insn.ptr_sz;
                const char *dst = sz64 ? preg_name_64(insn.pd >= 0 ? insn.pd : 0)
                                       : preg_name(insn.pd >= 0 ? insn.pd : 0);
                const char *name = insn.label ? insn.label : "unknown";
                printf("    %s %s(%%rip), %s\n", sz64 ? "movq" : "movl", name, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", sz64 ? "movq" : "movl", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_STORE_GLOBAL: {
                // [global_label] = vs[0] — RIP-relative store
                bool sz64 = insn.ptr_sz;
                const char *src = sz64 ? preg_name_64(insn.ps[0] >= 0 ? insn.ps[0] : 0)
                                       : preg_name(insn.ps[0] >= 0 ? insn.ps[0] : 0);
                const char *name = insn.label ? insn.label : "unknown";
                printf("    %s %s, %s(%%rip)\n", sz64 ? "movq" : "movl", src, name);
                break;
            }

            // ── Floating-point (SSE) instructions ──────────────────────

            case MOP_FMOV_IMM: {
                // Load float/double immediate from constant pool
                const char *dst = xmm_name(insn.pd >= 0 ? insn.pd : 14);
                const char *mn = insn.is_double ? "movsd" : "movss";
                // We need to emit the constant in .rodata and load it
                // For simplicity, use a .LC label approach
                static int lc_counter = 0;
                int lc = lc_counter++;
                printf("    .section .rodata\n");
                printf("    .align %d\n", insn.is_double ? 8 : 4);
                printf(".LC%d:\n", lc);
                if (insn.is_double) {
                    double d;
                    memcpy(&d, &insn.imm, sizeof(double));
                    printf("    .quad %lld\n", (long long)insn.imm);
                } else {
                    float f;
                    double d;
                    memcpy(&d, &insn.imm, sizeof(double));
                    f = (float)d;
                    int bits;
                    memcpy(&bits, &f, sizeof(int));
                    printf("    .long %d\n", bits);
                }
                printf("    .text\n");
                printf("    %s .LC%d(%%rip), %s\n", mn, lc, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", mn, dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_FMOV_REG: {
                const char *mn = insn.is_double ? "movsd" : "movss";
                if (insn.abi_reg == ABI_SSE_ARG) {
                    // Callee loads param from ABI XMM register
                    const char* src = xmm_name(insn.abi_index);
                    const char* dst = xmm_name(insn.pd >= 0 ? insn.pd : 14);
                    printf("    %s %s, %s\n", mn, src, dst);
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    %s %s, %d(%%rbp)\n", mn, dst,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                } else if (insn.abi_reg == ABI_RETURN_SSE) {
                    if (insn.vs[0] >= 0) {
                        // Return: move source into %xmm0
                        if (ra->is_spilled(insn.vs[0])) {
                            printf("    %s %d(%%rbp), %%xmm0\n", mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                        } else if (insn.ps[0] >= 0 && insn.ps[0] != 14) {
                            printf("    %s %s, %%xmm0\n", mn, xmm_name(insn.ps[0]));
                        }
                    } else {
                        // Capture return: move %xmm0 to assigned register
                        const char* dst = xmm_name(insn.pd >= 0 ? insn.pd : 14);
                        if (insn.pd >= 0 && insn.pd != 14)
                            printf("    %s %%xmm0, %s\n", mn, dst);
                        if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                            printf("    %s %s, %d(%%rbp)\n", mn, dst,
                                   spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                        }
                    }
                } else {
                    const char *src = xmm_name(insn.ps[0] >= 0 ? insn.ps[0] : 14);
                    const char *dst = xmm_name(insn.pd >= 0 ? insn.pd : 14);
                    if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                        printf("    %s %d(%%rbp), %s\n", mn,
                               spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                    } else if (strcmp(src, dst) != 0) {
                        printf("    %s %s, %s\n", mn, src, dst);
                    }
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    %s %s, %d(%%rbp)\n", mn, dst,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                }
                break;
            }

            case MOP_FADD: {
                const char *dst = xmm_name(insn.pd >= 0 ? insn.pd : 14);
                const char *mn = insn.is_double ? "addsd" : "addss";
                // Load vs[0] into dst
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n",
                           insn.is_double ? "movsd" : "movss",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    %s %s, %s\n",
                           insn.is_double ? "movsd" : "movss",
                           xmm_name(insn.ps[0]), dst);
                }
                // Add vs[1]
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0) {
                    printf("    %s %s, %s\n", mn, xmm_name(insn.ps[1]), dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n",
                           insn.is_double ? "movsd" : "movss", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_FSUB: {
                const char *dst = xmm_name(insn.pd >= 0 ? insn.pd : 14);
                const char *mn = insn.is_double ? "subsd" : "subss";
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n",
                           insn.is_double ? "movsd" : "movss",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    %s %s, %s\n",
                           insn.is_double ? "movsd" : "movss",
                           xmm_name(insn.ps[0]), dst);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0) {
                    printf("    %s %s, %s\n", mn, xmm_name(insn.ps[1]), dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n",
                           insn.is_double ? "movsd" : "movss", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_FMUL: {
                const char *dst = xmm_name(insn.pd >= 0 ? insn.pd : 14);
                const char *mn = insn.is_double ? "mulsd" : "mulss";
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n",
                           insn.is_double ? "movsd" : "movss",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    %s %s, %s\n",
                           insn.is_double ? "movsd" : "movss",
                           xmm_name(insn.ps[0]), dst);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0) {
                    printf("    %s %s, %s\n", mn, xmm_name(insn.ps[1]), dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n",
                           insn.is_double ? "movsd" : "movss", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_FDIV: {
                const char *dst = xmm_name(insn.pd >= 0 ? insn.pd : 14);
                const char *mn = insn.is_double ? "divsd" : "divss";
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n",
                           insn.is_double ? "movsd" : "movss",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    %s %s, %s\n",
                           insn.is_double ? "movsd" : "movss",
                           xmm_name(insn.ps[0]), dst);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0) {
                    printf("    %s %s, %s\n", mn, xmm_name(insn.ps[1]), dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n",
                           insn.is_double ? "movsd" : "movss", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_FNEG: {
                const char *dst = xmm_name(insn.pd >= 0 ? insn.pd : 14);
                const char *src = xmm_name(insn.ps[0] >= 0 ? insn.ps[0] : 14);
                // Negate: xor with sign bit mask
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n",
                           insn.is_double ? "movsd" : "movss",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    %s %s, %s\n",
                           insn.is_double ? "movsd" : "movss", src, dst);
                }
                // Use xorpd/xorps with sign-bit mask
                static int neg_lc = 0;
                int lc = neg_lc++;
                printf("    .section .rodata\n");
                printf("    .align %d\n", insn.is_double ? 16 : 16);
                printf(".LCNEG%d:\n", lc);
                if (insn.is_double) {
                    printf("    .quad 0x8000000000000000\n");
                    printf("    .quad 0\n");
                } else {
                    printf("    .long 0x80000000\n");
                    printf("    .long 0\n");
                    printf("    .long 0\n");
                    printf("    .long 0\n");
                }
                printf("    .text\n");
                if (insn.is_double) {
                    printf("    movdqu .LCNEG%d(%%rip), %%xmm15\n", lc);
                    printf("    xorpd %%xmm15, %s\n", dst);
                } else {
                    printf("    movdqu .LCNEG%d(%%rip), %%xmm15\n", lc);
                    printf("    xorps %%xmm15, %s\n", dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n",
                           insn.is_double ? "movsd" : "movss", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_FLOAD: {
                const char *dst = xmm_name(insn.pd >= 0 ? insn.pd : 14);
                const char *mn = insn.is_double ? "movsd" : "movss";
                printf("    %s %d(%%rbp), %s\n", mn, insn.fp_offset, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", mn, dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_FSTORE: {
                const char *src = xmm_name(insn.ps[0] >= 0 ? insn.ps[0] : 14);
                const char *mn = insn.is_double ? "movsd" : "movss";
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), src);
                }
                printf("    %s %s, %d(%%rbp)\n", mn, src, insn.fp_offset);
                break;
            }

            case MOP_I2F: {
                // cvtsi2ss/cvtsi2sd int → float
                const char *dst = xmm_name(insn.pd >= 0 ? insn.pd : 14);
                const char *mn = insn.is_double ? "cvtsi2sd" : "cvtsi2ss";
                const char *src = "%eax";
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movl %d(%%rbp), %%eax\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                } else if (insn.ps[0] >= 0) {
                    src = preg_name(insn.ps[0]);
                }
                printf("    %s %s, %s\n", mn, src, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n",
                           insn.is_double ? "movsd" : "movss", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_F2I: {
                // cvttss2si/cvttsd2si float → int (truncating)
                const char *dst = "%eax";
                const char *src = xmm_name(insn.ps[0] >= 0 ? insn.ps[0] : 14);
                const char *mn = insn.is_double ? "cvttsd2si" : "cvttss2si";
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %%xmm15\n",
                           insn.is_double ? "movsd" : "movss",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                    src = "%xmm15";
                }
                printf("    %s %s, %%eax\n", mn, src);
                if (insn.pd >= 0 && insn.pd != 0) {
                    printf("    movl %%eax, %s\n", preg_name(insn.pd));
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movl %%eax, %d(%%rbp)\n",
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_F2F: {
                // float ↔ double conversion
                const char *src = xmm_name(insn.ps[0] >= 0 ? insn.ps[0] : 14);
                const char *dst = xmm_name(insn.pd >= 0 ? insn.pd : 14);
                if (insn.is_double) {
                    // float → double: cvtss2sd
                    if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                        printf("    movss %d(%%rbp), %s\n",
                               spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                        printf("    cvtss2sd %s, %s\n", dst, dst);
                    } else {
                        printf("    cvtss2sd %s, %s\n", src, dst);
                    }
                } else {
                    // double → float: cvtsd2ss
                    if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                        printf("    movsd %d(%%rbp), %s\n",
                               spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                        printf("    cvtsd2ss %s, %s\n", dst, dst);
                    } else {
                        printf("    cvtsd2ss %s, %s\n", src, dst);
                    }
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n",
                           insn.is_double ? "movsd" : "movss", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_FCMP: {
                const char *src0 = xmm_name(insn.ps[0] >= 0 ? insn.ps[0] : 14);
                const char *src1 = xmm_name(insn.ps[1] >= 0 ? insn.ps[1] : 14);
                const char *mn = insn.is_double ? "ucomisd" : "ucomiss";
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n",
                           insn.is_double ? "movsd" : "movss",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), src0);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n",
                           insn.is_double ? "movsd" : "movss",
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), src1);
                }
                printf("    %s %s, %s\n", mn, src1, src0);
                break;
            }

            case MOP_FLOAD_IND: {
                const char *base = preg_name_64(insn.ps[0] >= 0 ? insn.ps[0] : 0);
                const char *dst = xmm_name(insn.pd >= 0 ? insn.pd : 14);
                const char *mn = insn.is_double ? "movsd" : "movss";
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movq %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), base);
                }
                printf("    %s (%s), %s\n", mn, base, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", mn, dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_FSTORE_IND: {
                const char *base = preg_name_64(insn.ps[0] >= 0 ? insn.ps[0] : 0);
                const char *val = xmm_name(insn.ps[1] >= 0 ? insn.ps[1] : 14);
                const char *mn = insn.is_double ? "movsd" : "movss";
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movq %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), base);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %%xmm15\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack));
                    val = "%xmm15";
                }
                printf("    %s %s, (%s)\n", mn, val, base);
                break;
            }

            }
        }
    } else {
        // Fallback: fixed-register mode with per-vreg stack slots
        fprintf(stderr, "[emit_final] WARNING: RA did not assign physical registers, using fallback stack mode\n");
        std::map<int, int> vreg_slot;
        int next_slot = -(var_stack + 4);

        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn &insn = mf.insns[i];
            if (insn.vd >= 0 && vreg_slot.find(insn.vd) == vreg_slot.end()) {
                int sz = insn.ptr_sz ? 8 : 4;
                // Align
                next_slot &= ~(sz - 1);
                next_slot -= sz;
                vreg_slot[insn.vd] = next_slot;
            }
        }

        int vreg_stack = -(next_slot + 4) - var_stack;

        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn &insn = mf.insns[i];

            switch (insn.op) {
            case MOP_PROLOGUE: {
                int total = var_stack + vreg_stack;
                const auto &cs_regs = abi ? abi->callee_saved_regs() : std::vector<int>();
                int callee_save = (int)cs_regs.size() * 8;
                total = total + callee_save;
                total = (total + 15) & ~15;
                printf("    .text\n");
                printf("    .globl %s\n", mf.func_name.c_str());
                printf("%s:\n", mf.func_name.c_str());
                printf("    pushq %%rbp\n");
                printf("    movq %%rsp, %%rbp\n");
                for (int reg : cs_regs)
                    printf("    pushq %s\n", preg_name_64_by_id(reg));
                if (total > 0)
                    printf("    subq $%d, %%rsp\n", total);
                break;
            }

            case MOP_MOV_IMM:
                printf("    movl $%lld, %%eax\n", (long long)insn.imm);
                if (insn.vd >= 0)
                    printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;

            case MOP_MOV_REG: {
                bool sz64 = insn.ptr_sz;
                const char* mn = sz64 ? "movq" : "movl";
                const char* r0 = sz64 ? "%rax" : "%eax";
                if (insn.abi_reg == ABI_GP_ARG) {
                    // Callee loads param from ABI GP register
                    const char* src = sz64 ? preg_name_64_by_id(insn.abi_index)
                                           : preg_name_32_by_id(insn.abi_index);
                    printf("    %s %s, %d(%%rbp)\n", mn, src, vreg_slot[insn.vd]);
                } else if (insn.abi_reg == ABI_RETURN_GP) {
                    if (insn.vs[0] >= 0) {
                        // Return: move source into %rax
                        printf("    %s %d(%%rbp), %s\n", mn, vreg_slot[insn.vs[0]], r0);
                    } else {
                        // Capture return: move %rax to stack
                        if (insn.vd >= 0)
                            printf("    %s %s, %d(%%rbp)\n", mn, r0, vreg_slot[insn.vd]);
                    }
                } else if (insn.vs[0] == -2) {
                    if (insn.vd >= 0)
                        printf("    %s %s, %d(%%rbp)\n", mn, r0, vreg_slot[insn.vd]);
                } else {
                    if (insn.vs[0] >= 0)
                        printf("    %s %d(%%rbp), %s\n", mn, vreg_slot[insn.vs[0]], r0);
                    if (insn.vd >= 0)
                        printf("    %s %s, %d(%%rbp)\n", mn, r0, vreg_slot[insn.vd]);
                }
                break;
            }

            case MOP_LOAD: {
                bool sz64 = insn.ptr_sz;
                const char* mn = sz64 ? "movq" : "movl";
                const char* r0 = sz64 ? "%rax" : "%eax";
                printf("    %s %d(%%rbp), %s\n", mn, insn.fp_offset, r0);
                if (insn.vd >= 0)
                    printf("    %s %s, %d(%%rbp)\n", mn, r0, vreg_slot[insn.vd]);
                break;
            }

            case MOP_STORE: {
                bool sz64 = insn.ptr_sz;
                const char* mn = sz64 ? "movq" : "movl";
                const char* r0 = sz64 ? "%rax" : "%eax";
                if (insn.vs[0] >= 0)
                    printf("    %s %d(%%rbp), %s\n", mn, vreg_slot[insn.vs[0]], r0);
                printf("    %s %s, %d(%%rbp)\n", mn, r0, insn.fp_offset);
                break;
            }

            case MOP_ADD: {
                bool sz64 = insn.ptr_sz;
                const char* mn = sz64 ? "addq" : "addl";
                const char* r0 = sz64 ? "%rax" : "%eax";
                const char* ld = sz64 ? "movq" : "movl";
                printf("    %s %d(%%rbp), %s\n", ld, vreg_slot[insn.vs[0]], r0);
                printf("    %s %d(%%rbp), %s\n", mn, vreg_slot[insn.vs[1]], r0);
                printf("    %s %s, %d(%%rbp)\n", ld, r0, vreg_slot[insn.vd]);
                break;
            }

            case MOP_SUB: {
                bool sz64 = insn.ptr_sz;
                const char* mn = sz64 ? "subq" : "subl";
                const char* r0 = sz64 ? "%rax" : "%eax";
                const char* ld = sz64 ? "movq" : "movl";
                printf("    %s %d(%%rbp), %s\n", ld, vreg_slot[insn.vs[0]], r0);
                printf("    %s %d(%%rbp), %s\n", mn, vreg_slot[insn.vs[1]], r0);
                printf("    %s %s, %d(%%rbp)\n", ld, r0, vreg_slot[insn.vd]);
                break;
            }

            case MOP_MUL: {
                bool sz64 = insn.ptr_sz;
                const char* mn = sz64 ? "imulq" : "imull";
                const char* r0 = sz64 ? "%rax" : "%eax";
                const char* ld = sz64 ? "movq" : "movl";
                printf("    %s %d(%%rbp), %s\n", ld, vreg_slot[insn.vs[0]], r0);
                printf("    %s %d(%%rbp), %s\n", mn, vreg_slot[insn.vs[1]], r0);
                printf("    %s %s, %d(%%rbp)\n", ld, r0, vreg_slot[insn.vd]);
                break;
            }

            case MOP_DIV:
                printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                printf("    cdq\n");
                printf("    movl %d(%%rbp), %%ecx\n", vreg_slot[insn.vs[1]]);
                printf("    idivl %%ecx\n");
                printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;

            case MOP_AND:
            case MOP_OR:
            case MOP_XOR: {
                const char *op_mn = (insn.op == MOP_AND) ? "andl" :
                                    (insn.op == MOP_OR) ? "orl" : "xorl";
                printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                printf("    %s %d(%%rbp), %%eax\n", op_mn, vreg_slot[insn.vs[1]]);
                printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;
            }

            case MOP_SHL:
            case MOP_SHR: {
                const char *op_mn = (insn.op == MOP_SHL) ? "shll" : "shrl";
                // Load shift amount into %ecx FIRST, then value into %eax
                printf("    movl %d(%%rbp), %%ecx\n", vreg_slot[insn.vs[1]]);
                printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                printf("    %s %%cl, %%eax\n", op_mn);
                printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;
            }

            case MOP_NOT:
                printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                printf("    notl %%eax\n");
                printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;

            case MOP_NEG:
                printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                printf("    negl %%eax\n");
                printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;

            case MOP_CMP:
                printf("    movl %d(%%rbp), %%ecx\n", vreg_slot[insn.vs[0]]);
                printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[1]]);
                printf("    cmpl %%eax, %%ecx\n");
                break;

            case MOP_SETCC:
                printf("    %s %%al\n", setcc_name(insn.cc));
                printf("    movzbl %%al, %%eax\n");
                if (insn.vd >= 0)
                    printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;

            case MOP_JCC:
                printf("    %s %s\n", insn.is_fp ? jcc_name_unsigned(insn.cc) : jcc_name(insn.cc),
                       insn.label ? insn.label : "?");
                break;

            case MOP_JMP:
                printf("    jmp %s\n", insn.label ? insn.label : "?");
                break;

            case MOP_LABEL:
                printf("%s:\n", insn.label ? insn.label : "?");
                break;

            case MOP_CDQ:
                printf("    cdq\n");
                break;

            case MOP_PUSH:
                if (insn.vs[0] >= 0)
                    printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                printf("    pushq %%rax\n");
                break;

            case MOP_CALL:
                printf("    call %s\n", insn.label ? insn.label : "?");
                break;

            case MOP_SET_ARG: {
                // Move vreg to ABI integer argument register
                const char *dst = preg_name_64_by_id((int)insn.imm);
                if (insn.vs[0] >= 0)
                    printf("    movq %d(%%rbp), %s\n", vreg_slot[insn.vs[0]], dst);
                break;
            }

            case MOP_SET_FARG: {
                // Move vreg to ABI float argument register
                const char *dst = preg_name_64_by_id((int)insn.imm);
                const char *mn = insn.is_double ? "movsd" : "movss";
                if (insn.vs[0] >= 0)
                    printf("    %s %d(%%rbp), %s\n", mn, vreg_slot[insn.vs[0]], dst);
                break;
            }

            case MOP_RET:
                break;

            case MOP_LEAVE: {
                const auto &cs_regs = abi ? abi->callee_saved_regs() : std::vector<int>();
                for (int i = (int)cs_regs.size() - 1; i >= 0; i--)
                    printf("    popq %s\n", preg_name_64_by_id(cs_regs[i]));
                printf("    leave\n");
                printf("    ret\n");
                break;
            }

            case MOP_NOP:
                break;

            case MOP_ASM:
                if (insn.label) {
                    // Strip surrounding quotes from template string
                    const char *s = insn.label;
                    int len = strlen(s);
                    if (len >= 2 && s[0] == '"' && s[len-1] == '"') {
                        s++;
                        len -= 2;
                    }
                    printf("    %.*s\n", len, s);
                }
                break;

            case MOP_LOAD_IND: {
                // Indirect load: vd = [vs[0]]
                // Load base pointer to %rax (64-bit), then dereference
                if (insn.vs[0] >= 0)
                    printf("    movq %d(%%rbp), %%rax\n", vreg_slot[insn.vs[0]]);
                printf("    movl (%%rax), %%eax\n");
                if (insn.vd >= 0)
                    printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;
            }

            case MOP_STORE_IND: {
                // Indirect store: [vs[0]] = vs[1]
                if (insn.vs[0] >= 0)
                    printf("    movq %d(%%rbp), %%rax\n", vreg_slot[insn.vs[0]]);
                if (insn.vs[1] >= 0)
                    printf("    movl %d(%%rbp), %%ecx\n", vreg_slot[insn.vs[1]]);
                printf("    movl %%ecx, (%%rax)\n");
                break;
            }

            case MOP_LEA: {
                // leaq offset(%rbp), %rax
                printf("    leaq %d(%%rbp), %%rax\n", insn.fp_offset);
                if (insn.vd >= 0)
                    printf("    movq %%rax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;
            }

            case MOP_LOAD_GLOBAL: {
                bool sz64 = insn.ptr_sz;
                const char *name = insn.label ? insn.label : "unknown";
                const char *tmp = sz64 ? "%rax" : "%eax";
                printf("    %s %s(%%rip), %s\n", sz64 ? "movq" : "movl", name, tmp);
                if (insn.vd >= 0)
                    printf("    %s %s, %d(%%rbp)\n", sz64 ? "movq" : "movl", tmp, vreg_slot[insn.vd]);
                break;
            }

            case MOP_STORE_GLOBAL: {
                bool sz64 = insn.ptr_sz;
                const char *name = insn.label ? insn.label : "unknown";
                const char *tmp = sz64 ? "%rax" : "%eax";
                if (insn.vs[0] >= 0)
                    printf("    %s %d(%%rbp), %s\n", sz64 ? "movq" : "movl", vreg_slot[insn.vs[0]], tmp);
                printf("    %s %s, %s(%%rip)\n", sz64 ? "movq" : "movl", tmp, name);
                break;
            }

            case MOP_ADD_SCALED: {
                // vd = vs[0] + vs[1] * scale
                if (insn.vs[0] >= 0)
                    printf("    movq %d(%%rbp), %%rax\n", vreg_slot[insn.vs[0]]);
                if (insn.vs[1] >= 0)
                    printf("    movq %d(%%rbp), %%rcx\n", vreg_slot[insn.vs[1]]);
                int sc = insn.scale > 0 ? insn.scale : 1;
                printf("    leaq (%%rax,%%rcx,%d), %%rax\n", sc);
                if (insn.vd >= 0)
                    printf("    movq %%rax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;
            }

            // ── Floating-point (SSE) instructions — fallback mode ─────

            case MOP_FMOV_IMM: {
                const char *mn = insn.is_double ? "movsd" : "movss";
                static int lc_counter_fb = 0;
                int lc = lc_counter_fb++;
                printf("    .section .rodata\n");
                printf("    .align %d\n", insn.is_double ? 8 : 4);
                printf(".LC%d:\n", lc);
                if (insn.is_double) {
                    printf("    .quad %lld\n", (long long)insn.imm);
                } else {
                    float f;
                    double d;
                    memcpy(&d, &insn.imm, sizeof(double));
                    f = (float)d;
                    int bits;
                    memcpy(&bits, &f, sizeof(int));
                    printf("    .long %d\n", bits);
                }
                printf("    .text\n");
                printf("    %s .LC%d(%%rip), %%xmm0\n", mn, lc);
                if (insn.vd >= 0)
                    printf("    %s %%xmm0, %d(%%rbp)\n", mn, vreg_slot[insn.vd]);
                break;
            }

            case MOP_FMOV_REG: {
                const char *mn = insn.is_double ? "movsd" : "movss";
                if (insn.abi_reg == ABI_SSE_ARG) {
                    // Callee loads param from ABI XMM register
                    const char* src = preg_name_64_by_id(insn.abi_index);
                    printf("    %s %s, %d(%%rbp)\n", mn, src, vreg_slot[insn.vd]);
                } else if (insn.abi_reg == ABI_RETURN_SSE) {
                    if (insn.vs[0] >= 0) {
                        // Return: move source into %xmm0
                        printf("    %s %d(%%rbp), %%xmm0\n", mn, vreg_slot[insn.vs[0]]);
                    } else {
                        // Capture return: move %xmm0 to stack
                        if (insn.vd >= 0)
                            printf("    %s %%xmm0, %d(%%rbp)\n", mn, vreg_slot[insn.vd]);
                    }
                } else {
                    if (insn.vs[0] >= 0)
                        printf("    %s %d(%%rbp), %%xmm0\n", mn, vreg_slot[insn.vs[0]]);
                    if (insn.vd >= 0)
                        printf("    %s %%xmm0, %d(%%rbp)\n", mn, vreg_slot[insn.vd]);
                }
                break;
            }

            case MOP_FADD: {
                const char *mn = insn.is_double ? "addsd" : "addss";
                const char *ld = insn.is_double ? "movsd" : "movss";
                printf("    %s %d(%%rbp), %%xmm0\n", ld, vreg_slot[insn.vs[0]]);
                printf("    %s %d(%%rbp), %%xmm0\n", mn, vreg_slot[insn.vs[1]]);
                printf("    %s %%xmm0, %d(%%rbp)\n", ld, vreg_slot[insn.vd]);
                break;
            }

            case MOP_FSUB: {
                const char *mn = insn.is_double ? "subsd" : "subss";
                const char *ld = insn.is_double ? "movsd" : "movss";
                printf("    %s %d(%%rbp), %%xmm0\n", ld, vreg_slot[insn.vs[0]]);
                printf("    %s %d(%%rbp), %%xmm0\n", mn, vreg_slot[insn.vs[1]]);
                printf("    %s %%xmm0, %d(%%rbp)\n", ld, vreg_slot[insn.vd]);
                break;
            }

            case MOP_FMUL: {
                const char *mn = insn.is_double ? "mulsd" : "mulss";
                const char *ld = insn.is_double ? "movsd" : "movss";
                printf("    %s %d(%%rbp), %%xmm0\n", ld, vreg_slot[insn.vs[0]]);
                printf("    %s %d(%%rbp), %%xmm0\n", mn, vreg_slot[insn.vs[1]]);
                printf("    %s %%xmm0, %d(%%rbp)\n", ld, vreg_slot[insn.vd]);
                break;
            }

            case MOP_FDIV: {
                const char *mn = insn.is_double ? "divsd" : "divss";
                const char *ld = insn.is_double ? "movsd" : "movss";
                printf("    %s %d(%%rbp), %%xmm0\n", ld, vreg_slot[insn.vs[0]]);
                printf("    %s %d(%%rbp), %%xmm0\n", mn, vreg_slot[insn.vs[1]]);
                printf("    %s %%xmm0, %d(%%rbp)\n", ld, vreg_slot[insn.vd]);
                break;
            }

            case MOP_FNEG: {
                const char *ld = insn.is_double ? "movsd" : "movss";
                printf("    %s %d(%%rbp), %%xmm0\n", ld, vreg_slot[insn.vs[0]]);
                // Negate using xorps/xorpd with sign-bit mask
                static int neg_lc_fb = 0;
                int lc = neg_lc_fb++;
                printf("    .section .rodata\n");
                printf("    .align 16\n");
                printf(".LCNEG%d:\n", lc);
                if (insn.is_double) {
                    printf("    .quad 0x8000000000000000\n");
                    printf("    .quad 0\n");
                } else {
                    printf("    .long 0x80000000\n");
                    printf("    .long 0\n");
                    printf("    .long 0\n");
                    printf("    .long 0\n");
                }
                printf("    .text\n");
                if (insn.is_double) {
                    printf("    movdqu .LCNEG%d(%%rip), %%xmm1\n", lc);
                    printf("    xorpd %%xmm1, %%xmm0\n");
                } else {
                    printf("    movdqu .LCNEG%d(%%rip), %%xmm1\n", lc);
                    printf("    xorps %%xmm1, %%xmm0\n");
                }
                printf("    %s %%xmm0, %d(%%rbp)\n", ld, vreg_slot[insn.vd]);
                break;
            }

            case MOP_FLOAD: {
                const char *mn = insn.is_double ? "movsd" : "movss";
                printf("    %s %d(%%rbp), %%xmm0\n", mn, insn.fp_offset);
                if (insn.vd >= 0)
                    printf("    %s %%xmm0, %d(%%rbp)\n", mn, vreg_slot[insn.vd]);
                break;
            }

            case MOP_FSTORE: {
                const char *mn = insn.is_double ? "movsd" : "movss";
                if (insn.vs[0] >= 0)
                    printf("    %s %d(%%rbp), %%xmm0\n", mn, vreg_slot[insn.vs[0]]);
                printf("    %s %%xmm0, %d(%%rbp)\n", mn, insn.fp_offset);
                break;
            }

            case MOP_I2F: {
                const char *mn = insn.is_double ? "cvtsi2sd" : "cvtsi2ss";
                const char *st = insn.is_double ? "movsd" : "movss";
                if (insn.vs[0] >= 0)
                    printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                printf("    %s %%eax, %%xmm0\n", mn);
                if (insn.vd >= 0)
                    printf("    %s %%xmm0, %d(%%rbp)\n", st, vreg_slot[insn.vd]);
                break;
            }

            case MOP_F2I: {
                const char *mn = insn.is_double ? "cvttsd2si" : "cvttss2si";
                const char *ld = insn.is_double ? "movsd" : "movss";
                if (insn.vs[0] >= 0)
                    printf("    %s %d(%%rbp), %%xmm0\n", ld, vreg_slot[insn.vs[0]]);
                printf("    %s %%xmm0, %%eax\n", mn);
                if (insn.vd >= 0)
                    printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;
            }

            case MOP_F2F: {
                if (insn.is_double) {
                    // float → double
                    if (insn.vs[0] >= 0)
                        printf("    movss %d(%%rbp), %%xmm0\n", vreg_slot[insn.vs[0]]);
                    printf("    cvtss2sd %%xmm0, %%xmm0\n");
                    if (insn.vd >= 0)
                        printf("    movsd %%xmm0, %d(%%rbp)\n", vreg_slot[insn.vd]);
                } else {
                    // double → float
                    if (insn.vs[0] >= 0)
                        printf("    movsd %d(%%rbp), %%xmm0\n", vreg_slot[insn.vs[0]]);
                    printf("    cvtsd2ss %%xmm0, %%xmm0\n");
                    if (insn.vd >= 0)
                        printf("    movss %%xmm0, %d(%%rbp)\n", vreg_slot[insn.vd]);
                }
                break;
            }

            case MOP_FCMP: {
                const char *mn = insn.is_double ? "ucomisd" : "ucomiss";
                const char *ld = insn.is_double ? "movsd" : "movss";
                if (insn.vs[0] >= 0)
                    printf("    %s %d(%%rbp), %%xmm0\n", ld, vreg_slot[insn.vs[0]]);
                if (insn.vs[1] >= 0)
                    printf("    %s %d(%%rbp), %%xmm1\n", ld, vreg_slot[insn.vs[1]]);
                printf("    %s %%xmm1, %%xmm0\n", mn);
                break;
            }

            case MOP_FLOAD_IND: {
                const char *mn = insn.is_double ? "movsd" : "movss";
                if (insn.vs[0] >= 0)
                    printf("    movq %d(%%rbp), %%rax\n", vreg_slot[insn.vs[0]]);
                printf("    %s (%%rax), %%xmm0\n", mn);
                if (insn.vd >= 0)
                    printf("    %s %%xmm0, %d(%%rbp)\n", mn, vreg_slot[insn.vd]);
                break;
            }

            case MOP_FSTORE_IND: {
                const char *mn = insn.is_double ? "movsd" : "movss";
                if (insn.vs[0] >= 0)
                    printf("    movq %d(%%rbp), %%rax\n", vreg_slot[insn.vs[0]]);
                if (insn.vs[1] >= 0)
                    printf("    %s %d(%%rbp), %%xmm0\n", mn, vreg_slot[insn.vs[1]]);
                printf("    %s %%xmm0, (%%rax)\n", mn);
                break;
            }
            }
        }
    }
}

// ── X86_64Emitter (concrete CodeEmitter for backend_pipeline) ───────

class X86_64Emitter : public CodeEmitter {
public:
    void emit(MachineFunction &mf, MFRegisterAllocator *ra) override {
        emit_final_assembly(mf, ra, abi_);
    }
    const char *name() const override { return "x86-64"; }
};

CodeEmitter* create_emitter(EmitterType type) {
    switch (type) {
    case EMITTER_X86_64:
    default:
        return new X86_64Emitter();
    }
}
