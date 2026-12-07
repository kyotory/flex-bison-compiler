#ifndef CODEGEN_H
#define CODEGEN_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "cfg.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Runtime tags used by the dynamically typed Variant 14 VM. */
typedef enum VmValueTag {
    VM_TAG_UNDEFINED = 0,
    VM_TAG_BYTE = 1,
    VM_TAG_INT = 2,
    VM_TAG_UINT = 3,
    VM_TAG_LONG = 4,
    VM_TAG_ULONG = 5,
    VM_TAG_BOOL = 6,
    VM_TAG_CHAR = 7,
    VM_TAG_STRING = 8,
    VM_TAG_ARRAY = 9
} VmValueTag;

typedef struct VmInstruction {
    char *label;                 /* Optional label emitted before the instruction. */
    char *mnemonic;
    char **operands;
    size_t operand_count;
} VmInstruction;

typedef struct VmFrameSlot {
    char *name;
    char *type_name;             /* NULL means dynamically typed. */
    int64_t offset;              /* Relative to FP; negative for parameters. */
    int is_parameter;
    int is_temporary;
} VmFrameSlot;

typedef struct VmCodeFragment {
    char *name;
    VmInstruction *instructions;
    size_t instruction_count;
    size_t instruction_capacity;
    VmFrameSlot *frame_slots;    /* Named locals, parameters and compiler temporaries. */
    size_t frame_slot_count;
    size_t frame_slot_capacity;
    size_t frame_size;
} VmCodeFragment;

typedef struct VmDataItem {
    char *label;
    unsigned char *bytes;
    size_t size;
} VmDataItem;

typedef struct VmProgram {
    VmCodeFragment *fragments;
    size_t fragment_count;
    size_t fragment_capacity;
    VmDataItem *data_items;
    size_t data_count;
    size_t data_capacity;
    size_t static_data_size;
    char *entry_label;
} VmProgram;

typedef struct CodegenError {
    char *source_file;
    char *function_name;
    char *message;
} CodegenError;

typedef struct CodegenErrorList {
    CodegenError *items;
    size_t count;
    size_t capacity;
} CodegenErrorList;

typedef struct CodegenResult {
    VmProgram program;
    CodegenErrorList errors;
    int success;
} CodegenResult;

typedef struct CodegenOptions {
    int require_main;           /* Default CLI behavior: require a main function. */
    int emit_startup;           /* Emit init/call main/hlt entry fragment. */
} CodegenOptions;

/*
 * Generates a Variant 14 VM image from the CFG/operation trees produced by
 * cfg_build(). Values use 16-byte slots: 64-bit payload followed by 64-bit tag.
 * The target has exactly two banks: Code and Data.
 */
CodegenResult *codegen_generate(const CfgResult *analysis,
                                const CodegenOptions *options);
void codegen_result_free(CodegenResult *result);

/* Writes the mnemonic assembly and data section for RemoteTasks/PDSL. */
int codegen_write_assembly(const VmProgram *program, FILE *output);

#ifdef __cplusplus
}
#endif

#endif
