#ifndef WDOS_LIB_H
#define WDOS_LIB_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define WDOS_PATH_COMBINED_MAX 512U

typedef struct WdosBuffer {
    char *data;
    size_t capacity;
    size_t length;
} WdosBuffer;

void wdos_buffer_init(WdosBuffer *buffer, char *data, size_t capacity);
void wdos_buffer_append_char(WdosBuffer *buffer, char character);
void wdos_buffer_append_str(WdosBuffer *buffer, const char *text);
void wdos_buffer_append_bytes(WdosBuffer *buffer, const char *data, size_t length);
void wdos_buffer_append_uint(WdosBuffer *buffer, uint64_t value);
void wdos_buffer_append_hex(WdosBuffer *buffer, uint64_t value, unsigned int digits);
void wdos_buffer_append_pad(WdosBuffer *buffer, char character, size_t count);

size_t wdos_strlen(const char *text);
int wdos_strcmp(const char *left, const char *right);
int wdos_strncmp(const char *left, const char *right, size_t length);
void wdos_strcpy(char *destination, const char *source);
bool wdos_streq(const char *left, const char *right);
const char *wdos_strchr(const char *text, char character);
const char *wdos_strrchr(const char *text, char character);
bool wdos_starts_with(const char *text, const char *prefix);
void wdos_memset(void *destination, int value, size_t length);
void wdos_memcpy(void *destination, const void *source, size_t length);
int wdos_memcmp(const void *left, const void *right, size_t length);
uint64_t wdos_parse_uint(const char *text, bool *valid);

// Lexically normalizes cwd + input into an absolute path. Returns false on
// overflow or invalid input.
bool wdos_path_normalize(const char *cwd, const char *input, char *out, size_t capacity);
// Splits an absolute normalized path into parent path and final component.
bool wdos_path_split_parent(
    const char *normalized,
    char *parent,
    size_t parent_capacity,
    char *leaf,
    size_t leaf_capacity
);
const char *wdos_path_basename(const char *path);

#endif
