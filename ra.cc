#include "ra.h"
#include "anode.h"
#include <algorithm>
#include <iostream>

using namespace std;

const char* RegisterAllocator::reg_names[4] = {"%eax", "%ebx", "%ecx", "%edx"};

// ── x86-64 通用寄存器 ───────────────────────────────────────────────

static Register x86_regs[] = {
    Register(0, "%eax"),
    Register(1, "%ebx"),
    Register(2, "%ecx"),
    Register(3, "%edx"),
};

// ── RegisterAllocator 基类实现 ─────────────────────────────────────

void RegisterAllocator::init_registers() {
    regs_.clear();
    for (int i = 0; i < 4; i++) {
        regs_.push_back(x86_regs[i]);
    }
}

void RegisterAllocator::collect_all_intervals(basic_block_t* start) {
    intervals_.clear();
    all_vars_.clear();

    // 全局指令计数器
    int global_idx = 0;
    map<basic_block_t*, int> block_start_idx;

    // 第一遍：确定每个块的起始指令编号
    for (basic_block_t* b = start; b && b != EXIT_BLOCK_PTR; b = b->next) {
        block_start_idx[b] = global_idx;
        // 统计块中的语句数
        for (anode s = b->entry; s; s = ANODE_CHAIN(s)) {
            global_idx++;
        }
    }

    // 第二遍：收集所有变量的活跃区间
    for (basic_block_t* b = start; b && b != EXIT_BLOCK_PTR; b = b->next) {
        int block_start = block_start_idx[b];
        int stmt_idx = 0;

        for (anode s = b->entry; s; s = ANODE_CHAIN(s)) {
            anode stmt = ANODE_VALUE(s);
            if (!stmt) continue;

            int stmt_global_idx = block_start + stmt_idx;

            // 收集 RHS 中使用的变量 (use)
            int len = anode_code_length(anode_code(stmt));
            for (int i = 0; i < len; i++) {
                anode op = ANODE_OPERAND(stmt, i);
                if (op && anode_code(op) == VAR_DECL) {
                    all_vars_.insert(op);
                    if (intervals_.find(op) == intervals_.end()) {
                        intervals_[op] = new Interval(op, stmt_global_idx, -1);
                    }
                }
            }

            // 收集 LHS 中定义的变量 (def)
            if (anode_code(stmt) == MODIFY_EXPR || anode_code(stmt) == DECL_STMT) {
                anode lhs = ANODE_OPERAND(stmt, 0);
                if (lhs && anode_code(lhs) == VAR_DECL) {
                    all_vars_.insert(lhs);
                    if (intervals_.find(lhs) != intervals_.end()) {
                        intervals_[lhs]->end = stmt_global_idx;
                    } else {
                        intervals_[lhs] = new Interval(lhs, stmt_global_idx, stmt_global_idx);
                    }
                }
            }

            stmt_idx++;
        }
    }

    // 标记未结束的区间为到函数末尾
    for (auto& kv : intervals_) {
        if (kv.second->end < 0) {
            kv.second->end = global_idx;
        }
    }
}

void RegisterAllocator::expire_old_intervals(int pos) {
    for (auto it = alloced_.begin(); it != alloced_.end(); ) {
        Interval* iv = it->second;
        if (iv->end < pos) {
            if (iv->reg >= 0 && iv->reg < (int)regs_.size()) {
                regs_[iv->reg].is_free = true;
            }
            it = alloced_.erase(it);
        } else {
            ++it;
        }
    }
}

void RegisterAllocator::spill_at(Interval* interval) {
    static int next_slot = 0;
    interval->is_spilled = true;
    interval->spill_slot = next_slot++;
    interval->reg = -1;
}

// ── 全局线性扫描寄存器分配器 ─────────────────────────────────────────

class LinearScanRA : public RegisterAllocator {
    int stack_slots_;
public:
    LinearScanRA() : stack_slots_(0) {
        init_registers();
    }

    const char* name() const override { return "LinearScan"; }

