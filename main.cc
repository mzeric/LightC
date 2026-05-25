#include <stdio.h>
#include <stdlib.h>
#include <iostream>
#include <vector>
#include <string>
#include "lexer.h"
#include "anode.h"
#include "parse.hh"
#include "dfa.h"
#include "lower.h"
#include "ssa_destruct.h"
#include "emit.h"
#include "ra.h"
#include "backend_pipeline.h"
#include "abi.h"
#include "types.h"
#include "semantic.h"
extern int yydebug;
extern char *yytext;
extern int yyleng;
extern void build_ssa_legacy(basic_block_t *p);

void usage(const char* prog) {
    fprintf(stderr, "Usage: %s [options] < input.c\n", prog);
    fprintf(stderr, "Instruction selection:\n");
    fprintf(stderr, "  -burg       Use BURG-based instruction selection (default)\n");
    fprintf(stderr, "  -direct     Use direct instruction selection\n");
    fprintf(stderr, "Register allocation:\n");
    fprintf(stderr, "  -ra ira     Use IRA graph coloring (default)\n");
    fprintf(stderr, "  -ra linear  Use linear scan register allocation\n");
    fprintf(stderr, "Other:\n");
    fprintf(stderr, "  -h, --help  Show this help\n");
    exit(1);
}

int main(int argc, char** argv){
	int i;
	IselType isel_type = ISEL_BURG;
	RaType ra_type = RA_IRA;

	// Parse arguments
	for (int j = 1; j < argc; j++) {
	    if (strcmp(argv[j], "-burg") == 0) {
	        isel_type = ISEL_BURG;
	    } else if (strcmp(argv[j], "-direct") == 0) {
	        isel_type = ISEL_DIRECT;
	    } else if (strcmp(argv[j], "-ra") == 0 && j + 1 < argc) {
	        j++;
	        if (strcmp(argv[j], "linear") == 0) {
	            ra_type = RA_LINEAR_SCAN;
	        } else if (strcmp(argv[j], "ira") == 0) {
	            ra_type = RA_IRA;
	        } else {
	            fprintf(stderr, "Unknown RA type: %s\n", argv[j]);
	            usage(argv[0]);
	        }
	    } else if (strcmp(argv[j], "-h") == 0 || strcmp(argv[j], "--help") == 0) {
	        usage(argv[0]);
	    } else {
	        fprintf(stderr, "Unknown option: %s\n", argv[j]);
	        usage(argv[0]);
	    }
	}

	yydebug = 0;

	// Initialize global type context
	lightc::TypeContext type_ctx;
	g_type_ctx = &type_ctx;

	        c_parse_init();
		yyparse();
	fflush(stdin);

	// Semantic analysis: type inference + type checking
	semantic_analyze(top_ast_node, g_type_ctx);

	// Process each top-level function definition separately
	auto *isel    = create_isel(isel_type);
	auto *ra      = create_mf_ra(ra_type);
	auto *emitter = create_emitter(EMITTER_X86_64);
	auto *abi     = TargetABI::create_x86_64();
	BackendPipeline pipeline(isel, ra, emitter, abi);

	for (anode stmt = top_ast_node; stmt; stmt = ANODE_CHAIN(stmt)) {
		// Each function_definition produces a COMPOUND_STMT at top level
		if (ANODE_CODE(stmt) != COMPOUND_STMT)
			continue;

		// Get function name and params from parser metadata
		const char *func_name = ((anode_expr*)stmt)->func_name_;
		if (!func_name) func_name = "main";
		anode func_params = ((anode_expr*)stmt)->func_params_;

		// Reset per-function state
		memset(entry_exit_blocks, 0, sizeof(entry_exit_blocks));
		ENTRY_BLOCK_PTR->index = 0;
		EXIT_BLOCK_PTR->index = 1;
		ENTRY_BLOCK_PTR->comment = (char*)"entry";
		EXIT_BLOCK_PTR->comment = (char*)"exit";
		ENTRY_BLOCK_PTR->next = EXIT_BLOCK_PTR;
		EXIT_BLOCK_PTR->prev = ENTRY_BLOCK_PTR;

		build_func_cfg(stmt);
		simplify_bb(ENTRY_BLOCK_PTR->next);
		lower_bb(ENTRY_BLOCK_PTR->next);

		compute_dominance(ENTRY_BLOCK_PTR->next);
		compute_dominance_frontier(ENTRY_BLOCK_PTR->next);
		build_ssa_legacy(ENTRY_BLOCK_PTR->next);
		populate_ssa_table(ENTRY_BLOCK_PTR->next);

		// lower-a: structural normalization (ARRAY_REF→MEM_REF, etc.)
		lower_normalize(ENTRY_BLOCK_PTR->next);

		// SSA deconstruction
		eliminate_phis(ENTRY_BLOCK_PTR->next);
		resolve_ssa_names(ENTRY_BLOCK_PTR->next);
		remove_dead_copies(ENTRY_BLOCK_PTR->next);

		// Backend pipeline: isel → RA → emit
		pipeline.run(ENTRY_BLOCK_PTR->next, func_name, func_params);
	}

	delete isel;
	delete ra;
	delete emitter;

}
