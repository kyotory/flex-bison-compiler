#ifndef PARSER_INTERNAL_H
#define PARSER_INTERNAL_H

#include <stddef.h>

#include "parser_api.h"

struct ParseContext {
    ParseResult *result;
    size_t line;
    size_t column;
    size_t last_token_line;
    size_t last_token_column;
};
typedef struct ParseContext ParseContext;

typedef void *ParserScannerHandle;
typedef struct yy_buffer_state *ParserBufferState;

int lang_lex_init(ParserScannerHandle *scanner);
int lang_lex_destroy(ParserScannerHandle scanner);
void lang_set_extra(void *extra, ParserScannerHandle scanner);
ParserBufferState lang__scan_bytes(const char *bytes, int length, ParserScannerHandle scanner);
void lang__delete_buffer(ParserBufferState buffer, ParserScannerHandle scanner);

void parser_context_report_error(ParseContext *context, const char *message);
void parser_context_advance_text(ParseContext *context, const char *text, size_t length);
void parser_context_lex_error(ParseContext *context, const char *text);

#endif
