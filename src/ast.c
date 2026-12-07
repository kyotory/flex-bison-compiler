#include "ast.h"

#include <errno.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

static char *duplicate_text(const char *text) {
    size_t length;
    char *copy;

    if (text == NULL) {
        return NULL;
    }

    length = strlen(text);
    if (length > SIZE_MAX - 1U) {
        return NULL;
    }

    copy = malloc(length + 1U);
    if (copy == NULL) {
        return NULL;
    }

    memcpy(copy, text, length + 1U);
    return copy;
}

AstNode *ast_node_new(AstKind kind, const char *text) {
    AstNode *node = calloc(1U, sizeof(*node));
    if (node == NULL) {
        return NULL;
    }

    node->kind = kind;
    if (text != NULL) {
        node->text = duplicate_text(text);
        if (node->text == NULL) {
            free(node);
            return NULL;
        }
    }

    return node;
}

AstNode *ast_node_new_take_text(AstKind kind, char *text) {
    AstNode *node = calloc(1U, sizeof(*node));
    if (node == NULL) {
        free(text);
        return NULL;
    }

    node->kind = kind;
    node->text = text;
    return node;
}

int ast_node_add_child(AstNode *parent, AstNode *child) {
    AstNode **grown;
    size_t new_capacity;

    if (parent == NULL || child == NULL) {
        return -1;
    }

    if (parent->child_count == parent->child_capacity) {
        new_capacity = parent->child_capacity == 0U ? 4U : parent->child_capacity * 2U;
        if (new_capacity < parent->child_capacity ||
            new_capacity > SIZE_MAX / sizeof(*parent->children)) {
            return -1;
        }

        grown = realloc(parent->children, new_capacity * sizeof(*parent->children));
        if (grown == NULL) {
            return -1;
        }

        parent->children = grown;
        parent->child_capacity = new_capacity;
    }

    parent->children[parent->child_count] = child;
    parent->child_count += 1U;
    return 0;
}

void ast_node_free(AstNode *node) {
    size_t index;

    if (node == NULL) {
        return;
    }

    for (index = 0U; index < node->child_count; ++index) {
        ast_node_free(node->children[index]);
    }

    free(node->children);
    free(node->text);
    free(node);
}

const char *ast_kind_name(AstKind kind) {
    static const char *const names[] = {
        [AST_PROGRAM] = "program",
        [AST_FUNCTION] = "function",
        [AST_SIGNATURE] = "signature",
        [AST_BODY] = "body",
        [AST_ARGUMENT_LIST] = "argument-list",
        [AST_ARGUMENT] = "argument",
        [AST_VAR_SECTION] = "var-section",
        [AST_VAR_DECLARATION] = "var-declaration",
        [AST_IDENTIFIER_LIST] = "identifier-list",
        [AST_IDENTIFIER] = "identifier",
        [AST_TYPE_BUILTIN] = "builtin-type",
        [AST_TYPE_CUSTOM] = "custom-type",
        [AST_TYPE_ARRAY] = "array-type",
        [AST_ARRAY_RANK] = "array-rank",
        [AST_BLOCK] = "block",
        [AST_IF] = "if",
        [AST_WHILE] = "while",
        [AST_REPEAT] = "repeat",
        [AST_BREAK] = "break",
        [AST_EXPRESSION_STATEMENT] = "expression-statement",
        [AST_BINARY] = "binary",
        [AST_UNARY] = "unary",
        [AST_PARENTHESES] = "parentheses",
        [AST_CALL] = "call",
        [AST_INDEXER] = "indexer",
        [AST_EXPR_LIST] = "expression-list",
        [AST_PLACE] = "place",
        [AST_LITERAL_BOOL] = "bool-literal",
        [AST_LITERAL_STRING] = "string-literal",
        [AST_LITERAL_CHAR] = "char-literal",
        [AST_LITERAL_HEX] = "hex-literal",
        [AST_LITERAL_BITS] = "bits-literal",
        [AST_LITERAL_DEC] = "decimal-literal",
        [AST_EMPTY] = "empty"
    };

    if ((size_t)kind >= sizeof(names) / sizeof(names[0])) {
        return "unknown";
    }
    return names[kind] != NULL ? names[kind] : "unknown";
}

static int print_indent(FILE *output, size_t depth) {
    size_t index;
    for (index = 0U; index < depth; ++index) {
        if (fputs("  ", output) == EOF) {
            return -1;
        }
    }
    return 0;
}

static int print_node(FILE *output, const AstNode *node, size_t depth) {
    size_t index;

    if (node == NULL) {
        return 0;
    }

    if (print_indent(output, depth) != 0) {
        return -1;
    }

    if (node->text != NULL && node->text[0] != '\0') {
        if (fprintf(output, "%s: %s\n", ast_kind_name(node->kind), node->text) < 0) {
            return -1;
        }
    } else if (fprintf(output, "%s\n", ast_kind_name(node->kind)) < 0) {
        return -1;
    }

    for (index = 0U; index < node->child_count; ++index) {
        if (print_node(output, node->children[index], depth + 1U) != 0) {
            return -1;
        }
    }

    return 0;
}

int ast_print_tree(FILE *output, const AstNode *root) {
    if (output == NULL || root == NULL) {
        errno = EINVAL;
        return -1;
    }
    return print_node(output, root, 0U);
}
