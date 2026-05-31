D                       [0-9]
L                       [a-zA-Z_]
H                       [a-fA-F0-9]
E                       [Ee][+-]?{D}+
P                       [Pp][+-]?{D}+
FS                      (f|F|l|L)
IS                      ((u|U)|(u|U)?(l|L|ll|LL)|(l|L|ll|LL)(u|U))

%option yylineno

%{
#include <stdio.h>
#include <iostream>
#include <string>
#include <vector>
#include "anode.h"
#include "symbol_table.h"
#include "parse.hh"
#include "lexer.h"


void count(void);
void comment(void);
int column = 0;
int line = 1;
static int _float_suffix = 0;  // set by lexer, exposed via get_float_suffix()
static int _int_suffix = 0;  // 0=none, 1=U, 2=L, 3=UL, 4=LL, 5=ULL
extern "C" int get_float_suffix() { return _float_suffix; }
extern "C" int get_int_suffix() { return _int_suffix; }

static void parse_int_suffix(const char *text) {
    const char *p = text;
    while (*p && ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F') || *p == 'x' || *p == 'X')) p++;
    int has_u = 0, long_count = 0;
    while (*p) {
        if (*p == 'u' || *p == 'U') has_u = 1;
        else if (*p == 'l' || *p == 'L') long_count++;
        p++;
    }
    if (has_u && long_count >= 2) _int_suffix = 5;      // ULL
    else if (!has_u && long_count >= 2) _int_suffix = 4; // LL
    else if (has_u && long_count == 1) _int_suffix = 3;  // UL
    else if (!has_u && long_count == 1) _int_suffix = 2; // L
    else if (has_u) _int_suffix = 1;                     // U
    else _int_suffix = 0;                                // none
}
#define LINE_LEN 8192
char line_buf[LINE_LEN+1];
int line_len = 0;

// Track #pragma pack(...) state. csmith wraps packed structs with
// #pragma pack(push) ... #pragma pack(1) ... #pragma pack(pop).
// A nonzero g_pragma_pack means subsequent struct definitions are packed.
int g_pragma_pack = 0;
#define PRAGMA_STACK_MAX 32
static int g_pragma_pack_stack[PRAGMA_STACK_MAX];
static int g_pragma_pack_sp = 0;

extern "C" int get_pragma_pack(void) { return g_pragma_pack; }

static void handle_pragma(const char *text) {
    // Look for "pragma pack"
    const char *p = strstr(text, "pragma");
    if (!p) return;
    p += 6;
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "pack", 4) != 0) return;
    p += 4;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '(') return;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "push", 4) == 0) {
        if (g_pragma_pack_sp < PRAGMA_STACK_MAX)
            g_pragma_pack_stack[g_pragma_pack_sp++] = g_pragma_pack;
        p += 4;
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (*p >= '0' && *p <= '9') g_pragma_pack = atoi(p);
    } else if (strncmp(p, "pop", 3) == 0) {
        if (g_pragma_pack_sp > 0) g_pragma_pack = g_pragma_pack_stack[--g_pragma_pack_sp];
        else g_pragma_pack = 0;
    } else if (*p >= '0' && *p <= '9') {
        g_pragma_pack = atoi(p);
    } else if (*p == ')') {
        g_pragma_pack = 0;
    }
}

%}

%%
"/*"                    { comment(); }
"//"[^\n]*              { /* consume //-comment */ }

"#"[^\n]*                { count(); handle_pragma(yytext); /* skip preprocessor directives */ }


