#include <stdio.h>
#include <stdlib.h>
#include <iostream>
#include <vector>
#include <string>
#include <set>
#include <map>
#include <stdint.h>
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

struct StaticCompoundLiteral {
    std::string label;
    anode expr;
};

static std::vector<StaticCompoundLiteral> g_static_compound_literals;
static std::map<anode, std::string> g_static_compound_literal_labels;

static std::string intern_static_compound_literal(anode expr) {
    auto it = g_static_compound_literal_labels.find(expr);
    if (it != g_static_compound_literal_labels.end())
        return it->second;

    char buf[64];
    snprintf(buf, sizeof(buf), ".Lcompound_literal_%zu", g_static_compound_literals.size());
    std::string label = buf;
    g_static_compound_literal_labels[expr] = label;
    g_static_compound_literals.push_back({label, expr});
    return label;
}

static anode compound_literal_static_init(anode expr) {
    anode init = expr ? ANODE_OPERAND(expr, 0) : NULL;
    const lightc::Type *ty = expr ? expr->type : nullptr;
    if (init && ANODE_CODE(init) == CONSTRUCTOR && ty &&
        !ty->is_array() && !ty->is_aggregate()) {
        anode list = ANODE_OPERAND(init, 0);
        return list ? ANODE_VALUE(list) : NULL;
    }
    return init;
}

static void emit_pending_static_compound_literals(int &str_label);

static void emit_global_real_bits(double val, const lightc::Type *ty) {
    int sz = ty ? ty->size() : 8;
    if (sz == 4) {
        union {
            float f;
            uint32_t u;
        } bits;
        bits.f = (float)val;
        printf("    .long %u\n", bits.u);
    } else {
        union {
            double d;
            uint64_t u;
        } bits;
        bits.d = val;
        printf("    .quad %llu\n", (unsigned long long)bits.u);
    }
}

// Resolve ADDR_EXPR target to (base_symbol_name, byte_offset).
// Returns true if successfully resolved, false if unsupported.
static bool resolve_static_addr(anode target, std::string &sym, long long &offset) {
    if (!target) return false;
    if (ANODE_CODE(target) == VAR_DECL) {
        sym = IDENTIFIER_POINTER(decl_name(target));
        offset = 0;
        return true;
    }
    if (ANODE_CODE(target) == ARRAY_REF) {
        anode arr_base = ANODE_OPERAND(target, 0);
        anode arr_idx = ANODE_OPERAND(target, 1);
        if (!resolve_static_addr(arr_base, sym, offset)) return false;
        if (arr_idx && ANODE_CODE(arr_idx) == INTEGER_CST) {
            int elem_sz = 4;
            if (arr_base->type && arr_base->type->is_array()) {
                auto *at = static_cast<const lightc::ArrayType*>(arr_base->type);
                if (at->element()) elem_sz = at->element()->size();
            }
            offset += (long long)((anode_int_cst*)arr_idx)->int_cst * elem_sz;
            return true;
        }
        return false;
    }
    if (ANODE_CODE(target) == COMPONENT_REF) {
        anode base = ANODE_OPERAND(target, 0);
        anode field_id = ANODE_OPERAND(target, 1);
        if (!resolve_static_addr(base, sym, offset)) return false;
        if (field_id && ANODE_CODE(field_id) == IDENTIFIER_NODE) {
            const char *fname = IDENTIFIER_POINTER(field_id);
            const lightc::Type *base_ty = base->type;
            if (base_ty && base_ty->is_aggregate()) {
                auto *st = static_cast<const lightc::StructType*>(base_ty);
                const lightc::FieldDecl *fd = st->find_field(fname);
                if (fd) {
                    offset += fd->offset;
                    return true;
                }
            }
        }
        return false;
    }
    if (ANODE_CODE(target) == COMPOUND_LITERAL_EXPR) {
        sym = intern_static_compound_literal(target);
        offset = 0;
        return true;
    }
    return false;
}

