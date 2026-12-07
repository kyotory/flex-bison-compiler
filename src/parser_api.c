#include "parser_api.h"

#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "parser.h"
#include "parser_internal.h"

static ParseResult *parse_result_new(void) {
    ParseResult *result = calloc(1U, sizeof(*result));
    if (result == NULL) {
        return NULL;
    }
    errors_init(&result->errors);
    return result;
}

static void append_parser_error(ParseContext *context, const char *message) {
    if (context == NULL || context->result == NULL) {
        return;
    }

    (void)errors_add(
        &context->result->errors,
        "line %zu, column %zu: %s",
        context->last_token_line,
        context->last_token_column,
        message != NULL ? message : "syntax error"
    );
}

ParseResult *parser_parse_text(const char *text) {
    ParseResult *result;
    ParseContext context;
    ParserScannerHandle scanner;
    ParserBufferState buffer;
    int parser_status;
    size_t text_length;

    if (text == NULL) {
        return NULL;
    }

    result = parse_result_new();
    if (result == NULL) {
        return NULL;
    }

    memset(&context, 0, sizeof(context));
    context.result = result;
    context.line = 1U;
    context.column = 1U;
    context.last_token_line = 1U;
    context.last_token_column = 1U;

    if (lang_lex_init(&scanner) != 0) {
        (void)errors_add(&result->errors, "failed to initialize lexer");
        parser_parse_result_free(result);
        return NULL;
    }

    lang_set_extra(&context, scanner);
    text_length = strlen(text);
    if (text_length > (size_t)INT_MAX) {
        (void)errors_add(&result->errors, "input text is too large for the lexer buffer");
        (void)lang_lex_destroy(scanner);
        parser_parse_result_free(result);
        return NULL;
    }

    buffer = lang__scan_bytes(text, (int)text_length, scanner);
    if (buffer == NULL) {
        (void)errors_add(&result->errors, "failed to create lexer input buffer");
        (void)lang_lex_destroy(scanner);
        parser_parse_result_free(result);
        return NULL;
    }

    parser_status = lang_parse(scanner, &context);
    (void)parser_status;

    lang__delete_buffer(buffer, scanner);
    (void)lang_lex_destroy(scanner);

    if (result->tree == NULL) {
        result->tree = ast_node_new(AST_PROGRAM, NULL);
        if (result->tree == NULL) {
            parser_parse_result_free(result);
            return NULL;
        }
    }

    return result;
}

void parser_parse_result_free(ParseResult *result) {
    if (result == NULL) {
        return;
    }
    ast_node_free(result->tree);
    errors_free(&result->errors);
    free(result);
}

/* Used by the generated parser and lexer. */
void parser_context_report_error(ParseContext *context, const char *message) {
    append_parser_error(context, message);
}

void parser_context_advance_text(ParseContext *context, const char *text, size_t length) {
    size_t index;

    if (context == NULL || text == NULL) {
        return;
    }

    context->last_token_line = context->line;
    context->last_token_column = context->column;

    for (index = 0U; index < length; ++index) {
        if (text[index] == '\n') {
            context->line += 1U;
            context->column = 1U;
        } else {
            context->column += 1U;
        }
    }
}

void parser_context_lex_error(ParseContext *context, const char *text) {
    if (context == NULL) {
        return;
    }
    (void)errors_add(
        &context->result->errors,
        "line %zu, column %zu: unexpected character '%s'",
        context->last_token_line,
        context->last_token_column,
        text != NULL ? text : "?"
    );
}

