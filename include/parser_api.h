#ifndef PARSER_API_H
#define PARSER_API_H

#include <stddef.h>

#include "ast.h"
#include "errors.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ParseResult {
    AstNode *tree;
    ErrorList errors;
} ParseResult;

ParseResult *parser_parse_text(const char *text);
void parser_parse_result_free(ParseResult *result);

#ifdef __cplusplus
}
#endif

#endif
