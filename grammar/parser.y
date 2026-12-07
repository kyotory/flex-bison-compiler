%code requires {
#include <stddef.h>
#include "ast.h"
#include "parser_api.h"
typedef void *yyscan_t;
typedef struct ParseContext ParseContext;
}

%{
#include <stdio.h>
#include <stdlib.h>

#include "ast.h"
#include "errors.h"
#include "parser_internal.h"

static AstNode *make_binary_node(const char *operator_text, AstNode *left, AstNode *right) {
    AstNode *node = ast_node_new(AST_BINARY, operator_text);

    if (node == NULL) {
        ast_node_free(left);
        ast_node_free(right);
        return NULL;
    }

    if (left != NULL && ast_node_add_child(node, left) != 0) {
        ast_node_free(left);
        ast_node_free(right);
        ast_node_free(node);
        return NULL;
    }

    if (right != NULL && ast_node_add_child(node, right) != 0) {
        ast_node_free(right);
        ast_node_free(node);
        return NULL;
    }

    return node;
}

static AstNode *make_unary_node(const char *operator_text, AstNode *operand) {
    AstNode *node = ast_node_new(AST_UNARY, operator_text);

    if (node == NULL) {
        ast_node_free(operand);
        return NULL;
    }

    if (operand != NULL && ast_node_add_child(node, operand) != 0) {
        ast_node_free(operand);
        ast_node_free(node);
        return NULL;
    }

    return node;
}

static AstNode *make_wrapper_node(AstKind kind, AstNode *child) {
    AstNode *node = ast_node_new(kind, NULL);

    if (node == NULL) {
        ast_node_free(child);
        return NULL;
    }

    if (child != NULL && ast_node_add_child(node, child) != 0) {
        ast_node_free(child);
        ast_node_free(node);
        return NULL;
    }

    return node;
}

static void append_children_and_free_list(AstNode *destination, AstNode *list) {
    size_t index;

    if (destination == NULL || list == NULL) {
        ast_node_free(list);
        return;
    }

    for (index = 0U; index < list->child_count; ++index) {
        AstNode *child = list->children[index];
        list->children[index] = NULL;
        if (child != NULL && ast_node_add_child(destination, child) != 0) {
            ast_node_free(child);
        }
    }

    ast_node_free(list);
}
%}

%code provides {
int lang_lex(LANG_STYPE *yylval_param, LANG_LTYPE *yylloc_param, yyscan_t yyscanner, struct ParseContext *context);
void lang_error(LANG_LTYPE *location, yyscan_t scanner, struct ParseContext *context, const char *message);
}

%define api.pure full
%define api.prefix {lang_}
%define parse.error verbose
%union {
    char *text;
    AstNode *node;
}
%locations
%param { yyscan_t scanner }
%param { struct ParseContext *context }

%token <text> IDENTIFIER
%token <text> STRING_LITERAL
%token <text> CHAR_LITERAL
%token <text> HEX_LITERAL
%token <text> BITS_LITERAL
%token <text> DEC_LITERAL
%token <text> BOOL_LITERAL

%token METHOD VAR IF THEN ELSE BEGIN_KW END_KW WHILE DO REPEAT UNTIL BREAK
%token ARRAY OF
%token BOOL_TYPE BYTE_TYPE INT_TYPE UINT_TYPE LONG_TYPE ULONG_TYPE CHAR_TYPE STRING_TYPE
%token ASSIGN LOGICAL_OR LOGICAL_AND EQUAL NOT_EQUAL LESS_EQUAL GREATER_EQUAL SHIFT_LEFT SHIFT_RIGHT

%destructor { free($$); } <text>
%destructor { ast_node_free($$); } <node>
/* After reduction of source, ownership of the root belongs to ParseResult. */
%destructor { } source

%precedence THEN
%precedence ELSE

%type <node> source source_items source_item
%type <node> func_def func_signature arg_def_list arg_def return_type_opt
%type <node> body var_section var_declarations var_declaration identifier_list
%type <node> type_ref array_commas statement statement_list block
%type <node> expression_statement
%type <node> expr assignment logical_or logical_and bit_or bit_xor bit_and
%type <node> equality relational shift additive multiplicative unary postfix primary
%type <node> expr_list literal

%%

source
    : source_items
      {
          $$ = ast_node_new(AST_PROGRAM, NULL);
          if ($$ != NULL) {
              append_children_and_free_list($$, $1);
              if (context != NULL && context->result != NULL) {
                  context->result->tree = $$;
              }
          }
          else {
              ast_node_free($1);
          }
      }
    ;

