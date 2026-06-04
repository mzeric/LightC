

%{

#include "anode.h"
#include "decl.h"
#include "lexer.h"
#include "types.h"
#include "symbol_table.h"
#include "type_builder.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <iostream>
#include <vector>
#include <string>
#include <map>

#define YYDEBUG 1
extern "C" void A_EXP_(int,int,char*);
extern int yyparse(void);
extern "C" char *yytext();
	
typedef anode ast_node;
using namespace std;

extern "C" int yylex(void);
extern "C" int get_pragma_pack(void);

static int parameter_list_num = 0;
static const char* current_func_name = "main";
anode top_ast_node;
static std::vector<anode> block_item_tail_stack;

static anode chain_last_or_null(anode chain) {
	return chain ? chain_last(chain) : NULL;
}

static anode append_block_item(anode head, anode item) {
	if (block_item_tail_stack.empty())
		block_item_tail_stack.push_back(NULL);
	anode &tail = block_item_tail_stack.back();
	if (!head) {
		tail = chain_last_or_null(item);
		return item;
	}
	if (!item)
		return head;
	if (!tail)
		tail = chain_last_or_null(head);
	ANODE_CHAIN(tail) = item;
	tail = chain_last_or_null(item);
	return head;
}

extern "C" void yyerror(char const *s);
extern "C" void check(const char *msg, ...){
	return;
	va_list vp;
	char *buf = NULL;
	va_start(vp, msg);

	vprintf(msg, vp);
	puts("");

	va_end(vp);
}

#define YYERROR1 { yyerror("syntax error"); YERROR;}
%}


%union {
    long long num;
    double fnum;
    char* id;
    long lhook;
    std::string *str;
    std::vector<std::string> *parameter;
    anode		ast_node;
    anode		ast_args;
    anode		ast_declarator;
    anode		ast_declaration;
    anode		ast_type;
    anode		ast_qual;
    anode 		ast_expr_list;
    anode 		ast_list;
    const lightc::Type *type_ptr;
}
%token CONSTANT SIZEOF
%token PTR_OP INC_OP DEC_OP LEFT_OP RIGHT_OP LE_OP GE_OP EQ_OP NE_OP
%token AND_OP OR_OP MUL_ASSIGN DIV_ASSIGN MOD_ASSIGN ADD_ASSIGN
%token SUB_ASSIGN LEFT_ASSIGN RIGHT_ASSIGN AND_ASSIGN
%token XOR_ASSIGN OR_ASSIGN
%token <id> TYPE_NAME

%token LEFT_BRACE RIGHT_BRACE

%token TYPEDEF EXTERN STATIC AUTO REGISTER INLINE RESTRICT
%token CHAR SHORT INT LONG SIGNED UNSIGNED FLOAT DOUBLE CONST VOLATILE VOID
%token BOOL COMPLEX IMAGINARY
%token STRUCT UNION ENUM ELLIPSIS
%token TYPEOF
%token ATTRIBUTE
%token ASM
%token NORETURN STATIC_ASSERT THREAD_LOCAL ATOMIC
%token BUILTIN_OFFSETOF
%token BUILTIN_VA_ARG

%token CASE DEFAULT IF ELSE SWITCH WHILE DO FOR GOTO CONTINUE BREAK RETURN_ID
%token ASSIGN

%start translation_unit

%token <num> CONSTANT_INT
%token <fnum> CONSTANT_FLOAT
%token <id> IDENTIFIER
%token <id> STRING_LITERAL

%type <id> asm_string
%type <id> string_concat


%type <num> assignment_operator
%type <num> struct_or_union
%type <ast_node> 	external_declaration
%type <ast_node> 	function_definition
%type <ast_node> 	declarator
%type <ast_declarator> 	direct_declarator
%type <num> 		pointer
%type <num>		abstract_declarator
%type <ast_args>   	parameter_type_list
%type <ast_args>   	parameter_list
%type <ast_declaration>	parameter_declaration
%type <ast_node>    compound_statement 

%type <ast_node>    primary_expression
%type <ast_node>    postfix_expression 
%type <ast_node>    argument_expression_list 
%type <ast_node>    unary_expression 
%type <ast_node>    cast_expression 
%type <ast_node>    multiplicative_expression
%type <ast_node>    additive_expression
%type <ast_node>    shift_expression
%type <ast_node>    relational_expression
%type <ast_node>    equality_expression
%type <ast_node>    and_expression
%type <ast_node>    exclusive_or_expression
%type <ast_node>    inclusive_or_expression
%type <ast_node>    logical_and_expression
%type <ast_node>    logical_or_expression
%type <ast_node>    conditional_expression
%type <ast_node>    assignment_expression
%type <ast_node>    expression
%type <ast_node>    constant_expression

%type <ast_declarator> init_declarator
%type <ast_list> init_declarator_list

%type <ast_node>    initializer
%type <ast_node>    initializer_list
%type <ast_node>    statement
%type <ast_node>    labeled_statement
%type <ast_node>    selection_statement
%type <ast_node>    iteration_statement
%type <ast_node>    expression_statement
%type <ast_node>    jump_statement
%type <ast_node>    asm_statement
%type <ast_node>    block_item
%type <ast_expr_list>    block_item_list

