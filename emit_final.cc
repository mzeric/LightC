#include "emit_final.h"
#include "backend_pipeline.h"
#include <cstdio>
#include <cstring>
#include <vector>
#include <map>
#include <set>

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

static const char* preg_name(int r) {
    if (r < 0) return "?";
    static const char* names[] = {"%eax", "%ebx", "%ecx", "%edx"};
    if (r < 4) return names[r];
    return "?";
}

static const char* preg_name_64(int r) {
    if (r < 0) return "?";
    static const char* names[] = {"%rax", "%rbx", "%rcx", "%rdx"};
    if (r < 4) return names[r];
    return "?";
}

// Spill slot offset: 8 bytes per slot to accommodate 64-bit pointers
static int spill_offset(int slot, int var_stack) {
    return -(var_stack + (slot + 1) * 8);
}

void emit_final_assembly(MachineFunction &mf, MFRegisterAllocator *ra) {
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
    // Propagate: if MOV_REG/ADD/SUB/MUL src is pointer-sized, dst is too
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn &insn = mf.insns[i];
            if (insn.vd >= 0 && !ptr_vregs.count(insn.vd)) {
                bool src_is_ptr = false;
                if (insn.op == MOP_MOV_REG || insn.op == MOP_ADD || insn.op == MOP_SUB
                    || insn.op == MOP_MUL || insn.op == MOP_LOAD) {
                    if (insn.vs[0] >= 0 && ptr_vregs.count(insn.vs[0])) src_is_ptr = true;
                    if (insn.vs[1] >= 0 && ptr_vregs.count(insn.vs[1])) src_is_ptr = true;
                }
                if (src_is_ptr) {
                    ptr_vregs.insert(insn.vd);
                    changed = true;
                }
            }
        }
    }
    // vs[0] of indirect ops is always a pointer (address) — mark as pointer-sized
    for (size_t i = 0; i < mf.insns.size(); i++) {
        MInsn &insn = mf.insns[i];
        if ((insn.op == MOP_LOAD_IND || insn.op == MOP_STORE_IND) && insn.vs[0] >= 0) {
            ptr_vregs.insert(insn.vs[0]);
        }
    }
    // Re-propagate after adding indirect-op sources
    changed = true;
    while (changed) {
        changed = false;
        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn &insn = mf.insns[i];
            if (insn.op == MOP_MOV_REG && insn.vd >= 0 && insn.vs[0] >= 0) {
                if (ptr_vregs.count(insn.vs[0]) && !ptr_vregs.count(insn.vd)) {
                    ptr_vregs.insert(insn.vd);
                    changed = true;
                }
            }
        }
    }
    // Set ptr_sz flag on all insns that touch pointer-sized vregs
    for (size_t i = 0; i < mf.insns.size(); i++) {
        MInsn &insn = mf.insns[i];
        if (insn.vd >= 0 && ptr_vregs.count(insn.vd)) insn.ptr_sz = true;
        if (insn.vs[0] >= 0 && ptr_vregs.count(insn.vs[0])) insn.ptr_sz = true;
        if (insn.vs[1] >= 0 && ptr_vregs.count(insn.vs[1])) insn.ptr_sz = true;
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
                // Align to 16-byte boundary (ABI requirement)
                total = (total + 15) & ~15;
                printf("    .text\n");
                printf("    .globl main\n");
                printf("main:\n");
                printf("    pushq %%rbp\n");
                printf("    movq %%rsp, %%rbp\n");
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
                if (insn.vs[0] == -2) {
                    // Call return: already in %eax/%rax
                    if (insn.pd >= 0 && insn.pd != 0)
                        printf("    %s %s, %s\n", mn, pn(0), pn(insn.pd));
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    %s %s, %d(%%rbp)\n", mn,
                               pn(insn.pd >= 0 ? insn.pd : 0),
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                } else if (insn.fp_offset == -9999) {
                    // Return: load source into %eax/%rax
                    if (insn.vs[0] >= 0) {
                        if (ra->is_spilled(insn.vs[0])) {
                            printf("    %s %d(%%rbp), %s\n", mn,
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), pn(0));
                        } else if (insn.ps[0] >= 0 && insn.ps[0] != 0) {
                            printf("    %s %s, %s\n", mn, pn(insn.ps[0]), pn(0));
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

            case MOP_JCC:
                printf("    %s %s\n", jcc_name(insn.cc), insn.label ? insn.label : "?");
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

            case MOP_LEAVE:
                printf("    leave\n");
                printf("    ret\n");
                break;

            case MOP_NEG:
            case MOP_PUSH:
            case MOP_RET:
            case MOP_NOP:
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
            }
        }
    } else {
        // Fallback: fixed-register mode with per-vreg stack slots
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
                total = (total + 15) & ~15;
                printf("    .text\n");
                printf("    .globl main\n");
                printf("main:\n");
                printf("    pushq %%rbp\n");
                printf("    movq %%rsp, %%rbp\n");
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
                if (insn.vs[0] == -2) {
                    if (insn.vd >= 0)
                        printf("    %s %s, %d(%%rbp)\n", mn, r0, vreg_slot[insn.vd]);
                } else if (insn.fp_offset == -9999) {
                    if (insn.vs[0] >= 0)
                        printf("    %s %d(%%rbp), %s\n", mn, vreg_slot[insn.vs[0]], r0);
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

            case MOP_ADD:
                printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                printf("    addl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[1]]);
                printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;

            case MOP_SUB:
                printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                printf("    subl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[1]]);
                printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;

            case MOP_MUL:
                printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                printf("    imull %d(%%rbp), %%eax\n", vreg_slot[insn.vs[1]]);
                printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;

            case MOP_DIV:
                printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                printf("    cdq\n");
                printf("    movl %d(%%rbp), %%ecx\n", vreg_slot[insn.vs[1]]);
                printf("    idivl %%ecx\n");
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

            case MOP_JCC:
                printf("    %s %s\n", jcc_name(insn.cc), insn.label ? insn.label : "?");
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

            case MOP_RET:
                break;

            case MOP_LEAVE:
                printf("    leave\n");
                printf("    ret\n");
                break;

            case MOP_NOP:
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
            }
        }
    }
}

// ── X86_64Emitter (concrete CodeEmitter for backend_pipeline) ───────

class X86_64Emitter : public CodeEmitter {
public:
    void emit(MachineFunction &mf, MFRegisterAllocator *ra) override {
        emit_final_assembly(mf, ra);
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