    void allocate(basic_block_t* start) override {
        // 1. 收集所有块的活跃区间
        collect_all_intervals(start);

        // 2. 按起始位置排序
        vector<Interval*> sorted;
        for (auto& kv : intervals_) {
            sorted.push_back(kv.second);
        }
        sort(sorted.begin(), sorted.end(),
             [](Interval* a, Interval* b) {
                 if (a->start != b->start) return a->start < b->start;
                 return a->end < b->end;
             });

        // 3. 重置寄存器状态
        for (auto& reg : regs_) {
            reg.is_free = true;
        }

        // 4. 线性扫描分配
        alloced_.clear();
        for (Interval* iv : sorted) {
            // 释放已过期的区间
            expire_old_intervals(iv->start);

            // 尝试分配寄存器
            int allocated_reg = -1;
            for (auto& reg : regs_) {
                if (reg.is_free) {
                    reg.is_free = false;
                    iv->reg = reg.id;
                    allocated_reg = reg.id;
                    break;
                }
            }

            // 无可用寄存器，溢出
            if (allocated_reg < 0) {
                // 溢出最近结束的区间
                Interval* to_spill = nullptr;
                int latest_end = -1;
                for (auto& kv : alloced_) {
                    if (kv.second->end > latest_end) {
                        latest_end = kv.second->end;
                        to_spill = kv.second;
                    }
                }

                if (to_spill && to_spill->end > iv->end) {
                    // 溢出旧区间，释放其寄存器
                    regs_[to_spill->reg].is_free = true;
                    to_spill->reg = -1;
                    spill_at(to_spill);

                    // 分配给新区间
                    for (auto& reg : regs_) {
                        if (reg.is_free) {
                            reg.is_free = false;
                            iv->reg = reg.id;
                            break;
                        }
                    }
                } else {
                    // 无法替换，直接溢出
                    spill_at(iv);
                }
            }

            if (iv->reg >= 0) {
                alloced_[iv->var] = iv;
            }
        }

        // 计算栈槽数
        stack_slots_ = 0;
        for (auto& kv : alloced_) {
            if (kv.second->is_spilled) {
                stack_slots_++;
            }
        }
    }

    int get_reg(anode var) override {
        if (alloced_.count(var)) return alloced_[var]->reg;
        return -1;
    }

    int get_spill_slot(anode var) override {
        if (alloced_.count(var)) return alloced_[var]->spill_slot;
        return -1;
    }

    bool is_spilled(anode var) override {
        if (alloced_.count(var)) return alloced_[var]->is_spilled;
        return false;
    }

    int stack_size() const override {
        return stack_slots_ * 4;
    }
};

// ── 全局 IRA 寄存器分配器 (基于图着色) ───────────────────────────────

class IraRA : public RegisterAllocator {
    int stack_slots_;
    std::map<anode, std::set<anode>> conflict_graph_;  // 冲突图

public:
    IraRA() : stack_slots_(0) {
        init_registers();
    }

    const char* name() const override { return "IRA"; }

    void allocate(basic_block_t* start) override {
        // 1. 收集所有活跃区间
        collect_all_intervals(start);

        // 2. 构建冲突图
        build_conflict_graph();

        // 3. 图着色
        color_graph();
    }

    void build_conflict_graph() {
        conflict_graph_.clear();

        // 如果两个变量的活跃区间重叠，则有边
        for (auto& kv1 : intervals_) {
            Interval* iv1 = kv1.second;
            for (auto& kv2 : intervals_) {
                if (kv1.first == kv2.first) continue;
                Interval* iv2 = kv2.second;

                // 检查活跃区间是否重叠
                if (iv1->start <= iv2->end && iv2->start <= iv1->end) {
                    conflict_graph_[iv1->var].insert(iv2->var);
                    conflict_graph_[iv2->var].insert(iv1->var);
                }
            }
        }
    }

    void color_graph() {
        alloced_.clear();
        int n = regs_.size();

        // 按度数排序（度数 = 冲突数量）
        vector<Interval*> sorted;
        for (auto& kv : intervals_) {
            sorted.push_back(kv.second);
        }
        sort(sorted.begin(), sorted.end(), [this](Interval* a, Interval* b) {
            int deg_a = conflict_graph_.count(a->var) ? conflict_graph_[a->var].size() : 0;
            int deg_b = conflict_graph_.count(b->var) ? conflict_graph_[b->var].size() : 0;
            return deg_a > deg_b;  // 度数大的先着色
        });

        // 重置寄存器状态
        for (auto& reg : regs_) {
            reg.is_free = true;
        }

        // 尝试为每个区间分配寄存器
        for (Interval* iv : sorted) {
            // 收集已使用的寄存器（与当前变量冲突的区间）
            vector<int> used_regs;
            for (anode neighbor : conflict_graph_[iv->var]) {
                if (alloced_.count(neighbor)) {
                    Interval* niv = alloced_[neighbor];
                    if (niv->reg >= 0) {
                        used_regs.push_back(niv->reg);
                    }
                }
            }

            // 找第一个未使用的寄存器
            int assigned_reg = -1;
            for (int r = 0; r < n; r++) {
                bool is_used = false;
                for (int ur : used_regs) {
                    if (ur == r) {
                        is_used = true;
                        break;
                    }
                }
                if (!is_used) {
                    assigned_reg = r;
                    break;
                }
            }

            if (assigned_reg >= 0) {
                iv->reg = assigned_reg;
            } else {
                // 溢出到栈
                spill_at(iv);
            }

            alloced_[iv->var] = iv;
        }

        // 计算栈槽数
        stack_slots_ = 0;
        for (auto& kv : alloced_) {
            if (kv.second->is_spilled) stack_slots_++;
        }
    }