%type <ast_declaration>    declaration
%type <type_ptr>	declaration_specifiers
%type <type_ptr>	type_specifier
%type <type_ptr>	struct_or_union_specifier
%type <type_ptr>	specifier_qualifier_list
%type <type_ptr>	enum_specifier
%type <ast_node>	struct_declaration
%type <ast_node>	struct_declarator_list
%type <ast_node>	struct_declarator
%type <ast_node>	struct_declaration_list
%type <ast_qual>	type_qualifier
%type <ast_qual>	type_qualifier_list
%type <type_ptr>	type_name
%expect 37
%{

/* something help parsing */
anode global_space;
static anode _pending_func_params = NULL;

static anode lookup_name(const char *name){
	return g_symbol_table->lookup(name);
}
static anode lookup_name_current_bb(const char *name){
	return g_symbol_table->lookup_current(name);
}
// Register a GCC built-in function in the symbol table
static void register_builtin(const char *name, const lightc::Type *ret_ty) {
	anode_decl *fn = new anode_decl();
	fn->code = FUNCTION_DECL;
	fn->name = new anode_identifier(name);
	// Create a variadic function type (accepts any arguments)
	std::vector<const lightc::Type*> no_params;
	fn->type = g_type_ctx->get_function_type(ret_ty, no_params, true);
	fn->initial = NULL;
	g_symbol_table->declare((anode)fn);
}

void c_parse_init(void){

	global_space = new anode_decl();

	// Initialize SymbolTable and TypeBuilder
	g_symbol_table = new SymbolTable();
	g_symbol_table->push_scope();
	g_type_builder = new TypeBuilder(g_type_ctx);

	// GCC built-in type aliases (x86-64)
	g_symbol_table->register_typedef("__SIZE_TYPE__", g_type_ctx->ulong_ty);
	g_symbol_table->register_typedef("__INTPTR_TYPE__", g_type_ctx->long_ty);
	g_symbol_table->register_typedef("__UINTPTR_TYPE__", g_type_ctx->ulong_ty);

	// GCC/glibc extension types (needed for system headers without -nostdinc)
	g_symbol_table->register_typedef("_Float128", g_type_ctx->double_ty);
	g_symbol_table->register_typedef("_Float64", g_type_ctx->double_ty);
	g_symbol_table->register_typedef("_Float32", g_type_ctx->float_ty);
	g_symbol_table->register_typedef("_Float64x", g_type_ctx->double_ty);
	g_symbol_table->register_typedef("_Float32x", g_type_ctx->double_ty);
	g_symbol_table->register_typedef("__int128", g_type_ctx->long_ty);
	g_symbol_table->register_typedef("__int128_t", g_type_ctx->long_ty);
	g_symbol_table->register_typedef("__uint128_t", g_type_ctx->ulong_ty);

	// GCC built-in functions
	const lightc::Type *voidptr = g_type_ctx->get_pointer_type(g_type_ctx->void_ty);
	register_builtin("__builtin_expect", g_type_ctx->long_ty);
	register_builtin("__builtin_constant_p", g_type_ctx->int_ty);
	register_builtin("__builtin_bswap16", g_type_ctx->ushort_ty);
	register_builtin("__builtin_bswap32", g_type_ctx->uint_ty);
	register_builtin("__builtin_bswap64", g_type_ctx->ulong_ty);
	register_builtin("__builtin_ffs", g_type_ctx->int_ty);
	register_builtin("__builtin_ffsl", g_type_ctx->int_ty);
	register_builtin("__builtin_ffsll", g_type_ctx->int_ty);
	register_builtin("__builtin_popcount", g_type_ctx->int_ty);
	register_builtin("__builtin_popcountl", g_type_ctx->int_ty);
	register_builtin("__builtin_popcountll", g_type_ctx->int_ty);
	register_builtin("__builtin_parity", g_type_ctx->int_ty);
	register_builtin("__builtin_parityl", g_type_ctx->int_ty);
	register_builtin("__builtin_parityll", g_type_ctx->int_ty);
	register_builtin("__builtin_ia32_crc32qi", g_type_ctx->uint_ty);
	register_builtin("__builtin_clz", g_type_ctx->uint_ty);
	register_builtin("__builtin_clzl", g_type_ctx->ulong_ty);
	register_builtin("__builtin_clzll", g_type_ctx->ulong_ty);
	register_builtin("__builtin_ctz", g_type_ctx->uint_ty);
	register_builtin("__builtin_ctzl", g_type_ctx->ulong_ty);
	register_builtin("__builtin_ctzll", g_type_ctx->ulong_ty);
	register_builtin("__builtin_frame_address", voidptr);
	register_builtin("__builtin_return_address", voidptr);
	register_builtin("__builtin_unreachable", g_type_ctx->void_ty);
	register_builtin("__builtin_trap", g_type_ctx->void_ty);
	register_builtin("__builtin_abort", g_type_ctx->void_ty);
	register_builtin("__builtin_abs", g_type_ctx->int_ty);
	register_builtin("__builtin_malloc", voidptr);
	register_builtin("__builtin_free", g_type_ctx->void_ty);
	register_builtin("__builtin_memcpy", voidptr);
	register_builtin("__builtin_memset", voidptr);
	register_builtin("__builtin_strcmp", g_type_ctx->int_ty);
	register_builtin("__builtin_strlen", g_type_ctx->ulong_ty);
	register_builtin("__builtin_offsetof", g_type_ctx->ulong_ty);
	register_builtin("__builtin_va_start", g_type_ctx->void_ty);
	register_builtin("__builtin_va_end", g_type_ctx->void_ty);
	register_builtin("__builtin_va_copy", g_type_ctx->void_ty);

	// __builtin_va_list is a typedef for va_list struct array: __va_list_tag[1]
	// When used as `va_list ap;`, ap is an array that decays to pointer
	const lightc::Type *va_list_struct = g_type_ctx->get_va_list_type();
	g_symbol_table->register_typedef("__builtin_va_list",
		g_type_ctx->get_array_type(va_list_struct, 1));

	// Standard C library functions (common subset)
	register_builtin("strlen", g_type_ctx->ulong_ty);
	register_builtin("strcmp", g_type_ctx->int_ty);
	register_builtin("strncmp", g_type_ctx->int_ty);
	register_builtin("strcpy", voidptr);
	register_builtin("strncpy", voidptr);
	register_builtin("strcat", voidptr);
	register_builtin("strncat", voidptr);
	register_builtin("strchr", voidptr);
	register_builtin("strrchr", voidptr);
	register_builtin("strstr", voidptr);
	register_builtin("memcpy", voidptr);
	register_builtin("memmove", voidptr);
	register_builtin("memset", voidptr);
	register_builtin("memcmp", g_type_ctx->int_ty);
	register_builtin("malloc", voidptr);
	register_builtin("calloc", voidptr);
	register_builtin("realloc", voidptr);
	register_builtin("free", g_type_ctx->void_ty);
	register_builtin("printf", g_type_ctx->int_ty);
	register_builtin("fprintf", g_type_ctx->int_ty);
	register_builtin("sprintf", g_type_ctx->int_ty);
	register_builtin("snprintf", g_type_ctx->int_ty);
	register_builtin("scanf", g_type_ctx->int_ty);
	register_builtin("fscanf", g_type_ctx->int_ty);
	register_builtin("sscanf", g_type_ctx->int_ty);
	register_builtin("fopen", voidptr);
	register_builtin("fclose", g_type_ctx->int_ty);
	register_builtin("fread", g_type_ctx->ulong_ty);
	register_builtin("fwrite", g_type_ctx->ulong_ty);
	register_builtin("fgets", voidptr);
	register_builtin("fputs", g_type_ctx->int_ty);
	register_builtin("puts", g_type_ctx->int_ty);
	register_builtin("getchar", g_type_ctx->int_ty);
	register_builtin("putchar", g_type_ctx->int_ty);
	register_builtin("atoi", g_type_ctx->int_ty);
	register_builtin("atol", g_type_ctx->long_ty);
	register_builtin("strtol", g_type_ctx->long_ty);
	register_builtin("strtoul", g_type_ctx->ulong_ty);
	register_builtin("abort", g_type_ctx->void_ty);
	register_builtin("exit", g_type_ctx->void_ty);
	register_builtin("getenv", voidptr);
	register_builtin("system", g_type_ctx->int_ty);
	register_builtin("perror", g_type_ctx->void_ty);
	register_builtin("mkdir", g_type_ctx->int_ty);
	register_builtin("stat", g_type_ctx->int_ty);
	register_builtin("lstat", g_type_ctx->int_ty);
	register_builtin("open", g_type_ctx->int_ty);
	register_builtin("close", g_type_ctx->int_ty);
	register_builtin("read", g_type_ctx->long_ty);
	register_builtin("write", g_type_ctx->long_ty);
	register_builtin("unlink", g_type_ctx->int_ty);
	register_builtin("rename", g_type_ctx->int_ty);
	register_builtin("mkstemp", g_type_ctx->int_ty);
	register_builtin("qsort", g_type_ctx->void_ty);
	register_builtin("bsearch", voidptr);
	register_builtin("abs", g_type_ctx->int_ty);
	register_builtin("signal", voidptr);

}
anode get_def_parse(anode id){
	return NULL;
}

// Type specifier combination tracking (delegated to TypeBuilder)
static void reset_type_specifiers() {
	if (g_type_builder) g_type_builder->reset();
}

// Typedef support (delegated to SymbolTable)
static void register_typedef(const char *name, const lightc::Type *ty) {
	g_symbol_table->register_typedef(name, ty);
}

// Create an anode_int_cst representing the size of a lightc::Type
static anode incr_step_node(const lightc::Type *ty) {
	if (ty && ty->is_pointer()) {
		auto *pt = static_cast<const lightc::PointerType*>(ty);
		return new anode_int_cst(pt->pointee()->size());
	}
	return new anode_int_cst(1);
}

static anode type_size_node(const lightc::Type *ty) {
	if (!ty) return new anode_int_cst(4);
	return new anode_int_cst(ty->size());
}

static int initializer_list_length(anode list) {
	int n = 0;
	for (anode t = list; t; t = ANODE_CHAIN(t))
		n++;
	return n;
}

static const lightc::Type *infer_compound_literal_type(const lightc::Type *ty,
						       anode init_list) {
	if (!ty || ty->is_array() || ty->is_aggregate())
		return ty;

	int n = initializer_list_length(init_list);
	if (n > 1)
		return g_type_ctx->get_array_type(ty, n);

	anode first = init_list ? ANODE_VALUE(init_list) : NULL;
	if (first && ANODE_CODE(first) == STRING_CST && ty->is_integer() && ty->size() == 1) {
		int len = ((anode_string_cst*)first)->length + 1;
		return g_type_ctx->get_array_type(ty, len);
	}
	return ty;
}

static anode build_compound_literal_expr(const lightc::Type *ty, anode init_list) {
	anode ctor = build_stmt(CONSTRUCTOR, init_list);
	anode expr = build_stmt(COMPOUND_LITERAL_EXPR, ctor);
	expr->type = infer_compound_literal_type(ty, init_list);
	ctor->type = expr->type;
	return expr;
}

%}

