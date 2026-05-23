#pragma once

#include "anode.h"

void eliminate_phis(basic_block_t *start);
void resolve_ssa_names(basic_block_t *start);
void remove_dead_copies(basic_block_t *start);
