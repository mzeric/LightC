#pragma once

#include "machine_insn.h"
#include "ra.h"
#include <cstdio>

class TargetABI;

// Emit final x86-64 AT&T assembly from a MachineFunction
// ra: if non-NULL, uses RA-assigned physical registers; otherwise fixed-register mode
// abi: if non-NULL, uses ABI for callee-saved registers; otherwise defaults
void emit_final_assembly(MachineFunction &mf, MFRegisterAllocator *ra = NULL, TargetABI *abi = NULL);
