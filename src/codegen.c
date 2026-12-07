#include "codegen.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define VM_SLOT_SIZE 16U
#define VM_STATIC_DATA_LIMIT 4096U
#define VM_MAX_FRAME_SIZE 0x7000U

typedef struct FunctionLayout {
    const CfgSubprogram *subprogram;
    char *label;
    char **vertex_labels;
    size_t vertex_count;
    size_t *order;
    size_t order_count;
    size_t next_temp_offset;
    size_t frame_size;
    VmCodeFragment *fragment;
} FunctionLayout;

typedef struct GenContext {
    CodegenResult *result;
    const CfgResult *analysis;
    FunctionLayout *layouts;
    size_t layout_count;
    FunctionLayout *current;
} GenContext;

static char *cg_strdup(const char *text) {
    size_t length;
    char *copy;
    if (text == NULL) return NULL;
    length = strlen(text);
    if (length == SIZE_MAX) return NULL;
    copy = (char *)malloc(length + 1U);
    if (copy == NULL) return NULL;
    memcpy(copy, text, length + 1U);
    return copy;
}

static char *cg_format(const char *format, ...) {
    va_list ap, copy;
    int length;
    char *text;
    va_start(ap, format);
    va_copy(copy, ap);
    length = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (length < 0) { va_end(ap); return NULL; }
    text = (char *)malloc((size_t)length + 1U);
    if (text != NULL) (void)vsnprintf(text, (size_t)length + 1U, format, ap);
    va_end(ap);
    return text;
}

static int grow(void **buffer, size_t element_size, size_t *capacity, size_t need) {
    size_t next;
    void *resized;
    if (buffer == NULL || capacity == NULL || element_size == 0U) return -1;
    if (*capacity >= need) return 0;
    next = *capacity == 0U ? 4U : *capacity;
    while (next < need) {
        if (next > SIZE_MAX / 2U) return -1;
        next *= 2U;
    }
    if (next > SIZE_MAX / element_size) return -1;
    resized = realloc(*buffer, next * element_size);
    if (resized == NULL) return -1;
    *buffer = resized;
    *capacity = next;
    return 0;
}

static int error_add(CodegenResult *result,
                     const char *source_file,
                     const char *function_name,
                     const char *format, ...) {
    CodegenError *error;
    va_list ap, copy;
    int length;
    if (result == NULL || format == NULL ||
        grow((void **)&result->errors.items, sizeof(*result->errors.items),
             &result->errors.capacity, result->errors.count + 1U) != 0) return -1;
    error = &result->errors.items[result->errors.count];
    memset(error, 0, sizeof(*error));
    error->source_file = cg_strdup(source_file != NULL ? source_file : "<unknown>");
    error->function_name = cg_strdup(function_name != NULL ? function_name : "<unknown>");
    if (error->source_file == NULL || error->function_name == NULL) {
        free(error->source_file); free(error->function_name); memset(error, 0, sizeof(*error)); return -1;
    }
    va_start(ap, format);
    va_copy(copy, ap);
    length = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (length < 0) { va_end(ap); free(error->source_file); free(error->function_name); return -1; }
    error->message = (char *)malloc((size_t)length + 1U);
    if (error->message == NULL) { va_end(ap); free(error->source_file); free(error->function_name); return -1; }
    (void)vsnprintf(error->message, (size_t)length + 1U, format, ap);
    va_end(ap);
    result->errors.count++;
    result->success = 0;
    return 0;
}

static void instruction_free(VmInstruction *instruction) {
    size_t i;
    if (instruction == NULL) return;
    free(instruction->label);
    free(instruction->mnemonic);
    for (i = 0U; i < instruction->operand_count; ++i) free(instruction->operands[i]);
    free(instruction->operands);
    memset(instruction, 0, sizeof(*instruction));
}

static void program_free(VmProgram *program) {
    size_t i, j;
    if (program == NULL) return;
    for (i = 0U; i < program->fragment_count; ++i) {
        VmCodeFragment *fragment = &program->fragments[i];
        free(fragment->name);
        for (j = 0U; j < fragment->instruction_count; ++j)
            instruction_free(&fragment->instructions[j]);
        free(fragment->instructions);
        for (j = 0U; j < fragment->frame_slot_count; ++j) {
            free(fragment->frame_slots[j].name);
            free(fragment->frame_slots[j].type_name);
        }
        free(fragment->frame_slots);
    }
    for (i = 0U; i < program->data_count; ++i) {
        free(program->data_items[i].label);
        free(program->data_items[i].bytes);
    }
    free(program->fragments);
    free(program->data_items);
    free(program->entry_label);
    memset(program, 0, sizeof(*program));
}

void codegen_result_free(CodegenResult *result) {
    size_t i;
    if (result == NULL) return;
    program_free(&result->program);
    for (i = 0U; i < result->errors.count; ++i) {
        free(result->errors.items[i].source_file);
        free(result->errors.items[i].function_name);
        free(result->errors.items[i].message);
    }
    free(result->errors.items);
    free(result);
}

static VmCodeFragment *fragment_add(VmProgram *program, const char *name) {
    VmCodeFragment *fragment;
    if (grow((void **)&program->fragments, sizeof(*program->fragments),
             &program->fragment_capacity, program->fragment_count + 1U) != 0) return NULL;
    fragment = &program->fragments[program->fragment_count++];
    memset(fragment, 0, sizeof(*fragment));
    fragment->name = cg_strdup(name);
    if (fragment->name == NULL) { program->fragment_count--; return NULL; }
    return fragment;
}

static int instruction_add(VmCodeFragment *fragment,
                           const char *label,
                           const char *mnemonic,
                           size_t operand_count,
                           const char *const *operands) {
    VmInstruction *instruction;
    size_t i;
    if (fragment == NULL || mnemonic == NULL ||
        grow((void **)&fragment->instructions, sizeof(*fragment->instructions),
             &fragment->instruction_capacity, fragment->instruction_count + 1U) != 0) return -1;
    instruction = &fragment->instructions[fragment->instruction_count];
    memset(instruction, 0, sizeof(*instruction));
    instruction->label = label != NULL ? cg_strdup(label) : NULL;
    instruction->mnemonic = cg_strdup(mnemonic);
    if ((label != NULL && instruction->label == NULL) || instruction->mnemonic == NULL) {
        instruction_free(instruction); return -1;
    }
    if (operand_count != 0U) {
        instruction->operands = (char **)calloc(operand_count, sizeof(*instruction->operands));
        if (instruction->operands == NULL) { instruction_free(instruction); return -1; }
        instruction->operand_count = operand_count;
        for (i = 0U; i < operand_count; ++i) {
            instruction->operands[i] = cg_strdup(operands[i]);
            if (instruction->operands[i] == NULL) { instruction_free(instruction); return -1; }
        }
    }
    fragment->instruction_count++;
    return 0;
}

static int label_add(VmCodeFragment *fragment, const char *label) {
    VmInstruction *instruction;
    if (fragment == NULL || label == NULL ||
        grow((void **)&fragment->instructions, sizeof(*fragment->instructions),
             &fragment->instruction_capacity, fragment->instruction_count + 1U) != 0) return -1;
    instruction = &fragment->instructions[fragment->instruction_count];
    memset(instruction, 0, sizeof(*instruction));
    instruction->label = cg_strdup(label);
    if (instruction->label == NULL) return -1;
    fragment->instruction_count++;
    return 0;
}

static int emit0(GenContext *ctx, const char *label, const char *mnemonic) {
    return instruction_add(ctx->current->fragment, label, mnemonic, 0U, NULL);
}

