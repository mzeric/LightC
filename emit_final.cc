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

// Spill slot offset: starts after var area + any extra alignment
static int spill_offset(int slot, int var_stack) {
    return -(var_stack + (slot + 1) * 4);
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
                int total = var_stack + ra->stack_slots() * 4;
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

            case MOP_MOV_REG:
                if (insn.vs[0] == -2) {
                    // Call return: already in %eax
                    if (insn.pd >= 0 && insn.pd != 0)
                        printf("    movl %%eax, %s\n", preg_name(insn.pd));
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    movl %s, %d(%%rbp)\n",
                               preg_name(insn.pd >= 0 ? insn.pd : 0),
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                } else if (insn.fp_offset == -9999) {
                    // Return: load source into %eax
                    if (insn.vs[0] >= 0) {
                        if (ra->is_spilled(insn.vs[0])) {
                            printf("    movl %d(%%rbp), %%eax\n",
                                   spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                        } else if (insn.ps[0] >= 0 && insn.ps[0] != 0) {
                            printf("    movl %s, %%eax\n", preg_name(insn.ps[0]));
                        }
                    }
                } else {
                    // Regular move
                    const char* src = preg_name(insn.ps[0] >= 0 ? insn.ps[0] : 0);
                    const char* dst = preg_name(insn.pd >= 0 ? insn.pd : 0);
                    if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                        printf("    movl %d(%%rbp), %s\n",
                               spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                    } else if (strcmp(src, dst) != 0) {
                        printf("    movl %s, %s\n", src, dst);
                    }
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    movl %s, %d(%%rbp)\n",
                               dst, spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                }
                break;

            case MOP_LOAD:
                // Load from variable stack → physical register
                if (insn.pd >= 0) {
                    printf("    movl %d(%%rbp), %s\n", insn.fp_offset,
                           preg_name(insn.pd));
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    movl %s, %d(%%rbp)\n",
                               preg_name(insn.pd),
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                } else {
                    printf("    movl %d(%%rbp), %%eax\n", insn.fp_offset);
                    if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                        printf("    movl %%eax, %d(%%rbp)\n",
                               spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                    }
                }
                break;

            case MOP_STORE:
                // Store physical register → variable stack
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movl %d(%%rbp), %%eax\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                    printf("    movl %%eax, %d(%%rbp)\n", insn.fp_offset);
                } else if (insn.ps[0] >= 0) {
                    printf("    movl %s, %d(%%rbp)\n",
                           preg_name(insn.ps[0]), insn.fp_offset);
                } else {
                    printf("    movl %%eax, %d(%%rbp)\n", insn.fp_offset);
                }
                break;

            case MOP_ADD: {
                const char* dst = preg_name(insn.pd >= 0 ? insn.pd : 0);
                // Load vs[0] into dst
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movl %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    movl %s, %s\n", preg_name(insn.ps[0]), dst);
                }
                // Add vs[1]
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    addl %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0 && insn.ps[1] != insn.pd) {
                    printf("    addl %s, %s\n", preg_name(insn.ps[1]), dst);
                } else if (insn.ps[1] >= 0 && insn.ps[1] == insn.pd) {
                    // addl reg, reg is fine
                    printf("    addl %s, %s\n", preg_name(insn.ps[1]), dst);
                }
                // Spill result if needed
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movl %s, %d(%%rbp)\n", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_SUB: {
                const char* dst = preg_name(insn.pd >= 0 ? insn.pd : 0);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movl %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    movl %s, %s\n", preg_name(insn.ps[0]), dst);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    subl %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0) {
                    printf("    subl %s, %s\n", preg_name(insn.ps[1]), dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movl %s, %d(%%rbp)\n", dst,
                           spill_offset(ra->get_spill_slot(insn.vd), var_stack));
                }
                break;
            }

            case MOP_MUL: {
                const char* dst = preg_name(insn.pd >= 0 ? insn.pd : 0);
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movl %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack), dst);
                } else if (insn.ps[0] >= 0 && insn.ps[0] != insn.pd) {
                    printf("    movl %s, %s\n", preg_name(insn.ps[0]), dst);
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    imull %d(%%rbp), %s\n",
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack), dst);
                } else if (insn.ps[1] >= 0) {
                    printf("    imull %s, %s\n", preg_name(insn.ps[1]), dst);
                }
                if (insn.vd >= 0 && ra->is_spilled(insn.vd)) {
                    printf("    movl %s, %d(%%rbp)\n", dst,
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
                // Load vs[0] to %ecx, vs[1] to %eax, then cmpl
                if (insn.vs[0] >= 0 && ra->is_spilled(insn.vs[0])) {
                    printf("    movl %d(%%rbp), %%ecx\n",
                           spill_offset(ra->get_spill_slot(insn.vs[0]), var_stack));
                } else if (insn.ps[0] >= 0) {
                    printf("    movl %s, %%ecx\n", preg_name(insn.ps[0]));
                }
                if (insn.vs[1] >= 0 && ra->is_spilled(insn.vs[1])) {
                    printf("    movl %d(%%rbp), %%eax\n",
                           spill_offset(ra->get_spill_slot(insn.vs[1]), var_stack));
                } else if (insn.ps[1] >= 0) {
                    printf("    movl %s, %%eax\n", preg_name(insn.ps[1]));
                }
                printf("    cmpl %%eax, %%ecx\n");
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
            }
        }
    } else {
        // Fallback: fixed-register mode with per-vreg stack slots
        std::map<int, int> vreg_slot;
        int next_slot = -(var_stack + 4);

        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn &insn = mf.insns[i];
            if (insn.vd >= 0 && vreg_slot.find(insn.vd) == vreg_slot.end()) {
                vreg_slot[insn.vd] = next_slot;
                next_slot -= 4;
            }
        }

        int vreg_stack = -(next_slot + 4) - var_stack;

        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn &insn = mf.insns[i];

            switch (insn.op) {
            case MOP_PROLOGUE: {
                int total = var_stack + vreg_stack;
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

            case MOP_MOV_REG:
                if (insn.vs[0] == -2) {
                    if (insn.vd >= 0)
                        printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                } else if (insn.fp_offset == -9999) {
                    if (insn.vs[0] >= 0)
                        printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                } else {
                    if (insn.vs[0] >= 0)
                        printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                    if (insn.vd >= 0)
                        printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                }
                break;

            case MOP_LOAD:
                printf("    movl %d(%%rbp), %%eax\n", insn.fp_offset);
                if (insn.vd >= 0)
                    printf("    movl %%eax, %d(%%rbp)\n", vreg_slot[insn.vd]);
                break;

            case MOP_STORE:
                if (insn.vs[0] >= 0)
                    printf("    movl %d(%%rbp), %%eax\n", vreg_slot[insn.vs[0]]);
                printf("    movl %%eax, %d(%%rbp)\n", insn.fp_offset);
                break;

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
