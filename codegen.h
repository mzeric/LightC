#pragma once

#include "anode.h"
#include "emit.h"
#include "machine_insn.h"
#include "backend_pipeline.h"

// Legacy factory (kept for old codegen paths)
Codegen* create_codegen(CodegenType type, LocationManager &locs);

// BURG isel entry point
void emit_x86_64_burg(basic_block_t *start, LocationManager &locs,
                       MachineFunction &mf);

// BurgISel factory for backend_pipeline
InstructionSelector* create_burg_isel();
