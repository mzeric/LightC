#include "isel.h"
#include "backend_pipeline.h"
#include "codegen.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace std;

// ── ISelContext Implementation ───────────────────────────────

ISelContext::ISelContext(LocationManager &locs, MachineFunction &mf)
    : locs_(locs), mf_(mf), label_counter_(0), string_label_counter_(0) {}

string ISelContext::new_label() {
    char buf[32];
    snprintf(buf, sizeof(buf), ".L%d", label_counter_++);
    return string(buf);
}

string ISelContext::get_label(anode label_node) {
    if (!label_node)
        return new_label();

    if (anode_code(label_node) == IR_LABEL) {
        anode_label *lbl = (anode_label*)label_node;
        string key(lbl->label);
        auto it = label_map_.find(key);
        if (it != label_map_.end())
            return it->second;
        string asm_label = string(".L_") + lbl->label;
        for (size_t i = 0; i < asm_label.size(); i++) {
            if (!isalnum(asm_label[i]) && asm_label[i] != '_')
                asm_label[i] = '_';
        }
        label_map_[key] = asm_label;
        return asm_label;
    }

    return new_label();
}

// ── MInsn-based emit_expr: returns vreg id ──────────────────────────

static bool is_simple_expr(anode expr) {
    if (!expr) return true;
    int code = anode_code(expr);
    return code == INTEGER_CST || code == VAR_DECL || code == IR_SSA_NAME;
}