%%

primary_expression /* operand of a expression */
	: IDENTIFIER {
		check("(identifier %s)", $1);
		// C99 __func__: predefined identifier, type const char[]
		if (strcmp($1, "__func__") == 0 || strcmp($1, "__FUNCTION__") == 0) {
			$$ = new anode_string_cst(strdup(current_func_name));
			free($1);
			break;
		}
		anode d = lookup_name($1);
		if (d == NULL){
			anode_decl *fd = new anode_decl();
			fd->name = new anode_identifier(strdup($1));
			fd->code = FUNCTION_DECL;
			fd->type = g_type_ctx->get_function_type(g_type_ctx->int_ty, {}, true);
			g_symbol_table->declare(fd);
			d = fd;
		}
		// Enum constants (CONST_DECL): substitute with their integer value
		if (anode_code(d) == CONST_DECL) {
			$$ = decl_initial(d);
		} else {
			$$ = d;
		}
		free($1);
	}
	| CONSTANT_INT {
		check("CONSTANT_INT %d", $1);
		$$ = new anode_int_cst($1);
		int isuf = get_int_suffix();
		long long v = $1;
		if (isuf == 5)      $$->type = g_type_ctx->ulong_ty;  // ULL
		else if (isuf == 4) $$->type = ((uint64_t)v > (uint64_t)0x7FFFFFFFFFFFFFFFULL) ? g_type_ctx->ulong_ty : g_type_ctx->long_ty;  // LL — unsigned if exceeds LLONG_MAX
		else if (isuf == 3) $$->type = g_type_ctx->ulong_ty;  // UL
		else if (isuf == 2) $$->type = ((uint64_t)v > (uint64_t)0x7FFFFFFFFFFFFFFFULL) ? g_type_ctx->ulong_ty : g_type_ctx->long_ty;  // L — unsigned if exceeds LONG_MAX
		else if (isuf == 1) $$->type = g_type_ctx->uint_ty;   // U
		else if ((uint64_t)v > 0x7FFFFFFFULL) $$->type = g_type_ctx->long_ty;
		else $$->type = g_type_ctx->int_ty;
	}
	| CONSTANT_FLOAT {
		check("CONSTANT_FLOAT %g", $1);
		// is_double = true when no f/F suffix
		$$ = new anode_real_cst($1, !get_float_suffix());
	}
	| STRING_LITERAL{
		check("literal");
		$$ = new anode_string_cst($1);
		free($1);
	}
	| '(' expression ')'{
		check("括号");
		$$ = $2;
	}
	| '(' compound_statement ')' {
		$$ = $2;
	}
	| BUILTIN_OFFSETOF '(' type_name ',' IDENTIFIER ')' {
		$$ = new anode_int_cst(0);
		if ($3) {
			auto *st = dynamic_cast<const lightc::StructType*>($3);
			if (st) {
				int off = 0;
				for (auto &f : st->fields()) {
					if (strcmp(f.name.c_str(), $5) == 0) { off = f.offset; break; }
				}
				delete $$;
				$$ = new anode_int_cst(off);
			}
		}
		free($5);
	}
	| BUILTIN_VA_ARG '(' assignment_expression ',' type_name ')' {
		// __builtin_va_arg(ap, type) — create VA_ARG_EXPR with target type
		$$ = build_stmt(VA_ARG_EXPR, $3);
		if ($$) $$->type = $5;
	}
	;

postfix_expression
	: primary_expression {
		$$ = $1;
	}
	| postfix_expression '[' expression ']'{
		$$ = build_stmt(ARRAY_REF, $1, $3);
		if ($1->type && $1->type->is_array()) {
			auto *at = static_cast<const lightc::ArrayType*>($1->type);
			if (at->element()) $$->type = at->element();
		} else if ($1->type && $1->type->is_pointer()) {
			auto *pt = static_cast<const lightc::PointerType*>($1->type);
			if (pt->pointee()) $$->type = pt->pointee();
		}
	}
	| postfix_expression '(' ')' {
		$$ = build_stmt(CALL_EXPR, $1, NULL);
	}
	| postfix_expression '(' argument_expression_list ')' {
		$$ = build_stmt(CALL_EXPR, $1, $3);
	}
	| postfix_expression '.' IDENTIFIER{
		anode field = new anode_identifier($3);
		$$ = build_stmt(COMPONENT_REF, $1, field);
		if ($1->type && $1->type->is_aggregate()) {
			auto *st = static_cast<const lightc::StructType*>($1->type);
			auto *fd = st->find_field($3);
			if (fd) $$->type = fd->type;
		}
		free($3);
	}
	| postfix_expression PTR_OP IDENTIFIER{
		anode field = new anode_identifier($3);
		$$ = build_stmt(ARROW_EXPR, $1, field);
		if ($1->type && $1->type->is_pointer()) {
			auto *pt = static_cast<const lightc::PointerType*>($1->type);
			if (pt->pointee() && pt->pointee()->is_aggregate()) {
				auto *st = static_cast<const lightc::StructType*>(pt->pointee());
				auto *fd = st->find_field($3);
				if (fd) $$->type = fd->type;
			}
		}
		free($3);
	}
	| postfix_expression INC_OP{
		/* second operands should be the sizeof first operand */
		$$ = build_stmt(POSTINCREMENT_EXPR, $1, incr_step_node($1->type));
	}
	| postfix_expression DEC_OP{
		$$ = build_stmt(POSTDECREMENT_EXPR, $1, incr_step_node($1->type));
	}
	| '(' type_name ')' LEFT_BRACE initializer_list RIGHT_BRACE {
		$$ = build_compound_literal_expr($2, $5);
	}
	| '(' type_name ')' LEFT_BRACE initializer_list ',' RIGHT_BRACE {
		$$ = build_compound_literal_expr($2, $5);
	}
	;

argument_expression_list
	: assignment_expression {
		$$ = build_list(NULL, $1);
	}
	| argument_expression_list ',' assignment_expression {
		$$ = chain_cat($1, build_list(NULL, $3));
	}
	;

unary_expression
	: postfix_expression{
		$$ = $1;
	}
	| INC_OP unary_expression{
		$$ = build_stmt(PREINCREMENT_EXPR, $2, incr_step_node($2->type));
	}
	| DEC_OP unary_expression{
		$$ = build_stmt(PREDECREMENT_EXPR, $2, incr_step_node($2->type));
	}
	| '&' cast_expression {
		$$ = build_stmt(ADDR_EXPR, $2);
	}
	| '*' cast_expression {
		$$ = build_stmt(INDIRECT_REF, $2);
		if ($2->type && $2->type->is_pointer()) {
			auto *pt = static_cast<const lightc::PointerType*>($2->type);
			if (pt->pointee()) $$->type = pt->pointee();
		}
	}
	| '-' cast_expression {
		$$ = build_stmt(NEGATE_EXPR, $2);
	}
	| '+' cast_expression {
		$$ = $2;
	}
	| '~' cast_expression {
		$$ = build_stmt(BIT_NOT_EXPR, $2);
	}
	| '!' cast_expression {
		$$ = build_stmt(TRUTH_NOT_EXPR, $2);
	}
	| SIZEOF unary_expression{
		$$ = type_size_node($2 ? $2->type : NULL);
	}
	| SIZEOF '(' type_name ')'{
		$$ = type_size_node($3);
	}
	| SIZEOF '(' type_name ')' '{' initializer_list '}'{
		// sizeof of compound literal: sizeof((type){init})
		$$ = type_size_node($3);
	}
	| SIZEOF '(' type_name ')' '{' initializer_list ',' '}'{
		$$ = type_size_node($3);
	}
	;

