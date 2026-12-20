#ifndef ASSEMBLER_SOURCE_H
#define ASSEMBLER_SOURCE_H

#include <stddef.h>
#include <stdbool.h>

struct SourceLine {
    char *text;
    int line_number;
};
typedef struct SourceLine SourceLine_t;

struct SourceList {
    SourceLine_t *lines;
    size_t count;
    size_t capacity;
};
typedef struct SourceList SourceList_t;

bool source_load_file(const char *path, SourceList_t *list, char *error, size_t error_size);
void source_list_free(SourceList_t *list);
char *source_read_whole_file(const char *path);
char *source_strip_comments(const char *input, bool *closed_block_comment);

#endif
