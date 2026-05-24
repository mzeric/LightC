#include "codegen.h"
#include "isel.h"
#include "burg.h"
#include "emit_final.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace std;

// ── BURG Codegen (MInsn-based) ───────────────────────────────────────

class BurgCodegen : public Codegen {
    LocationManager &locs_;
    BurgMatcher matcher_;
    MachineFunction *mf_;
    int label_counter_;

public:
    BurgCodegen(LocationManager &locs) : locs_(locs), mf_(NULL), label_counter_(0) {
        init_burg_rules(matcher_);
    }

    const char* name() const override { return "burg-dag"; }

    void emit_function(basic_block_t *start) override {
        fprintf(stderr, "=== BURG DAG Code Generation ===\n");

        // Phase 1: Emit each block using BURG DAG
        // (variable allocation happens during emit_expr when VAR_DECL is encountered)
        // Emit placeholder prologue first, patch stack size after all allocations
        MInsn prologue;
        prologue.op = MOP_PROLOGUE;
        mf_->emit(prologue);
        int prologue_idx = mf_->insns.size() - 1;

        map<string, string> label_map;
        for (basic_block_t *b = start; b && b != EXIT_BLOCK_PTR; b = b->next) {
            // Use lowered IR if available, otherwise fall back to original AST
            anode seq = b->lower_ir ? b->lower_ir : b->entry;
            for (anode s = seq; s; s = ANODE_CHAIN(s)) {
                anode stmt = ANODE_VALUE(s);
                if (!stmt) continue;
                if (anode_code(stmt) == IR_LABEL) {
                    anode_label* lbl = (anode_label*)stmt;
                    string key(lbl->label);
                    string asm_label = ".L_" + key;
                    for (size_t i = 0; i < asm_label.size(); i++) {
                        if (!isalnum(asm_label[i]) && asm_label[i] != '_')
                            asm_label[i] = '_';
                    }
                    label_map[key] = asm_label;
                    MInsn label_insn;
                    label_insn.op = MOP_LABEL;
                    label_insn.label = strdup(asm_label.c_str());
                    mf_->emit(label_insn);
                } else {
                    emit_stmt(stmt, label_map);
                }
            }
        }

        // Patch prologue with actual stack size (aligned to 16)
        int raw_size = locs_.stack_size();
        int aligned_size = (raw_size + 15) & ~15;
        mf_->insns[prologue_idx].imm = aligned_size;

        fprintf(stderr, "=== BURG DAG Code Generation done ===\n");
    }

    // Set MachineFunction for MInsn output
    void set_mf(MachineFunction *mf) { mf_ = mf; }

private:
    string new_label() {
        char buf[32];
        snprintf(buf, sizeof(buf), ".L%d", label_counter_++);
        return string(buf);
    }

