#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <set>
#include <map>
#include <string>
#include <algorithm>

namespace lightc { class Type; }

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
    MOP_MOD,          // vd = vs[0] % vs[1]  (uses eax/edx implicitly, result from edx)
    MOP_CSMITH_SAFE_DIV, // vd = vs[1] == 0 ? vs[0] : vs[0] / vs[1]
    MOP_CSMITH_SAFE_MOD, // vd = vs[1] == 0 ? vs[0] : vs[0] % vs[1]
    MOP_CSMITH_SAFE_LSHIFT, // csmith guarded unsigned left shift
    MOP_CSMITH_SAFE_RSHIFT, // csmith guarded unsigned right shift
    MOP_CSMITH_SAFE_SIGNED_ADD, // csmith guarded signed add
    MOP_CSMITH_SAFE_SIGNED_SUB, // csmith guarded signed sub
    MOP_CSMITH_SAFE_SIGNED_MUL, // csmith guarded signed multiply
    MOP_CSMITH_SAFE_SIGNED_DIV, // csmith guarded signed divide
    MOP_CSMITH_SAFE_SIGNED_MOD, // csmith guarded signed modulo
    MOP_CSMITH_SAFE_SIGNED_NEG, // csmith guarded signed unary minus
    MOP_CSMITH_SAFE_SIGNED_LSHIFT, // csmith guarded signed left shift
    MOP_CSMITH_SAFE_SIGNED_RSHIFT, // csmith guarded signed right shift
    MOP_AND,          // vd = vs[0] & vs[1]
    MOP_OR,           // vd = vs[0] | vs[1]
    MOP_XOR,          // vd = vs[0] ^ vs[1]
    MOP_SHL,          // vd = vs[0] << vs[1]
    MOP_SHR,          // vd = vs[0] >> vs[1]  (logical)
    MOP_SAR,          // vd = vs[0] >> vs[1]  (arithmetic/signed)
    MOP_NOT,          // vd = ~vs[0]
    MOP_NEG,          // vd = -vs[0]
    MOP_POPCNT,       // vd = popcount(vs[0])
    MOP_FFS,          // vd = ffs(vs[0])
    MOP_PARITY,       // vd = popcount(vs[0]) & 1
    MOP_CRC32QI,      // vd = crc32qi(vs[0], vs[1])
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
    MOP_LOAD_GLOBAL,  // vd = [global_label]   movl x(%rip), %dst
    MOP_STORE_GLOBAL, // [global_label] = vs[0]  movl %src, x(%rip)
    MOP_LEA_LABEL,    // vd = &label             leaq label(%rip), %dst

    // Floating-point (SSE) instructions
    MOP_FMOV_IMM,     // xmm = immediate (movss/movsd from constant pool)
    MOP_FMOV_REG,     // xmm_dst = xmm_src
    MOP_FADD,         // xmm_dst = xmm_src0 + xmm_src1
    MOP_FSUB,         // xmm_dst = xmm_src0 - xmm_src1
    MOP_FMUL,         // xmm_dst = xmm_src0 * xmm_src1
    MOP_FDIV,         // xmm_dst = xmm_src0 / xmm_src1
    MOP_FNEG,         // xmm_dst = -xmm_src
    MOP_FLOAD,        // xmm = [rbp + fp_offset]
    MOP_FSTORE,       // [rbp + fp_offset] = xmm
    MOP_FLOAD_GLOBAL, // xmm = [global_label]
    MOP_FSTORE_GLOBAL,// [global_label] = xmm
    MOP_FLOAD_IND,    // xmm = [reg]
    MOP_FSTORE_IND,   // [reg] = xmm
    MOP_I2F,          // xmm = (float)int_reg  cvtsi2ss/cvtsi2sd
    MOP_F2I,          // int_reg = (int)xmm    cvttss2si/cvttsd2si
    MOP_F2F,          // xmm_dst = (double)xmm_src or (float)xmm_src
    MOP_FCMP,         // compare float (ucomiss/ucomisd)
    MOP_SETCC,        // vd = (flags.cc ? 1 : 0)  set byte on condition

    MOP_NOP,          // no-op

    // Inline assembly
    MOP_ASM,          // raw inline asm (template string in label field)

    // Calling convention
    MOP_SET_ARG,      // move vs[0] to integer arg register (imm = arg index 0-5)
    MOP_SET_FARG,     // move vs[0] to float arg register (imm = arg index 0-7)
    MOP_PUSH_ARG,     // push vs[0] onto stack for stack arguments (imm = size in bytes)
    MOP_STORE_STACK_ARG, // caller: store vs[0] at outgoing stack arg offset imm
    MOP_STORE_SRET,   // store vs[0] to sret pointer (fp_offset = offset in struct)
    MOP_ADJSP,        // adjust stack pointer: imm > 0 = sub (allocate), imm < 0 = add (deallocate)
    MOP_RET_STRUCT2,  // return 2-eightbyte struct: load from fp_offset+%rax, fp_offset+8→%rdx
    MOP_CAPTURE_STRUCT2, // caller capture: store %rax→fp_offset, %rdx→fp_offset+8 after call
    MOP_SET_AGGREGATE_ARG,   // caller: load aggregate bytes at fp_offset into GP arg register
    MOP_STORE_AGGREGATE_ARG, // callee: store aggregate bytes from GP arg register to fp_offset
    MOP_SET_EAX,      // set %eax to imm (for vararg calls: number of XMM args)
};