int ISelContext::emit_expr(anode expr) {
    if (!expr) {
        return -1;
    }

    int code = anode_code(expr);

    switch (code) {
    case INTEGER_CST: {
        int64_t val = (int64_t)((anode_int_cst*)expr)->int_cst;
        int vd = mf_.new_vreg();
        MInsn insn;
        insn.op = MOP_MOV_IMM;
        insn.vd = vd;
        insn.imm = val;
        if (expr->type)
            insn.op_size = expr->type->size();
        if (insn.op_size < 8 && (val > INT32_MAX || val < INT32_MIN))
            insn.op_size = 8;
        mf_.emit(insn);
        return vd;
    }
    case VAR_DECL: {
        locs_.alloc(expr);
        int vd = mf_.new_vreg();
        MInsn insn;
        insn.op = MOP_LOAD;
        insn.vd = vd;
        insn.fp_offset = locs_.get_offset(expr);
        mf_.emit(insn);
        return vd;
    }
    case IR_SSA_NAME: {
        anode var = ((anode_ssa_name*)expr)->var;
        locs_.alloc(var);
        int vd = mf_.new_vreg();
        MInsn insn;
        insn.op = MOP_LOAD;
        insn.vd = vd;
        insn.fp_offset = locs_.get_offset(var);
        mf_.emit(insn);
        return vd;
    }
    case PLUS_EXPR:
        return emit_binary_add(ANODE_OPERAND(expr, 0), ANODE_OPERAND(expr, 1));
    case MINUS_EXPR:
        return emit_binary_sub(ANODE_OPERAND(expr, 0), ANODE_OPERAND(expr, 1));
    case MULT_EXPR:
        return emit_binary_mul(ANODE_OPERAND(expr, 0), ANODE_OPERAND(expr, 1));
    case TRUNC_DIV_EXPR:
        return emit_binary_div(ANODE_OPERAND(expr, 0), ANODE_OPERAND(expr, 1));
    case MODIFY_EXPR: {
        anode lhs = ANODE_OPERAND(expr, 0);
        anode rhs = ANODE_OPERAND(expr, 1);
        int vr = emit_expr(rhs);
        if (lhs && anode_code(lhs) == VAR_DECL) {
            locs_.alloc(lhs);
            MInsn store;
            store.op = MOP_STORE;
            store.vs[0] = vr;
            store.fp_offset = locs_.get_offset(lhs);
            mf_.emit(store);
        } else if (lhs && anode_code(lhs) == MEM_REF) {
            anode base = ANODE_OPERAND(lhs, 0);
            anode offset_node = ANODE_OPERAND(lhs, 1);
            int vbase = emit_expr(base);
            int offset = 0;
            if (offset_node && anode_code(offset_node) == INTEGER_CST)
                offset = (int)((anode_int_cst*)offset_node)->int_cst;

            if (offset == 0) {
                MInsn store;
                store.op = MOP_STORE_IND;
                store.vs[0] = vbase;
                store.vs[1] = vr;
                mf_.emit(store);
            } else {
                int voff = mf_.new_vreg();
                MInsn mov_off;
                mov_off.op = MOP_MOV_IMM;
                mov_off.vd = voff;
                mov_off.imm = offset;
                mf_.emit(mov_off);

                int vaddr = mf_.new_vreg();
                MInsn add;
                add.op = MOP_ADD;
                add.vd = vaddr;
                add.vs[0] = vbase;
                add.vs[1] = voff;
                mf_.emit(add);

                MInsn store;
                store.op = MOP_STORE_IND;
                store.vs[0] = vaddr;
                store.vs[1] = vr;
                mf_.emit(store);
            }
        }
        return vr;
    }
    case NEGATE_EXPR: {
        int va = emit_expr(ANODE_OPERAND(expr, 0));
        int vd = mf_.new_vreg();
        MInsn insn;
        insn.op = MOP_NEG;
        insn.vd = vd;
        insn.vs[0] = va;
        mf_.emit(insn);
        return vd;
    }
    case ADDR_EXPR: {
        anode operand = ANODE_OPERAND(expr, 0);
        if (operand && anode_code(operand) == VAR_DECL) {
            locs_.alloc(operand);
            int vd = mf_.new_vreg();
            MInsn insn;
            insn.op = MOP_LEA;
            insn.vd = vd;
            insn.fp_offset = locs_.get_offset(operand);
            mf_.emit(insn);
            return vd;
        }
        return mf_.new_vreg();
    }
    case MEM_REF: {
        anode base = ANODE_OPERAND(expr, 0);
        anode offset_node = ANODE_OPERAND(expr, 1);
        int vbase = emit_expr(base);
        int offset = 0;
        if (offset_node && anode_code(offset_node) == INTEGER_CST)
            offset = (int)((anode_int_cst*)offset_node)->int_cst;

        if (offset == 0) {
            int vd = mf_.new_vreg();
            MInsn insn;
            insn.op = MOP_LOAD_IND;
            insn.vd = vd;
            insn.vs[0] = vbase;
            mf_.emit(insn);
            return vd;
        } else {
            int voff = mf_.new_vreg();
            MInsn mov_off;
            mov_off.op = MOP_MOV_IMM;
            mov_off.vd = voff;
            mov_off.imm = offset;
            mf_.emit(mov_off);

            int vaddr = mf_.new_vreg();
            MInsn add;
            add.op = MOP_ADD;
            add.vd = vaddr;
            add.vs[0] = vbase;
            add.vs[1] = voff;
            mf_.emit(add);

            int vd = mf_.new_vreg();
            MInsn load;
            load.op = MOP_LOAD_IND;
            load.vd = vd;
            load.vs[0] = vaddr;
            mf_.emit(load);
            return vd;
        }
    }
    case CALL_EXPR: {
        anode func = ANODE_OPERAND(expr, 0);
        anode args = ANODE_OPERAND(expr, 1);
        const char* fn_name = "";
        if (func && anode_code(func) == VAR_DECL) {
            fn_name = IDENTIFIER_POINTER(decl_name(func));
        }
        // Store label permanently
        char* name_copy = strdup(fn_name ? fn_name : "");
        if (args) {
            anode arg = ANODE_VALUE(args);
            if (arg) {
                int vr = emit_expr(arg);
                // Move arg to %edi (handled in final emit)
                MInsn mov_arg;
                mov_arg.op = MOP_MOV_REG;
                mov_arg.vd = mf_.new_vreg();
                mov_arg.vs[0] = vr;
                mf_.emit(mov_arg);
            }
        }
        MInsn set_eax;
        set_eax.op = MOP_SET_EAX;
        set_eax.imm = 0;
        mf_.emit(set_eax);
        MInsn call;
        call.op = MOP_CALL;
        call.label = name_copy;
        mf_.emit(call);
        // Return value is in a new vreg (from %eax after call)
        int vd = mf_.new_vreg();
        MInsn ret_vreg;
        ret_vreg.op = MOP_MOV_REG;
        ret_vreg.vd = vd;
        ret_vreg.vs[0] = -2; // sentinel: "return from call"
        mf_.emit(ret_vreg);
        return vd;
    }
    case STRING_CST: {
        anode_string_cst *sc = (anode_string_cst*)expr;
        const char *raw = sc->pointer;
        std::string content;
        const char *s = raw;
        if (s[0] == '"') s++;
        const char *end = s + strlen(s);
        if (end > s && *(end-1) == '"') end--;
        content.assign(s, end);

        char lbl[32];
        snprintf(lbl, sizeof(lbl), ".LCS%d", string_label_counter_++);
        mf_.string_pool.push_back(std::make_pair(std::string(lbl), content));

        int vd = mf_.new_vreg();
        MInsn insn;
        insn.op = MOP_LEA_LABEL;
        insn.vd = vd;
        insn.label = strdup(lbl);
        insn.ptr_sz = true;
        mf_.emit(insn);
        return vd;
    }
    default:
        // Unhandled: allocate a vreg, return it
        return mf_.new_vreg();
    }
}