    int get_reg(anode var) override {
        if (alloced_.count(var)) return alloced_[var]->reg;
        return -1;
    }

    int get_spill_slot(anode var) override {
        if (alloced_.count(var)) return alloced_[var]->spill_slot;
        return -1;
    }

    bool is_spilled(anode var) override {
        if (alloced_.count(var)) return alloced_[var]->is_spilled;
        return false;
    }

    int stack_size() const override {
        return stack_slots_ * 4;
    }
};

// ── 工厂函数实现 ───────────────────────────────────────────────────

RegisterAllocator* create_ra(RaType type) {
    switch (type) {
    case RA_LINEAR_SCAN:
        return new LinearScanRA();
    case RA_IRA:
        return new IraRA();
    default:
        return new LinearScanRA();
    }
}

// ── MachineFunction-based RA ─────────────────────────────────────────

const char* MFRegisterAllocator::preg_names[30] = {
    // GPR registers (0-13)
    "%eax", "%ebx", "%ecx", "%edx",
    "%esi", "%edi", "%r8d", "%r9d", "%r10d", "%r11d",
    "%r12d", "%r13d", "%r14d", "%r15d",
    // XMM registers (14-29)
    "%xmm0", "%xmm1", "%xmm2", "%xmm3",
    "%xmm4", "%xmm5", "%xmm6", "%xmm7",
    "%xmm8", "%xmm9", "%xmm10", "%xmm11",
    "%xmm12", "%xmm13", "%xmm14", "%xmm15"
};

// Linear Scan on MachineFunction vregs
class MFLinearScanRA : public MFRegisterAllocator {
    std::map<int, LiveInterval> intervals_;
    std::map<int, int> vreg_to_preg_;
    std::map<int, int> vreg_to_spill_;
    std::set<int> fp_vregs_;  // vregs that use XMM registers

public:
    const char* name() const override { return "MF-LinearScan"; }

    bool is_fp_vreg(int vreg) const override {
        return fp_vregs_.count(vreg) > 0;
    }

    void allocate(MachineFunction& mf) override {
        intervals_.clear();
        vreg_to_preg_.clear();
        vreg_to_spill_.clear();
        fp_vregs_.clear();
        num_spill_slots_ = 0;

        // 0. Detect FP vregs from MInsn flags
        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn& insn = mf.insns[i];
            if (insn.is_fp && insn.vd >= 0)
                fp_vregs_.insert(insn.vd);
        }