cast_expression
	: unary_expression{
		$$ = $1;
	}
	| '(' type_name ')' cast_expression{
		// Create a CONVERT_EXPR node for type casting
		$$ = build_stmt(CONVERT_EXPR, $4);
		$$->type = $2;  // $2 is directly const lightc::Type*
	}
	;

multiplicative_expression
	: cast_expression{
		$$ = $1;
	}
	| multiplicative_expression '*' cast_expression {
		//$$ = new AST_bin('*', $1, $3);
		$$ = build_stmt(MULT_EXPR, $1, $3);
	}
	| multiplicative_expression '/' cast_expression {
		//$$ = new AST_bin('/', $1, $3);
		$$ = build_stmt(TRUNC_DIV_EXPR, $1, $3);
	}
	| multiplicative_expression '%' cast_expression {
		//$$ = new AST_bin('%', $1, $3);
		$$ = build_stmt(TRUNC_MOD_EXPR, $1, $3);
	}
	;

additive_expression
	: multiplicative_expression{
		$$ = $1;
	}
	| additive_expression '+' multiplicative_expression {
		$$ = build_stmt(PLUS_EXPR, $1, $3);
	}
	| additive_expression '-' multiplicative_expression {
		$$ = build_stmt(MINUS_EXPR, $1, $3);
	}
	;

shift_expression
	: additive_expression{
		$$ = $1;
	}
	| shift_expression LEFT_OP additive_expression{
		$$ = build_stmt(LSHIFT_EXPR, $1, $3);
	}
	| shift_expression RIGHT_OP additive_expression{
		$$ = build_stmt(RSHIFT_EXPR, $1, $3);
	}
	;

relational_expression
	: shift_expression{
		$$ = $1;
	}
	| relational_expression '<' shift_expression{
		$$ = build_stmt(LT_EXPR, $1, $3);
	}
	| relational_expression '>' shift_expression{
		$$ = build_stmt(GT_EXPR, $1, $3);
	}
	| relational_expression LE_OP shift_expression{
		$$ = build_stmt(LE_EXPR, $1, $3);
	}
	| relational_expression GE_OP shift_expression{
		$$ = build_stmt(GE_EXPR, $1, $3);
	}
	;

equality_expression
	: relational_expression{
		$$ = $1;
	}
	| equality_expression EQ_OP relational_expression{
		$$ = build_stmt(EQ_EXPR, $1, $3);
	}
	| equality_expression NE_OP relational_expression{
		$$ = build_stmt(NE_EXPR, $1, $3);
	}
	;

and_expression
	: equality_expression{
		$$ = $1;
	}
	| and_expression '&' equality_expression{
		$$ = build_stmt(BIT_AND_EXPR, $1, $3);
	}
	;

exclusive_or_expression
	: and_expression{
		$$ = $1;
	}
	| exclusive_or_expression '^' and_expression{
		$$ = build_stmt(BIT_XOR_EXPR, $1, $3);
	}
	;

inclusive_or_expression
	: exclusive_or_expression{
		$$ = $1;
	}
	| inclusive_or_expression '|' exclusive_or_expression{
		$$ = build_stmt(BIT_IOR_EXPR, $1, $3);
	}
	;

logical_and_expression
	: inclusive_or_expression{
		$$ = $1;
	}
	| logical_and_expression AND_OP inclusive_or_expression{
		$$ = build_stmt(TRUTH_ANDIF_EXPR, $1, $3);
	}
	;

logical_or_expression
	: logical_and_expression{
		$$ = $1;
	}
	| logical_or_expression OR_OP logical_and_expression{
		$$ = build_stmt(TRUTH_ORIF_EXPR, $1, $3);
	}
	;

conditional_expression
	: logical_or_expression {
		$$ = $1;
	}
	| logical_or_expression '?' expression ':' conditional_expression{
		$$ = build_stmt(COND_EXPR, $1, $3, $5);
	}
	| logical_or_expression '?' ':' conditional_expression{
		$$ = build_stmt(COND_EXPR, $1, $1, $4);
	}
	;

assignment_expression
	: conditional_expression {
		check("赋值expr");
		$$ = $1;
	}
	| unary_expression assignment_operator assignment_expression {
		check("赋值表达式");
		if ($2 == '=') {
			$$ = build_stmt(MODIFY_EXPR, $1, $3);
		} else {
			// Compound assignment: x op= y  →  x = x op y
			int op;
			switch ($2) {
			case MUL_ASSIGN: op = MULT_EXPR; break;
			case DIV_ASSIGN: op = TRUNC_DIV_EXPR; break;
			case MOD_ASSIGN: op = TRUNC_MOD_EXPR; break;
			case ADD_ASSIGN: op = PLUS_EXPR; break;
			case SUB_ASSIGN: op = MINUS_EXPR; break;
			case LEFT_ASSIGN: op = LSHIFT_EXPR; break;
			case RIGHT_ASSIGN: op = RSHIFT_EXPR; break;
			case AND_ASSIGN: op = BIT_AND_EXPR; break;
			case XOR_ASSIGN: op = BIT_XOR_EXPR; break;
			case OR_ASSIGN: op = BIT_IOR_EXPR; break;
			default: op = PLUS_EXPR; break;
			}
			anode rhs = build_stmt(op, $1, $3);
			$$ = build_stmt(MODIFY_EXPR, $1, rhs);
		}
	}
	;

assignment_operator
	: ASSIGN { 
	$$ = '=';
	}
	| MUL_ASSIGN { $$ = MUL_ASSIGN; }
	| DIV_ASSIGN { $$ = DIV_ASSIGN; }
	| MOD_ASSIGN { $$ = MOD_ASSIGN; }
	| ADD_ASSIGN { $$ = ADD_ASSIGN; }
	| SUB_ASSIGN { $$ = SUB_ASSIGN; }
	| LEFT_ASSIGN { $$ = LEFT_ASSIGN; }
	| RIGHT_ASSIGN { $$ = RIGHT_ASSIGN; }
	| AND_ASSIGN { $$ = AND_ASSIGN; }
	| XOR_ASSIGN { $$ = XOR_ASSIGN; }
	| OR_ASSIGN { $$ = OR_ASSIGN; }
	;

expression
	: assignment_expression  {
		$$ = $1;

	}
	| expression ',' assignment_expression{
		$$ = build_stmt(COMPOUND_EXPR, $1, $3);
	}
	;

constant_expression
	: conditional_expression
	;