source_items
    : /* empty */
      {
          $$ = ast_node_new(AST_EMPTY, NULL);
      }
    | source_items source_item
      {
          $$ = $1;
          if ($$ != NULL && $2 != NULL && ast_node_add_child($$, $2) != 0) {
              ast_node_free($2);
          }
      }
    ;

source_item
    : func_def
      {
          $$ = $1;
      }
    | error ';'
      {
          /* Recover at the next top-level semicolon without putting a
           * synthetic node into the AST. */
          $$ = NULL;
          yyerrok;
      }
    ;

func_def
    : METHOD func_signature body
      {
          $$ = ast_node_new(AST_FUNCTION, NULL);
          if ($$ != NULL) {
              if ($2 != NULL && ast_node_add_child($$, $2) != 0) {
                  ast_node_free($2);
              }
              if ($3 != NULL && ast_node_add_child($$, $3) != 0) {
                  ast_node_free($3);
              }
          }
          else {
              ast_node_free($2);
              ast_node_free($3);
          }
      }
    | METHOD func_signature ';'
      {
          $$ = ast_node_new(AST_FUNCTION, NULL);
          if ($$ != NULL && $2 != NULL && ast_node_add_child($$, $2) != 0) {
              ast_node_free($2);
          }
          else if ($$ == NULL) {
              ast_node_free($2);
          }
      }
    ;

func_signature
    : IDENTIFIER '(' arg_def_list ')' return_type_opt
      {
          $$ = ast_node_new_take_text(AST_SIGNATURE, $1);
          if ($$ != NULL) {
              if ($3 != NULL && ast_node_add_child($$, $3) != 0) {
                  ast_node_free($3);
              }
              if ($5 != NULL && ast_node_add_child($$, $5) != 0) {
                  ast_node_free($5);
              }
          }
          else {
              free($1);
              ast_node_free($3);
              ast_node_free($5);
          }
      }
    ;

return_type_opt
    : /* empty */
      {
          $$ = NULL;
      }
    | ':' type_ref
      {
          $$ = $2;
      }
    ;

arg_def_list
    : /* empty */
      {
          $$ = ast_node_new(AST_ARGUMENT_LIST, NULL);
      }
    | arg_def
      {
          $$ = ast_node_new(AST_ARGUMENT_LIST, NULL);
          if ($$ != NULL && $1 != NULL && ast_node_add_child($$, $1) != 0) {
              ast_node_free($1);
          }
          else if ($$ == NULL) {
              ast_node_free($1);
          }
      }
    | arg_def_list ',' arg_def
      {
          $$ = $1;
          if ($$ != NULL && $3 != NULL && ast_node_add_child($$, $3) != 0) {
              ast_node_free($3);
          }
      }
    ;

arg_def
    : IDENTIFIER
      {
          $$ = ast_node_new_take_text(AST_ARGUMENT, $1);
          if ($$ == NULL) {
              free($1);
          }
      }
    | IDENTIFIER ':' type_ref
      {
          $$ = ast_node_new_take_text(AST_ARGUMENT, $1);
          if ($$ != NULL) {
              if ($3 != NULL && ast_node_add_child($$, $3) != 0) {
                  ast_node_free($3);
              }
          }
          else {
              free($1);
              ast_node_free($3);
          }
      }
    ;

body
    : var_section block
      {
          $$ = ast_node_new(AST_BODY, NULL);
          if ($$ != NULL) {
              if ($1 != NULL && ast_node_add_child($$, $1) != 0) {
                  ast_node_free($1);
              }
              if ($2 != NULL && ast_node_add_child($$, $2) != 0) {
                  ast_node_free($2);
              }
          }
          else {
              ast_node_free($1);
              ast_node_free($2);
          }
      }
    | block
      {
          $$ = ast_node_new(AST_BODY, NULL);
          if ($$ != NULL && $1 != NULL && ast_node_add_child($$, $1) != 0) {
              ast_node_free($1);
          }
          else if ($$ == NULL) {
              ast_node_free($1);
          }
      }
    ;

var_section
    : VAR var_declarations
      {
          $$ = ast_node_new(AST_VAR_SECTION, NULL);
          if ($$ != NULL) {
              append_children_and_free_list($$, $2);
          }
          else {
              ast_node_free($2);
          }
      }
    ;

