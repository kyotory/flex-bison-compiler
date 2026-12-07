#ifndef ERRORS_H
#define ERRORS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ErrorMessage {
    char *text;
} ErrorMessage;

typedef struct ErrorList {
    ErrorMessage *items;
    size_t count;
    size_t capacity;
} ErrorList;

void errors_init(ErrorList *list);
int errors_add(ErrorList *list, const char *format, ...);
void errors_free(ErrorList *list);

#ifdef __cplusplus
}
#endif

#endif