int ISelContext::emit_binary_add(anode a, anode b) {
    int va = emit_expr(a);
    int vb = emit_expr(b);
    int vd = mf_.new_vreg();
    MInsn insn;
    insn.op = MOP_ADD;
    insn.vd = vd;
    insn.vs[0] = va;
    insn.vs[1] = vb;
    mf_.emit(insn);
    return vd;
}

int ISelContext::emit_binary_sub(anode a, anode b) {
    int va = emit_expr(a);
    int vb = emit_expr(b);
    int vd = mf_.new_vreg();
    MInsn insn;
    insn.op = MOP_SUB;
    insn.vd = vd;
    insn.vs[0] = va;
    insn.vs[1] = vb;
    mf_.emit(insn);
    return vd;
}

int ISelContext::emit_binary_mul(anode a, anode b) {
    int va = emit_expr(a);
    int vb = emit_expr(b);
    int vd = mf_.new_vreg();
    MInsn insn;
    insn.op = MOP_MUL;
    insn.vd = vd;
    insn.vs[0] = va;
    insn.vs[1] = vb;
    mf_.emit(insn);
    return vd;
}

int ISelContext::emit_binary_div(anode a, anode b) {
    int va = emit_expr(a);
    int vb = emit_expr(b);
    int vd = mf_.new_vreg();
    MInsn insn;
    insn.op = MOP_DIV;
    insn.vd = vd;
    insn.vs[0] = va;
    insn.vs[1] = vb;
    mf_.emit(insn);
    return vd;
}

void ISelContext::emit_comparison(anode a, anode b) {
    int va = emit_expr(a);
    int vb = emit_expr(b);
    MInsn cmp;
    cmp.op = MOP_CMP;
    cmp.vs[0] = va;
    cmp.vs[1] = vb;
    mf_.emit(cmp);
}

static CC cond_code_to_cc(int cond_code) {
    switch (cond_code) {
    case LT_EXPR: return CC_LT;
    case LE_EXPR: return CC_LE;
    case GT_EXPR: return CC_GT;
    case GE_EXPR: return CC_GE;
    case EQ_EXPR: return CC_EQ;
    case NE_EXPR: return CC_NE;
    default: return CC_EQ;
    }
}

// ── MInsn-based emit_statement ──────────────────────────────────────

