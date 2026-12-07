#include "parser_api.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

static int read_file(const char *path, char **text_out) {
    FILE *file = NULL;
    long size;
    char *buffer = NULL;
    size_t read_size;

    if (path == NULL || text_out == NULL) {
        return -1;
    }

    *text_out = NULL;
    file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "cannot open input file '%s': %s\n", path, strerror(errno));
        return -1;
    }

    if (fseek(file, 0L, SEEK_END) != 0) {
        fprintf(stderr, "cannot seek input file '%s'\n", path);
        (void)fclose(file);
        return -1;
    }

    size = ftell(file);
    if (size < 0L) {
        fprintf(stderr, "cannot determine size of input file '%s'\n", path);
        (void)fclose(file);
        return -1;
    }

    if (fseek(file, 0L, SEEK_SET) != 0) {
        fprintf(stderr, "cannot rewind input file '%s'\n", path);
        (void)fclose(file);
        return -1;
    }

    if ((unsigned long)size > (unsigned long)SIZE_MAX - 1UL) {
        fprintf(stderr, "input file '%s' is too large\n", path);
        (void)fclose(file);
        return -1;
    }

    buffer = malloc((size_t)size + 1U);
    if (buffer == NULL) {
        fprintf(stderr, "out of memory while reading '%s'\n", path);
        (void)fclose(file);
        return -1;
    }

    read_size = fread(buffer, 1U, (size_t)size, file);
    if (read_size != (size_t)size) {
        fprintf(stderr, "cannot read input file '%s'\n", path);
        free(buffer);
        (void)fclose(file);
        return -1;
    }

    buffer[read_size] = '\0';

    if (fclose(file) != 0) {
        fprintf(stderr, "cannot close input file '%s'\n", path);
        free(buffer);
        return -1;
    }

    *text_out = buffer;
    return 0;
}

static int write_tree(const char *path, const AstNode *tree) {
    FILE *file = fopen(path, "wb");
    int result;

    if (file == NULL) {
        fprintf(stderr, "cannot open output file '%s': %s\n", path, strerror(errno));
        return -1;
    }

    result = ast_print_tree(file, tree);
    if (result != 0) {
        fprintf(stderr, "cannot write syntax tree to '%s'\n", path);
        (void)fclose(file);
        return -1;
    }

    if (fclose(file) != 0) {
        fprintf(stderr, "cannot close output file '%s'\n", path);
        return -1;
    }

    return 0;
}

static void print_usage(const char *program_name) {
    fprintf(stderr, "usage: %s <input.txt> <tree.txt>\n", program_name);
}

int main(int argc, char **argv) {
    char *text = NULL;
    ParseResult *result = NULL;
    size_t index;
    int status = EXIT_SUCCESS;

    if (argc != 3) {
        print_usage(argv[0]);
        return EXIT_FAILURE;
    }

    if (read_file(argv[1], &text) != 0) {
        return EXIT_FAILURE;
    }

    result = parser_parse_text(text);
    free(text);

    if (result == NULL) {
        fprintf(stderr, "parser initialization failed\n");
        return EXIT_FAILURE;
    }

    for (index = 0U; index < result->errors.count; ++index) {
        fprintf(stderr, "%s\n", result->errors.items[index].text);
    }

    if (write_tree(argv[2], result->tree) != 0) {
        status = EXIT_FAILURE;
    }

    if (result->errors.count != 0U) {
        status = EXIT_FAILURE;
    }

    parser_parse_result_free(result);
    return status;
}