// Condition codes for CMP/JCC
enum CC { CC_LT, CC_LE, CC_GT, CC_GE, CC_EQ, CC_NE, CC_B, CC_BE, CC_A, CC_AE };

// ABI register reference kind (replaces magic fp_offset markers)
enum ABIRegKind {
    ABI_NONE = 0,   // normal instruction, no ABI reference
    ABI_GP_ARG,     // source is n-th GP argument register
    ABI_SSE_ARG,    // source is n-th SSE argument register
    ABI_RETURN_GP,  // result from call in GP return register
    ABI_RETURN_SSE, // result from call in SSE return register
    ABI_SRET_PTR    // callee sret: first param is hidden return pointer
};

struct MachineValueType {
    enum class Kind {
        Unknown,
        Int,
        Pointer,
        Float,
        Aggregate
    };

    Kind kind;
    int bits;
    bool is_unsigned;

    MachineValueType() : kind(Kind::Unknown), bits(0), is_unsigned(false) {}
    MachineValueType(Kind k, int b, bool uns = false)
        : kind(k), bits(b), is_unsigned(uns) {}

    static MachineValueType unknown() { return MachineValueType(); }
    static MachineValueType integer(int bits, bool is_unsigned) {
        return MachineValueType(Kind::Int, bits, is_unsigned);
    }
    static MachineValueType pointer() { return MachineValueType(Kind::Pointer, 64, true); }
    static MachineValueType floating(int bits) { return MachineValueType(Kind::Float, bits, false); }
    static MachineValueType aggregate(int bits) { return MachineValueType(Kind::Aggregate, bits, true); }