void ISelContext::emit_statement(anode stmt) {
    if (!stmt) return;

    int code = anode_code(stmt);

    switch (code) {
    case DECL_STMT: {
        anode decl_list = ANODE_OPERAND(stmt, 0);
        for (anode tl_iter = decl_list; tl_iter; tl_iter = ANODE_CHAIN(tl_iter)) {
            anode d = ANODE_VALUE(tl_iter);
            if (!d) continue;
            anode var = d;
            // Unwrap IR_SSA_NAME to get the underlying VAR_DECL
            if (anode_code(d) == IR_SSA_NAME)
                var = ((anode_ssa_name*)d)->var;
            if (anode_code(var) == VAR_DECL) {
                locs_.alloc(var);
                anode_decl *vd = (anode_decl*)var;
                if (vd->initial) {
                    int vr = emit_expr(vd->initial);
                    MInsn store;
                    store.op = MOP_STORE;
                    store.vs[0] = vr;
                    store.fp_offset = locs_.get_offset(var);
                    mf_.emit(store);
                }
            }
        }
        break;
    }
    case MODIFY_EXPR:
    case INIT_EXPR: {
        anode lhs = ANODE_OPERAND(stmt, 0);
        anode rhs = ANODE_OPERAND(stmt, 1);
        if (!lhs || !rhs) break;

        int vr = emit_expr(rhs);

        if (lhs && anode_code(lhs) == VAR_DECL) {
            locs_.alloc(lhs);
            MInsn store;
            store.op = MOP_STORE;
            store.vs[0] = vr;
            store.fp_offset = locs_.get_offset(lhs);
            mf_.emit(store);
        } else if (lhs && anode_code(lhs) == MEM_REF) {
            // Store through pointer (already normalized by lower.cc)
            anode base = ANODE_OPERAND(lhs, 0);
            anode offset_node = ANODE_OPERAND(lhs, 1);
            int vbase = emit_expr(base);
            int offset = 0;
            if (offset_node && anode_code(offset_node) == INTEGER_CST)
                offset = (int)((anode_int_cst*)offset_node)->int_cst;

            if (offset == 0) {
                MInsn store;
                store.op = MOP_STORE_IND;
                store.vs[0] = vbase;
                store.vs[1] = vr;
                mf_.emit(store);
            } else {
                int voff = mf_.new_vreg();
                MInsn mov_off;
                mov_off.op = MOP_MOV_IMM;
                mov_off.vd = voff;
                mov_off.imm = offset;
                mf_.emit(mov_off);

                int vaddr = mf_.new_vreg();
                MInsn add;
                add.op = MOP_ADD;
                add.vd = vaddr;
                add.vs[0] = vbase;
                add.vs[1] = voff;
                mf_.emit(add);

                MInsn store;
                store.op = MOP_STORE_IND;
                store.vs[0] = vaddr;
                store.vs[1] = vr;
                mf_.emit(store);
            }
        }
        break;
    }
    case IR_JUMP: {
        anode cond = ANODE_OPERAND(stmt, 0);
        anode true_label_node = ANODE_OPERAND(stmt, 1);
        char* true_label = strdup(get_label(true_label_node).c_str());

        if (cond) {
            int cond_code = anode_code(cond);
            if (cond_code >= LT_EXPR && cond_code <= NE_EXPR) {
                emit_comparison(ANODE_OPERAND(cond, 0), ANODE_OPERAND(cond, 1));
                MInsn jcc;
                jcc.op = MOP_JCC;
                jcc.cc = cond_code_to_cc(cond_code);
                jcc.label = true_label;
                mf_.emit(jcc);
            } else {
                emit_expr(cond);
                MInsn jcc;
                jcc.op = MOP_JCC;
                jcc.cc = CC_NE;
                jcc.label = true_label;
                mf_.emit(jcc);
            }
        }
        break;
    }
    case IR_GOTO: {
        anode target = ANODE_OPERAND(stmt, 0);
        char* target_label = strdup(get_label(target).c_str());
        MInsn jmp;
        jmp.op = MOP_JMP;
        jmp.label = target_label;
        mf_.emit(jmp);
        break;
    }
    case IR_LABEL: {
        // Labels handled at block level in select_instructions_mf
        break;
    }
    case RETURN_EXPR: {
        anode retval = ANODE_OPERAND(stmt, 0);
        if (retval) {
            int vr = emit_expr(retval);
            // The return value vreg will be mapped to %eax by RA/emit_final
            MInsn mov_ret;
            mov_ret.op = MOP_MOV_REG;
            mov_ret.vd = mf_.new_vreg(); // sentinel vreg for return value
            mov_ret.vs[0] = vr;
            mov_ret.is_spilled = false;
            // Mark as return by setting fp_offset to a sentinel
            mov_ret.fp_offset = -9999; // RET sentinel
            mf_.emit(mov_ret);
        }
        MInsn leave;
        leave.op = MOP_LEAVE;
        mf_.emit(leave);
        break;
    }
    case EXPR_STMT: {
        anode expr = ANODE_OPERAND(stmt, 0);
        if (expr)
            emit_expr(expr);
        break;
    }
    case IR_BRANCH: {
        anode cond = ANODE_OPERAND(stmt, 0);
        anode true_label_node = ANODE_OPERAND(stmt, 1);
        anode false_label_node = ANODE_OPERAND(stmt, 2);
        char* true_label = strdup(get_label(true_label_node).c_str());
        char* false_label = strdup(get_label(false_label_node).c_str());

        if (cond) {
            int cond_code = anode_code(cond);
            if (cond_code >= LT_EXPR && cond_code <= NE_EXPR) {
                emit_comparison(ANODE_OPERAND(cond, 0), ANODE_OPERAND(cond, 1));
                MInsn jcc;
                jcc.op = MOP_JCC;
                jcc.cc = cond_code_to_cc(cond_code);
                jcc.label = true_label;
                mf_.emit(jcc);
            }
        }
        MInsn jmp;
        jmp.op = MOP_JMP;
        jmp.label = false_label;
        mf_.emit(jmp);
        break;
    }
    case CALL_EXPR: {
        anode func = ANODE_OPERAND(stmt, 0);
        anode args = ANODE_OPERAND(stmt, 1);
        const char* fn_name = "";
        if (func) {
            anode name_node = decl_name(func);
            if (name_node && anode_code(name_node) == IDENTIFIER_NODE) {
                fn_name = IDENTIFIER_POINTER(name_node);
            }
        }
        char* name_copy = strdup(fn_name ? fn_name : "");
        if (args) {
            anode arg = ANODE_VALUE(args);
            if (arg) {
                int vr = emit_expr(arg);
                // move to %edi for call (handled in emit_final)
                MInsn mov_arg;
                mov_arg.op = MOP_MOV_REG;
                mov_arg.vd = mf_.new_vreg();
                mov_arg.vs[0] = vr;
                mf_.emit(mov_arg);
            }
        }
        MInsn set_eax;
        set_eax.op = MOP_SET_EAX;
        set_eax.imm = 0;
        mf_.emit(set_eax);
        MInsn call;
        call.op = MOP_CALL;
        call.label = name_copy;
        mf_.emit(call);
        break;
    }
    default:
        break;
    }
}

