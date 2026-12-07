#include "cfg.h"
#include "codegen.h"
#include "parser_api.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define MKDIR(path) _mkdir(path)
#else
#include <sys/stat.h>
#include <sys/types.h>
#define MKDIR(path) mkdir(path, 0775)
#endif

static void usage(const char *program) {
    fprintf(stderr,
            "Usage: %s --asm <output.asm> [--cfg-dir <directory>] <input.lang> [input.lang ...]\n"
            "\n"
            "Options:\n"
            "  --asm FILE        Write generated assembly listing to FILE (required).\n"
            "  --cfg-dir DIR     Also write per-function CFG DOT files and call_graph.dot to DIR.\n"
            "  --no-cfg          Do not write CFG files (default).\n"
            "  -h, --help        Show help.\n",
            program);
}

static char *duplicate(const char *text) {
    size_t length;
    char *copy;
    if (text == NULL) return NULL;
    length = strlen(text);
    copy = (char *)malloc(length + 1U);
    if (copy != NULL) memcpy(copy, text, length + 1U);
    return copy;
}

static int read_file(const char *path, char **text_out) {
    FILE *file;
    long length;
    char *text;
    size_t read_count;
    if (path == NULL || text_out == NULL) return -1;
    *text_out = NULL;
    file = fopen(path, "rb");
    if (file == NULL) return -1;
    if (fseek(file, 0L, SEEK_END) != 0 || (length = ftell(file)) < 0L ||
        fseek(file, 0L, SEEK_SET) != 0) {
        fclose(file); return -1;
    }
    if ((unsigned long)length > (unsigned long)(SIZE_MAX - 1U)) { fclose(file); return -1; }
    text = (char *)malloc((size_t)length + 1U);
    if (text == NULL) { fclose(file); return -1; }
    read_count = fread(text, 1U, (size_t)length, file);
    if (read_count != (size_t)length || ferror(file)) {
        free(text); fclose(file); return -1;
    }
    text[read_count] = '\0';
    if (fclose(file) != 0) { free(text); return -1; }
    *text_out = text;
    return 0;
}

static int ensure_directory(const char *path) {
    char *copy, *cursor;
    size_t length;
    if (path == NULL || *path == '\0') return 0;
    copy = duplicate(path);
    if (copy == NULL) return -1;
    length = strlen(copy);
    while (length > 1U && (copy[length - 1U] == '/' || copy[length - 1U] == '\\'))
        copy[--length] = '\0';
    for (cursor = copy + 1; *cursor != '\0'; ++cursor) {
        if (*cursor == '/' || *cursor == '\\') {
            char saved = *cursor;
            *cursor = '\0';
            if (MKDIR(copy) != 0 && errno != EEXIST) { free(copy); return -1; }
            *cursor = saved;
        }
    }
    if (MKDIR(copy) != 0 && errno != EEXIST) { free(copy); return -1; }
    free(copy);
    return 0;
}

static char *basename_no_extension(const char *path) {
    const char *base = path;
    const char *cursor;
    const char *dot;
    size_t length;
    char *result;
    for (cursor = path; *cursor != '\0'; ++cursor)
        if (*cursor == '/' || *cursor == '\\') base = cursor + 1;
    dot = strrchr(base, '.');
    length = dot != NULL ? (size_t)(dot - base) : strlen(base);
    result = (char *)malloc(length + 1U);
    if (result != NULL) { memcpy(result, base, length); result[length] = '\0'; }
    return result;
}

static int write_cfg_files(const CfgResult *cfg, const char *directory) {
    size_t i;
    char *path;
    FILE *file;
    if (ensure_directory(directory) != 0) return -1;
    for (i = 0U; i < cfg->subprogram_count; ++i) {
        const CfgSubprogram *sub = &cfg->subprograms[i];
        char *base = basename_no_extension(sub->source_file);
        if (base == NULL) return -1;
        path = (char *)malloc(strlen(directory) + strlen(base) + strlen(sub->name) + 8U);
        if (path == NULL) { free(base); return -1; }
        (void)sprintf(path, "%s/%s.%s.dot", directory, base, sub->name);
        free(base);
        file = fopen(path, "wb");
        if (file == NULL) { fprintf(stderr, "cannot write CFG '%s'\n", path); free(path); return -1; }
        {
            int write_status = cfg_write_subprogram_dot(sub, file);
            int close_status = fclose(file);
            if (write_status != 0 || close_status != 0) {
                fprintf(stderr, "failed to finish CFG '%s'\n", path); free(path); return -1;
            }
        }
        printf("CFG: %s\n", path);
        free(path);
    }
    path = (char *)malloc(strlen(directory) + 18U);
    if (path == NULL) return -1;
    (void)sprintf(path, "%s/call_graph.dot", directory);
    file = fopen(path, "wb");
    if (file == NULL) { fprintf(stderr, "cannot write call graph '%s'\n", path); free(path); return -1; }
    {
        int write_status = cfg_write_call_graph_dot(cfg, file);
        int close_status = fclose(file);
        if (write_status != 0 || close_status != 0) {
            fprintf(stderr, "failed to finish call graph '%s'\n", path); free(path); return -1;
        }
    }
    printf("Call graph: %s\n", path);
    free(path);
    return 0;
}