"__asm"                 { count(); return(ASM); }
"__asm__"               { count(); return(ASM); }
"__attribute__"         { count(); return(ATTRIBUTE); }
"__extension__"         { count(); /* ignored */ }
"asm"                   { count(); return(ASM); }
"auto"                  { count(); return(AUTO); }
"_Bool"                 { count(); return(BOOL); }
"break"                 { count(); return(BREAK); }
"case"                  { count(); return(CASE); }
"char"                  { count(); return(CHAR);}
"_Complex"              { count(); return(COMPLEX); }
"const"                 { count(); return(CONST); }
"continue"              { count(); return(CONTINUE); }
"default"               { count(); return(DEFAULT); }
"do"                    { count(); return(DO); }
"double"                { count(); return(DOUBLE); }
"else"                  { count(); return(ELSE); }
"enum"                  { count(); return(ENUM); }
"extern"                { count(); return(EXTERN); }
"float"                 { count(); return(FLOAT); }
"for"                   { count(); return(FOR); }
"goto"                  { count(); return(GOTO); }
"if"                    { count(); return(IF); }
"_Imaginary"            { count(); return(IMAGINARY); }
"inline"                { count(); return(INLINE); }
"__inline"              { count(); return(INLINE); }
"__inline__"            { count(); return(INLINE); }
"int"                   { count(); return(INT); }
"long"                  { count(); return(LONG); }
"register"              { count(); return(REGISTER); }
"restrict"              { count(); return(RESTRICT); }
"__restrict"            { count(); return(RESTRICT); }
"__restrict__"          { count(); return(RESTRICT); }
"return"                { count(); return(RETURN_ID); }
"short"                 { count(); return(SHORT); }
"signed"                { count(); return(SIGNED); }
"sizeof"                { count(); return(SIZEOF); }
"__alignof"             { count(); return(SIZEOF); }
"__alignof__"           { count(); return(SIZEOF); }
"_Alignof"              { count(); return(SIZEOF); }
"static"                { count(); return(STATIC); }
"struct"                { count(); return(STRUCT); }
"switch"                { count(); return(SWITCH); }
"typeof"                { count(); return(TYPEOF); }
"__typeof__"            { count(); return(TYPEOF); }
"typedef"               { count(); return(TYPEDEF); }
"union"                 { count(); return(UNION); }
"unsigned"              { count(); return(UNSIGNED); }
"void"                  { count(); return(VOID); }
"volatile"              { count(); return(VOLATILE); }
"__volatile__"          { count(); return(VOLATILE); }
"_Noreturn"              { count(); return(NORETURN); }
"_Static_assert"         { count(); return(STATIC_ASSERT); }
"_Thread_local"          { count(); return(THREAD_LOCAL); }
"_Atomic"                { count(); return(ATOMIC); }
"__builtin_va_list"      { count();
                                yylval.id = strdup(yytext);
                                if (g_symbol_table && g_symbol_table->is_typedef_name(yytext))
                                        return(TYPE_NAME);
                                return(IDENTIFIER);
                        }
"__builtin_offsetof"     { count(); return(BUILTIN_OFFSETOF); }
"__builtin_va_arg"       { count(); return(BUILTIN_VA_ARG); }
"while"                 { count(); return(WHILE); }

{L}({L}|{D})*           { count();
                                yylval.id = strdup(yytext);
                                // Check if this identifier is a typedef name
                                if (g_symbol_table && g_symbol_table->is_typedef_name(yytext))
                                        return(TYPE_NAME);
                                return(IDENTIFIER);
                        }
0[xX]{H}+{IS}?          { count(); parse_int_suffix(yytext); yylval.num = strtoull(yytext, NULL, 16); return(CONSTANT_INT); }
0{D}+{IS}?              { count(); parse_int_suffix(yytext); yylval.num = strtoll(yytext, NULL, 8); return(CONSTANT_INT); }
{D}+{IS}?               { count();
				parse_int_suffix(yytext); yylval.num = strtoull(yytext, NULL, 10);
                                return(CONSTANT_INT);
                        }
L?'(\\.|[^\\'\n])+'     { count();
                                /* Parse character constant value */
                                const char *s = yytext;
                                if (*s == 'L') s++;
                                s++; /* skip opening quote */
                                if (*s == '\\') {
                                    s++;
                                    switch (*s) {
                                        case 'n':  yylval.num = '\n'; break;
                                        case 't':  yylval.num = '\t'; break;
                                        case 'r':  yylval.num = '\r'; break;
                                        case '0':  yylval.num = 0; break;
                                        case '\\': yylval.num = '\\'; break;
                                        case '\'': yylval.num = '\''; break;
                                        case 'a':  yylval.num = '\a'; break;
                                        case 'b':  yylval.num = '\b'; break;
                                        case 'f':  yylval.num = '\f'; break;
                                        case 'v':  yylval.num = '\v'; break;
                                        case 'x':  yylval.num = strtol(s+1, NULL, 16); break;
                                        default:
                                            if (*s >= '0' && *s <= '7')
                                                yylval.num = strtol(s, NULL, 8);
                                            else
                                                yylval.num = *s;
                                            break;
                                    }
                                } else {
                                    yylval.num = *s;
                                }
                                return(CONSTANT_INT);
                        }

{D}+{E}[lL]              { count(); yylval.fnum = atof(yytext); _float_suffix = 0; return(CONSTANT_FLOAT); }
{D}+{E}[fF]              { count(); yylval.fnum = atof(yytext); _float_suffix = 1; return(CONSTANT_FLOAT); }
{D}+{E}                  { count(); yylval.fnum = atof(yytext); _float_suffix = 0; return(CONSTANT_FLOAT); }
{D}*"."{D}+({E})?[fF]    { count(); yylval.fnum = atof(yytext); _float_suffix = 1; return(CONSTANT_FLOAT); }
{D}*"."{D}+({E})?[lL]    { count(); yylval.fnum = atof(yytext); _float_suffix = 0; return(CONSTANT_FLOAT); }
{D}*"."{D}+({E})?        { count(); yylval.fnum = atof(yytext); _float_suffix = 0; return(CONSTANT_FLOAT); }
{D}+"."{D}*({E})?[fF]    { count(); yylval.fnum = atof(yytext); _float_suffix = 1; return(CONSTANT_FLOAT); }
{D}+"."{D}*({E})?[lL]    { count(); yylval.fnum = atof(yytext); _float_suffix = 0; return(CONSTANT_FLOAT); }
{D}+"."{D}*({E})?        { count(); yylval.fnum = atof(yytext); _float_suffix = 0; return(CONSTANT_FLOAT); }
0[xX]{H}+{P}{FS}?               { count(); yylval.fnum = strtod(yytext, NULL); _float_suffix = 0; return(CONSTANT_FLOAT); }
0[xX]{H}*"."{H}+({P})?{FS}?     { count(); yylval.fnum = strtod(yytext, NULL); _float_suffix = 0; return(CONSTANT_FLOAT); }
0[xX]{H}+"."{H}*({P})?{FS}?     { count(); yylval.fnum = strtod(yytext, NULL); _float_suffix = 0; return(CONSTANT_FLOAT); }