// ── New entry point: MachineFunction-based ──────────────────────────

void select_instructions_mf(basic_block_t *start, LocationManager &locs, MachineFunction &mf) {
    ISelContext selector(locs, mf);

    // Phase 1: Allocate locations for all variables
    for (basic_block_t *b = start; b && b != EXIT_BLOCK_PTR; b = b->next) {
        for (anode s = b->entry; s; s = ANODE_CHAIN(s)) {
            anode stmt = ANODE_VALUE(s);
            if (!stmt) continue;

            if (anode_code(stmt) == DECL_STMT) {
                anode decl_list = ANODE_OPERAND(stmt, 0);
                for (anode tl_iter = decl_list; tl_iter; tl_iter = ANODE_CHAIN(tl_iter)) {
                    anode d = ANODE_VALUE(tl_iter);
                    if (!d) continue;
                    if (anode_code(d) == VAR_DECL) {
                        locs.alloc(d);
                    }
                }
            } else if (anode_code(stmt) == MODIFY_EXPR) {
                anode lhs = ANODE_OPERAND(stmt, 0);
                if (lhs && anode_code(lhs) == VAR_DECL) {
                    locs.alloc(lhs);
                }
            }
        }
    }

    // Emit prologue
    MInsn prologue;
    prologue.op = MOP_PROLOGUE;
    prologue.imm = locs.stack_size();
    mf.emit(prologue);

    // Phase 2: Emit each block (use lowered IR if available)
    for (basic_block_t *b = start; b && b != EXIT_BLOCK_PTR; b = b->next) {
        anode seq = b->lower_ir ? b->lower_ir : b->entry;
        for (anode s = seq; s; s = ANODE_CHAIN(s)) {
            anode stmt = ANODE_VALUE(s);
            if (!stmt) continue;
            if (anode_code(stmt) == IR_LABEL) {
                MInsn label;
                label.op = MOP_LABEL;
                label.label = strdup(selector.get_label(stmt).c_str());
                mf.emit(label);
            } else {
                selector.emit_statement(stmt);
            }
        }
    }
}

// ── Old printf-based interface (kept for transition) ────────────────

