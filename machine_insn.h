#pragma once

#include <cstdint>
#include <cstdio>
#include <vector>
#include <set>
#include <map>
#include <string>
#include <algorithm>

// x86-64 machine opcodes (instruction selection output)
enum MOp {
    MOP_MOV_IMM,      // vd = imm
    MOP_MOV_REG,      // vd = vs[0]
    MOP_LOAD,         // vd = [rbp + fp_offset]
    MOP_STORE,        // [rbp + fp_offset] = vs[0]
    MOP_ADD,          // vd = vs[0] + vs[1]
    MOP_SUB,          // vd = vs[0] - vs[1]
    MOP_MUL,          // vd = vs[0] * vs[1]
    MOP_DIV,          // vd = vs[0] / vs[1]  (uses eax/edx implicitly)
    MOP_NEG,          // vd = -vs[0]
    MOP_CMP,          // flags = vs[0] cmp vs[1]
    MOP_JCC,          // j<cc> label
    MOP_JMP,          // jmp label
    MOP_LABEL,        // label:
    MOP_CDQ,          // sign-extend eax → edx:eax
    MOP_PUSH,         // push vs[0]
    MOP_CALL,         // call label
    MOP_RET,          // ret (value in eax)
    MOP_PROLOGUE,     // push rbp; mov rsp,rbp; sub rsp,N
    MOP_LEAVE,        // leave; ret
    MOP_LOAD_IND,     // vd = [vs[0]]       indirect load (movq (%reg), %dst)
    MOP_STORE_IND,    // [vs[0]] = vs[1]    indirect store (movq %src, (%reg))
    MOP_LEA,          // vd = &stack[var]   leaq offset(%rbp), %dst
    MOP_ADD_SCALED,   // vd = vs[0] + vs[1] * imm  scaled add for pointer arithmetic
    MOP_NOP,          // no-op
};

// Condition codes for CMP/JCC
enum CC { CC_LT, CC_LE, CC_GT, CC_GE, CC_EQ, CC_NE };

// One machine instruction (virtual registers before RA, physical after)
struct MInsn {
    MOp          op;
    int          vd;           // destination vreg (-1 = none)
    int          vs[2];        // source vregs (-1 = none)
    int64_t      imm;          // immediate value
    int          fp_offset;    // stack frame offset (LOAD/STORE, base=rbp)
    int          scale;        // scale factor for MOP_ADD_SCALED (1,2,4,8)
    CC           cc;           // condition code (CMP/JCC)
    const char*  label;        // label / function name string

    // RA fills these in:
    int          pd;           // physical dest register (-1 = unassigned)
    int          ps[2];        // physical source registers
    bool         is_spilled;
    bool         ptr_sz;       // true if this insn moves/loads/stores a 64-bit pointer

    MInsn()
        : op(MOP_NOP), vd(-1), imm(0), fp_offset(0), scale(1), cc(CC_EQ),
          label(nullptr), pd(-1), is_spilled(false), ptr_sz(false) {
        vs[0] = vs[1] = -1;
        ps[0] = ps[1] = -1;
    }
};

// Live interval for a virtual register
struct LiveInterval {
    int    vreg;
    int    start;     // first def
    int    end;       // last use
    int    preg;      // assigned physical register (-1 = unassigned)
    int    spill_slot; // stack slot for spilled vregs (-1 = none)

    LiveInterval() : vreg(-1), start(-1), end(-1), preg(-1), spill_slot(-1) {}
    LiveInterval(int v, int s, int e) : vreg(v), start(s), end(e), preg(-1), spill_slot(-1) {}

    bool overlaps(const LiveInterval& other) const {
        return start < other.end && other.start < end;
    }
};

// Whole-function machine instruction sequence
class MachineFunction {
public:
    std::vector<MInsn> insns;
    int next_vreg;
    int stack_slots;

    MachineFunction() : next_vreg(0), stack_slots(0) {}

    int new_vreg() { return next_vreg++; }

    void emit(MInsn insn) { insns.push_back(insn); }

    void pre_ra_schedule() {
        // TODO: list scheduling within basic blocks
    }