var_declarations
    : /* empty */
      {
          $$ = ast_node_new(AST_EMPTY, NULL);
      }
    | var_declarations var_declaration
      {
          $$ = $1;
          if ($$ != NULL && $2 != NULL && ast_node_add_child($$, $2) != 0) {
              ast_node_free($2);
          }
      }
    ;

var_declaration
    : identifier_list ';'
      {
          $$ = ast_node_new(AST_VAR_DECLARATION, NULL);
          if ($$ != NULL && $1 != NULL && ast_node_add_child($$, $1) != 0) {
              ast_node_free($1);
          }
          else if ($$ == NULL) {
              ast_node_free($1);
          }
      }
    | identifier_list ':' type_ref ';'
      {
          $$ = ast_node_new(AST_VAR_DECLARATION, NULL);
          if ($$ != NULL) {
              if ($1 != NULL && ast_node_add_child($$, $1) != 0) {
                  ast_node_free($1);
              }
              if ($3 != NULL && ast_node_add_child($$, $3) != 0) {
                  ast_node_free($3);
              }
          }
          else {
              ast_node_free($1);
              ast_node_free($3);
          }
      }
    ;

identifier_list
    : IDENTIFIER
      {
          $$ = ast_node_new(AST_IDENTIFIER_LIST, NULL);
          if ($$ != NULL) {
              AstNode *item = ast_node_new_take_text(AST_IDENTIFIER, $1);
              if (item == NULL || ast_node_add_child($$, item) != 0) {
                  ast_node_free(item);
              }
          }
          else {
              free($1);
          }
      }
    | identifier_list ',' IDENTIFIER
      {
          $$ = $1;
          if ($$ != NULL) {
              AstNode *item = ast_node_new_take_text(AST_IDENTIFIER, $3);
              if (item == NULL || ast_node_add_child($$, item) != 0) {
                  ast_node_free(item);
              }
          }
          else {
              free($3);
          }
      }
    ;

type_ref
    : BOOL_TYPE
      { $$ = ast_node_new(AST_TYPE_BUILTIN, "bool"); }
    | BYTE_TYPE
      { $$ = ast_node_new(AST_TYPE_BUILTIN, "byte"); }
    | INT_TYPE
      { $$ = ast_node_new(AST_TYPE_BUILTIN, "int"); }
    | UINT_TYPE
      { $$ = ast_node_new(AST_TYPE_BUILTIN, "uint"); }
    | LONG_TYPE
      { $$ = ast_node_new(AST_TYPE_BUILTIN, "long"); }
    | ULONG_TYPE
      { $$ = ast_node_new(AST_TYPE_BUILTIN, "ulong"); }
    | CHAR_TYPE
      { $$ = ast_node_new(AST_TYPE_BUILTIN, "char"); }
    | STRING_TYPE
      { $$ = ast_node_new(AST_TYPE_BUILTIN, "string"); }
    | IDENTIFIER
      {
          $$ = ast_node_new_take_text(AST_TYPE_CUSTOM, $1);
          if ($$ == NULL) {
              free($1);
          }
      }
    | ARRAY '[' array_commas ']' OF type_ref
      {
          $$ = ast_node_new(AST_TYPE_ARRAY, NULL);
          if ($$ != NULL) {
              if ($3 != NULL && ast_node_add_child($$, $3) != 0) {
                  ast_node_free($3);
              }
              if ($6 != NULL && ast_node_add_child($$, $6) != 0) {
                  ast_node_free($6);
              }
          }
          else {
              ast_node_free($3);
              ast_node_free($6);
          }
      }
    ;

array_commas
    : /* empty */
      {
          $$ = ast_node_new(AST_ARRAY_RANK, "rank=1");
      }
    | ',' array_commas
      {
          $$ = $2;
          if ($$ != NULL) {
              AstNode *separator = ast_node_new(AST_EMPTY, "dimension-separator");
              if (separator == NULL || ast_node_add_child($$, separator) != 0) {
                  ast_node_free(separator);
              }
          }
      }
    ;

