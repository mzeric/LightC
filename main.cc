#include <stdio.h>
#include <stdlib.h>
#include <iostream>
#include <vector>
#include <string>
#include <set>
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

// Global variable tracking: set of VAR_DECL anodes that are at file scope
std::set<anode> g_global_vars;

void usage(const char* prog) {
    fprintf(stderr, "Usage: %s [options] [input.c]\n", prog);
    fprintf(stderr, "If no input file is given, reads from stdin.\n\n");
    fprintf(stderr, "Instruction selection:\n");
    fprintf(stderr, "  -burg       Use BURG-based instruction selection (default)\n");
    fprintf(stderr, "  -direct     Use direct instruction selection\n");
    fprintf(stderr, "Register allocation:\n");
    fprintf(stderr, "  -ra ira     Use IRA graph coloring (default)\n");
    fprintf(stderr, "  -ra linear  Use linear scan register allocation\n");
    fprintf(stderr, "Output:\n");
    fprintf(stderr, "  -o <file>   Write output to file (default: stdout)\n");
    fprintf(stderr, "  -S          Compile only, generate assembly (.s)\n");
    fprintf(stderr, "Other:\n");
    fprintf(stderr, "  -h, --help  Show this help\n");
    exit(1);
}

int main(int argc, char** argv){
	int i;
	IselType isel_type = ISEL_BURG;
	RaType ra_type = RA_IRA;
	const char *input_file = NULL;
	const char *output_file = NULL;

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
	    } else if (strcmp(argv[j], "-o") == 0 && j + 1 < argc) {
	        j++;
	        output_file = argv[j];
	    } else if (strcmp(argv[j], "-S") == 0) {
	        // compile to assembly (default behavior)
	    } else if (strcmp(argv[j], "-h") == 0 || strcmp(argv[j], "--help") == 0) {
	        usage(argv[0]);
	    } else if (argv[j][0] != '-') {
	        input_file = argv[j];
	    } else {
	        fprintf(stderr, "Unknown option: %s\n", argv[j]);
	        usage(argv[0]);
	    }
	}

	// Redirect input from file if specified
	if (input_file) {
	    if (!freopen(input_file, "r", stdin)) {
	        fprintf(stderr, "%s: cannot open '%s': ", argv[0], input_file);
	        perror("");
	        return 1;
	    }
	}

	// Redirect output to file if specified
	if (output_file) {
	    if (!freopen(output_file, "w", stdout)) {
	        fprintf(stderr, "%s: cannot open '%s' for writing: ", argv[0], output_file);
	        perror("");
	        return 1;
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

	printf("    .file \"-\"\n");

	// ── Emit global variables (.data / .bss sections) ──────────────
	{
		bool has_data = false;
		bool has_bss = false;
		int str_label = 0;
		// First pass: collect globals and emit .data for initialized ones
		for (anode stmt = top_ast_node; stmt; stmt = ANODE_CHAIN(stmt)) {
			if (ANODE_CODE(stmt) != DECL_STMT) continue;
			anode decl_list = ANODE_OPERAND(stmt, 0);
			for (anode d = decl_list; d; d = ANODE_CHAIN(d)) {
				anode var = ANODE_VALUE(d);
				if (!var || ANODE_CODE(var) != VAR_DECL) continue;
				if (ANODE_CODE(var) == FUNCTION_DECL) continue;
				g_global_vars.insert(var);
				anode init = decl_initial(var);
				if (init) {
					const char *name = IDENTIFIER_POINTER(decl_name(var));
					bool is_ptr = var->type && var->type->is_pointer();
					if (ANODE_CODE(init) == STRING_CST && is_ptr) {
						// Pointer to string: emit string in .rodata, pointer in .data
						printf("    .section .rodata\n");
						printf("    .align 4\n");
						printf(".LC%d:\n", str_label);
						const char *s = ((anode_string_cst*)init)->pointer;
						// Strip surrounding quotes from yytext
						if (s[0] == '"') s++;
						const char *end = s + strlen(s) - 1;
						if (end > s && *end == '"') { /* strip trailing quote */ }
						printf("    .string \"");
						for (const char *p = s; p < end; p++) {
							if (*p == '\\') printf("\\\\");
							else if (*p == '"') printf("\\\"");
							else if (*p == '\n') printf("\\n");
							else putchar(*p);
						}
						printf("\"\n");
						if (!has_data) { printf("    .data\n"); has_data = true; }
						printf("    .globl %s\n", name);
						printf("    .align 8\n");
						printf("%s:\n", name);
						printf("    .quad .LC%d\n", str_label);
						str_label++;
					} else {
						if (!has_data) { printf("    .data\n"); has_data = true; }
						printf("    .globl %s\n", name);
						printf("    .align 4\n");
						printf("%s:\n", name);
						if (ANODE_CODE(init) == INTEGER_CST) {
							int val = ((anode_int_cst*)init)->cst();
							int sz = var->type ? var->type->size() : 4;
							if (sz == 1) printf("    .byte %d\n", val);
							else if (sz == 2) printf("    .word %d\n", val);
							else if (sz == 8) printf("    .quad %d\n", val);
							else printf("    .long %d\n", val);
						} else if (ANODE_CODE(init) == STRING_CST) {
							const char *s = ((anode_string_cst*)init)->pointer;
							if (s[0] == '"') s++;
							const char *end = s + strlen(s) - 1;
							if (end > s && *end == '"') { /* strip trailing quote */ }
							printf("    .string \"");
							for (const char *p = s; p < end; p++) {
								if (*p == '\\') printf("\\\\");
								else if (*p == '"') printf("\\\"");
								else if (*p == '\n') printf("\\n");
								else putchar(*p);
							}
							printf("\"\n");
						} else {
							printf("    .long 0\n");
						}
					}
				}
			}
		}
		// Second pass: emit .bss for uninitialized globals
		for (anode stmt = top_ast_node; stmt; stmt = ANODE_CHAIN(stmt)) {
			if (ANODE_CODE(stmt) != DECL_STMT) continue;
			anode decl_list = ANODE_OPERAND(stmt, 0);
			for (anode d = decl_list; d; d = ANODE_CHAIN(d)) {
				anode var = ANODE_VALUE(d);
				if (!var || ANODE_CODE(var) != VAR_DECL) continue;
				if (ANODE_CODE(var) == FUNCTION_DECL) continue;
				anode init = decl_initial(var);
				if (!init) {
					if (!has_bss) { printf("    .bss\n"); has_bss = true; }
					const char *name = IDENTIFIER_POINTER(decl_name(var));
					int sz = var->type ? var->type->size() : 4;
					if (sz <= 0) sz = 4;
					printf("    .globl %s\n", name);
					printf("    .align 4\n");
					printf("%s:\n", name);
					printf("    .zero %d\n", sz);
				}
			}
		}
		if (has_data || has_bss)
			printf("\n");
	}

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
		bool func_is_static = stmt->static_flag != 0;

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
		pipeline.run(ENTRY_BLOCK_PTR->next, func_name, func_params, func_is_static);
	}

	delete isel;
	delete ra;
	delete emitter;

}