declaration
	: STATIC_ASSERT '(' constant_expression ',' STRING_LITERAL ')' ';' {
		free($5);
		$$ = NULL;
	}
	| declaration_specifiers ';' {
		g_symbol_table->set_typedef(false);
		g_symbol_table->set_extern(false);
		g_symbol_table->set_static(false);
		reset_type_specifiers();
		$$ = NULL;
	}//声明前缀 类型 int 等
	| declaration_specifiers  init_declarator_list ';' {
		anode t;
		bool is_typedef_decl = g_symbol_table->is_typedef();
		bool is_extern_decl = g_symbol_table->is_extern();

		anode p = ANODE_VALUE($2);
		// $1 is now directly const lightc::Type*
		const lightc::Type *base_ty = $1;
		if (base_ty) {
			int depth = ((anode_decl*)p)->pointer_depth;
			const lightc::Type *ty = base_ty;
			for (int i = 0; i < depth; i++)
				ty = g_type_ctx->get_pointer_type(ty);
			auto &dims = ((anode_decl*)p)->array_dims;
			if (!dims.empty()) {
				for (int i = dims.size() - 1; i >= 0; i--)
					ty = g_type_ctx->get_array_type(ty, dims[i]);
			} else {
				int alen = ((anode_decl*)p)->array_length;
				if (alen != 0)
					ty = g_type_ctx->get_array_type(ty, alen);
			}
			// For function declarations, create a FunctionType
			if (ANODE_CODE(p) == FUNCTION_DECL) {
				std::vector<const lightc::Type*> param_types;
				bool is_variadic = false;
				anode parms = ((anode_decl*)p)->initial;  // stashed in build_func_decl
				for (anode pr = parms; pr; pr = ANODE_CHAIN(pr)) {
					anode val = ANODE_VALUE(pr);
					if (!val) {
						// NULL sentinel marks variadic
						is_variadic = true;
						break;
					}
					if (val->type)
						param_types.push_back(val->type);
				}
				ty = g_type_ctx->get_function_type(ty, param_types, is_variadic);
			}
			p->type = ty;
		}
		// If typedef, register the name as a type alias
		if (is_typedef_decl && p->type) {
			anode decl_name_node = decl_name(p);
			if (decl_name_node)
				register_typedef(IDENTIFIER_POINTER(decl_name_node), p->type);
		}
		// Mark extern declarations
		if (is_extern_decl && ANODE_CODE(p) == VAR_DECL) {
			((anode_decl*)p)->external_flag = 1;
		}
		if (!is_typedef_decl)
			push_decl(p);

		for (t = ANODE_CHAIN($2); t; t = ANODE_CHAIN(t)){
			anode d = ANODE_VALUE(t);

			if (base_ty) {
				int depth = ((anode_decl*)d)->pointer_depth;
				const lightc::Type *ty = base_ty;
				for (int i = 0; i < depth; i++)
					ty = g_type_ctx->get_pointer_type(ty);
				auto &dims2 = ((anode_decl*)d)->array_dims;
				if (!dims2.empty()) {
					for (int i = dims2.size() - 1; i >= 0; i--)
						ty = g_type_ctx->get_array_type(ty, dims2[i]);
				} else {
					int alen = ((anode_decl*)d)->array_length;
					if (alen != 0)
						ty = g_type_ctx->get_array_type(ty, alen);
				}
				d->type = ty;
			}
			// If typedef, register the name as a type alias
			if (is_typedef_decl && d->type) {
				anode dname = decl_name(d);
				if (dname)
					register_typedef(IDENTIFIER_POINTER(dname), d->type);
			}
			if (is_extern_decl && ANODE_CODE(d) == VAR_DECL) {
				((anode_decl*)d)->external_flag = 1;
			}
			if (!is_typedef_decl)
				push_decl(d);
			ANODE_CHAIN(p) = d;
			p = d;

		}
		g_symbol_table->set_typedef(false);
		g_symbol_table->set_extern(false);
		g_symbol_table->set_static(false);
		reset_type_specifiers();

		if (is_typedef_decl || is_extern_decl) {
			// typedef and extern declarations don't produce code
			$$ = NULL;
		} else {
			$$ = build_stmt(DECL_STMT, $2);
			$$->decl_outer = g_symbol_table->current_context();
		}

	} //完整声明 包含变量名 或 初值 、类型
	;


declaration_specifiers   // 各种声明类型
	: storage_class_specifier{
			$$ = NULL;
		}
	| storage_class_specifier declaration_specifiers { $$ = $2; }
	| type_specifier {
		/* int var 里的 int */
		$$ = $1;
		
	}//int long etc or int const
	| type_specifier declaration_specifiers {
		/* Handle compound specifiers: long long, unsigned long long, signed X */
		$$ = TypeBuilder::combine($1, $2, g_type_ctx);
	}
	| type_qualifier {
		$$ = NULL;
	}
	| type_qualifier declaration_specifiers{

		//$2->addQualifier(*$1);
		$$ = $2;

		//delete $1;
	}
	| function_specifier { $$ = NULL; }
	| function_specifier declaration_specifiers { $$ = $2; }
	| attribute_specifier { $$ = NULL; }
	| attribute_specifier declaration_specifiers { $$ = $2; }
	;

init_declarator_list	
	: init_declarator {
		$$ = build_list(NULL, $1);


	}
	| init_declarator_list ',' init_declarator{
		anode t = build_list(NULL, $3);

		$$ = chain_cat($1, t);

	}
	;

init_declarator
	: declarator  {
		$$ = $1;
		ANODE_($$, anode_decl)->initial = NULL;
		check("one declarator");

	}
	| declarator ASSIGN initializer {
		check("one declarator+assign");
		$$ = $1;
		build_stmt(INIT_EXPR, $1, $3);
		/* we will expand the INIT_EXPR in lower-step */
		ANODE_($$, anode_decl)->initial = $3;

	}
	;

storage_class_specifier
	: TYPEDEF { g_symbol_table->set_typedef(true); }
	| EXTERN { g_symbol_table->set_extern(true); }
	| STATIC { g_symbol_table->set_static(true); }
	| AUTO
	| REGISTER
	| THREAD_LOCAL
	;

type_specifier
	: VOID {
			$$ = g_type_builder->add_void();
		}
	| CHAR {
			$$ = g_type_builder->add_char();
		}
	| SHORT {
			$$ = g_type_builder->add_short();
		}
	| INT {
			$$ = g_type_builder->add_int();
		}
	| LONG {
			$$ = g_type_builder->add_long();
		}
	| FLOAT {
			$$ = g_type_builder->add_float();
		}
	| DOUBLE {
			$$ = g_type_builder->add_double();
		}
	| SIGNED {
			$$ = g_type_builder->add_signed();
		}
	| UNSIGNED {
			$$ = g_type_builder->add_unsigned();
		}
	| BOOL {
			$$ = g_type_builder->add_bool();
		}
	| COMPLEX { $$ = NULL; }
	| IMAGINARY { $$ = NULL; }
	| struct_or_union_specifier { $$ = $1; }
	| enum_specifier { $$ = $1; }
	| TYPE_NAME { $$ = g_symbol_table->lookup_typedef($1); free($1); }
	| TYPEOF '(' type_name ')' { $$ = $3; }
	| TYPEOF '(' expression ')' {
		$$ = $3 ? $3->type : g_type_ctx->int_ty;
	}
	| ATOMIC '(' type_name ')' { $$ = $3; }
	;

struct_or_union_specifier
	: struct_or_union IDENTIFIER LEFT_BRACE { g_type_builder->begin_struct(); } struct_declaration_list RIGHT_BRACE {
		// struct NAME { fields... } — create StructType with body
		const char *name = $2;
		bool is_union = ($1 == UNION);
		bool packed = get_pragma_pack() != 0;
		const lightc::StructType *st = g_type_ctx->get_struct_type(name, is_union);
		const_cast<lightc::StructType*>(st)->set_body(g_type_builder->struct_fields(), packed);
		$$ = st;
		free((void*)name);
	}
	| struct_or_union LEFT_BRACE { g_type_builder->begin_struct(); } struct_declaration_list RIGHT_BRACE {
		// anonymous struct
		bool is_union = ($1 == UNION);
		bool packed = get_pragma_pack() != 0;
		const lightc::StructType *st = g_type_ctx->get_struct_type("", is_union);
		const_cast<lightc::StructType*>(st)->set_body(g_type_builder->struct_fields(), packed);
		$$ = st;
	}
	| struct_or_union IDENTIFIER {
		// forward reference: struct NAME
		const char *name = $2;
		bool is_union = ($1 == UNION);
		const lightc::StructType *st = g_type_ctx->get_struct_type(name, is_union);
		$$ = st;
		free((void*)name);
	}
	;

struct_or_union
	: STRUCT { $$ = STRUCT; }
	| UNION { $$ = UNION; }
	;

struct_declaration_list
	: struct_declaration
	| struct_declaration_list struct_declaration
	;

struct_declaration
	: specifier_qualifier_list struct_declarator_list ';' {
		g_type_builder->add_struct_field($1, $2);
		reset_type_specifiers();
	}
	;

specifier_qualifier_list
	: type_specifier specifier_qualifier_list { $$ = TypeBuilder::combine($1, $2, g_type_ctx); }
	| type_specifier { $$ = $1; }
	| type_qualifier specifier_qualifier_list { $$ = $2; }
	| type_qualifier { $$ = NULL; }
	;

struct_declarator_list
	: struct_declarator {
		$$ = build_list(NULL, $1);
	}
	| struct_declarator_list ',' struct_declarator {
		$$ = chain_cat($1, build_list(NULL, $3));
	}
	;