static void emit_global_init_value(anode init, const lightc::Type *ty, int &str_label) {
    if (!init) {
        int sz = ty ? ty->size() : 4;
        if (sz <= 0) sz = 4;
        printf("    .zero %d\n", sz);
        return;
    }
    while (init && (ANODE_CODE(init) == CONVERT_EXPR ||
                    ANODE_CODE(init) == NOP_EXPR ||
                    ANODE_CODE(init) == NON_LVALUE_EXPR))
        init = ANODE_OPERAND(init, 0);

    int sz = ty ? ty->size() : 4;
    if (sz <= 0) sz = 4;

    if (ANODE_CODE(init) == COMPOUND_LITERAL_EXPR && ty && ty->is_pointer()) {
        std::string label = intern_static_compound_literal(init);
        printf("    .quad %s\n", label.c_str());
    } else if (ANODE_CODE(init) == CONSTRUCTOR) {
        anode elems = ANODE_OPERAND(init, 0);
        if (ty && ty->is_array()) {
            auto *arr = static_cast<const lightc::ArrayType*>(ty);
            const lightc::Type *elem_ty = arr->element();
            int arr_len = arr->length();
            int idx = 0;
            for (anode el = elems; el; el = ANODE_CHAIN(el), idx++) {
                anode val = ANODE_VALUE(el);
                emit_global_init_value(val, elem_ty, str_label);
            }
            if (arr_len > 0 && idx < arr_len) {
                int elem_sz = elem_ty ? elem_ty->size() : 4;
                if (elem_sz <= 0) elem_sz = 4;
                int remaining = (arr_len - idx) * elem_sz;
                printf("    .zero %d\n", remaining);
            }
        } else if (ty && ty->is_aggregate()) {
            auto *st = static_cast<const lightc::StructType*>(ty);
            auto &fields = st->fields();
            int idx = 0;
            int cur_offset = 0;
            bool is_union = st->is_union();
            if (is_union) cur_offset = 0;
            // Pending bitfield storage unit accumulator. We use a byte buffer so
            // that packed structs (whose bitfield runs can exceed 64 bits) work
            // alongside the regular case (one 4-byte storage unit at a time).
            // bf_unit_used_bits tracks the highest bit actually written, so we
            // only emit the bytes the bitfields claimed — letting a following
            // non-bitfield field share remaining bytes in the same storage unit.
            int bf_unit_offset = -1;
            std::vector<unsigned char> bf_unit_buf;
            int bf_unit_used_bits = 0;
            auto pad_to = [&](int target) {
                if (!is_union && target > cur_offset) {
                    printf("    .zero %d\n", target - cur_offset);
                    cur_offset = target;
                }
            };
            auto flush_bf_unit = [&]() {
                if (bf_unit_offset >= 0) {
                    int used_bytes = (bf_unit_used_bits + 7) / 8;
                    // A bitfield's storage unit may overlap a prior non-bitfield
                    // field (e.g. `int8_t f1; unsigned f2:16` — f2's unit is the
                    // 4-byte word containing both f1 and f2). Skip bytes already
                    // emitted by earlier fields; the bitfield only contributes bits
                    // outside that region by construction of the layout.
                    int skip = cur_offset - bf_unit_offset;
                    if (skip < 0) {
                        pad_to(bf_unit_offset);
                        skip = 0;
                    }
                    for (int b = skip; b < used_bytes; b++) {
                        unsigned char byte = (b < (int)bf_unit_buf.size())
                            ? bf_unit_buf[b] : 0;
                        printf("    .byte %d\n", (int)byte);
                    }
                    int end = bf_unit_offset + used_bytes;
                    if (end > cur_offset) cur_offset = end;
                    bf_unit_offset = -1;
                    bf_unit_buf.clear();
                    bf_unit_used_bits = 0;
                }
            };
            // OR `bits` (low `width` bits) into the bitfield buffer at the
            // relative bit position `rel_bit`. Grows the buffer as needed.
            auto bf_or_bits = [&](unsigned long long bits, int rel_bit, int width) {
                int needed = (rel_bit + width + 7) / 8;
                while ((int)bf_unit_buf.size() < needed) bf_unit_buf.push_back(0);
                for (int i = 0; i < width; i++) {
                    if ((bits >> i) & 1ULL) {
                        int tb = rel_bit + i;
                        bf_unit_buf[tb / 8] |= (unsigned char)(1u << (tb % 8));
                    }
                }
            };
            for (anode el = elems; el && idx < (int)fields.size(); idx++) {
                auto &fld = fields[idx];
                // Anonymous bitfields are layout-only members and do not
                // consume initializer elements.
                if (fld.bit_width >= 0 && fld.name.empty()) {
                    continue;
                }
                anode val = ANODE_VALUE(el);
                el = ANODE_CHAIN(el);
                if (fld.bit_width > 0) {
                    // Bitfield — accumulate into storage unit. For non-packed
                    // layout each storage unit starts at a specific byte
                    // offset; flush on transition. For packed layout fields
                    // are a continuous bit-stream so we keep extending the
                    // same buffer until a non-bitfield arrives.
                    if (bf_unit_offset >= 0 && fld.offset < bf_unit_offset) {
                        // Defensive: shouldn't happen with monotonic layout.
                        flush_bf_unit();
                    }
                    if (bf_unit_offset >= 0 && !st->is_packed()
                        && fld.offset != bf_unit_offset) {
                        flush_bf_unit();
                    }
                    if (bf_unit_offset < 0) {
                        bf_unit_offset = fld.offset;
                        bf_unit_used_bits = 0;
                    }
                    int rel_bit = (fld.offset - bf_unit_offset) * 8 + fld.bit_offset;
                    // Accumulate this field's value
                    if (val && (ANODE_CODE(val) == INTEGER_CST ||
                                (ANODE_CODE(val) == NEGATE_EXPR && ANODE_OPERAND(val, 0) &&
                                 ANODE_CODE(ANODE_OPERAND(val, 0)) == INTEGER_CST))) {
                        long long ival;
                        if (ANODE_CODE(val) == INTEGER_CST)
                            ival = (long long)((anode_int_cst*)val)->int_cst;
                        else
                            ival = -(long long)((anode_int_cst*)ANODE_OPERAND(val, 0))->int_cst;
                        unsigned long long mask =
                            (fld.bit_width >= 64) ? (unsigned long long)-1
                                                  : ((1ULL << fld.bit_width) - 1);
                        unsigned long long truncated = (unsigned long long)ival & mask;
                        bf_or_bits(truncated, rel_bit, fld.bit_width);
                    }
                    int end_bit = rel_bit + fld.bit_width;
                    if (end_bit > bf_unit_used_bits) bf_unit_used_bits = end_bit;
                } else {
                    // Non-bitfield — flush pending bitfield unit first
                    flush_bf_unit();
                    pad_to(fld.offset);
                    emit_global_init_value(val, fld.type, str_label);
                    int fld_sz = fld.type ? fld.type->size() : 4;
                    if (fld_sz <= 0) fld_sz = 4;
                    cur_offset = fld.offset + fld_sz;
                    if (is_union) break;
                }
            }
            flush_bf_unit();
            // Always pad to declared size (was previously gated on !is_union,
            // which caused union-of-bitfield to emit only the used bitfield
            // bytes instead of the full union size — corrupting subsequent
            // array elements). For non-bitfield unions, the loop already
            // bumped cur_offset to sz so the pad is a no-op.
            if (cur_offset < sz)
                printf("    .zero %d\n", sz - cur_offset);
        } else {
            printf("    .zero %d\n", sz);
        }
    } else if (ANODE_CODE(init) == INTEGER_CST) {
        long long val = (long long)((anode_int_cst*)init)->int_cst;
        if (sz == 1) printf("    .byte %d\n", (int)(signed char)val);
        else if (sz == 2) printf("    .word %d\n", (int)(short)val);
        else if (sz == 8) printf("    .quad %lld\n", val);
        else printf("    .long %d\n", (int)val);
    } else if (ANODE_CODE(init) == NEGATE_EXPR &&
               ANODE_OPERAND(init, 0) &&
               ANODE_CODE(ANODE_OPERAND(init, 0)) == INTEGER_CST) {
        long long val = -(long long)((anode_int_cst*)ANODE_OPERAND(init, 0))->int_cst;
        if (sz == 1) printf("    .byte %d\n", (int)(signed char)val);
        else if (sz == 2) printf("    .word %d\n", (int)(short)val);
        else if (sz == 8) printf("    .quad %lld\n", val);
        else printf("    .long %d\n", (int)val);
    } else if (ANODE_CODE(init) == REAL_CST) {
        emit_global_real_bits(((anode_real_cst*)init)->real_cst, ty);
    } else if (ANODE_CODE(init) == NEGATE_EXPR &&
               ANODE_OPERAND(init, 0) &&
               ANODE_CODE(ANODE_OPERAND(init, 0)) == REAL_CST) {
        emit_global_real_bits(-((anode_real_cst*)ANODE_OPERAND(init, 0))->real_cst, ty);
    } else if (ANODE_CODE(init) == STRING_CST) {
        const char *s = ((anode_string_cst*)init)->pointer;
        if (s[0] == '"') s++;
        const char *end = s + strlen(s) - 1;
        if (end > s && *end == '"') { }
        printf("    .string \"");
        for (const char *p = s; p < end; p++) {
            if (*p == '\\') printf("\\\\");
            else if (*p == '"') printf("\\\"");
            else if (*p == '\n') printf("\\n");
            else putchar(*p);
        }
        printf("\"\n");
    } else if (ANODE_CODE(init) == ADDR_EXPR) {
        anode target = ANODE_OPERAND(init, 0);
        std::string sym;
        long long off = 0;
        if (resolve_static_addr(target, sym, off)) {
            if (off == 0)
                printf("    .quad %s\n", sym.c_str());
            else
                printf("    .quad %s+%lld\n", sym.c_str(), off);
        } else {
            printf("    .quad 0\n");
        }
    } else {
        if (sz >= 8) printf("    .quad 0\n");
        else printf("    .long 0\n");
    }
}