statement
    : IF expr THEN statement %prec THEN
      {
          $$ = ast_node_new(AST_IF, NULL);
          if ($$ != NULL) {
              if ($2 != NULL && ast_node_add_child($$, $2) != 0) ast_node_free($2);
              if ($4 != NULL && ast_node_add_child($$, $4) != 0) ast_node_free($4);
          }
          else {
              ast_node_free($2);
              ast_node_free($4);
          }
      }
    | IF expr THEN statement ELSE statement
      {
          $$ = ast_node_new(AST_IF, NULL);
          if ($$ != NULL) {
              if ($2 != NULL && ast_node_add_child($$, $2) != 0) ast_node_free($2);
              if ($4 != NULL && ast_node_add_child($$, $4) != 0) ast_node_free($4);
              if ($6 != NULL && ast_node_add_child($$, $6) != 0) ast_node_free($6);
          }
          else {
              ast_node_free($2);
              ast_node_free($4);
              ast_node_free($6);
          }
      }
    | block
      {
          $$ = $1;
      }
    | WHILE expr DO statement
      {
          $$ = ast_node_new(AST_WHILE, NULL);
          if ($$ != NULL) {
              if ($2 != NULL && ast_node_add_child($$, $2) != 0) ast_node_free($2);
              if ($4 != NULL && ast_node_add_child($$, $4) != 0) ast_node_free($4);
          }
          else {
              ast_node_free($2);
              ast_node_free($4);
          }
      }
    | REPEAT statement WHILE expr ';'
      {
          $$ = ast_node_new(AST_REPEAT, "while");
          if ($$ != NULL) {
              if ($2 != NULL && ast_node_add_child($$, $2) != 0) ast_node_free($2);
              if ($4 != NULL && ast_node_add_child($$, $4) != 0) ast_node_free($4);
          }
          else {
              ast_node_free($2);
              ast_node_free($4);
          }
      }
    | REPEAT statement UNTIL expr ';'
      {
          $$ = ast_node_new(AST_REPEAT, "until");
          if ($$ != NULL) {
              if ($2 != NULL && ast_node_add_child($$, $2) != 0) ast_node_free($2);
              if ($4 != NULL && ast_node_add_child($$, $4) != 0) ast_node_free($4);
          }
          else {
              ast_node_free($2);
              ast_node_free($4);
          }
      }
    | BREAK ';'
      {
          $$ = ast_node_new(AST_BREAK, NULL);
      }
    | expression_statement
      {
          $$ = $1;
      }
    | error ';'
      {
          /* A malformed statement is not part of the AST. Keep the
           * diagnostic in ParseResult and continue after the semicolon. */
          $$ = NULL;
          yyerrok;
      }
    ;

block
    : BEGIN_KW statement_list END_KW ';'
      {
          $$ = ast_node_new(AST_BLOCK, NULL);
          if ($$ != NULL) {
              append_children_and_free_list($$, $2);
          }
          else {
              ast_node_free($2);
          }
      }
    ;

statement_list
    : /* empty */
      {
          $$ = ast_node_new(AST_EMPTY, NULL);
      }
    | statement_list statement
      {
          $$ = $1;
          if ($$ != NULL && $2 != NULL && ast_node_add_child($$, $2) != 0) {
              ast_node_free($2);
          }
      }
    ;

expression_statement
    : expr ';'
      {
          $$ = ast_node_new(AST_EXPRESSION_STATEMENT, NULL);
          if ($$ != NULL && $1 != NULL && ast_node_add_child($$, $1) != 0) {
              ast_node_free($1);
          }
          else if ($$ == NULL) {
              ast_node_free($1);
          }
      }
    ;

expr
    : assignment
      {
          $$ = $1;
      }
    ;

assignment
    : logical_or
      {
          $$ = $1;
      }
    | logical_or ASSIGN assignment
      {
          $$ = make_binary_node(":=", $1, $3);
      }
    ;

logical_or
    : logical_and
      { $$ = $1; }
    | logical_or LOGICAL_OR logical_and
      { $$ = make_binary_node("||", $1, $3); }
    ;

logical_and
    : bit_or
      { $$ = $1; }
    | logical_and LOGICAL_AND bit_or
      { $$ = make_binary_node("&&", $1, $3); }
    ;

bit_or
    : bit_xor
      { $$ = $1; }
    | bit_or '|' bit_xor
      { $$ = make_binary_node("|", $1, $3); }
    ;

bit_xor
    : bit_and
      { $$ = $1; }
    | bit_xor '^' bit_and
      { $$ = make_binary_node("^", $1, $3); }
    ;

bit_and
    : equality
      { $$ = $1; }
    | bit_and '&' equality
      { $$ = make_binary_node("&", $1, $3); }
    ;

equality
    : relational
      { $$ = $1; }
    | equality EQUAL relational
      { $$ = make_binary_node("==", $1, $3); }
    | equality NOT_EQUAL relational
      { $$ = make_binary_node("!=", $1, $3); }
    ;