struct_declarator
	: declarator
	| ':' constant_expression {
			/* Anonymous bitfield — create a dummy VAR_DECL to carry the width */
			extern anode build_decl(enum anode_code, anode, const lightc::Type*);
			anode_decl *t = new anode_decl();
			ANODE_CODE(t) = VAR_DECL;
			t->bit_field_flag = 1;
			t->name = NULL;
			anode ce = $2;
			while (ce && ANODE_CODE(ce) == CONVERT_EXPR)
				ce = ANODE_OPERAND(ce, 0);
			if (ce && ANODE_CODE(ce) == INTEGER_CST)
				t->bitfield_width = (int)((anode_int_cst*)ce)->int_cst;
			$$ = build_stmt(DECL_STMT, (anode)t);
		}
	| declarator ':' constant_expression {
		/* Mark declarator as a bitfield with the given width */
		anode d = $1;
		if (d && ANODE_CODE(d) == DECL_STMT) d = ANODE_OPERAND(d, 0);
		if (d && ANODE_CODE(d) == VAR_DECL) {
			((anode_decl*)d)->bit_field_flag = 1;
			/* Extract width from constant_expression */
			anode ce = $3;
			while (ce && ANODE_CODE(ce) == CONVERT_EXPR)
				ce = ANODE_OPERAND(ce, 0);
			if (ce && ANODE_CODE(ce) == INTEGER_CST)
				((anode_decl*)d)->bitfield_width = (int)((anode_int_cst*)ce)->int_cst;
		}
		$$ = $1;
	}
	;

enum_specifier
	: ENUM LEFT_BRACE { g_type_builder->begin_enum(); } enumerator_list optional_comma RIGHT_BRACE {
		const lightc::EnumType *et = g_type_ctx->get_enum_type("");
		const_cast<lightc::EnumType*>(et)->set_values(g_type_builder->enum_values());
		$$ = et;
	}
	| ENUM IDENTIFIER LEFT_BRACE { g_type_builder->begin_enum(); } enumerator_list optional_comma RIGHT_BRACE {
		const char *name = $2;
		const lightc::EnumType *et = g_type_ctx->get_enum_type(name);
		const_cast<lightc::EnumType*>(et)->set_values(g_type_builder->enum_values());
		$$ = et;
		free((void*)name);
	}
	| ENUM IDENTIFIER {
		const char *name = $2;
		const lightc::EnumType *et = g_type_ctx->get_enum_type(name);
		$$ = et;
		free((void*)name);
	}
	;

optional_comma
	: /* empty */
	| ','
	;

enumerator_list
	: enumerator
	| enumerator_list ',' enumerator
	;

enumerator
	: IDENTIFIER {
		g_type_builder->add_enum_value_auto($1);
		// Register enum constant in symbol table
		anode_decl *d = new anode_decl();
		d->name = new anode_identifier($1);
		d->code = CONST_DECL;
		d->initial = new anode_int_cst(g_type_builder->enum_values().back().value);
		d->type = g_type_ctx->int_ty;
		push_decl(d);
		free($1);
	}
	| IDENTIFIER ASSIGN constant_expression {
		int64_t val = 0;
		if ($3 && ANODE_CODE($3) == INTEGER_CST)
			val = ((anode_int_cst*)$3)->int_cst;
		g_type_builder->add_enum_value($1, val);
		// Register enum constant in symbol table
		anode_decl *d = new anode_decl();
		d->name = new anode_identifier($1);
		d->code = CONST_DECL;
		d->initial = new anode_int_cst(val);
		d->type = g_type_ctx->int_ty;
		push_decl(d);
		free($1);
	}
	;

type_qualifier
	: CONST{
		$$ = NULL;
	}
	| RESTRICT{
		$$ = NULL;
	}
	| VOLATILE{
		$$ = NULL;
	}
	| ATOMIC { $$ = NULL; }
	;

function_specifier
	: INLINE
	| NORETURN
	;

attribute_specifier
	: ATTRIBUTE '(' '(' attribute_list ')' ')'
	;

attribute_list
	: attribute
	| attribute_list ',' attribute
	;

attribute
	: IDENTIFIER { free($1); }
	| IDENTIFIER '(' attribute_args ')' { free($1); }
	;

attribute_args
	: /* empty */
	| attribute_arg_list
	;

attribute_arg_list
	: attribute_arg
	| attribute_arg_list ',' attribute_arg
	;

attribute_arg
	: CONSTANT_INT
	| CONSTANT
	| STRING_LITERAL { free($1); }
	| string_concat { free($1); }
	| IDENTIFIER { free($1); }
	| SIZEOF
	| CONSTANT_FLOAT
	| SIZEOF '(' attribute_arg_list ')'
	| '(' attribute_arg_list ')'
	| type_keyword_list
	;

string_concat
	: STRING_LITERAL STRING_LITERAL {
		int len1 = strlen($1), len2 = strlen($2);
		char *buf = (char*)malloc(len1 + len2 + 1);
		memcpy(buf, $1, len1);
		memcpy(buf + len1, $2, len2 + 1);
		free($1); free($2);
		$$ = buf;
	}
	| string_concat STRING_LITERAL {
		int len1 = strlen($1), len2 = strlen($2);
		char *buf = (char*)malloc(len1 + len2 + 1);
		memcpy(buf, $1, len1);
		memcpy(buf + len1, $2, len2 + 1);
		free($1); free($2);
		$$ = buf;
	}
	;

type_keyword_list
	: type_keyword
	| type_keyword_list type_keyword
	;

type_keyword
	: VOID | CHAR | SHORT | INT | LONG | FLOAT | DOUBLE | SIGNED | UNSIGNED
	| STRUCT | UNION | ENUM
	| CONST | VOLATILE | RESTRICT
	;

declarator
	: pointer direct_declarator {
		$$ = $2;
		((anode_decl*)$$)->pointer_depth = $1;
	}
	| direct_declarator {
		$$ = $1;
		((anode_decl*)$$)->pointer_depth = 0;
	}
	| pointer direct_declarator trailing_attributes {
		$$ = $2;
		((anode_decl*)$$)->pointer_depth = $1;
	}
	| direct_declarator trailing_attributes {
		$$ = $1;
		((anode_decl*)$$)->pointer_depth = 0;
	}
	;

trailing_attributes
	: attribute_specifier
	| trailing_attributes attribute_specifier
	| asm_rename
	| trailing_attributes asm_rename
	;

asm_rename
	: ASM '(' asm_string ')' { free($3); }
	;

asm_string
	: STRING_LITERAL
	| asm_string STRING_LITERAL {
		/* Concatenate adjacent string literals */
		int len1 = strlen($1);
		int len2 = strlen($2);
		char *buf = (char*)malloc(len1 + len2 + 1);
		memcpy(buf, $1, len1);
		memcpy(buf + len1, $2, len2 + 1);
		free($1);
		free($2);
		$$ = buf;
	}
	;


