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
    case CC_B:  return "jb";
    case CC_BE: return "jbe";
    case CC_A:  return "ja";
    case CC_AE: return "jae";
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
    case CC_B:  return "jb";
    case CC_BE: return "jbe";
    case CC_A:  return "ja";
    case CC_AE: return "jae";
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
    case CC_B:  return "setb";
    case CC_BE: return "setbe";
    case CC_A:  return "seta";
    case CC_AE: return "setae";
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

// 8-bit register names (al, bl, cl, dl, sil, dil, r8b, ...)
static const char* preg_name_8(int r) {
    if (r < 0) return "?";
    static const char* names[] = {
        "%al", "%bl", "%cl", "%dl",
        "%sil", "%dil", "%r8b", "%r9b", "%r10b", "%r11b",
        "%r12b", "%r13b", "%r14b", "%r15b"
    };
    if (r < 14) return names[r];
    return "?";
}

// 16-bit register names (ax, bx, cx, dx, si, di, r8w, ...)
static const char* preg_name_16(int r) {
    if (r < 0) return "?";
    static const char* names[] = {
        "%ax", "%bx", "%cx", "%dx",
        "%si", "%di", "%r8w", "%r9w", "%r10w", "%r11w",
        "%r12w", "%r13w", "%r14w", "%r15w"
    };
    if (r < 14) return names[r];
    return "?";
}

// Get register name by operand size
static const char* preg_name_by_size(int r, int size) {
    switch (size) {
    case 1: return preg_name_8(r);
    case 2: return preg_name_16(r);
    case 4: return preg_name(r);
    case 8: return preg_name_64(r);
    default: return preg_name(r);
    }
}

// Get mov mnemonic by operand size
static const char* mov_mnemonic(int size) {
    switch (size) {
    case 1: return "movb";
    case 2: return "movw";
    case 4: return "movl";
    case 8: return "movq";
    default: return "movl";
    }
}

// Get sign/zero extension mov mnemonic: src_size → dst_size (both registers)
static const char* movsx_mnemonic(int src_size, int dst_size) {
    if (src_size == 1 && dst_size == 8) return "movsbq";
    if (src_size == 1 && dst_size == 4) return "movsbl";
    if (src_size == 2 && dst_size == 8) return "movswq";
    if (src_size == 2 && dst_size == 4) return "movswl";
    if (src_size == 4 && dst_size == 8) return "movslq";
    return "movl"; // fallback
}

