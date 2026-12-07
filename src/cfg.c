#include "cfg.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static char *cfg_strdup(const char *text) {
    size_t length;
    char *copy;

    if (text == NULL) {
        return NULL;
    }
    length = strlen(text);
    if (length == SIZE_MAX) {
        return NULL;
    }
    copy = malloc(length + 1U);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, text, length + 1U);
    return copy;
}

static int grow_array(void **array,
                      size_t element_size,
                      size_t *capacity,
                      size_t needed) {
    size_t new_capacity;
    void *grown;

    if (array == NULL || capacity == NULL || element_size == 0U) {
        return -1;
    }
    if (*capacity >= needed) {
        return 0;
    }

    new_capacity = *capacity == 0U ? 4U : *capacity;
    while (new_capacity < needed) {
        if (new_capacity > SIZE_MAX / 2U) {
            return -1;
        }
        new_capacity *= 2U;
    }
    if (new_capacity > SIZE_MAX / element_size) {
        return -1;
    }

    grown = realloc(*array, new_capacity * element_size);
    if (grown == NULL) {
        return -1;
    }
    *array = grown;
    *capacity = new_capacity;
    return 0;
}

static void operation_free(CfgOperation *operation) {
    size_t index;

    if (operation == NULL) {
        return;
    }
    for (index = 0U; index < operation->operand_count; ++index) {
        operation_free(operation->operands[index]);
    }
    free(operation->operands);
    free(operation->opcode);
    free(operation->value);
    free(operation);
}

static CfgOperation *operation_new(const char *opcode, const char *value) {
    CfgOperation *operation;

    if (opcode == NULL) {
        return NULL;
    }
    operation = calloc(1U, sizeof(*operation));
    if (operation == NULL) {
        return NULL;
    }
    operation->opcode = cfg_strdup(opcode);
    operation->value = value != NULL ? cfg_strdup(value) : NULL;
    if (operation->opcode == NULL || (value != NULL && operation->value == NULL)) {
        operation_free(operation);
        return NULL;
    }
    return operation;
}

static int operation_add_operand(CfgOperation *operation, CfgOperation *operand) {
    if (operation == NULL || operand == NULL) {
        return -1;
    }
    if (grow_array((void **)&operation->operands,
                   sizeof(*operation->operands),
                   &operation->operand_capacity,
                   operation->operand_count + 1U) != 0) {
        return -1;
    }
    operation->operands[operation->operand_count++] = operand;
    return 0;
}