        // 1. Collect live intervals from MInsn
        std::map<int, int> first_def;
        std::map<int, int> last_use;
        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn& insn = mf.insns[i];
            if (insn.vd >= 0) {
                if (first_def.find(insn.vd) == first_def.end())
                    first_def[insn.vd] = (int)i;
            }
            for (int j = 0; j < 2; j++) {
                if (insn.vs[j] >= 0)
                    last_use[insn.vs[j]] = (int)i;
            }
        }

        for (auto& kv : first_def) {
            int vreg = kv.first;
            int start = kv.second;
            int end = (last_use.count(vreg)) ? last_use[vreg] + 1 : start + 1;
            intervals_[vreg] = LiveInterval(vreg, start, end);
        }
        for (auto& kv : last_use) {
            if (!first_def.count(kv.first)) {
                intervals_[kv.first] = LiveInterval(kv.first, 0, kv.second + 1);
            }
        }

        // 2. Sort intervals by start position
        std::vector<LiveInterval*> sorted;
        for (auto& kv : intervals_) {
            sorted.push_back(&kv.second);
        }
        sort(sorted.begin(), sorted.end(),
             [](LiveInterval* a, LiveInterval* b) {
                 if (a->start != b->start) return a->start < b->start;
                 return a->end < b->end;
             });

        // 3. Track active intervals per register
        int reg_alloc[NUM_REGS];
        bool reg_free[NUM_REGS];
        for (int i = 0; i < NUM_REGS; i++) {
            reg_alloc[i] = -1;
            reg_free[i] = true;
        }

        // 4. Linear scan
        for (LiveInterval* iv : sorted) {
            bool is_fp = fp_vregs_.count(iv->vreg) > 0;
            int reg_start = is_fp ? XMM_BASE : 0;
            int reg_end = is_fp ? NUM_REGS : NUM_GPR_REGS;

            // Expire old intervals
            for (int r = 0; r < NUM_REGS; r++) {
                if (!reg_free[r] && reg_alloc[r] >= 0) {
                    LiveInterval& active = intervals_[reg_alloc[r]];
                    if (active.end <= iv->start) {
                        reg_free[r] = true;
                        reg_alloc[r] = -1;
                    }
                }
            }

            // Find free register in the correct class
            int assigned = -1;
            for (int r = reg_start; r < reg_end; r++) {
                if (reg_free[r]) {
                    assigned = r;
                    break;
                }
            }

            if (assigned >= 0) {
                iv->preg = assigned;
                reg_alloc[assigned] = iv->vreg;
                reg_free[assigned] = false;
                vreg_to_preg_[iv->vreg] = assigned;
            } else {
                // Spill: find the interval with latest end in same register class
                int spill_reg = -1;
                int latest_end = -1;
                for (int r = reg_start; r < reg_end; r++) {
                    if (reg_alloc[r] >= 0) {
                        LiveInterval& active = intervals_[reg_alloc[r]];
                        if (active.end > latest_end) {
                            latest_end = active.end;
                            spill_reg = r;
                        }
                    }
                }

                if (spill_reg >= 0 && intervals_[reg_alloc[spill_reg]].end > iv->end) {
                    // Spill the active interval, take its register
                    int evicted_vreg = reg_alloc[spill_reg];
                    intervals_[evicted_vreg].preg = -1;
                    intervals_[evicted_vreg].spill_slot = num_spill_slots_++;
                    vreg_to_preg_.erase(evicted_vreg);
                    vreg_to_spill_[evicted_vreg] = intervals_[evicted_vreg].spill_slot;

                    iv->preg = spill_reg;
                    reg_alloc[spill_reg] = iv->vreg;
                    vreg_to_preg_[iv->vreg] = spill_reg;
                } else {
                    // Spill current interval
                    iv->preg = -1;
                    iv->spill_slot = num_spill_slots_++;
                    vreg_to_spill_[iv->vreg] = iv->spill_slot;
                }
            }
        }

        // 5. Fill pd/ps in MInsns
        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn& insn = mf.insns[i];
            if (insn.vd >= 0 && vreg_to_preg_.count(insn.vd))
                insn.pd = vreg_to_preg_[insn.vd];
            for (int j = 0; j < 2; j++) {
                if (insn.vs[j] >= 0 && vreg_to_preg_.count(insn.vs[j]))
                    insn.ps[j] = vreg_to_preg_[insn.vs[j]];
            }
        }

        mf.stack_slots = num_spill_slots_;
    }

    int get_preg(int vreg) const override {
        auto it = vreg_to_preg_.find(vreg);
        return it != vreg_to_preg_.end() ? it->second : -1;
    }

    bool is_spilled(int vreg) const override {
        return vreg_to_spill_.count(vreg) > 0;
    }

    int get_spill_slot(int vreg) const override {
        auto it = vreg_to_spill_.find(vreg);
        return it != vreg_to_spill_.end() ? it->second : -1;
    }
};

// IRA (Graph Coloring) on MachineFunction vregs
class MFIraRA : public MFRegisterAllocator {
    static const size_t GRAPH_COLORING_INTERVAL_LIMIT = 100000;

    std::vector<LiveInterval> intervals_;
    std::vector<char> has_interval_;
    std::vector<int> vreg_to_preg_;
    std::vector<int> vreg_to_spill_;
    std::vector<std::vector<int>> conflict_graph_;
    std::vector<char> fp_vregs_;

    bool valid_vreg(int vreg) const {
        return vreg >= 0 && vreg < (int)vreg_to_preg_.size();
    }