int main(int argc, char **argv) {
    const char *assembly_path = NULL;
    const char *cfg_directory = NULL;
    const char **input_paths = NULL;
    size_t input_count = 0U;
    size_t i;
    CfgInputFile *inputs = NULL;
    ParseResult **parsed = NULL;
    char **owned_names = NULL;
    CfgInputSet input_set;
    CfgResult *cfg = NULL;
    CodegenResult *generated = NULL;
    CodegenOptions options = {1, 1};
    FILE *output = NULL;
    int status = EXIT_SUCCESS;

    if (argc < 2) { usage(argv[0]); return EXIT_FAILURE; }
    input_paths = (const char **)calloc((size_t)argc, sizeof(*input_paths));
    if (input_paths == NULL) { fprintf(stderr, "out of memory\n"); return EXIT_FAILURE; }
    for (i = 1U; i < (size_t)argc; ++i) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0]); free(input_paths); return EXIT_SUCCESS;
        }
        if (strcmp(argv[i], "--asm") == 0) {
            if (++i >= (size_t)argc || assembly_path != NULL) { usage(argv[0]); free(input_paths); return EXIT_FAILURE; }
            assembly_path = argv[i];
        } else if (strcmp(argv[i], "--cfg-dir") == 0) {
            if (++i >= (size_t)argc || cfg_directory != NULL) { usage(argv[0]); free(input_paths); return EXIT_FAILURE; }
            cfg_directory = argv[i];
        } else if (strcmp(argv[i], "--no-cfg") == 0) {
            cfg_directory = NULL;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "unknown option: %s\n", argv[i]); usage(argv[0]); free(input_paths); return EXIT_FAILURE;
        } else {
            input_paths[input_count++] = argv[i];
        }
    }
    if (assembly_path == NULL || input_count == 0U) {
        usage(argv[0]); free(input_paths); return EXIT_FAILURE;
    }

    inputs = (CfgInputFile *)calloc(input_count, sizeof(*inputs));
    parsed = (ParseResult **)calloc(input_count, sizeof(*parsed));
    owned_names = (char **)calloc(input_count, sizeof(*owned_names));
    if (inputs == NULL || parsed == NULL || owned_names == NULL) {
        fprintf(stderr, "out of memory\n"); status = EXIT_FAILURE; goto cleanup;
    }
    for (i = 0U; i < input_count; ++i) {
        char *text = NULL;
        owned_names[i] = duplicate(input_paths[i]);
        if (owned_names[i] == NULL || read_file(input_paths[i], &text) != 0) {
            fprintf(stderr, "cannot read input file '%s'\n", input_paths[i]);
            status = EXIT_FAILURE; continue;
        }
        parsed[i] = parser_parse_text(text);
        free(text);
        if (parsed[i] == NULL) {
            fprintf(stderr, "parser initialization failed for '%s'\n", input_paths[i]);
            status = EXIT_FAILURE; continue;
        }
        if (parsed[i]->errors.count != 0U) {
            size_t e;
            for (e = 0U; e < parsed[i]->errors.count; ++e)
                fprintf(stderr, "%s\n", parsed[i]->errors.items[e].text);
            status = EXIT_FAILURE;
        }
        inputs[i].source_file = owned_names[i];
        inputs[i].parse_tree = parsed[i]->tree;
    }
    if (status != EXIT_SUCCESS) goto cleanup;

    input_set.items = inputs;
    input_set.count = input_count;
    cfg = cfg_build(&input_set);
    if (cfg == NULL) { fprintf(stderr, "CFG analysis initialization failed\n"); status = EXIT_FAILURE; goto cleanup; }
    for (i = 0U; i < cfg->errors.count; ++i) {
        const CfgError *error = &cfg->errors.items[i];
        if (error->line != 0U) fprintf(stderr, "%s:%zu:%zu: %s\n", error->source_file, error->line, error->column, error->message);
        else fprintf(stderr, "%s: %s\n", error->source_file, error->message);
        status = EXIT_FAILURE;
    }
    if (status != EXIT_SUCCESS) goto cleanup;

    if (cfg_directory != NULL && write_cfg_files(cfg, cfg_directory) != 0) {
        fprintf(stderr, "failed to write optional CFG output\n"); status = EXIT_FAILURE; goto cleanup;
    }
    generated = codegen_generate(cfg, &options);
    if (generated == NULL) { fprintf(stderr, "code generation initialization failed\n"); status = EXIT_FAILURE; goto cleanup; }
    if (!generated->success) {
        for (i = 0U; i < generated->errors.count; ++i) {
            const CodegenError *error = &generated->errors.items[i];
            fprintf(stderr, "%s (%s): %s\n", error->source_file, error->function_name, error->message);
        }
        status = EXIT_FAILURE; goto cleanup;
    }
    output = fopen(assembly_path, "wb");
    if (output == NULL) { fprintf(stderr, "cannot open assembly output '%s'\n", assembly_path); status = EXIT_FAILURE; goto cleanup; }
    if (codegen_write_assembly(&generated->program, output) != 0) {
        fprintf(stderr, "failed to write assembly output '%s'\n", assembly_path); status = EXIT_FAILURE;
    }
    if (fclose(output) != 0) { fprintf(stderr, "failed to close assembly output '%s'\n", assembly_path); status = EXIT_FAILURE; }
    output = NULL;
    if (status == EXIT_SUCCESS) {
        printf("Assembly: %s\n", assembly_path);
        printf("Code fragments: %zu; static Data bytes: %zu\n",
               generated->program.fragment_count, generated->program.static_data_size);
    }

cleanup:
    if (output != NULL) fclose(output);
    codegen_result_free(generated);
    cfg_result_free(cfg);
    if (parsed != NULL) for (i = 0U; i < input_count; ++i) parser_parse_result_free(parsed[i]);
    if (owned_names != NULL) for (i = 0U; i < input_count; ++i) free(owned_names[i]);
    free(owned_names); free(parsed); free(inputs); free(input_paths);
    return status;
}