static int emit1(GenContext *ctx, const char *label, const char *mnemonic, const char *a) {
    const char *args[1] = {a};
    return instruction_add(ctx->current->fragment, label, mnemonic, 1U, args);
}

static int emit2(GenContext *ctx, const char *label, const char *mnemonic, const char *a, const char *b) {
    const char *args[2] = {a, b};
    return instruction_add(ctx->current->fragment, label, mnemonic, 2U, args);
}

static int emit3(GenContext *ctx, const char *label, const char *mnemonic,
                 const char *a, const char *b, const char *c) {
    const char *args[3] = {a, b, c};
    return instruction_add(ctx->current->fragment, label, mnemonic, 3U, args);
}

static char *frame_operand(int64_t offset) {
    if (offset >= 0) return cg_format("[FP+%" PRId64 "]", offset);
    return cg_format("[FP-%" PRIu64 "]", (uint64_t)(-offset));
}

static char *sanitize(const char *name) {
    size_t i, n;
    char *out;
    if (name == NULL) return cg_strdup("unnamed");
    n = strlen(name);
    out = (char *)malloc(n + 2U);
    if (out == NULL) return NULL;
    for (i = 0U; i < n; ++i) out[i] = (isalnum((unsigned char)name[i]) || name[i] == '_') ? name[i] : '_';
    if (n == 0U || isdigit((unsigned char)out[0])) {
        memmove(out + 1, out, n);
        out[0] = '_';
        n++;
    }
    out[n] = '\0';
    return out;
}

static size_t vertex_index(const CfgGraph *graph, const CfgOperation *operation) {
    size_t i;
    if (graph == NULL || operation == NULL) return SIZE_MAX;
    for (i = 0U; i < graph->vertex_count; ++i)
        if (graph->vertices[i] == operation) return i;
    return SIZE_MAX;
}

static void dfs_postorder(const CfgGraph *graph, size_t vertex,
                          unsigned char *visited, size_t *postorder,
                          size_t *post_count) {
    size_t i;
    if (vertex >= graph->vertex_count || visited[vertex]) return;
    visited[vertex] = 1U;
    for (i = 0U; i < graph->edge_count; ++i) {
        if (graph->edges[i].source == graph->vertices[vertex]) {
            size_t target = vertex_index(graph, graph->edges[i].destination);
            if (target != SIZE_MAX) dfs_postorder(graph, target, visited, postorder, post_count);
        }
    }
    postorder[(*post_count)++] = vertex;
}

static int build_layout(FunctionLayout *layout,
                        const CfgSubprogram *subprogram, size_t function_index) {
    const CfgGraph *graph = &subprogram->graph;
    unsigned char *visited = NULL;
    size_t *postorder = NULL;
    size_t post_count = 0U, i;
    char *safe_name = sanitize(subprogram->name);
    if (safe_name == NULL) return -1;
    layout->subprogram = subprogram;
    layout->label = cg_format("fn_%zu_%s", function_index, safe_name);
    free(safe_name);
    if (layout->label == NULL) return -1;
    layout->vertex_count = graph->vertex_count;
    layout->vertex_labels = (char **)calloc(graph->vertex_count, sizeof(*layout->vertex_labels));
    layout->order = (size_t *)calloc(graph->vertex_count, sizeof(*layout->order));
    visited = (unsigned char *)calloc(graph->vertex_count, sizeof(*visited));
    postorder = (size_t *)calloc(graph->vertex_count, sizeof(*postorder));
    if ((graph->vertex_count != 0U) &&
        (layout->vertex_labels == NULL || layout->order == NULL || visited == NULL || postorder == NULL)) {
        free(visited); free(postorder); return -1;
    }
    for (i = 0U; i < graph->vertex_count; ++i) {
        layout->vertex_labels[i] = cg_format("%s_b%zu", layout->label, i);
        if (layout->vertex_labels[i] == NULL) { free(visited); free(postorder); return -1; }
    }
    if (graph->entry != NULL) {
        size_t entry = vertex_index(graph, graph->entry);
        if (entry != SIZE_MAX) dfs_postorder(graph, entry, visited, postorder, &post_count);
    }
    for (i = 0U; i < post_count; ++i) layout->order[i] = postorder[post_count - i - 1U];
    layout->order_count = post_count;
    free(visited);
    free(postorder);
    return 0;
}

static FunctionLayout *find_function_layout(GenContext *ctx, const char *name) {
    size_t i;
    if (name == NULL) return NULL;
    for (i = 0U; i < ctx->layout_count; ++i) {
        const CfgSubprogram *candidate = ctx->layouts[i].subprogram;
        if (candidate != NULL && candidate->has_body && candidate->name != NULL &&
            strcmp(candidate->name, name) == 0) return &ctx->layouts[i];
    }
    return NULL;
}

static int find_variable_offset(const FunctionLayout *layout, const char *name, int64_t *offset) {
    const CfgSubprogram *subprogram = layout->subprogram;
    size_t i;
    for (i = 0U; i < subprogram->local_count; ++i) {
        if (strcmp(subprogram->locals[i].name, name) == 0) {
            *offset = (int64_t)(i * VM_SLOT_SIZE);
            return 0;
        }
    }
    for (i = 0U; i < subprogram->signature.parameter_count; ++i) {
        if (strcmp(subprogram->signature.parameters[i].name, name) == 0) {
            size_t distance = 8U + (subprogram->signature.parameter_count - i) * VM_SLOT_SIZE;
            *offset = -(int64_t)distance;
            return 0;
        }
    }
    return -1;
}

static int tag_for_type_name(const char *type_name, unsigned *tag) {
    if (tag == NULL) return -1;
    if (type_name == NULL || *type_name == '\0') { *tag = 0U; return 0; }
    if (strcmp(type_name, "byte") == 0) { *tag = VM_TAG_BYTE; return 0; }
    if (strcmp(type_name, "int") == 0) { *tag = VM_TAG_INT; return 0; }
    if (strcmp(type_name, "uint") == 0) { *tag = VM_TAG_UINT; return 0; }
    if (strcmp(type_name, "long") == 0) { *tag = VM_TAG_LONG; return 0; }
    if (strcmp(type_name, "ulong") == 0) { *tag = VM_TAG_ULONG; return 0; }
    if (strcmp(type_name, "bool") == 0) { *tag = VM_TAG_BOOL; return 0; }
    if (strcmp(type_name, "char") == 0) { *tag = VM_TAG_CHAR; return 0; }
    if (strcmp(type_name, "string") == 0) { *tag = VM_TAG_STRING; return 0; }
    if (strncmp(type_name, "array[", 6U) == 0) { *tag = VM_TAG_ARRAY; return 0; }
    return -1;
}

static const char *variable_type_name(const FunctionLayout *layout, const char *name) {
    size_t i;
    const CfgSubprogram *sub = layout->subprogram;
    for (i = 0U; i < sub->local_count; ++i)
        if (strcmp(sub->locals[i].name, name) == 0) return sub->locals[i].type_name;
    for (i = 0U; i < sub->signature.parameter_count; ++i)
        if (strcmp(sub->signature.parameters[i].name, name) == 0) return sub->signature.parameters[i].type_name;
    return NULL;
}

