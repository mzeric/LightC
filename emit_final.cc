#include "emit_final.h"
#include "backend_pipeline.h"
#include "abi.h"
#include <cstdio>
#include <cstring>
#include <vector>
#include <map>
#include <set>
#include <string>

// Escape string for assembly .string directive
static std::string escape_asm_string(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\t': out += "\\t"; break;
        case '\0': out += "\\0"; break;
        case '\r': out += "\\r"; break;
        default:
            if ((unsigned char)c < 0x20) {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\%03o", (unsigned char)c);
                out += buf;
            } else {
                out += c;
            }
        }
    }
    return out;
}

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

static const char* preg_name_by_size_by_id(int id, int size) {
    switch (size) {
    case 1: return preg_name_8(id);
    case 2: return preg_name_16(id);
    case 4: return preg_name_32_by_id(id);
    case 8: return preg_name_64_by_id(id);
    default: return preg_name_32_by_id(id);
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

static int aggregate_reg_chunk_size(int remaining) {
    if (remaining >= 8) return 8;
    if (remaining >= 4) return 4;
    if (remaining >= 2) return 2;
    return 1;
}

static void emit_load_aggregate_reg_from_stack(int fp_offset, int bytes,
                                               const char *dst64,
                                               const char *dst32) {
    if (bytes >= 8) {
        printf("    movq %d(%%rbp), %s\n", fp_offset, dst64);
        return;
    }

    printf("    xorl %s, %s\n", dst32, dst32);
    for (int off = 0; off < bytes; ) {
        int chunk = aggregate_reg_chunk_size(bytes - off);
        if (chunk == 4)
            printf("    movl %d(%%rbp), %%r11d\n", fp_offset + off);
        else if (chunk == 2)
            printf("    movzwl %d(%%rbp), %%r11d\n", fp_offset + off);
        else
            printf("    movzbl %d(%%rbp), %%r11d\n", fp_offset + off);
        if (off > 0)
            printf("    shlq $%d, %%r11\n", off * 8);
        printf("    orq %%r11, %s\n", dst64);
        off += chunk;
    }
}

static void emit_store_aggregate_reg_to_stack(int fp_offset, int bytes,
                                              const char *src64,
                                              const char *src32,
                                              const char *src16,
                                              const char *src8) {
    if (bytes >= 8) {
        printf("    movq %s, %d(%%rbp)\n", src64, fp_offset);
        return;
    }

    for (int off = 0; off < bytes; ) {
        int chunk = aggregate_reg_chunk_size(bytes - off);
        const char *reg = nullptr;
        if (off == 0) {
            reg = (chunk == 4) ? src32 : (chunk == 2) ? src16 : src8;
        } else {
            printf("    movq %s, %%r11\n", src64);
            printf("    shrq $%d, %%r11\n", off * 8);
            reg = (chunk == 4) ? "%r11d" : (chunk == 2) ? "%r11w" : "%r11b";
        }

        const char *mn = mov_mnemonic(chunk);
        printf("    %s %s, %d(%%rbp)\n", mn, reg, fp_offset + off);
        off += chunk;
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

static int machine_value_size(const MInsn &insn, int default_size) {
    if (insn.value_type.valid())
        return insn.value_type.size_bytes();
    if (insn.op_size > 0)
        return insn.op_size;
    if (insn.ptr_sz)
        return 8;
    return default_size;
}

static int machine_source_size(const MInsn &insn) {
    if (insn.source_type.valid())
        return insn.source_type.size_bytes();
    return insn.src_size;
}

static bool machine_value_is_pointer(const MInsn &insn) {
    return (insn.value_type.valid() && insn.value_type.is_pointer()) || insn.ptr_sz;
}

static bool machine_value_is_double(const MInsn &insn) {
    if (insn.value_type.valid() && insn.value_type.is_float())
        return insn.value_type.bits == 64;
    return insn.is_double;
}

static bool machine_value_is_unsigned(const MInsn &insn) {
    if (insn.value_type.valid())
        return insn.value_type.is_unsigned;
    return insn.is_unsigned;
}

static bool machine_source_is_unsigned(const MInsn &insn) {
    if (insn.source_type.valid())
        return insn.source_type.is_unsigned;
    return insn.is_unsigned;
}

static const char* sse_move_mnemonic(const MInsn &insn) {
    if (machine_value_size(insn, machine_value_is_double(insn) ? 8 : 4) == 8 &&
        !machine_value_is_double(insn))
        return "movq";
    return machine_value_is_double(insn) ? "movsd" : "movss";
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
    for (const auto &entry : mf.vreg_value_types) {
        if (entry.second.is_pointer())
            ptr_vregs.insert(entry.first);
    }
    for (size_t i = 0; i < mf.insns.size(); i++) {
        MInsn &insn = mf.insns[i];
        if (insn.op == MOP_LEA || insn.op == MOP_ADD_SCALED || machine_value_is_pointer(insn)) {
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
                if ((insn.op == MOP_LOAD_IND || insn.op == MOP_STORE_IND ||
                     insn.op == MOP_FLOAD_IND || insn.op == MOP_FSTORE_IND) && insn.vs[0] >= 0) {
                    if (!ptr_vregs.count(insn.vs[0])) {
                        ptr_vregs.insert(insn.vs[0]);
                        changed = true;
                    }
                    // LOAD_IND result is only pointer-sized if explicitly marked
                    if (insn.op == MOP_LOAD_IND &&
                        (machine_value_is_pointer(insn) || machine_value_size(insn, 4) == 8))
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
    // RA should always have been run. Empty functions (no vregs) are fine.
    if (!ra) {
        fprintf(stderr, "[emit_final] ERROR: no register allocator provided\n");
        return;
    }

    auto load_signed_to_reg = [&](int vreg, int src_reg, bool spilled,
                                  int dst_reg, int src_sz, int calc_sz) {
        const char *dst = preg_name_by_size(dst_reg, calc_sz);
        if (spilled) {
            if (src_sz < 4) {
                printf("    %s %d(%%rbp), %s\n", movsx_mnemonic(src_sz, 4),
                       spill_offset(ra->get_spill_slot(vreg), var_stack), dst);
            } else {
                printf("    %s %d(%%rbp), %s\n", mov_mnemonic(calc_sz),
                       spill_offset(ra->get_spill_slot(vreg), var_stack), dst);
            }
        } else if (src_reg >= 0) {
            if (src_sz < 4) {
                printf("    %s %s, %s\n", movsx_mnemonic(src_sz, 4),
                       preg_name_by_size(src_reg, src_sz), dst);
            } else if (src_reg != dst_reg) {
                printf("    %s %s, %s\n", mov_mnemonic(calc_sz),
                       preg_name_by_size(src_reg, calc_sz), dst);
            }
        }
    };

    auto load_signed_pair_to_rax_rbx = [&](const MInsn &insn, int src_sz,
                                           int calc_sz) {
        bool left_spilled = (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0]));
        bool right_spilled = (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1]));
        int left_reg = left_spilled ? -1 : insn.ps[0];
        int right_reg = right_spilled ? -1 : insn.ps[1];

        if (!left_spilled && !right_spilled && left_reg == 1 && right_reg == 0) {
            if (src_sz < 4) {
                printf("    %s %s, %s\n", src_sz == 1 ? "xchgb" : "xchgw",
                       preg_name_by_size(1, src_sz), preg_name_by_size(0, src_sz));
                printf("    %s %s, %%eax\n", movsx_mnemonic(src_sz, 4),
                       preg_name_by_size(0, src_sz));
                printf("    %s %s, %%ebx\n", movsx_mnemonic(src_sz, 4),
                       preg_name_by_size(1, src_sz));
            } else {
                printf("    xchg%s %s, %s\n", calc_sz == 8 ? "q" : "l",
                       preg_name_by_size(1, calc_sz), preg_name_by_size(0, calc_sz));
            }
            return;
        }

        bool right_loaded = false;
        bool left_loaded = false;
        if (!right_spilled && right_reg == 0) {
            load_signed_to_reg(insn.vs[1], right_reg, right_spilled, 1, src_sz, calc_sz);
            right_loaded = true;
        }
        if (!left_spilled && left_reg == 1) {
            load_signed_to_reg(insn.vs[0], left_reg, left_spilled, 0, src_sz, calc_sz);
            left_loaded = true;
        }
        if (!right_loaded)
            load_signed_to_reg(insn.vs[1], right_reg, right_spilled, 1, src_sz, calc_sz);
        if (!left_loaded)
            load_signed_to_reg(insn.vs[0], left_reg, left_spilled, 0, src_sz, calc_sz);
    };

        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn &insn = mf.insns[i];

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
                        printf("    .string \"%s\"\n", escape_asm_string(sp.second).c_str());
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
                int sz = machine_value_size(insn, 4);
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
                int sz = machine_value_size(insn, 4);
                const char* mn = mov_mnemonic(sz);
                auto pn = [&](int r) -> const char* { return preg_name_by_size(r, sz); };
                if (insn.abi_reg == ABI_GP_ARG || insn.abi_reg == ABI_SRET_PTR) {
                    // Callee loads param from ABI GP register to vreg
                    const char* src = preg_name_by_size_by_id(insn.abi_index, sz);
                    const char* dst = pn(insn.pd >= 0 ? insn.pd : 0);
                    printf("    %s %s, %s\n", mn, src, dst);
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    %s %s, %d(%%rbp)\n", mn, dst,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                } else if (insn.abi_reg == ABI_RETURN_GP) {
                    // abi_index: 0 = %rax, 1 = %rdx (for two-register struct returns)
                    int ret_reg = (insn.abi_index == 1) ? 3 : 0;  // 3 = %rdx
                    if (insn.vs[0] >= 0) {
                        // Return: move source into return register
                        const char* ret = pn(ret_reg);
                        if (ra->is_spilled(insn.vs[0])) {
                            printf("    %s %d(%%rbp), %s\n", mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), ret);
                        } else if (insn.ps[0] >= 0 && insn.ps[0] != ret_reg) {
                            printf("    %s %s, %s\n", mn, pn(insn.ps[0]), ret);
                        }
                    } else {
                        // Caller: capture return value from register
                        if (insn.pd >= 0 && insn.pd != ret_reg)
                            printf("    %s %s, %s\n", mn, pn(ret_reg), pn(insn.pd));
                        if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                            printf("    %s %s, %d(%%rbp)\n", mn,
                                   pn(insn.pd >= 0 ? insn.pd : ret_reg),
                                   spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                        }
                    }
                } else {
                    // Regular move
                    int src_size = machine_source_size(insn);
                    bool source_unsigned = machine_source_is_unsigned(insn);
                    if (src_size > 0 && src_size < sz) {
                        // Widening conversion (e.g., char→short, int→long)
                        int dreg = insn.pd >= 0 ? insn.pd : 0;
                        if (source_unsigned && src_size == 4 && sz == 8) {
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
                                const char *ext = source_unsigned
                                    ? movzx_mnemonic(src_size, ext_sz)
                                    : movsx_mnemonic(src_size, ext_sz);
                                printf("    %s %d(%%rbp), %s\n", ext,
                                       spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack),
                                       dst_ext);
                            } else {
                                int sreg = insn.ps[0] >= 0 ? insn.ps[0] : 0;
                                const char *ext = source_unsigned
                                    ? movzx_mnemonic(src_size, ext_sz)
                                    : movsx_mnemonic(src_size, ext_sz);
                                printf("    %s %s, %s\n", ext,
                                       preg_name_by_size(sreg, src_size), dst_ext);
                            }
                        }
                        if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                            printf("    %s %s, %d(%%rbp)\n", mov_mnemonic(sz),
                                   preg_name_by_size(dreg, sz),
                                   spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                        }
                    } else if (sz <= 2) {
                        const char* ext_mn = source_unsigned ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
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
                int sz = machine_value_size(insn, 4);
                if (sz <= 2) {
                    // Always sign/zero-extend to 64-bit to preserve the value
                    // when used in wider operations (e.g., int8 in uint64 XOR).
                    // 32-bit ops zero the upper 32 bits of the register, so we
                    // must extend to 64 bits for signed values.
                    bool uns = machine_value_is_unsigned(insn);
                    int ext_sz = uns ? 4 : 8;
                    const char* mn = uns ? movzx_mnemonic(sz, ext_sz) : movsx_mnemonic(sz, ext_sz);
                    int preg_d = insn.pd >= 0 ? insn.pd : 0;
                    const char* dst = preg_name_by_size(preg_d, ext_sz);
                    printf("    %s %d(%%rbp), %s\n", mn, insn.fp_offset, dst);
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        const char* store_mn = ext_sz == 8 ? "movq" : "movl";
                        printf("    %s %s, %d(%%rbp)\n", store_mn, dst,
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
                int sz = machine_value_size(insn, 4);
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
                } else if (insn.vs[1] < 0 && insn.imm != 0) {
                    // Immediate add: add imm, dst
                    printf("    %s $%d, %s\n", add_mn, (int)insn.imm, dst);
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

            case MOP_CSMITH_SAFE_SIGNED_ADD:
            case MOP_CSMITH_SAFE_SIGNED_SUB:
            case MOP_CSMITH_SAFE_SIGNED_MUL: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                int calc_sz = sz == 8 ? 8 : 4;
                const char *eax = preg_name_by_size(0, calc_sz);
                const char *ebx = preg_name_by_size(1, calc_sz);
                const char *edx = preg_name_by_size(3, calc_sz);
                const char *mov_calc = mov_mnemonic(calc_sz);
                const char *op_mn = nullptr;
                if (insn.op == MOP_CSMITH_SAFE_SIGNED_ADD)
                    op_mn = calc_sz == 8 ? "addq" : "addl";
                else if (insn.op == MOP_CSMITH_SAFE_SIGNED_SUB)
                    op_mn = calc_sz == 8 ? "subq" : "subl";
                else
                    op_mn = calc_sz == 8 ? "imulq" : "imull";

                load_signed_pair_to_rax_rbx(insn, sz, calc_sz);

                static int safe_arith_guard_id = 0;
                int guard_id = safe_arith_guard_id++;
                printf("    %s %s, %s\n", mov_calc, eax, edx);
                printf("    %s %s, %s\n", op_mn, ebx, eax);
                printf("    jo _L_safe_arith_invalid_%d\n", guard_id);
                printf("    jmp _L_safe_arith_done_%d\n", guard_id);
                printf("_L_safe_arith_invalid_%d:\n", guard_id);
                printf("    %s %s, %s\n", mov_calc, edx, eax);
                printf("_L_safe_arith_done_%d:\n", guard_id);

                if (insn.pd >= 0 && insn.pd != 0)
                    printf("    %s %s, %s\n", mov_calc, eax, preg_name_by_size(insn.pd, calc_sz));
                if (insn.vd >= 0 && ra->is_spilled(insn.vd))
                    printf("    %s %s, %d(%%rbp)\n", mov_calc, eax,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                break;
            }

            case MOP_CSMITH_SAFE_SIGNED_NEG: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                int calc_sz = sz == 8 ? 8 : 4;
                const char *eax = preg_name_by_size(0, calc_sz);
                const char *edx = preg_name_by_size(3, calc_sz);
                const char *mov_calc = mov_mnemonic(calc_sz);
                const char *neg_mn = calc_sz == 8 ? "negq" : "negl";

                bool spilled = (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0]));
                int src_reg = spilled ? -1 : insn.ps[0];
                if (spilled) {
                    if (sz < 4) {
                        printf("    %s %d(%%rbp), %s\n", movsx_mnemonic(sz, 4),
                               spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), eax);
                    } else {
                        printf("    %s %d(%%rbp), %s\n", mov_calc,
                               spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), eax);
                    }
                } else if (src_reg >= 0) {
                    if (sz < 4) {
                        printf("    %s %s, %s\n", movsx_mnemonic(sz, 4),
                               preg_name_by_size(src_reg, sz), eax);
                    } else if (src_reg != 0) {
                        printf("    %s %s, %s\n", mov_calc,
                               preg_name_by_size(src_reg, calc_sz), eax);
                    }
                }

                static int safe_neg_guard_id = 0;
                int guard_id = safe_neg_guard_id++;
                printf("    %s %s, %s\n", mov_calc, eax, edx);
                printf("    %s %s\n", neg_mn, eax);
                printf("    jo _L_safe_neg_invalid_%d\n", guard_id);
                printf("    jmp _L_safe_neg_done_%d\n", guard_id);
                printf("_L_safe_neg_invalid_%d:\n", guard_id);
                printf("    %s %s, %s\n", mov_calc, edx, eax);
                printf("_L_safe_neg_done_%d:\n", guard_id);

                if (insn.pd >= 0 && insn.pd != 0)
                    printf("    %s %s, %s\n", mov_calc, eax, preg_name_by_size(insn.pd, calc_sz));
                if (insn.vd >= 0 && ra->is_spilled(insn.vd))
                    printf("    %s %s, %d(%%rbp)\n", mov_calc, eax,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                break;
            }

            case MOP_CSMITH_SAFE_SIGNED_DIV:
            case MOP_CSMITH_SAFE_SIGNED_MOD: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                int div_sz = (sz < 4) ? 4 : sz;
                bool sz64 = (div_sz == 8);
                const char *eax = preg_name_by_size(0, div_sz);
                const char *ebx = preg_name_by_size(1, div_sz);
                const char *edx = preg_name_by_size(3, div_sz);
                const char *mov_div = mov_mnemonic(div_sz);
                const char *div_mn = sz64 ? "idivq" : "idivl";

                load_signed_pair_to_rax_rbx(insn, sz, div_sz);

                static int safe_sdiv_guard_id = 0;
                int guard_id = safe_sdiv_guard_id++;
                printf("    test%s %s, %s\n", sz64 ? "q" : "l", ebx, ebx);
                printf("    je _L_safe_sdiv_invalid_%d\n", guard_id);
                printf("    cmp%s $-1, %s\n", sz64 ? "q" : "l", ebx);
                printf("    jne _L_safe_sdiv_ok_%d\n", guard_id);
                if (sz64) {
                    printf("    movabsq $-9223372036854775808, %%rdx\n");
                    printf("    cmpq %%rdx, %%rax\n");
                } else {
                    long long min_val = (sz == 1) ? -128LL :
                                        (sz == 2) ? -32768LL : -2147483648LL;
                    printf("    cmpl $%lld, %%eax\n", min_val);
                }
                printf("    je _L_safe_sdiv_invalid_%d\n", guard_id);
                printf("_L_safe_sdiv_ok_%d:\n", guard_id);
                printf("    %s\n", sz64 ? "cqo" : "cdq");
                printf("    %s %s\n", div_mn, ebx);
                if (insn.op == MOP_CSMITH_SAFE_SIGNED_MOD)
                    printf("    %s %s, %s\n", mov_div, edx, eax);
                printf("    jmp _L_safe_sdiv_done_%d\n", guard_id);
                printf("_L_safe_sdiv_invalid_%d:\n", guard_id);
                printf("_L_safe_sdiv_done_%d:\n", guard_id);

                if (insn.pd >= 0 && insn.pd != 0) {
                    if (sz < 4)
                        printf("    movl %%eax, %s\n", preg_name_by_size(insn.pd, 4));
                    else
                        printf("    %s %s, %s\n", mov_div, eax, preg_name_by_size(insn.pd, div_sz));
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    if (sz < 4)
                        printf("    %s %s, %d(%%rbp)\n", mov_mnemonic(sz), preg_name_by_size(0, sz),
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    else
                        printf("    %s %s, %d(%%rbp)\n", mov_div, eax,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_DIV:
            case MOP_MOD:
            case MOP_CSMITH_SAFE_DIV:
            case MOP_CSMITH_SAFE_MOD: {
                // idiv/div uses hardware %eax:%edx. Preg numbering: 0=%rax 1=%rbx 2=%rcx 3=%rdx
                bool sz64 = insn.ptr_sz || (insn.op_size == 8);
                int sz = insn.op_size > 0 ? insn.op_size : (insn.ptr_sz ? 8 : 4);
                // For sub-32-bit types, promote to 32-bit for the division
                int div_sz = sz64 ? 8 : ((sz < 4) ? 4 : sz);
                const char* mov_mn = mov_mnemonic(div_sz);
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
                // Guard against division by zero. Normal C division/mod by zero is UB, so
                // MOP_DIV keeps the historical zero fallback. Csmith safe div/mod helpers
                // have defined behavior: return the dividend when the divisor is zero.
                static int div_guard_id = 0;
                int guard_id = div_guard_id++;
                printf("    test%s %s, %s\n", sz64 ? "q" : "l", ebx, ebx);
                printf("    jnz _L_div_ok_%d\n", guard_id);
                if (insn.op == MOP_MOD || insn.op == MOP_CSMITH_SAFE_MOD || insn.op == MOP_CSMITH_SAFE_DIV) {
                    // For csmith safe div/mod, result = dividend (eax already has it).
                    // For normal MOP_MOD this path is only a UB fallback.
                } else {
                    printf("    %s %s, %s\n", sz64 ? "xorq" : "xorl", eax, eax);
                }
                printf("    jmp _L_div_end_%d\n", guard_id);
                printf("_L_div_ok_%d:\n", guard_id);
                printf("    %s %s\n", div_mn, ebx);
                if (insn.op == MOP_CSMITH_SAFE_MOD)
                    printf("    %s %s, %s\n", mov_mnemonic(div_sz), edx, eax);
                printf("_L_div_end_%d:\n", guard_id);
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

            case MOP_CSMITH_SAFE_SIGNED_LSHIFT:
            case MOP_CSMITH_SAFE_SIGNED_RSHIFT: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                bool sz64 = (sz == 8);
                int calc_sz = sz64 ? 8 : 4;
                const char *eax = preg_name_by_size(0, calc_sz);
                const char *ebx = preg_name_by_size(1, calc_sz);
                const char *mov_calc = mov_mnemonic(calc_sz);
                const char *cmp_suffix = sz64 ? "q" : "l";
                const char *shift_suffix = sz64 ? "q" : "l";

                bool left_spilled = (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0]));
                bool right_spilled = (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1]));
                int left_reg = left_spilled ? -1 : insn.ps[0];
                int right_reg = right_spilled ? -1 : insn.ps[1];
                bool left_loaded = false;

                auto load_left_to_eax = [&]() {
                    if (left_spilled) {
                        if (sz < 4) {
                            printf("    %s %d(%%rbp), %%eax\n", movsx_mnemonic(sz, 4),
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                        } else {
                            printf("    %s %d(%%rbp), %s\n", mov_calc,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), eax);
                        }
                    } else if (left_reg >= 0) {
                        if (sz < 4) {
                            printf("    %s %s, %%eax\n", movsx_mnemonic(sz, 4),
                                   preg_name_by_size(left_reg, sz));
                        } else if (left_reg != 0) {
                            printf("    %s %s, %s\n", mov_calc,
                                   preg_name_by_size(left_reg, calc_sz), eax);
                        }
                    }
                };

                if (!left_spilled && left_reg == 2) {
                    load_left_to_eax();
                    left_loaded = true;
                }

                if (right_spilled) {
                    printf("    movl %d(%%rbp), %%ecx\n",
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack));
                } else if (right_reg >= 0 && right_reg != 2) {
                    printf("    movl %s, %%ecx\n", preg_name(right_reg));
                }

                if (!left_loaded)
                    load_left_to_eax();

                static int safe_signed_shift_guard_id = 0;
                int guard_id = safe_signed_shift_guard_id++;
                printf("    test%s %s, %s\n", cmp_suffix, eax, eax);
                printf("    js _L_safe_signed_shift_invalid_%d\n", guard_id);
                if (!insn.is_unsigned) {
                    printf("    testl %%ecx, %%ecx\n");
                    printf("    js _L_safe_signed_shift_invalid_%d\n", guard_id);
                }
                printf("    cmpl $32, %%ecx\n");
                printf("    jae _L_safe_signed_shift_invalid_%d\n", guard_id);

                if (insn.op == MOP_CSMITH_SAFE_SIGNED_LSHIFT) {
                    if (sz64) {
                        printf("    movabsq $9223372036854775807, %%rbx\n");
                    } else {
                        unsigned long long max_val = (sz == 1) ? 127ULL :
                                                     (sz == 2) ? 32767ULL : 2147483647ULL;
                        printf("    movl $%llu, %%ebx\n", max_val);
                    }
                    printf("    shr%s %%cl, %s\n", shift_suffix, ebx);
                    printf("    cmp%s %s, %s\n", cmp_suffix, ebx, eax);
                    printf("    jg _L_safe_signed_shift_invalid_%d\n", guard_id);
                    printf("    shl%s %%cl, %s\n", shift_suffix, eax);
                } else {
                    printf("    shr%s %%cl, %s\n", shift_suffix, eax);
                }

                printf("    jmp _L_safe_signed_shift_done_%d\n", guard_id);
                printf("_L_safe_signed_shift_invalid_%d:\n", guard_id);
                printf("_L_safe_signed_shift_done_%d:\n", guard_id);

                if (insn.pd >= 0 && insn.pd != 0) {
                    if (sz < 4)
                        printf("    movl %%eax, %s\n", preg_name_by_size(insn.pd, 4));
                    else
                        printf("    %s %s, %s\n", mov_calc, eax, preg_name_by_size(insn.pd, calc_sz));
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    if (sz < 4)
                        printf("    %s %s, %d(%%rbp)\n", mov_mnemonic(sz), preg_name_by_size(0, sz),
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    else
                        printf("    %s %s, %d(%%rbp)\n", mov_calc, eax,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_CSMITH_SAFE_LSHIFT:
            case MOP_CSMITH_SAFE_RSHIFT: {
                int sz = insn.op_size > 0 ? insn.op_size : 4;
                bool sz64 = (sz == 8);
                int calc_sz = sz64 ? 8 : 4;
                const char *eax = preg_name_by_size(0, calc_sz);
                const char *ebx = preg_name_by_size(1, calc_sz);
                const char *left_reg_name = preg_name_by_size(0, sz < 4 ? sz : calc_sz);
                const char *mov_calc = mov_mnemonic(calc_sz);
                const char *cmp_suffix = sz64 ? "q" : "l";
                const char *shift_suffix = sz64 ? "q" : "l";

                bool left_spilled = (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0]));
                bool right_spilled = (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1]));
                int left_reg = left_spilled ? -1 : insn.ps[0];
                int right_reg = right_spilled ? -1 : insn.ps[1];
                bool left_loaded = false;

                auto load_left_to_eax = [&]() {
                    if (left_spilled) {
                        if (sz < 4) {
                            printf("    %s %d(%%rbp), %%eax\n", movzx_mnemonic(sz, 4),
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                        } else {
                            printf("    %s %d(%%rbp), %s\n", mov_calc,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), eax);
                        }
                    } else if (left_reg >= 0) {
                        if (sz < 4) {
                            printf("    %s %s, %%eax\n", movzx_mnemonic(sz, 4),
                                   preg_name_by_size(left_reg, sz));
                        } else if (left_reg != 0) {
                            printf("    %s %s, %s\n", mov_calc,
                                   preg_name_by_size(left_reg, calc_sz), eax);
                        }
                    }
                };

                if (!left_spilled && left_reg == 2) {
                    load_left_to_eax();
                    left_loaded = true;
                }

                if (right_spilled) {
                    printf("    movl %d(%%rbp), %%ecx\n",
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack));
                } else if (right_reg >= 0 && right_reg != 2) {
                    printf("    movl %s, %%ecx\n", preg_name(right_reg));
                }

                if (!left_loaded)
                    load_left_to_eax();

                static int safe_shift_guard_id = 0;
                int guard_id = safe_shift_guard_id++;
                if (!insn.is_unsigned) {
                    printf("    testl %%ecx, %%ecx\n");
                    printf("    js _L_safe_shift_invalid_%d\n", guard_id);
                }
                printf("    cmpl $32, %%ecx\n");
                printf("    jae _L_safe_shift_invalid_%d\n", guard_id);

                if (insn.op == MOP_CSMITH_SAFE_LSHIFT) {
                    if (sz64) {
                        printf("    movq $-1, %%rbx\n");
                    } else {
                        unsigned long long max_val = (sz == 1) ? 0xffULL :
                                                     (sz == 2) ? 0xffffULL : 0xffffffffULL;
                        printf("    movl $%llu, %%ebx\n", max_val);
                    }
                    printf("    shr%s %%cl, %s\n", shift_suffix, ebx);
                    printf("    cmp%s %s, %s\n", cmp_suffix, ebx, eax);
                    printf("    ja _L_safe_shift_invalid_%d\n", guard_id);
                    printf("    shl%s %%cl, %s\n", shift_suffix, eax);
                } else {
                    printf("    shr%s %%cl, %s\n", shift_suffix, eax);
                }

                printf("    jmp _L_safe_shift_done_%d\n", guard_id);
                printf("_L_safe_shift_invalid_%d:\n", guard_id);
                printf("_L_safe_shift_done_%d:\n", guard_id);

                if (insn.pd >= 0 && insn.pd != 0) {
                    if (sz < 4) {
                        printf("    movl %%eax, %s\n", preg_name_by_size(insn.pd, 4));
                    } else {
                        printf("    %s %s, %s\n", mov_calc, eax,
                               preg_name_by_size(insn.pd, calc_sz));
                    }
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    if (sz < 4) {
                        printf("    %s %s, %d(%%rbp)\n", mov_mnemonic(sz), left_reg_name,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    } else {
                        printf("    %s %s, %d(%%rbp)\n", mov_calc, eax,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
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

            case MOP_POPCNT:
            case MOP_PARITY: {
                int sz = (insn.op_size == 8) ? 8 : 4;
                const char *mn = (sz == 8) ? "popcntq" : "popcntl";
                int dp = insn.pd >= 0 ? insn.pd : 0;
                const char *dst = preg_name_by_size(dp, sz);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else {
                    const char *src = preg_name_by_size(insn.ps[0] >= 0 ? insn.ps[0] : dp, sz);
                    printf("    %s %s, %s\n", mn, src, dst);
                }
                if (insn.op == MOP_PARITY)
                    printf("    andl $1, %s\n", preg_name_by_size(dp, 4));
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movl %s, %d(%%rbp)\n", preg_name_by_size(dp, 4),
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_FFS: {
                int sz = (insn.op_size == 8) ? 8 : 4;
                int dp = insn.pd >= 0 ? insn.pd : 0;
                const char *dst = preg_name_by_size(dp, sz);
                const char *dst32 = preg_name_by_size(dp, 4);
                const char *mov_mn = mov_mnemonic(sz);
                const char *test_mn = (sz == 8) ? "testq" : "testl";
                const char *bsf_mn = (sz == 8) ? "bsfq" : "bsfl";
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mov_mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != dp) {
                    printf("    %s %s, %s\n", mov_mn, preg_name_by_size(insn.ps[0], sz), dst);
                }
                printf("    %s %s, %s\n", test_mn, dst, dst);
                printf("    je .L_lightc_ffs_zero_%s_%zu\n", mf.func_name.c_str(), i);
                printf("    %s %s, %s\n", bsf_mn, dst, dst);
                printf("    addl $1, %s\n", dst32);
                printf("    jmp .L_lightc_ffs_done_%s_%zu\n", mf.func_name.c_str(), i);
                printf(".L_lightc_ffs_zero_%s_%zu:\n", mf.func_name.c_str(), i);
                printf("    xorl %s, %s\n", dst32, dst32);
                printf(".L_lightc_ffs_done_%s_%zu:\n", mf.func_name.c_str(), i);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movl %s, %d(%%rbp)\n", dst32,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_CRC32QI: {
                int dp = insn.pd >= 0 ? insn.pd : 0;
                const char *dst32 = preg_name_by_size(dp, 4);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movl %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst32);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != dp) {
                    printf("    movl %s, %s\n", preg_name_by_size(insn.ps[0], 4), dst32);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    crc32b %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst32);
                } else {
                    printf("    crc32b %s, %s\n", preg_name_by_size(insn.ps[1] >= 0 ? insn.ps[1] : 0, 1), dst32);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movl %s, %d(%%rbp)\n", dst32,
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
                printf("    call %s\n", insn.label ? insn.label : "?");
                break;

            case MOP_SET_ARG: {
                // Batch consecutive SET_ARG instructions and resolve as parallel moves
                struct SetArgInfo {
                    int src_reg;     // physical register of source (-1 if spilled)
                    int dst_reg;     // ABI register ID of destination
                    int spill_off;   // spill offset (if spilled)
                    int op_size;
                    bool is_unsigned;
                };
                std::vector<SetArgInfo> batch;

                for (size_t j = i; j < mf.insns.size() && mf.insns[j].op == MOP_SET_ARG; j++) {
                    MInsn &sa = mf.insns[j];
                    SetArgInfo info;
                    info.dst_reg = (int)sa.imm;
                    info.op_size = sa.op_size;
                    info.is_unsigned = sa.is_unsigned;
                    if (sa.vs[0] >= 0 && ra->is_spilled(sa.vs[0])) {
                        info.src_reg = -1;
                        info.spill_off = spill_offset(ra->get_spill_slot(sa.vs[0]), var_stack);
                    } else {
                        info.src_reg = sa.ps[0];
                        info.spill_off = 0;
                    }
                    batch.push_back(info);
                }
                i += batch.size() - 1;  // advance past batch (loop will ++i)

                // Emit spilled-source moves first (stack→reg, no conflicts)
                std::vector<int> reg_moves;
                for (int k = 0; k < (int)batch.size(); k++) {
                    if (batch[k].src_reg < 0) {
                        const char *dst = preg_name_64_by_id(batch[k].dst_reg);
                        const char *dst32 = preg_name_32_by_id(batch[k].dst_reg);
                        int off = batch[k].spill_off;
                        int sz = batch[k].op_size;
                        if (sz > 0 && sz < 8) {
                            if (sz == 4 && !batch[k].is_unsigned)
                                printf("    movslq %d(%%rbp), %s\n", off, dst);
                            else if (sz == 4)
                                printf("    movl %d(%%rbp), %s\n", off, dst32);
                            else if (sz == 2 && !batch[k].is_unsigned)
                                printf("    movswq %d(%%rbp), %s\n", off, dst);
                            else if (sz == 2)
                                printf("    movzwq %d(%%rbp), %s\n", off, dst);
                            else if (sz == 1 && !batch[k].is_unsigned)
                                printf("    movsbq %d(%%rbp), %s\n", off, dst);
                            else
                                printf("    movzbq %d(%%rbp), %s\n", off, dst);
                        } else {
                            printf("    movq %d(%%rbp), %s\n", off, dst);
                        }
                    } else {
                        reg_moves.push_back(k);
                    }
                }

                // Resolve reg-to-reg moves with parallel move algorithm
                // Use %r11 (id 9) as temporary for cycle breaking
                std::vector<bool> done(batch.size(), false);
                for (int k : reg_moves) done[k] = false;

                auto emit_arg_reg_move = [&](int src, int dst, int sz, bool is_unsigned) {
                    const char *d64 = preg_name_64_by_id(dst);
                    if (sz > 0 && sz < 8) {
                        if (is_unsigned) {
                            if (sz == 4)
                                printf("    movl %s, %s\n", preg_name(src), preg_name_32_by_id(dst));
                            else if (sz == 2)
                                printf("    movzwq %s, %s\n", preg_name_16(src), d64);
                            else
                                printf("    movzbq %s, %s\n", preg_name_8(src), d64);
                        } else {
                            if (sz == 4)
                                printf("    movslq %s, %s\n", preg_name(src), d64);
                            else if (sz == 2)
                                printf("    movswq %s, %s\n", preg_name_16(src), d64);
                            else
                                printf("    movsbq %s, %s\n", preg_name_8(src), d64);
                        }
                    } else if (strcmp(preg_name_64(src), d64) != 0) {
                        printf("    movq %s, %s\n", preg_name_64(src), d64);
                    }
                };

                bool progress = true;
                while (progress) {
                    progress = false;
                    for (int k : reg_moves) {
                        if (done[k]) continue;
                        int src = batch[k].src_reg;
                        int dst = batch[k].dst_reg;
                        if (src == dst) {
                            emit_arg_reg_move(src, dst, batch[k].op_size, batch[k].is_unsigned);
                            done[k] = true;
                            progress = true;
                            continue;
                        }
                        // Check if dst is a source for another pending move
                        bool dst_is_src = false;
                        for (int m : reg_moves) {
                            if (!done[m] && m != k && batch[m].src_reg == dst) {
                                dst_is_src = true;
                                break;
                            }
                        }
                        if (!dst_is_src) {
                            // Safe to emit: dst not needed by anyone else
                            int sz = batch[k].op_size;
                            emit_arg_reg_move(src, dst, sz, batch[k].is_unsigned);
                            done[k] = true;
                            progress = true;
                        }
                    }
                }

                // Handle remaining cycles using %r11 as temp
                for (int k : reg_moves) {
                    if (done[k]) continue;
                    // Collect the cycle
                    std::vector<int> cycle;
                    int cur = k;
                    while (cur >= 0 && !done[cur]) {
                        cycle.push_back(cur);
                        done[cur] = true;
                        int dst = batch[cur].dst_reg;
                        int next = -1;
                        for (int m : reg_moves) {
                            if (!done[m] && batch[m].src_reg == dst) {
                                next = m;
                                break;
                            }
                        }
                        cur = next;
                    }
                    if (cycle.size() < 2) continue;

                    // Save first move's source to %r11
                    // (first.src == last.dst in the cycle)
                    printf("    movq %s, %%r11\n", preg_name_64(batch[cycle[0]].src_reg));
                    // Emit moves in REVERSE order (last to second):
                    // each move reads from its own src, which hasn't been overwritten yet
                    for (int ci = (int)cycle.size() - 1; ci >= 1; ci--) {
                        int midx = cycle[ci];
                        int sz = batch[midx].op_size;
                        int src = batch[midx].src_reg;
                        emit_arg_reg_move(src, batch[midx].dst_reg, sz, batch[midx].is_unsigned);
                    }
                    // First move: source is %r11 (saved)
                    int first = cycle[0];
                    int sz = batch[first].op_size;
                    const char *d = preg_name_64_by_id(batch[first].dst_reg);
                    if (sz > 0 && sz < 8) {
                        if (batch[first].is_unsigned) {
                            if (sz == 4) printf("    movl %%r11d, %s\n", preg_name_32_by_id(batch[first].dst_reg));
                            else if (sz == 2) printf("    movzwq %%r11w, %s\n", d);
                            else printf("    movzbq %%r11b, %s\n", d);
                        } else {
                            if (sz == 4) printf("    movslq %%r11d, %s\n", d);
                            else if (sz == 2) printf("    movswq %%r11w, %s\n", d);
                            else printf("    movsbq %%r11b, %s\n", d);
                        }
                    } else {
                        printf("    movq %%r11, %s\n", d);
                    }
                }
                break;
            }

            case MOP_SET_FARG: {
                // Move vreg to ABI float argument register
                // insn.imm = physical register ID (from TargetABI::assign_arg)
                const char *dst = preg_name_64_by_id((int)insn.imm);
                const char *mn = sse_move_mnemonic(insn);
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
                int frame = var_stack + ra->stack_slots() * 8;
                const auto &cs_regs = abi ? abi->callee_saved_regs() : std::vector<int>();
                int callee_save = (int)cs_regs.size() * 8;
                int total_below_rbp = frame + callee_save;
                total_below_rbp = (total_below_rbp + 15) & ~15;
                int subq_amount = total_below_rbp - callee_save;
                if (subq_amount > 0)
                    printf("    addq $%d, %%rsp\n", subq_amount);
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

            case MOP_PUSH_ARG: {
                // Push argument onto stack before call
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    pushq %d(%%rbp)\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                } else if (insn.ps[0] >= 0) {
                    printf("    pushq %s\n", preg_name_64(insn.ps[0]));
                }
                break;
            }

            case MOP_STORE_STACK_ARG: {
                int sz = insn.op_size > 0 ? insn.op_size : 8;
                const char *mn = mov_mnemonic(sz);
                long long off = (long long)insn.imm;
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    const char *tmp = preg_name_by_size(9, sz);  // %r11*
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), tmp);
                    printf("    %s %s, %lld(%%rsp)\n", mn, tmp, off);
                } else if (insn.ps[0] >= 0) {
                    printf("    %s %s, %lld(%%rsp)\n", mn,
                           preg_name_by_size(insn.ps[0], sz), off);
                }
                break;
            }

            case MOP_STORE_SRET: {
                // Store to sret buffer: *(sret_ptr + fp_offset) = vs[0]
                // sret pointer is in %rdi (first arg) — but callee may have saved it
                // We use indirect store: the sret ptr is expected in a vreg
                // For now, emit as indirect store from a known register
                int off = insn.fp_offset;
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    // Load spilled value to a temp, then store indirect
                    printf("    movq %d(%%rbp), %%rax\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                    printf("    movq %%rax, %d(%%rdi)\n", off);
                } else if (insn.ps[0] >= 0) {
                    const char *src = preg_name_64(insn.ps[0]);
                    printf("    movq %s, %d(%%rdi)\n", src, off);
                }
                break;
            }

            case MOP_ADJSP: {
                // Adjust stack pointer after call with stack args
                if (insn.imm > 0) {
                    printf("    subq $%lld, %%rsp\n", (long long)insn.imm);
                } else if (insn.imm < 0) {
                    printf("    addq $%lld, %%rsp\n", -(long long)insn.imm);
                }
                break;
            }

            case MOP_RET_STRUCT2: {
                int sz = insn.op_size > 0 ? insn.op_size : 16;
                int first = sz < 8 ? sz : 8;
                emit_load_aggregate_reg_from_stack(insn.fp_offset, first,
                                                   "%rax", "%eax");
                int tail = sz - 8;
                if (tail >= 8) {
                    printf("    movq %d(%%rbp), %%rdx\n", insn.fp_offset + 8);
                } else if (tail > 0) {
                    emit_load_aggregate_reg_from_stack(insn.fp_offset + 8, tail,
                                                       "%rdx", "%edx");
                }
                break;
            }

            case MOP_CAPTURE_STRUCT2: {
                int sz = insn.op_size > 0 ? insn.op_size : 16;
                int first = sz < 8 ? sz : 8;
                emit_store_aggregate_reg_to_stack(insn.fp_offset, first,
                                                  "%rax", "%eax", "%ax", "%al");
                int tail = sz - 8;
                if (tail >= 8) {
                    printf("    movq %%rdx, %d(%%rbp)\n", insn.fp_offset + 8);
                } else if (tail > 0) {
                    emit_store_aggregate_reg_to_stack(insn.fp_offset + 8, tail,
                                                      "%rdx", "%edx", "%dx", "%dl");
                }
                break;
            }

            case MOP_SET_AGGREGATE_ARG: {
                int sz = insn.op_size > 0 ? insn.op_size : 8;
                emit_load_aggregate_reg_from_stack(
                    insn.fp_offset,
                    sz,
                    preg_name_by_size_by_id(insn.abi_index, 8),
                    preg_name_by_size_by_id(insn.abi_index, 4));
                break;
            }

            case MOP_STORE_AGGREGATE_ARG: {
                int sz = insn.op_size > 0 ? insn.op_size : 8;
                emit_store_aggregate_reg_to_stack(
                    insn.fp_offset,
                    sz,
                    preg_name_by_size_by_id(insn.abi_index, 8),
                    preg_name_by_size_by_id(insn.abi_index, 4),
                    preg_name_by_size_by_id(insn.abi_index, 2),
                    preg_name_by_size_by_id(insn.abi_index, 1));
                break;
            }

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

            case MOP_SET_EAX:
                printf("    movl $%d, %%eax\n", (int)insn.imm);
                break;

            case MOP_LOAD_IND: {
                // Indirect load: vd = [vs[0]]
                // Base pointer is always 64-bit; loaded value may be 32 or 64 bit
                const char *src = preg_name_64(insn.ps[0] >= 0 ? insn.ps[0] : 0);
                bool dst64 = machine_value_is_pointer(insn) || machine_value_size(insn, 4) == 8 ||
                             (insn.vd >= 0 && ptr_vregs.count(insn.vd));
                int sz = machine_value_size(insn, dst64 ? 8 : 4);
                int preg_d = insn.pd >= 0 ? insn.pd : 0;
                // movzbl/movzwl zero-extends to 32-bit, so dest must be 32-bit register
                int dst_sz = (sz <= 2) ? 4 : sz;
                const char *dst = preg_name_by_size(preg_d, dst_sz);
                const char *ld;
                if (sz == 8) ld = "movq";
                else if (sz <= 2) ld = machine_value_is_unsigned(insn) ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                else ld = "movl";
                const char *st = (sz == 8) ? "movq" : "movl";
                // Load base pointer (always 64-bit) if spilled
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movq %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), src);
                }
                if (insn.imm != 0)
                    printf("    %s %d(%s), %s\n", ld, (int)insn.imm, src, dst);
                else
                    printf("    %s (%s), %s\n", ld, src, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", st,
                           preg_name_by_size(preg_d, (sz == 8) ? 8 : 4),
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_STORE_IND: {
                // Indirect store: [vs[0] + imm] = vs[1]
                // Base pointer is always 64-bit; stored value may be 32 or 64 bit
                const char *base = preg_name_64(insn.ps[0] >= 0 ? insn.ps[0] : 0);
                bool val64 = machine_value_is_pointer(insn) || machine_value_size(insn, 4) == 8 ||
                             (insn.vs[1] >= 0 && ptr_vregs.count(insn.vs[1]));
                int sz = machine_value_size(insn, val64 ? 8 : 4);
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
                if (insn.imm != 0)
                    printf("    %s %s, %d(%s)\n", st_mn, val, (int)insn.imm, base);
                else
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
                const char *name = insn.label ? insn.label : "?";
                int goff = (int)insn.fp_offset;
                const char *off_str = "";
                char off_buf[32];
                if (goff != 0) {
                    snprintf(off_buf, sizeof(off_buf), "%+d", goff);
                    off_str = off_buf;
                }
                printf("    leaq %s%s(%%rip), %s\n", name, off_str, dst);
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
                int sz = machine_value_size(insn, 4);
                int preg_d = insn.pd >= 0 ? insn.pd : 0;
                const char *name = insn.label ? insn.label : "unknown";
                int goff = (int)insn.fp_offset;  // offset from global label (for struct eightbytes)
                const char *off_str = "";
                char off_buf[32];
                if (goff != 0) {
                    snprintf(off_buf, sizeof(off_buf), "%+d", goff);
                    off_str = off_buf;
                }
                if (sz <= 2) {
                    const char *mn = machine_value_is_unsigned(insn) ? movzx_mnemonic(sz, 4) : movsx_mnemonic(sz, 4);
                    const char *dst = preg_name_by_size(preg_d, 4);
                    printf("    %s %s%s(%%rip), %s\n", mn, name, off_str, dst);
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    movl %s, %d(%%rbp)\n", dst,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                } else {
                    const char *mn = mov_mnemonic(sz);
                    const char *dst = preg_name_by_size(preg_d, sz);
                    printf("    %s %s%s(%%rip), %s\n", mn, name, off_str, dst);
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    %s %s, %d(%%rbp)\n", mn, dst,
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                }
                break;
            }

            case MOP_STORE_GLOBAL: {
                int sz = machine_value_size(insn, 4);
                const char *mn = mov_mnemonic(sz);
                int src_preg = insn.ps[0] >= 0 ? insn.ps[0] : 0;
                const char *name = insn.label ? insn.label : "unknown";
                int goff = (int)insn.fp_offset;
                const char *off_str = "";
                char off_buf[32];
                if (goff != 0) {
                    snprintf(off_buf, sizeof(off_buf), "%+d", goff);
                    off_str = off_buf;
                }
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    const char *tmp = preg_name_by_size(src_preg, sz);
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), tmp);
                    printf("    %s %s, %s%s(%%rip)\n", mn, tmp, name, off_str);
                } else {
                    const char *src = preg_name_by_size(src_preg, sz);
                    printf("    %s %s, %s%s(%%rip)\n", mn, src, name, off_str);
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
                const char *mn = sse_move_mnemonic(insn);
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
                    int abi_xmm_index = is_xmm_reg(insn.abi_index) ? insn.abi_index : 14;
                    const char* abi_xmm = xmm_name(abi_xmm_index);
                    if (insn.vs[0] >= 0) {
                        // Return: move source into the ABI SSE return register.
                        if (ra->is_spilled(insn.vs[0])) {
                            printf("    %s %d(%%rbp), %s\n", mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack),
                                   abi_xmm);
                        } else if (insn.ps[0] >= 0 && insn.ps[0] != abi_xmm_index) {
                            printf("    %s %s, %s\n", mn, xmm_name(insn.ps[0]), abi_xmm);
                        }
                    } else {
                        // Capture return: move the ABI SSE return register to assigned register.
                        const char* store_src = abi_xmm;
                        if (insn.pd >= 0) {
                            const char* dst = xmm_name(insn.pd);
                            if (insn.pd != abi_xmm_index)
                                printf("    %s %s, %s\n", mn, abi_xmm, dst);
                            store_src = dst;
                        }
                        if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                            printf("    %s %s, %d(%%rbp)\n", mn, store_src,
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
                const char *dst = insn.abi_reg == ABI_RETURN_SSE
                    ? xmm_name(is_xmm_reg(insn.abi_index) ? insn.abi_index : 14)
                    : xmm_name(insn.pd >= 0 ? insn.pd : 14);
                const char *mn = sse_move_mnemonic(insn);
                printf("    %s %d(%%rbp), %s\n", mn, insn.fp_offset, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", mn, dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_FSTORE: {
                const char *src = xmm_name(insn.ps[0] >= 0 ? insn.ps[0] : 14);
                const char *mn = sse_move_mnemonic(insn);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %s\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), src);
                }
                printf("    %s %s, %d(%%rbp)\n", mn, src, insn.fp_offset);
                break;
            }

            case MOP_FLOAD_GLOBAL: {
                const char *dst = insn.abi_reg == ABI_RETURN_SSE
                    ? xmm_name(is_xmm_reg(insn.abi_index) ? insn.abi_index : 14)
                    : xmm_name(insn.pd >= 0 ? insn.pd : 14);
                const char *mn = sse_move_mnemonic(insn);
                const char *name = insn.label ? insn.label : "unknown";
                int goff = (int)insn.fp_offset;
                const char *off_str = "";
                char off_buf[32];
                if (goff != 0) {
                    snprintf(off_buf, sizeof(off_buf), "%+d", goff);
                    off_str = off_buf;
                }
                printf("    %s %s%s(%%rip), %s\n", mn, name, off_str, dst);
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    %s %s, %d(%%rbp)\n", mn, dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_FSTORE_GLOBAL: {
                const char *src = xmm_name(insn.ps[0] >= 0 ? insn.ps[0] : 14);
                const char *mn = sse_move_mnemonic(insn);
                const char *name = insn.label ? insn.label : "unknown";
                int goff = (int)insn.fp_offset;
                const char *off_str = "";
                char off_buf[32];
                if (goff != 0) {
                    snprintf(off_buf, sizeof(off_buf), "%+d", goff);
                    off_str = off_buf;
                }
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    %s %d(%%rbp), %%xmm15\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                    src = "%xmm15";
                }
                printf("    %s %s, %s%s(%%rip)\n", mn, src, name, off_str);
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
                const char *dst = insn.abi_reg == ABI_RETURN_SSE
                    ? xmm_name(is_xmm_reg(insn.abi_index) ? insn.abi_index : 14)
                    : xmm_name(insn.pd >= 0 ? insn.pd : 14);
                const char *mn = sse_move_mnemonic(insn);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movq %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), base);
                }
                if (insn.imm != 0)
                    printf("    %s %ld(%s), %s\n", mn, (long)insn.imm, base, dst);
                else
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
                const char *mn = sse_move_mnemonic(insn);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movq %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), base);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    %s %d(%%rbp), %%xmm15\n", mn,
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack));
                    val = "%xmm15";
                }
                if (insn.imm != 0)
                    printf("    %s %s, %ld(%s)\n", mn, val, (long)insn.imm, base);
                else
                    printf("    %s %s, (%s)\n", mn, val, base);
                break;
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