relational
    : shift
      { $$ = $1; }
    | relational '<' shift
      { $$ = make_binary_node("<", $1, $3); }
    | relational '>' shift
      { $$ = make_binary_node(">", $1, $3); }
    | relational LESS_EQUAL shift
      { $$ = make_binary_node("<=", $1, $3); }
    | relational GREATER_EQUAL shift
      { $$ = make_binary_node(">=", $1, $3); }
    ;

shift
    : additive
      { $$ = $1; }
    | shift SHIFT_LEFT additive
      { $$ = make_binary_node("<<", $1, $3); }
    | shift SHIFT_RIGHT additive
      { $$ = make_binary_node(">>", $1, $3); }
    ;

additive
    : multiplicative
      { $$ = $1; }
    | additive '+' multiplicative
      { $$ = make_binary_node("+", $1, $3); }
    | additive '-' multiplicative
      { $$ = make_binary_node("-", $1, $3); }
    ;

multiplicative
    : unary
      { $$ = $1; }
    | multiplicative '*' unary
      { $$ = make_binary_node("*", $1, $3); }
    | multiplicative '/' unary
      { $$ = make_binary_node("/", $1, $3); }
    | multiplicative '%' unary
      { $$ = make_binary_node("%", $1, $3); }
    ;

unary
    : postfix
      { $$ = $1; }
    | '-' unary
      { $$ = make_unary_node("-", $2); }
    | '+' unary
      { $$ = make_unary_node("+", $2); }
    | '!' unary
      { $$ = make_unary_node("!", $2); }
    | '~' unary
      { $$ = make_unary_node("~", $2); }
    ;

postfix
    : primary
      { $$ = $1; }
    | postfix '(' expr_list ')'
      {
          $$ = make_wrapper_node(AST_CALL, $1);
          if ($$ != NULL) {
              if ($3 != NULL && ast_node_add_child($$, $3) != 0) {
                  ast_node_free($3);
              }
          }
          else {
              ast_node_free($3);
          }
      }
    | postfix '[' expr_list ']'
      {
          $$ = make_wrapper_node(AST_INDEXER, $1);
          if ($$ != NULL) {
              if ($3 != NULL && ast_node_add_child($$, $3) != 0) {
                  ast_node_free($3);
              }
          }
          else {
              ast_node_free($3);
          }
      }
    ;

primary
    : '(' expr ')'
      {
          $$ = make_wrapper_node(AST_PARENTHESES, $2);
      }
    | IDENTIFIER
      {
          $$ = ast_node_new_take_text(AST_PLACE, $1);
          if ($$ == NULL) {
              free($1);
          }
      }
    | literal
      {
          $$ = $1;
      }
    ;

expr_list
    : /* empty */
      {
          $$ = ast_node_new(AST_EXPR_LIST, NULL);
      }
    | expr
      {
          $$ = ast_node_new(AST_EXPR_LIST, NULL);
          if ($$ != NULL && $1 != NULL && ast_node_add_child($$, $1) != 0) {
              ast_node_free($1);
          }
          else if ($$ == NULL) {
              ast_node_free($1);
          }
      }
    | expr_list ',' expr
      {
          $$ = $1;
          if ($$ != NULL && $3 != NULL && ast_node_add_child($$, $3) != 0) {
              ast_node_free($3);
          }
      }
    ;

literal
    : BOOL_LITERAL
      {
          $$ = ast_node_new_take_text(AST_LITERAL_BOOL, $1);
          if ($$ == NULL) free($1);
      }
    | STRING_LITERAL
      {
          $$ = ast_node_new_take_text(AST_LITERAL_STRING, $1);
          if ($$ == NULL) free($1);
      }
    | CHAR_LITERAL
      {
          $$ = ast_node_new_take_text(AST_LITERAL_CHAR, $1);
          if ($$ == NULL) free($1);
      }
    | HEX_LITERAL
      {
          $$ = ast_node_new_take_text(AST_LITERAL_HEX, $1);
          if ($$ == NULL) free($1);
      }
    | BITS_LITERAL
      {
          $$ = ast_node_new_take_text(AST_LITERAL_BITS, $1);
          if ($$ == NULL) free($1);
      }
    | DEC_LITERAL
      {
          $$ = ast_node_new_take_text(AST_LITERAL_DEC, $1);
          if ($$ == NULL) free($1);
      }
    ;

%%

void lang_error(LANG_LTYPE *location, yyscan_t scanner, struct ParseContext *context, const char *message) {
    (void)location;
    (void)scanner;
    parser_context_report_error(context, message);
}
