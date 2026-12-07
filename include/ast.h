#ifndef AST_H
#define AST_H

#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum AstKind {
    AST_PROGRAM,
    AST_FUNCTION,
    AST_SIGNATURE,
    AST_BODY,
    AST_ARGUMENT_LIST,
    AST_ARGUMENT,
    AST_VAR_SECTION,
    AST_VAR_DECLARATION,
    AST_IDENTIFIER_LIST,
    AST_IDENTIFIER,
    AST_TYPE_BUILTIN,
    AST_TYPE_CUSTOM,
    AST_TYPE_ARRAY,
    AST_ARRAY_RANK,
    AST_BLOCK,
    AST_IF,
    AST_WHILE,
    AST_REPEAT,
    AST_BREAK,
    AST_EXPRESSION_STATEMENT,
    AST_BINARY,
    AST_UNARY,
    AST_PARENTHESES,
    AST_CALL,
    AST_INDEXER,
    AST_EXPR_LIST,
    AST_PLACE,
    AST_LITERAL_BOOL,
    AST_LITERAL_STRING,
    AST_LITERAL_CHAR,
    AST_LITERAL_HEX,
    AST_LITERAL_BITS,
    AST_LITERAL_DEC,
    AST_EMPTY
} AstKind;

typedef struct AstNode AstNode;

struct AstNode {
    AstKind kind;
    char *text;
    AstNode **children;
    size_t child_count;
    size_t child_capacity;
};

AstNode *ast_node_new(AstKind kind, const char *text);
AstNode *ast_node_new_take_text(AstKind kind, char *text);
int ast_node_add_child(AstNode *parent, AstNode *child);
void ast_node_free(AstNode *node);
const char *ast_kind_name(AstKind kind);
int ast_print_tree(FILE *output, const AstNode *root);

#ifdef __cplusplus
}
#endif

#endif