L?\"(\\.|[^\\"\n])*\" 	{ count();
				yylval.id = strdup(yytext);
				return(STRING_LITERAL); }


"..."                   { count(); return(ELLIPSIS); }
">>="                   { count(); return(RIGHT_ASSIGN); }
"<<="                   { count(); return(LEFT_ASSIGN); }
"+="                    { count(); return(ADD_ASSIGN); }
"-="                    { count(); return(SUB_ASSIGN); }
"*="                    { count(); return(MUL_ASSIGN); }
"/="                    { count(); return(DIV_ASSIGN); }
"%="                    { count(); return(MOD_ASSIGN); }
"&="                    { count(); return(AND_ASSIGN); }
"^="                    { count(); return(XOR_ASSIGN); }
"|="                    { count(); return(OR_ASSIGN); }
">>"                    { count(); return(RIGHT_OP); }
"<<"                    { count(); return(LEFT_OP); }
"++"                    { count(); return(INC_OP); }
"--"                    { count(); return(DEC_OP); }
"->"                    { count(); return(PTR_OP); }
"&&"                    { count(); return(AND_OP); }
"||"                    { count(); return(OR_OP); }
"<="                    { count(); return(LE_OP); }
">="                    { count(); return(GE_OP); }
"=="                    { count(); return(EQ_OP); }
"!="                    { count(); return(NE_OP); }
";"                     { count(); return(';'); }
("{"|"<%")              { count(); return(LEFT_BRACE);/* '{' */ }
("}"|"%>")              { count(); return(RIGHT_BRACE)/* '}' */; }
","                     { count(); return(','); }
":"                     { count(); return(':'); }
"="                     { count(); //yylval.id = yytext;
                                return(ASSIGN); 
                        }
"("                     { count(); return('('); }
")"                     { count(); return(')'); }
("["|"<:")              { count(); return('['); }
("]"|":>")              { count(); return(']'); }
"."                     { count(); return('.'); }
"&"                     { count(); return('&'); }
"!"                     { count(); return('!'); }
"~"                     { count(); return('~'); }
"-"                     { count(); return('-'); }
"+"                     { count(); return('+'); }
"*"                     { count(); return('*'); }
"/"                     { count(); return('/'); }
"%"                     { count(); return('%'); }
"<"                     { count(); return('<'); }
">"                     { count(); return('>'); }
"^"                     { count(); return('^'); }
"|"                     { count(); return('|'); }
"?"                     { count(); return('?'); }

[ \t\v\n\f]             { count(); }
.                       { /* Add code to complain about unmatched characters */ }

%%



#ifdef __cplusplus
#define LEX_INPUT yyinput
#else
#define LEX_INPUT input
#endif
extern int yyinput();
extern "C" void yyerror(char const *s)
{
	fprintf(stderr, "Error: %s\n", s);
	
	fprintf(stderr, "%d:%d: %s\n", yylineno, column, line_buf);
	fprintf(stderr, "%*s\n", column, "^");
}
int yywrap(){
        return 1;
}
void count(void)
{
        int i;

        for (i = 0; yytext[i] != '\0'; i++){
                if (yytext[i] == '\n'){
                        column = 0;
			line++;
			line_len = 0;
			line_buf[line_len] = 0;
                }
                else if (yytext[i] == '\t'){
                        column += 8 - (column % 8);
                        if (line_len < LINE_LEN)
                                line_buf[line_len++] = yytext[i];
                }
                else{
                        column++;
                        if (line_len < LINE_LEN)
                                line_buf[line_len++] = yytext[i];
                }

        }
        line_buf[line_len] = 0;
#ifdef LVC_DEBUG
        ECHO;
#endif
}


void comment(void)
{
        char c, prev = 0;
        while ((c = LEX_INPUT()) != 0)      /* (EOF maps to 0) */
        {
                if (c == '/' && prev == '*')
                        return;
                prev = c;
        }
        yyerror("unterminated comment");
}
