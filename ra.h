#pragma once

#include "anode.h"
#include "machine_insn.h"
#include <map>
#include <set>
#include <string>
#include <vector>

// ── 活跃区间 (Interval) ──────────────────────────────────────────────

struct Interval {
    anode var;                // 变量 (VAR_DECL)
    int start;                // 活跃区间起始 (指令编号)
    int end;                  // 活跃区间结束
    int reg;                  // 分配的寄存器 (-1 = 溢出到栈)
    int spill_slot;           // 栈槽编号 (溢出时使用)
    bool is_spilled;          // 是否已溢出

    Interval(anode v, int s, int e)
        : var(v), start(s), end(e), reg(-1), spill_slot(-1), is_spilled(false) {}
};

// ── 寄存器描述 ───────────────────────────────────────────────────────

struct Register {
    int id;                   // 寄存器编号 (0=%eax, 1=%ebx, ...)
    const char* name;         // 汇编名称 ("%eax")
    bool is_free;             // 是否可用

    Register(int i, const char* n) : id(i), name(n), is_free(true) {}
};

// ── 寄存器分配器接口 (抽象基类) ─────────────────────────────────────

class RegisterAllocator {
public:
    virtual ~RegisterAllocator() {}

    // 主入口：对整个函数进行寄存器分配
    virtual void allocate(basic_block_t* start) = 0;

    // 查询变量被分配的寄存器或栈槽
    virtual int get_reg(anode var) = 0;
    virtual int get_spill_slot(anode var) = 0;
    virtual bool is_spilled(anode var) = 0;

    // 获取栈空间大小 (溢出槽数 * 4 bytes)
    virtual int stack_size() const = 0;

    // 算法名称
    virtual const char* name() const = 0;

protected:
    std::vector<Register> regs_;                    // 可用寄存器
    std::map<anode, Interval*> intervals_;          // 变量的活跃区间
    std::map<anode, Interval*> alloced_;            // 已分配的区间
    std::set<anode> all_vars_;                      // 所有变量

    // 工具函数
    void init_registers();                           // 初始化 x86-64 寄存器
    void collect_all_intervals(basic_block_t* start); // 收集所有块的区间
    void expire_old_intervals(int pos);              // 释放过期区间
    void spill_at(Interval* interval);               // 溢出区间

    static const char* reg_names[4];
};

// ── 工厂函数 ─────────────────────────────────────────────────────────

enum RaType {
    RA_LINEAR_SCAN,   // 线性扫描
    RA_IRA            // IRA (Integrated Register Allocator)
};

RegisterAllocator* create_ra(RaType type);

// ── MachineFunction-based RA (new) ──────────────────────────────────

// RA on virtual registers in MachineFunction
class MFRegisterAllocator {
public:
    virtual ~MFRegisterAllocator() {}

    // Main entry: allocate physical registers for all vregs
    virtual void allocate(MachineFunction& mf) = 0;

    // Query: vreg → physical register
    virtual int get_preg(int vreg) const = 0;
    virtual bool is_spilled(int vreg) const = 0;
    virtual int get_spill_slot(int vreg) const = 0;

    virtual const char* name() const = 0;

    int stack_slots() const { return num_spill_slots_; }

    // Query: vreg uses XMM register
    virtual bool is_fp_vreg(int vreg) const = 0;

protected:
    int num_spill_slots_ = 0;
    // Caller-saved x86-64 GPRs (excluding %rbp/%rsp which are reserved)
    // %rbx, %r12-r15 are callee-saved but we save them in prologue
    static const int NUM_GPR_REGS = 14;
    static const int NUM_XMM_REGS = 16;
    static const int NUM_REGS = 30;  // 14 GPR + 16 XMM
    static const char* preg_names[30];
    static const int XMM_BASE = 14;  // XMM registers start at index 14
};

MFRegisterAllocator* create_mf_ra(RaType type);