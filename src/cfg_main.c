#include "cfg.h"
#include "parser_api.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

static char *dup_text(const char *text) {
    size_t length;
    char *copy;
    if (text == NULL) return NULL;
    length = strlen(text);
    copy = malloc(length + 1U);
    if (copy == NULL) return NULL;
    memcpy(copy, text, length + 1U);
    return copy;
}

static int read_file(const char *path, char **text_out) {
    FILE *file = NULL;
    long size;
    char *buffer = NULL;
    size_t read_size;
    if (path == NULL || text_out == NULL) return -1;
    *text_out = NULL;
    file = fopen(path, "rb");
    if (file == NULL) return -1;
    if (fseek(file, 0L, SEEK_END) != 0) { (void)fclose(file); return -1; }
    size = ftell(file);
    if (size < 0L) { (void)fclose(file); return -1; }
    if (fseek(file, 0L, SEEK_SET) != 0) { (void)fclose(file); return -1; }
    if ((unsigned long)size > (unsigned long)SIZE_MAX - 1UL) { (void)fclose(file); return -1; }
    buffer = malloc((size_t)size + 1U);
    if (buffer == NULL) { (void)fclose(file); return -1; }
    read_size = fread(buffer, 1U, (size_t)size, file);
    if (read_size != (size_t)size) { free(buffer); (void)fclose(file); return -1; }
    buffer[read_size] = '\0';
    if (fclose(file) != 0) { free(buffer); return -1; }
    *text_out = buffer;
    return 0;
}

static const char *base_name(const char *path) {
    const char *slash;
    const char *backslash;
    const char *name = path;
    if (path == NULL) return "input";
    slash = strrchr(path, '/');
    backslash = strrchr(path, '\\');
    if (slash != NULL && slash + 1 > name) name = slash + 1;
    if (backslash != NULL && backslash + 1 > name) name = backslash + 1;
    return name;
}

static char *directory_name(const char *path) {
    const char *slash;
    const char *backslash;
    const char *separator;
    size_t length;
    char *result;
    if (path == NULL) return dup_text(".");
    slash = strrchr(path, '/');
    backslash = strrchr(path, '\\');
    separator = slash;
    if (backslash != NULL && (separator == NULL || backslash > separator)) separator = backslash;
    if (separator == NULL) return dup_text(".");
    length = (size_t)(separator - path);
    if (length == 0U) length = 1U;
    result = malloc(length + 1U);
    if (result == NULL) return NULL;
    memcpy(result, path, length);
    result[length] = '\0';
    return result;
}