string ISelContext::emit_expr_asm(anode expr) {
    if (!expr) return "%eax";

    int code = anode_code(expr);

    switch (code) {
    case INTEGER_CST: {
        int64_t val = (int64_t)((anode_int_cst*)expr)->int_cst;
        if (val > INT32_MAX || val < INT32_MIN)
            printf("    movabsq $%lld, %%rax\n", (long long)val);
        else
            printf("    movl $%d, %%eax\n", (int)val);
        return "%eax";
    }
    case VAR_DECL: {
        locs_.alloc(expr);
        printf("    movl %s, %%eax\n", locs_.ref(expr).c_str());
        return "%eax";
    }
    case PLUS_EXPR:
        return emit_binary_op(ANODE_OPERAND(expr, 0), ANODE_OPERAND(expr, 1),
                              "addl", false);
    case MINUS_EXPR:
        return emit_binary_op(ANODE_OPERAND(expr, 0), ANODE_OPERAND(expr, 1),
                              "subl", true);
    case MULT_EXPR:
        return emit_binary_op(ANODE_OPERAND(expr, 0), ANODE_OPERAND(expr, 1),
                              "imull", false);
    case TRUNC_DIV_EXPR: {
        anode a = ANODE_OPERAND(expr, 0);
        anode b = ANODE_OPERAND(expr, 1);
        emit_expr_asm(b);
        printf("    movl %%eax, %%ecx\n");
        emit_expr_asm(a);
        printf("    cdq\n");
        printf("    idivl %%ecx\n");
        return "%eax";
    }
    case MODIFY_EXPR: {
        anode lhs = ANODE_OPERAND(expr, 0);
        anode rhs = ANODE_OPERAND(expr, 1);
        emit_expr_asm(rhs);
        if (anode_code(lhs) == VAR_DECL) {
            locs_.alloc(lhs);
            printf("    movl %%eax, %s\n", locs_.ref(lhs).c_str());
        }
        return "%eax";
    }
    case CALL_EXPR: {
        anode func = ANODE_OPERAND(expr, 0);
        anode args = ANODE_OPERAND(expr, 1);
        const char* fn_name = "";
        if (func && anode_code(func) == VAR_DECL) {
            fn_name = IDENTIFIER_POINTER(decl_name(func));
        }
        if (args) {
            anode arg = ANODE_VALUE(args);
            if (arg && anode_code(arg) == STRING_CST) {
                static int str_counter = 0;
                int id = str_counter++;
                const char* str = ((anode_string_cst*)arg)->pointer;
                if (str && str[0] == '"') str++;
                char* end = str ? (char*)strrchr(str, '"') : NULL;
                if (end) *end = '\0';
                printf("    leaq .LSTR%d(%%rip), %%rdi\n", id);
                printf("    .section .rodata\n");
                printf(".LSTR%d:\n", id);
                printf("    .asciz \"%s\"\n", str ? str : "");
                printf("    .text\n");
            } else if (arg) {
                emit_expr_asm(arg);
                printf("    movl %%eax, %%edi\n");
            }
        }
        printf("    call %s\n", fn_name);
        return "%eax";
    }
    default:
        return "%eax";
    }
}

string ISelContext::emit_binary_op(anode a, anode b,
                                            const char* op, bool is_sub) {
    if (is_sub) {
        if (is_simple_expr(b)) {
            emit_expr_asm(b);
            printf("    movl %%eax, %%ecx\n");
            emit_expr_asm(a);
        } else {
            emit_expr_asm(b);
            printf("    pushq %%rax\n");
            emit_expr_asm(a);
            printf("    popq %%rcx\n");
        }
        printf("    subl %%ecx, %%eax\n");
    } else {
        if (is_simple_expr(b)) {
            emit_expr_asm(a);
            printf("    movl %%eax, %%ecx\n");
            emit_expr_asm(b);
        } else {
            emit_expr_asm(a);
            printf("    pushq %%rax\n");
            emit_expr_asm(b);
            printf("    popq %%rcx\n");
        }
        printf("    %s %%ecx, %%eax\n", op);
    }
    return "%eax";
}

