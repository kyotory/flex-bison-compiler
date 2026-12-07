%option noyywrap
%option never-interactive
%option reentrant
%option bison-bridge
%option bison-locations
%option nounput
%option noinput
%option yylineno
%option prefix="lang_"
%option header-file="lexer.h"

%top {
#include "parser.h"

/* Flex bison-bridge uses the conventional YYSTYPE/YYLTYPE names.
 * The Bison parser uses a prefixed semantic/location type, so alias
 * the scanner-facing names to the generated Bison types. */
#define YYSTYPE LANG_STYPE
#define YYLTYPE LANG_LTYPE
}

%{
#include <stdlib.h>
#include <string.h>

#include "ast.h"
#include "parser_internal.h"

#define YY_DECL int lang_lex(YYSTYPE *yylval_param, YYLTYPE *yylloc_param, yyscan_t yyscanner, struct ParseContext *context)

/*
 * Flex expands YY_USER_ACTION before each rule action. The trailing
 * semicolon is intentional: the skeleton does not append one after
 * YY_USER_ACTION, and without it `do { ... } while (0)` would be followed
 * directly by the rule's `{ ... }` action.
 */
#define YY_USER_ACTION do { \
    ParseContext *lex_context = (ParseContext *)yyget_extra(yyscanner); \
    if (lex_context == NULL) { \
        lex_context = context; \
    } \
    if (lex_context != NULL) { \
        yylloc_param->first_line = (int)lex_context->line; \
        yylloc_param->first_column = (int)lex_context->column; \
        parser_context_advance_text(lex_context, yytext, (size_t)yyleng); \
        yylloc_param->last_line = (int)lex_context->line; \
        yylloc_param->last_column = (int)lex_context->column; \
    } \
} while (0);

static char *copy_lexeme(const char *text, int length) {
    char *copy;
    size_t size;

    if (length < 0) {
        return NULL;
    }

    size = (size_t)length;
    copy = malloc(size + 1U);
    if (copy == NULL) {
        return NULL;
    }

    memcpy(copy, text, size);
    copy[size] = '\0';
    return copy;
}

%}

DIGIT       [0-9]
HEXDIGIT    [0-9A-Fa-f]
BIT         [01]
IDENT       [a-zA-Z_][a-zA-Z_0-9]*
STRING      \"([^\"\\\\]|\\.)*\"
CHARACTER   \'[^'\n]\'

%%

[ \t\r\n]+         { }

"method"           { return METHOD; }
"var"              { return VAR; }
"if"               { return IF; }
"then"             { return THEN; }
"else"             { return ELSE; }
"begin"            { return BEGIN_KW; }
"end"              { return END_KW; }
"while"            { return WHILE; }
"do"               { return DO; }
"repeat"           { return REPEAT; }
"until"            { return UNTIL; }
"break"            { return BREAK; }
"array"            { return ARRAY; }
"of"               { return OF; }
"true"             { yylval->text = copy_lexeme(yytext, yyleng); return BOOL_LITERAL; }
"false"            { yylval->text = copy_lexeme(yytext, yyleng); return BOOL_LITERAL; }
"bool"             { return BOOL_TYPE; }
"byte"             { return BYTE_TYPE; }
"int"              { return INT_TYPE; }
"uint"             { return UINT_TYPE; }
"long"             { return LONG_TYPE; }
"ulong"            { return ULONG_TYPE; }
"char"             { return CHAR_TYPE; }
"string"           { return STRING_TYPE; }

{STRING}            { yylval->text = copy_lexeme(yytext, yyleng); return STRING_LITERAL; }
{CHARACTER}         { yylval->text = copy_lexeme(yytext, yyleng); return CHAR_LITERAL; }
0[xX]{HEXDIGIT}+   { yylval->text = copy_lexeme(yytext, yyleng); return HEX_LITERAL; }
0[bB]{BIT}+        { yylval->text = copy_lexeme(yytext, yyleng); return BITS_LITERAL; }
{DIGIT}+           { yylval->text = copy_lexeme(yytext, yyleng); return DEC_LITERAL; }
{IDENT}             { yylval->text = copy_lexeme(yytext, yyleng); return IDENTIFIER; }

":="               { return ASSIGN; }
"||"               { return LOGICAL_OR; }
"&&"               { return LOGICAL_AND; }
"=="               { return EQUAL; }
"!="               { return NOT_EQUAL; }
"<="               { return LESS_EQUAL; }
">="               { return GREATER_EQUAL; }
"<<"               { return SHIFT_LEFT; }
">>"               { return SHIFT_RIGHT; }

"+"                { return '+'; }
"-"                { return '-'; }
"*"                { return '*'; }
"/"                { return '/'; }
"%"                { return '%'; }
"<"                { return '<'; }
">"                { return '>'; }
"&"                { return '&'; }
"|"                { return '|'; }
"^"                { return '^'; }
"!"                { return '!'; }
"~"                { return '~'; }
"("                { return '('; }
")"                { return ')'; }
"["                { return '['; }
"]"                { return ']'; }
","                { return ','; }
":"                { return ':'; }
";"                { return ';'; }

.                   {
                        parser_context_lex_error((ParseContext *)yyget_extra(yyscanner), yytext);
                    }

%%
