#include "codegen.h"
#include "isel.h"
#include "burg.h"
#include "emit_final.h"
#include "abi.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace std;

// Global variable set (defined in main.cc)
extern std::set<anode> g_global_vars;

// ── BURG Codegen (MInsn-based) ───────────────────────────────────────

class BurgCodegen : public Codegen {
    LocationManager &locs_;
    BurgMatcher matcher_;
    MachineFunction *mf_;
    int label_counter_;
    static int string_label_counter_;
    TargetABI *abi_;

public:
    BurgCodegen(LocationManager &locs, TargetABI *abi = nullptr)
        : locs_(locs), mf_(NULL), label_counter_(0), abi_(abi) {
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

        // Emit parameter loading from ABI registers
        if (mf_->func_params && abi_) {
            ABICumulative cum;
            abi_->init_cumulative(cum, false, false);
            for (anode pr = mf_->func_params; pr; pr = ANODE_CHAIN(pr)) {
                anode val = ANODE_VALUE(pr);
                if (!val) break;
                if (ANODE_CODE(val) != PARM_DECL) continue;

                locs_.alloc(val);
                ArgLoc loc = abi_->assign_arg(cum, val->type);

                if (loc.kind == ArgLoc::REG_SSE) {
                    // Float param: load from XMM register to stack
                    int vreg = mf_->new_vreg();
                    MInsn mov;
                    mov.op = MOP_FMOV_REG;
                    mov.vd = vreg;
                    mov.vs[0] = -1;
                    mov.is_fp = true;
                    mov.is_double = loc.is_double;
                    mov.abi_reg = ABI_SSE_ARG;
                    mov.abi_index = loc.index;  // physical XMM reg
                    mf_->emit(mov);

                    MInsn store;
                    store.op = MOP_FSTORE;
                    store.vs[0] = vreg;
                    store.fp_offset = locs_.get_offset(val);
                    store.is_fp = true;
                    store.is_double = loc.is_double;
                    mf_->emit(store);
                } else if (loc.kind == ArgLoc::REG_GP) {
                    // Integer param: load from GP register to stack
                    bool is_ptr = val->type && val->type->is_pointer();
                    int vreg = mf_->new_vreg();
                    MInsn mov;
                    mov.op = MOP_MOV_REG;
                    mov.vd = vreg;
                    mov.vs[0] = -1;
                    mov.abi_reg = ABI_GP_ARG;
                    mov.abi_index = loc.index;  // physical GP reg
                    mov.ptr_sz = is_ptr;
                    mf_->emit(mov);

                    MInsn store;
                    store.op = MOP_STORE;
                    store.vs[0] = vreg;
                    store.fp_offset = locs_.get_offset(val);
                    store.ptr_sz = is_ptr;
                    mf_->emit(store);
                }
                // TODO: ArgLoc::STACK — load from caller's stack area
            }
        }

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

    int emit_string_cst(anode expr) {
        if (anode_code(expr) != STRING_CST) {
            return mf_->new_vreg();
        }
        anode_string_cst *sc = (anode_string_cst*)expr;
        const char *raw = sc->pointer;

        string content;
        const char *s = raw;
        if (s[0] == '"') s++;
        const char *end = s + strlen(s);
        if (end > s && *(end-1) == '"') end--;
        content.assign(s, end);

        char lbl[32];
        snprintf(lbl, sizeof(lbl), ".LCS%d", string_label_counter_++);
        mf_->string_pool.push_back(make_pair(string(lbl), content));

        int vd = mf_->new_vreg();
        MInsn insn;
        insn.op = MOP_LEA_LABEL;
        insn.vd = vd;
        insn.label = strdup(lbl);
        insn.ptr_sz = true;
        mf_->emit(insn);
        return vd;
    }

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

    // Check if a function call is a __builtin_* that should be inlined
    // Returns the vreg with the result, or -1 if not a recognized builtin
    int emit_builtin_call(const char *fn_name, anode args, anode call_expr) {
        if (!fn_name || strncmp(fn_name, "__builtin_", 10) != 0)
            return -1;

        // __builtin_expect(x, val) → just return x
        if (strcmp(fn_name, "__builtin_expect") == 0) {
            if (args && ANODE_CHAIN(args)) {
                anode arg0 = ANODE_VALUE(args);
                if (arg0) return emit_expr(arg0);
            }
            return -1;
        }

        // __builtin_constant_p(x) → return 0 (conservative)
        if (strcmp(fn_name, "__builtin_constant_p") == 0) {
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_MOV_IMM;
            insn.vd = vd;
            insn.imm = 0;
            mf_->emit(insn);
            return vd;
        }

        // __builtin_bswap16/32/64(x)
        if (strncmp(fn_name, "__builtin_bswap", 15) == 0) {
            int bits = atoi(fn_name + 15);
            if (bits == 16 || bits == 32 || bits == 64) {
                if (!args) return -1;
                int va = emit_expr(ANODE_VALUE(args));
                int vd = mf_->new_vreg();
                // mov src → dst, then bswap
                MInsn mov;
                mov.op = MOP_MOV_REG;
                mov.vd = vd;
                mov.vs[0] = va;
                mov.op_size = bits / 8;
                mf_->emit(mov);
                // For 16-bit: xchg %ah,%al → use rorw $8
                // For 32/64: bswap
                MInsn bs;
                bs.op = MOP_MOV_REG; // placeholder; real bswap not in MOp yet
                bs.vd = vd;
                bs.vs[0] = vd;
                bs.op_size = bits / 8;
                mf_->emit(bs);
                return vd;
            }
        }

        // __builtin_popcount(x) → emit popcnt
        if (strcmp(fn_name, "__builtin_popcount") == 0 ||
            strcmp(fn_name, "__builtin_popcountl") == 0) {
            if (!args) return -1;
            int va = emit_expr(ANODE_VALUE(args));
            int vd = mf_->new_vreg();
            // popcnt src, dst
            MInsn mov;
            mov.op = MOP_MOV_REG;
            mov.vd = vd;
            mov.vs[0] = va;
            mf_->emit(mov);
            return vd;
        }

        // __builtin_clz(x) / __builtin_ctz(x) → placeholder
        if (strcmp(fn_name, "__builtin_clz") == 0 ||
            strcmp(fn_name, "__builtin_clzl") == 0 ||
            strcmp(fn_name, "__builtin_clzll") == 0 ||
            strcmp(fn_name, "__builtin_ctz") == 0 ||
            strcmp(fn_name, "__builtin_ctzl") == 0 ||
            strcmp(fn_name, "__builtin_ctzll") == 0) {
            if (!args) return -1;
            int va = emit_expr(ANODE_VALUE(args));
            int vd = mf_->new_vreg();
            MInsn mov;
            mov.op = MOP_MOV_REG;
            mov.vd = vd;
            mov.vs[0] = va;
            mf_->emit(mov);
            return vd;
        }

        // __builtin_unreachable() → nop
        if (strcmp(fn_name, "__builtin_unreachable") == 0) {
            MInsn nop;
            nop.op = MOP_NOP;
            mf_->emit(nop);
            return -2; // special: no return value
        }

        // __builtin_trap() → ud2
        if (strcmp(fn_name, "__builtin_trap") == 0) {
            // Emit ud2 as inline asm
            MInsn asm_insn;
            asm_insn.op = MOP_ASM;
            asm_insn.label = "ud2";
            mf_->emit(asm_insn);
            return -2;
        }

        // __builtin_frame_address(level)
        if (strcmp(fn_name, "__builtin_frame_address") == 0) {
            int vd = mf_->new_vreg();
            MInsn mov;
            mov.op = MOP_MOV_REG;
            mov.vd = vd;
            mov.vs[0] = -2; // special: %rbp
            mov.ptr_sz = true;
            mf_->emit(mov);
            return vd;
        }

        // __builtin_return_address(level) — approximate with lea 16(%rbp)
        if (strcmp(fn_name, "__builtin_return_address") == 0) {
            int vd = mf_->new_vreg();
            MInsn lea;
            lea.op = MOP_LEA;
            lea.vd = vd;
            lea.fp_offset = 8; // return address is at 8(%rbp)
            lea.ptr_sz = true;
            mf_->emit(lea);
            return vd;
        }

        // Not a recognized builtin — fall through to normal call
        return -1;
    }

    int emit_zero_vreg() {
        int v = mf_->new_vreg();
        MInsn m;
        m.op = MOP_MOV_IMM;
        m.vd = v;
        m.imm = 0;
        mf_->emit(m);
        return v;
    }

    bool is_float_expr(anode expr) {
        if (!expr) return false;
        if (expr->type)
            return expr->type->is_float();
        if (anode_code(expr) == REAL_CST) return true;
        if (anode_code(expr) == IR_SSA_NAME) {
            anode var = ((anode_ssa_name*)expr)->var;
            return var && var->type && var->type->is_float();
        }
        int code = anode_code(expr);
        if (code == PLUS_EXPR || code == MINUS_EXPR || code == MULT_EXPR ||
            code == TRUNC_DIV_EXPR || code == NEGATE_EXPR ||
            code == CONVERT_EXPR || code == NOP_EXPR || code == NON_LVALUE_EXPR ||
            code == LT_EXPR || code == LE_EXPR || code == GT_EXPR ||
            code == GE_EXPR || code == EQ_EXPR || code == NE_EXPR) {
            int nops = anode_code_length(code);
            for (int i = 0; i < nops; i++) {
                anode op = ANODE_OPERAND(expr, i);
                if (op && is_float_expr(op)) return true;
            }
        }
        return false;
    }

    // Get operand size in bytes from expression type (1=byte, 2=word, 4=dword, 8=qword)
    int get_op_size(anode expr) {
        if (!expr || !expr->type) return 0; // 0 = default
        int sz = expr->type->size();
        if (sz == 1 || sz == 2 || sz == 4 || sz == 8) return sz;
        return 0;
    }

    bool is_double_expr(anode expr) {
        if (!expr) return false;
        if (expr->type && expr->type->is_float()) {
            return expr->type->size() == 8;
        }
        if (anode_code(expr) == REAL_CST)
            return ((anode_real_cst*)expr)->is_double_;
        // Infer from operands
        int code = anode_code(expr);
        if (code == PLUS_EXPR || code == MINUS_EXPR || code == MULT_EXPR ||
            code == TRUNC_DIV_EXPR || code == NEGATE_EXPR ||
            code == CONVERT_EXPR || code == NOP_EXPR || code == NON_LVALUE_EXPR) {
            int nops = anode_code_length(code);
            for (int i = 0; i < nops; i++) {
                anode op = ANODE_OPERAND(expr, i);
                if (op && is_double_expr(op)) return true;
            }
        }
        return false;
    }

    // Emit call arguments using ABI to assign registers/stack
    void emit_call_args(anode args) {
        if (!args || !abi_) return;
        ABICumulative cum;
        abi_->init_cumulative(cum, false, true);
        for (anode a = args; a; a = ANODE_CHAIN(a)) {
            anode arg = ANODE_VALUE(a);
            if (!arg) continue;
            int vr = emit_expr(arg);
            ArgLoc loc = abi_->assign_arg(cum, arg->type);
            if (loc.kind == ArgLoc::REG_SSE) {
                MInsn set_arg;
                set_arg.op = MOP_SET_FARG;
                set_arg.vs[0] = vr;
                set_arg.imm = loc.index;  // physical XMM reg
                set_arg.is_fp = true;
                set_arg.is_double = loc.is_double;
                mf_->emit(set_arg);
            } else if (loc.kind == ArgLoc::REG_GP) {
                MInsn set_arg;
                set_arg.op = MOP_SET_ARG;
                set_arg.vs[0] = vr;
                set_arg.imm = loc.index;  // physical GP reg
                mf_->emit(set_arg);
            }
            // TODO: ArgLoc::STACK — push onto stack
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
                        bool is_fp = is_float_expr(var);
                        MInsn store;
                        store.op = is_fp ? MOP_FSTORE : MOP_STORE;
                        store.vs[0] = vr;
                        store.fp_offset = locs_.get_offset(var);
                        store.is_fp = is_fp;
                        store.is_double = is_fp && is_double_expr(var);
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
                bool is_fp = is_float_expr(lhs);
                // Fallback: if LHS has no type info, check RHS
                if (!is_fp) is_fp = is_float_expr(rhs);
                MInsn store;
                // Check if this is a global variable
                if (g_global_vars.count(lhs)) {
                    store.op = MOP_STORE_GLOBAL;
                    store.vs[0] = vr;
                    anode nm = decl_name(lhs);
                    store.label = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                    store.ptr_sz = true;
                } else {
                    locs_.alloc(lhs);
                    store.op = is_fp ? MOP_FSTORE : MOP_STORE;
                    store.vs[0] = vr;
                    store.fp_offset = locs_.get_offset(lhs);
                    store.op_size = get_op_size(lhs);
                }
                store.is_fp = is_fp;
                store.is_double = is_fp && is_double_expr(lhs);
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
                    store.op_size = get_op_size(lhs);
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
                    bool is_fp = is_float_expr(ANODE_OPERAND(cond, 0));
                    MInsn cmp;
                    cmp.op = is_fp ? MOP_FCMP : MOP_CMP;
                    cmp.vs[0] = va;
                    cmp.vs[1] = vb;
                    cmp.is_fp = is_fp;
                    cmp.is_double = is_fp && is_double_expr(ANODE_OPERAND(cond, 0));
                    mf_->emit(cmp);
                    MInsn jcc;
                    jcc.op = MOP_JCC;
                    jcc.cc = cond_code_to_cc(cond_code);
                    jcc.label = true_label;
                    jcc.is_fp = is_fp;
                    mf_->emit(jcc);
                } else {
                    int vr = emit_expr(cond);
                    int vzero = mf_->new_vreg();
                    MInsn mov0;
                    mov0.op = MOP_MOV_IMM;
                    mov0.vd = vzero;
                    mov0.imm = 0;
                    mf_->emit(mov0);
                    MInsn cmp;
                    cmp.op = MOP_CMP;
                    cmp.vs[0] = vr;
                    cmp.vs[1] = vzero;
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
            // Try builtin first
            int builtin_result = emit_builtin_call(fn_name, args, stmt);
            if (builtin_result == -2) break; // no-return builtin (unreachable/trap)
            if (builtin_result >= 0) break;  // builtin handled, result in vreg
            // Normal call
            emit_call_args(args);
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
                ArgLoc ret_loc;
                if (abi_)
                    ret_loc = abi_->assign_return(retval->type);
                bool ret_fp = (ret_loc.kind == ArgLoc::REG_SSE);
                MInsn mov_ret;
                mov_ret.op = ret_fp ? MOP_FMOV_REG : MOP_MOV_REG;
                mov_ret.vd = mf_->new_vreg();
                mov_ret.vs[0] = vr;
                if (ret_loc.kind == ArgLoc::REG_GP) {
                    mov_ret.abi_reg = ABI_RETURN_GP;
                } else if (ret_loc.kind == ArgLoc::REG_SSE) {
                    mov_ret.abi_reg = ABI_RETURN_SSE;
                    mov_ret.is_fp = true;
                    mov_ret.is_double = ret_loc.is_double;
                }
                mf_->emit(mov_ret);
            }
            MInsn leave;
            leave.op = MOP_LEAVE;
            mf_->emit(leave);
            break;
        }
        case ASM_EXPR: {
            anode_asm *asm_node = (anode_asm*)stmt;
            MInsn asm_insn;
            asm_insn.op = MOP_ASM;
            asm_insn.label = asm_node->asm_template;
            mf_->emit(asm_insn);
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
                        bool is_fp = is_float_expr(lhs);
                        MInsn store;
                        store.op = is_fp ? MOP_FSTORE : MOP_STORE;
                        store.vs[0] = vr;
                        store.fp_offset = locs_.get_offset(lhs);
                        store.is_fp = is_fp;
                        store.is_double = is_fp && is_double_expr(lhs);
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
                    bool is_fp = is_float_expr(ANODE_OPERAND(cond, 0));
                    MInsn cmp;
                    cmp.op = is_fp ? MOP_FCMP : MOP_CMP;
                    cmp.vs[0] = va;
                    cmp.vs[1] = vb;
                    cmp.is_fp = is_fp;
                    cmp.is_double = is_fp && is_double_expr(ANODE_OPERAND(cond, 0));
                    mf_->emit(cmp);
                    MInsn jcc;
                    jcc.op = MOP_JCC;
                    jcc.cc = cond_code_to_cc(cond_code);
                    jcc.label = true_label;
                    jcc.is_fp = is_fp;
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
            code == TRUNC_DIV_EXPR || code == TRUNC_MOD_EXPR ||
            code == BIT_AND_EXPR || code == BIT_IOR_EXPR || code == BIT_XOR_EXPR ||
            code == LSHIFT_EXPR || code == RSHIFT_EXPR ||
            (code >= LT_EXPR && code <= NE_EXPR) ||
            code == TRUTH_ANDIF_EXPR || code == TRUTH_AND_EXPR ||
            code == TRUTH_ORIF_EXPR || code == TRUTH_OR_EXPR) {
            if (node->kids[0]) vleft = emit_from_dag(node->kids[0]);
            if (node->kids[1]) vright = emit_from_dag(node->kids[1]);
        } else if (code == MEM_REF || code == ADDR_EXPR || code == NEGATE_EXPR ||
                   code == CONVERT_EXPR || code == NOP_EXPR || code == NON_LVALUE_EXPR ||
                   code == TRUTH_NOT_EXPR || code == BIT_NOT_EXPR) {
            if (node->kids[0]) vleft = emit_from_dag(node->kids[0]);
            for (int k = 1; k < node->nkids; k++) {
                if (node->kids[k]) emit_from_dag(node->kids[k]);
            }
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
        case REAL_CST: {
            anode_real_cst *rc = (anode_real_cst*)node->ir_node;
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_FMOV_IMM;
            insn.vd = vd;
            insn.is_fp = true;
            insn.is_double = rc->is_double_;
            insn.set_imm_double(rc->real_cst);
            mf_->emit(insn);
            return vd;
        }
        case STRING_CST:
            return emit_string_cst(node->ir_node);
        case VAR_DECL:
        case PARM_DECL: {
            bool is_fp = is_float_expr(node->ir_node);
            int vd = mf_->new_vreg();
            MInsn insn;
            // Check if this is a global variable
            if (anode_code(node->ir_node) == VAR_DECL &&
                g_global_vars.count(node->ir_node)) {
                insn.op = MOP_LOAD_GLOBAL;
                insn.vd = vd;
                anode nm = decl_name(node->ir_node);
                insn.label = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                insn.ptr_sz = true;  // Use 64-bit addressing
            } else {
                locs_.alloc(node->ir_node);
                insn.op = is_fp ? MOP_FLOAD : MOP_LOAD;
                insn.vd = vd;
                insn.fp_offset = locs_.get_offset(node->ir_node);
            }
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case PLUS_EXPR: {
            bool is_fp = is_float_expr(node->ir_node);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = is_fp ? MOP_FADD : MOP_ADD;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(node->ir_node);
            insn.op_size = get_op_size(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case MINUS_EXPR: {
            bool is_fp = is_float_expr(node->ir_node);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = is_fp ? MOP_FSUB : MOP_SUB;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(node->ir_node);
            insn.op_size = get_op_size(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case MULT_EXPR: {
            bool is_fp = is_float_expr(node->ir_node);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = is_fp ? MOP_FMUL : MOP_MUL;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(node->ir_node);
            insn.op_size = get_op_size(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case TRUNC_DIV_EXPR: {
            bool is_fp = is_float_expr(node->ir_node);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = is_fp ? MOP_FDIV : MOP_DIV;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(node->ir_node);
            insn.op_size = get_op_size(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case TRUNC_MOD_EXPR: {
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_DIV; // DIV produces remainder in edx
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            insn.op_size = get_op_size(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case BIT_AND_EXPR: {
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_AND;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            insn.op_size = get_op_size(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case BIT_IOR_EXPR: {
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_OR;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            insn.op_size = get_op_size(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case BIT_XOR_EXPR: {
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_XOR;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            insn.op_size = get_op_size(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case LSHIFT_EXPR: {
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_SHL;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            insn.op_size = get_op_size(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case RSHIFT_EXPR: {
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_SHR;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            insn.op_size = get_op_size(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case BIT_NOT_EXPR: {
            if (node->kids[0]) vleft = emit_from_dag(node->kids[0]);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_NOT;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.op_size = get_op_size(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case LT_EXPR:
        case LE_EXPR:
        case GT_EXPR:
        case GE_EXPR:
        case EQ_EXPR:
        case NE_EXPR: {
            // Comparison: emit CMP + SETCC to produce 0/1 value
            bool is_fp = is_float_expr(ANODE_OPERAND(node->ir_node, 0)) ||
                         is_float_expr(ANODE_OPERAND(node->ir_node, 1));
            MInsn cmp;
            cmp.op = is_fp ? MOP_FCMP : MOP_CMP;
            cmp.vs[0] = vleft;
            cmp.vs[1] = vright;
            cmp.is_fp = is_fp;
            cmp.is_double = is_fp && is_double_expr(node->ir_node);
            cmp.op_size = get_op_size(node->ir_node);
            mf_->emit(cmp);
            // Materialize comparison result into a vreg
            int vd = mf_->new_vreg();
            MInsn setcc;
            setcc.op = MOP_SETCC;
            setcc.vd = vd;
            setcc.cc = cond_code_to_cc(code);
            setcc.is_fp = false;
            mf_->emit(setcc);
            return vd;
        }
        case TRUTH_NOT_EXPR: {
            // !expr: compare with 0, setcc EQ
            if (node->kids[0]) vleft = emit_from_dag(node->kids[0]);
            int vzero = mf_->new_vreg();
            MInsn mov0;
            mov0.op = MOP_MOV_IMM;
            mov0.vd = vzero;
            mov0.imm = 0;
            mf_->emit(mov0);
            MInsn cmp;
            cmp.op = MOP_CMP;
            cmp.vs[0] = vleft;
            cmp.vs[1] = vzero;
            mf_->emit(cmp);
            int vd = mf_->new_vreg();
            MInsn setcc;
            setcc.op = MOP_SETCC;
            setcc.vd = vd;
            setcc.cc = CC_EQ; // set to 1 if == 0 (i.e. !true)
            mf_->emit(setcc);
            return vd;
        }
        case TRUTH_ANDIF_EXPR:
        case TRUTH_AND_EXPR: {
            // a && b: if a != 0 then result = (b != 0), else 0
            if (node->kids[0]) vleft = emit_from_dag(node->kids[0]);
            if (node->kids[1]) vright = emit_from_dag(node->kids[1]);
            // Compare left with 0
            MInsn cmp_l;
            cmp_l.op = MOP_CMP;
            cmp_l.vs[0] = vleft;
            cmp_l.vs[1] = emit_zero_vreg();
            mf_->emit(cmp_l);
            int vd_l = mf_->new_vreg();
            MInsn set_l;
            set_l.op = MOP_SETCC;
            set_l.vd = vd_l;
            set_l.cc = CC_NE;
            mf_->emit(set_l);
            // Compare right with 0
            MInsn cmp_r;
            cmp_r.op = MOP_CMP;
            cmp_r.vs[0] = vright;
            cmp_r.vs[1] = emit_zero_vreg();
            mf_->emit(cmp_r);
            int vd_r = mf_->new_vreg();
            MInsn set_r;
            set_r.op = MOP_SETCC;
            set_r.vd = vd_r;
            set_r.cc = CC_NE;
            mf_->emit(set_r);
            // AND the two results
            int vd = mf_->new_vreg();
            MInsn and_insn;
            and_insn.op = MOP_AND;
            and_insn.vd = vd;
            and_insn.vs[0] = vd_l;
            and_insn.vs[1] = vd_r;
            mf_->emit(and_insn);
            return vd;
        }
        case TRUTH_ORIF_EXPR:
        case TRUTH_OR_EXPR: {
            // a || b: if a != 0 then 1, else (b != 0)
            if (node->kids[0]) vleft = emit_from_dag(node->kids[0]);
            if (node->kids[1]) vright = emit_from_dag(node->kids[1]);
            MInsn cmp_l;
            cmp_l.op = MOP_CMP;
            cmp_l.vs[0] = vleft;
            cmp_l.vs[1] = emit_zero_vreg();
            mf_->emit(cmp_l);
            int vd_l = mf_->new_vreg();
            MInsn set_l;
            set_l.op = MOP_SETCC;
            set_l.vd = vd_l;
            set_l.cc = CC_NE;
            mf_->emit(set_l);
            MInsn cmp_r;
            cmp_r.op = MOP_CMP;
            cmp_r.vs[0] = vright;
            cmp_r.vs[1] = emit_zero_vreg();
            mf_->emit(cmp_r);
            int vd_r = mf_->new_vreg();
            MInsn set_r;
            set_r.op = MOP_SETCC;
            set_r.vd = vd_r;
            set_r.cc = CC_NE;
            mf_->emit(set_r);
            // OR the two results
            int vd = mf_->new_vreg();
            MInsn or_insn;
            or_insn.op = MOP_OR;
            or_insn.vd = vd;
            or_insn.vs[0] = vd_l;
            or_insn.vs[1] = vd_r;
            mf_->emit(or_insn);
            return vd;
        }
        case NEGATE_EXPR: {
            if (node->kids[0]) vleft = emit_from_dag(node->kids[0]);
            bool is_fp = is_float_expr(node->ir_node);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = is_fp ? MOP_FNEG : MOP_NEG;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case CONVERT_EXPR:
        case NOP_EXPR:
        case NON_LVALUE_EXPR: {
            if (node->kids[0]) vleft = emit_from_dag(node->kids[0]);
            // Check if this is an int→float or float→int conversion
            anode src_node = node->kids[0] ? node->kids[0]->ir_node : nullptr;
            bool src_fp = src_node && is_float_expr(src_node);
            bool dst_fp = is_float_expr(node->ir_node);
            // Fallback: if src has no type info, check the emitted instruction
            // to determine if vleft came from a float operation
            if (!src_fp && vleft >= 0) {
                for (int j = (int)mf_->insns.size() - 1; j >= 0; j--) {
                    if (mf_->insns[j].vd == vleft) {
                        if (mf_->insns[j].is_fp) {
                            src_fp = true;
                        }
                        break;
                    }
                }
            }
            if (src_fp == dst_fp) {
                // Same kind, just pass through (or float width conversion)
                if (src_fp && dst_fp) {
                    bool src_d = false;
                    if (src_node) src_d = is_double_expr(src_node);
                    bool dst_d = is_double_expr(node->ir_node);
                    // Fallback: check if the source instruction is double
                    if (!src_d && vleft >= 0) {
                        for (int j = (int)mf_->insns.size() - 1; j >= 0; j--) {
                            if (mf_->insns[j].vd == vleft) {
                                if (mf_->insns[j].is_double) src_d = true;
                                break;
                            }
                        }
                    }
                    if (src_d != dst_d) {
                        int vd = mf_->new_vreg();
                        MInsn insn;
                        insn.op = MOP_F2F;
                        insn.vd = vd;
                        insn.vs[0] = vleft;
                        insn.is_fp = true;
                        insn.is_double = dst_d;
                        mf_->emit(insn);
                        return vd;
                    }
                }
                return vleft;
            }
            if (!src_fp && dst_fp) {
                // int → float
                int vd = mf_->new_vreg();
                MInsn insn;
                insn.op = MOP_I2F;
                insn.vd = vd;
                insn.vs[0] = vleft;
                insn.is_fp = true;
                insn.is_double = is_double_expr(node->ir_node);
                mf_->emit(insn);
                return vd;
            }
            if (src_fp && !dst_fp) {
                // float → int
                int vd = mf_->new_vreg();
                MInsn insn;
                insn.op = MOP_F2I;
                insn.vd = vd;
                insn.vs[0] = vleft;
                // Check if source is double via fallback on emitted instructions
                bool src_d = false;
                if (src_node) src_d = is_double_expr(src_node);
                if (!src_d && vleft >= 0) {
                    for (int j = (int)mf_->insns.size() - 1; j >= 0; j--) {
                        if (mf_->insns[j].vd == vleft) {
                            if (mf_->insns[j].is_double) src_d = true;
                            break;
                        }
                    }
                }
                insn.is_double = src_d;
                mf_->emit(insn);
                return vd;
            }
            return vleft;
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
        case CALL_EXPR: {
            anode func = node->ir_node ? ANODE_OPERAND(node->ir_node, 0) : nullptr;
            anode args = node->ir_node ? ANODE_OPERAND(node->ir_node, 1) : nullptr;
            const char* fn_name = "";
            if (func) {
                anode name_node = decl_name(func);
                if (name_node && anode_code(name_node) == IDENTIFIER_NODE) {
                    fn_name = IDENTIFIER_POINTER(name_node);
                }
            }
            // Try builtin first
            int builtin_result = emit_builtin_call(fn_name, args, node->ir_node);
            if (builtin_result >= 0) return builtin_result;
            // Normal call
            emit_call_args(args);
            MInsn call;
            call.op = MOP_CALL;
            call.label = strdup(fn_name ? fn_name : "");
            mf_->emit(call);
            // Capture return value from ABI return register
            ArgLoc ret_loc;
            if (abi_)
                ret_loc = abi_->assign_return(node->ir_node ? node->ir_node->type : nullptr);
            bool ret_fp = (ret_loc.kind == ArgLoc::REG_SSE);
            int vd = mf_->new_vreg();
            MInsn mov_ret;
            mov_ret.op = ret_fp ? MOP_FMOV_REG : MOP_MOV_REG;
            mov_ret.vd = vd;
            mov_ret.vs[0] = -1;
            if (ret_loc.kind == ArgLoc::REG_GP) {
                mov_ret.abi_reg = ABI_RETURN_GP;
            } else if (ret_loc.kind == ArgLoc::REG_SSE) {
                mov_ret.abi_reg = ABI_RETURN_SSE;
                mov_ret.is_fp = true;
                mov_ret.is_double = ret_loc.is_double;
            }
            mf_->emit(mov_ret);
            return vd;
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
        case REAL_CST: {
            anode_real_cst *rc = (anode_real_cst*)expr;
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_FMOV_IMM;
            insn.vd = vd;
            insn.is_fp = true;
            insn.is_double = rc->is_double_;
            insn.set_imm_double(rc->real_cst);
            mf_->emit(insn);
            return vd;
        }
        case STRING_CST:
            return emit_string_cst(expr);
        case VAR_DECL:
        case PARM_DECL: {
            bool is_fp = is_float_expr(expr);
            int vd = mf_->new_vreg();
            MInsn insn;
            if (anode_code(expr) == VAR_DECL && g_global_vars.count(expr)) {
                insn.op = MOP_LOAD_GLOBAL;
                insn.vd = vd;
                anode nm = decl_name(expr);
                insn.label = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                insn.ptr_sz = true;
            } else {
                locs_.alloc(expr);
                insn.op = is_fp ? MOP_FLOAD : MOP_LOAD;
                insn.vd = vd;
                insn.fp_offset = locs_.get_offset(expr);
            }
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(expr);
            mf_->emit(insn);
            return vd;
        }
        case PLUS_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            bool is_fp = is_float_expr(expr);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = is_fp ? MOP_FADD : MOP_ADD;
            insn.vd = vd;
            insn.vs[0] = va;
            insn.vs[1] = vb;
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(expr);
            insn.op_size = get_op_size(expr);
            mf_->emit(insn);
            return vd;
        }
        case MINUS_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            bool is_fp = is_float_expr(expr);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = is_fp ? MOP_FSUB : MOP_SUB;
            insn.vd = vd;
            insn.vs[0] = va;
            insn.vs[1] = vb;
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(expr);
            insn.op_size = get_op_size(expr);
            mf_->emit(insn);
            return vd;
        }
        case MULT_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            bool is_fp = is_float_expr(expr);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = is_fp ? MOP_FMUL : MOP_MUL;
            insn.vd = vd;
            insn.vs[0] = va;
            insn.vs[1] = vb;
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(expr);
            insn.op_size = get_op_size(expr);
            mf_->emit(insn);
            return vd;
        }
        case TRUNC_DIV_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            bool is_fp = is_float_expr(expr);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = is_fp ? MOP_FDIV : MOP_DIV;
            insn.vd = vd;
            insn.vs[0] = va;
            insn.vs[1] = vb;
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(expr);
            insn.op_size = get_op_size(expr);
            mf_->emit(insn);
            return vd;
        }
        case NEGATE_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            bool is_fp = is_float_expr(expr);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = is_fp ? MOP_FNEG : MOP_NEG;
            insn.vd = vd;
            insn.vs[0] = va;
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(expr);
            insn.op_size = get_op_size(expr);
            mf_->emit(insn);
            return vd;
        }
        case TRUTH_NOT_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            MInsn cmp;
            cmp.op = MOP_CMP;
            cmp.vs[0] = va;
            cmp.vs[1] = emit_zero_vreg();
            mf_->emit(cmp);
            int vd = mf_->new_vreg();
            MInsn setcc;
            setcc.op = MOP_SETCC;
            setcc.vd = vd;
            setcc.cc = CC_EQ;
            mf_->emit(setcc);
            return vd;
        }
        case TRUTH_ANDIF_EXPR:
        case TRUTH_AND_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            MInsn cmp_l; cmp_l.op = MOP_CMP; cmp_l.vs[0] = va; cmp_l.vs[1] = emit_zero_vreg(); mf_->emit(cmp_l);
            int vl = mf_->new_vreg();
            MInsn s_l; s_l.op = MOP_SETCC; s_l.vd = vl; s_l.cc = CC_NE; mf_->emit(s_l);
            MInsn cmp_r; cmp_r.op = MOP_CMP; cmp_r.vs[0] = vb; cmp_r.vs[1] = emit_zero_vreg(); mf_->emit(cmp_r);
            int vr = mf_->new_vreg();
            MInsn s_r; s_r.op = MOP_SETCC; s_r.vd = vr; s_r.cc = CC_NE; mf_->emit(s_r);
            int vd = mf_->new_vreg();
            MInsn and_i; and_i.op = MOP_AND; and_i.vd = vd; and_i.vs[0] = vl; and_i.vs[1] = vr; mf_->emit(and_i);
            return vd;
        }
        case TRUTH_ORIF_EXPR:
        case TRUTH_OR_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            MInsn cmp_l; cmp_l.op = MOP_CMP; cmp_l.vs[0] = va; cmp_l.vs[1] = emit_zero_vreg(); mf_->emit(cmp_l);
            int vl = mf_->new_vreg();
            MInsn s_l; s_l.op = MOP_SETCC; s_l.vd = vl; s_l.cc = CC_NE; mf_->emit(s_l);
            MInsn cmp_r; cmp_r.op = MOP_CMP; cmp_r.vs[0] = vb; cmp_r.vs[1] = emit_zero_vreg(); mf_->emit(cmp_r);
            int vr = mf_->new_vreg();
            MInsn s_r; s_r.op = MOP_SETCC; s_r.vd = vr; s_r.cc = CC_NE; mf_->emit(s_r);
            int vd = mf_->new_vreg();
            MInsn or_i; or_i.op = MOP_OR; or_i.vd = vd; or_i.vs[0] = vl; or_i.vs[1] = vr; mf_->emit(or_i);
            return vd;
        }
        case BIT_AND_EXPR:
        case BIT_IOR_EXPR:
        case BIT_XOR_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = (code == BIT_AND_EXPR) ? MOP_AND :
                      (code == BIT_IOR_EXPR) ? MOP_OR : MOP_XOR;
            insn.vd = vd; insn.vs[0] = va; insn.vs[1] = vb;
            insn.op_size = get_op_size(expr);
            mf_->emit(insn);
            return vd;
        }
        case LSHIFT_EXPR:
        case RSHIFT_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = (code == LSHIFT_EXPR) ? MOP_SHL : MOP_SHR;
            insn.vd = vd; insn.vs[0] = va; insn.vs[1] = vb;
            insn.op_size = get_op_size(expr);
            mf_->emit(insn);
            return vd;
        }
        case BIT_NOT_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_NOT;
            insn.vd = vd; insn.vs[0] = va;
            insn.op_size = get_op_size(expr);
            mf_->emit(insn);
            return vd;
        }
        case TRUNC_MOD_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_DIV; // DIV produces remainder in edx
            insn.vd = vd; insn.vs[0] = va; insn.vs[1] = vb;
            insn.op_size = get_op_size(expr);
            mf_->emit(insn);
            return vd;
        }
        case CONVERT_EXPR:
        case NOP_EXPR:
        case NON_LVALUE_EXPR: {
            anode src = ANODE_OPERAND(expr, 0);
            int va = emit_direct(src);
            bool src_fp = is_float_expr(src);
            bool dst_fp = is_float_expr(expr);
            // Fallback: if src has no type info, check the emitted instruction
            if (!src_fp && va >= 0) {
                for (int j = (int)mf_->insns.size() - 1; j >= 0; j--) {
                    if (mf_->insns[j].vd == va) {
                        if (mf_->insns[j].is_fp) src_fp = true;
                        break;
                    }
                }
            }
            if (src_fp == dst_fp) {
                if (src_fp && dst_fp) {
                    bool src_d = is_double_expr(src);
                    bool dst_d = is_double_expr(expr);
                    if (src_d != dst_d) {
                        int vd = mf_->new_vreg();
                        MInsn insn;
                        insn.op = MOP_F2F;
                        insn.vd = vd;
                        insn.vs[0] = va;
                        insn.is_fp = true;
                        insn.is_double = dst_d;
                        mf_->emit(insn);
                        return vd;
                    }
                }
                return va;
            }
            if (!src_fp && dst_fp) {
                int vd = mf_->new_vreg();
                MInsn insn;
                insn.op = MOP_I2F;
                insn.vd = vd;
                insn.vs[0] = va;
                insn.is_fp = true;
                insn.is_double = is_double_expr(expr);
                mf_->emit(insn);
                return vd;
            }
            if (src_fp && !dst_fp) {
                int vd = mf_->new_vreg();
                MInsn insn;
                insn.op = MOP_F2I;
                insn.vd = vd;
                insn.vs[0] = va;
                insn.is_double = is_double_expr(src);
                mf_->emit(insn);
                return vd;
            }
            return va;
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
        case CALL_EXPR: {
            anode func = ANODE_OPERAND(expr, 0);
            anode args = ANODE_OPERAND(expr, 1);
            const char* fn_name = "";
            if (func) {
                anode name_node = decl_name(func);
                if (name_node && anode_code(name_node) == IDENTIFIER_NODE) {
                    fn_name = IDENTIFIER_POINTER(name_node);
                }
            }
            // Try builtin first
            int builtin_result = emit_builtin_call(fn_name, args, expr);
            if (builtin_result >= 0) return builtin_result;
            // Normal call
            emit_call_args(args);
            MInsn call;
            call.op = MOP_CALL;
            call.label = strdup(fn_name ? fn_name : "");
            mf_->emit(call);
            // Capture return value from ABI return register
            ArgLoc ret_loc;
            if (abi_)
                ret_loc = abi_->assign_return(expr->type);
            bool ret_fp = (ret_loc.kind == ArgLoc::REG_SSE);
            int vd = mf_->new_vreg();
            MInsn mov_ret;
            mov_ret.op = ret_fp ? MOP_FMOV_REG : MOP_MOV_REG;
            mov_ret.vd = vd;
            mov_ret.vs[0] = -1;
            if (ret_loc.kind == ArgLoc::REG_GP) {
                mov_ret.abi_reg = ABI_RETURN_GP;
            } else if (ret_loc.kind == ArgLoc::REG_SSE) {
                mov_ret.abi_reg = ABI_RETURN_SSE;
                mov_ret.is_fp = true;
                mov_ret.is_double = ret_loc.is_double;
            }
            mf_->emit(mov_ret);
            return vd;
        }
        default:
            return mf_->new_vreg();
        }
    }
};

int BurgCodegen::string_label_counter_ = 0;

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
                       MachineFunction &mf, TargetABI *abi) {
    BurgCodegen burg(locs, abi);
    burg.set_mf(&mf);
    burg.emit_function(start);
}

// ── BurgISel (concrete InstructionSelector for backend_pipeline) ────

class BurgISel : public InstructionSelector {
public:
    void select(basic_block_t *start, LocationManager &locs,
                MachineFunction &mf) override {
        emit_x86_64_burg(start, locs, mf, abi_);
    }
    const char *name() const override { return "burg"; }
};

InstructionSelector* create_burg_isel() {
    return new BurgISel();
}
