#ifndef CFG_H
#define CFG_H

#include <stddef.h>
#include <stdio.h>

#include "ast.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A CFG vertex is an operation tree.  The root operation is the vertex,
 * while its operands describe the operation itself.  No AST nodes are
 * retained by the CFG result.
 */
typedef struct CfgOperation CfgOperation;

struct CfgOperation {
    char *opcode;
    char *value;
    CfgOperation **operands;
    size_t operand_count;
    size_t operand_capacity;
};

/*
 * Control-flow relations are stored separately from vertices.  A NULL label
 * denotes an unconditional edge; "true" and "false" label branch edges.
 */
typedef struct CfgEdge {
    CfgOperation *source;
    CfgOperation *destination;
    const char *label;
} CfgEdge;

typedef struct CfgGraph {
    CfgOperation **vertices;
    size_t vertex_count;
    size_t vertex_capacity;
    CfgEdge *edges;
    size_t edge_count;
    size_t edge_capacity;
    CfgOperation *entry;
    CfgOperation *exit_operation;
} CfgGraph;

typedef struct CfgParameter {
    char *name;
    char *type_name;
} CfgParameter;

typedef struct CfgSignature {
    CfgParameter *parameters;
    size_t parameter_count;
    size_t parameter_capacity;
    char *return_type;
} CfgSignature;

typedef struct CfgLocalVariable {
    char *name;
    char *type_name; /* NULL means dynamically typed / inferred at runtime. */
} CfgLocalVariable;

typedef struct CfgSubprogram {
    char *name;
    CfgSignature signature;
    CfgLocalVariable *locals;
    size_t local_count;
    size_t local_capacity;
    char *source_file;
    int has_body;
    CfgGraph graph;
} CfgSubprogram;

typedef struct CfgError {
    char *source_file;
    char *function_name;
    size_t line;
    size_t column;
    char *message;
} CfgError;

typedef struct CfgErrorList {
    CfgError *items;
    size_t count;
    size_t capacity;
} CfgErrorList;

/* Input trees are borrowed from the parser and are never stored in CfgResult. */
typedef struct CfgInputFile {
    const char *source_file;
    const AstNode *parse_tree;
} CfgInputFile;

typedef struct CfgInputSet {
    const CfgInputFile *items;
    size_t count;
} CfgInputSet;

typedef struct CfgResult {
    CfgSubprogram *subprograms;
    size_t subprogram_count;
    size_t subprogram_capacity;
    CfgErrorList errors;
} CfgResult;

CfgResult *cfg_build(const CfgInputSet *inputs);
void cfg_result_free(CfgResult *result);

/* These functions only serialize existing graphs; they never print errors. */
int cfg_write_subprogram_dot(const CfgSubprogram *subprogram, FILE *output);
int cfg_write_call_graph_dot(const CfgResult *result, FILE *output);

#ifdef __cplusplus
}
#endif

#endif