    void fill_phys_regs(MachineFunction& mf) {
        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn& insn = mf.insns[i];
            if (valid_vreg(insn.vd) && vreg_to_preg_[insn.vd] >= 0)
                insn.pd = vreg_to_preg_[insn.vd];
            for (int j = 0; j < 2; j++) {
                if (valid_vreg(insn.vs[j]) && vreg_to_preg_[insn.vs[j]] >= 0)
                    insn.ps[j] = vreg_to_preg_[insn.vs[j]];
            }
        }

        mf.stack_slots = num_spill_slots_;
    }

    void allocate_linear_scan(std::vector<LiveInterval*> sorted) {
        std::sort(sorted.begin(), sorted.end(),
                  [](LiveInterval* a, LiveInterval* b) {
                      if (a->start != b->start) return a->start < b->start;
                      return a->end < b->end;
                  });

        int reg_alloc[NUM_REGS];
        bool reg_free[NUM_REGS];
        for (int i = 0; i < NUM_REGS; i++) {
            reg_alloc[i] = -1;
            reg_free[i] = true;
        }

        for (LiveInterval* iv : sorted) {
            bool is_fp = fp_vregs_[iv->vreg];
            int reg_start = is_fp ? XMM_BASE : 0;
            int reg_end = is_fp ? NUM_REGS : NUM_GPR_REGS;

            for (int r = reg_start; r < reg_end; r++) {
                if (!reg_free[r] && reg_alloc[r] >= 0 &&
                    intervals_[reg_alloc[r]].end <= iv->start) {
                    reg_free[r] = true;
                    reg_alloc[r] = -1;
                }
            }

            int assigned = -1;
            for (int r = reg_start; r < reg_end; r++) {
                if (reg_free[r]) {
                    assigned = r;
                    break;
                }
            }

            if (assigned >= 0) {
                iv->preg = assigned;
                reg_alloc[assigned] = iv->vreg;
                reg_free[assigned] = false;
                vreg_to_preg_[iv->vreg] = assigned;
                continue;
            }

            int spill_reg = -1;
            int latest_end = -1;
            for (int r = reg_start; r < reg_end; r++) {
                if (reg_alloc[r] >= 0 && intervals_[reg_alloc[r]].end > latest_end) {
                    latest_end = intervals_[reg_alloc[r]].end;
                    spill_reg = r;
                }
            }

            if (spill_reg >= 0 && intervals_[reg_alloc[spill_reg]].end > iv->end) {
                int evicted_vreg = reg_alloc[spill_reg];
                intervals_[evicted_vreg].preg = -1;
                intervals_[evicted_vreg].spill_slot = num_spill_slots_++;
                vreg_to_preg_[evicted_vreg] = -1;
                vreg_to_spill_[evicted_vreg] = intervals_[evicted_vreg].spill_slot;

                iv->preg = spill_reg;
                reg_alloc[spill_reg] = iv->vreg;
                vreg_to_preg_[iv->vreg] = spill_reg;
            } else {
                iv->preg = -1;
                iv->spill_slot = num_spill_slots_++;
                vreg_to_spill_[iv->vreg] = iv->spill_slot;
            }
        }
    }