void ISelContext::emit_statement_asm(anode stmt) {
    if (!stmt) return;

    int code = anode_code(stmt);

    switch (code) {
    case DECL_STMT: {
        anode decl_list = ANODE_OPERAND(stmt, 0);
        for (anode tl_iter = decl_list; tl_iter; tl_iter = ANODE_CHAIN(tl_iter)) {
            anode d = ANODE_VALUE(tl_iter);
            if (!d) continue;
            if (anode_code(d) == VAR_DECL) {
                locs_.alloc(d);
            }
        }
        break;
    }
    case MODIFY_EXPR: {
        anode lhs = ANODE_OPERAND(stmt, 0);
        anode rhs = ANODE_OPERAND(stmt, 1);
        if (!lhs || !rhs) break;
        emit_expr_asm(rhs);
        if (anode_code(lhs) == VAR_DECL) {
            locs_.alloc(lhs);
            printf("    movl %%eax, %s\n", locs_.ref(lhs).c_str());
        }
        break;
    }
    case INIT_EXPR: {
        anode lhs = ANODE_OPERAND(stmt, 0);
        anode rhs = ANODE_OPERAND(stmt, 1);
        if (!lhs || !rhs) break;
        emit_expr_asm(rhs);
        if (anode_code(lhs) == VAR_DECL) {
            locs_.alloc(lhs);
            printf("    movl %%eax, %s\n", locs_.ref(lhs).c_str());
        }
        break;
    }
    case IR_JUMP: {
        anode cond = ANODE_OPERAND(stmt, 0);
        anode true_label_node = ANODE_OPERAND(stmt, 1);
        string true_label = get_label(true_label_node);

        if (cond) {
            int cond_code = anode_code(cond);
            if (cond_code >= LT_EXPR && cond_code <= NE_EXPR) {
                anode a = ANODE_OPERAND(cond, 0);
                anode b = ANODE_OPERAND(cond, 1);
                if (a && b) {
                    emit_expr_asm(a);
                    printf("    movl %%eax, %%ecx\n");
                    emit_expr_asm(b);
                    printf("    cmpl %%eax, %%ecx\n");
                    switch (cond_code) {
                    case LT_EXPR: printf("    jl %s\n", true_label.c_str()); break;
                    case LE_EXPR: printf("    jle %s\n", true_label.c_str()); break;
                    case GT_EXPR: printf("    jg %s\n", true_label.c_str()); break;
                    case GE_EXPR: printf("    jge %s\n", true_label.c_str()); break;
                    case EQ_EXPR: printf("    je %s\n", true_label.c_str()); break;
                    case NE_EXPR: printf("    jne %s\n", true_label.c_str()); break;
                    }
                }
            } else {
                emit_expr_asm(cond);
                printf("    testl %%eax, %%eax\n");
                printf("    jne %s\n", true_label.c_str());
            }
        }
        break;
    }
    case IR_GOTO: {
        anode target = ANODE_OPERAND(stmt, 0);
        string target_label = get_label(target);
        printf("    jmp %s\n", target_label.c_str());
        break;
    }
    case IR_LABEL:
        break;
    case RETURN_EXPR: {
        anode retval = ANODE_OPERAND(stmt, 0);
        if (retval) {
            emit_expr_asm(retval);
        }
        printf("    leave\n");
        printf("    ret\n");
        break;
    }
    case EXPR_STMT: {
        anode expr = ANODE_OPERAND(stmt, 0);
        if (expr)
            emit_expr_asm(expr);
        break;
    }
    case IR_BRANCH: {
        anode cond = ANODE_OPERAND(stmt, 0);
        anode true_label_node = ANODE_OPERAND(stmt, 1);
        anode false_label_node = ANODE_OPERAND(stmt, 2);
        string true_label = get_label(true_label_node);
        string false_label = get_label(false_label_node);

        if (cond) {
            int cond_code = anode_code(cond);
            if (cond_code >= LT_EXPR && cond_code <= NE_EXPR) {
                anode a = ANODE_OPERAND(cond, 0);
                anode b = ANODE_OPERAND(cond, 1);
                if (a && b) {
                    emit_expr_asm(a);
                    printf("    movl %%eax, %%ecx\n");
                    emit_expr_asm(b);
                    printf("    cmpl %%eax, %%ecx\n");
                    switch (cond_code) {
                    case LT_EXPR: printf("    jl %s\n", true_label.c_str()); break;
                    case LE_EXPR: printf("    jle %s\n", true_label.c_str()); break;
                    case GT_EXPR: printf("    jg %s\n", true_label.c_str()); break;
                    case GE_EXPR: printf("    jge %s\n", true_label.c_str()); break;
                    case EQ_EXPR: printf("    je %s\n", true_label.c_str()); break;
                    case NE_EXPR: printf("    jne %s\n", true_label.c_str()); break;
                    }
                    printf("    jmp %s\n", false_label.c_str());
                }
            }
        }
        break;
    }
    case CALL_EXPR: {
        anode func = ANODE_OPERAND(stmt, 0);
        anode args = ANODE_OPERAND(stmt, 1);
        const char* fn_name = "";
        if (func) {
            anode name_node = decl_name(func);
            if (name_node && anode_code(name_node) == IDENTIFIER_NODE) {
                fn_name = IDENTIFIER_POINTER(name_node);
            }
        }
        if (args) {
            anode arg = ANODE_VALUE(args);
            if (arg && anode_code(arg) == STRING_CST) {
                static int str_counter = 0;
                int sid = str_counter++;
                const char* str = ((anode_string_cst*)arg)->pointer;
                if (str && str[0] == '"') str++;
                char* end = str ? (char*)strrchr(str, '"') : NULL;
                if (end) *end = '\0';
                printf("    leaq .LSTR%d(%%rip), %%rdi\n", sid);
                printf("    .section .rodata\n");
                printf(".LSTR%d:\n", sid);
                printf("    .asciz \"%s\"\n", str ? str : "");
                printf("    .text\n");
            } else if (arg) {
                emit_expr_asm(arg);
                printf("    movl %%eax, %%edi\n");
            }
        }
        printf("    call %s\n", fn_name);
        break;
    }
    default:
        break;
    }
}

