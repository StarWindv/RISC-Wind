#include "./source.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#endif

char *source_read_whole_file(const char *path) {
    FILE *file = NULL;
#ifdef _WIN32
    wchar_t wide_path[MAX_PATH * 4];
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide_path, (int)(sizeof(wide_path) / sizeof(wide_path[0])));
    if (length > 0) {
        file = _wfopen(wide_path, L"rb");
    }
#else
    file = fopen(path, "rb");
#endif
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    long size = ftell(file);
    if (size < 0) {
        fclose(file);
        return NULL;
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    char *buffer = malloc((size_t)size + 1);
    if (buffer == NULL) {
        fclose(file);
        return NULL;
    }
    size_t received = fread(buffer, 1, (size_t)size, file);
    fclose(file);
    if (received != (size_t)size) {
        free(buffer);
        return NULL;
    }
    buffer[size] = '\0';
    return buffer;
}

char *source_strip_comments(const char *input, bool *closed_block_comment) {
    size_t length = strlen(input);
    char *output = malloc(length + 1);
    if (output == NULL) {
        return NULL;
    }
    size_t write_index = 0;
    bool in_string = false;
    bool escape = false;
    bool in_line_comment = false;
    bool in_block_comment = false;
    for (size_t index = 0; index < length; index++) {
        char current = input[index];
        char next = (index + 1 < length) ? input[index + 1] : '\0';
        if (in_line_comment) {
            if (current == '\n') {
                output[write_index++] = current;
                in_line_comment = false;
            }
            continue;
        }
        if (in_block_comment) {
            if (current == '*' && next == '/') {
                in_block_comment = false;
                index++;
            } else if (current == '\n') {
                output[write_index++] = current;
            }
            continue;
        }
        if (in_string) {
            output[write_index++] = current;
            if (escape) {
                escape = false;
            } else if (current == '\\') {
                escape = true;
            } else if (current == '"') {
                in_string = false;
            }
            continue;
        }
        if (current == '"') {
            in_string = true;
            output[write_index++] = current;
            continue;
        }
        if (current == '/' && next == '/') {
            in_line_comment = true;
            index++;
            continue;
        }
        if (current == '/' && next == '*') {
            in_block_comment = true;
            index++;
            continue;
        }
        output[write_index++] = current;
    }
    output[write_index] = '\0';
    *closed_block_comment = !in_block_comment;
    return output;
}