    string get_label_name(anode label_node, map<string,string>& label_map) {
        if (!label_node) return new_label();
        if (anode_code(label_node) == IR_LABEL) {
            anode_label* lbl = (anode_label*)label_node;
            string key(lbl->label);
            if (label_map.count(key)) return label_map[key];
            string asm_label = ".L_" + key;
            for (size_t i = 0; i < asm_label.size(); i++) {
                if (!isalnum(asm_label[i]) && asm_label[i] != '_')
                    asm_label[i] = '_';
            }
            label_map[key] = asm_label;
            return asm_label;
        }
        return new_label();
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

    void emit_stmt(anode stmt, map<string,string>& label_map) {
        int code = anode_code(stmt);

        switch (code) {
        case DECL_STMT: {
            anode decl_list = ANODE_OPERAND(stmt, 0);
            for (anode d = ANODE_VALUE(decl_list); d; d = ANODE_CHAIN(d)) {
                anode var = d;
                // Unwrap IR_SSA_NAME to get the underlying VAR_DECL
                if (anode_code(d) == IR_SSA_NAME)
                    var = ((anode_ssa_name*)d)->var;
                if (anode_code(var) == VAR_DECL) {
                    locs_.alloc(var);
                    // Emit store for initializer if present
                    anode_decl *vd = (anode_decl*)var;
                    if (vd->initial) {
                        int vr = emit_expr(vd->initial);
                        MInsn store;
                        store.op = MOP_STORE;
                        store.vs[0] = vr;
                        store.fp_offset = locs_.get_offset(var);
                        mf_->emit(store);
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

            // LHS is already normalized by lower.cc: only VAR_DECL or MEM_REF
            if (anode_code(lhs) == VAR_DECL) {
                locs_.alloc(lhs);
                MInsn store;
                store.op = MOP_STORE;
                store.vs[0] = vr;
                store.fp_offset = locs_.get_offset(lhs);
                mf_->emit(store);
            } else if (anode_code(lhs) == MEM_REF) {
                // Store through pointer: *ptr = value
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
                    mf_->emit(store);
                } else {
                    int voff = mf_->new_vreg();
                    MInsn mov_off;
                    mov_off.op = MOP_MOV_IMM;
                    mov_off.vd = voff;
                    mov_off.imm = offset;
                    mf_->emit(mov_off);

                    int vaddr = mf_->new_vreg();
                    MInsn add;
                    add.op = MOP_ADD;
                    add.vd = vaddr;
                    add.vs[0] = vbase;
                    add.vs[1] = voff;
                    mf_->emit(add);

                    MInsn store;
                    store.op = MOP_STORE_IND;
                    store.vs[0] = vaddr;
                    store.vs[1] = vr;
                    mf_->emit(store);
                }
            }
            break;
        }
        case IR_JUMP: {
            anode cond = ANODE_OPERAND(stmt, 0);
            anode true_label_node = ANODE_OPERAND(stmt, 1);
            char* true_label = strdup(get_label_name(true_label_node, label_map).c_str());

            if (cond) {
                int cond_code = anode_code(cond);
                if (cond_code >= LT_EXPR && cond_code <= NE_EXPR) {
                    int va = emit_expr(ANODE_OPERAND(cond, 0));
                    int vb = emit_expr(ANODE_OPERAND(cond, 1));
                    MInsn cmp;
                    cmp.op = MOP_CMP;
                    cmp.vs[0] = va;
                    cmp.vs[1] = vb;
                    mf_->emit(cmp);
                    MInsn jcc;
                    jcc.op = MOP_JCC;
                    jcc.cc = cond_code_to_cc(cond_code);
                    jcc.label = true_label;
                    mf_->emit(jcc);
                } else {
                    int vr = emit_expr(cond);
                    MInsn cmp;
                    cmp.op = MOP_CMP;
                    cmp.vs[0] = vr;
                    cmp.vs[1] = mf_->new_vreg(); // need a 0
                    mf_->emit(cmp);
                    MInsn jcc;
                    jcc.op = MOP_JCC;
                    jcc.cc = CC_NE;
                    jcc.label = true_label;
                    mf_->emit(jcc);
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
                if (arg) {
                    int vr = emit_expr(arg);
                    MInsn mov_arg;
                    mov_arg.op = MOP_MOV_REG;
                    mov_arg.vd = mf_->new_vreg();
                    mov_arg.vs[0] = vr;
                    mf_->emit(mov_arg);
                }
            }
            MInsn call;
            call.op = MOP_CALL;
            call.label = strdup(fn_name ? fn_name : "");
            mf_->emit(call);
            break;
        }
        case IR_GOTO: {
            anode target = ANODE_OPERAND(stmt, 0);
            MInsn jmp;
            jmp.op = MOP_JMP;
            jmp.label = strdup(get_label_name(target, label_map).c_str());
            mf_->emit(jmp);
            break;
        }
        case RETURN_EXPR: {
            anode retval = ANODE_OPERAND(stmt, 0);
            if (retval) {
                int vr = emit_expr(retval);
                MInsn mov_ret;
                mov_ret.op = MOP_MOV_REG;
                mov_ret.vd = mf_->new_vreg();
                mov_ret.vs[0] = vr;
                mov_ret.fp_offset = -9999;
                mf_->emit(mov_ret);
            }
            MInsn leave;
            leave.op = MOP_LEAVE;
            mf_->emit(leave);
            break;
        }
        case EXPR_STMT: {
            anode expr = ANODE_OPERAND(stmt, 0);
            if (!expr) break;
            if (anode_code(expr) == MODIFY_EXPR) {
                anode lhs = ANODE_OPERAND(expr, 0);
                anode rhs = ANODE_OPERAND(expr, 1);
                if (lhs && rhs) {
                    int vr = emit_expr(rhs);
                    if (anode_code(lhs) == VAR_DECL) {
                        locs_.alloc(lhs);
                        MInsn store;
                        store.op = MOP_STORE;
                        store.vs[0] = vr;
                        store.fp_offset = locs_.get_offset(lhs);
                        mf_->emit(store);
                    }
                }
            } else {
                emit_expr(expr);
            }
            break;
        }
        case IR_BRANCH: {
            anode cond = ANODE_OPERAND(stmt, 0);
            anode true_label_node = ANODE_OPERAND(stmt, 1);
            anode false_label_node = ANODE_OPERAND(stmt, 2);
            char* true_label = strdup(get_label_name(true_label_node, label_map).c_str());
            char* false_label = strdup(get_label_name(false_label_node, label_map).c_str());

            if (cond) {
                int cond_code = anode_code(cond);
                if (cond_code >= LT_EXPR && cond_code <= NE_EXPR) {
                    int va = emit_expr(ANODE_OPERAND(cond, 0));
                    int vb = emit_expr(ANODE_OPERAND(cond, 1));
                    MInsn cmp;
                    cmp.op = MOP_CMP;
                    cmp.vs[0] = va;
                    cmp.vs[1] = vb;
                    mf_->emit(cmp);
                    MInsn jcc;
                    jcc.op = MOP_JCC;
                    jcc.cc = cond_code_to_cc(cond_code);
                    jcc.label = true_label;
                    mf_->emit(jcc);
                }
            }
            MInsn jmp;
            jmp.op = MOP_JMP;
            jmp.label = false_label;
            mf_->emit(jmp);
            break;
        }
        default:
            break;
        }
    }

    // Returns vreg id
    int emit_expr(anode expr) {
        if (!expr) return -1;

        // Build DAG and try BURG match
        BurgNode* dag = matcher_.build_dag(expr);
        if (dag) {
            matcher_.match(dag);
            return emit_from_dag(dag);
        }
        // Fallback: direct emission
        return emit_direct(expr);
    }

    int emit_from_dag(BurgNode* node) {
        if (!node) return -1;

        int code = node->op;

        // Emit children first based on op type
        int vleft = -1, vright = -1;
        if (code == PLUS_EXPR || code == MINUS_EXPR || code == MULT_EXPR ||
            code == TRUNC_DIV_EXPR || (code >= LT_EXPR && code <= NE_EXPR)) {
            if (node->kids[0]) vleft = emit_from_dag(node->kids[0]);
            if (node->kids[1]) vright = emit_from_dag(node->kids[1]);
        } else {
            for (int k = 0; k < node->nkids; k++) {
                if (node->kids[k]) emit_from_dag(node->kids[k]);
            }
        }

        // Emit this node as MInsn
        switch (code) {
        case INTEGER_CST: {
            int val = (int)((anode_int_cst*)node->ir_node)->int_cst;
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_MOV_IMM;
            insn.vd = vd;
            insn.imm = val;
            mf_->emit(insn);
            return vd;
        }
        case VAR_DECL: {
            locs_.alloc(node->ir_node);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_LOAD;
            insn.vd = vd;
            insn.fp_offset = locs_.get_offset(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case PLUS_EXPR: {
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_ADD;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            mf_->emit(insn);
            return vd;
        }
        case MINUS_EXPR: {
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_SUB;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            mf_->emit(insn);
            return vd;
        }
        case MULT_EXPR: {
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_MUL;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            mf_->emit(insn);
            return vd;
        }
        case TRUNC_DIV_EXPR: {
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_DIV;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            mf_->emit(insn);
            return vd;
        }
        case LT_EXPR:
        case LE_EXPR:
        case GT_EXPR:
        case GE_EXPR:
        case EQ_EXPR:
        case NE_EXPR: {
            // Comparison: emit CMP, return vleft (contains comparison result concept)
            MInsn cmp;
            cmp.op = MOP_CMP;
            cmp.vs[0] = vleft;
            cmp.vs[1] = vright;
            mf_->emit(cmp);
            return vleft;
        }
        case NEGATE_EXPR: {
            if (node->kids[0]) vleft = emit_from_dag(node->kids[0]);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_NEG;
            insn.vd = vd;
            insn.vs[0] = vleft;
            mf_->emit(insn);
            return vd;
        }
        case ADDR_EXPR: {
            anode operand = node->ir_node ? ANODE_OPERAND(node->ir_node, 0) : nullptr;
            if (operand && anode_code(operand) == VAR_DECL) {
                locs_.alloc(operand);
                int vd = mf_->new_vreg();
                MInsn insn;
                insn.op = MOP_LEA;
                insn.vd = vd;
                insn.fp_offset = locs_.get_offset(operand);
                mf_->emit(insn);
                return vd;
            }
            // Fallback: emit child and return
            for (int k = 0; k < node->nkids; k++)
                if (node->kids[k]) emit_from_dag(node->kids[k]);
            return mf_->new_vreg();
        }
        case MEM_REF: {
            // MEM_REF[base, offset] — indirect load
            if (node->kids[0]) vleft = emit_from_dag(node->kids[0]);
            int offset = 0;
            if (node->ir_node) {
                anode off_node = ANODE_OPERAND(node->ir_node, 1);
                if (off_node && anode_code(off_node) == INTEGER_CST)
                    offset = (int)((anode_int_cst*)off_node)->int_cst;
            }
            if (offset == 0) {
                int vd = mf_->new_vreg();
                MInsn insn;
                insn.op = MOP_LOAD_IND;
                insn.vd = vd;
                insn.vs[0] = vleft;
                mf_->emit(insn);
                return vd;
            } else {
                int voff = mf_->new_vreg();
                MInsn mov_off;
                mov_off.op = MOP_MOV_IMM;
                mov_off.vd = voff;
                mov_off.imm = offset;
                mf_->emit(mov_off);

                int vaddr = mf_->new_vreg();
                MInsn add;
                add.op = MOP_ADD;
                add.vd = vaddr;
                add.vs[0] = vleft;
                add.vs[1] = voff;
                mf_->emit(add);

                int vd = mf_->new_vreg();
                MInsn load;
                load.op = MOP_LOAD_IND;
                load.vd = vd;
                load.vs[0] = vaddr;
                mf_->emit(load);
                return vd;
            }
        }
        default:
            return mf_->new_vreg();
        }
    }

    int emit_direct(anode expr) {
        if (!expr) return -1;
        int code = anode_code(expr);

        switch (code) {
        case INTEGER_CST: {
            int val = (int)((anode_int_cst*)expr)->int_cst;
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_MOV_IMM;
            insn.vd = vd;
            insn.imm = val;
            mf_->emit(insn);
            return vd;
        }
        case VAR_DECL: {
            locs_.alloc(expr);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_LOAD;
            insn.vd = vd;
            insn.fp_offset = locs_.get_offset(expr);
            mf_->emit(insn);
            return vd;
        }
        case PLUS_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_ADD;
            insn.vd = vd;
            insn.vs[0] = va;
            insn.vs[1] = vb;
            mf_->emit(insn);
            return vd;
        }
        case MINUS_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_SUB;
            insn.vd = vd;
            insn.vs[0] = va;
            insn.vs[1] = vb;
            mf_->emit(insn);
            return vd;
        }
        case MULT_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_MUL;
            insn.vd = vd;
            insn.vs[0] = va;
            insn.vs[1] = vb;
            mf_->emit(insn);
            return vd;
        }
        case TRUNC_DIV_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_DIV;
            insn.vd = vd;
            insn.vs[0] = va;
            insn.vs[1] = vb;
            mf_->emit(insn);
            return vd;
        }
        case NEGATE_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_NEG;
            insn.vd = vd;
            insn.vs[0] = va;
            mf_->emit(insn);
            return vd;
        }
        case ADDR_EXPR: {
            // &x — compute address of variable (lea)
            anode operand = ANODE_OPERAND(expr, 0);
            if (operand && anode_code(operand) == VAR_DECL) {
                locs_.alloc(operand);
                int vd = mf_->new_vreg();
                MInsn insn;
                insn.op = MOP_LEA;
                insn.vd = vd;
                insn.fp_offset = locs_.get_offset(operand);
                mf_->emit(insn);
                return vd;
            }
            return mf_->new_vreg();
        }
        case MEM_REF: {
            // MEM_REF[base, offset] — indirect load
            anode base = ANODE_OPERAND(expr, 0);
            anode offset_node = ANODE_OPERAND(expr, 1);
            int vbase = emit_direct(base);
            int offset = 0;
            if (offset_node && anode_code(offset_node) == INTEGER_CST)
                offset = (int)((anode_int_cst*)offset_node)->int_cst;

            if (offset == 0) {
                // Simple indirect load: vd = [base]
                int vd = mf_->new_vreg();
                MInsn insn;
                insn.op = MOP_LOAD_IND;
                insn.vd = vd;
                insn.vs[0] = vbase;
                mf_->emit(insn);
                return vd;
            } else {
                // Load with offset: add offset to base, then indirect load
                int voff = mf_->new_vreg();
                MInsn mov_off;
                mov_off.op = MOP_MOV_IMM;
                mov_off.vd = voff;
                mov_off.imm = offset;
                mf_->emit(mov_off);

                int vaddr = mf_->new_vreg();
                MInsn add;
                add.op = MOP_ADD;
                add.vd = vaddr;
                add.vs[0] = vbase;
                add.vs[1] = voff;
                mf_->emit(add);

                int vd = mf_->new_vreg();
                MInsn load;
                load.op = MOP_LOAD_IND;
                load.vd = vd;
                load.vs[0] = vaddr;
                mf_->emit(load);
                return vd;
            }
        }
        default:
            return mf_->new_vreg();
        }
    }
};

// ── Fallback Direct Codegen (old printf-based) ──────────────────────

class InlineDirectCodegen : public Codegen {
    LocationManager &locs_;
public:
    InlineDirectCodegen(LocationManager &locs) : locs_(locs) {}
    const char* name() const override { return "direct"; }
    void emit_function(basic_block_t *start) override {
        select_instructions(start, locs_);
    }
};

// ── Factory ──────────────────────────────────────────────────────────

Codegen* create_codegen(CodegenType type, LocationManager &locs) {
    switch (type) {
    case CODEGEN_BURG:
        return new BurgCodegen(locs);
    case CODEGEN_DIRECT:
    default:
        return new InlineDirectCodegen(locs);
    }
}

// BURG pipeline entry point: uses MachineFunction + RA
void emit_x86_64_burg(basic_block_t *start, LocationManager &locs,
                       MachineFunction &mf) {
    BurgCodegen burg(locs);
    burg.set_mf(&mf);
    burg.emit_function(start);
}

// ── BurgISel (concrete InstructionSelector for backend_pipeline) ────

class BurgISel : public InstructionSelector {
public:
    void select(basic_block_t *start, LocationManager &locs,
                MachineFunction &mf) override {
        emit_x86_64_burg(start, locs, mf);
    }
    const char *name() const override { return "burg"; }
};

InstructionSelector* create_burg_isel() {
    return new BurgISel();
}