static void emit_pending_static_compound_literals(int &str_label) {
    static size_t emitted = 0;
    while (emitted < g_static_compound_literals.size()) {
        StaticCompoundLiteral item = g_static_compound_literals[emitted++];
        const lightc::Type *ty = item.expr ? item.expr->type : nullptr;
        int sz = ty ? ty->size() : 4;
        if (sz <= 0) sz = 4;

        printf("    .align %d\n", sz >= 8 ? 8 : 4);
        printf("%s:\n", item.label.c_str());
        emit_global_init_value(compound_literal_static_init(item.expr), ty, str_label);
    }
}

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
				// Unwrap CONVERT_EXPR/NOP_EXPR/NON_LVALUE_EXPR wrappers
				while (init && (ANODE_CODE(init) == CONVERT_EXPR ||
				                ANODE_CODE(init) == NOP_EXPR ||
				                ANODE_CODE(init) == NON_LVALUE_EXPR))
					init = ANODE_OPERAND(init, 0);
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
						int sz = var->type ? var->type->size() : 4;
						printf("    .align %d\n", sz >= 8 ? 8 : 4);
						printf("%s:\n", name);
						emit_global_init_value(init, var->type, str_label);
					}
				}
			}
		}
		if (!g_static_compound_literals.empty()) {
			if (!has_data) { printf("    .data\n"); has_data = true; }
			emit_pending_static_compound_literals(str_label);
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
					printf("    .align %d\n", sz >= 8 ? 8 : 4);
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
		const lightc::Type *func_ret_type = ((anode_expr*)stmt)->func_ret_type_;
		bool func_is_variadic = ((anode_expr*)stmt)->func_is_variadic_;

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
		pipeline.run(ENTRY_BLOCK_PTR->next, func_name, func_params, func_is_static, func_ret_type, func_is_variadic);
	}

	delete isel;
	delete ra;
	delete emitter;

}