static const char* movzx_mnemonic(int src_size, int dst_size) {
    if (src_size == 1 && dst_size == 8) return "movzbq";
    if (src_size == 1 && dst_size == 4) return "movzbl";
    if (src_size == 2 && dst_size == 8) return "movzwq";
    if (src_size == 2 && dst_size == 4) return "movzwl";
    return "movl"; // fallback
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
        if (insn.op == MOP_LEA || insn.op == MOP_ADD_SCALED || insn.ptr_sz) {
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
                // vs[0] of indirect ops is always a pointer (mark the base)
                if ((insn.op == MOP_LOAD_IND || insn.op == MOP_STORE_IND) && insn.vs[0] >= 0) {
                    if (!ptr_vregs.count(insn.vs[0])) {
                        ptr_vregs.insert(insn.vs[0]);
                        changed = true;
                    }
                    // LOAD_IND result is only pointer-sized if explicitly marked
                    if (insn.op == MOP_LOAD_IND && (insn.ptr_sz || insn.op_size == 8))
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
    // Demand-driven: if a vreg is used as base of LOAD_IND/STORE_IND, it's a pointer.
    // Propagate backwards: if a LOAD_IND produces a vreg that is later used as
    // a LOAD_IND/STORE_IND base, then the LOAD_IND result is a pointer.
    changed = true;
    while (changed) {
        changed = false;
        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn &insn = mf.insns[i];
            if (insn.vd >= 0 && ptr_vregs.count(insn.vd) && !insn.ptr_sz) {
                insn.ptr_sz = true;
                if (insn.op == MOP_MOV_REG && insn.vs[0] >= 0 && !ptr_vregs.count(insn.vs[0])) {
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
                int frame = var_stack + ra->stack_slots() * 8;
                const auto &cs_regs = abi ? abi->callee_saved_regs() : std::vector<int>();
                int callee_save = (int)cs_regs.size() * 8;
                int total_below_rbp = frame + callee_save;
                total_below_rbp = (total_below_rbp + 15) & ~15;
                int subq_amount = total_below_rbp - callee_save;
                // Emit string pool in .rodata
                if (!mf.string_pool.empty()) {
                    printf("    .section .rodata\n");
                    for (auto &sp : mf.string_pool) {
                        printf("%s:\n", sp.first.c_str());
                        printf("    .string \"%s\"\n", sp.second.c_str());
                    }
                }
                printf("    .text\n");
                if (!mf.is_static)
                    printf("    .globl %s\n", mf.func_name.c_str());
                printf("%s:\n", mf.func_name.c_str());
                printf("    pushq %%rbp\n");
                printf("    movq %%rsp, %%rbp\n");
                for (int reg : cs_regs)
                    printf("    pushq %s\n", preg_name_64_by_id(reg));
                if (subq_amount > 0)
                    printf("    subq $%d, %%rsp\n", subq_amount);
                break;
            }

            case MOP_MOV_IMM: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                if (sz < 8 && (insn.imm > INT32_MAX || insn.imm < INT32_MIN))
                    sz = 8;
                int dreg = insn.pd >= 0 ? insn.pd : 0;
                if (sz == 8 && (insn.imm > INT32_MAX || insn.imm < INT32_MIN)) {
                    printf("    movabsq $%lld, %s\n", (long long)insn.imm,
                           preg_name_by_size(dreg, 8));
                } else if (sz == 8) {
                    printf("    movq $%lld, %s\n", (long long)insn.imm,
                           preg_name_by_size(dreg, 8));
                } else {
                    const char *mn = mov_mnemonic(sz);
                    const char *dst = preg_name_by_size(dreg, sz);
                    printf("    %s $%lld, %s\n", mn, (long long)insn.imm, dst);
                }
                // Spill if needed
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    const char *mn8 = mov_mnemonic(sz);
                    printf("    %s %s, %d(%%rbp)\n", mn8,
                           preg_name_by_size(dreg, sz),
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_MOV_REG: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                const char* mn = mov_mnemonic(sz);
                auto pn = [&](int r) -> const char* { return preg_name_by_size(r, sz); };
                if (insn.abi_reg == ABI_GP_ARG) {
                    // Callee loads param from ABI GP register to vreg
                    const char* src = (sz == 8) ? preg_name_64_by_id(insn.abi_index)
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
                    if (insn.src_size > 0 && insn.src_size < sz) {
                        // Widening conversion (e.g., char→short, int→long)
                        int dreg = insn.pd >= 0 ? insn.pd : 0;
                        if (insn.is_unsigned && insn.src_size == 4 && sz == 8) {
                            // unsigned int→long: movl %eax, %eax auto-zero-extends to %rax
                            if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                                printf("    movl %d(%%rbp), %s\n",
                                       spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack),
                                       preg_name_by_size(dreg, 4));
                            } else {
                                int sreg = insn.ps[0] >= 0 ? insn.ps[0] : 0;
                                if (sreg != dreg)
                                    printf("    movl %s, %s\n",
                                           preg_name_by_size(sreg, 4), preg_name_by_size(dreg, 4));
                            }
                        } else {
                            int ext_sz = (sz < 4) ? 4 : sz;
                            const char* dst_ext = preg_name_by_size(dreg, ext_sz);
                            if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                                const char *ext = insn.is_unsigned
                                    ? movzx_mnemonic(insn.src_size, ext_sz)
                                    : movsx_mnemonic(insn.src_size, ext_sz);
                                printf("    %s %d(%%rbp), %s\n", ext,
                                       spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack),
                                       dst_ext);
                            } else {
                                int sreg = insn.ps[0] >= 0 ? insn.ps[0] : 0;
                                const char *ext = insn.is_unsigned
                                    ? movzx_mnemonic(insn.src_size, ext_sz)
                                    : movsx_mnemonic(insn.src_size, ext_sz);
                                printf("    %s %s, %s\n", ext,
                                       preg_name_by_size(sreg, insn.src_size), dst_ext);
                            }
                        }
                        if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                            printf("    %s %s, %d(%%rbp)\n", mov_mnemonic(sz),
                                   preg_name_by_size(dreg, sz),
                                   spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                        }
                    } else if (sz <= 2) {
                        const char* ext_mn = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                        const char* src_narrow = preg_name_by_size(insn.ps[0] >= 0 ? insn.ps[0] : 0, sz);
                        const char* dst32 = preg_name_by_size(insn.pd >= 0 ? insn.pd : 0, 4);
                        if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                            printf("    %s %d(%%rbp), %s\n", ext_mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst32);
                        } else {
                            printf("    %s %s, %s\n", ext_mn, src_narrow, dst32);
                        }
                        if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                            printf("    movl %s, %d(%%rbp)\n", dst32,
                                   spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                        }
                    } else {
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
                }
                break;
            }

            case MOP_LOAD: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                if (sz <= 2) {
                    const char* mn = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                    int preg_d = insn.pd >= 0 ? insn.pd : 0;
                    const char* dst = preg_name_by_size(preg_d, 4);
                    printf("    %s %d(%%rbp), %s\n", mn, insn.fp_offset, dst);
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    movl %s, %d(%%rbp)\n", dst,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                } else {
                    const char* mn = mov_mnemonic(sz);
                    int preg_d = insn.pd >= 0 ? insn.pd : 0;
                    const char* dst = preg_name_by_size(preg_d, sz);
                    printf("    %s %d(%%rbp), %s\n", mn, insn.fp_offset, dst);
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    %s %s, %d(%%rbp)\n", mn, dst,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                }
                break;
            }

            case MOP_STORE: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                const char* mn = mov_mnemonic(sz);
                const char* eax = preg_name_by_size(0, sz);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), eax);
                    printf("    %s %s, %d(%%rbp)\n", mn, eax, insn.fp_offset);
                } else if (insn.ps[0] >= 0) {
                    const char* src = preg_name_by_size(insn.ps[0], sz);
                    printf("    %s %s, %d(%%rbp)\n", mn, src, insn.fp_offset);
                } else {
                    printf("    %s %s, %d(%%rbp)\n", mn, eax, insn.fp_offset);
                }
                break;
            }

            case MOP_ADD: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                const char* add_mn = sz == 8 ? "addq" : sz == 2 ? "addw" : sz == 1 ? "addb" : "addl";
                const char* mov_mn = mov_mnemonic(sz);
                const char* dst = preg_name_by_size(insn.pd >= 0 ? insn.pd : 0, sz);
                auto pn = [&](int r) -> const char* { return preg_name_by_size(r, sz); };
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mov_mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    %s %s, %s\n", mov_mn, pn(insn.ps[0]), dst);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n", add_mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0) {
                    printf("    %s %s, %s\n", add_mn, pn(insn.ps[1]), dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", mov_mn, dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_SUB: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                const char* sub_mn = sz == 8 ? "subq" : sz == 2 ? "subw" : sz == 1 ? "subb" : "subl";
                const char* mov_mn = mov_mnemonic(sz);
                const char* dst = preg_name_by_size(insn.pd >= 0 ? insn.pd : 0, sz);
                auto pn = [&](int r) -> const char* { return preg_name_by_size(r, sz); };
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mov_mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    %s %s, %s\n", mov_mn, pn(insn.ps[0]), dst);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n", sub_mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0) {
                    printf("    %s %s, %s\n", sub_mn, pn(insn.ps[1]), dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", mov_mn, dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_MUL: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                if (sz < 4) sz = 4;
                const char* mul_mn = sz == 8 ? "imulq" : "imull";
                const char* mov_mn = mov_mnemonic(sz);
                const char* dst = preg_name_by_size(insn.pd >= 0 ? insn.pd : 0, sz);
                auto pn = [&](int r) -> const char* { return preg_name_by_size(r, sz); };
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mov_mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    %s %s, %s\n", mov_mn, pn(insn.ps[0]), dst);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n", mul_mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0) {
                    printf("    %s %s, %s\n", mul_mn, pn(insn.ps[1]), dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", mov_mn, dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_DIV:
            case MOP_MOD: {
                // idiv/div uses hardware %eax:%edx. Preg numbering: 0=%rax 1=%rbx 2=%rcx 3=%rdx
                bool sz64 = insn.ptr_sz || (insn.op_size == 8);
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                // For sub-32-bit types, promote to 32-bit for the division
                int div_sz = (sz < 4) ? 4 : sz;
                const char* mov_mn = mov_mnemonic(sz);
                const char* eax = preg_name_by_size(0, div_sz);
                const char* edx = preg_name_by_size(3, div_sz);
                const char* ebx = preg_name_by_size(1, div_sz);
                const char* div_mn;
                if (insn.is_unsigned)
                    div_mn = sz64 ? "divq" : "divl";
                else
                    div_mn = sz64 ? "idivq" : "idivl";
                // Determine where dividend and divisor currently live
                bool div0_spilled = (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0]));
                bool div1_spilled = (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1]));
                int div0_preg = div0_spilled ? -1 : insn.ps[0];
                int div1_preg = div1_spilled ? -1 : insn.ps[1];
                // Detect cycle: dividend in ebx(1) and divisor in eax(0)
                bool div_cycle = (!div0_spilled && div0_preg == 1 &&
                                  !div1_spilled && div1_preg == 0);
                if (div_cycle) {
                    printf("    xchg%s %s, %s\n", sz64 ? "q" : "l", ebx, eax);
                } else {
                    // Move divisor out of eax/edx FIRST if needed (avoids clobber)
                    if (!div1_spilled && div1_preg == 0) {
                        printf("    %s %s, %s\n", mov_mnemonic(div_sz), eax, ebx);
                        div1_preg = 1;
                    } else if (!div1_spilled && div1_preg == 3) {
                        printf("    %s %s, %s\n", mov_mnemonic(div_sz), edx, ebx);
                        div1_preg = 1;
                    }
                    // Load dividend into %eax/%rax
                    if (div0_spilled) {
                        if (sz < 4) {
                            const char *ext_mn = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                            printf("    %s %d(%%rbp), %%eax\n", ext_mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                        } else {
                            printf("    %s %d(%%rbp), %s\n", mov_mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), eax);
                        }
                    } else if (div0_preg >= 0 && div0_preg != 0) {
                        if (sz < 4) {
                            const char *ext_mn = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                            printf("    %s %s, %%eax\n", ext_mn,
                                   preg_name_by_size(div0_preg, sz));
                        } else {
                            printf("    %s %s, %s\n", mov_mn,
                                   preg_name_by_size(div0_preg, sz), eax);
                        }
                    }
                }
                // Extend: sign-extend or zero-extend into %edx
                if (insn.is_unsigned)
                    printf("    %s\n", sz64 ? "xorq %rdx, %rdx" : "xorl %edx, %edx");
                else
                    printf("    %s\n", sz64 ? "cqo" : "cdq");
                // Load divisor into %ebx (skip if already handled above)
                if (!div_cycle && !(div1_preg == 1)) {
                    if (div1_spilled) {
                        if (sz < 4) {
                            const char *ext_mn = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                            printf("    %s %d(%%rbp), %%ebx\n", ext_mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack));
                        } else {
                            printf("    %s %d(%%rbp), %s\n", mov_mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), ebx);
                        }
                    } else if (div1_preg >= 0 && div1_preg != 1) {
                        if (sz < 4) {
                            const char *ext_mn = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                            printf("    %s %s, %%ebx\n", ext_mn,
                                   preg_name_by_size(div1_preg, sz));
                        } else {
                            printf("    %s %s, %s\n", mov_mn,
                                   preg_name_by_size(div1_preg, sz), ebx);
                        }
                    }
                }
                printf("    %s %s\n", div_mn, ebx);
                // Quotient in %eax (preg 0), remainder in %edx (preg 3)
                const char* result_reg = (insn.op == MOP_MOD) ? edx : eax;
                int result_preg = (insn.op == MOP_MOD) ? 3 : 0;
                if (insn.pd >= 0 && insn.pd != result_preg) {
                    printf("    %s %s, %s\n", mov_mnemonic(div_sz), result_reg,
                           preg_name_by_size(insn.pd, div_sz));
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", mov_mnemonic(div_sz), result_reg,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_AND:
            case MOP_OR:
            case MOP_XOR: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                const char *op_base = (insn.op == MOP_AND) ? "and" :
                                      (insn.op == MOP_OR) ? "or" : "xor";
                char op_buf[16]; snprintf(op_buf, sizeof(op_buf), "%s%s",
                    op_base, sz == 8 ? "q" : sz == 2 ? "w" : sz == 1 ? "b" : "l");
                const char *op_mn = op_buf;
                const char *mov_mn = mov_mnemonic(sz);
                const char *dst = preg_name_by_size(insn.pd >= 0 ? insn.pd : 0, sz);
                const char *src0 = preg_name_by_size(insn.ps[0] >= 0 ? insn.ps[0] : 0, sz);
                const char *src1 = preg_name_by_size(insn.ps[1] >= 0 ? insn.ps[1] : 0, sz);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mov_mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0) {
                    if (strcmp(src0, dst) != 0)
                        printf("    %s %s, %s\n", mov_mn, src0, dst);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %s\n", op_mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0) {
                    printf("    %s %s, %s\n", op_mn, src1, dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", mov_mn, dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_SHL:
            case MOP_SHR:
            case MOP_SAR: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                const char *sz_suffix = sz == 8 ? "q" : sz == 2 ? "w" : sz == 1 ? "b" : "l";
                char op_mn_buf[8];
                if (insn.op == MOP_SHL)
                    snprintf(op_mn_buf, sizeof(op_mn_buf), "shl%s", sz_suffix);
                else if (insn.op == MOP_SAR)
                    snprintf(op_mn_buf, sizeof(op_mn_buf), "sar%s", sz_suffix);
                else
                    snprintf(op_mn_buf, sizeof(op_mn_buf), "shr%s", sz_suffix);
                const char *op_mn = op_mn_buf;
                const char *mov_mn = mov_mnemonic(sz);
                int dst_preg = insn.pd >= 0 ? insn.pd : 0;
                const char *rax = preg_name_by_size(0, sz);
                // Shift needs: value in dst register, count in %cl (reg 2).
                // Must avoid clobbering one operand while moving the other.
                bool val_spilled = (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0]));
                bool shift_spilled = (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1]));
                int val_reg = val_spilled ? -1 : insn.ps[0];
                int shift_reg = shift_spilled ? -1 : insn.ps[1];

                if (dst_preg == 2) {
                    // Destination is %ecx — use %rax as temp for the shift
                    if (shift_spilled) {
                        if (val_spilled) {
                            printf("    %s %d(%%rbp), %s\n", mov_mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), rax);
                        } else if (val_reg != 0) {
                            printf("    %s %s, %s\n", mov_mn,
                                   preg_name_by_size(val_reg, sz), rax);
                        }
                        printf("    movl %d(%%rbp), %%ecx\n",
                               spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack));
                    } else if (shift_reg == 0) {
                        // Shift amount is in %rax — move it to %ecx BEFORE val goes to %rax
                        printf("    movl %%eax, %%ecx\n");
                        if (val_spilled) {
                            printf("    %s %d(%%rbp), %s\n", mov_mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), rax);
                        } else if (val_reg != 0) {
                            printf("    %s %s, %s\n", mov_mn,
                                   preg_name_by_size(val_reg, sz), rax);
                        }
                    } else {
                        // Shift not in %rax — safe to load val to %rax first
                        if (val_spilled) {
                            printf("    %s %d(%%rbp), %s\n", mov_mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), rax);
                        } else if (val_reg != 0) {
                            printf("    %s %s, %s\n", mov_mn,
                                   preg_name_by_size(val_reg, sz), rax);
                        }
                        if (shift_reg != 2) {
                            printf("    movl %s, %%ecx\n", preg_name(shift_reg));
                        }
                    }
                    if (insn.op == MOP_SAR && sz < 4) {
                        printf("    %s %s, %s\n", movsx_mnemonic(sz, 4),
                               preg_name_by_size(0, sz), preg_name_by_size(0, 4));
                        printf("    sarl %%cl, %%eax\n");
                    } else if (insn.op == MOP_SHR && sz < 4) {
                        printf("    %s %s, %s\n", movzx_mnemonic(sz, 4),
                               preg_name_by_size(0, sz), preg_name_by_size(0, 4));
                        printf("    shrl %%cl, %%eax\n");
                    } else {
                        printf("    %s %%cl, %s\n", op_mn, rax);
                    }
                    printf("    %s %s, %s\n", mov_mn, rax, preg_name_by_size(2, sz));
                } else {
                    const char *dst = preg_name_by_size(dst_preg, sz);
                    bool val_in_ecx = (val_reg == 2);
                    bool shift_in_dst = (shift_reg == dst_preg);

                    if (val_in_ecx && shift_in_dst) {
                        // Both conflict: val in %ecx, shift in dst
                        // Move val to dst first, then shift from stack or use xchg
                        printf("    %s %s, %s\n", mov_mn,
                               preg_name_by_size(2, sz), dst);
                        if (shift_spilled) {
                            printf("    movl %d(%%rbp), %%ecx\n",
                                   spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack));
                        } else {
                            // shift was in dst_preg, now clobbered. But RA
                            // shouldn't assign shift to dst_preg if val is in %ecx.
                            // If it does, we need a temp; for now handle the common case.
                            printf("    movl %s, %%ecx\n", preg_name(shift_reg));
                        }
                    } else if (val_in_ecx) {
                        // Val in %ecx — move it to dst before loading shift to %ecx
                        if (dst_preg != 2)
                            printf("    %s %s, %s\n", mov_mn,
                                   preg_name_by_size(2, sz), dst);
                        if (shift_spilled) {
                            printf("    movl %d(%%rbp), %%ecx\n",
                                   spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack));
                        } else if (shift_reg != 2) {
                            printf("    movl %s, %%ecx\n", preg_name(shift_reg));
                        }
                    } else {
                        // Load shift amount into %ecx FIRST
                        if (shift_spilled) {
                            printf("    movl %d(%%rbp), %%ecx\n",
                                   spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack));
                        } else if (shift_reg != 2) {
                            printf("    movl %s, %%ecx\n", preg_name(shift_reg));
                        }
                        // Then load value into destination
                        if (val_spilled) {
                            printf("    %s %d(%%rbp), %s\n", mov_mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                        } else if (val_reg != dst_preg) {
                            printf("    %s %s, %s\n", mov_mn,
                                   preg_name_by_size(val_reg, sz), dst);
                        }
                    }
                    if (insn.op == MOP_SAR && sz < 4) {
                        printf("    %s %s, %s\n", movsx_mnemonic(sz, 4),
                               dst, preg_name_by_size(dst_preg, 4));
                        printf("    sarl %%cl, %s\n", preg_name_by_size(dst_preg, 4));
                    } else if (insn.op == MOP_SHR && sz < 4) {
                        printf("    %s %s, %s\n", movzx_mnemonic(sz, 4),
                               dst, preg_name_by_size(dst_preg, 4));
                        printf("    shrl %%cl, %s\n", preg_name_by_size(dst_preg, 4));
                    } else {
                        printf("    %s %%cl, %s\n", op_mn, dst);
                    }
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", mov_mn,
                           preg_name_by_size(dst_preg, sz),
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_NOT: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                const char *mov_mn = mov_mnemonic(sz);
                char not_buf[16]; snprintf(not_buf, sizeof(not_buf), "not%s",
                    sz == 8 ? "q" : sz == 2 ? "w" : sz == 1 ? "b" : "l");
                const char *dst = preg_name_by_size(insn.pd >= 0 ? insn.pd : 0, sz);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mov_mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    %s %s, %s\n", mov_mn,
                           preg_name_by_size(insn.ps[0], sz), dst);
                }
                printf("    %s %s\n", not_buf, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", mov_mn, dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_CMP: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                const char* mn = mov_mnemonic(sz);
                char cmp_buf[16]; snprintf(cmp_buf, sizeof(cmp_buf), "cmp%s",
                    sz == 8 ? "q" : sz == 2 ? "w" : sz == 1 ? "b" : "l");
                auto pn = [&](int r) -> const char* { return preg_name_by_size(r, sz); };
                int r0 = -1, r1 = -1;
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), pn(2));
                    r0 = 2;
                } else if (insn.ps[0] >= 0) {
                    r0 = insn.ps[0];
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    int scratch = (r0 == 0) ? 2 : 0;
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), pn(scratch));
                    r1 = scratch;
                } else if (insn.ps[1] >= 0) {
                    r1 = insn.ps[1];
                }
                if (r0 >= 0 && r1 >= 0)
                    printf("    %s %s, %s\n", cmp_buf, pn(r1), pn(r0));
                break;
            }

            case MOP_SETCC: {
                int dreg = insn.pd >= 0 ? insn.pd : 0;
                const char *dst = preg_name(dreg);
                const char *dst_byte = preg_name_by_size(dreg, 1);
                printf("    %s %s\n", setcc_name(insn.cc), dst_byte);
                printf("    movzbl %s, %s\n", dst_byte, dst);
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
                printf("    xorl %%eax, %%eax\n");
                printf("    call %s\n", insn.label ? insn.label : "?");
                break;

            case MOP_SET_ARG: {
                // Move vreg to ABI integer argument register
                // insn.imm = physical register ID (from TargetABI::assign_arg)
                const char *dst = preg_name_64_by_id((int)insn.imm);
                const char *dst32 = preg_name_32_by_id((int)insn.imm);
                int sz = insn.op_size;
                if (sz > 0 && sz < 8 && insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    int off = spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack);
                    if (sz == 4 && !insn.is_unsigned)
                        printf("    movslq %d(%%rbp), %s\n", off, dst);
                    else if (sz == 4)
                        printf("    movl %d(%%rbp), %s\n", off, dst32);
                    else if (sz == 2 && !insn.is_unsigned)
                        printf("    movswq %d(%%rbp), %s\n", off, dst);
                    else if (sz == 2)
                        printf("    movzwq %d(%%rbp), %s\n", off, dst);
                    else if (sz == 1 && !insn.is_unsigned)
                        printf("    movsbq %d(%%rbp), %s\n", off, dst);
                    else
                        printf("    movzbq %d(%%rbp), %s\n", off, dst);
                } else if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movq %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0) {
                    const char *src = preg_name_64(insn.ps[0]);
                    if (sz > 0 && sz < 8 && !insn.is_unsigned) {
                        if (sz == 4)
                            printf("    movslq %s, %s\n", preg_name(insn.ps[0]), dst);
                        else if (sz == 2)
                            printf("    movswq %s, %s\n", preg_name_16(insn.ps[0]), dst);
                        else
                            printf("    movsbq %s, %s\n", preg_name_8(insn.ps[0]), dst);
                    } else if (strcmp(src, dst) != 0) {
                        printf("    movq %s, %s\n", src, dst);
                    }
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

            case MOP_NEG: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                const char *mov_mn = mov_mnemonic(sz);
                char neg_buf[16]; snprintf(neg_buf, sizeof(neg_buf), "neg%s",
                    sz == 8 ? "q" : sz == 2 ? "w" : sz == 1 ? "b" : "l");
                const char *dst = preg_name_by_size(insn.pd >= 0 ? insn.pd : 0, sz);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mov_mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    %s %s, %s\n", mov_mn,
                           preg_name_by_size(insn.ps[0], sz), dst);
                }
                printf("    %s %s\n", neg_buf, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", mov_mn, dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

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
                bool dst64 = insn.ptr_sz || insn.op_size == 8 ||
                             (insn.vd >= 0 && ptr_vregs.count(insn.vd));
                int sz = insn.op_size > 0 ? insn.op_size : (dst64 ? 8 : 4);
                int preg_d = insn.pd >= 0 ? insn.pd : 0;
                // movzbl/movzwl zero-extends to 32-bit, so dest must be 32-bit register
                int dst_sz = (sz <= 2) ? 4 : sz;
                const char *dst = preg_name_by_size(preg_d, dst_sz);
                const char *ld;
                if (sz == 8) ld = "movq";
                else if (sz <= 2) ld = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                else ld = "movl";
                const char *st = (sz == 8) ? "movq" : "movl";
                // Load base pointer (always 64-bit) if spilled
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movq %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), src);
                }
                printf("    %s (%s), %s\n", ld, src, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", st,
                           preg_name_by_size(preg_d, (sz == 8) ? 8 : 4),
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_STORE_IND: {
                // Indirect store: [vs[0]] = vs[1]
                // Base pointer is always 64-bit; stored value may be 32 or 64 bit
                const char *base = preg_name_64(insn.ps[0] >= 0 ? insn.ps[0] : 0);
                bool val64 = insn.ptr_sz || insn.op_size == 8 ||
                             (insn.vs[1] >= 0 && ptr_vregs.count(insn.vs[1]));
                int sz = insn.op_size > 0 ? insn.op_size : (val64 ? 8 : 4);
                const char *val = (sz == 8) ? preg_name_64(insn.ps[1] >= 0 ? insn.ps[1] : 0)
                                            : preg_name_by_size(insn.ps[1] >= 0 ? insn.ps[1] : 0, sz);
                const char *st_mn = (sz == 8) ? "movq" : (sz == 2) ? "movw" : (sz == 1) ? "movb" : "movl";
                // Load base pointer (always 64-bit) if spilled
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movq %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), base);
                }
                // Load value to store if spilled
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    // Always load spilled value as 32 or 64-bit
                    const char *ld_mn = (sz == 8) ? "movq" : "movl";
                    const char *tmp = (sz == 8) ? "%rcx" : "%ecx";
                    printf("    %s %d(%%rbp), %s\n", ld_mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), tmp);
                    val = preg_name_by_size(2, sz); // ecx/cx/cl based on store size
                }
                printf("    %s %s, (%s)\n", st_mn, val, base);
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

            case MOP_LEA_LABEL: {
                const char *dst = preg_name_64(insn.pd >= 0 ? insn.pd : 0);
                printf("    leaq %s(%%rip), %s\n", insn.label ? insn.label : "?", dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movq %s, %d(%%rbp)\n",
                           dst, spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_ADD_SCALED: {
                // vd = vs[0] + vs[1] * scale
                int base_preg = insn.ps[0] >= 0 ? insn.ps[0] : 0;
                int idx_preg = insn.ps[1] >= 0 ? insn.ps[1] : 1;
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movq %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack),
                           preg_name_64(base_preg));
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    movq %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack),
                           preg_name_64(idx_preg));
                }
                const char *base = preg_name_64(base_preg);
                const char *idx = preg_name_64(idx_preg);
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
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                int preg_d = insn.pd >= 0 ? insn.pd : 0;
                const char *name = insn.label ? insn.label : "unknown";
                if (sz <= 2) {
                    const char *mn = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                    const char *dst = preg_name_by_size(preg_d, 4);
                    printf("    %s %s(%%rip), %s\n", mn, name, dst);
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    movl %s, %d(%%rbp)\n", dst,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                } else {
                    const char *mn = mov_mnemonic(sz);
                    const char *dst = preg_name_by_size(preg_d, sz);
                    printf("    %s %s(%%rip), %s\n", mn, name, dst);
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    %s %s, %d(%%rbp)\n", mn, dst,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                }
                break;
            }

            case MOP_STORE_GLOBAL: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                const char *mn = mov_mnemonic(sz);
                int src_preg = insn.ps[0] >= 0 ? insn.ps[0] : 0;
                const char *name = insn.label ? insn.label : "unknown";
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    const char *tmp = preg_name_by_size(src_preg, sz);
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), tmp);
                    printf("    %s %s, %s(%%rip)\n", mn, tmp, name);
                } else {
                    const char *src = preg_name_by_size(src_preg, sz);
                    printf("    %s %s, %s(%%rip)\n", mn, src, name);
                }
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
                int sz = (insn.ptr_sz || insn.op_size == 8) ? 8 : 4;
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
                int frame = var_stack + vreg_stack;
                const auto &cs_regs = abi ? abi->callee_saved_regs() : std::vector<int>();
                int callee_save = (int)cs_regs.size() * 8;
                int total_below_rbp = frame + callee_save;
                total_below_rbp = (total_below_rbp + 15) & ~15;
                int subq_amount = total_below_rbp - callee_save;
                // Emit string pool in .rodata
                if (!mf.string_pool.empty()) {
                    printf("    .section .rodata\n");
                    for (auto &sp : mf.string_pool) {
                        printf("%s:\n", sp.first.c_str());
                        printf("    .string \"%s\"\n", sp.second.c_str());
                    }
                }
                printf("    .text\n");
                if (!mf.is_static)
                    printf("    .globl %s\n", mf.func_name.c_str());
                printf("%s:\n", mf.func_name.c_str());
                printf("    pushq %%rbp\n");
                printf("    movq %%rsp, %%rbp\n");
                for (int reg : cs_regs)
                    printf("    pushq %s\n", preg_name_64_by_id(reg));
                if (subq_amount > 0)
                    printf("    subq $%d, %%rsp\n", subq_amount);
                break;
            }

            case MOP_MOV_IMM: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                if (sz < 8 && (insn.imm > INT32_MAX || insn.imm < INT32_MIN))
                    sz = 8;
                if (sz == 8 && (insn.imm > INT32_MAX || insn.imm < INT32_MIN)) {
                    printf("    movabsq $%lld, %s\n", (long long)insn.imm,
                           preg_name_by_size(0, 8));
                    if (insn.vd >= 0)
                        printf("    movq %s, %d(%%rbp)\n",
                               preg_name_by_size(0, 8), vreg_slot[insn.vd]);
                } else {
                    const char *mn = mov_mnemonic(sz);
                    const char *r0 = preg_name_by_size(0, sz);
                    printf("    %s $%lld, %s\n", mn, (long long)insn.imm, r0);
                    if (insn.vd >= 0)
                        printf("    %s %s, %d(%%rbp)\n", mn, r0, vreg_slot[insn.vd]);
                }
                break;
            }

            case MOP_MOV_REG: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                const char* mn = mov_mnemonic(sz);
                const char* r0 = preg_name_by_size(0, sz);
                if (insn.abi_reg == ABI_GP_ARG) {
                    // Callee loads param from ABI GP register
                    const char* src = (sz == 8) ? preg_name_64_by_id(insn.abi_index)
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
                    if (insn.src_size > 0 && insn.src_size < sz) {
                        // Widening conversion
                        if (insn.is_unsigned && insn.src_size == 4 && sz == 8) {
                            // unsigned int→long: movl auto-zero-extends on x86-64
                            if (insn.vs[0] >= 0)
                                printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                        } else {
                            int ext_sz = (sz < 4) ? 4 : sz;
                            const char *ext = insn.is_unsigned
                                ? movzx_mnemonic(insn.src_size, ext_sz)
                                : movsx_mnemonic(insn.src_size, ext_sz);
                            if (insn.vs[0] >= 0)
                                printf("    %s %d(%%rbp), %s\n", ext,
                                       vreg_slot[insn.vs[0]],
                                       preg_name_by_size(0, ext_sz));
                        }
                        if (insn.vd >= 0)
                            printf("    %s %s, %d(%%rbp)\n", mn, r0, vreg_slot[insn.vd]);
                    } else if (sz <= 2) {
                        const char* ext_mn = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                        if (insn.vs[0] >= 0)
                            printf("    %s %d(%%rbp), %%eax\n", ext_mn, vreg_slot[insn.vs[0]]);
                        if (insn.vd >= 0)
                            printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                    } else {
                        if (insn.vs[0] >= 0)
                            printf("    %s %d(%%rbp), %s\n", mn, vreg_slot[insn.vs[0]], r0);
                        if (insn.vd >= 0)
                            printf("    %s %s, %d(%%rbp)\n", mn, r0, vreg_slot[insn.vd]);
                    }
                }
                break;
            }

            case MOP_LOAD: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                if (sz <= 2) {
                    const char* mn = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                    printf("    %s %d(%%rbp), %%eax\n", mn, insn.fp_offset);
                    if (insn.vd >= 0)
                        printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                } else {
                    const char* mn = mov_mnemonic(sz);
                    const char* r0 = preg_name_by_size(0, sz);
                    printf("    %s %d(%%rbp), %s\n", mn, insn.fp_offset, r0);
                    if (insn.vd >= 0)
                        printf("    %s %s, %d(%%rbp)\n", mn, r0, vreg_slot[insn.vd]);
                }
                break;
            }

            case MOP_STORE: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                const char* mn = mov_mnemonic(sz);
                const char* r0 = preg_name_by_size(0, sz);
                if (insn.vs[0] >= 0)
                    printf("    %s %d(%%rbp), %s\n", mn, vreg_slot[insn.vs[0]], r0);
                printf("    %s %s, %d(%%rbp)\n", mn, r0, insn.fp_offset);
                break;
            }

            case MOP_ADD: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                const char* add_mn = sz == 8 ? "addq" : sz == 2 ? "addw" : sz == 1 ? "addb" : "addl";
                const char* r0 = preg_name_by_size(0, sz);
                const char* ld = mov_mnemonic(sz);
                printf("    %s %d(%%rbp), %s\n", ld, vreg_slot[insn.vs[0]], r0);
                printf("    %s %d(%%rbp), %s\n", add_mn, vreg_slot[insn.vs[1]], r0);
                printf("    %s %s, %d(%%rbp)\n", ld, r0, vreg_slot[insn.vd]);
                break;
            }

            case MOP_SUB: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                const char* sub_mn = sz == 8 ? "subq" : sz == 2 ? "subw" : sz == 1 ? "subb" : "subl";
                const char* r0 = preg_name_by_size(0, sz);
                const char* ld = mov_mnemonic(sz);
                printf("    %s %d(%%rbp), %s\n", ld, vreg_slot[insn.vs[0]], r0);
                printf("    %s %d(%%rbp), %s\n", sub_mn, vreg_slot[insn.vs[1]], r0);
                printf("    %s %s, %d(%%rbp)\n", ld, r0, vreg_slot[insn.vd]);
                break;
            }

            case MOP_MUL: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                int mul_sz = (sz < 4) ? 4 : sz;
                const char* mul_mn = mul_sz == 8 ? "imulq" : "imull";
                const char* r0 = preg_name_by_size(0, mul_sz);
                const char* ld = mov_mnemonic(mul_sz);
                if (sz < 4) {
                    const char *ext_mn = movsx_mnemonic(sz, 4);
                    printf("    %s %d(%%rbp), %%eax\n", ext_mn, vreg_slot[insn.vs[0]]);
                    printf("    %s %d(%%rbp), %s\n", mul_mn, vreg_slot[insn.vs[1]], r0);
                } else {
                    printf("    %s %d(%%rbp), %s\n", ld, vreg_slot[insn.vs[0]], r0);
                    printf("    %s %d(%%rbp), %s\n", mul_mn, vreg_slot[insn.vs[1]], r0);
                }
                printf("    %s %s, %d(%%rbp)\n", ld, r0, vreg_slot[insn.vd]);
                break;
            }

            case MOP_DIV:
            case MOP_MOD: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                int div_sz = (sz < 4) ? 4 : sz;
                bool sz64 = (div_sz == 8);
                const char* mn = mov_mnemonic(sz);
                const char* eax = preg_name_by_size(0, div_sz);
                const char* edx = preg_name_by_size(3, div_sz);
                const char* ebx = preg_name_by_size(1, div_sz);
                const char* div_mn;
                if (insn.is_unsigned)
                    div_mn = sz64 ? "divq" : "divl";
                else
                    div_mn = sz64 ? "idivq" : "idivl";
                // Load dividend with promotion for sub-32-bit
                if (sz < 4) {
                    const char *ext_mn = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                    printf("    %s %d(%%rbp), %%eax\n", ext_mn, vreg_slot[insn.vs[0]]);
                } else {
                    printf("    %s %d(%%rbp), %s\n", mn, vreg_slot[insn.vs[0]], eax);
                }
                if (insn.is_unsigned)
                    printf("    %s\n", sz64 ? "xorq %rdx, %rdx" : "xorl %edx, %edx");
                else
                    printf("    %s\n", sz64 ? "cqo" : "cdq");
                // Load divisor with promotion for sub-32-bit
                if (sz < 4) {
                    const char *ext_mn = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                    printf("    %s %d(%%rbp), %%ebx\n", ext_mn, vreg_slot[insn.vs[1]]);
                } else {
                    printf("    %s %d(%%rbp), %s\n", mn, vreg_slot[insn.vs[1]], ebx);
                }
                printf("    %s %s\n", div_mn, ebx);
                const char* result_reg = (insn.op == MOP_MOD) ? edx : eax;
                printf("    %s %s, %d(%%rbp)\n", mov_mnemonic(div_sz), result_reg, vreg_slot[insn.vd]);
                break;
            }

            case MOP_AND:
            case MOP_OR:
            case MOP_XOR: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                const char *op_base = (insn.op == MOP_AND) ? "and" :
                                      (insn.op == MOP_OR) ? "or" : "xor";
                char op_buf[16]; snprintf(op_buf, sizeof(op_buf), "%s%s",
                    op_base, sz == 8 ? "q" : sz == 2 ? "w" : sz == 1 ? "b" : "l");
                const char *mov_mn = mov_mnemonic(sz);
                const char *r0 = preg_name_by_size(0, sz);
                printf("    %s %d(%%rbp), %s\n", mov_mn, vreg_slot[insn.vs[0]], r0);
                printf("    %s %d(%%rbp), %s\n", op_buf, vreg_slot[insn.vs[1]], r0);
                printf("    %s %s, %d(%%rbp)\n", mov_mn, r0, vreg_slot[insn.vd]);
                break;
            }

            case MOP_SHL:
            case MOP_SHR:
            case MOP_SAR: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                const char *sz_suffix = sz == 8 ? "q" : sz == 2 ? "w" : sz == 1 ? "b" : "l";
                char op_mn_buf[8];
                if (insn.op == MOP_SHL)
                    snprintf(op_mn_buf, sizeof(op_mn_buf), "shl%s", sz_suffix);
                else if (insn.op == MOP_SAR)
                    snprintf(op_mn_buf, sizeof(op_mn_buf), "sar%s", sz_suffix);
                else
                    snprintf(op_mn_buf, sizeof(op_mn_buf), "shr%s", sz_suffix);
                const char *op_mn = op_mn_buf;
                const char *mov_mn = mov_mnemonic(sz);
                const char *r0 = preg_name_by_size(0, sz);
                // Load shift amount into %ecx FIRST, then value into %eax
                printf("    movl %d(%%rbp), %%ecx\n", vreg_slot[insn.vs[1]]);
                printf("    %s %d(%%rbp), %s\n", mov_mn, vreg_slot[insn.vs[0]], r0);
                if (insn.op == MOP_SAR && sz < 4) {
                    printf("    %s %s, %%eax\n", movsx_mnemonic(sz, 4), r0);
                    printf("    sarl %%cl, %%eax\n");
                } else if (insn.op == MOP_SHR && sz < 4) {
                    printf("    %s %s, %%eax\n", movzx_mnemonic(sz, 4), r0);
                    printf("    shrl %%cl, %%eax\n");
                } else {
                    printf("    %s %%cl, %s\n", op_mn, r0);
                }
                printf("    %s %s, %d(%%rbp)\n", mov_mn, r0, vreg_slot[insn.vd]);
                break;
            }

            case MOP_NOT: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                const char *mov_mn = mov_mnemonic(sz);
                char not_buf[16]; snprintf(not_buf, sizeof(not_buf), "not%s",
                    sz == 8 ? "q" : sz == 2 ? "w" : sz == 1 ? "b" : "l");
                const char *r0 = preg_name_by_size(0, sz);
                printf("    %s %d(%%rbp), %s\n", mov_mn, vreg_slot[insn.vs[0]], r0);
                printf("    %s %s\n", not_buf, r0);
                printf("    %s %s, %d(%%rbp)\n", mov_mn, r0, vreg_slot[insn.vd]);
                break;
            }

            case MOP_NEG: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                const char *mov_mn = mov_mnemonic(sz);
                char neg_buf[16]; snprintf(neg_buf, sizeof(neg_buf), "neg%s",
                    sz == 8 ? "q" : sz == 2 ? "w" : sz == 1 ? "b" : "l");
                const char *r0 = preg_name_by_size(0, sz);
                printf("    %s %d(%%rbp), %s\n", mov_mn, vreg_slot[insn.vs[0]], r0);
                printf("    %s %s\n", neg_buf, r0);
                printf("    %s %s, %d(%%rbp)\n", mov_mn, r0, vreg_slot[insn.vd]);
                break;
            }

            case MOP_CMP: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                const char *mov_mn = mov_mnemonic(sz);
                char cmp_buf[16]; snprintf(cmp_buf, sizeof(cmp_buf), "cmp%s",
                    sz == 8 ? "q" : sz == 2 ? "w" : sz == 1 ? "b" : "l");
                printf("    %s %d(%%rbp), %%ecx\n", mov_mn, vreg_slot[insn.vs[0]]);
                printf("    %s %d(%%rbp), %%eax\n", mov_mn, vreg_slot[insn.vs[1]]);
                printf("    %s %%eax, %%ecx\n", cmp_buf);
                break;
            }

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
                printf("    xorl %%eax, %%eax\n");
                printf("    call %s\n", insn.label ? insn.label : "?");
                break;

            case MOP_SET_ARG: {
                // Move vreg to ABI integer argument register
                const char *dst = preg_name_64_by_id((int)insn.imm);
                int sz = insn.op_size;
                if (insn.vs[0] >= 0) {
                    int off = vreg_slot[insn.vs[0]];
                    if (sz > 0 && sz < 8) {
                        if (sz == 4 && !insn.is_unsigned)
                            printf("    movslq %d(%%rbp), %s\n", off, dst);
                        else if (sz == 4)
                            printf("    movl %d(%%rbp), %s\n", off, preg_name_32_by_id((int)insn.imm));
                        else if (sz == 2 && !insn.is_unsigned)
                            printf("    movswq %d(%%rbp), %s\n", off, dst);
                        else if (sz == 2)
                            printf("    movzwq %d(%%rbp), %s\n", off, dst);
                        else if (sz == 1 && !insn.is_unsigned)
                            printf("    movsbq %d(%%rbp), %s\n", off, dst);
                        else
                            printf("    movzbq %d(%%rbp), %s\n", off, dst);
                    } else {
                        printf("    movq %d(%%rbp), %s\n", off, dst);
                    }
                }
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
                bool ld64 = insn.ptr_sz || insn.op_size == 8;
                int sz = insn.op_size > 0 ? insn.op_size : (ld64 ? 8 : 4);
                const char *ld_mn;
                if (sz == 8) ld_mn = "movq";
                else if (sz <= 2) ld_mn = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                else ld_mn = "movl";
                // movzbl/movzwl always produce 32-bit result in %eax
                const char *r0_ld = (sz == 8) ? "%rax" : "%eax";
                printf("    %s (%%rax), %s\n", ld_mn, r0_ld);
                if (insn.vd >= 0) {
                    if (sz == 8)
                        printf("    movq %%rax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                    else
                        printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                }
                break;
            }

            case MOP_STORE_IND: {
                // Indirect store: [vs[0]] = vs[1]
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                if (insn.vs[0] >= 0)
                    printf("    movq %d(%%rbp), %%rax\n", vreg_slot[insn.vs[0]]);
                if (insn.vs[1] >= 0) {
                    if (sz == 8)
                        printf("    movq %d(%%rbp), %%rcx\n", vreg_slot[insn.vs[1]]);
                    else
                        printf("    movl %d(%%rbp), %%ecx\n", vreg_slot[insn.vs[1]]);
                }
                if (sz == 8) printf("    movq %%rcx, (%%rax)\n");
                else if (sz == 2) printf("    movw %%cx, (%%rax)\n");
                else if (sz == 1) printf("    movb %%cl, (%%rax)\n");
                else printf("    movl %%ecx, (%%rax)\n");
                break;
            }

            case MOP_LEA: {
                // leaq offset(%rbp), %rax
                printf("    leaq %d(%%rbp), %%rax\n", insn.fp_offset);
                if (insn.vd >= 0)
                    printf("    movq %%rax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;
            }

            case MOP_LEA_LABEL: {
                printf("    leaq %s(%%rip), %%rax\n", insn.label ? insn.label : "?");
                if (insn.vd >= 0)
                    printf("    movq %%rax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;
            }

            case MOP_LOAD_GLOBAL: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                const char *name = insn.label ? insn.label : "unknown";
                if (sz <= 2) {
                    const char *mn = insn.is_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                    printf("    %s %s(%%rip), %%eax\n", mn, name);
                    if (insn.vd >= 0)
                        printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                } else {
                    const char *tmp = (sz == 8) ? "%rax" : "%eax";
                    const char *mn = mov_mnemonic(sz);
                    printf("    %s %s(%%rip), %s\n", mn, name, tmp);
                    if (insn.vd >= 0)
                        printf("    %s %s, %d(%%rbp)\n", mn, tmp, vreg_slot[insn.vd]);
                }
                break;
            }

            case MOP_STORE_GLOBAL: {
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                const char *name = insn.label ? insn.label : "unknown";
                const char *mn = mov_mnemonic(sz);
                const char *tmp = preg_name_by_size(0, (sz <= 2) ? 4 : sz);
                if (insn.vs[0] >= 0)
                    printf("    %s %d(%%rbp), %s\n", (sz == 8) ? "movq" : "movl", vreg_slot[insn.vs[0]], tmp);
                printf("    %s %s, %s(%%rip)\n", mn, preg_name_by_size(0, sz), name);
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