static int directory_exists(const char *path) {
    struct stat info;
    return path != NULL && stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static int ensure_directory(const char *path) {
    if (directory_exists(path)) return 0;
    if (path == NULL || path[0] == '\0') return -1;
    if (mkdir(path, 0777) == 0 || errno == EEXIST) return directory_exists(path) ? 0 : -1;
    return -1;
}

static char *join_path2(const char *directory, const char *filename) {
    size_t directory_length;
    size_t filename_length;
    int needs_separator;
    char *result;

    if (directory == NULL || filename == NULL) {
        return NULL;
    }
    directory_length = strlen(directory);
    filename_length = strlen(filename);
    needs_separator = directory_length > 0U && directory[directory_length - 1U] != '/';
    result = malloc(directory_length + (size_t)needs_separator + filename_length + 1U);
    if (result == NULL) {
        return NULL;
    }
    (void)snprintf(result,
                   directory_length + (size_t)needs_separator + filename_length + 1U,
                   "%s%s%s",
                   directory,
                   needs_separator ? "/" : "",
                   filename);
    return result;
}

static char *output_file_for(const char *output_dir, const CfgSubprogram *subprogram) {
    const char *source = base_name(subprogram->source_file);
    const char *dot = strrchr(source, '.');
    size_t source_len = (dot != NULL && dot != source) ? (size_t)(dot - source) : strlen(source);
    size_t filename_length = source_len + 1U + strlen(subprogram->name) + 4U + 1U;
    char *filename;
    char *result;

    filename = malloc(filename_length);
    if (filename == NULL) {
        return NULL;
    }
    (void)snprintf(filename,
                   filename_length,
                   "%.*s.%s.dot",
                   (int)source_len,
                   source,
                   subprogram->name);
    result = join_path2(output_dir, filename);
    free(filename);
    return result;
}

static int write_subprograms(const CfgResult *result, const char *output_dir) {
    size_t index;
    for (index = 0U; index < result->subprogram_count; ++index) {
        FILE *file;
        char *path = output_file_for(output_dir, &result->subprograms[index]);
        if (path == NULL) return -1;
        file = fopen(path, "wb");
        if (file == NULL) { free(path); return -1; }
        {
            int write_status = cfg_write_subprogram_dot(&result->subprograms[index], file);
            int close_status = fclose(file);
            if (write_status != 0 || close_status != 0) {
                free(path);
                return -1;
            }
        }
        printf("CFG: %s\n", path);
        free(path);
    }
    return 0;
}

static int write_call_graph(const CfgResult *result, const char *directory) {
    char *path = join_path2(directory, "call_graph.dot");
    FILE *file;
    int rc;
    if (path == NULL) return -1;
    file = fopen(path, "wb");
    if (file == NULL) { free(path); return -1; }
    rc = cfg_write_call_graph_dot(result, file);
    if (fclose(file) != 0) rc = -1;
    if (rc == 0) printf("CALL GRAPH: %s\n", path);
    free(path);
    return rc;
}

static void print_usage(const char *program) {
    fprintf(stderr, "usage: %s [-o output_dir] input1.lang [input2.lang ...]\n", program);
}

int main(int argc, char **argv) {
    const char *explicit_output_dir = NULL;
    int first_input = 1;
    size_t input_count;
    CfgInputFile *inputs = NULL;
    ParseResult **parsed = NULL;
    char **owned_names = NULL;
    size_t index;
    CfgInputSet input_set;
    CfgResult *result = NULL;
    char *call_graph_dir = NULL;
    int status = EXIT_SUCCESS;

    if (argc < 2) {
        print_usage(argv[0]);
        return EXIT_FAILURE;
    }
    if (strcmp(argv[1], "-o") == 0) {
        if (argc < 4) {
            print_usage(argv[0]);
            return EXIT_FAILURE;
        }
        explicit_output_dir = argv[2];
        first_input = 3;
    }
    input_count = (size_t)(argc - first_input);
    inputs = calloc(input_count, sizeof(*inputs));
    parsed = calloc(input_count, sizeof(*parsed));
    owned_names = calloc(input_count, sizeof(*owned_names));
    if (inputs == NULL || parsed == NULL || owned_names == NULL) {
        free(inputs); free(parsed); free(owned_names);
        fprintf(stderr, "out of memory\n");
        return EXIT_FAILURE;
    }

    for (index = 0U; index < input_count; ++index) {
        char *text = NULL;
        const char *path = argv[first_input + (int)index];
        owned_names[index] = dup_text(path);
        if (owned_names[index] == NULL || read_file(path, &text) != 0) {
            fprintf(stderr, "cannot read input file '%s'\n", path);
            status = EXIT_FAILURE;
            continue;
        }
        parsed[index] = parser_parse_text(text);
        free(text);
        if (parsed[index] == NULL) {
            fprintf(stderr, "parser initialization failed for '%s'\n", path);
            status = EXIT_FAILURE;
            continue;
        }
        for (size_t e = 0U; e < parsed[index]->errors.count; ++e) {
            fprintf(stderr, "%s\n", parsed[index]->errors.items[e].text);
            status = EXIT_FAILURE;
        }
        inputs[index].source_file = owned_names[index];
        inputs[index].parse_tree = parsed[index]->tree;
    }

    input_set.items = inputs;
    input_set.count = input_count;
    result = cfg_build(&input_set);
    if (result == NULL) {
        fprintf(stderr, "CFG analysis initialization failed\n");
        status = EXIT_FAILURE;
        goto cleanup;
    }

    for (index = 0U; index < result->errors.count; ++index) {
        CfgError *error = &result->errors.items[index];
        if (error->line != 0U) {
            fprintf(stderr, "%s:%zu:%zu: %s\n",
                    error->source_file, error->line, error->column, error->message);
        }
        else {
            fprintf(stderr, "%s: %s\n", error->source_file, error->message);
        }
        status = EXIT_FAILURE;
    }

    if (explicit_output_dir != NULL) {
        if (ensure_directory(explicit_output_dir) != 0) {
            fprintf(stderr, "cannot create output directory '%s'\n", explicit_output_dir);
            status = EXIT_FAILURE;
            goto cleanup_result;
        }
        if (write_subprograms(result, explicit_output_dir) != 0 || write_call_graph(result, explicit_output_dir) != 0) {
            fprintf(stderr, "cannot write CFG output\n");
            status = EXIT_FAILURE;
        }
    }
    else {
        for (index = 0U; index < result->subprogram_count; ++index) {
            if (result->subprograms[index].name != NULL && strcmp(result->subprograms[index].name, "main") == 0) {
                call_graph_dir = directory_name(result->subprograms[index].source_file);
                break;
            }
        }
        if (call_graph_dir == NULL && result->subprogram_count > 0U) {
            call_graph_dir = directory_name(result->subprograms[0].source_file);
        }
        if (call_graph_dir == NULL) {
            call_graph_dir = dup_text(".");
        }
        for (index = 0U; index < result->subprogram_count; ++index) {
            char *path;
            char *dir = directory_name(result->subprograms[index].source_file);
            FILE *file = NULL;
            if (dir == NULL) {
                status = EXIT_FAILURE;
                goto cleanup_result;
            }
            path = output_file_for(dir, &result->subprograms[index]);
            if (path == NULL) {
                free(dir);
                status = EXIT_FAILURE;
                goto cleanup_result;
            }
            file = fopen(path, "wb");
            if (file == NULL) {
                fprintf(stderr, "cannot write CFG '%s'\n", path);
                free(path);
                free(dir);
                status = EXIT_FAILURE;
                goto cleanup_result;
            }
            if (cfg_write_subprogram_dot(&result->subprograms[index], file) != 0) {
                (void)fclose(file);
                fprintf(stderr, "cannot write CFG '%s'\n", path);
                free(path);
                free(dir);
                status = EXIT_FAILURE;
                goto cleanup_result;
            }
            if (fclose(file) != 0) {
                fprintf(stderr, "cannot close CFG '%s'\n", path);
                free(path);
                free(dir);
                status = EXIT_FAILURE;
                goto cleanup_result;
            }
            printf("CFG: %s\n", path);
            free(path);
            free(dir);
        }
        if (call_graph_dir != NULL && write_call_graph(result, call_graph_dir) != 0) {
            fprintf(stderr, "cannot write call graph\n");
            status = EXIT_FAILURE;
        }
    }

cleanup_result:
    cfg_result_free(result);
cleanup:
    free(call_graph_dir);
    for (index = 0U; index < input_count; ++index) {
        parser_parse_result_free(parsed[index]);
        free(owned_names[index]);
    }
    free(inputs);
    free(parsed);
    free(owned_names);
    return status;
}