static int frame_slot_add(VmCodeFragment *fragment, const char *name,
                          const char *type_name, int64_t offset,
                          int is_parameter, int is_temporary) {
    VmFrameSlot *slot;
    if (fragment == NULL || name == NULL ||
        grow((void **)&fragment->frame_slots, sizeof(*fragment->frame_slots),
             &fragment->frame_slot_capacity, fragment->frame_slot_count + 1U) != 0) return -1;
    slot = &fragment->frame_slots[fragment->frame_slot_count];
    memset(slot, 0, sizeof(*slot));
    slot->name = cg_strdup(name);
    slot->type_name = type_name != NULL ? cg_strdup(type_name) : NULL;
    slot->offset = offset;
    slot->is_parameter = is_parameter;
    slot->is_temporary = is_temporary;
    if (slot->name == NULL || (type_name != NULL && slot->type_name == NULL)) {
        free(slot->name);
        free(slot->type_name);
        memset(slot, 0, sizeof(*slot));
        return -1;
    }
    fragment->frame_slot_count++;
    return 0;
}

static char *new_temp(GenContext *ctx) {
    char *operand;
    if (ctx->current->next_temp_offset > VM_MAX_FRAME_SIZE - VM_SLOT_SIZE) {
        (void)error_add(ctx->result, ctx->current->subprogram->source_file,
                        ctx->current->subprogram->name, "function frame exceeds VM limit");
        return NULL;
    }
    {
        size_t offset = ctx->current->next_temp_offset;
        char *temp_name = cg_format("$tmp%zu", ctx->current->fragment->frame_slot_count);
        operand = frame_operand((int64_t)offset);
        if (operand == NULL || temp_name == NULL ||
            frame_slot_add(ctx->current->fragment, temp_name, NULL, (int64_t)offset, 0, 1) != 0) {
            free(operand);
            free(temp_name);
            return NULL;
        }
        free(temp_name);
        ctx->current->next_temp_offset += VM_SLOT_SIZE;
    }
    return operand;
}

static int add_data_item(VmProgram *program, const char *label,
                         const unsigned char *bytes, size_t size) {
    VmDataItem *item;
    if (grow((void **)&program->data_items, sizeof(*program->data_items),
             &program->data_capacity, program->data_count + 1U) != 0) return -1;
    item = &program->data_items[program->data_count];
    memset(item, 0, sizeof(*item));
    item->label = cg_strdup(label);
    item->bytes = (unsigned char *)malloc(size == 0U ? 1U : size);
    if (item->label == NULL || item->bytes == NULL) {
        free(item->label); free(item->bytes); memset(item, 0, sizeof(*item)); return -1;
    }
    if (size != 0U) memcpy(item->bytes, bytes, size);
    item->size = size;
    program->data_count++;
    program->static_data_size += size;
    if (program->static_data_size > VM_STATIC_DATA_LIMIT) return -1;
    return 0;
}