static void error_list_free(CfgErrorList *list) {
    size_t index;

    if (list == NULL) {
        return;
    }
    for (index = 0U; index < list->count; ++index) {
        free(list->items[index].source_file);
        free(list->items[index].function_name);
        free(list->items[index].message);
    }
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static int error_add(CfgResult *result,
                     const char *source_file,
                     const char *function_name,
                     size_t line,
                     size_t column,
                     const char *format,
                     ...) {
    CfgError *error;
    va_list arguments;
    va_list copy;
    int length;

    if (result == NULL || format == NULL ||
        grow_array((void **)&result->errors.items,
                   sizeof(*result->errors.items),
                   &result->errors.capacity,
                   result->errors.count + 1U) != 0) {
        return -1;
    }

    error = &result->errors.items[result->errors.count];
    memset(error, 0, sizeof(*error));
    error->source_file = cfg_strdup(source_file != NULL ? source_file : "<unknown>");
    error->function_name = cfg_strdup(function_name != NULL ? function_name : "<unknown>");
    error->line = line;
    error->column = column;
    if (error->source_file == NULL || error->function_name == NULL) {
        free(error->source_file);
        free(error->function_name);
        memset(error, 0, sizeof(*error));
        return -1;
    }

    va_start(arguments, format);
    va_copy(copy, arguments);
    length = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (length < 0) {
        va_end(arguments);
        free(error->source_file);
        free(error->function_name);
        memset(error, 0, sizeof(*error));
        return -1;
    }
    error->message = malloc((size_t)length + 1U);
    if (error->message == NULL) {
        va_end(arguments);
        free(error->source_file);
        free(error->function_name);
        memset(error, 0, sizeof(*error));
        return -1;
    }
    (void)vsnprintf(error->message, (size_t)length + 1U, format, arguments);
    va_end(arguments);
    result->errors.count += 1U;
    return 0;
}

static void signature_free(CfgSignature *signature) {
    size_t index;

    if (signature == NULL) {
        return;
    }
    for (index = 0U; index < signature->parameter_count; ++index) {
        free(signature->parameters[index].name);
        free(signature->parameters[index].type_name);
    }
    free(signature->parameters);
    free(signature->return_type);
    memset(signature, 0, sizeof(*signature));
}

static void graph_free(CfgGraph *graph) {
    size_t index;

    if (graph == NULL) {
        return;
    }
    /* Graph edges are non-owning references. Each root operation is freed once. */
    for (index = 0U; index < graph->vertex_count; ++index) {
        operation_free(graph->vertices[index]);
    }
    free(graph->vertices);
    free(graph->edges);
    memset(graph, 0, sizeof(*graph));
}

static int graph_register_operation(CfgGraph *graph, CfgOperation *operation) {
    if (graph == NULL || operation == NULL ||
        grow_array((void **)&graph->vertices,
                   sizeof(*graph->vertices),
                   &graph->vertex_capacity,
                   graph->vertex_count + 1U) != 0) {
        return -1;
    }
    graph->vertices[graph->vertex_count++] = operation;
    return 0;
}

static CfgOperation *graph_add_operation(CfgGraph *graph,
                                         const char *opcode,
                                         const char *value) {
    CfgOperation *operation = operation_new(opcode, value);
    if (operation == NULL) {
        return NULL;
    }
    if (graph_register_operation(graph, operation) != 0) {
        operation_free(operation);
        return NULL;
    }
    return operation;
}

static int graph_add_edge(CfgGraph *graph,
                          CfgOperation *from,
                          CfgOperation *to,
                          const char *label) {
    CfgEdge *edge;

    if (graph == NULL || from == NULL || to == NULL) {
        return -1;
    }
    if (grow_array((void **)&graph->edges,
                   sizeof(*graph->edges),
                   &graph->edge_capacity,
                   graph->edge_count + 1U) != 0) {
        return -1;
    }
    edge = &graph->edges[graph->edge_count++];
    edge->source = from;
    edge->destination = to;
    edge->label = label;
    return 0;
}

static const AstNode *find_child_kind(const AstNode *node, AstKind kind) {
    size_t index;

    if (node == NULL) {
        return NULL;
    }
    for (index = 0U; index < node->child_count; ++index) {
        if (node->children[index] != NULL && node->children[index]->kind == kind) {
            return node->children[index];
        }
    }
    return NULL;
}

static char *type_to_string(const AstNode *type_node) {
    const AstNode *rank_node;
    const AstNode *element_type;
    char *element_text;
    char *result;
    size_t dimensions;
    size_t commas;
    size_t length;

    if (type_node == NULL) {
        return NULL;
    }
    if (type_node->kind == AST_TYPE_BUILTIN || type_node->kind == AST_TYPE_CUSTOM) {
        return cfg_strdup(type_node->text != NULL ? type_node->text : "<unknown>");
    }
    if (type_node->kind != AST_TYPE_ARRAY || type_node->child_count < 2U) {
        return cfg_strdup("<unknown>");
    }

    rank_node = type_node->children[0];
    element_type = type_node->children[1];
    element_text = type_to_string(element_type);
    if (element_text == NULL) {
        return NULL;
    }
    commas = rank_node != NULL ? rank_node->child_count : 0U;
    if (commas == SIZE_MAX) {
        free(element_text);
        return NULL;
    }
    dimensions = commas + 1U;
    if (commas > SIZE_MAX - 12U ||
        strlen(element_text) > SIZE_MAX - 12U - commas) {
        free(element_text);
        return NULL;
    }
    length = strlen(element_text) + 12U + commas;
    result = malloc(length);
    if (result == NULL) {
        free(element_text);
        return NULL;
    }
    (void)snprintf(result, length, "array[");
    {
        size_t used = strlen(result);
        size_t index;
        for (index = 0U; index < dimensions; ++index) {
            if (index + 1U < dimensions) {
                result[used++] = ',';
            }
        }
        result[used] = '\0';
        (void)snprintf(result + used, length - used, "] of %s", element_text);
    }
    free(element_text);
    return result;
}

static int signature_add_parameter(CfgSignature *signature,
                                   const char *name,
                                   const char *type_name) {
    CfgParameter *parameter;

    if (signature == NULL || name == NULL ||
        grow_array((void **)&signature->parameters,
                   sizeof(*signature->parameters),
                   &signature->parameter_capacity,
                   signature->parameter_count + 1U) != 0) {
        return -1;
    }
    parameter = &signature->parameters[signature->parameter_count];
    memset(parameter, 0, sizeof(*parameter));
    parameter->name = cfg_strdup(name);
    parameter->type_name = type_name != NULL ? cfg_strdup(type_name) : NULL;
    if (parameter->name == NULL || (type_name != NULL && parameter->type_name == NULL)) {
        free(parameter->name);
        free(parameter->type_name);
        memset(parameter, 0, sizeof(*parameter));
        return -1;
    }
    signature->parameter_count += 1U;
    return 0;
}

static int signature_from_ast(CfgSignature *signature, const AstNode *signature_ast) {
    const AstNode *arguments;
    size_t index;

    if (signature == NULL || signature_ast == NULL ||
        signature_ast->kind != AST_SIGNATURE) {
        return -1;
    }
    memset(signature, 0, sizeof(*signature));
    arguments = signature_ast->child_count > 0U ? signature_ast->children[0] : NULL;
    if (arguments != NULL && arguments->kind == AST_ARGUMENT_LIST) {
        for (index = 0U; index < arguments->child_count; ++index) {
            const AstNode *argument = arguments->children[index];
            char *type_text = NULL;
            int status;
            if (argument == NULL || argument->kind != AST_ARGUMENT || argument->text == NULL) {
                continue;
            }
            if (argument->child_count > 0U) {
                type_text = type_to_string(argument->children[0]);
                if (type_text == NULL) {
                    return -1;
                }
            }
            status = signature_add_parameter(signature, argument->text, type_text);
            free(type_text);
            if (status != 0) {
                return -1;
            }
        }
    }
    if (signature_ast->child_count > 1U && signature_ast->children[1] != NULL) {
        signature->return_type = type_to_string(signature_ast->children[1]);
        if (signature->return_type == NULL) {
            return -1;
        }
    }
    return 0;
}

static const char *binary_opcode(const char *operator_text) {
    if (operator_text == NULL) return "operation";
    if (strcmp(operator_text, "+") == 0) return "sum";
    if (strcmp(operator_text, "-") == 0) return "sub";
    if (strcmp(operator_text, "*") == 0) return "mul";
    if (strcmp(operator_text, "/") == 0) return "div";
    if (strcmp(operator_text, "%") == 0) return "mod";
    if (strcmp(operator_text, "==") == 0) return "eq";
    if (strcmp(operator_text, "!=") == 0) return "ne";
    if (strcmp(operator_text, "<") == 0) return "lt";
    if (strcmp(operator_text, "<=") == 0) return "le";
    if (strcmp(operator_text, ">") == 0) return "gt";
    if (strcmp(operator_text, ">=") == 0) return "ge";
    if (strcmp(operator_text, "&&") == 0) return "and";
    if (strcmp(operator_text, "||") == 0) return "or";
    if (strcmp(operator_text, "&") == 0) return "bit_and";
    if (strcmp(operator_text, "|") == 0) return "bit_or";
    if (strcmp(operator_text, "^") == 0) return "bit_xor";
    if (strcmp(operator_text, "<<") == 0) return "shl";
    if (strcmp(operator_text, ">>") == 0) return "shr";
    return "operation";
}

static const char *unary_opcode(const char *operator_text) {
    if (operator_text == NULL) return "unary";
    if (strcmp(operator_text, "-") == 0) return "neg";
    if (strcmp(operator_text, "+") == 0) return "pos";
    if (strcmp(operator_text, "!") == 0) return "not";
    if (strcmp(operator_text, "~") == 0) return "bit_not";
    return "unary";
}

static CfgOperation *convert_expression(const AstNode *expression);

static int add_converted_operand(CfgOperation *parent, const AstNode *operand) {
    CfgOperation *converted = convert_expression(operand);
    if (converted == NULL) {
        return -1;
    }
    if (operation_add_operand(parent, converted) != 0) {
        operation_free(converted);
        return -1;
    }
    return 0;
}

static CfgOperation *convert_assignment(const AstNode *expression) {
    const AstNode *left;
    const AstNode *right;
    CfgOperation *set_operation;
    const char *operator_text;

    if (expression == NULL || expression->child_count < 2U) {
        return NULL;
    }
    left = expression->children[0];
    right = expression->children[1];
    operator_text = expression->text;

    if (left != NULL && left->kind == AST_PLACE && left->text != NULL) {
        set_operation = operation_new("set", left->text);
        if (set_operation == NULL) {
            return NULL;
        }
        if (operator_text != NULL &&
            (strcmp(operator_text, "+=") == 0 ||
             strcmp(operator_text, "-=") == 0 ||
             strcmp(operator_text, "*=") == 0 ||
             strcmp(operator_text, "/=") == 0)) {
            const char *arithmetic_opcode =
                strcmp(operator_text, "+=") == 0 ? "sum" :
                strcmp(operator_text, "-=") == 0 ? "sub" :
                strcmp(operator_text, "*=") == 0 ? "mul" : "div";
            CfgOperation *arithmetic = operation_new(arithmetic_opcode, NULL);
            CfgOperation *read_target = operation_new("get", left->text);
            if (arithmetic == NULL || read_target == NULL) {
                operation_free(arithmetic);
                operation_free(read_target);
                operation_free(set_operation);
                return NULL;
            }
            if (operation_add_operand(arithmetic, read_target) != 0) {
                operation_free(read_target);
                operation_free(arithmetic);
                operation_free(set_operation);
                return NULL;
            }
            if (add_converted_operand(arithmetic, right) != 0) {
                operation_free(arithmetic);
                operation_free(set_operation);
                return NULL;
            }
            if (operation_add_operand(set_operation, arithmetic) != 0) {
                operation_free(arithmetic);
                operation_free(set_operation);
                return NULL;
            }
        }
        else if (add_converted_operand(set_operation, right) != 0) {
            operation_free(set_operation);
            return NULL;
        }
        return set_operation;
    }

    set_operation = operation_new("set", NULL);
    if (set_operation == NULL) {
        return NULL;
    }
    if (add_converted_operand(set_operation, left) != 0 ||
        add_converted_operand(set_operation, right) != 0) {
        operation_free(set_operation);
        return NULL;
    }
    return set_operation;
}

static CfgOperation *convert_call(const AstNode *expression) {
    const AstNode *callee;
    const AstNode *arguments;
    CfgOperation *call;
    size_t index;

    if (expression == NULL || expression->child_count == 0U) {
        return NULL;
    }
    callee = expression->children[0];
    arguments = expression->child_count > 1U ? expression->children[1] : NULL;
    call = operation_new("call",
                         callee != NULL && callee->kind == AST_PLACE
                             ? callee->text
                             : "<indirect>");
    if (call == NULL) {
        return NULL;
    }
    if (callee != NULL && callee->kind != AST_PLACE) {
        if (add_converted_operand(call, callee) != 0) {
            operation_free(call);
            return NULL;
        }
    }
    if (arguments != NULL && arguments->kind == AST_EXPR_LIST) {
        for (index = 0U; index < arguments->child_count; ++index) {
            if (add_converted_operand(call, arguments->children[index]) != 0) {
                operation_free(call);
                return NULL;
            }
        }
    }
    return call;
}

static CfgOperation *convert_indexer(const AstNode *expression) {
    const AstNode *base;
    const AstNode *indices;
    CfgOperation *index_operation;
    size_t index;

    if (expression == NULL || expression->child_count == 0U) {
        return NULL;
    }
    base = expression->children[0];
    indices = expression->child_count > 1U ? expression->children[1] : NULL;
    index_operation = operation_new("index", NULL);
    if (index_operation == NULL || add_converted_operand(index_operation, base) != 0) {
        operation_free(index_operation);
        return NULL;
    }
    if (indices != NULL && indices->kind == AST_EXPR_LIST) {
        for (index = 0U; index < indices->child_count; ++index) {
            if (add_converted_operand(index_operation, indices->children[index]) != 0) {
                operation_free(index_operation);
                return NULL;
            }
        }
    }
    return index_operation;
}

static CfgOperation *convert_expression(const AstNode *expression) {
    CfgOperation *operation;
    size_t index;

    if (expression == NULL) {
        return NULL;
    }
    switch (expression->kind) {
        case AST_PLACE:
            return operation_new("get", expression->text);

        case AST_LITERAL_BOOL:
        case AST_LITERAL_STRING:
        case AST_LITERAL_CHAR:
        case AST_LITERAL_HEX:
        case AST_LITERAL_BITS:
        case AST_LITERAL_DEC:
            return operation_new("const", expression->text);

        case AST_BINARY:
            if (expression->text != NULL &&
                (strcmp(expression->text, ":=") == 0 ||
                 strcmp(expression->text, "+=") == 0 ||
                 strcmp(expression->text, "-=") == 0 ||
                 strcmp(expression->text, "*=") == 0 ||
                 strcmp(expression->text, "/=") == 0)) {
                return convert_assignment(expression);
            }
            if (expression->child_count < 2U) {
                return NULL;
            }
            operation = operation_new(binary_opcode(expression->text), NULL);
            if (operation == NULL ||
                add_converted_operand(operation, expression->children[0]) != 0 ||
                add_converted_operand(operation, expression->children[1]) != 0) {
                operation_free(operation);
                return NULL;
            }
            return operation;

        case AST_UNARY:
            if (expression->child_count == 0U) {
                return NULL;
            }
            operation = operation_new(unary_opcode(expression->text), NULL);
            if (operation == NULL ||
                add_converted_operand(operation, expression->children[0]) != 0) {
                operation_free(operation);
                return NULL;
            }
            return operation;

        case AST_PARENTHESES:
            return expression->child_count > 0U
                       ? convert_expression(expression->children[0])
                       : NULL;

        case AST_CALL:
            return convert_call(expression);

        case AST_INDEXER:
            return convert_indexer(expression);

        case AST_EXPRESSION_STATEMENT:
            return expression->child_count > 0U
                       ? convert_expression(expression->children[0])
                       : NULL;

        case AST_BREAK:
            return operation_new("break", NULL);

        case AST_EXPR_LIST:
            operation = operation_new("arguments", NULL);
            if (operation == NULL) {
                return NULL;
            }
            for (index = 0U; index < expression->child_count; ++index) {
                if (add_converted_operand(operation, expression->children[index]) != 0) {
                    operation_free(operation);
                    return NULL;
                }
            }
            return operation;

        default:
            return NULL;
    }
}

/*
 * A control-flow condition is an operation in its own right.  Keep the
 * control construct as the operation-tree root and attach the converted
 * condition expression as its operand.  This is important for literal
 * conditions: "if 1" must become if(const 1), not just const 1.
 */
static CfgOperation *convert_control_operation(const char *opcode,
                                               const AstNode *condition_ast) {
    CfgOperation *control;
    CfgOperation *condition;

    if (opcode == NULL || condition_ast == NULL) {
        return NULL;
    }
    control = operation_new(opcode, NULL);
    if (control == NULL) {
        return NULL;
    }
    condition = convert_expression(condition_ast);
    if (condition == NULL) {
        operation_free(control);
        return NULL;
    }
    if (operation_add_operand(control, condition) != 0) {
        operation_free(condition);
        operation_free(control);
        return NULL;
    }
    return control;
}

typedef struct PendingBreaks {
    CfgOperation **items;
    size_t count;
    size_t capacity;
    struct PendingBreaks *previous;
} PendingBreaks;

typedef struct BuildState {
    CfgResult *result;
    CfgSubprogram *subprogram;
    PendingBreaks *loop_breaks;
} BuildState;

static CfgOperation *build_statement(BuildState *state,
                                     const AstNode *statement,
                                     CfgOperation *continuation);

static int pending_break_add(PendingBreaks *breaks, CfgOperation *operation) {
    if (breaks == NULL || operation == NULL ||
        grow_array((void **)&breaks->items,
                   sizeof(*breaks->items),
                   &breaks->capacity,
                   breaks->count + 1U) != 0) {
        return -1;
    }
    breaks->items[breaks->count++] = operation;
    return 0;
}

static int pending_breaks_resolve(BuildState *state,
                                  PendingBreaks *breaks,
                                  CfgOperation *continuation) {
    size_t index;
    int status = 0;

    if (state == NULL || breaks == NULL || continuation == NULL) {
        return -1;
    }
    for (index = 0U; index < breaks->count; ++index) {
        if (graph_add_edge(&state->subprogram->graph,
                           breaks->items[index],
                           continuation,
                           NULL) != 0) {
            status = -1;
            break;
        }
    }
    free(breaks->items);
    breaks->items = NULL;
    breaks->count = 0U;
    breaks->capacity = 0U;
    return status;
}

static CfgOperation *build_sequence(BuildState *state,
                                    const AstNode *container,
                                    CfgOperation *continuation) {
    CfgOperation *next = continuation;
    size_t index;

    if (container == NULL) {
        return next;
    }
    /* Build backwards so each operation can be connected to its successor. */
    for (index = container->child_count; index > 0U; --index) {
        next = build_statement(state, container->children[index - 1U], next);
    }
    return next;
}

static CfgOperation *build_if(BuildState *state,
                              const AstNode *statement,
                              CfgOperation *continuation) {
    CfgOperation *condition;
    CfgOperation *then_entry;
    CfgOperation *else_entry;
    const AstNode *else_ast = NULL;

    if (statement->child_count < 2U) {
        (void)error_add(state->result,
                        state->subprogram->source_file,
                        state->subprogram->name,
                        0U, 0U,
                        "malformed if node: expected condition and then branch");
        return continuation;
    }
    condition = convert_control_operation("if", statement->children[0]);
    if (condition == NULL) {
        (void)error_add(state->result,
                        state->subprogram->source_file,
                        state->subprogram->name,
                        0U, 0U,
                        "cannot convert if condition to operations");
        return continuation;
    }
    /* The IF operation, with its condition as an operand, is the CFG vertex. */
    if (graph_register_operation(&state->subprogram->graph, condition) != 0) {
        operation_free(condition);
        return NULL;
    }

    if (statement->child_count > 2U) {
        else_ast = statement->children[2];
    }
    then_entry = build_statement(state, statement->children[1], continuation);
    else_entry = else_ast != NULL
                     ? build_statement(state, else_ast, continuation)
                     : continuation;
    if (then_entry == NULL || else_entry == NULL ||
        graph_add_edge(&state->subprogram->graph, condition, then_entry, "true") != 0 ||
        graph_add_edge(&state->subprogram->graph, condition, else_entry, "false") != 0) {
        return NULL;
    }
    return condition;
}

static CfgOperation *build_while(BuildState *state,
                                 const AstNode *statement,
                                 CfgOperation *continuation) {
    CfgOperation *condition;
    CfgOperation *body_entry;
    PendingBreaks loop_breaks;

    if (statement->child_count < 2U) {
        (void)error_add(state->result,
                        state->subprogram->source_file,
                        state->subprogram->name,
                        0U, 0U,
                        "malformed while node: expected condition and body");
        return continuation;
    }
    condition = convert_control_operation("while", statement->children[0]);
    if (condition == NULL) {
        (void)error_add(state->result,
                        state->subprogram->source_file,
                        state->subprogram->name,
                        0U, 0U,
                        "cannot convert while condition to operations");
        return NULL;
    }
    if (graph_register_operation(&state->subprogram->graph, condition) != 0) {
        operation_free(condition);
        return NULL;
    }

    memset(&loop_breaks, 0, sizeof(loop_breaks));
    loop_breaks.previous = state->loop_breaks;
    state->loop_breaks = &loop_breaks;
    body_entry = build_statement(state, statement->children[1], condition);
    state->loop_breaks = loop_breaks.previous;

    if (body_entry == NULL || continuation == NULL) {
        free(loop_breaks.items);
        return NULL;
    }
    if (pending_breaks_resolve(state, &loop_breaks, continuation) != 0 ||
        graph_add_edge(&state->subprogram->graph, condition, body_entry, "true") != 0 ||
        graph_add_edge(&state->subprogram->graph, condition, continuation, "false") != 0) {
        free(loop_breaks.items);
        return NULL;
    }
    return condition;
}

static CfgOperation *build_repeat(BuildState *state,
                                  const AstNode *statement,
                                  CfgOperation *continuation) {
    CfgOperation *condition;
    CfgOperation *body_entry;
    PendingBreaks loop_breaks;
    int is_while;

    if (statement->child_count < 2U) {
        (void)error_add(state->result,
                        state->subprogram->source_file,
                        state->subprogram->name,
                        0U, 0U,
                        "malformed repeat node: expected body and condition");
        return continuation;
    }
    condition = convert_expression(statement->children[1]);
    if (condition == NULL) {
        return NULL;
    }
    if (graph_register_operation(&state->subprogram->graph, condition) != 0) {
        operation_free(condition);
        return NULL;
    }

    memset(&loop_breaks, 0, sizeof(loop_breaks));
    loop_breaks.previous = state->loop_breaks;
    state->loop_breaks = &loop_breaks;
    body_entry = build_statement(state, statement->children[0], condition);
    state->loop_breaks = loop_breaks.previous;

    if (body_entry == NULL || continuation == NULL) {
        free(loop_breaks.items);
        return NULL;
    }
    if (pending_breaks_resolve(state, &loop_breaks, continuation) != 0) {
        return NULL;
    }
    is_while = statement->text != NULL && strcmp(statement->text, "while") == 0;
    if (is_while) {
        if (graph_add_edge(&state->subprogram->graph, condition, body_entry, "true") != 0 ||
            graph_add_edge(&state->subprogram->graph, condition, continuation, "false") != 0) {
            return NULL;
        }
    }
    else {
        if (graph_add_edge(&state->subprogram->graph, condition, continuation, "true") != 0 ||
            graph_add_edge(&state->subprogram->graph, condition, body_entry, "false") != 0) {
            return NULL;
        }
    }
    return body_entry;
}

static CfgOperation *build_statement(BuildState *state,
                                     const AstNode *statement,
                                     CfgOperation *continuation) {
    CfgOperation *operation;

    if (state == NULL || statement == NULL) {
        return continuation;
    }

    switch (statement->kind) {
        case AST_EMPTY:
            return continuation;

        case AST_BLOCK:
            return build_sequence(state, statement, continuation);

        case AST_EXPRESSION_STATEMENT:
            operation = statement->child_count > 0U
                            ? convert_expression(statement->children[0])
                            : NULL;
            if (operation == NULL) {
                (void)error_add(state->result,
                                state->subprogram->source_file,
                                state->subprogram->name,
                                0U, 0U,
                                "cannot convert expression statement to operations");
                return continuation;
            }
            if (graph_register_operation(&state->subprogram->graph, operation) != 0) {
                operation_free(operation);
                return NULL;
            }
            if (continuation != NULL &&
                graph_add_edge(&state->subprogram->graph, operation, continuation, NULL) != 0) {
                return NULL;
            }
            return operation;

        case AST_BREAK:
            operation = graph_add_operation(&state->subprogram->graph, "break", NULL);
            if (operation == NULL) {
                return NULL;
            }
            if (state->loop_breaks == NULL) {
                (void)error_add(state->result,
                                state->subprogram->source_file,
                                state->subprogram->name,
                                0U, 0U,
                                "break statement is outside a loop");
            }
            else if (pending_break_add(state->loop_breaks, operation) != 0) {
                return NULL;
            }
            return operation;

        case AST_IF:
            return build_if(state, statement, continuation);

        case AST_WHILE:
            return build_while(state, statement, continuation);

        case AST_REPEAT:
            return build_repeat(state, statement, continuation);

        default:
            (void)error_add(state->result,
                            state->subprogram->source_file,
                            state->subprogram->name,
                            0U, 0U,
                            "unsupported statement node: %s",
                            ast_kind_name(statement->kind));
            return continuation;
    }
}

static CfgSubprogram *result_add_subprogram(CfgResult *result) {
    CfgSubprogram *subprogram;

    if (grow_array((void **)&result->subprograms,
                   sizeof(*result->subprograms),
                   &result->subprogram_capacity,
                   result->subprogram_count + 1U) != 0) {
        return NULL;
    }
    subprogram = &result->subprograms[result->subprogram_count++];
    memset(subprogram, 0, sizeof(*subprogram));
    return subprogram;
}

static int local_add(CfgSubprogram *subprogram,
                     const char *name,
                     const char *type_name) {
    CfgLocalVariable *local;
    if (subprogram == NULL || name == NULL ||
        grow_array((void **)&subprogram->locals,
                   sizeof(*subprogram->locals),
                   &subprogram->local_capacity,
                   subprogram->local_count + 1U) != 0) {
        return -1;
    }
    local = &subprogram->locals[subprogram->local_count];
    memset(local, 0, sizeof(*local));
    local->name = cfg_strdup(name);
    local->type_name = type_name != NULL ? cfg_strdup(type_name) : NULL;
    if (local->name == NULL || (type_name != NULL && local->type_name == NULL)) {
        free(local->name);
        free(local->type_name);
        memset(local, 0, sizeof(*local));
        return -1;
    }
    subprogram->local_count += 1U;
    return 0;
}

static int collect_local_variables(CfgSubprogram *subprogram,
                                   const AstNode *body_ast) {
    const AstNode *section;
    size_t i;
    if (subprogram == NULL || body_ast == NULL) {
        return 0;
    }
    section = find_child_kind(body_ast, AST_VAR_SECTION);
    if (section == NULL) {
        return 0;
    }
    for (i = 0U; i < section->child_count; ++i) {
        const AstNode *declaration = section->children[i];
        const AstNode *identifiers;
        char *type_name = NULL;
        size_t j;
        if (declaration == NULL || declaration->kind != AST_VAR_DECLARATION ||
            declaration->child_count == 0U) {
            continue;
        }
        identifiers = declaration->children[0];
        if (declaration->child_count > 1U && declaration->children[1] != NULL) {
            type_name = type_to_string(declaration->children[1]);
            if (type_name == NULL) {
                return -1;
            }
        }
        if (identifiers != NULL && identifiers->kind == AST_IDENTIFIER_LIST) {
            for (j = 0U; j < identifiers->child_count; ++j) {
                const AstNode *identifier = identifiers->children[j];
                if (identifier != NULL && identifier->kind == AST_IDENTIFIER &&
                    identifier->text != NULL &&
                    local_add(subprogram, identifier->text, type_name) != 0) {
                    free(type_name);
                    return -1;
                }
            }
        }
        free(type_name);
    }
    return 0;
}

static int build_function(CfgResult *result,
                          const char *source_file,
                          const AstNode *function) {
    const AstNode *signature_ast;
    const AstNode *body_ast;
    const AstNode *block_ast;
    CfgSubprogram *subprogram;
    BuildState state;
    CfgOperation *first_operation;

    signature_ast = find_child_kind(function, AST_SIGNATURE);
    body_ast = find_child_kind(function, AST_BODY);
    if (signature_ast == NULL) {
        return error_add(result, source_file, "<unknown>", 0U, 0U,
                         "function node has no signature");
    }

    subprogram = result_add_subprogram(result);
    if (subprogram == NULL) {
        return -1;
    }
    subprogram->name = cfg_strdup(signature_ast->text != NULL
                                      ? signature_ast->text
                                      : "<anonymous>");
    subprogram->source_file = cfg_strdup(source_file != NULL
                                             ? source_file
                                             : "<unknown>");
    if (subprogram->name == NULL || subprogram->source_file == NULL ||
        signature_from_ast(&subprogram->signature, signature_ast) != 0) {
        return -1;
    }

    subprogram->graph.entry = graph_add_operation(&subprogram->graph, "entry", NULL);
    subprogram->graph.exit_operation = graph_add_operation(&subprogram->graph, "exit", NULL);
    if (subprogram->graph.entry == NULL || subprogram->graph.exit_operation == NULL) {
        return -1;
    }

    if (body_ast == NULL) {
        subprogram->has_body = 0;
        return graph_add_edge(&subprogram->graph,
                              subprogram->graph.entry,
                              subprogram->graph.exit_operation,
                              NULL);
    }

    subprogram->has_body = 1;
    if (collect_local_variables(subprogram, body_ast) != 0) {
        (void)error_add(result, source_file, subprogram->name, 0U, 0U,
                        "failed to collect local variable declarations");
        return -1;
    }
    block_ast = find_child_kind(body_ast, AST_BLOCK);
    if (block_ast == NULL) {
        (void)error_add(result, source_file, subprogram->name, 0U, 0U,
                        "function body has no block");
        return graph_add_edge(&subprogram->graph,
                              subprogram->graph.entry,
                              subprogram->graph.exit_operation,
                              NULL);
    }

    state.result = result;
    state.subprogram = subprogram;
    state.loop_breaks = NULL;
    first_operation = build_sequence(&state,
                                    block_ast,
                                    subprogram->graph.exit_operation);
    if (first_operation == NULL) {
        first_operation = subprogram->graph.exit_operation;
    }
    return graph_add_edge(&subprogram->graph,
                          subprogram->graph.entry,
                          first_operation,
                          NULL);
}

static int collect_functions(CfgResult *result,
                             const char *source_file,
                             const AstNode *tree) {
    size_t index;

    if (tree == NULL || tree->kind != AST_PROGRAM) {
        return error_add(result, source_file, "<program>", 0U, 0U,
                         "parse tree root is not a program node");
    }
    for (index = 0U; index < tree->child_count; ++index) {
        const AstNode *child = tree->children[index];
        if (child != NULL && child->kind == AST_FUNCTION &&
            build_function(result, source_file, child) != 0) {
            (void)error_add(result, source_file, "<program>", 0U, 0U,
                            "failed to build control-flow graph for a function");
        }
    }
    return 0;
}

CfgResult *cfg_build(const CfgInputSet *inputs) {
    CfgResult *result;
    size_t index;

    if (inputs == NULL || (inputs->count > 0U && inputs->items == NULL)) {
        return NULL;
    }
    result = calloc(1U, sizeof(*result));
    if (result == NULL) {
        return NULL;
    }
    for (index = 0U; index < inputs->count; ++index) {
        (void)collect_functions(result,
                               inputs->items[index].source_file,
                               inputs->items[index].parse_tree);
    }
    return result;
}

void cfg_result_free(CfgResult *result) {
    size_t index;

    if (result == NULL) {
        return;
    }
    for (index = 0U; index < result->subprogram_count; ++index) {
        CfgSubprogram *subprogram = &result->subprograms[index];
        size_t local_index;
        free(subprogram->name);
        free(subprogram->source_file);
        for (local_index = 0U; local_index < subprogram->local_count; ++local_index) {
            free(subprogram->locals[local_index].name);
            free(subprogram->locals[local_index].type_name);
        }
        free(subprogram->locals);
        signature_free(&subprogram->signature);
        graph_free(&subprogram->graph);
    }
    free(result->subprograms);
    error_list_free(&result->errors);
    free(result);
}

/* ------------------------------ DOT output ------------------------------ */

static void dot_write_escaped(FILE *output, const char *text) {
    const unsigned char *cursor = (const unsigned char *)text;

    if (text == NULL) {
        return;
    }
    while (*cursor != '\0') {
        switch (*cursor) {
            case '"': fputs("\\\"", output); break;
            case '\\': fputs("\\\\", output); break;
            case '\n': fputs("\\n", output); break;
            case '\r': break;
            case '\t': fputs("    ", output); break;
            default: fputc((int)*cursor, output); break;
        }
        ++cursor;
    }
}

static void dot_write_wrapped_line(FILE *output, const char *line) {
    const size_t width = 34U;
    size_t length;
    size_t indent = 0U;
    size_t position;

    if (output == NULL || line == NULL) {
        return;
    }
    length = strlen(line);
    while (indent < length && line[indent] == ' ') {
        ++indent;
    }
    position = indent;
    if (position == length) {
        dot_write_escaped(output, line);
        fputs("\\n", output);
        return;
    }

    while (position < length) {
        size_t available = width > indent ? width - indent : width;
        size_t remaining = length - position;
        size_t chunk = remaining < available ? remaining : available;
        size_t split = chunk;
        size_t index;
        char *part;
        size_t prefix_index;

        if (chunk < remaining) {
            for (index = chunk; index > 0U; --index) {
                if (line[position + index - 1U] == ' ') {
                    split = index - 1U;
                    break;
                }
            }
            if (split == 0U) {
                split = chunk;
            }
        }
        while (split > 0U && line[position + split - 1U] == ' ') {
            --split;
        }
        if (split == 0U) {
            split = chunk;
        }

        for (prefix_index = 0U; prefix_index < indent; ++prefix_index) {
            fputc(' ', output);
        }
        part = malloc(split + 1U);
        if (part == NULL) {
            return;
        }
        memcpy(part, line + position, split);
        part[split] = '\0';
        dot_write_escaped(output, part);
        free(part);
        fputs("\\n", output);
        position += split;
        while (position < length && line[position] == ' ') {
            ++position;
        }
    }
}

static char *make_operation_line(const CfgOperation *operation, size_t depth) {
    size_t indent;
    size_t opcode_length;
    size_t value_length;
    size_t total;
    char *line;

    if (operation == NULL || depth > SIZE_MAX / 2U) {
        return NULL;
    }
    indent = depth * 2U;
    opcode_length = strlen(operation->opcode != NULL ? operation->opcode : "operation");
    value_length = operation->value != NULL ? strlen(operation->value) + 1U : 0U;
    if (indent > SIZE_MAX - opcode_length - value_length - 1U) {
        return NULL;
    }
    total = indent + opcode_length + value_length + 1U;
    line = malloc(total);
    if (line == NULL) {
        return NULL;
    }
    memset(line, ' ', indent);
    (void)snprintf(line + indent,
                   total - indent,
                   "%s%s%s",
                   operation->opcode != NULL ? operation->opcode : "operation",
                   operation->value != NULL ? " " : "",
                   operation->value != NULL ? operation->value : "");
    return line;
}

static void dot_write_operation(FILE *output,
                                const CfgOperation *operation,
                                size_t depth) {
    size_t index;
    char *line;

    if (operation == NULL) {
        return;
    }
    line = make_operation_line(operation, depth);
    if (line == NULL) {
        return;
    }
    dot_write_wrapped_line(output, line);
    free(line);
    for (index = 0U; index < operation->operand_count; ++index) {
        dot_write_operation(output, operation->operands[index], depth + 1U);
    }
}

typedef struct DotOperationMap {
    const CfgOperation **operations;
    size_t count;
    size_t capacity;
} DotOperationMap;

static size_t dot_map_find(const DotOperationMap *map,
                           const CfgOperation *operation) {
    size_t index;
    if (map == NULL || operation == NULL) {
        return SIZE_MAX;
    }
    for (index = 0U; index < map->count; ++index) {
        if (map->operations[index] == operation) {
            return index;
        }
    }
    return SIZE_MAX;
}

static int dot_collect_reachable(const CfgGraph *graph,
                                 const CfgOperation *operation,
                                 DotOperationMap *map) {
    size_t index;

    if (graph == NULL || operation == NULL || map == NULL) {
        return 0;
    }
    if (dot_map_find(map, operation) != SIZE_MAX) {
        return 0;
    }
    if (grow_array((void **)&map->operations,
                   sizeof(*map->operations),
                   &map->capacity,
                   map->count + 1U) != 0) {
        return -1;
    }
    map->operations[map->count++] = operation;

    for (index = 0U; index < graph->edge_count; ++index) {
        if (graph->edges[index].source == operation) {
            if (dot_collect_reachable(graph, graph->edges[index].destination, map) != 0) {
                return -1;
            }
        }
    }
    return 0;
}

static int dot_is_branch_vertex(const CfgGraph *graph,
                                const CfgOperation *operation) {
    size_t index;

    if (graph == NULL || operation == NULL) {
        return 0;
    }
    for (index = 0U; index < graph->edge_count; ++index) {
        const CfgEdge *edge = &graph->edges[index];
        if (edge->source == operation && edge->label != NULL &&
            (strcmp(edge->label, "true") == 0 ||
             strcmp(edge->label, "false") == 0)) {
            return 1;
        }
    }
    return 0;
}

static void dot_write_signature(FILE *output, const CfgSubprogram *subprogram) {
    size_t index;

    dot_write_escaped(output, subprogram->name != NULL ? subprogram->name : "<anonymous>");
    fputc('(', output);
    for (index = 0U; index < subprogram->signature.parameter_count; ++index) {
        const CfgParameter *parameter = &subprogram->signature.parameters[index];
        if (index > 0U) {
            fputs(", ", output);
        }
        dot_write_escaped(output, parameter->name);
        if (parameter->type_name != NULL) {
            fputs(": ", output);
            dot_write_escaped(output, parameter->type_name);
        }
    }
    fputc(')', output);
    if (subprogram->signature.return_type != NULL) {
        fputs(": ", output);
        dot_write_escaped(output, subprogram->signature.return_type);
    }
}

int cfg_write_subprogram_dot(const CfgSubprogram *subprogram, FILE *output) {
    DotOperationMap map;
    size_t index;
    int status = 0;

    if (subprogram == NULL || output == NULL) {
        return -1;
    }
    memset(&map, 0, sizeof(map));
    if (dot_collect_reachable(&subprogram->graph,
                              subprogram->graph.entry,
                              &map) != 0) {
        free((void *)map.operations);
        return -1;
    }

    fprintf(output,
            "digraph cfg {\n"
            "  rankdir=TB;\n"
            "  graph [pad=0.2, nodesep=0.35, ranksep=0.55];\n"
            "  node [style=rounded, fontname=\"DejaVu Sans Mono\", fontsize=10, margin=\"0.12,0.08\"];\n"
            "  edge [fontname=\"DejaVu Sans Mono\", fontsize=9];\n"
            "  label=\"function ");
    dot_write_signature(output, subprogram);
    fputs("\\nsource: ", output);
    dot_write_escaped(output, subprogram->source_file);
    fputs("\";\n", output);

    for (index = 0U; index < map.count; ++index) {
        const CfgOperation *operation = map.operations[index];
        fprintf(output, "  n%zu [label=\"", index);
        dot_write_operation(output, operation, 0U);
        if (operation == subprogram->graph.entry || operation == subprogram->graph.exit_operation) {
            fputs("\", shape=ellipse];\n", output);
        }
        else if (dot_is_branch_vertex(&subprogram->graph, operation)) {
            fputs("\", shape=diamond];\n", output);
        }
        else {
            fputs("\", shape=box];\n", output);
        }
    }

    for (index = 0U; index < subprogram->graph.edge_count; ++index) {
        const CfgEdge *edge = &subprogram->graph.edges[index];
        size_t from = dot_map_find(&map, edge->source);
        size_t to = dot_map_find(&map, edge->destination);
        if (from == SIZE_MAX || to == SIZE_MAX) {
            continue;
        }
        if (edge->label != NULL) {
            fprintf(output, "  n%zu -> n%zu [label=\"", from, to);
            dot_write_escaped(output, edge->label);
            fputs("\"];\n", output);
        }
        else {
            fprintf(output, "  n%zu -> n%zu;\n", from, to);
        }
    }
    fputs("}\n", output);
    if (ferror(output)) {
        status = -1;
    }
    free((void *)map.operations);
    return status;
}

static int operation_contains_call(const CfgOperation *operation,
                                   const char *function_name) {
    size_t index;

    if (operation == NULL || function_name == NULL) {
        return 0;
    }
    if (operation->opcode != NULL && strcmp(operation->opcode, "call") == 0 &&
        operation->value != NULL && strcmp(operation->value, function_name) == 0) {
        return 1;
    }
    for (index = 0U; index < operation->operand_count; ++index) {
        if (operation_contains_call(operation->operands[index], function_name)) {
            return 1;
        }
    }
    return 0;
}

static int subprogram_calls(const CfgSubprogram *source,
                            const char *target_name) {
    size_t index;

    if (source == NULL || target_name == NULL) {
        return 0;
    }
    for (index = 0U; index < source->graph.vertex_count; ++index) {
        if (operation_contains_call(source->graph.vertices[index], target_name)) {
            return 1;
        }
    }
    return 0;
}

int cfg_write_call_graph_dot(const CfgResult *result, FILE *output) {
    size_t source_index;
    size_t target_index;

    if (result == NULL || output == NULL) {
        return -1;
    }
    fputs("digraph call_graph {\n", output);
    fputs("  rankdir=LR;\n", output);
    fputs("  node [shape=box, fontname=\"DejaVu Sans Mono\", fontsize=10];\n", output);

    for (source_index = 0U; source_index < result->subprogram_count; ++source_index) {
        const CfgSubprogram *subprogram = &result->subprograms[source_index];
        fprintf(output, "  f%zu [label=\"", source_index);
        dot_write_escaped(output, subprogram->name);
        fputs("\\n", output);
        dot_write_escaped(output, subprogram->source_file);
        fputs("\"];\n", output);
    }

    for (source_index = 0U; source_index < result->subprogram_count; ++source_index) {
        const CfgSubprogram *source = &result->subprograms[source_index];
        for (target_index = 0U; target_index < result->subprogram_count; ++target_index) {
            const CfgSubprogram *target = &result->subprograms[target_index];
            if (subprogram_calls(source, target->name)) {
                fprintf(output, "  f%zu -> f%zu;\n", source_index, target_index);
            }
        }
    }
    fputs("}\n", output);
    return ferror(output) ? -1 : 0;
}
