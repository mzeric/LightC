#include "codegen.h"
#include "isel.h"
#include "burg.h"
#include "emit_final.h"
#include "abi.h"
#include "abi_plan.h"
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
    int sret_vreg_;  // vreg holding sret pointer (-1 if not sret function)
    int sret_spill_off_;  // stack offset where sret pointer is spilled (-1 if not sret)
    int struct_ret_dest_;  // target stack offset for struct call results (-1 = use temp)
    ABIFunctionPlan function_plan_;

    struct CallArgInfo {
        int stack_bytes = 0;
        int sse_reg_count = 0;
    };

public:
    BurgCodegen(LocationManager &locs, TargetABI *abi = nullptr)
        : locs_(locs), mf_(NULL), label_counter_(0), abi_(abi), sret_vreg_(-1), sret_spill_off_(-1), struct_ret_dest_(-1) {
        init_burg_rules(matcher_);
    }

    const char* name() const override { return "burg-dag"; }

    void emit_function(basic_block_t *start) override {
        // Phase 1: Emit each block using BURG DAG
        // (variable allocation happens during emit_expr when VAR_DECL is encountered)
        // Emit placeholder prologue first, patch stack size after all allocations
        MInsn prologue;
        prologue.op = MOP_PROLOGUE;
        mf_->emit(prologue);
        int prologue_idx = mf_->insns.size() - 1;
        function_plan_ = build_current_function_plan();

        // Variadic function prologue: save all 6 GP arg regs + 8 XMM regs
        // MUST happen before parameter loading, which clobbers registers
        if (mf_->is_variadic && abi_) {
            // Allocate stack space for register save area:
            // GP regs: 6 * 8 = 48 bytes (offsets 0-47)
            // XMM regs: 8 * 16 = 128 bytes (offsets 48-175)
            // Total: 176 bytes via 22 dummy 8-byte slots
            int save_base = 0;
            for (int i = 0; i < 22; i++) {
                char buf[32];
                snprintf(buf, sizeof(buf), "__va_save_%d__", i);
                anode sentinel = (anode)new anode_identifier(strdup(buf));
                sentinel->type = g_type_ctx->long_ty;
                int off = locs_.alloc(sentinel);
                if (i == 0) save_base = off;
            }
            int reg_save_area = save_base - 168;  // lowest allocated address
            mf_->reg_save_area_fp = reg_save_area;

            // Save GP arg registers: rdi at +0, rsi at +8, ..., r9 at +40
            static const char *gp_reg_names[] = {"%rdi", "%rsi", "%rdx", "%rcx", "%r8", "%r9"};
            for (int i = 0; i < 6; i++) {
                int off = reg_save_area + i * 8;
                char asm_buf[64];
                snprintf(asm_buf, sizeof(asm_buf), "movq %s, %d(%%rbp)", gp_reg_names[i], off);
                MInsn save;
                save.op = MOP_ASM;
                save.label = strdup(asm_buf);
                mf_->emit(save);
            }

            // Save XMM arg registers: xmm0 at +48, ..., xmm7 at +160
            for (int i = 0; i < 8; i++) {
                int off = reg_save_area + 48 + i * 16;
                char asm_buf[64];
                snprintf(asm_buf, sizeof(asm_buf), "movups %%xmm%d, %d(%%rbp)", i, off);
                MInsn save;
                save.op = MOP_ASM;
                save.label = strdup(asm_buf);
                mf_->emit(save);
            }
        }

        // Emit parameter loading from ABI registers
        if (abi_ && (mf_->func_params || function_plan_.uses_sret)) {
            bool is_sret = function_plan_.uses_sret;
            // If sret, the hidden pointer is the first parameter
            if (is_sret) {
                sret_vreg_ = mf_->new_vreg();
                MInsn mov;
                mov.op = MOP_MOV_REG;
                mov.vd = sret_vreg_;
                mov.vs[0] = -1;
                mov.abi_reg = ABI_SRET_PTR;
                mov.abi_index = (function_plan_.sret_gp_reg >= 0)
                    ? function_plan_.sret_gp_reg : abi_->gp_arg_reg(0);
                mov.ptr_sz = true;
                mf_->emit(mov);

                // Immediately spill sret pointer to a fixed stack slot
                // so it survives across function calls.
                // Allocate via a unique sentinel identifier.
                static int sret_counter = 0;
                char sret_buf[32];
                snprintf(sret_buf, sizeof(sret_buf), "__sret_%d__", sret_counter++);
                anode sret_sentinel = (anode)new anode_identifier(sret_buf);
                sret_spill_off_ = locs_.alloc(sret_sentinel);
                MInsn spill;
                spill.op = MOP_STORE;
                spill.vs[0] = sret_vreg_;
                spill.fp_offset = sret_spill_off_;
                spill.ptr_sz = true;
                mf_->emit(spill);
            }

            int param_index = 0;
            for (anode pr = mf_->func_params; pr; pr = ANODE_CHAIN(pr)) {
                anode val = ANODE_VALUE(pr);
                if (!val) break;
                if (ANODE_CODE(val) != PARM_DECL) continue;

                locs_.alloc(val);
                ArgLoc loc;
                if (param_index < (int)function_plan_.params.size())
                    loc = function_plan_.params[param_index].location;
                param_index++;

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
                } else if (loc.kind == ArgLoc::REG_MIXED &&
                           val->type && val->type->is_aggregate()) {
                    int base_off = locs_.get_offset(val);
                    int total_sz = val->type ? val->type->size() : loc.num_regs * 8;
                    for (int i = 0, off = 0; i < loc.num_regs && off < total_sz; i++) {
                        int chunk = total_sz - off;
                        if (chunk > 8) chunk = 8;

                        if (loc.classes[i] == ArgLoc::CLASS_SSE) {
                            int move_size = sse_aggregate_move_size(loc, i);
                            int vreg = mf_->new_vreg();
                            MInsn mov;
                            mov.op = MOP_FMOV_REG;
                            mov.vd = vreg;
                            mov.vs[0] = -1;
                            mov.is_fp = true;
                            mov.is_double = loc.reg_is_double[i];
                            mov.op_size = move_size;
                            mov.abi_reg = ABI_SSE_ARG;
                            mov.abi_index = loc.regs[i];
                            mf_->emit(mov);

                            MInsn store;
                            store.op = MOP_FSTORE;
                            store.vs[0] = vreg;
                            store.fp_offset = base_off + off;
                            store.is_fp = true;
                            store.is_double = loc.reg_is_double[i];
                            store.op_size = move_size;
                            mf_->emit(store);
                        } else {
                            MInsn store;
                            store.op = MOP_STORE_AGGREGATE_ARG;
                            store.fp_offset = base_off + off;
                            store.abi_index = loc.regs[i];
                            store.op_size = chunk;
                            mf_->emit(store);
                        }

                        off += chunk;
                    }
                } else if (loc.kind == ArgLoc::REG_GP) {
                    bool is_agg = val->type && val->type->is_aggregate();
                    if (is_agg && loc.num_regs > 0) {
                        int base_off = locs_.get_offset(val);
                        int total_sz = val->type ? val->type->size() : loc.num_regs * 8;
                        for (int i = 0, off = 0; i < loc.num_regs && off < total_sz; i++) {
                            int chunk = total_sz - off;
                            if (chunk > 8) chunk = 8;
                            MInsn store;
                            store.op = MOP_STORE_AGGREGATE_ARG;
                            store.fp_offset = base_off + off;
                            store.abi_index = loc.regs[i];
                            store.op_size = chunk;
                            mf_->emit(store);
                            off += chunk;
                        }
                    } else {
                        // Integer/pointer param: load from GP register to stack
                        bool is_ptr = val->type && (val->type->is_pointer() || val->type->is_array());
                        bool is_64 = is_ptr || (val->type && val->type->size() == 8);
                        int vreg = mf_->new_vreg();
                        MInsn mov;
                        mov.op = MOP_MOV_REG;
                        mov.vd = vreg;
                        mov.vs[0] = -1;
                        mov.abi_reg = ABI_GP_ARG;
                        mov.abi_index = loc.index;
                        mov.ptr_sz = is_64;
                        mf_->emit(mov);

                        MInsn store;
                        store.op = MOP_STORE;
                        store.vs[0] = vreg;
                        store.fp_offset = locs_.get_offset(val);
                        store.ptr_sz = is_64;
                        store.op_size = get_op_size(val);
                        mf_->emit(store);
                    }
                } else if (loc.kind == ArgLoc::STACK) {
                    // Stack argument: load from caller's stack frame
                    // Stack args are at 8(%rbp) + index*8 (past return address + old %rbp)
                    // On entry: [ret_addr] is at (%rsp), old %rbp pushed, so args start at 16(%rbp)
                    bool is_agg = val->type && val->type->is_aggregate();
                    int sz = val->type ? val->type->size() : 8;
                    int base_off = 16 + loc.index * 8;  // offset from %rbp to stack arg

                    if (is_agg && sz > 8) {
                        int dest_off = locs_.get_offset(val);
                        emit_aggregate_copy(stack_addr(dest_off), stack_addr(base_off), sz);
                    } else {
                        int vreg = mf_->new_vreg();
                        MInsn load;
                        load.op = MOP_LOAD;
                        load.vd = vreg;
                        load.fp_offset = base_off;
                        load.abi_reg = ABI_NONE;
                        bool is_ptr = val->type && (val->type->is_pointer() || val->type->is_array());
                        bool is_64 = is_ptr || sz == 8;
                        load.ptr_sz = is_64;
                        load.op_size = sz < 8 ? sz : 0;
                        mf_->emit(load);

                        MInsn store;
                        store.op = MOP_STORE;
                        store.vs[0] = vreg;
                        store.fp_offset = locs_.get_offset(val);
                        store.ptr_sz = is_64;
                        store.op_size = get_op_size(val);
                        mf_->emit(store);
                    }
                }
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
                } else if (anode_code(stmt) == LABEL_EXPR) {
                    // User-defined label: operand 0 is raw char* identifier
                    const char* user_label = (const char*)ANODE_OPERAND(stmt, 0);
                    string key(user_label);
                    string asm_label = ".L_user_" + key;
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

        // Ensure function ends with leave+ret (for void functions or missing return)
        if (mf_->insns.empty() || mf_->insns.back().op != MOP_LEAVE) {
            MInsn leave;
            leave.op = MOP_LEAVE;
            mf_->emit(leave);
        }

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

    static CC cond_code_to_cc(int cond_code, bool is_unsigned = false) {
        switch (cond_code) {
        case LT_EXPR: return is_unsigned ? CC_B  : CC_LT;
        case LE_EXPR: return is_unsigned ? CC_BE : CC_LE;
        case GT_EXPR: return is_unsigned ? CC_A  : CC_GT;
        case GE_EXPR: return is_unsigned ? CC_AE : CC_GE;
        case EQ_EXPR: return CC_EQ;
        case NE_EXPR: return CC_NE;
        default: return CC_EQ;
        }
    }

    struct AggregateAddr {
        enum Kind { STACK, GLOBAL, POINTER } kind;
        int fp_offset;
        const char *label;
        int base_vreg;
        int byte_offset;
    };

    static AggregateAddr stack_addr(int fp_offset) {
        AggregateAddr a;
        a.kind = AggregateAddr::STACK;
        a.fp_offset = fp_offset;
        a.label = nullptr;
        a.base_vreg = -1;
        a.byte_offset = 0;
        return a;
    }

    static AggregateAddr global_addr(const char *label, int byte_offset = 0) {
        AggregateAddr a;
        a.kind = AggregateAddr::GLOBAL;
        a.fp_offset = 0;
        a.label = label ? label : "unknown";
        a.base_vreg = -1;
        a.byte_offset = byte_offset;
        return a;
    }

    static AggregateAddr pointer_addr(int base_vreg, int byte_offset = 0) {
        AggregateAddr a;
        a.kind = AggregateAddr::POINTER;
        a.fp_offset = 0;
        a.label = nullptr;
        a.base_vreg = base_vreg;
        a.byte_offset = byte_offset;
        return a;
    }

    static int aggregate_chunk_size(int remaining) {
        if (remaining >= 8) return 8;
        if (remaining >= 4) return 4;
        if (remaining >= 2) return 2;
        return 1;
    }

    struct DirectMemRef {
        bool is_global;
        const char *label;
        int offset;
    };

    bool resolve_fixed_address(anode expr, DirectMemRef &out, int addend = 0) {
        if (!expr)
            return false;
        int code = anode_code(expr);

        if (code == CONVERT_EXPR || code == NOP_EXPR || code == NON_LVALUE_EXPR)
            return resolve_fixed_address(ANODE_OPERAND(expr, 0), out, addend);

        if (code == ADDR_EXPR) {
            anode obj = ANODE_OPERAND(expr, 0);
            if (obj && anode_code(obj) == MEM_REF) {
                anode base = ANODE_OPERAND(obj, 0);
                anode off_node = ANODE_OPERAND(obj, 1);
                if (off_node && anode_code(off_node) == INTEGER_CST) {
                    int off = (int)((anode_int_cst*)off_node)->int_cst;
                    return resolve_fixed_address(base, out, addend + off);
                }
            }
            if (!obj || (anode_code(obj) != VAR_DECL && anode_code(obj) != PARM_DECL))
                return false;
            if (anode_code(obj) == VAR_DECL && g_global_vars.count(obj)) {
                anode nm = decl_name(obj);
                out.is_global = true;
                out.label = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                out.offset = addend;
            } else {
                locs_.alloc(obj);
                out.is_global = false;
                out.label = nullptr;
                out.offset = locs_.get_offset(obj) + addend;
            }
            return true;
        }

        if (code == PLUS_EXPR) {
            anode lhs = ANODE_OPERAND(expr, 0);
            anode rhs = ANODE_OPERAND(expr, 1);
            if (rhs && anode_code(rhs) == INTEGER_CST) {
                int off = (int)((anode_int_cst*)rhs)->int_cst;
                return resolve_fixed_address(lhs, out, addend + off);
            }
            if (lhs && anode_code(lhs) == INTEGER_CST) {
                int off = (int)((anode_int_cst*)lhs)->int_cst;
                return resolve_fixed_address(rhs, out, addend + off);
            }
        }

        if (code == MINUS_EXPR) {
            anode lhs = ANODE_OPERAND(expr, 0);
            anode rhs = ANODE_OPERAND(expr, 1);
            if (rhs && anode_code(rhs) == INTEGER_CST) {
                int off = (int)((anode_int_cst*)rhs)->int_cst;
                return resolve_fixed_address(lhs, out, addend - off);
            }
        }

        return false;
    }

    int emit_fixed_address(anode expr) {
        DirectMemRef ref;
        if (!resolve_fixed_address(expr, ref))
            return -1;
        int vd = mf_->new_vreg();
        MInsn insn;
        insn.op = ref.is_global ? MOP_LEA_LABEL : MOP_LEA;
        insn.vd = vd;
        insn.fp_offset = ref.offset;
        if (ref.is_global)
            insn.label = ref.label ? ref.label : "unknown";
        insn.ptr_sz = true;
        insn.op_size = 8;
        mf_->emit(insn);
        return vd;
    }

    bool resolve_direct_mem_ref(anode mem, DirectMemRef &out) {
        if (!mem || anode_code(mem) != MEM_REF)
            return false;
        anode base = ANODE_OPERAND(mem, 0);
        anode off_node = ANODE_OPERAND(mem, 1);
        if (!off_node || anode_code(off_node) != INTEGER_CST)
            return false;
        if (!resolve_fixed_address(base, out))
            return false;

        int byte_off = (int)((anode_int_cst*)off_node)->int_cst;
        out.offset += byte_off;
        return true;
    }

    AggregateAddr aggregate_addr_for_direct_mem_ref(const DirectMemRef &ref) {
        return ref.is_global ? global_addr(ref.label, ref.offset) : stack_addr(ref.offset);
    }

    int emit_direct_mem_ref_load(anode mem, const DirectMemRef &ref) {
        int vd = mf_->new_vreg();
        MInsn load;
        bool is_fp = is_float_expr(mem);
        load.op = ref.is_global ? (is_fp ? MOP_FLOAD_GLOBAL : MOP_LOAD_GLOBAL)
                                : (is_fp ? MOP_FLOAD : MOP_LOAD);
        load.vd = vd;
        load.fp_offset = ref.offset;
        if (ref.is_global)
            load.label = ref.label ? ref.label : "unknown";
        if (mem && mem->type) {
            load.op_size = mem->type->size();
            load.is_unsigned = is_type_unsigned(mem);
            if (mem->type->is_pointer())
                load.ptr_sz = true;
        }
        load.is_fp = is_fp;
        load.is_double = is_fp && is_double_expr(mem);
        mf_->emit(load);
        return vd;
    }

    void emit_direct_mem_ref_store(anode mem, const DirectMemRef &ref, int value_vreg) {
        MInsn store;
        bool is_fp = is_float_expr(mem);
        store.op = ref.is_global ? (is_fp ? MOP_FSTORE_GLOBAL : MOP_STORE_GLOBAL)
                                 : (is_fp ? MOP_FSTORE : MOP_STORE);
        store.vs[0] = value_vreg;
        store.fp_offset = ref.offset;
        if (ref.is_global)
            store.label = ref.label ? ref.label : "unknown";
        store.op_size = get_op_size(mem);
        if (mem && mem->type && mem->type->is_pointer())
            store.ptr_sz = true;
        store.is_fp = is_fp;
        store.is_double = is_fp && is_double_expr(mem);
        mf_->emit(store);
    }

    void emit_aggregate_load(const AggregateAddr &src, int offset, int size, int vreg) {
        MInsn load;
        load.vd = vreg;
        load.op_size = size;
        load.ptr_sz = (size == 8);
        load.is_unsigned = true;
        int total = src.byte_offset + offset;

        if (src.kind == AggregateAddr::STACK) {
            load.op = MOP_LOAD;
            load.fp_offset = src.fp_offset + total;
        } else if (src.kind == AggregateAddr::GLOBAL) {
            load.op = MOP_LOAD_GLOBAL;
            load.label = src.label ? src.label : "unknown";
            load.fp_offset = total;
        } else {
            load.op = MOP_LOAD_IND;
            load.vs[0] = src.base_vreg;
            load.imm = total;
        }
        mf_->emit(load);
    }

    void emit_aggregate_store(const AggregateAddr &dst, int offset, int size, int vreg) {
        MInsn store;
        store.op_size = size;
        store.ptr_sz = (size == 8);
        int total = dst.byte_offset + offset;

        if (dst.kind == AggregateAddr::STACK) {
            store.op = MOP_STORE;
            store.vs[0] = vreg;
            store.fp_offset = dst.fp_offset + total;
        } else if (dst.kind == AggregateAddr::GLOBAL) {
            store.op = MOP_STORE_GLOBAL;
            store.vs[0] = vreg;
            store.label = dst.label ? dst.label : "unknown";
            store.fp_offset = total;
        } else {
            store.op = MOP_STORE_IND;
            store.vs[0] = dst.base_vreg;
            store.vs[1] = vreg;
            store.imm = total;
        }
        mf_->emit(store);
    }

    void emit_aggregate_copy(const AggregateAddr &dst, const AggregateAddr &src, int size) {
        for (int off = 0; off < size; ) {
            int chunk = aggregate_chunk_size(size - off);
            int vreg = mf_->new_vreg();
            emit_aggregate_load(src, off, chunk, vreg);
            emit_aggregate_store(dst, off, chunk, vreg);
            off += chunk;
        }
    }

    AggregateAddr aggregate_addr_for_arg(anode arg) {
        anode base_var = arg;
        if (base_var && anode_code(base_var) == IR_SSA_NAME)
            base_var = ((anode_ssa_name*)base_var)->var;

        if (base_var && anode_code(base_var) == VAR_DECL &&
            g_global_vars.count(base_var) > 0) {
            anode nm = decl_name(base_var);
            return global_addr(nm ? IDENTIFIER_POINTER(nm) : "unknown");
        }

        if (base_var && anode_code(base_var) == MEM_REF) {
            anode base = ANODE_OPERAND(base_var, 0);
            anode off_node = ANODE_OPERAND(base_var, 1);
            int base_vreg = emit_expr(base);
            int byte_off = 0;
            if (off_node && anode_code(off_node) == INTEGER_CST)
                byte_off = (int)((anode_int_cst*)off_node)->int_cst;
            return pointer_addr(base_vreg, byte_off);
        }

        locs_.alloc(base_var);
        return stack_addr(locs_.get_offset(base_var));
    }

    int materialize_aggregate_arg_stack(anode arg, const lightc::Type *arg_type,
                                        const char *prefix) {
        int arg_sz = arg_type ? arg_type->size() : 16;
        AggregateAddr src;
        if (anode_code(arg) == CALL_EXPR) {
            static int call_tmp_counter = 0;
            char tmp_buf[64];
            snprintf(tmp_buf, sizeof(tmp_buf), "%s_call_%d__",
                     prefix ? prefix : "__agg_arg", call_tmp_counter++);
            anode sentinel = (anode)new anode_identifier(tmp_buf);
            sentinel->type = arg_type;
            int tmp_off = locs_.alloc(sentinel);
            int saved_dest = struct_ret_dest_;
            struct_ret_dest_ = tmp_off;
            emit_expr(arg);
            struct_ret_dest_ = saved_dest;
            src = stack_addr(tmp_off);
        } else {
            src = aggregate_addr_for_arg(arg);
        }

        if (src.kind == AggregateAddr::STACK)
            return src.fp_offset;

        static int tmp_counter = 0;
        char tmp_buf[64];
        snprintf(tmp_buf, sizeof(tmp_buf), "%s_tmp_%d__",
                 prefix ? prefix : "__agg_arg", tmp_counter++);
        anode sentinel = (anode)new anode_identifier(tmp_buf);
        sentinel->type = arg_type;
        int tmp_off = locs_.alloc(sentinel);
        emit_aggregate_copy(stack_addr(tmp_off), src, arg_sz);
        return tmp_off;
    }

    int emit_sse_aggregate_load(const AggregateAddr &src, int offset, bool is_double) {
        int vr = mf_->new_vreg();
        MInsn load;
        load.vd = vr;
        load.is_fp = true;
        load.is_double = is_double;
        if (src.kind == AggregateAddr::STACK) {
            load.op = MOP_FLOAD;
            load.fp_offset = src.fp_offset + src.byte_offset + offset;
        } else if (src.kind == AggregateAddr::GLOBAL) {
            load.op = MOP_FLOAD_GLOBAL;
            load.label = src.label ? src.label : "unknown";
            load.fp_offset = src.byte_offset + offset;
        } else {
            load.op = MOP_FLOAD_IND;
            load.vs[0] = src.base_vreg;
            load.imm = src.byte_offset + offset;
        }
        mf_->emit(load);
        return vr;
    }

    int sse_aggregate_move_size(const ArgLoc &loc, int index) const {
        if (index >= 0 && index < 8 && loc.reg_size[index] > 0)
            return loc.reg_size[index];
        if (index >= 0 && index < 8 && loc.reg_is_double[index])
            return 8;
        return 4;
    }

    void emit_sse_aggregate_return_load(const AggregateAddr &src, int offset,
                                        bool is_double, int physical_reg,
                                        int move_size = 0) {
        MInsn load;
        load.vd = -1;
        load.abi_reg = ABI_RETURN_SSE;
        load.abi_index = physical_reg;
        load.is_fp = true;
        load.is_double = is_double;
        load.op_size = move_size;
        if (src.kind == AggregateAddr::STACK) {
            load.op = MOP_FLOAD;
            load.fp_offset = src.fp_offset + src.byte_offset + offset;
        } else if (src.kind == AggregateAddr::GLOBAL) {
            load.op = MOP_FLOAD_GLOBAL;
            load.label = src.label ? src.label : "unknown";
            load.fp_offset = src.byte_offset + offset;
        } else {
            load.op = MOP_FLOAD_IND;
            load.vs[0] = src.base_vreg;
            load.imm = src.byte_offset + offset;
        }
        mf_->emit(load);
    }

    void capture_sse_aggregate_return(int dest_off, bool is_double,
                                      int physical_reg = -1, int move_size = 0) {
        int vr = mf_->new_vreg();
        MInsn mov_ret;
        mov_ret.op = MOP_FMOV_REG;
        mov_ret.vd = vr;
        mov_ret.vs[0] = -1;
        mov_ret.abi_reg = ABI_RETURN_SSE;
        mov_ret.abi_index = physical_reg >= 0
            ? physical_reg
            : (abi_ ? abi_->return_sse_reg() : 14);
        mov_ret.is_fp = true;
        mov_ret.is_double = is_double;
        mov_ret.op_size = move_size;
        mf_->emit(mov_ret);

        MInsn store;
        store.op = MOP_FSTORE;
        store.vs[0] = vr;
        store.fp_offset = dest_off;
        store.is_fp = true;
        store.is_double = is_double;
        store.op_size = move_size;
        mf_->emit(store);
    }

    int return_gp_abi_index(int physical_reg) const {
        return physical_reg == 3 ? 1 : 0;  // 3 = %rdx, otherwise %rax
    }

    void capture_mixed_aggregate_return(int dest_off, const ArgLoc &loc, int total_size) {
        for (int i = 0, off = 0; i < loc.num_regs && off < total_size; i++) {
            int chunk = total_size - off;
            if (chunk > 8) chunk = 8;

            if (loc.classes[i] == ArgLoc::CLASS_SSE) {
                capture_sse_aggregate_return(dest_off + off, loc.reg_is_double[i],
                                             loc.regs[i], sse_aggregate_move_size(loc, i));
            } else {
                int vr = mf_->new_vreg();
                MInsn mov_ret;
                mov_ret.op = MOP_MOV_REG;
                mov_ret.vd = vr;
                mov_ret.vs[0] = -1;
                mov_ret.abi_reg = ABI_RETURN_GP;
                mov_ret.abi_index = return_gp_abi_index(loc.regs[i]);
                mov_ret.op_size = chunk;
                mov_ret.ptr_sz = (chunk == 8);
                mf_->emit(mov_ret);

                MInsn store;
                store.op = MOP_STORE;
                store.vs[0] = vr;
                store.fp_offset = dest_off + off;
                store.op_size = chunk;
                store.ptr_sz = (chunk == 8);
                mf_->emit(store);
            }

            off += chunk;
        }
    }

    int emit_csmith_safe_unsigned_call(const char *fn_name, anode args) {
        if (!fn_name || !args)
            return -1;

        auto parse_uint_bits = [](const char *bits_text, const char *suffix, long *bits) -> bool {
            char *end = nullptr;
            long parsed = strtol(bits_text, &end, 10);
            if (!end || strcmp(end, suffix) != 0)
                return false;
            if (parsed != 8 && parsed != 16 && parsed != 32 && parsed != 64)
                return false;
            *bits = parsed;
            return true;
        };

        auto coerce_helper_arg = [&](anode arg, int vreg, long bits, bool is_unsigned) -> int {
            int dst_sz = (int)(bits / 8);
            int src_sz = get_op_size(arg);
            if (src_sz <= 0)
                src_sz = 4;
            bool normalize_small_param = (dst_sz < 4);
            if (src_sz == dst_sz && !normalize_small_param)
                return vreg;

            bool extend_unsigned = is_unsigned;
            if (dst_sz > src_sz)
                extend_unsigned = is_type_unsigned(arg);

            int vd = mf_->new_vreg();
            MInsn conv;
            conv.op = MOP_MOV_REG;
            conv.vd = vd;
            conv.vs[0] = vreg;
            conv.op_size = dst_sz;
            conv.src_size = src_sz;
            conv.is_unsigned = extend_unsigned;
            mf_->emit(conv);
            return vd;
        };

        const char *unary_prefix = "safe_unary_minus_func_uint";
        size_t unary_len = strlen(unary_prefix);
        if (strncmp(fn_name, unary_prefix, unary_len) == 0) {
            if (ANODE_CHAIN(args))
                return -1;
            long bits = 0;
            if (!parse_uint_bits(fn_name + unary_len, "_t_u", &bits))
                return -1;

            anode arg0 = ANODE_VALUE(args);
            int va = emit_expr(arg0);
            va = coerce_helper_arg(arg0, va, bits, true);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_NEG;
            insn.vd = vd;
            insn.vs[0] = va;
            insn.op_size = (int)(bits / 8);
            insn.is_unsigned = true;
            mf_->emit(insn);
            return vd;
        }

        const char *signed_unary_prefix = "safe_unary_minus_func_int";
        size_t signed_unary_len = strlen(signed_unary_prefix);
        if (strncmp(fn_name, signed_unary_prefix, signed_unary_len) == 0) {
            if (ANODE_CHAIN(args))
                return -1;
            long bits = 0;
            if (!parse_uint_bits(fn_name + signed_unary_len, "_t_s", &bits))
                return -1;

            anode arg0 = ANODE_VALUE(args);
            int va = emit_expr(arg0);
            va = coerce_helper_arg(arg0, va, bits, false);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = bits <= 16 ? MOP_NEG : MOP_CSMITH_SAFE_SIGNED_NEG;
            insn.vd = vd;
            insn.vs[0] = va;
            insn.op_size = (int)(bits / 8);
            insn.is_unsigned = false;
            mf_->emit(insn);
            return vd;
        }

        if (!ANODE_CHAIN(args))
            return -1;

        struct SafeUnsignedShiftOp {
            const char *prefix;
            MOp op;
        };
        static const SafeUnsignedShiftOp shift_ops[] = {
            {"safe_lshift_func_uint", MOP_CSMITH_SAFE_LSHIFT},
            {"safe_rshift_func_uint", MOP_CSMITH_SAFE_RSHIFT},
        };

        for (const auto &entry : shift_ops) {
            size_t len = strlen(entry.prefix);
            if (strncmp(fn_name, entry.prefix, len) != 0)
                continue;

            long bits = 0;
            bool right_unsigned = true;
            if (parse_uint_bits(fn_name + len, "_t_u_u", &bits)) {
                right_unsigned = true;
            } else if (parse_uint_bits(fn_name + len, "_t_u_s", &bits)) {
                right_unsigned = false;
            } else {
                return -1;
            }

            anode left_arg = ANODE_VALUE(args);
            anode right_arg = ANODE_VALUE(ANODE_CHAIN(args));
            int vl = emit_expr(left_arg);
            int vr = emit_expr(right_arg);
            vl = coerce_helper_arg(left_arg, vl, bits, true);
            vr = coerce_helper_arg(right_arg, vr, 32, right_unsigned);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = entry.op;
            insn.vd = vd;
            insn.vs[0] = vl;
            insn.vs[1] = vr;
            insn.op_size = (int)(bits / 8);
            insn.is_unsigned = right_unsigned;
            mf_->emit(insn);
            return vd;
        }

        struct SafeSignedShiftOp {
            const char *prefix;
            MOp op;
        };
        static const SafeSignedShiftOp signed_shift_ops[] = {
            {"safe_lshift_func_int", MOP_CSMITH_SAFE_SIGNED_LSHIFT},
            {"safe_rshift_func_int", MOP_CSMITH_SAFE_SIGNED_RSHIFT},
        };

        for (const auto &entry : signed_shift_ops) {
            size_t len = strlen(entry.prefix);
            if (strncmp(fn_name, entry.prefix, len) != 0)
                continue;

            long bits = 0;
            bool right_unsigned = true;
            if (parse_uint_bits(fn_name + len, "_t_s_u", &bits)) {
                right_unsigned = true;
            } else if (parse_uint_bits(fn_name + len, "_t_s_s", &bits)) {
                right_unsigned = false;
            } else {
                return -1;
            }

            anode left_arg = ANODE_VALUE(args);
            anode right_arg = ANODE_VALUE(ANODE_CHAIN(args));
            int vl = emit_expr(left_arg);
            int vr = emit_expr(right_arg);
            vl = coerce_helper_arg(left_arg, vl, bits, false);
            vr = coerce_helper_arg(right_arg, vr, 32, right_unsigned);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = entry.op;
            insn.vd = vd;
            insn.vs[0] = vl;
            insn.vs[1] = vr;
            insn.op_size = (int)(bits / 8);
            insn.is_unsigned = right_unsigned;
            mf_->emit(insn);
            return vd;
        }

        struct SafeUnsignedOp {
            const char *prefix;
            MOp op;
        };
        static const SafeUnsignedOp ops[] = {
            {"safe_add_func_uint", MOP_ADD},
            {"safe_sub_func_uint", MOP_SUB},
            {"safe_mul_func_uint", MOP_MUL},
            {"safe_div_func_uint", MOP_CSMITH_SAFE_DIV},
            {"safe_mod_func_uint", MOP_CSMITH_SAFE_MOD},
        };

        MOp op = MOP_NOP;
        const char *bits_text = nullptr;
        for (const auto &entry : ops) {
            size_t len = strlen(entry.prefix);
            if (strncmp(fn_name, entry.prefix, len) == 0) {
                op = entry.op;
                bits_text = fn_name + len;
                break;
            }
        }
        long bits = 0;
        int vl = -1;
        int vr = -1;
        int vd = -1;
        if (bits_text) {
            if (!parse_uint_bits(bits_text, "_t_u_u", &bits))
                return -1;

            anode left_arg = ANODE_VALUE(args);
            anode right_arg = ANODE_VALUE(ANODE_CHAIN(args));
            vl = emit_expr(left_arg);
            vr = emit_expr(right_arg);
            vl = coerce_helper_arg(left_arg, vl, bits, true);
            vr = coerce_helper_arg(right_arg, vr, bits, true);
            vd = mf_->new_vreg();
            MInsn insn;
            insn.op = op;
            insn.vd = vd;
            insn.vs[0] = vl;
            insn.vs[1] = vr;
            insn.op_size = (int)(bits / 8);
            insn.is_unsigned = true;
            mf_->emit(insn);
            return vd;
        }

        struct SafeSignedOp {
            const char *prefix;
            MOp direct_op;
            MOp safe_op;
            bool always_safe;
        };
        static const SafeSignedOp signed_ops[] = {
            {"safe_add_func_int", MOP_ADD, MOP_CSMITH_SAFE_SIGNED_ADD, false},
            {"safe_sub_func_int", MOP_SUB, MOP_CSMITH_SAFE_SIGNED_SUB, false},
            {"safe_mul_func_int", MOP_MUL, MOP_CSMITH_SAFE_SIGNED_MUL, false},
            {"safe_div_func_int", MOP_DIV, MOP_CSMITH_SAFE_SIGNED_DIV, true},
            {"safe_mod_func_int", MOP_MOD, MOP_CSMITH_SAFE_SIGNED_MOD, true},
        };

        op = MOP_NOP;
        bits_text = nullptr;
        bool always_safe = false;
        MOp direct_op = MOP_NOP;
        for (const auto &entry : signed_ops) {
            size_t len = strlen(entry.prefix);
            if (strncmp(fn_name, entry.prefix, len) == 0) {
                direct_op = entry.direct_op;
                op = entry.safe_op;
                always_safe = entry.always_safe;
                bits_text = fn_name + len;
                break;
            }
        }
        if (!bits_text)
            return -1;

        bits = 0;
        if (!parse_uint_bits(bits_text, "_t_s_s", &bits))
            return -1;

        anode left_arg = ANODE_VALUE(args);
        anode right_arg = ANODE_VALUE(ANODE_CHAIN(args));
        vl = emit_expr(left_arg);
        vr = emit_expr(right_arg);
        vl = coerce_helper_arg(left_arg, vl, bits, false);
        vr = coerce_helper_arg(right_arg, vr, bits, false);
        vd = mf_->new_vreg();
        MInsn signed_insn;
        signed_insn.op = (!always_safe && bits <= 16) ? direct_op : op;
        signed_insn.vd = vd;
        signed_insn.vs[0] = vl;
        signed_insn.vs[1] = vr;
        signed_insn.op_size = (int)(bits / 8);
        signed_insn.is_unsigned = false;
        mf_->emit(signed_insn);
        return vd;
    }

    // Check if a function call is a known helper that should be inlined.
    // Returns the vreg with the result, or -1 if not a recognized helper.
    int emit_builtin_call(const char *fn_name, anode args, anode call_expr) {
        int safe_result = emit_csmith_safe_unsigned_call(fn_name, args);
        if (safe_result >= 0)
            return safe_result;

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

        auto emit_unary_bitop = [&](MOp op, int arg_size) -> int {
            if (!args) return -1;
            int va = emit_expr(ANODE_VALUE(args));
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = op;
            insn.vd = vd;
            insn.vs[0] = va;
            insn.op_size = arg_size;
            mf_->emit(insn);
            return vd;
        };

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

        // __builtin_ffs(x) family: 1-based index of least significant set bit, or 0.
        if (strcmp(fn_name, "__builtin_ffs") == 0)
            return emit_unary_bitop(MOP_FFS, 4);
        if (strcmp(fn_name, "__builtin_ffsl") == 0 ||
            strcmp(fn_name, "__builtin_ffsll") == 0)
            return emit_unary_bitop(MOP_FFS, 8);

        // __builtin_popcount(x) family.
        if (strcmp(fn_name, "__builtin_popcount") == 0 ||
            strcmp(fn_name, "__builtin_popcountl") == 0)
            return emit_unary_bitop(MOP_POPCNT, strcmp(fn_name, "__builtin_popcount") == 0 ? 4 : 8);
        if (strcmp(fn_name, "__builtin_popcountll") == 0)
            return emit_unary_bitop(MOP_POPCNT, 8);

        // __builtin_parity(x) family.
        if (strcmp(fn_name, "__builtin_parity") == 0 ||
            strcmp(fn_name, "__builtin_parityl") == 0)
            return emit_unary_bitop(MOP_PARITY, strcmp(fn_name, "__builtin_parity") == 0 ? 4 : 8);
        if (strcmp(fn_name, "__builtin_parityll") == 0)
            return emit_unary_bitop(MOP_PARITY, 8);

        // __builtin_ia32_crc32qi(crc, byte) → x86-64 crc32b.
        if (strcmp(fn_name, "__builtin_ia32_crc32qi") == 0) {
            if (!args || !ANODE_CHAIN(args)) return -1;
            int vcrc = emit_expr(ANODE_VALUE(args));
            int vbyte = emit_expr(ANODE_VALUE(ANODE_CHAIN(args)));
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_CRC32QI;
            insn.vd = vd;
            insn.vs[0] = vcrc;
            insn.vs[1] = vbyte;
            insn.op_size = 4;
            insn.src_size = 1;
            mf_->emit(insn);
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

        // __builtin_va_start(ap, last_arg) — initialize va_list
        if (strcmp(fn_name, "__builtin_va_start") == 0) {
            if (!args || !ANODE_CHAIN(args)) return -1;
            anode ap_expr = ANODE_VALUE(args);
            if (!ap_expr) return -1;

            // ap is an array va_list[1], which decays to pointer when passed as arg.
            // We need the ADDRESS of the va_list struct, not its value.
            // Find the underlying variable and emit LEA to get its address.
            anode ap_var = ap_expr;
            while (ap_var && (anode_code(ap_var) == CONVERT_EXPR || anode_code(ap_var) == NOP_EXPR))
                ap_var = ANODE_OPERAND(ap_var, 0);

            int ap_vr;
            if (ap_var && (anode_code(ap_var) == VAR_DECL || anode_code(ap_var) == PARM_DECL)) {
                ap_vr = mf_->new_vreg();
                if (g_global_vars.count(ap_var)) {
                    MInsn lea;
                    lea.op = MOP_LEA_LABEL;
                    lea.vd = ap_vr;
                    anode nm = decl_name(ap_var);
                    lea.label = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                    lea.ptr_sz = true;
                    mf_->emit(lea);
                } else {
                    locs_.alloc(ap_var);
                    MInsn lea;
                    lea.op = MOP_LEA;
                    lea.vd = ap_vr;
                    lea.fp_offset = locs_.get_offset(ap_var);
                    lea.ptr_sz = true;
                    mf_->emit(lea);
                }
            } else {
                // Fallback: emit_expr (may load value instead of address)
                ap_vr = emit_expr(ap_expr);
            }

            // Count fixed GP and FP args from the function ABI plan.
            int fixed_gp = 0, fixed_fp = 0;
            if (abi_) {
                fixed_gp = function_plan_.fixed_gp_reg_count;
                fixed_fp = function_plan_.fixed_sse_reg_count;
            }

            // va_list struct layout:
            //   offset 0: gp_offset (unsigned int)
            //   offset 4: fp_offset (unsigned int)
            //   offset 8: overflow_arg_area (void*)
            //   offset 16: reg_save_area (void*)

            // Store gp_offset = fixed_gp * 8
            int gp_off_val = fixed_gp * 8;
            int vr_gp = mf_->new_vreg();
            MInsn mov_gp;
            mov_gp.op = MOP_MOV_IMM;
            mov_gp.vd = vr_gp;
            mov_gp.imm = gp_off_val;
            mf_->emit(mov_gp);
            MInsn store_gp;
            store_gp.op = MOP_STORE_IND;
            store_gp.vs[0] = ap_vr;      // base pointer
            store_gp.vs[1] = vr_gp;      // value
            store_gp.imm = 0;            // offset 0
            store_gp.op_size = 4;        // unsigned int
            mf_->emit(store_gp);

            // Store fp_offset = 48 + fixed_fp * 16
            int fp_off_val = 48 + fixed_fp * 16;
            int vr_fp = mf_->new_vreg();
            MInsn mov_fp;
            mov_fp.op = MOP_MOV_IMM;
            mov_fp.vd = vr_fp;
            mov_fp.imm = fp_off_val;
            mf_->emit(mov_fp);
            MInsn store_fp;
            store_fp.op = MOP_STORE_IND;
            store_fp.vs[0] = ap_vr;
            store_fp.vs[1] = vr_fp;
            store_fp.imm = 4;            // offset 4
            store_fp.op_size = 4;
            mf_->emit(store_fp);

            // Store overflow_arg_area = address of first stack-passed arg
            // Stack args start at 16(%rbp) (past return addr + old rbp)
            // The first stack arg index is at word offset = (fixed_gp + fixed_fp used for regs)
            // But for overflow, we need the address of the first arg that didn't fit in regs.
            // On x86-64, stack args are at 16(%rbp), 24(%rbp), etc.
            int overflow_vr = mf_->new_vreg();
            MInsn lea_overflow;
            lea_overflow.op = MOP_LEA;
            lea_overflow.vd = overflow_vr;
            lea_overflow.fp_offset = 16;  // first stack arg
            lea_overflow.ptr_sz = true;
            mf_->emit(lea_overflow);
            MInsn store_overflow;
            store_overflow.op = MOP_STORE_IND;
            store_overflow.vs[0] = ap_vr;
            store_overflow.vs[1] = overflow_vr;
            store_overflow.imm = 8;       // offset 8
            store_overflow.ptr_sz = true;
            mf_->emit(store_overflow);

            // Store reg_save_area = address of register save area
            int rsa_vr = mf_->new_vreg();
            MInsn lea_rsa;
            lea_rsa.op = MOP_LEA;
            lea_rsa.vd = rsa_vr;
            lea_rsa.fp_offset = mf_->reg_save_area_fp;
            lea_rsa.ptr_sz = true;
            mf_->emit(lea_rsa);
            MInsn store_rsa;
            store_rsa.op = MOP_STORE_IND;
            store_rsa.vs[0] = ap_vr;
            store_rsa.vs[1] = rsa_vr;
            store_rsa.imm = 16;           // offset 16
            store_rsa.ptr_sz = true;
            mf_->emit(store_rsa);

            return -2; // no return value
        }

        // __builtin_va_arg(ap, type) — read next variadic argument
        // This is handled specially via VA_ARG_EXPR in the expression path,
        // but if called as a regular builtin, we emit the logic here.
        if (strcmp(fn_name, "__builtin_va_arg") == 0) {
            // Should not reach here — VA_ARG_EXPR is handled in emit_expr
            return -1;
        }

        // __builtin_va_end(ap) — no-op on x86-64
        if (strcmp(fn_name, "__builtin_va_end") == 0) {
            return -2; // no return value
        }

        // __builtin_va_copy(dest, src) — copy va_list (24 bytes)
        if (strcmp(fn_name, "__builtin_va_copy") == 0) {
            if (!args || !ANODE_CHAIN(args)) return -1;
            anode dest_expr = ANODE_VALUE(args);
            anode src_expr = ANODE_VALUE(ANODE_CHAIN(args));
            if (!dest_expr || !src_expr) return -1;

            // Get addresses of dest and src (they are va_list arrays)
            auto get_addr = [&](anode e) -> int {
                anode v = e;
                while (v && (anode_code(v) == CONVERT_EXPR || anode_code(v) == NOP_EXPR))
                    v = ANODE_OPERAND(v, 0);
                if (v && (anode_code(v) == VAR_DECL || anode_code(v) == PARM_DECL)) {
                    int vr = mf_->new_vreg();
                    locs_.alloc(v);
                    MInsn lea;
                    lea.op = MOP_LEA;
                    lea.vd = vr;
                    lea.fp_offset = locs_.get_offset(v);
                    lea.ptr_sz = true;
                    mf_->emit(lea);
                    return vr;
                }
                return emit_expr(e);
            };
            int dest_vr = get_addr(dest_expr);
            int src_vr = get_addr(src_expr);

            // Copy 24 bytes: 3 quadwords
            for (int i = 0; i < 3; i++) {
                // Load from src + i*8
                int tmp = mf_->new_vreg();
                MInsn load;
                load.op = MOP_LOAD_IND;
                load.vd = tmp;
                load.vs[0] = src_vr;
                load.imm = i * 8;
                load.ptr_sz = true;
                mf_->emit(load);

                // Store to dest + i*8
                MInsn store;
                store.op = MOP_STORE_IND;
                store.vs[0] = dest_vr;
                store.vs[1] = tmp;
                store.imm = i * 8;
                store.ptr_sz = true;
                mf_->emit(store);
            }

            return -2; // no return value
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

    const lightc::Type *value_type(anode expr) {
        if (!expr) return nullptr;
        if (anode_code(expr) == COMPOUND_EXPR)
            return value_type(ANODE_OPERAND(expr, 1));
        if (expr->type) return expr->type;
        int code = anode_code(expr);
        if (code == IR_SSA_NAME) {
            anode var = ((anode_ssa_name*)expr)->var;
            return var ? var->type : nullptr;
        }
        if (code == MEM_REF) {
            anode base = ANODE_OPERAND(expr, 0);
            const lightc::Type *base_ty = value_type(base);
            if (base_ty && base_ty->is_pointer()) {
                auto *pt = static_cast<const lightc::PointerType*>(base_ty);
                return pt->pointee();
            }
        }
        return nullptr;
    }

    bool is_float_expr(anode expr) {
        if (!expr) return false;
        int code = anode_code(expr);
        // Comparison and logical ops always produce integer results (0 or 1)
        if (code == LT_EXPR || code == LE_EXPR || code == GT_EXPR ||
            code == GE_EXPR || code == EQ_EXPR || code == NE_EXPR ||
            code == TRUTH_AND_EXPR || code == TRUTH_OR_EXPR ||
            code == TRUTH_ANDIF_EXPR || code == TRUTH_ORIF_EXPR ||
            code == TRUTH_NOT_EXPR || code == TRUTH_XOR_EXPR)
            return false;
        if (const lightc::Type *ty = value_type(expr))
            return ty->is_float();
        if (code == REAL_CST) return true;
        if (code == PLUS_EXPR || code == MINUS_EXPR || code == MULT_EXPR ||
            code == TRUNC_DIV_EXPR || code == NEGATE_EXPR ||
            code == CONVERT_EXPR || code == NOP_EXPR || code == NON_LVALUE_EXPR) {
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
        if (!expr) return 0;
        if (const lightc::Type *ty = value_type(expr)) {
            int sz = ty->size();
            if (sz == 1 || sz == 2 || sz == 4 || sz == 8) return sz;
        }
        // For MEM_REF with missing/invalid type, derive from pointer base's pointee
        if (anode_code(expr) == MEM_REF) {
            anode base = ANODE_OPERAND(expr, 0);
            if (base && base->type && base->type->is_pointer()) {
                auto *pt = static_cast<const lightc::PointerType*>(base->type);
                if (pt->pointee()) {
                    int sz = pt->pointee()->size();
                    if (sz == 1 || sz == 2 || sz == 4 || sz == 8) return sz;
                }
            }
        }
        return 0;
    }

    anode strip_non_lvalue(anode expr) {
        while (expr) {
            if (anode_code(expr) == NON_LVALUE_EXPR) {
                expr = ANODE_OPERAND(expr, 0);
            } else if (anode_code(expr) == COMPOUND_EXPR) {
                expr = ANODE_OPERAND(expr, 1);
            } else {
                break;
            }
        }
        return expr;
    }

    const lightc::FieldDecl *component_field_decl(anode expr) {
        expr = strip_non_lvalue(expr);
        if (!expr || anode_code(expr) != COMPONENT_REF) return nullptr;
        anode base = ANODE_OPERAND(expr, 0);
        anode field_name = ANODE_OPERAND(expr, 1);
        if (!field_name || anode_code(field_name) != IDENTIFIER_NODE) return nullptr;

        const lightc::Type *base_ty = value_type(base);
        if (!base_ty || !base_ty->is_aggregate()) return nullptr;
        auto *st = static_cast<const lightc::StructType*>(base_ty);
        return st->find_field(IDENTIFIER_POINTER(field_name));
    }

    bool unsigned_bitfield_promotes_to_int(anode expr) {
        const lightc::FieldDecl *fd = component_field_decl(expr);
        if (!fd || fd->bit_width <= 0 || fd->bit_width >= 32) return false;
        if (!fd->type || !fd->type->is_integer()) return false;
        auto *it = static_cast<const lightc::IntegerType*>(fd->type);
        return it->is_unsigned();
    }

    int get_promoted_op_size(anode expr) {
        int sz = get_op_size(expr);
        if (unsigned_bitfield_promotes_to_int(expr)) return 4;
        const lightc::Type *ty = value_type(expr);
        if (ty && ty->is_integer() && sz > 0 && sz < 4) return 4;
        return sz;
    }

    bool is_unsigned_after_integer_promotion(anode expr) {
        if (!is_type_unsigned(expr)) return false;
        if (unsigned_bitfield_promotes_to_int(expr)) return false;
        int sz = get_op_size(expr);
        if (sz > 0 && sz < 4) return false;
        return true;
    }

    int get_cmp_op_size(anode cmp_expr) {
        if (!cmp_expr) return 0;
        anode op0 = ANODE_OPERAND(cmp_expr, 0);
        anode op1 = ANODE_OPERAND(cmp_expr, 1);
        int s0 = get_promoted_op_size(op0);
        int s1 = get_promoted_op_size(op1);
        int sz = s0 > s1 ? s0 : s1;
        // C integer promotion: sub-int types promote to int for comparison
        if (sz > 0 && sz < 4) sz = 4;
        return sz;
    }

    int get_binop_size(anode expr) {
        int sz = get_op_size(expr);
        if (expr && anode_code_length(ANODE_CODE(expr)) >= 2) {
            anode op0 = ANODE_OPERAND(expr, 0);
            anode op1 = ANODE_OPERAND(expr, 1);
            int s0 = get_op_size(op0);
            int s1 = get_op_size(op1);
            int max_op = s0 > s1 ? s0 : s1;
            if (max_op > sz) sz = max_op;
        }
        if (sz > 0 && sz < 4) sz = 4;
        return sz;
    }

    bool get_cmp_unsigned(anode cmp_expr) {
        if (!cmp_expr) return false;
        anode op0 = ANODE_OPERAND(cmp_expr, 0);
        anode op1 = ANODE_OPERAND(cmp_expr, 1);
        bool u0 = is_unsigned_after_integer_promotion(op0);
        bool u1 = is_unsigned_after_integer_promotion(op1);
        if (u0 == u1) return u0;
        int s0 = get_promoted_op_size(op0);
        int s1 = get_promoted_op_size(op1);
        if (s0 == 0) s0 = 4;
        if (s1 == 0) s1 = 4;
        // C usual arithmetic conversions: both sub-int types promote to signed int
        if (s0 < 4 && s1 < 4) return false;
        // If one is wider, use its signedness
        if (s0 > s1) return u0;
        if (s1 > s0) return u1;
        // Same size (>= 4), different signedness: unsigned wins
        return true;
    }

    // Same C usual-arithmetic-conversion rules as get_cmp_unsigned, but for
    // binary operators (/, %, etc.) that need to pick signed vs unsigned
    // semantics based on the COMMON type, not just op0.
    bool get_binop_unsigned(anode bin_expr) {
        return get_cmp_unsigned(bin_expr);
    }

    bool is_type_unsigned(anode expr) {
        const lightc::Type *ty = value_type(expr);
        if (!ty) return false;
        if (ty->is_integer()) {
            auto *it = static_cast<const lightc::IntegerType*>(ty);
            return it->is_unsigned();
        }
        return false;
    }

    bool is_pointer_expr(anode expr) {
        if (!expr) return false;
        if (expr->type && expr->type->is_pointer()) return true;
        int code = anode_code(expr);
        if (code == IR_SSA_NAME) {
            anode var = ((anode_ssa_name*)expr)->var;
            return var && var->type && var->type->is_pointer();
        }
        return false;
    }

    bool has_pointer_operand(anode expr) {
        if (!expr) return false;
        if (is_pointer_expr(expr)) return true;
        int nops = anode_code_length(anode_code(expr));
        for (int i = 0; i < nops; i++) {
            anode op = ANODE_OPERAND(expr, i);
            if (op && is_pointer_expr(op)) return true;
        }
        return false;
    }

    bool is_double_expr(anode expr) {
        if (!expr) return false;
        const lightc::Type *ty = value_type(expr);
        if (ty && ty->is_float()) {
            return ty->size() == 8;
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

    std::vector<const lightc::Type*> collect_call_arg_types(anode args) const {
        std::vector<const lightc::Type*> types;
        for (anode a = args; a; a = ANODE_CHAIN(a)) {
            anode arg = ANODE_VALUE(a);
            types.push_back(arg ? arg->type : nullptr);
        }
        return types;
    }

    ABICallPlan build_call_plan(anode args, const lightc::Type *return_type) const {
        if (!abi_)
            return ABICallPlan();
        ABICallPlanManager planner(*abi_);
        return planner.build(collect_call_arg_types(args), return_type);
    }

    std::vector<const lightc::Type*> collect_function_param_types(anode params) const {
        std::vector<const lightc::Type*> types;
        for (anode pr = params; pr; pr = ANODE_CHAIN(pr)) {
            anode param = ANODE_VALUE(pr);
            if (!param)
                break;
            if (ANODE_CODE(param) != PARM_DECL)
                continue;
            types.push_back(param->type);
        }
        return types;
    }

    ABIFunctionPlan build_current_function_plan() const {
        if (!abi_ || !mf_)
            return ABIFunctionPlan();
        ABIFunctionPlanManager planner(*abi_);
        return planner.build(collect_function_param_types(mf_->func_params),
                             mf_->func_ret_type);
    }

    // Emit call arguments using ABI to assign registers/stack.
    CallArgInfo emit_call_args(anode args, const ABICallPlan &plan, int sret_offset) {
        CallArgInfo info;
        bool sret_call = plan.uses_sret;
        if (!args && !sret_call) return info;
        if (!abi_ && !sret_call) return info;

        // If sret, prepare hidden pointer as first argument
        // Compute LEA and spill to stack so it survives Phase 1 arg evaluation.
        // The actual SET_ARG is deferred to Phase 3.
        int sret_spill_fp = 0;
        if (sret_call) {
            int addr_vr = mf_->new_vreg();
            MInsn lea;
            lea.op = MOP_LEA;
            lea.vd = addr_vr;
            lea.fp_offset = sret_offset;
            mf_->emit(lea);

            static int sret_call_counter = 0;
            char buf[32];
            snprintf(buf, sizeof(buf), "__sret_call_%d__", sret_call_counter++);
            anode sentinel = (anode)new anode_identifier(buf);
            sret_spill_fp = locs_.alloc(sentinel);

            MInsn spill;
            spill.op = MOP_STORE;
            spill.vs[0] = addr_vr;
            spill.fp_offset = sret_spill_fp;
            spill.ptr_sz = true;
            mf_->emit(spill);

            // The call plan has already reserved the hidden first GP argument.
        }

        if ((!args || !abi_) && !sret_call) return info;
        if (!abi_) {
            if (sret_call) {
                int reload_vr = mf_->new_vreg();
                MInsn reload;
                reload.op = MOP_LOAD;
                reload.vd = reload_vr;
                reload.fp_offset = sret_spill_fp;
                reload.ptr_sz = true;
                mf_->emit(reload);
                MInsn set_arg;
                set_arg.op = MOP_SET_ARG;
                set_arg.vs[0] = reload_vr;
                set_arg.imm = 5;  // %rdi
                set_arg.ptr_sz = true;
                mf_->emit(set_arg);
            }
            return info;
        }

        // Two-phase approach: compute all arg values first, then emit SET_ARGs.
        // This prevents RA from clobbering arg registers during value computation.

        struct StackArg {
            int vreg;
            int fp_offset;
            int size_bytes;
            int outgoing_offset;
            bool is_global;
            std::string label;
            int global_off;
            bool is_pointer;
            int base_vreg;
            int pointer_off;
        };
        struct RegArg {
            int vreg;
            int reg_index;
            int op_size;
            bool is_unsigned;
            bool ptr_sz;
            bool is_sse;
            bool is_double;
            bool is_aggregate;
            int fp_offset;
        };
        std::vector<StackArg> stack_args;
        std::vector<RegArg> reg_args;

        // Phase 1: compute all argument values into vregs
        int arg_index = 0;
        for (anode a = args; a; a = ANODE_CHAIN(a)) {
            anode arg = ANODE_VALUE(a);
            const ABIArgPlan *arg_plan = nullptr;
            if (arg_index < (int)plan.args.size())
                arg_plan = &plan.args[arg_index];
            arg_index++;

            if (!arg) continue;
            const lightc::Type *arg_type = arg->type;
            bool is_agg = arg_type && arg_type->is_aggregate();
            ArgLoc loc;
            if (arg_plan)
                loc = arg_plan->location;

            if (loc.kind == ArgLoc::STACK) {
                int arg_sz = is_agg ? arg_type->size() : (arg_type ? arg_type->size() : 8);
                int arg_base_offset = loc.index * 8;

                if (is_agg) {
                    AggregateAddr src;
                    if (anode_code(arg) == CALL_EXPR) {
                        static int stack_agg_arg_call_tmp_counter = 0;
                        char tmp_buf[48];
                        snprintf(tmp_buf, sizeof(tmp_buf), "__stack_agg_arg_call_tmp_%d__",
                                 stack_agg_arg_call_tmp_counter++);
                        anode sentinel = (anode)new anode_identifier(tmp_buf);
                        sentinel->type = arg_type;
                        int tmp_off = locs_.alloc(sentinel);
                        int saved_dest = struct_ret_dest_;
                        struct_ret_dest_ = tmp_off;
                        emit_expr(arg);
                        struct_ret_dest_ = saved_dest;
                        src = stack_addr(tmp_off);
                    } else {
                        src = aggregate_addr_for_arg(arg);
                    }

                    for (int off = 0; off < arg_sz; ) {
                        int chunk = aggregate_chunk_size(arg_sz - off);
                        StackArg sa;
                        sa.vreg = -1;
                        sa.size_bytes = chunk;
                        sa.outgoing_offset = arg_base_offset + off;
                        sa.is_global = false;
                        sa.global_off = 0;
                        sa.is_pointer = false;
                        sa.base_vreg = -1;
                        sa.pointer_off = 0;
                        if (src.kind == AggregateAddr::GLOBAL) {
                            sa.is_global = true;
                            sa.label = src.label ? src.label : "unknown";
                            sa.global_off = src.byte_offset + off;
                        } else if (src.kind == AggregateAddr::POINTER) {
                            sa.is_pointer = true;
                            sa.base_vreg = src.base_vreg;
                            sa.pointer_off = src.byte_offset + off;
                        } else {
                            sa.fp_offset = src.fp_offset + off;
                        }
                        stack_args.push_back(sa);
                        off += chunk;
                    }
                } else {
                    int vr = emit_expr(arg);
                    StackArg sa;
                    sa.vreg = vr;
                    sa.fp_offset = 0;
                    sa.size_bytes = 8;
                    sa.outgoing_offset = arg_base_offset;
                    sa.is_global = false;
                    sa.global_off = 0;
                    sa.is_pointer = false;
                    sa.base_vreg = -1;
                    sa.pointer_off = 0;
                    stack_args.push_back(sa);
                }
            } else if (is_agg && loc.kind == ArgLoc::REG_GP && loc.num_regs > 0) {
                int arg_sz = arg_type ? arg_type->size() : loc.num_regs * 8;
                AggregateAddr src;
                if (anode_code(arg) == CALL_EXPR) {
                    static int agg_arg_call_tmp_counter = 0;
                    char tmp_buf[40];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__agg_arg_call_tmp_%d__", agg_arg_call_tmp_counter++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = arg_type;
                    int tmp_off = locs_.alloc(sentinel);
                    int saved_dest = struct_ret_dest_;
                    struct_ret_dest_ = tmp_off;
                    emit_expr(arg);
                    struct_ret_dest_ = saved_dest;
                    src = stack_addr(tmp_off);
                } else {
                    src = aggregate_addr_for_arg(arg);
                }
                int src_stack_off = 0;
                if (src.kind == AggregateAddr::STACK) {
                    src_stack_off = src.fp_offset;
                } else {
                    static int agg_arg_tmp_counter = 0;
                    char tmp_buf[32];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__agg_arg_tmp_%d__", agg_arg_tmp_counter++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = arg_type;
                    src_stack_off = locs_.alloc(sentinel);
                    emit_aggregate_copy(stack_addr(src_stack_off), src, arg_sz);
                }
                for (int i = 0, off = 0; i < loc.num_regs && off < arg_sz; i++) {
                    int chunk = arg_sz - off;
                    if (chunk > 8) chunk = 8;

                    RegArg ra;
                    ra.vreg = -1;
                    ra.reg_index = loc.regs[i];
                    ra.op_size = chunk;
                    ra.is_unsigned = true;
                    ra.ptr_sz = (chunk == 8);
                    ra.is_sse = false;
                    ra.is_double = false;
                    ra.is_aggregate = true;
                    ra.fp_offset = src_stack_off + off;
                    reg_args.push_back(ra);
                    off += chunk;
                }
            } else if (is_agg && loc.kind == ArgLoc::REG_MIXED) {
                int arg_sz = arg_type ? arg_type->size() : loc.num_regs * 8;
                int src_stack_off = materialize_aggregate_arg_stack(
                    arg, arg_type, "__mixed_agg_arg");

                for (int i = 0, off = 0; i < loc.num_regs && off < arg_sz; i++) {
                    int chunk = arg_sz - off;
                    if (chunk > 8) chunk = 8;

                    if (loc.classes[i] == ArgLoc::CLASS_SSE) {
                        int move_size = sse_aggregate_move_size(loc, i);
                        int vr = mf_->new_vreg();
                        MInsn load;
                        load.op = MOP_FLOAD;
                        load.vd = vr;
                        load.fp_offset = src_stack_off + off;
                        load.is_fp = true;
                        load.is_double = loc.reg_is_double[i];
                        load.op_size = move_size;
                        mf_->emit(load);

                        RegArg ra;
                        ra.vreg = vr;
                        ra.reg_index = loc.regs[i];
                        ra.op_size = move_size;
                        ra.is_unsigned = false;
                        ra.ptr_sz = false;
                        ra.is_sse = true;
                        ra.is_double = loc.reg_is_double[i];
                        ra.is_aggregate = false;
                        ra.fp_offset = 0;
                        reg_args.push_back(ra);
                    } else {
                        RegArg ra;
                        ra.vreg = -1;
                        ra.reg_index = loc.regs[i];
                        ra.op_size = chunk;
                        ra.is_unsigned = true;
                        ra.ptr_sz = (chunk == 8);
                        ra.is_sse = false;
                        ra.is_double = false;
                        ra.is_aggregate = true;
                        ra.fp_offset = src_stack_off + off;
                        reg_args.push_back(ra);
                    }

                    off += chunk;
                }
            } else if (is_agg && loc.kind == ArgLoc::REG_SSE) {
                int arg_sz = arg_type ? arg_type->size() : (loc.is_double ? 8 : 4);
                AggregateAddr src;
                if (anode_code(arg) == CALL_EXPR) {
                    static int sse_agg_arg_call_tmp_counter = 0;
                    char tmp_buf[40];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__sse_agg_arg_call_tmp_%d__",
                             sse_agg_arg_call_tmp_counter++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = arg_type;
                    int tmp_off = locs_.alloc(sentinel);
                    int saved_dest = struct_ret_dest_;
                    struct_ret_dest_ = tmp_off;
                    emit_expr(arg);
                    struct_ret_dest_ = saved_dest;
                    src = stack_addr(tmp_off);
                } else {
                    src = aggregate_addr_for_arg(arg);
                }

                int src_stack_off = 0;
                if (src.kind == AggregateAddr::STACK) {
                    src_stack_off = src.fp_offset;
                } else {
                    static int sse_agg_arg_tmp_counter = 0;
                    char tmp_buf[32];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__sse_agg_arg_tmp_%d__",
                             sse_agg_arg_tmp_counter++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = arg_type;
                    src_stack_off = locs_.alloc(sentinel);
                    emit_aggregate_copy(stack_addr(src_stack_off), src, arg_sz);
                }

                int vr = mf_->new_vreg();
                MInsn load;
                load.op = MOP_FLOAD;
                load.vd = vr;
                load.fp_offset = src_stack_off;
                load.is_fp = true;
                load.is_double = loc.is_double;
                mf_->emit(load);

                RegArg ra;
                ra.vreg = vr;
                ra.reg_index = loc.index;
                ra.op_size = 0;
                ra.is_unsigned = false;
                ra.ptr_sz = false;
                ra.is_sse = true;
                ra.is_double = loc.is_double;
                ra.is_aggregate = false;
                ra.fp_offset = 0;
                reg_args.push_back(ra);
            } else {
                int vr = emit_expr(arg);
                RegArg ra;
                ra.vreg = vr;
                ra.op_size = 0;
                ra.is_unsigned = false;
                ra.ptr_sz = false;
                ra.is_sse = false;
                ra.is_double = false;
                ra.is_aggregate = false;
                ra.fp_offset = 0;
                if (loc.kind == ArgLoc::REG_SSE) {
                    ra.reg_index = loc.index;
                    ra.is_sse = true;
                    ra.is_double = loc.is_double;
                } else if (loc.kind == ArgLoc::REG_GP) {
                    ra.reg_index = loc.index;
                    int arg_sz = get_op_size(arg);
                    if (arg_sz > 0 && arg_sz < 8) {
                        ra.op_size = arg_sz;
                        ra.is_unsigned = is_type_unsigned(arg);
                    }
                }
                reg_args.push_back(ra);
            }
        }

        // Phase 2: materialize stack arguments in one contiguous outgoing
        // argument area. MEMORY-class aggregates must be byte-contiguous; a
        // sequence of pushq instructions would add padding between chunks.
        int total_stack_bytes = plan.stack_bytes;
        if (total_stack_bytes > 0) {
            MInsn sub;
            sub.op = MOP_ADJSP;
            sub.imm = total_stack_bytes;
            mf_->emit(sub);
        }
        for (int i = 0; i < (int)stack_args.size(); i++) {
            int vr = stack_args[i].vreg;
            if (vr < 0) {
                vr = mf_->new_vreg();
                if (stack_args[i].is_global) {
                    MInsn load;
                    load.op = MOP_LOAD_GLOBAL;
                    load.vd = vr;
                    load.label = strdup(stack_args[i].label.c_str());
                    load.op_size = stack_args[i].size_bytes;
                    load.ptr_sz = (stack_args[i].size_bytes == 8);
                    load.is_unsigned = true;
                    load.fp_offset = stack_args[i].global_off;
                    mf_->emit(load);
                } else {
                    MInsn load;
                    load.vd = vr;
                    if (stack_args[i].is_pointer) {
                        load.op = MOP_LOAD_IND;
                        load.vs[0] = stack_args[i].base_vreg;
                        load.imm = stack_args[i].pointer_off;
                    } else {
                        load.op = MOP_LOAD;
                        load.fp_offset = stack_args[i].fp_offset;
                    }
                    load.op_size = stack_args[i].size_bytes;
                    load.ptr_sz = (stack_args[i].size_bytes == 8);
                    load.is_unsigned = true;
                    mf_->emit(load);
                }
            }
            MInsn store_arg;
            store_arg.op = MOP_STORE_STACK_ARG;
            store_arg.vs[0] = vr;
            store_arg.imm = stack_args[i].outgoing_offset;
            store_arg.op_size = stack_args[i].size_bytes;
            store_arg.ptr_sz = (stack_args[i].size_bytes == 8);
            mf_->emit(store_arg);
        }

        // Phase 3: emit all SET_ARG/SET_FARG together (tight group before CALL)
        // Emit sret SET_ARG first (hidden first argument in %rdi)
        if (sret_call) {
            int reload_vr = mf_->new_vreg();
            MInsn reload;
            reload.op = MOP_LOAD;
            reload.vd = reload_vr;
            reload.fp_offset = sret_spill_fp;
            reload.ptr_sz = true;
            mf_->emit(reload);

            MInsn set_arg;
            set_arg.op = MOP_SET_ARG;
            set_arg.vs[0] = reload_vr;
            set_arg.imm = (plan.sret_gp_reg >= 0) ? plan.sret_gp_reg : 5;  // %rdi
            set_arg.ptr_sz = true;
            mf_->emit(set_arg);
        }
        for (auto &ra : reg_args) {
            if (ra.is_aggregate) {
                MInsn set_arg;
                set_arg.op = MOP_SET_AGGREGATE_ARG;
                set_arg.fp_offset = ra.fp_offset;
                set_arg.abi_index = ra.reg_index;
                set_arg.op_size = ra.op_size;
                mf_->emit(set_arg);
            } else if (ra.is_sse) {
                MInsn set_arg;
                set_arg.op = MOP_SET_FARG;
                set_arg.vs[0] = ra.vreg;
                set_arg.imm = ra.reg_index;
                set_arg.is_fp = true;
                set_arg.is_double = ra.is_double;
                set_arg.op_size = ra.op_size;
                mf_->emit(set_arg);
            } else {
                MInsn set_arg;
                set_arg.op = MOP_SET_ARG;
                set_arg.vs[0] = ra.vreg;
                set_arg.imm = ra.reg_index;
                if (ra.op_size > 0) {
                    set_arg.op_size = ra.op_size;
                    set_arg.is_unsigned = ra.is_unsigned;
                }
                if (ra.ptr_sz)
                    set_arg.ptr_sz = true;
                mf_->emit(set_arg);
            }
        }

        info.stack_bytes = total_stack_bytes;
        info.sse_reg_count = plan.vararg_xmm_count;
        return info;
    }

    void emit_stmt(anode stmt, map<string,string>& label_map) {
        int code = anode_code(stmt);

        switch (code) {
        case DECL_STMT: {
            anode decl_list = ANODE_OPERAND(stmt, 0);
            for (anode tl = decl_list; tl; tl = ANODE_CHAIN(tl)) {
                anode d = ANODE_VALUE(tl);
                if (!d) continue;
                anode var = d;
                if (anode_code(d) == IR_SSA_NAME)
                    var = ((anode_ssa_name*)d)->var;
                if (anode_code(var) == VAR_DECL) {
                    anode_decl *vd = (anode_decl*)var;
                    if (vd->initial && var->type && var->type->is_aggregate()) {
                        int sz = var->type->size();
                        if (sz > 0) {
                            locs_.alloc(var);
                            int dst_off = locs_.get_offset(var);
                            anode init_var = vd->initial;
                            if (anode_code(init_var) == IR_SSA_NAME)
                                init_var = ((anode_ssa_name*)init_var)->var;
                            if (anode_code(vd->initial) == CALL_EXPR) {
                                int saved_dest = struct_ret_dest_;
                                struct_ret_dest_ = dst_off;
                                emit_expr(vd->initial);
                                struct_ret_dest_ = saved_dest;
                                continue;
                            }
                            bool src_is_global = (anode_code(init_var) == VAR_DECL &&
                                                  g_global_vars.count(init_var) > 0);
                            bool src_is_memref = (anode_code(init_var) == MEM_REF ||
                                                  anode_code(vd->initial) == MEM_REF);
                            if (anode_code(init_var) == VAR_DECL || anode_code(init_var) == PARM_DECL ||
                                src_is_global || src_is_memref) {
                                int src_off = 0;
                                const char *src_gname = nullptr;
                                int src_vbase_ptr = -1;
                                int src_const_off = 0;
                                if (src_is_global) {
                                    anode nm = decl_name(init_var);
                                    src_gname = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                                } else if (src_is_memref) {
                                    anode src_mr = (anode_code(vd->initial) == MEM_REF) ? vd->initial : init_var;
                                    anode src_base = ANODE_OPERAND(src_mr, 0);
                                    anode src_off_node = ANODE_OPERAND(src_mr, 1);
                                    src_vbase_ptr = emit_expr(src_base);
                                    if (src_off_node && anode_code(src_off_node) == INTEGER_CST)
                                        src_const_off = (int)((anode_int_cst*)src_off_node)->int_cst;
                                } else {
                                    locs_.alloc(init_var);
                                    src_off = locs_.get_offset(init_var);
                                }
                                AggregateAddr src = src_is_global
                                    ? global_addr(src_gname)
                                    : (src_is_memref ? pointer_addr(src_vbase_ptr, src_const_off)
                                                     : stack_addr(src_off));
                                emit_aggregate_copy(stack_addr(dst_off), src, sz);
                                continue;
                            }
                        }
                    }
                    locs_.alloc(var);
                    if (vd->initial) {
                        int vr = emit_expr(vd->initial);
                        bool is_fp = is_float_expr(var);
                        MInsn store;
                        store.op = is_fp ? MOP_FSTORE : MOP_STORE;
                        store.vs[0] = vr;
                        store.fp_offset = locs_.get_offset(var);
                        store.is_fp = is_fp;
                        store.is_double = is_fp && is_double_expr(var);
                        store.op_size = get_op_size(var);
                        if (var->type && var->type->is_pointer())
                            store.ptr_sz = true;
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

            // Unwrap SSA names to get the underlying variable
            anode lhs_var = lhs;
            if (anode_code(lhs) == IR_SSA_NAME)
                lhs_var = ((anode_ssa_name*)lhs)->var;

            // Check if this is a multi-eightbyte struct assignment
            // Also try lhs_var->type if lhs->type is NULL (SSA names may not carry type)
            const lightc::Type *eff_lhs_type = lhs->type;
            if (!eff_lhs_type && lhs_var) eff_lhs_type = lhs_var->type;
            // For MEM_REF lhs with no type, infer from rhs
            if (!eff_lhs_type && anode_code(lhs) == MEM_REF) {
                anode rv = rhs;
                if (anode_code(rv) == IR_SSA_NAME)
                    rv = ((anode_ssa_name*)rv)->var;
                if (rv && rv->type) eff_lhs_type = rv->type;
            }
            bool lhs_is_agg = eff_lhs_type && eff_lhs_type->is_aggregate();
            int lhs_sz = eff_lhs_type ? eff_lhs_type->size() : 0;
            int num_eb = (lhs_sz + 7) / 8;
            bool is_struct_call = lhs_is_agg && lhs_sz > 0 &&
                (anode_code(lhs_var) == VAR_DECL || anode_code(lhs_var) == PARM_DECL) &&
                anode_code(rhs) == CALL_EXPR;
            bool is_struct_copy = lhs_is_agg && lhs_sz > 0 &&
                (anode_code(lhs_var) == VAR_DECL || anode_code(lhs_var) == PARM_DECL) &&
                anode_code(rhs) != CALL_EXPR;

            if (is_struct_call) {
                locs_.alloc(lhs_var);
                struct_ret_dest_ = locs_.get_offset(lhs_var);
            }

            // Struct call result assigned to MEM_REF target (e.g., global array element)
            bool is_memref_struct_call = !is_struct_call && lhs_is_agg && lhs_sz > 0 &&
                anode_code(lhs) == MEM_REF && anode_code(rhs) == CALL_EXPR;
            // Fallback: check rhs (CALL_EXPR) return type for struct
            if (!is_memref_struct_call && !is_struct_call &&
                anode_code(lhs) == MEM_REF && anode_code(rhs) == CALL_EXPR) {
                const lightc::Type *call_ret = rhs->type;
                if (!call_ret) {
                    anode func = ANODE_OPERAND(rhs, 0);
                    if (func && func->type && func->type->is_function()) {
                        auto *fty = static_cast<const lightc::FunctionType*>(func->type);
                        call_ret = fty->return_type();
                    }
                }
                if (call_ret && call_ret->is_aggregate()) {
                    int csz = call_ret->size();
                    int ceb = (csz + 7) / 8;
                    if (csz > 0) {
                        eff_lhs_type = call_ret;
                        lhs_is_agg = true;
                        lhs_sz = csz;
                        num_eb = ceb;
                        is_memref_struct_call = true;
                    }
                }
            }
            if (is_memref_struct_call) {
                static int sret_memref_ctr = 0;
                char buf[32];
                snprintf(buf, sizeof(buf), "__sret_mr_%d__", sret_memref_ctr++);
                anode temp = (anode)new anode_identifier(buf);
                temp->type = eff_lhs_type;
                locs_.alloc(temp);
                struct_ret_dest_ = locs_.get_offset(temp);

                emit_expr(rhs);
                struct_ret_dest_ = -1;

                anode base = ANODE_OPERAND(lhs, 0);
                anode offset_node = ANODE_OPERAND(lhs, 1);
                int vbase = emit_expr(base);
                int off = 0;
                if (offset_node && anode_code(offset_node) == INTEGER_CST)
                    off = (int)((anode_int_cst*)offset_node)->int_cst;

                int temp_off = locs_.get_offset(temp);
                emit_aggregate_copy(pointer_addr(vbase, off), stack_addr(temp_off), lhs_sz);
                break;
            }

            int vr = emit_expr(rhs);

            if (is_struct_call) {
                struct_ret_dest_ = -1;
                (void)vr;
                break;
            }

            // LHS is already normalized by lower.cc: VAR_DECL, PARM_DECL, or MEM_REF
            if (anode_code(lhs) == VAR_DECL || anode_code(lhs) == PARM_DECL) {
                if (is_struct_copy) {
                    bool lhs_is_global = (anode_code(lhs_var) == VAR_DECL &&
                                          g_global_vars.count(lhs_var) > 0);
                    int lhs_off = 0;
                    const char *lhs_gname = nullptr;
                    if (lhs_is_global) {
                        anode nm = decl_name(lhs_var);
                        lhs_gname = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                    } else {
                        locs_.alloc(lhs_var);
                        lhs_off = locs_.get_offset(lhs_var);
                    }

                    anode rhs_var = rhs;
                    if (anode_code(rhs) == IR_SSA_NAME)
                        rhs_var = ((anode_ssa_name*)rhs)->var;
                    bool rhs_is_global = (anode_code(rhs_var) == VAR_DECL &&
                                          g_global_vars.count(rhs_var) > 0);
                    bool rhs_is_memref = (anode_code(rhs_var) == MEM_REF ||
                                          anode_code(rhs) == MEM_REF);
                    int rhs_off = 0;
                    const char *rhs_gname = nullptr;
                    int rhs_vbase_ptr = -1;
                    int rhs_const_off = 0;
                    if (rhs_is_global) {
                        anode nm = decl_name(rhs_var);
                        rhs_gname = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                    } else if (rhs_is_memref) {
                        anode rhs_mr = (anode_code(rhs) == MEM_REF) ? rhs : rhs_var;
                        anode rhs_base_node = ANODE_OPERAND(rhs_mr, 0);
                        anode rhs_off_node = ANODE_OPERAND(rhs_mr, 1);
                        rhs_vbase_ptr = emit_expr(rhs_base_node);
                        if (rhs_off_node && anode_code(rhs_off_node) == INTEGER_CST)
                            rhs_const_off = (int)((anode_int_cst*)rhs_off_node)->int_cst;
                    } else {
                        locs_.alloc(rhs_var);
                        rhs_off = locs_.get_offset(rhs_var);
                    }

                    AggregateAddr dst = lhs_is_global
                        ? global_addr(lhs_gname)
                        : stack_addr(lhs_off);
                    AggregateAddr src = rhs_is_global
                        ? global_addr(rhs_gname)
                        : (rhs_is_memref ? pointer_addr(rhs_vbase_ptr, rhs_const_off)
                                         : stack_addr(rhs_off));
                    emit_aggregate_copy(dst, src, lhs_sz);
                } else {
                    bool is_fp = is_float_expr(lhs);
                    // Fallback: if LHS has no type info, check RHS
                    if (!is_fp) is_fp = is_float_expr(rhs);
                    // Override: comparison/logical ops always produce integer
                    int rhs_code = anode_code(rhs);
                    if (rhs_code == LT_EXPR || rhs_code == LE_EXPR || rhs_code == GT_EXPR ||
                        rhs_code == GE_EXPR || rhs_code == EQ_EXPR || rhs_code == NE_EXPR ||
                        rhs_code == TRUTH_AND_EXPR || rhs_code == TRUTH_OR_EXPR ||
                        rhs_code == TRUTH_ANDIF_EXPR || rhs_code == TRUTH_ORIF_EXPR ||
                        rhs_code == TRUTH_NOT_EXPR || rhs_code == TRUTH_XOR_EXPR)
                        is_fp = false;
                    if (!is_fp) {
                        int lhs_sz = get_op_size(lhs);
                        int rhs_sz = get_op_size(rhs);
                        if (lhs_sz > rhs_sz && (rhs_sz == 1 || rhs_sz == 2 || rhs_sz == 4)) {
                            bool rhs_unsigned = (rhs && rhs->type && rhs->type->is_integer()) ?
                                static_cast<const lightc::IntegerType*>(rhs->type)->is_unsigned() : false;
                            int vw = mf_->new_vreg();
                            MInsn ext;
                            ext.op = MOP_MOV_REG;
                            ext.vd = vw;
                            ext.vs[0] = vr;
                            ext.op_size = lhs_sz;
                            ext.src_size = rhs_sz;
                            ext.is_unsigned = rhs_unsigned;
                            mf_->emit(ext);
                            vr = vw;
                        }
                    }
                    MInsn store;
                    // Check if this is a global variable
                    if (g_global_vars.count(lhs)) {
                        store.op = is_fp ? MOP_FSTORE_GLOBAL : MOP_STORE_GLOBAL;
                        store.vs[0] = vr;
                        anode nm = decl_name(lhs);
                        store.label = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                        store.op_size = get_op_size(lhs);
                        if (lhs->type && lhs->type->is_pointer())
                            store.ptr_sz = true;
                    } else {
                        locs_.alloc(lhs);
                        store.op = is_fp ? MOP_FSTORE : MOP_STORE;
                        store.vs[0] = vr;
                        store.fp_offset = locs_.get_offset(lhs);
                        store.op_size = get_op_size(lhs);
                        if (lhs->type && lhs->type->is_pointer())
                            store.ptr_sz = true;
                    }
                    store.is_fp = is_fp;
                    store.is_double = is_fp && is_double_expr(lhs);
                    mf_->emit(store);
                }
            } else if (anode_code(lhs) == MEM_REF) {
                // Store through pointer: *ptr = value
                DirectMemRef direct_lhs;
                bool lhs_is_direct = resolve_direct_mem_ref(lhs, direct_lhs);
                if (lhs_is_direct && !lhs_is_agg) {
                    bool is_fp = is_float_expr(lhs);
                    int lhs_sz = get_op_size(lhs);
                    int rhs_sz = get_op_size(rhs);
                    if (!is_fp && lhs_sz > rhs_sz && (rhs_sz == 1 || rhs_sz == 2 || rhs_sz == 4)) {
                        bool rhs_unsigned = (rhs && rhs->type && rhs->type->is_integer()) ?
                            static_cast<const lightc::IntegerType*>(rhs->type)->is_unsigned() : false;
                        int vw = mf_->new_vreg();
                        MInsn ext;
                        ext.op = MOP_MOV_REG;
                        ext.vd = vw;
                        ext.vs[0] = vr;
                        ext.op_size = lhs_sz;
                        ext.src_size = rhs_sz;
                        ext.is_unsigned = rhs_unsigned;
                        mf_->emit(ext);
                        vr = vw;
                    }
                    emit_direct_mem_ref_store(lhs, direct_lhs, vr);
                    break;
                }

                anode base = ANODE_OPERAND(lhs, 0);
                anode offset_node = ANODE_OPERAND(lhs, 1);
                int vbase = emit_expr(base);
                int offset = 0;
                if (offset_node && anode_code(offset_node) == INTEGER_CST)
                    offset = (int)((anode_int_cst*)offset_node)->int_cst;

                if (lhs_is_agg && lhs_sz > 0) {
                    anode rhs_var = rhs;
                    if (anode_code(rhs) == IR_SSA_NAME)
                        rhs_var = ((anode_ssa_name*)rhs)->var;

                    bool rhs_is_global = (anode_code(rhs_var) == VAR_DECL &&
                                          g_global_vars.count(rhs_var) > 0);
                    bool rhs_is_memref = (anode_code(rhs_var) == MEM_REF ||
                                          anode_code(rhs) == MEM_REF);
                    int rhs_vbase_ptr = -1;
                    int rhs_const_off = 0;
                    int rhs_stack_off = 0;
                    const char *rhs_gname = nullptr;
                    if (rhs_is_global) {
                        anode nm = decl_name(rhs_var);
                        rhs_gname = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                    } else if (rhs_is_memref) {
                        anode rhs_mr = (anode_code(rhs) == MEM_REF) ? rhs : rhs_var;
                        anode rhs_base_node = ANODE_OPERAND(rhs_mr, 0);
                        anode rhs_off_node = ANODE_OPERAND(rhs_mr, 1);
                        rhs_vbase_ptr = emit_expr(rhs_base_node);
                        if (rhs_off_node && anode_code(rhs_off_node) == INTEGER_CST)
                            rhs_const_off = (int)((anode_int_cst*)rhs_off_node)->int_cst;
                    } else {
                        locs_.alloc(rhs_var);
                        rhs_stack_off = locs_.get_offset(rhs_var);
                    }

                    AggregateAddr dst = lhs_is_direct
                        ? aggregate_addr_for_direct_mem_ref(direct_lhs)
                        : pointer_addr(vbase, offset);
                    AggregateAddr src = rhs_is_global
                        ? global_addr(rhs_gname)
                        : (rhs_is_memref ? pointer_addr(rhs_vbase_ptr, rhs_const_off)
                                         : stack_addr(rhs_stack_off));
                    emit_aggregate_copy(dst, src, lhs_sz);
                } else {
                    bool is_fp = is_float_expr(lhs);
                    int lhs_sz = get_op_size(lhs);
                    int rhs_sz = get_op_size(rhs);
                    if (!is_fp && lhs_sz > rhs_sz && (rhs_sz == 1 || rhs_sz == 2 || rhs_sz == 4)) {
                        bool rhs_unsigned = (rhs && rhs->type && rhs->type->is_integer()) ?
                            static_cast<const lightc::IntegerType*>(rhs->type)->is_unsigned() : false;
                        int vw = mf_->new_vreg();
                        MInsn ext;
                        ext.op = MOP_MOV_REG;
                        ext.vd = vw;
                        ext.vs[0] = vr;
                        ext.op_size = lhs_sz;
                        ext.src_size = rhs_sz;
                        ext.is_unsigned = rhs_unsigned;
                        mf_->emit(ext);
                        vr = vw;
                    }

                    int store_base = vbase;
                    if (offset != 0) {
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
                        store_base = vaddr;
                    }

                    MInsn store;
                    store.op = is_fp ? MOP_FSTORE_IND : MOP_STORE_IND;
                    store.vs[0] = store_base;
                    store.vs[1] = vr;
                    store.op_size = get_op_size(lhs);
                    store.is_fp = is_fp;
                    store.is_double = is_fp && is_double_expr(lhs);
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
                    anode op0 = ANODE_OPERAND(cond, 0);
                    anode op1 = ANODE_OPERAND(cond, 1);
                    int va = emit_expr(op0);
                    int vb = emit_expr(op1);
                    bool is_fp = is_float_expr(ANODE_OPERAND(cond, 0));
                    bool uns = get_cmp_unsigned(cond);
                    MInsn cmp;
                    cmp.op = is_fp ? MOP_FCMP : MOP_CMP;
                    cmp.vs[0] = va;
                    cmp.vs[1] = vb;
                    cmp.is_fp = is_fp;
                    cmp.is_double = is_fp && is_double_expr(ANODE_OPERAND(cond, 0));
                    cmp.op_size = get_cmp_op_size(cond);
                    mf_->emit(cmp);
                    MInsn jcc;
                    jcc.op = MOP_JCC;
                    jcc.cc = cond_code_to_cc(cond_code, uns || is_fp);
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
                    cmp.op_size = get_op_size(cond);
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

            const lightc::Type *call_type = stmt ? stmt->type : nullptr;
            if (!call_type && func && func->type && func->type->is_function()) {
                auto *fty = static_cast<const lightc::FunctionType*>(func->type);
                call_type = fty->return_type();
            }

            ABICallPlan call_plan = build_call_plan(args, call_type);
            int sret_offset = 0;
            if (call_plan.uses_sret) {
                static int stmt_sret_tmp_counter = 0;
                char tmp_buf[40];
                snprintf(tmp_buf, sizeof(tmp_buf), "__stmt_sret_buf_%d__", stmt_sret_tmp_counter++);
                anode sentinel = (anode)new anode_identifier(tmp_buf);
                sentinel->type = call_type;
                sret_offset = locs_.alloc(sentinel);
            }

            // Normal call
            CallArgInfo call_args = emit_call_args(args, call_plan, sret_offset);
            // SysV variadic callees read %al as the XMM argument register count.
            // Fixed-prototype callees ignore it, so setting it for every call is safe.
            MInsn set_eax;
            set_eax.op = MOP_SET_EAX;
            set_eax.imm = call_args.sse_reg_count;
            mf_->emit(set_eax);
            MInsn call;
            call.op = MOP_CALL;
            call.label = strdup(fn_name ? fn_name : "");
            mf_->emit(call);
            // Clean up stack if we pushed arguments
            if (call_args.stack_bytes > 0) {
                MInsn adjsp;
                adjsp.op = MOP_ADJSP;
                adjsp.imm = -call_args.stack_bytes;
                mf_->emit(adjsp);
            }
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
        case GOTO_EXPR: {
            // Parser stores target label name as raw char* in operand 0
            const char* target_name = (const char*)ANODE_OPERAND(stmt, 0);
            string key(target_name);
            string asm_label;
            if (label_map.count(key))
                asm_label = label_map[key];
            else {
                asm_label = ".L_user_" + key;
                label_map[key] = asm_label;
            }
            MInsn jmp;
            jmp.op = MOP_JMP;
            jmp.label = strdup(asm_label.c_str());
            mf_->emit(jmp);
            break;
        }
        case RETURN_EXPR: {
            anode retval = ANODE_OPERAND(stmt, 0);

            // Determine return ABI location from function return type
            ArgLoc ret_loc;
            if (abi_ && mf_->func_ret_type)
                ret_loc = abi_->assign_return(mf_->func_ret_type);

            if (retval && ret_loc.kind == ArgLoc::HIDDEN_PTR) {
                // sret: write return value to hidden pointer, return pointer in %rax
                // Reload sret pointer from spill slot (safe across calls)
                int sret_vr = mf_->new_vreg();
                MInsn reload;
                reload.op = MOP_LOAD;
                reload.vd = sret_vr;
                reload.fp_offset = sret_spill_off_;
                reload.ptr_sz = true;
                mf_->emit(reload);

                // Determine source variable (struct value to return)
                anode src_var = retval;
                if (anode_code(retval) == IR_SSA_NAME)
                    src_var = ((anode_ssa_name*)retval)->var;
                int src_sz = retval->type ? retval->type->size() : 8;

                bool src_is_global = (anode_code(src_var) == VAR_DECL &&
                                      g_global_vars.count(src_var) > 0);
                bool src_is_memref = (anode_code(src_var) == MEM_REF ||
                                      anode_code(retval) == MEM_REF);
                int src_off = 0;
                const char *src_gname = nullptr;
                int src_vbase_ptr = -1;
                int src_const_off = 0;
                if (src_is_global) {
                    anode nm = decl_name(src_var);
                    src_gname = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                } else if (src_is_memref) {
                    anode src_mr = (anode_code(retval) == MEM_REF) ? retval : src_var;
                    anode src_base = ANODE_OPERAND(src_mr, 0);
                    anode src_off_node = ANODE_OPERAND(src_mr, 1);
                    src_vbase_ptr = emit_expr(src_base);
                    if (src_off_node && anode_code(src_off_node) == INTEGER_CST)
                        src_const_off = (int)((anode_int_cst*)src_off_node)->int_cst;
                } else {
                    locs_.alloc(src_var);
                    src_off = locs_.get_offset(src_var);
                }

                AggregateAddr src = src_is_global
                    ? global_addr(src_gname)
                    : (src_is_memref ? pointer_addr(src_vbase_ptr, src_const_off)
                                     : stack_addr(src_off));
                emit_aggregate_copy(pointer_addr(sret_vr), src, src_sz);

                // Return sret pointer in %rax (x86-64 ABI: callee returns %rdi in %rax)
                MInsn mov_ret;
                mov_ret.op = MOP_MOV_REG;
                mov_ret.vd = mf_->new_vreg();
                mov_ret.vs[0] = sret_vr;
                mov_ret.abi_reg = ABI_RETURN_GP;
                mov_ret.ptr_sz = true;
                mf_->emit(mov_ret);
            } else if (retval && ret_loc.kind == ArgLoc::REG_MIXED &&
                       mf_->func_ret_type && mf_->func_ret_type->is_aggregate()) {
                AggregateAddr src = aggregate_addr_for_arg(retval);
                int total_sz = mf_->func_ret_type ? mf_->func_ret_type->size() : ret_loc.num_regs * 8;
                for (int i = 0, off = 0; i < ret_loc.num_regs && off < total_sz; i++) {
                    int chunk = total_sz - off;
                    if (chunk > 8) chunk = 8;

                    if (ret_loc.classes[i] == ArgLoc::CLASS_SSE) {
                        emit_sse_aggregate_return_load(src, off,
                                                       ret_loc.reg_is_double[i],
                                                       ret_loc.regs[i],
                                                       sse_aggregate_move_size(ret_loc, i));
                    } else {
                        int vr = mf_->new_vreg();
                        emit_aggregate_load(src, off, chunk, vr);
                        MInsn mov_ret;
                        mov_ret.op = MOP_MOV_REG;
                        mov_ret.vd = mf_->new_vreg();
                        mov_ret.vs[0] = vr;
                        mov_ret.abi_reg = ABI_RETURN_GP;
                        mov_ret.abi_index = return_gp_abi_index(ret_loc.regs[i]);
                        mov_ret.op_size = chunk;
                        mov_ret.ptr_sz = (chunk == 8);
                        mf_->emit(mov_ret);
                    }

                    off += chunk;
                }
            } else if (retval && ret_loc.kind == ArgLoc::REG_GP &&
                       mf_->func_ret_type && mf_->func_ret_type->is_aggregate()) {
                // Small aggregate return: materialize bytes, then move them into %rax/%rdx.
                anode src_var = retval;
                if (anode_code(retval) == IR_SSA_NAME)
                    src_var = ((anode_ssa_name*)retval)->var;

                bool src_is_global = (anode_code(src_var) == VAR_DECL &&
                                      g_global_vars.count(src_var) > 0);
                bool src_is_memref = (anode_code(src_var) == MEM_REF ||
                                      anode_code(retval) == MEM_REF);
                bool src_is_call = (anode_code(retval) == CALL_EXPR);
                int src_off;
                if (src_is_global) {
                    static int ret2_tmp_counter = 0;
                    char tmp_buf[32];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__ret2_tmp_%d__", ret2_tmp_counter++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = retval->type ? retval->type : src_var->type;
                    src_off = locs_.alloc(sentinel);
                    int sz = sentinel->type ? sentinel->type->size() : 16;
                    anode nm = decl_name(src_var);
                    emit_aggregate_copy(stack_addr(src_off),
                                        global_addr(nm ? IDENTIFIER_POINTER(nm) : "unknown"),
                                        sz);
                } else if (src_is_memref) {
                    // Return-via-pointer: e.g. `return (*g_ptr);` where ptr has aggregate pointee.
                    // Load each eightbyte through the pointer into a temp stack slot,
                    // then MOP_RET_STRUCT2 reads from that slot to %rax/%rdx.
                    anode src_mr = (anode_code(retval) == MEM_REF) ? retval : src_var;
                    anode src_base = ANODE_OPERAND(src_mr, 0);
                    anode src_off_node = ANODE_OPERAND(src_mr, 1);
                    int src_const_off = 0;
                    if (src_off_node && anode_code(src_off_node) == INTEGER_CST)
                        src_const_off = (int)((anode_int_cst*)src_off_node)->int_cst;
                    int src_vbase_ptr = emit_expr(src_base);

                    static int ret2_tmp_counter_mr = 0;
                    char tmp_buf[32];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__ret2_mr_tmp_%d__", ret2_tmp_counter_mr++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = retval->type ? retval->type : src_var->type;
                    src_off = locs_.alloc(sentinel);
                    int sz = sentinel->type ? sentinel->type->size() : 16;
                    emit_aggregate_copy(stack_addr(src_off),
                                        pointer_addr(src_vbase_ptr, src_const_off),
                                        sz);
                } else if (src_is_call) {
                    static int ret2_call_tmp_counter = 0;
                    char tmp_buf[32];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__ret2_call_tmp_%d__", ret2_call_tmp_counter++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = mf_->func_ret_type;
                    src_off = locs_.alloc(sentinel);
                    int saved_dest = struct_ret_dest_;
                    struct_ret_dest_ = src_off;
                    emit_expr(retval);
                    struct_ret_dest_ = saved_dest;
                } else {
                    locs_.alloc(src_var);
                    src_off = locs_.get_offset(src_var);
                }

                MInsn ret2;
                ret2.op = MOP_RET_STRUCT2;
                ret2.fp_offset = src_off;
                ret2.op_size = mf_->func_ret_type ? mf_->func_ret_type->size() : 16;
                mf_->emit(ret2);
            } else if (retval && ret_loc.kind == ArgLoc::REG_SSE &&
                       mf_->func_ret_type && mf_->func_ret_type->is_aggregate()) {
                AggregateAddr src = aggregate_addr_for_arg(retval);
                emit_sse_aggregate_return_load(src, 0, ret_loc.is_double, ret_loc.index);
            } else if (retval) {
                // Normal scalar return (integer, pointer, single-register, float)
                int vr = emit_expr(retval);
                // Truncate or extend return value to function return type if needed
                if (mf_->func_ret_type && mf_->func_ret_type->is_integer()) {
                    int ret_sz = mf_->func_ret_type->size();
                    int val_sz = (retval->type) ? retval->type->size() : 4;
                    bool ret_unsigned = mf_->func_ret_type->is_integer() &&
                        static_cast<const lightc::IntegerType*>(mf_->func_ret_type)->is_unsigned();
                    if (ret_sz < val_sz && (ret_sz == 1 || ret_sz == 2)) {
                        int vt = mf_->new_vreg();
                        MInsn trunc;
                        trunc.op = MOP_MOV_REG;
                        trunc.vd = vt;
                        trunc.vs[0] = vr;
                        trunc.op_size = ret_sz;
                        trunc.src_size = val_sz;
                        trunc.is_unsigned = ret_unsigned;
                        mf_->emit(trunc);
                        vr = vt;
                    } else if (ret_sz > val_sz && (val_sz == 1 || val_sz == 2 || val_sz == 4)) {
                        int vt = mf_->new_vreg();
                        MInsn ext;
                        ext.op = MOP_MOV_REG;
                        ext.vd = vt;
                        ext.vs[0] = vr;
                        ext.op_size = ret_sz;
                        ext.src_size = val_sz;
                        bool val_unsigned = (retval->type && retval->type->is_integer()) ?
                            static_cast<const lightc::IntegerType*>(retval->type)->is_unsigned() : false;
                        ext.is_unsigned = val_unsigned;
                        mf_->emit(ext);
                        vr = vt;
                    }
                }
                ArgLoc scalar_ret_loc;
                if (abi_)
                    scalar_ret_loc = abi_->assign_return(retval->type);
                bool ret_fp = (scalar_ret_loc.kind == ArgLoc::REG_SSE);
                MInsn mov_ret;
                mov_ret.op = ret_fp ? MOP_FMOV_REG : MOP_MOV_REG;
                mov_ret.vd = mf_->new_vreg();
                mov_ret.vs[0] = vr;
                if (mf_->func_ret_type && mf_->func_ret_type->is_integer())
                    mov_ret.op_size = mf_->func_ret_type->size();
                else if (mf_->func_ret_type && mf_->func_ret_type->is_pointer())
                    mov_ret.op_size = 8;
                else if (mf_->func_ret_type && mf_->func_ret_type->is_aggregate())
                    mov_ret.op_size = 8;
                if (scalar_ret_loc.kind == ArgLoc::REG_GP) {
                    mov_ret.abi_reg = ABI_RETURN_GP;
                } else if (scalar_ret_loc.kind == ArgLoc::REG_SSE) {
                    mov_ret.abi_reg = ABI_RETURN_SSE;
                    mov_ret.is_fp = true;
                    mov_ret.is_double = scalar_ret_loc.is_double;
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
                    // Unwrap SSA names to get underlying variable
                    anode lhs_var = lhs;
                    if (anode_code(lhs) == IR_SSA_NAME)
                        lhs_var = ((anode_ssa_name*)lhs)->var;
                    bool lhs_is_agg = lhs->type && lhs->type->is_aggregate();
                    int lhs_sz = lhs->type ? lhs->type->size() : 0;
                    int num_eb = (lhs_sz + 7) / 8;
                    int lhs_code = anode_code(lhs_var);
                    int rhs_code = anode_code(rhs);


                    if (lhs_is_agg && lhs_sz > 0 &&
                        (lhs_code == VAR_DECL || lhs_code == PARM_DECL) &&
                        rhs_code == CALL_EXPR) {
                        // Small aggregate from call: set dest so CAPTURE_STRUCT2
                        // stores directly to lhs's stack location.
                        locs_.alloc(lhs);
                        struct_ret_dest_ = locs_.get_offset(lhs);
                        int vr = emit_expr(rhs);
                        struct_ret_dest_ = -1;  // reset
                        (void)vr;  // CAPTURE_STRUCT2 already stored both eightbytes
                    } else {
                        int vr = emit_expr(rhs);
                        if (anode_code(lhs) == VAR_DECL || anode_code(lhs) == PARM_DECL) {
                            locs_.alloc(lhs);
                            bool is_fp = is_float_expr(lhs);
                            MInsn store;
                            store.op = is_fp ? MOP_FSTORE : MOP_STORE;
                            store.vs[0] = vr;
                            store.fp_offset = locs_.get_offset(lhs);
                            store.is_fp = is_fp;
                            store.is_double = is_fp && is_double_expr(lhs);
                            store.op_size = get_op_size(lhs);
                            if (lhs->type && lhs->type->is_pointer())
                                store.ptr_sz = true;
                            mf_->emit(store);
                        }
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
                    anode op0 = ANODE_OPERAND(cond, 0);
                    anode op1 = ANODE_OPERAND(cond, 1);
                    int va = emit_expr(op0);
                    int vb = emit_expr(op1);
                    bool is_fp = is_float_expr(op0);
                    bool uns = get_cmp_unsigned(cond);
                    MInsn cmp;
                    cmp.op = is_fp ? MOP_FCMP : MOP_CMP;
                    cmp.vs[0] = va;
                    cmp.vs[1] = vb;
                    cmp.is_fp = is_fp;
                    cmp.is_double = is_fp && is_double_expr(op0);
                    cmp.op_size = get_cmp_op_size(cond);
                    mf_->emit(cmp);
                    MInsn jcc;
                    jcc.op = MOP_JCC;
                    jcc.cc = cond_code_to_cc(cond_code, uns || is_fp);
                    jcc.label = true_label;
                    jcc.is_fp = is_fp;
                    mf_->emit(jcc);
                } else {
                    // Non-comparison condition: test cond != 0
                    int va = emit_expr(cond);
                    bool is_fp = is_float_expr(cond);
                    MInsn cmp;
                    cmp.op = is_fp ? MOP_FCMP : MOP_CMP;
                    cmp.vs[0] = va;
                    if (is_fp) {
                        int zero = mf_->new_vreg();
                        MInsn zf;
                        zf.op = MOP_MOV_IMM;
                        zf.vd = zero;
                        zf.imm = 0;
                        zf.is_fp = true;
                        zf.is_double = is_double_expr(cond);
                        mf_->emit(zf);
                        cmp.vs[1] = zero;
                    } else {
                        int zero = mf_->new_vreg();
                        MInsn zf;
                        zf.op = MOP_MOV_IMM;
                        zf.vd = zero;
                        zf.imm = 0;
                        mf_->emit(zf);
                        cmp.vs[1] = zero;
                    }
                    cmp.is_fp = is_fp;
                    cmp.is_double = is_fp && is_double_expr(cond);
                    mf_->emit(cmp);
                    MInsn jcc;
                    jcc.op = MOP_JCC;
                    jcc.cc = CC_NE;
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
    // Emit VA_ARG_EXPR: __builtin_va_arg(ap, type)
    // ap is a pointer to va_list struct (after array decay)
    // The target type is in expr->type
    int emit_va_arg(anode expr) {
        anode ap_expr = ANODE_OPERAND(expr, 0);
        const lightc::Type *target_type = expr->type;
        if (!ap_expr || !target_type) return -1;

        // ap is a va_list array — get its address (LEA), not its value
        anode ap_var = ap_expr;
        while (ap_var && (anode_code(ap_var) == CONVERT_EXPR || anode_code(ap_var) == NOP_EXPR))
            ap_var = ANODE_OPERAND(ap_var, 0);

        int ap_vr;
        if (ap_var && (anode_code(ap_var) == VAR_DECL || anode_code(ap_var) == PARM_DECL)) {
            ap_vr = mf_->new_vreg();
            locs_.alloc(ap_var);
            MInsn lea;
            lea.op = MOP_LEA;
            lea.vd = ap_vr;
            lea.fp_offset = locs_.get_offset(ap_var);
            lea.ptr_sz = true;
            mf_->emit(lea);
        } else {
            ap_vr = emit_expr(ap_expr);
        }

        int result_sz = target_type->size();
        bool is_fp_type = target_type->is_float();
        bool is_unsigned = target_type->is_unsigned_integer();

        // Allocate a shared stack slot for the result (phi workaround)
        static int va_result_counter = 0;
        char res_buf[32];
        snprintf(res_buf, sizeof(res_buf), "__va_result_%d__", va_result_counter++);
        anode res_sentinel = (anode)new anode_identifier(strdup(res_buf));
        res_sentinel->type = target_type;
        int result_slot = locs_.alloc(res_sentinel);

        // Labels
        static int va_arg_counter = 0;
        int id = va_arg_counter++;
        char label_reg[32], label_stack[32], label_done[32];
        snprintf(label_reg, sizeof(label_reg), ".L_va_arg_reg_%d", id);
        snprintf(label_stack, sizeof(label_stack), ".L_va_arg_stack_%d", id);
        snprintf(label_done, sizeof(label_done), ".L_va_arg_done_%d", id);

        // Load the appropriate offset (gp_offset or fp_offset)
        int off_vr = mf_->new_vreg();
        MInsn load_off;
        load_off.op = MOP_LOAD_IND;
        load_off.vd = off_vr;
        load_off.vs[0] = ap_vr;
        load_off.imm = is_fp_type ? 4 : 0;  // fp_offset at +4, gp_offset at +0
        load_off.op_size = 4;
        load_off.is_unsigned = true;
        mf_->emit(load_off);

        // Compare with threshold
        int threshold = is_fp_type ? 128 : 48;  // 8*16 or 6*8
        int thresh_vr = mf_->new_vreg();
        MInsn mov_thresh;
        mov_thresh.op = MOP_MOV_IMM;
        mov_thresh.vd = thresh_vr;
        mov_thresh.imm = threshold;
        mf_->emit(mov_thresh);

        MInsn cmp;
        cmp.op = MOP_CMP;
        cmp.vs[0] = off_vr;
        cmp.vs[1] = thresh_vr;
        cmp.op_size = 4;
        mf_->emit(cmp);

        MInsn jcc;
        jcc.op = MOP_JCC;
        jcc.cc = CC_LT;
        jcc.label = strdup(label_reg);
        mf_->emit(jcc);

        // Fall through to stack path
        MInsn jmp_stack;
        jmp_stack.op = MOP_JMP;
        jmp_stack.label = strdup(label_stack);
        mf_->emit(jmp_stack);

        // ── Register path ──
        MInsn lbl_reg;
        lbl_reg.op = MOP_LABEL;
        lbl_reg.label = strdup(label_reg);
        mf_->emit(lbl_reg);

        // Load reg_save_area from va_list+16
        int rsa_vr = mf_->new_vreg();
        MInsn load_rsa;
        load_rsa.op = MOP_LOAD_IND;
        load_rsa.vd = rsa_vr;
        load_rsa.vs[0] = ap_vr;
        load_rsa.imm = 16;
        load_rsa.ptr_sz = true;
        mf_->emit(load_rsa);

        // addr = reg_save_area + offset
        int addr_vr = mf_->new_vreg();
        MInsn add_addr;
        add_addr.op = MOP_ADD;
        add_addr.vd = addr_vr;
        add_addr.vs[0] = rsa_vr;
        add_addr.vs[1] = off_vr;
        add_addr.ptr_sz = true;
        mf_->emit(add_addr);

        // Load value from addr
        int val_vr = mf_->new_vreg();
        if (is_fp_type) {
            MInsn load_val;
            load_val.op = MOP_FLOAD_IND;
            load_val.vd = val_vr;
            load_val.vs[0] = addr_vr;
            load_val.is_fp = true;
            load_val.is_double = (result_sz == 8);
            mf_->emit(load_val);
        } else {
            MInsn load_val;
            load_val.op = MOP_LOAD_IND;
            load_val.vd = val_vr;
            load_val.vs[0] = addr_vr;
            load_val.op_size = result_sz;
            load_val.is_unsigned = is_unsigned;
            if (target_type->is_pointer()) load_val.ptr_sz = true;
            mf_->emit(load_val);
        }

        // Store result to shared slot
        if (is_fp_type) {
            MInsn store_res;
            store_res.op = MOP_FSTORE;
            store_res.vs[0] = val_vr;
            store_res.fp_offset = result_slot;
            store_res.is_fp = true;
            store_res.is_double = (result_sz == 8);
            mf_->emit(store_res);
        } else {
            MInsn store_res;
            store_res.op = MOP_STORE;
            store_res.vs[0] = val_vr;
            store_res.fp_offset = result_slot;
            store_res.op_size = result_sz;
            if (target_type->is_pointer()) store_res.ptr_sz = true;
            mf_->emit(store_res);
        }

        // Advance offset by step (8 for GP, 16 for FP)
        int step = is_fp_type ? 16 : 8;
        int new_off = mf_->new_vreg();
        MInsn add_off;
        add_off.op = MOP_ADD;
        add_off.vd = new_off;
        add_off.vs[0] = off_vr;
        add_off.imm = step;
        add_off.op_size = 4;
        mf_->emit(add_off);

        // Store updated offset back
        MInsn store_off;
        store_off.op = MOP_STORE_IND;
        store_off.vs[0] = ap_vr;
        store_off.vs[1] = new_off;
        store_off.imm = is_fp_type ? 4 : 0;
        store_off.op_size = 4;
        mf_->emit(store_off);

        MInsn jmp_done1;
        jmp_done1.op = MOP_JMP;
        jmp_done1.label = strdup(label_done);
        mf_->emit(jmp_done1);

        // ── Stack path ──
        MInsn lbl_stack;
        lbl_stack.op = MOP_LABEL;
        lbl_stack.label = strdup(label_stack);
        mf_->emit(lbl_stack);

        // Load overflow_arg_area from va_list+8
        int overflow_vr = mf_->new_vreg();
        MInsn load_overflow;
        load_overflow.op = MOP_LOAD_IND;
        load_overflow.vd = overflow_vr;
        load_overflow.vs[0] = ap_vr;
        load_overflow.imm = 8;
        load_overflow.ptr_sz = true;
        mf_->emit(load_overflow);

        // Load value from overflow area
        int val2_vr = mf_->new_vreg();
        if (is_fp_type) {
            MInsn load_val2;
            load_val2.op = MOP_FLOAD_IND;
            load_val2.vd = val2_vr;
            load_val2.vs[0] = overflow_vr;
            load_val2.is_fp = true;
            load_val2.is_double = (result_sz == 8);
            mf_->emit(load_val2);
        } else {
            MInsn load_val2;
            load_val2.op = MOP_LOAD_IND;
            load_val2.vd = val2_vr;
            load_val2.vs[0] = overflow_vr;
            load_val2.op_size = result_sz;
            load_val2.is_unsigned = is_unsigned;
            if (target_type->is_pointer()) load_val2.ptr_sz = true;
            mf_->emit(load_val2);
        }

        // Store result to shared slot
        if (is_fp_type) {
            MInsn store_res2;
            store_res2.op = MOP_FSTORE;
            store_res2.vs[0] = val2_vr;
            store_res2.fp_offset = result_slot;
            store_res2.is_fp = true;
            store_res2.is_double = (result_sz == 8);
            mf_->emit(store_res2);
        } else {
            MInsn store_res2;
            store_res2.op = MOP_STORE;
            store_res2.vs[0] = val2_vr;
            store_res2.fp_offset = result_slot;
            store_res2.op_size = result_sz;
            if (target_type->is_pointer()) store_res2.ptr_sz = true;
            mf_->emit(store_res2);
        }

        // Advance overflow_arg_area by align_up(result_sz, 8)
        int advance = (result_sz + 7) & ~7;
        int new_overflow = mf_->new_vreg();
        MInsn add_overflow;
        add_overflow.op = MOP_ADD;
        add_overflow.vd = new_overflow;
        add_overflow.vs[0] = overflow_vr;
        add_overflow.imm = advance;
        add_overflow.ptr_sz = true;
        mf_->emit(add_overflow);

        MInsn store_overflow;
        store_overflow.op = MOP_STORE_IND;
        store_overflow.vs[0] = ap_vr;
        store_overflow.vs[1] = new_overflow;
        store_overflow.imm = 8;
        store_overflow.ptr_sz = true;
        mf_->emit(store_overflow);

        // ── Done: load result from shared slot ──
        MInsn lbl_done;
        lbl_done.op = MOP_LABEL;
        lbl_done.label = strdup(label_done);
        mf_->emit(lbl_done);

        int result_vr = mf_->new_vreg();
        if (is_fp_type) {
            MInsn load_final;
            load_final.op = MOP_FLOAD;
            load_final.vd = result_vr;
            load_final.fp_offset = result_slot;
            load_final.is_fp = true;
            load_final.is_double = (result_sz == 8);
            mf_->emit(load_final);
        } else {
            MInsn load_final;
            load_final.op = MOP_LOAD;
            load_final.vd = result_vr;
            load_final.fp_offset = result_slot;
            load_final.op_size = result_sz;
            load_final.is_unsigned = is_unsigned;
            if (target_type->is_pointer()) load_final.ptr_sz = true;
            mf_->emit(load_final);
        }

        return result_vr;
    }

    int emit_expr(anode expr) {
        if (!expr) return -1;

        // Handle COMPOUND_EXPR (comma operator): evaluate left for side effects, return right
        if (anode_code(expr) == COMPOUND_EXPR) {
            anode left = ANODE_OPERAND(expr, 0);
            anode right = ANODE_OPERAND(expr, 1);
            if (left) emit_expr(left);
            return emit_expr(right);
        }

        // VA_ARG_EXPR: __builtin_va_arg(ap, type) — needs control flow
        if (anode_code(expr) == VA_ARG_EXPR) {
            return emit_va_arg(expr);
        }

        // Build DAG and try BURG match
        BurgNode* dag = matcher_.build_dag(expr);
        if (dag) {
            matcher_.match(dag);
            return emit_from_dag(dag);
        }
        // Fallback: direct emission (should be eliminated eventually)
        return emit_direct(expr);
    }

    bool match_scaled_mult(anode expr, anode *index, int *scale) {
        if (!expr || anode_code(expr) != MULT_EXPR)
            return false;
        anode lhs = ANODE_OPERAND(expr, 0);
        anode rhs = ANODE_OPERAND(expr, 1);
        anode idx = nullptr;
        anode sc_node = nullptr;
        if (rhs && anode_code(rhs) == INTEGER_CST) {
            idx = lhs;
            sc_node = rhs;
        } else if (lhs && anode_code(lhs) == INTEGER_CST) {
            idx = rhs;
            sc_node = lhs;
        } else {
            return false;
        }
        long sc = (long)((anode_int_cst*)sc_node)->int_cst;
        if (sc != 1 && sc != 2 && sc != 4 && sc != 8)
            return false;
        *index = idx;
        *scale = (int)sc;
        return true;
    }

    int widen_scaled_index(anode index, int vreg) {
        if (vreg < 0)
            return vreg;
        int idx_sz = get_op_size(index);
        if (idx_sz <= 0)
            idx_sz = 4;
        if (idx_sz >= 8)
            return vreg;
        int vd = mf_->new_vreg();
        MInsn ext;
        ext.op = MOP_MOV_REG;
        ext.vd = vd;
        ext.vs[0] = vreg;
        ext.op_size = 8;
        ext.src_size = idx_sz;
        ext.is_unsigned = is_type_unsigned(index);
        mf_->emit(ext);
        return vd;
    }

    int emit_scaled_pointer_plus(anode expr) {
        if (!expr || anode_code(expr) != PLUS_EXPR)
            return -1;
        anode lhs = ANODE_OPERAND(expr, 0);
        anode rhs = ANODE_OPERAND(expr, 1);
        anode base = nullptr;
        anode index = nullptr;
        int scale = 1;

        auto is_pointer_expr = [&](anode e) -> bool {
            const lightc::Type *ty = value_type(e);
            return ty && ty->is_pointer();
        };

        if (is_pointer_expr(lhs) && match_scaled_mult(rhs, &index, &scale)) {
            base = lhs;
        } else if (is_pointer_expr(rhs) && match_scaled_mult(lhs, &index, &scale)) {
            base = rhs;
        } else {
            return -1;
        }

        int vbase = emit_expr(base);
        int vidx = emit_expr(index);
        vidx = widen_scaled_index(index, vidx);
        int vd = mf_->new_vreg();
        MInsn insn;
        insn.op = MOP_ADD_SCALED;
        insn.vd = vd;
        insn.vs[0] = vbase;
        insn.vs[1] = vidx;
        insn.scale = scale;
        insn.ptr_sz = true;
        insn.op_size = 8;
        mf_->emit(insn);
        return vd;
    }

    int emit_from_dag(BurgNode* node) {
        if (!node) return -1;

        int code = node->op;

        if (code == ADDR_EXPR || code == PLUS_EXPR || code == MINUS_EXPR) {
            int fixed = emit_fixed_address(node->ir_node);
            if (fixed >= 0)
                return fixed;
        }

        if (code == PLUS_EXPR) {
            int scaled = emit_scaled_pointer_plus(node->ir_node);
            if (scaled >= 0)
                return scaled;
        }

        if (code == ADDR_EXPR) {
            anode operand = node->ir_node ? ANODE_OPERAND(node->ir_node, 0) : nullptr;
            if (operand && (anode_code(operand) == VAR_DECL || anode_code(operand) == PARM_DECL)) {
                int vd = mf_->new_vreg();
                MInsn insn;
                if (g_global_vars.count(operand)) {
                    insn.op = MOP_LEA_LABEL;
                    anode nm = decl_name(operand);
                    insn.label = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                } else {
                    locs_.alloc(operand);
                    insn.op = MOP_LEA;
                    insn.fp_offset = locs_.get_offset(operand);
                }
                insn.vd = vd;
                insn.ptr_sz = true;
                mf_->emit(insn);
                return vd;
            }
        }

        if (code == MEM_REF) {
            DirectMemRef direct;
            if (resolve_direct_mem_ref(node->ir_node, direct))
                return emit_direct_mem_ref_load(node->ir_node, direct);
        }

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

        // Widen operands for binary ops when child size < operation size
        if (code == PLUS_EXPR || code == MINUS_EXPR || code == MULT_EXPR ||
            code == TRUNC_DIV_EXPR || code == TRUNC_MOD_EXPR ||
            code == BIT_AND_EXPR || code == BIT_IOR_EXPR || code == BIT_XOR_EXPR ||
            code == LSHIFT_EXPR || code == RSHIFT_EXPR) {
            int op_sz = get_binop_size(node->ir_node);
            if (op_sz == 8) {
                auto widen = [&](int vreg, BurgNode* kid) -> int {
                    if (!kid || vreg < 0) return vreg;
                    int kid_sz = get_op_size(kid->ir_node);
                    if (kid_sz > 0 && kid_sz < 8) {
                        bool uns = is_type_unsigned(kid->ir_node);
                        int vd = mf_->new_vreg();
                        MInsn ext;
                        ext.op = MOP_MOV_REG;
                        ext.vd = vd;
                        ext.vs[0] = vreg;
                        ext.op_size = 8;
                        ext.src_size = kid_sz;
                        ext.is_unsigned = uns;
                        mf_->emit(ext);
                        return vd;
                    }
                    return vreg;
                };
                vleft = widen(vleft, node->kids[0]);
                vright = widen(vright, node->kids[1]);
            }
        }

        // Emit this node as MInsn
        switch (code) {
        case INTEGER_CST: {
            int64_t val = (int64_t)((anode_int_cst*)node->ir_node)->int_cst;
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_MOV_IMM;
            insn.vd = vd;
            insn.imm = val;
            insn.op_size = get_op_size(node->ir_node);
            if (insn.op_size < 8 && (val > INT32_MAX || val < INT32_MIN))
                insn.op_size = 8;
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
                insn.op = is_fp ? MOP_FLOAD_GLOBAL : MOP_LOAD_GLOBAL;
                insn.vd = vd;
                anode nm = decl_name(node->ir_node);
                insn.label = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                insn.op_size = get_op_size(node->ir_node);
                insn.is_unsigned = is_type_unsigned(node->ir_node);
                if (node->ir_node->type && node->ir_node->type->is_pointer())
                    insn.ptr_sz = true;
            } else {
                locs_.alloc(node->ir_node);
                insn.op = is_fp ? MOP_FLOAD : MOP_LOAD;
                insn.vd = vd;
                insn.fp_offset = locs_.get_offset(node->ir_node);
                insn.op_size = get_op_size(node->ir_node);
                insn.is_unsigned = is_type_unsigned(node->ir_node);
                if (node->ir_node->type && node->ir_node->type->is_pointer())
                    insn.ptr_sz = true;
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
            if (!is_fp && has_pointer_operand(node->ir_node)) {
                insn.op_size = 8;
                insn.ptr_sz = true;
            }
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
            if (!is_fp && has_pointer_operand(node->ir_node)) {
                insn.op_size = 8;
                insn.ptr_sz = true;
            }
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
            insn.is_unsigned = get_binop_unsigned(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case TRUNC_MOD_EXPR: {
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_MOD;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            insn.op_size = get_op_size(node->ir_node);
            insn.is_unsigned = get_binop_unsigned(node->ir_node);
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
            insn.op_size = get_binop_size(node->ir_node);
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
            insn.op_size = get_binop_size(node->ir_node);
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
            insn.op_size = get_binop_size(node->ir_node);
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
            bool uns = is_type_unsigned(ANODE_OPERAND(node->ir_node, 0));
            insn.op = uns ? MOP_SHR : MOP_SAR;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.vs[1] = vright;
            insn.op_size = get_op_size(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case BIT_NOT_EXPR: {
            // vleft already set from children emission above
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_NOT;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.op_size = get_promoted_op_size(ANODE_OPERAND(node->ir_node, 0));
            if (insn.op_size == 0)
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
            bool uns = get_cmp_unsigned(node->ir_node);
            // Debug: check kid types
            {
                anode op0 = ANODE_OPERAND(node->ir_node, 0);
                anode op1 = ANODE_OPERAND(node->ir_node, 1);
                int sz0 = op0 && op0->type ? op0->type->size() : -1;
                int sz1 = op1 && op1->type ? op1->type->size() : -1;
                int cmp_sz = get_cmp_op_size(node->ir_node);
                (void)sz0; (void)sz1; (void)cmp_sz;
            }
            // Widen narrow integer operands up to cmp_op_size before the compare.
            // Without this, e.g. an int32 -1 (loaded with movl which zero-extends to
            // 64-bit) compared against a long constant with cmpq sees 0xFFFFFFFF as
            // a positive 4294967295 rather than -1.
            if (!is_fp) {
                int cmp_sz = get_cmp_op_size(node->ir_node);
                anode op0 = ANODE_OPERAND(node->ir_node, 0);
                anode op1 = ANODE_OPERAND(node->ir_node, 1);
                int sz0 = get_op_size(op0);
                int sz1 = get_op_size(op1);
                if (vleft >= 0 && sz0 > 0 && cmp_sz > sz0 && (sz0 == 1 || sz0 == 2 || sz0 == 4)) {
                    bool op0_unsigned = (op0 && op0->type && op0->type->is_integer()) ?
                        static_cast<const lightc::IntegerType*>(op0->type)->is_unsigned() : false;
                    int vw = mf_->new_vreg();
                    MInsn ext;
                    ext.op = MOP_MOV_REG;
                    ext.vd = vw;
                    ext.vs[0] = vleft;
                    ext.op_size = cmp_sz;
                    ext.src_size = sz0;
                    ext.is_unsigned = op0_unsigned;
                    mf_->emit(ext);
                    vleft = vw;
                }
                if (vright >= 0 && sz1 > 0 && cmp_sz > sz1 && (sz1 == 1 || sz1 == 2 || sz1 == 4)) {
                    bool op1_unsigned = (op1 && op1->type && op1->type->is_integer()) ?
                        static_cast<const lightc::IntegerType*>(op1->type)->is_unsigned() : false;
                    int vw = mf_->new_vreg();
                    MInsn ext;
                    ext.op = MOP_MOV_REG;
                    ext.vd = vw;
                    ext.vs[0] = vright;
                    ext.op_size = cmp_sz;
                    ext.src_size = sz1;
                    ext.is_unsigned = op1_unsigned;
                    mf_->emit(ext);
                    vright = vw;
                }
            }
            MInsn cmp;
            cmp.op = is_fp ? MOP_FCMP : MOP_CMP;
            cmp.vs[0] = vleft;
            cmp.vs[1] = vright;
            cmp.is_fp = is_fp;
            cmp.is_double = is_fp && is_double_expr(node->ir_node);
            cmp.op_size = get_cmp_op_size(node->ir_node);
            mf_->emit(cmp);
            // Materialize comparison result into a vreg
            int vd = mf_->new_vreg();
            MInsn setcc;
            setcc.op = MOP_SETCC;
            setcc.vd = vd;
            setcc.cc = cond_code_to_cc(code, uns || is_fp);
            setcc.is_fp = false;
            mf_->emit(setcc);
            return vd;
        }
        case TRUTH_NOT_EXPR: {
            // !expr: compare with 0, setcc EQ
            // vleft already set from children emission above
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
            cmp.op_size = node->kids[0] ? get_op_size(node->kids[0]->ir_node) : 0;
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
            // vleft and vright already set from children emission above
            // Compare left with 0
            MInsn cmp_l;
            cmp_l.op = MOP_CMP;
            cmp_l.vs[0] = vleft;
            cmp_l.vs[1] = emit_zero_vreg();
            cmp_l.op_size = node->kids[0] ? get_op_size(node->kids[0]->ir_node) : 0;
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
            cmp_r.op_size = node->kids[1] ? get_op_size(node->kids[1]->ir_node) : 0;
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
            // vleft and vright already set from children emission above
            MInsn cmp_l;
            cmp_l.op = MOP_CMP;
            cmp_l.vs[0] = vleft;
            cmp_l.vs[1] = emit_zero_vreg();
            cmp_l.op_size = node->kids[0] ? get_op_size(node->kids[0]->ir_node) : 0;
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
            cmp_r.op_size = node->kids[1] ? get_op_size(node->kids[1]->ir_node) : 0;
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
            // vleft already set from children emission above
            bool is_fp = is_float_expr(node->ir_node);
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = is_fp ? MOP_FNEG : MOP_NEG;
            insn.vd = vd;
            insn.vs[0] = vleft;
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(node->ir_node);
            insn.op_size = get_op_size(node->ir_node);
            mf_->emit(insn);
            return vd;
        }
        case CONVERT_EXPR:
        case NOP_EXPR:
        case NON_LVALUE_EXPR: {
            // vleft already set from children emission above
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
                if (!src_fp && !dst_fp && node->ir_node && node->ir_node->type) {
                    int dst_sz = node->ir_node->type->size();
                    int src_sz = 4;
                    anode src_n = node->kids[0] ? node->kids[0]->ir_node : nullptr;
                    if (src_n && src_n->type)
                        src_sz = src_n->type->size();
                    if (dst_sz != src_sz && (dst_sz == 1 || dst_sz == 2 || dst_sz == 4 || dst_sz == 8)) {
                        int vd = mf_->new_vreg();
                        MInsn insn;
                        insn.op = MOP_MOV_REG;
                        insn.vd = vd;
                        insn.vs[0] = vleft;
                        insn.op_size = dst_sz;
                        insn.src_size = src_sz;
                        if (dst_sz < src_sz)
                            insn.is_unsigned = is_type_unsigned(node->ir_node);
                        else
                            insn.is_unsigned = (src_n && src_n->type) ? is_type_unsigned(src_n) : is_type_unsigned(node->ir_node);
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
            int fixed = emit_fixed_address(node->ir_node);
            if (fixed >= 0)
                return fixed;
            // Fallback: child already emitted, return vleft
            return vleft >= 0 ? vleft : mf_->new_vreg();
        }
        case MEM_REF: {
            // MEM_REF[base, offset] — indirect load
            // vleft already set from children emission above
            int offset = 0;
            if (node->ir_node) {
                anode off_node = ANODE_OPERAND(node->ir_node, 1);
                if (off_node && anode_code(off_node) == INTEGER_CST)
                    offset = (int)((anode_int_cst*)off_node)->int_cst;
            }
            if (offset == 0) {
                int vd = mf_->new_vreg();
                MInsn insn;
                bool is_fp = is_float_expr(node->ir_node);
                insn.op = is_fp ? MOP_FLOAD_IND : MOP_LOAD_IND;
                insn.vd = vd;
                insn.vs[0] = vleft;
                if (node->ir_node && node->ir_node->type) {
                    insn.op_size = node->ir_node->type->size();
                    insn.is_unsigned = is_type_unsigned(node->ir_node);
                    if (node->ir_node->type->is_pointer())
                        insn.ptr_sz = true;
                }
                insn.is_fp = is_fp;
                insn.is_double = is_fp && is_double_expr(node->ir_node);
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
                bool is_fp = is_float_expr(node->ir_node);
                load.op = is_fp ? MOP_FLOAD_IND : MOP_LOAD_IND;
                load.vd = vd;
                load.vs[0] = vaddr;
                if (node->ir_node && node->ir_node->type) {
                    load.op_size = node->ir_node->type->size();
                    load.is_unsigned = is_type_unsigned(node->ir_node);
                    if (node->ir_node->type->is_pointer())
                        load.ptr_sz = true;
                }
                load.is_fp = is_fp;
                load.is_double = is_fp && is_double_expr(node->ir_node);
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
            if (builtin_result == -2) return mf_->new_vreg(); // no-return builtin
            if (builtin_result >= 0) return builtin_result;
            // Determine return type from CALL_EXPR type or from function declaration
            const lightc::Type *call_type = node->ir_node ? node->ir_node->type : nullptr;
            if (!call_type && func && func->type && func->type->is_function()) {
                auto *fty = static_cast<const lightc::FunctionType*>(func->type);
                call_type = fty->return_type();
            }
            ABICallPlan call_plan = build_call_plan(args, call_type);
            ArgLoc ret_loc = call_plan.return_location;
            bool is_sret_call = call_plan.uses_sret;
            int sret_offset = 0;

            if (is_sret_call) {
                if (struct_ret_dest_ != -1) {
                    sret_offset = struct_ret_dest_;
                } else {
                    static int sret_tmp_counter = 0;
                    char tmp_buf[32];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__sret_buf_%d__", sret_tmp_counter++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = call_type;
                    sret_offset = locs_.alloc(sentinel);
                }
            }

            // Normal call
            CallArgInfo call_args = emit_call_args(args, call_plan, sret_offset);
            MInsn set_eax;
            set_eax.op = MOP_SET_EAX;
            set_eax.imm = call_args.sse_reg_count;
            mf_->emit(set_eax);
            MInsn call;
            call.op = MOP_CALL;
            call.label = strdup(fn_name ? fn_name : "");
            mf_->emit(call);
            // Clean up stack if we pushed arguments
            if (call_args.stack_bytes > 0) {
                MInsn adjsp;
                adjsp.op = MOP_ADJSP;
                adjsp.imm = -call_args.stack_bytes;
                mf_->emit(adjsp);
            }

            // Capture return value
            if (is_sret_call) {
                // sret: result is already written to sret_offset, return a placeholder
                // The sret pointer was in %rax after call — we don't need it
                // The struct data is at sret_offset on our stack
                // Caller should use sret_offset directly for subsequent loads
                // For now, return a vreg that loads from sret_offset
                int vd = mf_->new_vreg();
                MInsn load;
                load.op = MOP_LOAD;
                load.vd = vd;
                load.fp_offset = sret_offset;
                load.ptr_sz = true;
                mf_->emit(load);
                return vd;
            } else if (ret_loc.kind == ArgLoc::REG_MIXED &&
                       call_type && call_type->is_aggregate()) {
                int dest_off = struct_ret_dest_;

                if (dest_off == -1) {
                    static int cap_mixed_tmp_counter = 0;
                    char tmp_buf[32];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__cap_mixed_buf_%d__",
                             cap_mixed_tmp_counter++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = call_type;
                    dest_off = locs_.alloc(sentinel);
                }

                capture_mixed_aggregate_return(dest_off, ret_loc,
                                               call_type ? call_type->size() : ret_loc.num_regs * 8);

                int vd = mf_->new_vreg();
                MInsn load;
                load.op = MOP_LOAD;
                load.vd = vd;
                load.fp_offset = dest_off;
                load.ptr_sz = true;
                mf_->emit(load);
                return vd;
            } else if (ret_loc.kind == ArgLoc::REG_SSE &&
                       call_type && call_type->is_aggregate()) {
                int dest_off = struct_ret_dest_;

                if (dest_off == -1) {
                    static int cap_sse_tmp_counter = 0;
                    char tmp_buf[32];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__cap_sse_buf_%d__",
                             cap_sse_tmp_counter++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = call_type;
                    dest_off = locs_.alloc(sentinel);
                }

                capture_sse_aggregate_return(dest_off, ret_loc.is_double, ret_loc.index);

                int vd = mf_->new_vreg();
                MInsn load;
                load.op = MOP_LOAD;
                load.vd = vd;
                load.fp_offset = dest_off;
                load.ptr_sz = true;
                mf_->emit(load);
                return vd;
            } else if (ret_loc.kind == ArgLoc::REG_GP &&
                       call_type && call_type->is_aggregate()) {
                // Small aggregate return: capture %rax/%rdx bytes into a stack object.
                int dest_off = struct_ret_dest_;

                if (dest_off == -1) {
                    static int cap_tmp_counter = 0;
                    char tmp_buf[32];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__cap_buf_%d__", cap_tmp_counter++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = call_type;
                    dest_off = locs_.alloc(sentinel);
                }

                MInsn cap;
                cap.op = MOP_CAPTURE_STRUCT2;
                cap.fp_offset = dest_off;
                cap.op_size = call_type ? call_type->size() : 16;

                mf_->emit(cap);

                int vd = mf_->new_vreg();
                MInsn load;
                load.op = MOP_LOAD;
                load.vd = vd;
                load.fp_offset = dest_off;
                load.ptr_sz = true;
                mf_->emit(load);
                return vd;
            } else {
                // Normal scalar return
                bool ret_fp = (ret_loc.kind == ArgLoc::REG_SSE);
                int vd = mf_->new_vreg();
                MInsn mov_ret;
                mov_ret.op = ret_fp ? MOP_FMOV_REG : MOP_MOV_REG;
                mov_ret.vd = vd;
                mov_ret.vs[0] = -1;
                if (call_type && call_type->is_integer())
                    mov_ret.op_size = call_type->size();
                else if (call_type && call_type->is_pointer())
                    mov_ret.op_size = 8;
                else if (call_type && call_type->is_aggregate())
                    mov_ret.op_size = 8;
                else if (!call_type)
                    mov_ret.op_size = 8;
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
        }        default:
            return mf_->new_vreg();
        }
    }

    int emit_direct(anode expr) {
        if (!expr) return -1;
        int code = anode_code(expr);

        switch (code) {
        case INTEGER_CST: {
            int64_t val = (int64_t)((anode_int_cst*)expr)->int_cst;
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_MOV_IMM;
            insn.vd = vd;
            insn.imm = val;
            insn.op_size = get_op_size(expr);
            if (insn.op_size < 8 && (val > INT32_MAX || val < INT32_MIN))
                insn.op_size = 8;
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
                insn.op = is_fp ? MOP_FLOAD_GLOBAL : MOP_LOAD_GLOBAL;
                insn.vd = vd;
                anode nm = decl_name(expr);
                insn.label = nm ? IDENTIFIER_POINTER(nm) : "unknown";
                insn.op_size = get_op_size(expr);
                insn.is_unsigned = is_type_unsigned(expr);
                if (expr->type && expr->type->is_pointer())
                    insn.ptr_sz = true;
            } else {
                locs_.alloc(expr);
                insn.op = is_fp ? MOP_FLOAD : MOP_LOAD;
                insn.vd = vd;
                insn.fp_offset = locs_.get_offset(expr);
                insn.op_size = get_op_size(expr);
                insn.is_unsigned = is_type_unsigned(expr);
                if (expr->type && expr->type->is_pointer())
                    insn.ptr_sz = true;
            }
            insn.is_fp = is_fp;
            insn.is_double = is_fp && is_double_expr(expr);
            mf_->emit(insn);
            return vd;
        }
        case PLUS_EXPR: {
            int fixed = emit_fixed_address(expr);
            if (fixed >= 0)
                return fixed;

            int scaled = emit_scaled_pointer_plus(expr);
            if (scaled >= 0)
                return scaled;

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
            if (!is_fp && has_pointer_operand(expr)) {
                insn.op_size = 8;
                insn.ptr_sz = true;
            }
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
            if (!is_fp && has_pointer_operand(expr)) {
                insn.op_size = 8;
                insn.ptr_sz = true;
            }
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
            insn.is_unsigned = get_binop_unsigned(expr);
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
            cmp.op_size = get_op_size(ANODE_OPERAND(expr, 0));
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
            MInsn cmp_l; cmp_l.op = MOP_CMP; cmp_l.vs[0] = va; cmp_l.vs[1] = emit_zero_vreg(); cmp_l.op_size = get_op_size(ANODE_OPERAND(expr, 0)); mf_->emit(cmp_l);
            int vl = mf_->new_vreg();
            MInsn s_l; s_l.op = MOP_SETCC; s_l.vd = vl; s_l.cc = CC_NE; mf_->emit(s_l);
            MInsn cmp_r; cmp_r.op = MOP_CMP; cmp_r.vs[0] = vb; cmp_r.vs[1] = emit_zero_vreg(); cmp_r.op_size = get_op_size(ANODE_OPERAND(expr, 1)); mf_->emit(cmp_r);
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
            MInsn cmp_l; cmp_l.op = MOP_CMP; cmp_l.vs[0] = va; cmp_l.vs[1] = emit_zero_vreg(); cmp_l.op_size = get_op_size(ANODE_OPERAND(expr, 0)); mf_->emit(cmp_l);
            int vl = mf_->new_vreg();
            MInsn s_l; s_l.op = MOP_SETCC; s_l.vd = vl; s_l.cc = CC_NE; mf_->emit(s_l);
            MInsn cmp_r; cmp_r.op = MOP_CMP; cmp_r.vs[0] = vb; cmp_r.vs[1] = emit_zero_vreg(); cmp_r.op_size = get_op_size(ANODE_OPERAND(expr, 1)); mf_->emit(cmp_r);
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
            if (code == LSHIFT_EXPR)
                insn.op = MOP_SHL;
            else if (is_type_unsigned(ANODE_OPERAND(expr, 0)))
                insn.op = MOP_SHR;
            else
                insn.op = MOP_SAR;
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
            insn.op_size = get_promoted_op_size(ANODE_OPERAND(expr, 0));
            if (insn.op_size == 0)
                insn.op_size = get_op_size(expr);
            mf_->emit(insn);
            return vd;
        }
        case TRUNC_MOD_EXPR: {
            int va = emit_direct(ANODE_OPERAND(expr, 0));
            int vb = emit_direct(ANODE_OPERAND(expr, 1));
            int vd = mf_->new_vreg();
            MInsn insn;
            insn.op = MOP_MOD;
            insn.vd = vd; insn.vs[0] = va; insn.vs[1] = vb;
            insn.op_size = get_op_size(expr);
            insn.is_unsigned = is_type_unsigned(ANODE_OPERAND(expr, 0));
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
                if (!src_fp && !dst_fp && expr->type) {
                    int dst_sz = expr->type->size();
                    int src_sz = 4;
                    if (src && src->type)
                        src_sz = src->type->size();
                    if (dst_sz != src_sz && (dst_sz == 1 || dst_sz == 2 || dst_sz == 4 || dst_sz == 8)) {
                        int vd = mf_->new_vreg();
                        MInsn insn;
                        insn.op = MOP_MOV_REG;
                        insn.vd = vd;
                        insn.vs[0] = va;
                        insn.op_size = dst_sz;
                        insn.src_size = src_sz;
                        if (dst_sz < src_sz)
                            insn.is_unsigned = is_type_unsigned(expr);
                        else
                            insn.is_unsigned = (src && src->type) ? is_type_unsigned(src) : is_type_unsigned(expr);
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
            int fixed = emit_fixed_address(expr);
            if (fixed >= 0)
                return fixed;
            return mf_->new_vreg();
        }
        case MEM_REF: {
            // MEM_REF[base, offset] — indirect load
            DirectMemRef direct;
            if (resolve_direct_mem_ref(expr, direct))
                return emit_direct_mem_ref_load(expr, direct);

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
                bool is_fp = is_float_expr(expr);
                insn.op = is_fp ? MOP_FLOAD_IND : MOP_LOAD_IND;
                insn.vd = vd;
                insn.vs[0] = vbase;
                if (expr->type) {
                    insn.op_size = expr->type->size();
                    insn.is_unsigned = is_type_unsigned(expr);
                    if (expr->type->is_pointer())
                        insn.ptr_sz = true;
                }
                insn.is_fp = is_fp;
                insn.is_double = is_fp && is_double_expr(expr);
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
                bool is_fp = is_float_expr(expr);
                load.op = is_fp ? MOP_FLOAD_IND : MOP_LOAD_IND;
                load.vd = vd;
                load.vs[0] = vaddr;
                if (expr->type) {
                    load.op_size = expr->type->size();
                    load.is_unsigned = is_type_unsigned(expr);
                    if (expr->type->is_pointer())
                        load.ptr_sz = true;
                }
                load.is_fp = is_fp;
                load.is_double = is_fp && is_double_expr(expr);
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
            if (builtin_result == -2) return mf_->new_vreg(); // no-return builtin
            if (builtin_result >= 0) return builtin_result;
            // Determine return type
            const lightc::Type *ret_type = expr->type;
            if (!ret_type && func && func->type && func->type->is_function()) {
                auto *fty = static_cast<const lightc::FunctionType*>(func->type);
                ret_type = fty->return_type();
            }
            ABICallPlan call_plan = build_call_plan(args, ret_type);
            ArgLoc ret_loc = call_plan.return_location;
            bool is_sret_call = call_plan.uses_sret;
            int sret_offset = 0;

            if (is_sret_call) {
                if (struct_ret_dest_ != -1) {
                    sret_offset = struct_ret_dest_;
                } else {
                    static int sret_tmp_counter2 = 0;
                    char tmp_buf[32];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__sret_buf2_%d__", sret_tmp_counter2++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = ret_type;
                    sret_offset = locs_.alloc(sentinel);
                }
            }

            // Normal call
            CallArgInfo call_args = emit_call_args(args, call_plan, sret_offset);
            MInsn set_eax;
            set_eax.op = MOP_SET_EAX;
            set_eax.imm = call_args.sse_reg_count;
            mf_->emit(set_eax);
            MInsn call;
            call.op = MOP_CALL;
            call.label = strdup(fn_name ? fn_name : "");
            mf_->emit(call);
            if (call_args.stack_bytes > 0) {
                MInsn adjsp;
                adjsp.op = MOP_ADJSP;
                adjsp.imm = -call_args.stack_bytes;
                mf_->emit(adjsp);
            }

            if (is_sret_call) {
                int vd = mf_->new_vreg();
                MInsn load;
                load.op = MOP_LOAD;
                load.vd = vd;
                load.fp_offset = sret_offset;
                load.ptr_sz = true;
                mf_->emit(load);
                return vd;
            } else if (ret_loc.kind == ArgLoc::REG_MIXED &&
                       ret_type && ret_type->is_aggregate()) {
                int dest_off = struct_ret_dest_;

                if (dest_off == -1) {
                    static int cap_mixed_tmp_counter2 = 0;
                    char tmp_buf[32];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__cap_mixed_buf2_%d__",
                             cap_mixed_tmp_counter2++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = ret_type;
                    dest_off = locs_.alloc(sentinel);
                }

                capture_mixed_aggregate_return(dest_off, ret_loc,
                                               ret_type ? ret_type->size() : ret_loc.num_regs * 8);

                int vd = mf_->new_vreg();
                MInsn load;
                load.op = MOP_LOAD;
                load.vd = vd;
                load.fp_offset = dest_off;
                load.ptr_sz = true;
                mf_->emit(load);
                return vd;
            } else if (ret_loc.kind == ArgLoc::REG_SSE &&
                       ret_type && ret_type->is_aggregate()) {
                int dest_off = struct_ret_dest_;

                if (dest_off == -1) {
                    static int cap_sse_tmp_counter2 = 0;
                    char tmp_buf[32];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__cap_sse_buf2_%d__",
                             cap_sse_tmp_counter2++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = ret_type;
                    dest_off = locs_.alloc(sentinel);
                }

                capture_sse_aggregate_return(dest_off, ret_loc.is_double, ret_loc.index);

                int vd = mf_->new_vreg();
                MInsn load;
                load.op = MOP_LOAD;
                load.vd = vd;
                load.fp_offset = dest_off;
                load.ptr_sz = true;
                mf_->emit(load);
                return vd;
            } else if (ret_loc.kind == ArgLoc::REG_GP &&
                       ret_type && ret_type->is_aggregate()) {
                int dest_off = struct_ret_dest_;

                if (dest_off == -1) {
                    static int cap_tmp_counter2 = 0;
                    char tmp_buf[32];
                    snprintf(tmp_buf, sizeof(tmp_buf), "__cap_buf2_%d__", cap_tmp_counter2++);
                    anode sentinel = (anode)new anode_identifier(tmp_buf);
                    sentinel->type = ret_type;
                    dest_off = locs_.alloc(sentinel);
                }

                MInsn cap;
                cap.op = MOP_CAPTURE_STRUCT2;
                cap.fp_offset = dest_off;
                cap.op_size = ret_type ? ret_type->size() : 16;
                mf_->emit(cap);

                int vd = mf_->new_vreg();
                MInsn load;
                load.op = MOP_LOAD;
                load.vd = vd;
                load.fp_offset = dest_off;
                load.ptr_sz = true;
                mf_->emit(load);
                return vd;
            } else {
                bool ret_fp = (ret_loc.kind == ArgLoc::REG_SSE);
                int vd = mf_->new_vreg();
                MInsn mov_ret;
                mov_ret.op = ret_fp ? MOP_FMOV_REG : MOP_MOV_REG;
                mov_ret.vd = vd;
                mov_ret.vs[0] = -1;
                if (ret_type && ret_type->is_integer())
                    mov_ret.op_size = ret_type->size();
                else if (ret_type && ret_type->is_pointer())
                    mov_ret.op_size = 8;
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