static int append_u64_be(unsigned char *buffer, uint64_t value) {
    size_t i;
    for (i = 0U; i < 8U; ++i) buffer[i] = (unsigned char)(value >> (56U - 8U * i));
    return 0;
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int decode_quoted(const char *text, int is_char,
                         unsigned char **bytes_out, size_t *size_out) {
    size_t i, n, length = 0U, capacity = 0U;
    unsigned char *bytes = NULL;
    if (text == NULL) return -1;
    n = strlen(text);
    if (n < 2U || (text[0] != '"' && text[0] != '\'') || text[n - 1U] != text[0]) return -1;
    for (i = 1U; i + 1U < n; ++i) {
        unsigned char value = (unsigned char)text[i];
        if (value == '\\') {
            int high, low;
            if (++i + 1U >= n) { free(bytes); return -1; }
            switch (text[i]) {
                case 'n': value = '\n'; break;
                case 'r': value = '\r'; break;
                case 't': value = '\t'; break;
                case '0': value = 0U; break;
                case '\\': value = '\\'; break;
                case '\'': value = '\''; break;
                case '"': value = '"'; break;
                case 'x':
                    if (i + 2U >= n - 1U) { free(bytes); return -1; }
                    high = hex_value(text[i + 1U]); low = hex_value(text[i + 2U]);
                    if (high < 0 || low < 0) { free(bytes); return -1; }
                    value = (unsigned char)((high << 4) | low); i += 2U; break;
                default: value = (unsigned char)text[i]; break;
            }
        }
        if (grow((void **)&bytes, 1U, &capacity, length + 1U) != 0) { free(bytes); return -1; }
        bytes[length++] = value;
    }
    if (is_char && length == 0U) { free(bytes); return -1; }
    *bytes_out = bytes;
    *size_out = length;
    return 0;
}

static int decode_first_codepoint(const unsigned char *bytes, size_t length, uint64_t *cp) {
    if (length == 0U) return -1;
    if (bytes[0] < 0x80U) { *cp = bytes[0]; return 0; }
    if (bytes[0] >= 0xc2U && bytes[0] <= 0xdfU && length >= 2U && (bytes[1] & 0xc0U) == 0x80U) {
        *cp = ((uint64_t)(bytes[0] & 0x1fU) << 6) | (bytes[1] & 0x3fU); return 0;
    }
    if (bytes[0] >= 0xe0U && bytes[0] <= 0xefU && length >= 3U && (bytes[1] & 0xc0U) == 0x80U && (bytes[2] & 0xc0U) == 0x80U) {
        *cp = ((uint64_t)(bytes[0] & 0x0fU) << 12) | ((uint64_t)(bytes[1] & 0x3fU) << 6) | (bytes[2] & 0x3fU); return 0;
    }
    if (bytes[0] >= 0xf0U && bytes[0] <= 0xf4U && length >= 4U && (bytes[1] & 0xc0U) == 0x80U && (bytes[2] & 0xc0U) == 0x80U && (bytes[3] & 0xc0U) == 0x80U) {
        *cp = ((uint64_t)(bytes[0] & 7U) << 18) | ((uint64_t)(bytes[1] & 0x3fU) << 12) | ((uint64_t)(bytes[2] & 0x3fU) << 6) | (bytes[3] & 0x3fU); return 0;
    }
    return -1;
}

static int parse_integer(const char *text, uint64_t *value, uint64_t *tag) {
    char *end = NULL;
    unsigned long long parsed;
    int base = 10;
    const char *number = text;
    if (text == NULL || value == NULL || tag == NULL) return -1;
    if (strncmp(text, "0b", 2U) == 0 || strncmp(text, "0B", 2U) == 0) {
        number = text + 2;
        parsed = 0ULL;
        if (*number == '\0') return -1;
        while (*number != '\0') {
            if (*number != '0' && *number != '1') return -1;
            if (parsed > (ULLONG_MAX >> 1)) return -1;
            parsed = (parsed << 1) | (unsigned long long)(*number - '0');
            ++number;
        }
        *value = (uint64_t)parsed;
        *tag = parsed <= (unsigned long long)UINT32_MAX ? VM_TAG_UINT : VM_TAG_ULONG;
        return 0;
    }
    if (strncmp(text, "0x", 2U) == 0 || strncmp(text, "0X", 2U) == 0) base = 16;
    errno = 0;
    parsed = strtoull(number, &end, base);
    if (errno != 0 || end == number || *end != '\0') return -1;
    *value = (uint64_t)parsed;
    if (base == 10) {
        *tag = parsed <= (unsigned long long)INT32_MAX ? VM_TAG_INT :
               parsed <= (unsigned long long)INT64_MAX ? VM_TAG_LONG : VM_TAG_ULONG;
    } else {
        *tag = parsed <= (unsigned long long)UINT32_MAX ? VM_TAG_UINT : VM_TAG_ULONG;
    }
    return 0;
}

static int emit_literal(GenContext *ctx, const CfgOperation *operation, char **location) {
    char *dest = new_temp(ctx);
    uint64_t value = 0U, tag = VM_TAG_UNDEFINED;
    if (dest == NULL) return -1;
    if (operation->value == NULL) {
        free(dest); return -1;
    }
    if (strcmp(operation->value, "true") == 0 || strcmp(operation->value, "false") == 0) {
        value = strcmp(operation->value, "true") == 0 ? 1U : 0U;
        tag = VM_TAG_BOOL;
        if (emit3(ctx, NULL, "loadv", dest,
                  value ? "1" : "0", "6") != 0) { free(dest); return -1; }
    }
    else if (operation->value[0] == '\'' ) {
        unsigned char *bytes = NULL; size_t size = 0U;
        if (decode_quoted(operation->value, 1, &bytes, &size) != 0 || decode_first_codepoint(bytes, size, &value) != 0) {
            free(bytes); free(dest); return -1;
        }
        free(bytes); tag = VM_TAG_CHAR;
        {
            char *value_text = cg_format("0x%016" PRIx64, value);
            if (value_text == NULL || emit3(ctx, NULL, "loadv", dest, value_text, "7") != 0) {
                free(value_text); free(dest); return -1;
            }
            free(value_text);
        }
    }
    else if (operation->value[0] == '"') {
        unsigned char *text_bytes = NULL; size_t text_size = 0U;
        unsigned char *payload;
        char *label;
        size_t descriptor_size, aligned_size;
        if (decode_quoted(operation->value, 0, &text_bytes, &text_size) != 0) {
            free(dest);
            return -1;
        }
        if (text_size > SIZE_MAX - 8U) {
            free(text_bytes); free(dest); return -1;
        }
        descriptor_size = 8U + text_size;
        if (descriptor_size > SIZE_MAX - 7U) {
            free(text_bytes); free(dest); return -1;
        }
        aligned_size = (descriptor_size + 7U) & ~(size_t)7U;
        payload = (unsigned char *)calloc(aligned_size == 0U ? 1U : aligned_size, 1U);
        if (payload == NULL) { free(text_bytes); free(dest); return -1; }
        append_u64_be(payload, (uint64_t)text_size);
        if (text_size != 0U) memcpy(payload + 8U, text_bytes, text_size);
        label = cg_format("str_%zu", ctx->result->program.data_count);
        if (label == NULL || add_data_item(&ctx->result->program, label, payload, aligned_size) != 0) {
            free(label); free(payload); free(text_bytes); free(dest); return -1;
        }
        if (emit2(ctx, NULL, "loadstr", dest, label) != 0) {
            free(label); free(payload); free(text_bytes); free(dest); return -1;
        }
        free(label);
        free(payload);
        free(text_bytes);
    }
    else {
        if (parse_integer(operation->value, &value, &tag) != 0) { free(dest); return -1; }
        {
            char *value_text = cg_format("0x%016" PRIx64, value);
            char tag_text[8];
            (void)snprintf(tag_text, sizeof(tag_text), "%" PRIu64, tag);
            if (value_text == NULL || emit3(ctx, NULL, "loadv", dest, value_text, tag_text) != 0) {
                free(value_text); free(dest); return -1;
            }
            free(value_text);
        }
    }
    *location = dest;
    return 0;
}

static const char *binary_mnemonic(const char *opcode) {
    if (strcmp(opcode, "sum") == 0) return "dadd64";
    if (strcmp(opcode, "sub") == 0) return "dsub64";
    if (strcmp(opcode, "mul") == 0) return "dmul64";
    /* The server assembler accepts dmod64 for the dynDiv alternative. */
    if (strcmp(opcode, "div") == 0) return "dmod64";
    if (strcmp(opcode, "eq") == 0) return "deq64";
    if (strcmp(opcode, "ne") == 0) return "dne64";
    if (strcmp(opcode, "lt") == 0) return "dlt64";
    if (strcmp(opcode, "le") == 0) return "dle64";
    if (strcmp(opcode, "gt") == 0) return "dgt64";
    if (strcmp(opcode, "ge") == 0) return "dge64";
    if (strcmp(opcode, "and") == 0) return "dand64";
    if (strcmp(opcode, "or") == 0) return "dor64";
    if (strcmp(opcode, "bit_and") == 0) return "dband64";
    if (strcmp(opcode, "bit_or") == 0) return "dbor64";
    if (strcmp(opcode, "bit_xor") == 0) return "dbxor64";
    if (strcmp(opcode, "shl") == 0) return "dshl64";
    if (strcmp(opcode, "shr") == 0) return "dshr64";
    return NULL;
}

static int emit_expression(GenContext *ctx, const CfgOperation *operation, char **location);

static int emit_modulo(GenContext *ctx, const CfgOperation *operation, char **location) {
    char *left = NULL;
    char *right = NULL;
    char *quotient = NULL;
    char *product = NULL;
    char *remainder = NULL;
    int status = -1;

    if (operation->operand_count != 2U) return -1;
    if (emit_expression(ctx, operation->operands[0], &left) != 0 ||
        emit_expression(ctx, operation->operands[1], &right) != 0) {
        goto cleanup;
    }

    quotient = new_temp(ctx);
    if (quotient == NULL || emit3(ctx, NULL, "dmod64", quotient, left, right) != 0) {
        goto cleanup;
    }

    product = new_temp(ctx);
    if (product == NULL || emit3(ctx, NULL, "dmul64", product, quotient, right) != 0) {
        goto cleanup;
    }

    remainder = new_temp(ctx);
    if (remainder == NULL || emit3(ctx, NULL, "dsub64", remainder, left, product) != 0) {
        goto cleanup;
    }

    *location = remainder;
    remainder = NULL;
    status = 0;

cleanup:
    free(left);
    free(right);
    free(quotient);
    free(product);
    free(remainder);
    return status;
}

static int inline_asm_operand(GenContext *ctx,
                              const CfgOperation *operand,
                              char **location) {
    int64_t offset;

    if (ctx == NULL || operand == NULL || location == NULL) return -1;
    *location = NULL;

    /* An identifier passed to inline assembly denotes its frame slot.  Do
       not emit checktag here: an instruction may write to its first operand,
       which can be undefined before the instruction executes. */
    if (strcmp(operand->opcode, "get") == 0) {
        if (operand->value == NULL ||
            find_variable_offset(ctx->current, operand->value, &offset) != 0) {
            (void)error_add(ctx->result, ctx->current->subprogram->source_file,
                            ctx->current->subprogram->name,
                            "inline assembly refers to undeclared variable '%s'",
                            operand->value != NULL ? operand->value : "<unnamed>");
            return -1;
        }
        *location = frame_operand(offset);
        return *location != NULL ? 0 : -1;
    }

    return emit_expression(ctx, operand, location);
}

static int emit_inline_assembly(GenContext *ctx,
                                const CfgOperation *operation,
                                char **location) {
    unsigned char *mnemonic_bytes = NULL;
    size_t mnemonic_length = 0U;
    char *mnemonic = NULL;
    char **operand_texts = NULL;
    const char **operand_views = NULL;
    size_t operand_count;
    size_t i;
    int status = -1;

    if (ctx == NULL || operation == NULL || location == NULL) return -1;
    if (operation->operand_count == 0U || operation->operands[0] == NULL ||
        strcmp(operation->operands[0]->opcode, "const") != 0 ||
        operation->operands[0]->value == NULL ||
        decode_quoted(operation->operands[0]->value, 0,
                      &mnemonic_bytes, &mnemonic_length) != 0 ||
        mnemonic_length == 0U) {
        (void)error_add(ctx->result, ctx->current->subprogram->source_file,
                        ctx->current->subprogram->name,
                        "asm() expects a string-literal mnemonic as its first argument");
        goto cleanup;
    }

    /* Keep the mnemonic to a single assembler identifier.  Operands remain
       structured values and are never copied from arbitrary source text. */
    if (!(isalpha(mnemonic_bytes[0]) || mnemonic_bytes[0] == '_')) goto invalid_mnemonic;
    for (i = 1U; i < mnemonic_length; ++i) {
        if (!(isalnum(mnemonic_bytes[i]) || mnemonic_bytes[i] == '_')) goto invalid_mnemonic;
    }
    mnemonic = (char *)malloc(mnemonic_length + 1U);
    if (mnemonic == NULL) goto cleanup;
    memcpy(mnemonic, mnemonic_bytes, mnemonic_length);
    mnemonic[mnemonic_length] = '\0';

    operand_count = operation->operand_count - 1U;
    if (operand_count != 0U) {
        operand_texts = (char **)calloc(operand_count, sizeof(*operand_texts));
        operand_views = (const char **)calloc(operand_count, sizeof(*operand_views));
        if (operand_texts == NULL || operand_views == NULL) goto cleanup;
    }
    for (i = 0U; i < operand_count; ++i) {
        if (inline_asm_operand(ctx, operation->operands[i + 1U], &operand_texts[i]) != 0 ||
            operand_texts[i] == NULL) {
            (void)error_add(ctx->result, ctx->current->subprogram->source_file,
                            ctx->current->subprogram->name,
                            "asm('%s') operand %zu is not a value or frame slot",
                            mnemonic, i + 1U);
            goto cleanup;
        }
        operand_views[i] = operand_texts[i];
    }

    if (instruction_add(ctx->current->fragment, NULL, mnemonic,
                        operand_count, operand_views) != 0) goto cleanup;

    /* Inline assembly is a statement-level construct.  An instruction that
       writes a result does so through an explicit destination slot operand. */
    *location = NULL;
    status = 0;
    goto cleanup;

invalid_mnemonic:
    (void)error_add(ctx->result, ctx->current->subprogram->source_file,
                    ctx->current->subprogram->name,
                    "asm() mnemonic must contain only assembler identifier characters");

cleanup:
    free(mnemonic_bytes);
    free(mnemonic);
    if (operand_texts != NULL) {
        for (i = 0U; i < operation->operand_count - 1U; ++i) free(operand_texts[i]);
    }
    free(operand_texts);
    free(operand_views);
    return status;
}

static int emit_call(GenContext *ctx, const CfgOperation *operation, char **location) {
    size_t i;
    char **arguments = NULL;
    char *result_slot;
    if (operation->value == NULL) return -1;

    /* asm("mnemonic", operands...) is the generic inline-assembly form.
       The compiler does not know the set of mnemonics: the selected PDSL
       architecture defines their names, operand formats and semantics. */
    if (strcmp(operation->value, "asm") == 0)
        return emit_inline_assembly(ctx, operation, location);

    {
        FunctionLayout *callee = find_function_layout(ctx, operation->value);
        if (callee == NULL) {
            (void)error_add(ctx->result, ctx->current->subprogram->source_file,
                            ctx->current->subprogram->name,
                            "call to '%s' has no function body in the input set", operation->value);
            return -1;
        }
        if (callee->subprogram->signature.parameter_count != operation->operand_count) {
            (void)error_add(ctx->result, ctx->current->subprogram->source_file,
                            ctx->current->subprogram->name,
                            "function '%s' expects %zu arguments, got %zu",
                            operation->value, callee->subprogram->signature.parameter_count,
                            operation->operand_count);
            return -1;
        }
        if (operation->operand_count != 0U) {
            arguments = (char **)calloc(operation->operand_count, sizeof(*arguments));
            if (arguments == NULL) return -1;
        }
        for (i = 0U; i < operation->operand_count; ++i) {
            if (emit_expression(ctx, operation->operands[i], &arguments[i]) != 0) {
                size_t j;
                for (j = 0U; j <= i; ++j) free(arguments[j]);
                free(arguments);
                return -1;
            }
        }
        for (i = 0U; i < operation->operand_count; ++i) {
            if (emit1(ctx, NULL, "pushv", arguments[i]) != 0) {
                size_t j;
                for (j = 0U; j < operation->operand_count; ++j) free(arguments[j]);
                free(arguments);
                return -1;
            }
        }
        for (i = 0U; i < operation->operand_count; ++i) free(arguments[i]);
        free(arguments);
        if (emit1(ctx, NULL, "call", callee->label) != 0) return -1;
        if (operation->operand_count != 0U) {
            char *drop_size = cg_format("%zu", operation->operand_count * VM_SLOT_SIZE);
            if (drop_size == NULL || emit1(ctx, NULL, "drop", drop_size) != 0) {
                free(drop_size);
                return -1;
            }
            free(drop_size);
        }
        result_slot = new_temp(ctx);
        if (result_slot == NULL || emit1(ctx, NULL, "getrv", result_slot) != 0) {
            free(result_slot);
            return -1;
        }
        *location = result_slot;
        return 0;
    }
}

static int emit_index(GenContext *ctx, const CfgOperation *operation, char **location) {
    char *base = NULL;
    size_t i;
    if (operation->operand_count < 2U || emit_expression(ctx, operation->operands[0], &base) != 0) return -1;
    for (i = 1U; i < operation->operand_count; ++i) {
        char *index = NULL;
        char *target = new_temp(ctx);
        if (target == NULL || emit_expression(ctx, operation->operands[i], &index) != 0 ||
            emit3(ctx, NULL, "indexv", target, base, index) != 0) {
            free(base); free(index); free(target); return -1;
        }
        free(base); free(index); base = target;
    }
    *location = base;
    return 0;
}

static int emit_expression(GenContext *ctx, const CfgOperation *operation, char **location) {
    char *left = NULL, *right = NULL, *target = NULL;
    const char *mnemonic;
    int64_t offset;
    if (operation == NULL || location == NULL) return -1;
    *location = NULL;
    if (strcmp(operation->opcode, "get") == 0) {
        if (operation->value == NULL || find_variable_offset(ctx->current, operation->value, &offset) != 0) {
            (void)error_add(ctx->result, ctx->current->subprogram->source_file,
                            ctx->current->subprogram->name,
                            "use of undeclared variable '%s'", operation->value != NULL ? operation->value : "<unnamed>");
            return -1;
        }
        *location = frame_operand(offset);
        if (*location == NULL) return -1;
        {
            unsigned expected_tag = 0U;
            const char *type_name = variable_type_name(ctx->current, operation->value);
            char tag_text[16];
            if (tag_for_type_name(type_name, &expected_tag) != 0) {
                (void)error_add(ctx->result, ctx->current->subprogram->source_file,
                                ctx->current->subprogram->name,
                                "runtime representation for type '%s' is not implemented", type_name);
                free(*location); *location = NULL; return -1;
            }
            (void)snprintf(tag_text, sizeof(tag_text), "%u", expected_tag);
            if (emit2(ctx, NULL, "checktag", *location, tag_text) != 0) {
                free(*location); *location = NULL; return -1;
            }
        }
        return 0;
    }
    if (strcmp(operation->opcode, "const") == 0) return emit_literal(ctx, operation, location);
    if (strcmp(operation->opcode, "call") == 0) return emit_call(ctx, operation, location);
    if (strcmp(operation->opcode, "index") == 0) return emit_index(ctx, operation, location);
    if (strcmp(operation->opcode, "set") == 0) {
        if (operation->value != NULL) {
            if (operation->operand_count != 1U ||
                find_variable_offset(ctx->current, operation->value, &offset) != 0) {
                (void)error_add(ctx->result, ctx->current->subprogram->source_file,
                                ctx->current->subprogram->name,
                                "assignment target '%s' is not a declared variable", operation->value);
                return -1;
            }
            target = frame_operand(offset);
            if (target == NULL || emit_expression(ctx, operation->operands[0], &right) != 0) {
                free(target); free(right); return -1;
            }
            {
                const char *type_name = variable_type_name(ctx->current, operation->value);
                unsigned expected_tag = 0U;
                if (type_name != NULL) {
                    char tag_text[16];
                    if (tag_for_type_name(type_name, &expected_tag) != 0) {
                        (void)error_add(ctx->result, ctx->current->subprogram->source_file,
                                        ctx->current->subprogram->name,
                                        "runtime representation for type '%s' is not implemented", type_name);
                        free(target); free(right); return -1;
                    }
                    (void)snprintf(tag_text, sizeof(tag_text), "%u", expected_tag);
                    if (emit2(ctx, NULL, "checktag", right, tag_text) != 0) {
                        free(target); free(right); return -1;
                    }
                }
            }
            if (emit2(ctx, NULL, "movv", target, right) != 0) {
                free(target); free(right); return -1;
            }
            free(right);
            *location = target;
            return 0;
        }
        if (operation->operand_count == 2U && operation->operands[0] != NULL &&
            strcmp(operation->operands[0]->opcode, "index") == 0) {
            const CfgOperation *index_operation = operation->operands[0];
            char *base = NULL, *idx = NULL, *value = NULL;
            size_t i;
            if (index_operation->operand_count < 2U ||
                emit_expression(ctx, index_operation->operands[0], &base) != 0) return -1;
            for (i = 1U; i + 1U < index_operation->operand_count; ++i) {
                char *next = new_temp(ctx);
                if (next == NULL || emit_expression(ctx, index_operation->operands[i], &idx) != 0 ||
                    emit3(ctx, NULL, "indexv", next, base, idx) != 0) {
                    free(base); free(idx); free(next); return -1;
                }
                free(base); free(idx); base = next; idx = NULL;
            }
            if (emit_expression(ctx, index_operation->operands[index_operation->operand_count - 1U], &idx) != 0 ||
                emit_expression(ctx, operation->operands[1], &value) != 0 ||
                emit3(ctx, NULL, "storeidx", base, idx, value) != 0) {
                free(base); free(idx); free(value); return -1;
            }
            target = new_temp(ctx);
            if (target == NULL || emit2(ctx, NULL, "movv", target, value) != 0) {
                free(base); free(idx); free(value); free(target); return -1;
            }
            free(base); free(idx); free(value);
            *location = target;
            return 0;
        }
        return -1;
    }
    if (strcmp(operation->opcode, "pos") == 0) {
        if (operation->operand_count != 1U) return -1;
        return emit_expression(ctx, operation->operands[0], location);
    }
    if (strcmp(operation->opcode, "mod") == 0) {
        return emit_modulo(ctx, operation, location);
    }
    if (strcmp(operation->opcode, "neg") == 0 || strcmp(operation->opcode, "not") == 0 ||
        strcmp(operation->opcode, "bit_not") == 0) {
        const char *unary = strcmp(operation->opcode, "neg") == 0 ? "dneg64" :
                            strcmp(operation->opcode, "not") == 0 ? "dnot64" : "dbnot64";
        if (operation->operand_count != 1U || emit_expression(ctx, operation->operands[0], &right) != 0) return -1;
        target = new_temp(ctx);
        if (target == NULL || emit2(ctx, NULL, unary, target, right) != 0) {
            free(target); free(right); return -1;
        }
        free(right); *location = target; return 0;
    }
    mnemonic = binary_mnemonic(operation->opcode);
    if (mnemonic != NULL) {
        if (operation->operand_count != 2U ||
            emit_expression(ctx, operation->operands[0], &left) != 0 ||
            emit_expression(ctx, operation->operands[1], &right) != 0) {
            free(left); free(right); return -1;
        }
        target = new_temp(ctx);
        if (target == NULL || emit3(ctx, NULL, mnemonic, target, left, right) != 0) {
            free(left); free(right); free(target); return -1;
        }
        free(left); free(right); *location = target; return 0;
    }
    (void)error_add(ctx->result, ctx->current->subprogram->source_file,
                    ctx->current->subprogram->name,
                    "unsupported operation '%s' in code generation", operation->opcode);
    return -1;
}

static size_t outgoing_edges(const CfgGraph *graph, const CfgOperation *source,
                             const CfgEdge **first, const CfgEdge **second) {
    size_t i, count = 0U;
    if (first != NULL) *first = NULL;
    if (second != NULL) *second = NULL;
    for (i = 0U; i < graph->edge_count; ++i) {
        if (graph->edges[i].source == source) {
            if (count == 0U && first != NULL) *first = &graph->edges[i];
            else if (count == 1U && second != NULL) *second = &graph->edges[i];
            count++;
        }
    }
    return count;
}

static const CfgEdge *edge_by_label(const CfgGraph *graph, const CfgOperation *source,
                                    const char *label) {
    size_t i;
    for (i = 0U; i < graph->edge_count; ++i) {
        if (graph->edges[i].source == source && graph->edges[i].label != NULL &&
            strcmp(graph->edges[i].label, label) == 0) return &graph->edges[i];
    }
    return NULL;
}

static const char *vertex_label(const FunctionLayout *layout, const CfgGraph *graph,
                                const CfgOperation *operation) {
    size_t index = vertex_index(graph, operation);
    return index == SIZE_MAX ? NULL : layout->vertex_labels[index];
}

static int emit_transfer(GenContext *ctx, const CfgGraph *graph,
                         const CfgEdge *edge) {
    const char *target = vertex_label(ctx->current, graph, edge->destination);
    if (target == NULL) return -1;
    return emit1(ctx, NULL, "jmp", target);
}

static int emit_function(GenContext *ctx, FunctionLayout *layout) {
    const CfgSubprogram *sub = layout->subprogram;
    const CfgGraph *graph = &sub->graph;
    size_t oi;
    size_t local_bytes = sub->local_count * VM_SLOT_SIZE;
    int enter_index = -1;
    ctx->current = layout;
    layout->fragment = fragment_add(&ctx->result->program, layout->label);
    if (layout->fragment == NULL) return -1;
    layout->next_temp_offset = local_bytes;
    layout->frame_size = local_bytes;
    {
        size_t slot_index;
        for (slot_index = 0U; slot_index < sub->local_count; ++slot_index) {
            if (frame_slot_add(layout->fragment, sub->locals[slot_index].name,
                               sub->locals[slot_index].type_name,
                               (int64_t)(slot_index * VM_SLOT_SIZE), 0, 0) != 0) return -1;
        }
        for (slot_index = 0U; slot_index < sub->signature.parameter_count; ++slot_index) {
            const CfgParameter *parameter = &sub->signature.parameters[slot_index];
            size_t distance = 8U + (sub->signature.parameter_count - slot_index) * VM_SLOT_SIZE;
            if (frame_slot_add(layout->fragment, parameter->name, parameter->type_name,
                               -(int64_t)distance, 1, 0) != 0) return -1;
        }
    }

    for (oi = 0U; oi < layout->order_count; ++oi) {
        size_t vindex = layout->order[oi];
        CfgOperation *operation = graph->vertices[vindex];
        const char *label = layout->vertex_labels[vindex];
        const CfgEdge *e1 = NULL, *e2 = NULL;
        size_t edge_count = outgoing_edges(graph, operation, &e1, &e2);
        if (operation == NULL || operation->opcode == NULL) return -1;
        if (strcmp(operation->opcode, "entry") == 0) {
            if (emit0(ctx, layout->label, "undefrv") != 0) return -1;
            if (emit1(ctx, NULL, "enter", "0") != 0) return -1;
            enter_index = (int)layout->fragment->instruction_count - 1;
            {
                size_t parameter_index;
                for (parameter_index = 0U; parameter_index < sub->signature.parameter_count; ++parameter_index) {
                    const CfgParameter *parameter = &sub->signature.parameters[parameter_index];
                    unsigned expected_tag = 0U;
                    int64_t parameter_offset;
                    char *operand;
                    char tag_text[16];
                    if (parameter->type_name == NULL) continue;
                    if (tag_for_type_name(parameter->type_name, &expected_tag) != 0 ||
                        find_variable_offset(layout, parameter->name, &parameter_offset) != 0) {
                        (void)error_add(ctx->result, sub->source_file, sub->name,
                                        "unsupported parameter type or layout for '%s'", parameter->name);
                        return -1;
                    }
                    operand = frame_operand(parameter_offset);
                    if (operand == NULL) return -1;
                    (void)snprintf(tag_text, sizeof(tag_text), "%u", expected_tag);
                    if (emit2(ctx, NULL, "checktag", operand, tag_text) != 0) {
                        free(operand); return -1;
                    }
                    free(operand);
                }
            }
            if (edge_count != 1U) return -1;
            if (e1->destination == graph->exit_operation && sub->signature.return_type != NULL) {
                (void)error_add(ctx->result, sub->source_file, sub->name,
                                "function declares return type '%s' but its body has no result expression",
                                sub->signature.return_type);
                return -1;
            }
            if (emit_transfer(ctx, graph, e1) != 0) return -1;
            continue;
        }
        if (strcmp(operation->opcode, "exit") == 0) {
            if (sub->signature.return_type != NULL) {
                unsigned expected_tag = 0U;
                char tag_text[16];
                if (tag_for_type_name(sub->signature.return_type, &expected_tag) != 0) {
                    (void)error_add(ctx->result, sub->source_file, sub->name,
                                    "runtime representation for return type '%s' is not implemented",
                                    sub->signature.return_type);
                    return -1;
                }
                (void)snprintf(tag_text, sizeof(tag_text), "%u", expected_tag);
                /* The CFG edge targets this label. Attach it to checkrv,
                   otherwise a jump would land at ret and skip the check. */
                if (emit1(ctx, label, "checkrv", tag_text) != 0 ||
                    emit0(ctx, NULL, "ret") != 0) return -1;
            } else if (emit0(ctx, label, "ret") != 0) {
                return -1;
            }
            continue;
        }
        if (edge_count == 2U) {
            char *condition = NULL;
            size_t condition_instruction_start = layout->fragment->instruction_count;
            const CfgEdge *true_edge = edge_by_label(graph, operation, "true");
            const CfgEdge *false_edge = edge_by_label(graph, operation, "false");
            if (true_edge == NULL || false_edge == NULL) {
                (void)error_add(ctx->result, sub->source_file, sub->name,
                                "conditional CFG node has no true/false edges");
                return -1;
            }
            if (sub->signature.return_type != NULL &&
                (true_edge->destination == graph->exit_operation ||
                 false_edge->destination == graph->exit_operation)) {
                (void)error_add(ctx->result, sub->source_file, sub->name,
                                "not every control-flow path returns a value of type '%s'",
                                sub->signature.return_type);
                return -1;
            }
            /* The CFG label belongs to the whole branch block, including the
               instructions that calculate its condition. Attach it to the
               first generated instruction, not to jtrue: every incoming edge
               (especially a loop back-edge) must recompute the condition. */
            if ((strcmp(operation->opcode, "if") == 0 || strcmp(operation->opcode, "while") == 0) &&
                operation->operand_count == 1U) {
                if (emit_expression(ctx, operation->operands[0], &condition) != 0) return -1;
            } else if (emit_expression(ctx, operation, &condition) != 0) {
                return -1;
            }
            if (layout->fragment->instruction_count > condition_instruction_start) {
                VmInstruction *first_condition_instruction =
                    &layout->fragment->instructions[condition_instruction_start];
                if (first_condition_instruction->label != NULL) {
                    (void)error_add(ctx->result, sub->source_file, sub->name,
                                    "condition block's first instruction already has a label");
                    free(condition);
                    return -1;
                }
                first_condition_instruction->label = cg_strdup(label);
                if (first_condition_instruction->label == NULL) {
                    free(condition);
                    return -1;
                }
            } else if (label_add(layout->fragment, label) != 0) {
                free(condition);
                return -1;
            }
            if (emit2(ctx, NULL, "jtrue", condition,
                      vertex_label(layout, graph, true_edge->destination)) != 0 ||
                emit1(ctx, NULL, "jmp", vertex_label(layout, graph, false_edge->destination)) != 0) {
                free(condition); return -1;
            }
            free(condition);
            continue;
        }
        if (edge_count > 2U) {
            (void)error_add(ctx->result, sub->source_file, sub->name,
                            "CFG node has %zu outgoing edges; at most two are supported", edge_count);
            return -1;
        }
        {
            char *value = NULL;
            if (label_add(layout->fragment, label) != 0) return -1;
            if (strcmp(operation->opcode, "break") != 0) {
                if (emit_expression(ctx, operation, &value) != 0) return -1;
            }
            if (edge_count == 1U && e1->destination == graph->exit_operation) {
                /* The source grammar has no explicit return statement. The
                   value of the final expression statement is therefore the
                   function result, including for dynamically typed functions
                   whose return type is omitted. */
                if (strcmp(operation->opcode, "break") != 0) {
                    /* A void inline-assembly statement has already emitted
                       its instruction. Re-evaluating it here would duplicate
                       its side effect. */
                    if (value == NULL &&
                        !(strcmp(operation->opcode, "call") == 0 &&
                          operation->value != NULL && strcmp(operation->value, "asm") == 0) &&
                        emit_expression(ctx, operation, &value) != 0) return -1;
                    if (value != NULL && emit1(ctx, NULL, "setrv", value) != 0) {
                        free(value);
                        return -1;
                    }
                }
            }
            free(value);
            if (edge_count == 1U && emit_transfer(ctx, graph, e1) != 0) return -1;
            if (edge_count == 0U) {
                (void)error_add(ctx->result, sub->source_file, sub->name,
                                "reachable CFG node '%s' has no outgoing edge", operation->opcode);
                return -1;
            }
        }
    }
    if (enter_index >= 0) {
        char *size_text;
        layout->frame_size = layout->next_temp_offset;
        layout->fragment->frame_size = layout->frame_size;
        if (layout->frame_size > VM_MAX_FRAME_SIZE) {
            (void)error_add(ctx->result, sub->source_file, sub->name, "frame size %zu exceeds VM limit", layout->frame_size);
            return -1;
        }
        size_text = cg_format("%zu", layout->frame_size);
        if (size_text == NULL) return -1;
        free(layout->fragment->instructions[enter_index].operands[0]);
        layout->fragment->instructions[enter_index].operands[0] = size_text;
    }
    return 0;
}

static void layout_free(FunctionLayout *layout) {
    size_t i;
    if (layout == NULL) return;
    free(layout->label);
    for (i = 0U; i < layout->vertex_count; ++i) free(layout->vertex_labels != NULL ? layout->vertex_labels[i] : NULL);
    free(layout->vertex_labels);
    free(layout->order);
    memset(layout, 0, sizeof(*layout));
}

static int emit_startup(CodegenResult *result, const char *main_label) {
    VmCodeFragment *fragment = fragment_add(&result->program, "__program_start");
    if (fragment == NULL) return -1;
    if (instruction_add(fragment, "program_start", "init", 0U, NULL) != 0 ||
        instruction_add(fragment, NULL, "call", 1U, (const char *const *)&main_label) != 0 ||
        instruction_add(fragment, NULL, "hlt", 0U, NULL) != 0) return -1;
    return 0;
}

CodegenResult *codegen_generate(const CfgResult *analysis,
                                const CodegenOptions *options) {
    CodegenResult *result;
    GenContext ctx;
    size_t i, main_index = SIZE_MAX;
    int require_main = options == NULL ? 1 : options->require_main;
    int emit_start = options == NULL ? 1 : options->emit_startup;
    result = (CodegenResult *)calloc(1U, sizeof(*result));
    if (result == NULL) return NULL;
    result->success = 1;
    memset(&ctx, 0, sizeof(ctx));
    ctx.result = result;
    ctx.analysis = analysis;
    if (analysis == NULL || analysis->subprogram_count == 0U) {
        (void)error_add(result, "<input>", "<program>", "no subprograms were found");
        return result;
    }
    ctx.layouts = (FunctionLayout *)calloc(analysis->subprogram_count, sizeof(*ctx.layouts));
    if (ctx.layouts == NULL) { codegen_result_free(result); return NULL; }
    ctx.layout_count = analysis->subprogram_count;

    for (i = 0U; i < analysis->subprogram_count; ++i) {
        const CfgSubprogram *sub = &analysis->subprograms[i];
        if (sub->name != NULL && strcmp(sub->name, "main") == 0 && sub->has_body) main_index = i;
        if (!sub->has_body) continue; /* prototypes do not produce code fragments */
        if (build_layout(&ctx.layouts[i], sub, i) != 0) {
            (void)error_add(result, sub->source_file, sub->name, "cannot prepare function layout");
        }
    }
    if (require_main && main_index == SIZE_MAX) {
        (void)error_add(result, "<input>", "<program>", "entry function 'main' with a body was not found");
    }
    if (main_index != SIZE_MAX &&
        analysis->subprograms[main_index].signature.parameter_count != 0U) {
        (void)error_add(result, analysis->subprograms[main_index].source_file, "main",
                        "entry function 'main' must not declare parameters");
    }
    /* Reject duplicate definitions: the call resolver deliberately uses names. */
    for (i = 0U; i < analysis->subprogram_count; ++i) {
        size_t j;
        if (!analysis->subprograms[i].has_body) continue;
        for (j = i + 1U; j < analysis->subprogram_count; ++j) {
            if (analysis->subprograms[j].has_body &&
                strcmp(analysis->subprograms[i].name, analysis->subprograms[j].name) == 0) {
                (void)error_add(result, analysis->subprograms[j].source_file,
                                analysis->subprograms[j].name,
                                "duplicate function definition '%s'", analysis->subprograms[j].name);
            }
        }
    }
    if (!result->success) goto done;

    /* The entry fragment must be first in the Code bank because PC starts at 0. */
    if (result->success && emit_start) {
        if (main_index != SIZE_MAX) {
            if (emit_startup(result, ctx.layouts[main_index].label) != 0)
                (void)error_add(result, "<input>", "<program>", "failed to create program entry fragment");
            else result->program.entry_label = cg_strdup("program_start");
        }
        else if (!require_main) {
            const char *first_label = NULL;
            for (i = 0U; i < ctx.layout_count; ++i) {
                if (ctx.layouts[i].label != NULL) { first_label = ctx.layouts[i].label; break; }
            }
            if (first_label != NULL && emit_startup(result, first_label) != 0)
                (void)error_add(result, "<input>", "<program>", "failed to create program entry fragment");
        }
    }
    for (i = 0U; i < ctx.layout_count && result->success; ++i) {
        if (ctx.layouts[i].subprogram != NULL && emit_function(&ctx, &ctx.layouts[i]) != 0 && result->success) {
            (void)error_add(result, ctx.layouts[i].subprogram->source_file,
                            ctx.layouts[i].subprogram->name,
                            "failed to generate machine code for function");
        }
    }
    if (result->program.static_data_size > VM_STATIC_DATA_LIMIT) {
        (void)error_add(result, "<input>", "<program>",
                        "static data is %zu bytes; limit before stack start is %u bytes",
                        result->program.static_data_size, VM_STATIC_DATA_LIMIT);
    }

done:
    for (i = 0U; i < ctx.layout_count; ++i) layout_free(&ctx.layouts[i]);
    free(ctx.layouts);
    return result;
}

static void write_escaped_assembly_bytes(FILE *output, const unsigned char *bytes, size_t size) {
    size_t i;
    for (i = 0U; i < size; ++i) {
        if (i % 12U == 0U) fputs("    db ", output);
        else fputs(", ", output);
        fprintf(output, "0x%02x", (unsigned)bytes[i]);
        if (i % 12U == 11U || i + 1U == size) fputc('\n', output);
    }
}

int codegen_write_assembly(const VmProgram *program, FILE *output) {
    size_t i, j;
    if (program == NULL || output == NULL) return -1;
    fputs("[section name=program, bank=Code, start=0]\n", output);
    for (i = 0U; i < program->fragment_count; ++i) {
        const VmCodeFragment *fragment = &program->fragments[i];
        if (fragment->frame_slot_count != 0U || fragment->frame_size != 0U) {
            size_t slot_index;
            fprintf(output, "; frame %s: %zu bytes\n", fragment->name, fragment->frame_size);
            for (slot_index = 0U; slot_index < fragment->frame_slot_count; ++slot_index) {
                const VmFrameSlot *slot = &fragment->frame_slots[slot_index];
                const char *kind = slot->is_parameter ? "parameter" :
                                   slot->is_temporary ? "temporary" : "local";
                fprintf(output, ";   %s %s at FP%+" PRId64 " type=%s\n",
                        kind, slot->name, slot->offset,
                        slot->type_name != NULL ? slot->type_name : "<dynamic>");
            }
        }
        for (j = 0U; j < fragment->instruction_count; ++j) {
            const VmInstruction *instruction = &fragment->instructions[j];
            size_t k;
            if (instruction->label != NULL) fprintf(output, "%s:\n", instruction->label);
            if (instruction->mnemonic == NULL) continue;
            fprintf(output, "    %s", instruction->mnemonic);
            for (k = 0U; k < instruction->operand_count; ++k)
                fprintf(output, "%s%s", k == 0U ? " " : ", ", instruction->operands[k]);
            fputc('\n', output);
        }
    }
    fputs("\n[section name=variables, bank=Data, start=0]\n", output);
    for (i = 0U; i < program->data_count; ++i) {
        const VmDataItem *item = &program->data_items[i];
        fprintf(output, "%s:\n", item->label);
        write_escaped_assembly_bytes(output, item->bytes, item->size);
    }
    if (ferror(output)) return -1;
    return 0;
}