    bool valid() const { return kind != Kind::Unknown && bits > 0; }
    bool is_float() const { return kind == Kind::Float; }
    bool is_pointer() const { return kind == Kind::Pointer; }
    int size_bytes() const { return bits > 0 ? (bits + 7) / 8 : 0; }
};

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

    // ABI register reference (for param loading and return values)
    ABIRegKind   abi_reg;      // kind of ABI register reference
    int          abi_index;    // register index (e.g. 0=first GP arg, 1=second, ...)

    // RA fills these in:
    int          pd;           // physical dest register (-1 = unassigned)
    int          ps[2];        // physical source registers
    bool         is_spilled;
    bool         ptr_sz;       // true if this insn moves/loads/stores a 64-bit pointer
    bool         is_fp;        // true if this insn operates on float/double (SSE register)
    bool         is_double;    // true = 64-bit double, false = 32-bit float
    bool         is_unsigned;  // true if narrow type is unsigned (affects sign/zero extension)
    int          op_size;      // operand size in bytes: 1(byte), 2(word), 4(dword), 8(qword). 0 = default
    int          src_size;     // source operand size for widening conversions (0 = same as op_size)
    MachineValueType value_type;      // structured result/value type metadata
    MachineValueType source_type;     // structured source type for conversions

    MInsn()
        : op(MOP_NOP), vd(-1), imm(0), fp_offset(0), scale(1), cc(CC_EQ),
          label(nullptr), abi_reg(ABI_NONE), abi_index(0),
          pd(-1), is_spilled(false), ptr_sz(false),
          is_fp(false), is_double(false), is_unsigned(false), op_size(0), src_size(0) {
        vs[0] = vs[1] = -1;
        ps[0] = ps[1] = -1;
    }

    void set_value_type(MachineValueType type) {
        value_type = type;
        sync_value_type_legacy_fields();
    }

    void set_source_type(MachineValueType type) {
        source_type = type;
        if (type.valid())
            src_size = type.size_bytes();
    }

    void sync_value_type_legacy_fields() {
        if (!value_type.valid())
            return;
        int size = value_type.size_bytes();
        if (size > 0)
            op_size = size;
        is_unsigned = value_type.is_unsigned;
        if (value_type.is_pointer())
            ptr_sz = true;
        if (value_type.is_float()) {
            is_fp = true;
            is_double = (value_type.bits == 64);
        }
    }

    // Reinterpret imm bits as double (for FMOV_IMM dump)
    double imm_as_double() const {
        double d;
        memcpy(&d, &imm, sizeof(double));
        return d;
    }

    // Store a double into imm bits
    void set_imm_double(double d) {
        memcpy(&imm, &d, sizeof(double));
    }

    // Store a float into imm bits
    void set_imm_float(float f) {
        double d = (double)f;
        memcpy(&imm, &d, sizeof(double));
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

// Forward declaration for anode
typedef struct anode_node *anode;

// Whole-function machine instruction sequence
class MachineFunction {
public:
    std::vector<MInsn> insns;
    std::map<int, MachineValueType> vreg_value_types;
    int next_vreg;
    int stack_slots;
    std::string func_name;  // function name for assembly label
    bool is_static;         // true if static linkage (no .globl)
    anode func_params;      // function parameters (PARM_DECL chain)
    const lightc::Type *func_ret_type; // function return type
    bool is_variadic;       // true if function accepts variadic arguments
    int reg_save_area_fp;   // stack offset of register save area (-1 if not variadic)
    std::vector<std::pair<std::string, std::string>> string_pool; // label → string content

    MachineFunction() : next_vreg(0), stack_slots(0), is_static(false), func_params(NULL), func_ret_type(NULL), is_variadic(false), reg_save_area_fp(-1) {}

    int new_vreg() { return next_vreg++; }

    void set_vreg_type(int vreg, MachineValueType type) {
        if (vreg >= 0 && type.valid())
            vreg_value_types[vreg] = type;
    }

    MachineValueType vreg_type(int vreg) const {
        auto it = vreg_value_types.find(vreg);
        if (it == vreg_value_types.end())
            return MachineValueType::unknown();
        return it->second;
    }

    void emit(MInsn insn) {
        set_vreg_type(insn.vd, insn.value_type);
        insns.push_back(insn);
    }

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
        const char *sz_tag = "";
        char sz_buf[8];
        if (insn.op_size > 0 && insn.op_size != 4) {
            snprintf(sz_buf, sizeof(sz_buf), "/%d", insn.op_size);
            sz_tag = sz_buf;
        }
        switch (insn.op) {
        case MOP_MOV_IMM:
            fprintf(out, "v%d = MOV_IMM%s %lld\n", insn.vd, sz_tag, (long long)insn.imm);
            break;
        case MOP_MOV_REG:
            fprintf(out, "v%d = MOV_REG%s v%d\n", insn.vd, sz_tag, insn.vs[0]);
            break;
        case MOP_LOAD:
            fprintf(out, "v%d = LOAD%s [%d(rbp)]\n", insn.vd, sz_tag, insn.fp_offset);
            break;
        case MOP_STORE:
            fprintf(out, "STORE%s [%d(rbp)] v%d\n", sz_tag, insn.fp_offset, insn.vs[0]);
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
        case MOP_MOD:
            fprintf(out, "v%d = MOD v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_CSMITH_SAFE_DIV:
            fprintf(out, "v%d = CSMITH_SAFE_DIV v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_CSMITH_SAFE_MOD:
            fprintf(out, "v%d = CSMITH_SAFE_MOD v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_CSMITH_SAFE_LSHIFT:
            fprintf(out, "v%d = CSMITH_SAFE_LSHIFT v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_CSMITH_SAFE_RSHIFT:
            fprintf(out, "v%d = CSMITH_SAFE_RSHIFT v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_CSMITH_SAFE_SIGNED_ADD:
            fprintf(out, "v%d = CSMITH_SAFE_SIGNED_ADD v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_CSMITH_SAFE_SIGNED_SUB:
            fprintf(out, "v%d = CSMITH_SAFE_SIGNED_SUB v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_CSMITH_SAFE_SIGNED_MUL:
            fprintf(out, "v%d = CSMITH_SAFE_SIGNED_MUL v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_CSMITH_SAFE_SIGNED_DIV:
            fprintf(out, "v%d = CSMITH_SAFE_SIGNED_DIV v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_CSMITH_SAFE_SIGNED_MOD:
            fprintf(out, "v%d = CSMITH_SAFE_SIGNED_MOD v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_CSMITH_SAFE_SIGNED_NEG:
            fprintf(out, "v%d = CSMITH_SAFE_SIGNED_NEG v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_CSMITH_SAFE_SIGNED_LSHIFT:
            fprintf(out, "v%d = CSMITH_SAFE_SIGNED_LSHIFT v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_CSMITH_SAFE_SIGNED_RSHIFT:
            fprintf(out, "v%d = CSMITH_SAFE_SIGNED_RSHIFT v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_AND:
            fprintf(out, "v%d = AND v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_OR:
            fprintf(out, "v%d = OR v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_XOR:
            fprintf(out, "v%d = XOR v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_SHL:
            fprintf(out, "v%d = SHL v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_SHR:
            fprintf(out, "v%d = SHR v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_SAR:
            fprintf(out, "v%d = SAR v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_NOT:
            fprintf(out, "v%d = NOT v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_NEG:
            fprintf(out, "v%d = NEG v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_POPCNT:
            fprintf(out, "v%d = POPCNT v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_FFS:
            fprintf(out, "v%d = FFS v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_PARITY:
            fprintf(out, "v%d = PARITY v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_CRC32QI:
            fprintf(out, "v%d = CRC32QI v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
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
        case MOP_LEA:
            fprintf(out, "v%d = LEA [%d(rbp)]\n", insn.vd, insn.fp_offset);
            break;
        case MOP_LOAD_IND:
            fprintf(out, "v%d = LOAD_IND v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_STORE_IND:
            fprintf(out, "STORE_IND v%d, v%d\n", insn.vs[0], insn.vs[1]);
            break;
        case MOP_ADD_SCALED:
            fprintf(out, "v%d = ADD_SCALED v%d, v%d, %d\n", insn.vd, insn.vs[0], insn.vs[1], insn.scale);
            break;
        case MOP_LOAD_GLOBAL:
            fprintf(out, "v%d = LOAD_GLOBAL [%s]\n", insn.vd, insn.label ? insn.label : "?");
            break;
        case MOP_STORE_GLOBAL:
            fprintf(out, "STORE_GLOBAL [%s], v%d\n", insn.label ? insn.label : "?", insn.vs[0]);
            break;
        case MOP_LEA_LABEL:
            fprintf(out, "v%d = LEA_LABEL [%s%+d]\n", insn.vd,
                    insn.label ? insn.label : "?", insn.fp_offset);
            break;
        case MOP_FMOV_IMM:
            fprintf(out, "v%d = FMOV_IMM %g%s\n", insn.vd, insn.imm_as_double(), insn.is_double ? "" : "f");
            break;
        case MOP_FMOV_REG:
            fprintf(out, "v%d = FMOV_REG v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_FADD:
            fprintf(out, "v%d = FADD v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_FSUB:
            fprintf(out, "v%d = FSUB v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_FMUL:
            fprintf(out, "v%d = FMUL v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_FDIV:
            fprintf(out, "v%d = FDIV v%d, v%d\n", insn.vd, insn.vs[0], insn.vs[1]);
            break;
        case MOP_FNEG:
            fprintf(out, "v%d = FNEG v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_FLOAD:
            fprintf(out, "v%d = FLOAD [%d(rbp)]\n", insn.vd, insn.fp_offset);
            break;
        case MOP_FSTORE:
            fprintf(out, "FSTORE [%d(rbp)] v%d\n", insn.fp_offset, insn.vs[0]);
            break;
        case MOP_FLOAD_GLOBAL:
            fprintf(out, "v%d = FLOAD_GLOBAL [%s]\n", insn.vd, insn.label ? insn.label : "?");
            break;
        case MOP_FSTORE_GLOBAL:
            fprintf(out, "FSTORE_GLOBAL [%s], v%d\n", insn.label ? insn.label : "?", insn.vs[0]);
            break;
        case MOP_FLOAD_IND:
            fprintf(out, "v%d = FLOAD_IND v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_FSTORE_IND:
            fprintf(out, "FSTORE_IND v%d, v%d\n", insn.vs[0], insn.vs[1]);
            break;
        case MOP_I2F:
            fprintf(out, "v%d = I2F v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_F2I:
            fprintf(out, "v%d = F2I v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_F2F:
            fprintf(out, "v%d = F2F v%d\n", insn.vd, insn.vs[0]);
            break;
        case MOP_FCMP:
            fprintf(out, "FCMP v%d, v%d\n", insn.vs[0], insn.vs[1]);
            break;
        case MOP_SETCC:
            fprintf(out, "SETCC v%d, cc=%d\n", insn.vd, insn.cc);
            break;
        case MOP_SET_ARG:
            fprintf(out, "SET_ARG v%d -> arg%lld\n", insn.vs[0], (long long)insn.imm);
            break;
        case MOP_SET_FARG:
            fprintf(out, "SET_FARG v%d -> farg%lld\n", insn.vs[0], (long long)insn.imm);
            break;
        case MOP_PUSH_ARG:
            fprintf(out, "PUSH_ARG v%d (size=%lld)\n", insn.vs[0], (long long)insn.imm);
            break;
        case MOP_STORE_STACK_ARG:
            fprintf(out, "STORE_STACK_ARG v%d -> %lld(rsp) size=%d\n",
                    insn.vs[0], (long long)insn.imm, insn.op_size);
            break;
        case MOP_STORE_SRET:
            fprintf(out, "STORE_SRET v%d [%d(sret)]\n", insn.vs[0], insn.fp_offset);
            break;
        case MOP_ADJSP:
            fprintf(out, "ADJSP %lld\n", (long long)insn.imm);
            break;
        case MOP_RET_STRUCT2:
            fprintf(out, "RET_STRUCT2 [%d(rbp)]\n", insn.fp_offset);
            break;
        case MOP_CAPTURE_STRUCT2:
            fprintf(out, "CAPTURE_STRUCT2 [%d(rbp)]\n", insn.fp_offset);
            break;
        case MOP_SET_AGGREGATE_ARG:
            fprintf(out, "SET_AGGREGATE_ARG [%d(rbp)] -> reg%d size=%d\n",
                    insn.fp_offset, insn.abi_index, insn.op_size);
            break;
        case MOP_STORE_AGGREGATE_ARG:
            fprintf(out, "STORE_AGGREGATE_ARG reg%d -> [%d(rbp)] size=%d\n",
                    insn.abi_index, insn.fp_offset, insn.op_size);
            break;
        case MOP_ASM:
            fprintf(out, "ASM \"%s\"\n", insn.label ? insn.label : "");
            break;
        case MOP_SET_EAX:
            fprintf(out, "SET_EAX %d\n", (int)insn.imm);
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
        case CC_B:  return "B";
        case CC_BE: return "BE";
        case CC_A:  return "A";
        case CC_AE: return "AE";
        }
        return "?";
    }
};
