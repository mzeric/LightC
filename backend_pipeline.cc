#include "backend_pipeline.h"
#include "abi.h"
#include <cstdio>

BackendPipeline::BackendPipeline(InstructionSelector *isel,
                                 MFRegisterAllocator *ra,
                                 CodeEmitter *emitter,
                                 TargetABI *abi)
    : isel_(isel), ra_(ra), emitter_(emitter), abi_(abi), locs_(NULL) {
    // Pass ABI to isel and emitter
    if (isel_) isel_->set_abi(abi_);
    if (emitter_) emitter_->set_abi(abi_);
}

void BackendPipeline::run(basic_block_t *start, const char *func_name,
                          anode func_params, bool is_static,
                          const lightc::Type *func_ret_type,
                          bool is_variadic) {
    MachineFunction mf;
    mf.func_name = func_name ? func_name : "main";
    mf.func_params = func_params;
    mf.is_static = is_static;
    mf.func_ret_type = func_ret_type;
    mf.is_variadic = is_variadic;

    bool trace_backend = getenv("LC_TRACE_BACKEND") != NULL;
    if (trace_backend) {
        fprintf(stderr, "=== BackendPipeline isel=%s ra=%s emit=%s abi=%s func=%s ===\n",
                isel_->name(), ra_->name(), emitter_->name(),
                abi_ ? abi_->name() : "none", mf.func_name.c_str());
    }

    // 1. Instruction selection
    isel_->select(start, locs_, mf);

    if (getenv("LC_DUMP_MF")) {
        fprintf(stderr, "=== MachineFunction (%d insns) ===\n", (int)mf.insns.size());
        mf.dump();
    }

    // 2. Pre-RA scheduling
    mf.pre_ra_schedule();

    // 3. Register allocation
    ra_->allocate(mf);

    if (getenv("LC_DUMP_RA")) {
        fprintf(stderr, "=== RA: %s, %d spill slots ===\n",
                ra_->name(), ra_->stack_slots());
    }

    // 4. Post-RA peephole
    mf.post_ra_peephole();

    // 5. Code emission
    emitter_->emit(mf, ra_);

    if (trace_backend)
        fprintf(stderr, "=== BackendPipeline done ===\n");
}
