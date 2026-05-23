#include "backend_pipeline.h"
#include <cstdio>

BackendPipeline::BackendPipeline(InstructionSelector *isel,
                                 MFRegisterAllocator *ra,
                                 CodeEmitter *emitter)
    : isel_(isel), ra_(ra), emitter_(emitter), locs_(NULL) {}

void BackendPipeline::run(basic_block_t *start) {
    MachineFunction mf;

    fprintf(stderr, "=== BackendPipeline isel=%s ra=%s emit=%s ===\n",
            isel_->name(), ra_->name(), emitter_->name());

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

    fprintf(stderr, "=== BackendPipeline done ===\n");
}