public:
    const char* name() const override { return "MF-IRA"; }

    bool is_fp_vreg(int vreg) const override {
        return valid_vreg(vreg) && fp_vregs_[vreg];
    }

    void allocate(MachineFunction& mf) override {
        int num_vregs = mf.next_vreg;
        intervals_.assign(num_vregs, LiveInterval());
        has_interval_.assign(num_vregs, 0);
        vreg_to_preg_.assign(num_vregs, -1);
        vreg_to_spill_.assign(num_vregs, -1);
        conflict_graph_.clear();
        fp_vregs_.assign(num_vregs, 0);
        num_spill_slots_ = 0;

        // 0. Detect FP vregs from MInsn flags
        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn& insn = mf.insns[i];
            if (insn.is_fp && valid_vreg(insn.vd) && !fp_vregs_[insn.vd]) {
                fp_vregs_[insn.vd] = 1;
            }
        }

        // 1. Collect live intervals
        std::vector<int> first_def(num_vregs, -1);
        std::vector<int> last_use(num_vregs, -1);
        for (size_t i = 0; i < mf.insns.size(); i++) {
            MInsn& insn = mf.insns[i];
            if (valid_vreg(insn.vd)) {
                if (first_def[insn.vd] < 0)
                    first_def[insn.vd] = (int)i;
            }
            for (int j = 0; j < 2; j++) {
                if (valid_vreg(insn.vs[j]))
                    last_use[insn.vs[j]] = (int)i;
            }
        }

        size_t interval_count = 0;
        for (int vreg = 0; vreg < num_vregs; vreg++) {
            if (first_def[vreg] < 0)
                continue;
            int start = first_def[vreg];
            int end = last_use[vreg] >= 0 ? last_use[vreg] + 1 : start + 1;
            intervals_[vreg] = LiveInterval(vreg, start, end);
            has_interval_[vreg] = 1;
            interval_count++;
        }
        for (int vreg = 0; vreg < num_vregs; vreg++) {
            if (last_use[vreg] >= 0 && first_def[vreg] < 0) {
                intervals_[vreg] = LiveInterval(vreg, 0, last_use[vreg] + 1);
                has_interval_[vreg] = 1;
                interval_count++;
            }
        }

        // 2. Build conflict graph (sorted sweep: O(n log n + k) instead of O(n²))
        std::vector<LiveInterval*> sorted_intervals;
        sorted_intervals.reserve(interval_count);
        for (int vreg = 0; vreg < num_vregs; vreg++) {
            if (has_interval_[vreg])
                sorted_intervals.push_back(&intervals_[vreg]);
        }
        std::sort(sorted_intervals.begin(), sorted_intervals.end(),
                  [](LiveInterval* a, LiveInterval* b) { return a->start < b->start; });

        if (sorted_intervals.size() > GRAPH_COLORING_INTERVAL_LIMIT) {
            allocate_linear_scan(sorted_intervals);
            fill_phys_regs(mf);
            return;
        }

        conflict_graph_.resize(num_vregs);

        for (size_t i = 0; i < sorted_intervals.size(); i++) {
            for (size_t j = i + 1; j < sorted_intervals.size(); j++) {
                if (!sorted_intervals[i]->overlaps(*sorted_intervals[j]))
                    break;  // sorted by start, so no further j can overlap
                conflict_graph_[sorted_intervals[i]->vreg].push_back(sorted_intervals[j]->vreg);
                conflict_graph_[sorted_intervals[j]->vreg].push_back(sorted_intervals[i]->vreg);
            }
        }

        // 3. Graph coloring (degree-based priority)
        std::vector<LiveInterval*> sorted;
        sorted.reserve(interval_count);
        for (int vreg = 0; vreg < num_vregs; vreg++) {
            if (has_interval_[vreg])
                sorted.push_back(&intervals_[vreg]);
        }
        sort(sorted.begin(), sorted.end(), [this](LiveInterval* a, LiveInterval* b) {
            size_t deg_a = conflict_graph_[a->vreg].size();
            size_t deg_b = conflict_graph_[b->vreg].size();
            if (deg_a != deg_b)
                return deg_a > deg_b;
            return a->vreg < b->vreg;
        });

        for (LiveInterval* iv : sorted) {
            bool is_fp = fp_vregs_[iv->vreg];
            int reg_start = is_fp ? XMM_BASE : 0;
            int reg_end = is_fp ? NUM_REGS : NUM_GPR_REGS;

            // Collect colors used by neighbors
            bool used_colors[NUM_REGS] = { false };
            for (int neighbor : conflict_graph_[iv->vreg]) {
                int neighbor_color = vreg_to_preg_[neighbor];
                if (neighbor_color >= 0 && neighbor_color < NUM_REGS)
                    used_colors[neighbor_color] = true;
            }

            // Find lowest available color in correct register class
            int color = -1;
            for (int r = reg_start; r < reg_end; r++) {
                if (!used_colors[r]) {
                    color = r;
                    break;
                }
            }

            if (color >= 0) {
                iv->preg = color;
                vreg_to_preg_[iv->vreg] = color;
            } else {
                iv->preg = -1;
                iv->spill_slot = num_spill_slots_++;
                vreg_to_spill_[iv->vreg] = iv->spill_slot;
            }
        }

        // 4. Fill pd/ps in MInsns
        fill_phys_regs(mf);
    }

    int get_preg(int vreg) const override {
        return valid_vreg(vreg) ? vreg_to_preg_[vreg] : -1;
    }

    bool is_spilled(int vreg) const override {
        return valid_vreg(vreg) && vreg_to_spill_[vreg] >= 0;
    }

    int get_spill_slot(int vreg) const override {
        return valid_vreg(vreg) ? vreg_to_spill_[vreg] : -1;
    }
};

MFRegisterAllocator* create_mf_ra(RaType type) {
    switch (type) {
    case RA_IRA:
        return new MFIraRA();
    case RA_LINEAR_SCAN:
    default:
        return new MFLinearScanRA();
    }
}