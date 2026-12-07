#include "errors.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

static char *format_message(const char *format, va_list arguments) {
    va_list copy;
    int length;
    char *buffer;

    va_copy(copy, arguments);
    length = vsnprintf(NULL, 0, format, copy);
    va_end(copy);

    if (length < 0) {
        return NULL;
    }

    buffer = malloc((size_t)length + 1U);
    if (buffer == NULL) {
        return NULL;
    }

    if (vsnprintf(buffer, (size_t)length + 1U, format, arguments) < 0) {
        free(buffer);
        return NULL;
    }

    return buffer;
}

void errors_init(ErrorList *list) {
    if (list == NULL) {
        return;
    }
    list->items = NULL;
    list->count = 0U;
    list->capacity = 0U;
}

int errors_add(ErrorList *list, const char *format, ...) {
    va_list arguments;
    char *message;
    ErrorMessage *grown;
    size_t new_capacity;

    if (list == NULL || format == NULL) {
        return -1;
    }

    va_start(arguments, format);
    message = format_message(format, arguments);
    va_end(arguments);

    if (message == NULL) {
        return -1;
    }

    if (list->count == list->capacity) {
        new_capacity = list->capacity == 0U ? 8U : list->capacity * 2U;
        if (new_capacity < list->capacity || new_capacity > SIZE_MAX / sizeof(*list->items)) {
            free(message);
            return -1;
        }

        grown = realloc(list->items, new_capacity * sizeof(*list->items));
        if (grown == NULL) {
            free(message);
            return -1;
        }

        list->items = grown;
        list->capacity = new_capacity;
    }

    list->items[list->count].text = message;
    list->count += 1U;
    return 0;
}

void errors_free(ErrorList *list) {
    size_t index;

    if (list == NULL) {
        return;
    }

    for (index = 0U; index < list->count; ++index) {
        free(list->items[index].text);
    }

    free(list->items);
    errors_init(list);
}