void select_instructions(basic_block_t *start, LocationManager &locs) {
    MachineFunction dummy_mf;
    ISelContext selector(locs, dummy_mf);

    // Phase 1: Allocate locations
    for (basic_block_t *b = start; b && b != EXIT_BLOCK_PTR; b = b->next) {
        for (anode s = b->entry; s; s = ANODE_CHAIN(s)) {
            anode stmt = ANODE_VALUE(s);
            if (!stmt) continue;
            if (anode_code(stmt) == DECL_STMT) {
                anode decl_list = ANODE_OPERAND(stmt, 0);
                for (anode tl_iter = decl_list; tl_iter; tl_iter = ANODE_CHAIN(tl_iter)) {
                    anode d = ANODE_VALUE(tl_iter);
                    if (!d) continue;
                    if (anode_code(d) == VAR_DECL) {
                        locs.alloc(d);
                    }
                }
            } else if (anode_code(stmt) == MODIFY_EXPR) {
                anode lhs = ANODE_OPERAND(stmt, 0);
                if (lhs && anode_code(lhs) == VAR_DECL) {
                    locs.alloc(lhs);
                }
            }
        }
    }

    // Phase 2: Emit function header
    printf("    .text\n");
    printf("    .globl main\n");
    printf("main:\n");
    printf("    pushq %%rbp\n");
    printf("    movq %%rsp, %%rbp\n");
    int stack_size = locs.stack_size();
    if (stack_size > 0)
        printf("    subq $%d, %%rsp\n", stack_size);

    // Phase 3: Emit each block
    for (basic_block_t *b = start; b && b != EXIT_BLOCK_PTR; b = b->next) {
        for (anode s = b->entry; s; s = ANODE_CHAIN(s)) {
            anode stmt = ANODE_VALUE(s);
            if (!stmt) continue;
            if (anode_code(stmt) == IR_LABEL) {
                printf("%s:\n", selector.get_label(stmt).c_str());
            } else {
                selector.emit_statement_asm(stmt);
            }
        }
    }
}

// ── DirectISel (concrete InstructionSelector for backend_pipeline) ──

class DirectISel : public InstructionSelector {
public:
    void select(basic_block_t *start, LocationManager &locs,
                MachineFunction &mf) override {
        select_instructions_mf(start, locs, mf);
    }
    const char *name() const override { return "direct"; }
};

InstructionSelector* create_isel(IselType type) {
    switch (type) {
    case ISEL_BURG:
        // BurgISel is defined in codegen_burg.cc
        return create_burg_isel();
    case ISEL_DIRECT:
    default:
        return new DirectISel();
    }
}