direct_declarator /* 代表所有声明语句中的变量 */
	: IDENTIFIER {
		anode_decl *t = new anode_decl();
		t->name = new anode_identifier($1);
		t->code = VAR_DECL;
		$$ = t;
		check("(identifier_declartor %s)", $1);
		//$$ = new anode_identifier($1);
		free($1);

	}
	| '(' declarator ')' {
		check("函数指针_declarator");
		$$ = $2;
	}/* 下面都是数组声明 */
	| direct_declarator '[' type_qualifier_list assignment_expression ']'{
		$$ = $1;
		if ($4 && ANODE_CODE($4) == INTEGER_CST) {
			int dim = ((anode_int_cst*)$4)->cst();
			((anode_decl*)$$)->array_length = dim;
			((anode_decl*)$$)->array_dims.push_back(dim);
		} else {
			((anode_decl*)$$)->array_length = -1;
			((anode_decl*)$$)->array_dims.push_back(-1);
		}
	}
	| direct_declarator '[' type_qualifier_list ']'{
		$$ = $1;
		((anode_decl*)$$)->array_length = -1;
		((anode_decl*)$$)->array_dims.push_back(-1);
	}
	| direct_declarator '[' assignment_expression ']'{
		$$ = $1;
		if ($3 && ANODE_CODE($3) == INTEGER_CST) {
			int dim = ((anode_int_cst*)$3)->cst();
			((anode_decl*)$$)->array_length = dim;
			((anode_decl*)$$)->array_dims.push_back(dim);
		} else {
			((anode_decl*)$$)->array_length = -1;
			((anode_decl*)$$)->array_dims.push_back(-1);
		}
	}
	| direct_declarator '[' STATIC type_qualifier_list assignment_expression ']'{
		$$ = $1;
		if ($5 && ANODE_CODE($5) == INTEGER_CST) {
			int dim = ((anode_int_cst*)$5)->cst();
			((anode_decl*)$$)->array_length = dim;
			((anode_decl*)$$)->array_dims.push_back(dim);
		} else {
			((anode_decl*)$$)->array_length = -1;
			((anode_decl*)$$)->array_dims.push_back(-1);
		}
	}
	| direct_declarator '[' type_qualifier_list STATIC assignment_expression ']'{
		$$ = $1;
		if ($5 && ANODE_CODE($5) == INTEGER_CST) {
			int dim = ((anode_int_cst*)$5)->cst();
			((anode_decl*)$$)->array_length = dim;
			((anode_decl*)$$)->array_dims.push_back(dim);
		} else {
			((anode_decl*)$$)->array_length = -1;
			((anode_decl*)$$)->array_dims.push_back(-1);
		}
	}
	| direct_declarator '[' type_qualifier_list '*' ']'{
		$$ = $1;
		((anode_decl*)$$)->array_length = -1;
		((anode_decl*)$$)->array_dims.push_back(-1);
	}
	| direct_declarator '[' '*' ']'{check("1");}
	| direct_declarator '[' ']'{
		$$ = $1;
		((anode_decl*)$$)->array_length = -1;
		((anode_decl*)$$)->array_dims.push_back(-1);
	}
	| direct_declarator '(' parameter_type_list ')' {
		check("函数_declarator");
		$$ = build_func_decl($1, $3);
	
		// AST_proto 复杂添加符号表
		//$$ = new AST_proto($1->get_name(),$3->get_args());
		//$$->context = $3->context;

	
	}
	| direct_declarator '(' identifier_list ')'{check("1");}
	| direct_declarator '(' ')'{
		$$ = build_func_decl($1, NULL);
	}
	;

pointer
	: '*' { $$ = 1; }
	| '*' type_qualifier_list { $$ = 1; }
	| '*' pointer { $$ = 1 + $2; }
	| '*' type_qualifier_list pointer { $$ = 1 + $3; }
	;

type_qualifier_list
	: type_qualifier{
		$$ = $1;
	}
	| type_qualifier_list type_qualifier{
		/*
			Only Support Last One Qualifier
		*/
		$$ = $2;
	}
	;


parameter_type_list
	: parameter_list {
		$$ = $1;
	}
	| parameter_list ',' ELLIPSIS {
		// Append NULL sentinel to mark variadic
		$$ = chain_cat($1, anode_cons(NULL, NULL, NULL));
	}
	;

parameter_list
	: parameter_declaration {
	check("Push SymbolTable 函数参数>>>");
		$$ = build_list(NULL, $1);

	}

	| parameter_list ',' parameter_declaration{
		$$ = chain_cat($1, build_list(NULL, $3));
	}
	;

parameter_declaration
	: declaration_specifiers declarator{
		$$ = build_parm_decl($1, $2);
		check("参数");// 类型 + 变量
		reset_type_specifiers();
	}
	| declaration_specifiers abstract_declarator {
		// Unnamed parameter with abstract declarator
		anode_decl *d = new anode_decl();
		d->code = PARM_DECL;
		d->type = $1;
		$$ = d;
		reset_type_specifiers();
	}
	| declaration_specifiers { $$ = NULL; reset_type_specifiers(); }
	;

identifier_list
	: IDENTIFIER
	| identifier_list ',' IDENTIFIER
	;

type_name /* 去掉变量的声明，仅剩下类型信息 */
	: specifier_qualifier_list { $$ = $1; reset_type_specifiers(); }
	| specifier_qualifier_list abstract_declarator {
		const lightc::Type *ty = $1;
		for (int i = 0; i < $2; i++)
			ty = g_type_ctx->get_pointer_type(ty);
		$$ = ty;
		reset_type_specifiers();
	}
	;

abstract_declarator /* 就是* */
	: pointer { $$ = $1; }
	| direct_abstract_declarator { $$ = 0; }
	| pointer direct_abstract_declarator { $$ = $1; }
	;

direct_abstract_declarator
	: '(' abstract_declarator ')'
	| '[' ']'
	| '[' assignment_expression ']'
	| direct_abstract_declarator '[' ']'
	| direct_abstract_declarator '[' assignment_expression ']'
	| '[' '*' ']'
	| direct_abstract_declarator '[' '*' ']'
	| '(' ')'
	| '(' parameter_type_list ')'
	| direct_abstract_declarator '(' ')'
	| direct_abstract_declarator '(' parameter_type_list ')'
	;

initializer /* =的右端，或struct内的初始化 */
	: assignment_expression{
		$$ = $1;
	}
	| LEFT_BRACE initializer_list RIGHT_BRACE {
		anode ctor = build_stmt(CONSTRUCTOR, $2);
		$$ = ctor;
	}
	| LEFT_BRACE initializer_list ',' RIGHT_BRACE {
		anode ctor = build_stmt(CONSTRUCTOR, $2);
		$$ = ctor;
	}
	;

initializer_list
	: initializer {
		$$ = build_list(NULL, $1);
	}
	| designation initializer {
		$$ = build_list(NULL, $2);
	}
	| initializer_list ',' initializer {
		$$ = chain_cat($1, build_list(NULL, $3));
	}
	| initializer_list ',' designation initializer {
		$$ = chain_cat($1, build_list(NULL, $4));
	}
	;

designation
	: designator_list ASSIGN
	;

designator_list
	: designator
	| designator_list designator
	;

designator 
	: '[' constant_expression ']'
	| '.' IDENTIFIER /* C++ 已经废弃了这种.name = xx的赋值方式 */
	;

statement
	: labeled_statement  {check("块_标签"); $$ = $1;}
	| compound_statement {
		check("块_{");
		$$ = $1;
	}
	| expression_statement {check("块_表达式");
		$$ = $1;
	}
	| selection_statement  {
		check("块_选择IF/SWITCH");
		$$ = $1;
	}
	| iteration_statement  {check("块_循环"); $$ = $1;}
	| jump_statement  {check("块_跳转"); $$ = $1;}
	| asm_statement {check("块_asm"); $$ = $1;}
	;

labeled_statement
	: IDENTIFIER ':' statement
		{
			$$ = build_stmt(LABEL_EXPR, (anode)strdup($1));
			ANODE_CHAIN($$) = $3;
		}
	| CASE constant_expression ':' statement
		{ $$ = build_stmt(CASE_LABEL, $2, $4, NULL); }
	| DEFAULT ':' statement
		{ $$ = build_stmt(CASE_LABEL, NULL, $3, NULL); }
	;

compound_statement
	: LEFT_BRACE RIGHT_BRACE{
		check(" { }");
		$$ = build_stmt(COMPOUND_STMT, NULL);
	}
	| LEFT_BRACE
	{
		g_symbol_table->push_scope();
		block_item_tail_stack.push_back(NULL);
		// Push pending function parameters into the new scope
		if (_pending_func_params) {
			for (anode pr = _pending_func_params; pr; pr = ANODE_CHAIN(pr)) {
				anode val = ANODE_VALUE(pr);
				if (!val) break;  // variadic sentinel
				if (ANODE_CODE(val) == PARM_DECL)
					push_decl(val);
			}
			_pending_func_params = NULL;
		}
	}
	block_item_list RIGHT_BRACE {
		anode_expr *t = (anode_expr*)build_stmt(COMPOUND_STMT, $3);
		COMPOUND_DS_INTER(t) = g_symbol_table->current_context();
		g_symbol_table->pop_scope();
		/* calculate the outer decl_space that in real need */
		COMPOUND_DS_OUTER(t) = g_symbol_table->current_context();
		block_item_tail_stack.pop_back();
		$$ = t;
	}
	;