    void post_ra_peephole() {
        // Remove redundant movl %reg, %reg
        std::vector<MInsn> result;
        for (size_t i = 0; i < insns.size(); i++) {
            MInsn& cur = insns[i];
            if (cur.op == MOP_MOV_REG && cur.pd >= 0 && cur.ps[0] >= 0
                && cur.pd == cur.ps[0]) {
                continue; // skip self-move
            }
            result.push_back(cur);
        }
        insns = std::move(result);
    }

    // Collect live intervals for all virtual registers
    std::vector<LiveInterval> collect_live_intervals() {
        std::map<int, int> first_def;
        std::map<int, int> last_use;

        for (size_t i = 0; i < insns.size(); i++) {
            MInsn& insn = insns[i];
            if (insn.vd >= 0) {
                if (first_def.find(insn.vd) == first_def.end())
                    first_def[insn.vd] = (int)i;
            }
            for (int j = 0; j < 2; j++) {
                if (insn.vs[j] >= 0)
                    last_use[insn.vs[j]] = (int)i;
            }
        }

        std::vector<LiveInterval> intervals;
        for (auto& kv : first_def) {
            int vreg = kv.first;
            int start = kv.second;
            int end = (last_use.find(vreg) != last_use.end()) ? last_use[vreg] + 1 : start + 1;
            intervals.push_back(LiveInterval(vreg, start, end));
        }
        // Vregs that are only used (e.g. function params passed in memory)
        for (auto& kv : last_use) {
            if (first_def.find(kv.first) == first_def.end()) {
                intervals.push_back(LiveInterval(kv.first, 0, kv.second + 1));
            }
        }
        return intervals;
    }

    void dump(FILE* out = stderr) const {
        fprintf(out, "=== MachineFunction (%d insns, %d vregs, %d spill slots) ===\n",
                (int)insns.size(), next_vreg, stack_slots);
        for (size_t i = 0; i < insns.size(); i++) {
            const MInsn& insn = insns[i];
            fprintf(out, "%4zu: ", i);
            dump_insn(insn, out);
        }
    }

    static void dump_insn(const MInsn& insn, FILE* out = stderr) {
        switch (insn.op) {
        case MOP_MOV_IMM:
            fprintf(out, "v%d = MOV_IMM %lld\n", insn.vd, (long long)insn.imm);
            break;
        case MOP_MOV_REG:
            fprintf(out, "v%d = MOV_REG v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_LOAD:
            fprintf(out, "v%d = LOAD [%d(rbp)]\n", insn.vd, insn.fp_offset);
            break;
        case MOP_STORE:
            fprintf(out, "STORE [%d(rbp)] v%d\n", insn.fp_offset, insn.vs[0]);
            break;
        case MOP_ADD:
            fprintf(out, "v%d = ADD v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_SUB:
            fprintf(out, "v%d = SUB v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_MUL:
            fprintf(out, "v%d = MUL v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_DIV:
            fprintf(out, "v%d = DIV v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_NEG:
            fprintf(out, "v%d = NEG v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_CMP:
            fprintf(out, "CMP v%d, v%d\n", insn.vs[0], insn.vs[1]);
            break;
        case MOP_JCC:
            fprintf(out, "JCC %s %s\n", cc_name(insn.cc), insn.label ? insn.label : "?");
            break;
        case MOP_JMP:
            fprintf(out, "JMP %s\n", insn.label ? insn.label : "?");
            break;
        case MOP_LABEL:
            fprintf(out, "LABEL %s\n", insn.label ? insn.label : "?");
            break;
        case MOP_CDQ:
            fprintf(out, "CDQ\n");
            break;
        case MOP_PUSH:
            fprintf(out, "PUSH v%d\n", insn.vs[0]);
            break;
        case MOP_CALL:
            fprintf(out, "CALL %s\n", insn.label ? insn.label : "?");
            break;
        case MOP_RET:
            fprintf(out, "RET\n");
            break;
        case MOP_PROLOGUE:
            fprintf(out, "PROLOGUE stack=%lld\n", (long long)insn.imm);
            break;
        case MOP_LEAVE:
            fprintf(out, "LEAVE\n");
            break;
        case MOP_NOP:
            fprintf(out, "NOP\n");
            break;
        }
    }

    static const char* cc_name(CC cc) {
        switch (cc) {
        case CC_LT: return "LT";
        case CC_LE: return "LE";
        case CC_GT: return "GT";
        case CC_GE: return "GE";
        case CC_EQ: return "EQ";
        case CC_NE: return "NE";
        }
        return "?";
    }
};
