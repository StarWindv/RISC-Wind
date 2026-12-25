#include "tree.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *tree_malloc(size_t size) {
    void *value = malloc(size == 0 ? 1 : size);
    if (value == NULL) {
        fprintf(stderr, "tree: virtual memory exhausted.\n");
        exit(1);
    }
    return value;
}

void *tree_realloc(void *pointer, size_t size) {
    void *value = realloc(pointer, size == 0 ? 1 : size);
    if (value == NULL) {
        fprintf(stderr, "tree: virtual memory exhausted.\n");
        exit(1);
    }
    return value;
}

char *tree_strdup(const char *text) {
    size_t length = strlen(text);
    char *copy = (char *)tree_malloc(length + 1);
    memcpy(copy, text, length + 1);
    return copy;
}