block_item_list
	: block_item  { 

		$$ = $1;
		if (!block_item_tail_stack.empty())
			block_item_tail_stack.back() = chain_last_or_null($$);
	}
	| block_item_list block_item{
		$$ = append_block_item($1, $2);
	}
	;

block_item
	: declaration  {
		check("declaraton from block_item");
		$$ = $1;
	
	}
	| statement   {
		check("statement form block_item");
		$$ =$1;

	}
	;

expression_statement
	: ';' {$$ = NULL;}
	| expression ';'  {
		check("expression");
		$$ = $1;

	}
	;

selection_statement
	: IF  '(' expression ')' statement{
		check("if then");
		$$ = build_stmt(IF_STMT, $3, $5, NULL);
	}
	| IF  '(' expression ')' statement ELSE statement{
		check("if then else");
		$$ = build_stmt(IF_STMT, $3, $5, $7);
	}
	| SWITCH '(' expression ')' statement { $$ = build_stmt(SWITCH_STMT, $3, $5, NULL); }
	;

iteration_statement
	: WHILE '(' expression ')' statement{
		$$ = build_stmt(WHILE_STMT, $3, $5);
	}
	| DO statement WHILE '(' expression ')' ';' { $$ = build_stmt(DO_STMT, $2, $5); }
	| FOR '(' expression_statement expression_statement ')' statement{
		$$ = build_stmt(FOR_STMT, $3, $4, NULL, $6);
	}
	| FOR '(' expression_statement expression_statement expression ')' statement{
		$$ = build_stmt(FOR_STMT, $3, $4, $5, $7);
	}
	| FOR '(' declaration expression_statement ')' statement{
		$$ = build_stmt(FOR_STMT, $3, $4, NULL, $6);
	}
	| FOR '(' declaration expression_statement expression ')' statement{
		$$ = build_stmt(FOR_STMT, $3, $4, $5, $7);
	}
	;

jump_statement
	: GOTO IDENTIFIER ';'
		{ $$ = build_stmt(GOTO_EXPR, $2); }
	| CONTINUE ';'
		{ $$ = new anode_expr(CONTINUE_STMT); }
	| BREAK ';'
		{ $$ = new anode_expr(BREAK_STMT); }
	| RETURN_ID ';'
		{ $$ = build_stmt(RETURN_EXPR, NULL); }
	| RETURN_ID expression ';'
		{ $$ = build_stmt(RETURN_EXPR, $2); }
	;

asm_statement
	: ASM '(' STRING_LITERAL ')' ';' {
		$$ = new anode_asm($3);
		free($3);
	}
	| ASM VOLATILE '(' STRING_LITERAL ')' ';' {
		$$ = new anode_asm($4);
		free($4);
	}
	| ASM '(' STRING_LITERAL ':' asm_operand_list ':' asm_operand_list ':' asm_clobber_list ')' ';' {
		$$ = new anode_asm($3);
		free($3);
	}
	| ASM VOLATILE '(' STRING_LITERAL ':' asm_operand_list ':' asm_operand_list ':' asm_clobber_list ')' ';' {
		$$ = new anode_asm($4);
		free($4);
	}
	| ASM '(' STRING_LITERAL ':' asm_operand_list ':' asm_operand_list ')' ';' {
		$$ = new anode_asm($3);
		free($3);
	}
	| ASM VOLATILE '(' STRING_LITERAL ':' asm_operand_list ':' asm_operand_list ')' ';' {
		$$ = new anode_asm($4);
		free($4);
	}
	| ASM '(' STRING_LITERAL ':' asm_operand_list ')' ';' {
		$$ = new anode_asm($3);
		free($3);
	}
	| ASM VOLATILE '(' STRING_LITERAL ':' asm_operand_list ')' ';' {
		$$ = new anode_asm($4);
		free($4);
	}
	;

asm_operand_list
	: asm_operand
	| asm_operand_list ',' asm_operand
	;

asm_operand
	: STRING_LITERAL '(' expression ')' { free($1); }
	| '[' IDENTIFIER ']' STRING_LITERAL '(' expression ')' { free($2); free($4); }
	;

asm_clobber_list
	: STRING_LITERAL { free($1); }
	| asm_clobber_list ',' STRING_LITERAL { free($3); }
	;

translation_unit	/*  everything starts here  */
	: {check("empty source file");}
	| external_declaration {
		top_ast_node = $1;
		check("finish all");

	}
	| translation_unit external_declaration {
		if ($2)
			top_ast_node = chain_cat(top_ast_node, $2);
		check("finish empty");
				/* parse the ast now */

//		anode t = lookup_name_current_bb("hello");

//		anode id = get_declspace_identifier(t);
		

	}
	;

external_declaration
	: function_definition

	| declaration { $$ = $1; }

	;

function_definition
	: declaration_specifiers declarator declaration_list compound_statement{
		check("function_define_legacy");
		$$ = NULL;
	}
	| declaration_specifiers declarator {
		// Mid-rule action: set function type and stash params for compound_statement
		anode fn = $2;
		const lightc::Type *ret_ty = $1;
		// Apply pointer depth from declarator to return type
		if (fn && ANODE_CODE(fn) == FUNCTION_DECL && ret_ty) {
			int pd = ((anode_decl*)fn)->pointer_depth;
			for (int i = 0; i < pd; i++)
				ret_ty = g_type_ctx->get_pointer_type(ret_ty);
		}
		if (fn && ANODE_CODE(fn) == FUNCTION_DECL && ret_ty) {
			std::vector<const lightc::Type*> param_types;
			bool is_variadic = false;
			anode parms = ((anode_decl*)fn)->initial;
			for (anode pr = parms; pr; pr = ANODE_CHAIN(pr)) {
				anode val = ANODE_VALUE(pr);
				if (!val) { is_variadic = true; break; }
				if (val->type) param_types.push_back(val->type);
			}
			fn->type = g_type_ctx->get_function_type(ret_ty, param_types, is_variadic);
			fn->static_flag = g_symbol_table->is_static() ? 1 : 0;
		}
		push_decl(fn);
		_pending_func_params = (fn && ANODE_CODE(fn) == FUNCTION_DECL)
			? ((anode_decl*)fn)->initial : NULL;
		// Track current function name for __func__
		if (fn && ANODE_CODE(fn) == FUNCTION_DECL) {
			anode nm = decl_name(fn);
			if (nm && anode_code(nm) == IDENTIFIER_NODE)
				current_func_name = IDENTIFIER_POINTER(nm);
		}
	} compound_statement{
		check("function_define");
		// Store function name and params on the COMPOUND_STMT for codegen
		anode fn = $2;
		if (fn && ANODE_CODE(fn) == FUNCTION_DECL && $4) {
			anode name_node = decl_name(fn);
			if (name_node && anode_code(name_node) == IDENTIFIER_NODE) {
				((anode_expr*)$4)->func_name_ = IDENTIFIER_POINTER(name_node);
			}
			((anode_expr*)$4)->func_params_ = ((anode_decl*)fn)->initial;
			if (fn->type && fn->type->is_function()) {
				auto *ft = static_cast<const lightc::FunctionType*>(fn->type);
				((anode_expr*)$4)->func_ret_type_ = ft->return_type();
				((anode_expr*)$4)->func_is_variadic_ = ft->is_variadic();
			}
			$4->static_flag = fn->static_flag;
		}
		g_symbol_table->set_typedef(false);
		g_symbol_table->set_extern(false);
		g_symbol_table->set_static(false);
		reset_type_specifiers();
		$$ = $4;
	}
	;

declaration_list
	: declaration
	| declaration_list declaration
	;


%%



extern "C"{

}
