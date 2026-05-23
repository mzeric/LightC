#pragma once

#include "anode.h"
#include "emit.h"
#include "machine_insn.h"
#include "ra.h"

// ── Instruction Selection: IR → MachineFunction ─────────────────────

class InstructionSelector {
public:
    virtual ~InstructionSelector() = default;
    virtual void select(basic_block_t *start, LocationManager &locs,
                        MachineFunction &mf) = 0;
    virtual const char *name() const = 0;
};

// ── Code Emission: MachineFunction → assembly ───────────────────────

class CodeEmitter {
public:
    virtual ~CodeEmitter() = default;
    virtual void emit(MachineFunction &mf, MFRegisterAllocator *ra) = 0;
    virtual const char *name() const = 0;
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
                    CodeEmitter *emitter);
    void run(basic_block_t *start);

private:
    InstructionSelector  *isel_;
    MFRegisterAllocator  *ra_;
    CodeEmitter          *emitter_;
    LocationManager       locs_;
};

// ── Factories ───────────────────────────────────────────────────────

InstructionSelector* create_isel(IselType type);
CodeEmitter*         create_emitter(EmitterType type);
