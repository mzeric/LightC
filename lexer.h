#ifndef _LEXER_H
#define _LEXER_H
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>

extern "C" int yylex(void);
extern int yyparse(void);
extern int column;
extern "C" int get_float_suffix();  // lexer float suffix accessor
extern "C" int get_int_suffix();    // 0=none, 1=U, 2=L, 3=UL, 4=LL, 5=ULL
//char *yytext;
//size_t yyleng;
//extern "C" FILE *yyin, *yyout;
//extern "C" int yylex(void);
//extern "C" File* yyin, *yyout;

//extern void *token_value;
//extern unsigned token_leng;

#endif
