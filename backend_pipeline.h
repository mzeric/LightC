#pragma once

#include "anode.h"
#include "emit.h"
#include "machine_insn.h"
#include "ra.h"

class TargetABI;

// ── Instruction Selection: IR → MachineFunction ─────────────────────

class InstructionSelector {
public:
    virtual ~InstructionSelector() = default;
    virtual void select(basic_block_t *start, LocationManager &locs,
                        MachineFunction &mf) = 0;
    virtual void set_abi(TargetABI *abi) { abi_ = abi; }
    virtual const char *name() const = 0;
protected:
    TargetABI *abi_ = nullptr;
};

// ── Code Emission: MachineFunction → assembly ───────────────────────

class CodeEmitter {
public:
    virtual ~CodeEmitter() = default;
    virtual void emit(MachineFunction &mf, MFRegisterAllocator *ra) = 0;
    virtual void set_abi(TargetABI *abi) { abi_ = abi; }
    virtual const char *name() const = 0;
protected:
    TargetABI *abi_ = nullptr;
};

// ── Backend Pipeline ────────────────────────────────────────────────

enum IselType {
    ISEL_DIRECT,
    ISEL_BURG
};

enum EmitterType {
    EMITTER_X86_64
};

class BackendPipeline {
public:
    BackendPipeline(InstructionSelector *isel,
                    MFRegisterAllocator *ra,
                    CodeEmitter *emitter,
                    TargetABI *abi);
    void run(basic_block_t *start, const char *func_name = "main",
             anode func_params = NULL, bool is_static = false,
             const lightc::Type *func_ret_type = NULL,
             bool is_variadic = false);

private:
    InstructionSelector  *isel_;
    MFRegisterAllocator  *ra_;
    CodeEmitter          *emitter_;
    TargetABI            *abi_;
    LocationManager       locs_;
};

// ── Factories ───────────────────────────────────────────────────────

InstructionSelector* create_isel(IselType type);
CodeEmitter*         create_emitter(EmitterType type);
