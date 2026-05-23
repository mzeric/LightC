#pragma once

#include "machine_insn.h"
#include "ra.h"
#include <cstdio>

// Emit final x86-64 AT&T assembly from a MachineFunction
// ra: if non-NULL, uses RA-assigned physical registers; otherwise fixed-register mode
void emit_final_assembly(MachineFunction &mf, MFRegisterAllocator *ra = NULL);
