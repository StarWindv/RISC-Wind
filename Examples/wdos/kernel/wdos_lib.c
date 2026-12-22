#include "wdos_lib.h"

void wdos_buffer_init(WdosBuffer *buffer, char *data, size_t capacity) {
    buffer->data = data;
    buffer->capacity = capacity;
    buffer->length = 0;
    if (capacity > 0) {
        data[0] = '\0';
    }
}

static void wdos_buffer_append_raw(WdosBuffer *buffer, char character) {
    if (buffer->length + 1 < buffer->capacity) {
        buffer->data[buffer->length++] = character;
        buffer->data[buffer->length] = '\0';
    }
}

void wdos_buffer_append_char(WdosBuffer *buffer, char character) {
    wdos_buffer_append_raw(buffer, character);
}

void wdos_buffer_append_bytes(WdosBuffer *buffer, const char *data, size_t length) {
    for (size_t index = 0; index < length; index++) {
        wdos_buffer_append_raw(buffer, data[index]);
    }
}

void wdos_buffer_append_str(WdosBuffer *buffer, const char *text) {
    if (text == NULL) {
        return;
    }
    while (*text != '\0') {
        wdos_buffer_append_raw(buffer, *text++);
    }
}

void wdos_buffer_append_pad(WdosBuffer *buffer, char character, size_t count) {
    for (size_t index = 0; index < count; index++) {
        wdos_buffer_append_raw(buffer, character);
    }
}

void wdos_buffer_append_uint(WdosBuffer *buffer, uint64_t value) {
    char digits[24];
    size_t count = 0;
    if (value == 0) {
        digits[count++] = '0';
    } else {
        while (value > 0) {
            digits[count++] = (char)('0' + (value % 10));
            value /= 10;
        }
    }
    while (count > 0) {
        count--;
        wdos_buffer_append_raw(buffer, digits[count]);
    }
}

void wdos_buffer_append_hex(WdosBuffer *buffer, uint64_t value, unsigned int digits) {
    static const char hex_chars[] = "0123456789ABCDEF";
    if (digits == 0) {
        digits = 1;
    }
    if (digits > 16) {
        digits = 16;
    }
    for (unsigned int index = 0; index < digits; index++) {
        unsigned int shift = (digits - 1U - index) * 4U;
        unsigned int nibble = (unsigned int)((value >> shift) & 0xFU);
        wdos_buffer_append_raw(buffer, hex_chars[nibble]);
    }
}

size_t wdos_strlen(const char *text) {
    size_t length = 0;
    while (text[length] != '\0') {
        length++;
    }
    return length;
}

int wdos_strcmp(const char *left, const char *right) {
    while (*left != '\0' && *left == *right) {
        left++;
        right++;
    }
    return (int)(unsigned char)*left - (int)(unsigned char)*right;
}

int wdos_strncmp(const char *left, const char *right, size_t length) {
    for (size_t index = 0; index < length; index++) {
        unsigned char a = (unsigned char)left[index];
        unsigned char b = (unsigned char)right[index];
        if (a != b || a == '\0') {
            return (int)a - (int)b;
        }
    }
    return 0;
}

void wdos_strcpy(char *destination, const char *source) {
    while (*source != '\0') {
        *destination++ = *source++;
    }
    *destination = '\0';
}

bool wdos_streq(const char *left, const char *right) {
    return wdos_strcmp(left, right) == 0;
}

const char *wdos_strchr(const char *text, char character) {
    while (*text != '\0') {
        if (*text == character) {
            return text;
        }
        text++;
    }
    return NULL;
}

const char *wdos_strrchr(const char *text, char character) {
    const char *last = NULL;
    while (*text != '\0') {
        if (*text == character) {
            last = text;
        }
        text++;
    }
    return last;
}

bool wdos_starts_with(const char *text, const char *prefix) {
    while (*prefix != '\0') {
        if (*text != *prefix) {
            return false;
        }
        text++;
        prefix++;
    }
    return true;
}

void wdos_memset(void *destination, int value, size_t length) {
    volatile unsigned char *bytes = (volatile unsigned char *)destination;
    for (size_t index = 0; index < length; index++) {
        bytes[index] = (unsigned char)value;
    }
}

void wdos_memcpy(void *destination, const void *source, size_t length) {
    volatile unsigned char *to = (volatile unsigned char *)destination;
    const volatile unsigned char *from = (const volatile unsigned char *)source;
    for (size_t index = 0; index < length; index++) {
        to[index] = from[index];
    }
}

int wdos_memcmp(const void *left, const void *right, size_t length) {
    const unsigned char *a = (const unsigned char *)left;
    const unsigned char *b = (const unsigned char *)right;
    for (size_t index = 0; index < length; index++) {
        if (a[index] != b[index]) {
            return (int)a[index] - (int)b[index];
        }
    }
    return 0;
}

uint64_t wdos_parse_uint(const char *text, bool *valid) {
    uint64_t value = 0;
    bool ok = true;
    bool any = false;
    unsigned int base = 10;
    const char *cursor = text;
    if (cursor[0] == '0' && (cursor[1] == 'x' || cursor[1] == 'X')) {
        base = 16;
        cursor += 2;
    }
    while (*cursor != '\0') {
        unsigned int digit = 0;
        char c = *cursor;
        if (c >= '0' && c <= '9') {
            digit = (unsigned int)(c - '0');
        } else if (base == 16 && c >= 'a' && c <= 'f') {
            digit = (unsigned int)(c - 'a') + 10U;
        } else if (base == 16 && c >= 'A' && c <= 'F') {
            digit = (unsigned int)(c - 'A') + 10U;
        } else {
            ok = false;
            break;
        }
        if (digit >= base) {
            ok = false;
            break;
        }
        value = value * base + digit;
        any = true;
        cursor++;
    }
    if (!any) {
        ok = false;
    }
    if (valid != NULL) {
        *valid = ok;
    }
    return value;
}

static bool wdos_path_push_component(char *out, size_t *length, size_t capacity, const char *component, size_t component_length) {
    if (*length > 1) {
        if (*length + 1 >= capacity) {
            return false;
        }
        out[(*length)++] = '/';
    }
    if (*length + component_length >= capacity) {
        return false;
    }
    for (size_t index = 0; index < component_length; index++) {
        out[*length + index] = component[index];
    }
    *length += component_length;
    out[*length] = '\0';
    return true;
}

bool wdos_path_normalize(const char *cwd, const char *input, char *out, size_t capacity) {
    if (capacity < 2) {
        return false;
    }
    char combined[WDOS_PATH_COMBINED_MAX];
    const size_t combined_capacity = sizeof(combined);
    size_t combined_length = 0;
    if (input[0] == '/') {
        while (input[combined_length] != '\0' && combined_length + 1 < combined_capacity) {
            combined[combined_length] = input[combined_length];
            combined_length++;
        }
        if (input[combined_length] != '\0') {
            return false;
        }
    } else {
        size_t cwd_length = wdos_strlen(cwd);
        if (cwd_length + 1 >= combined_capacity) {
            return false;
        }
        for (size_t index = 0; index < cwd_length; index++) {
            combined[combined_length++] = cwd[index];
        }
        if (cwd_length == 0 || cwd[cwd_length - 1] != '/') {
            if (combined_length + 1 >= combined_capacity) {
                return false;
            }
            combined[combined_length++] = '/';
        }
        size_t input_length = wdos_strlen(input);
        if (combined_length + input_length + 1 > combined_capacity) {
            return false;
        }
        for (size_t index = 0; index < input_length; index++) {
            combined[combined_length++] = input[index];
        }
    }
    combined[combined_length] = '\0';

    out[0] = '/';
    out[1] = '\0';
    size_t length = 1;
    size_t position = 0;
    while (position < combined_length) {
        while (position < combined_length && combined[position] == '/') {
            position++;
        }
        if (position >= combined_length) {
            break;
        }
        size_t start = position;
        while (position < combined_length && combined[position] != '/') {
            position++;
        }
        size_t component_length = position - start;
        if (component_length == 1 && combined[start] == '.') {
            continue;
        }
        if (component_length == 2 && combined[start] == '.' && combined[start + 1] == '.') {
            while (length > 1 && out[length - 1] != '/') {
                length--;
            }
            if (length > 1) {
                length--;
            }
            out[length] = '\0';
            continue;
        }
        if (!wdos_path_push_component(out, &length, capacity, combined + start, component_length)) {
            return false;
        }
    }
    return true;
}

bool wdos_path_split_parent(
    const char *normalized,
    char *parent,
    size_t parent_capacity,
    char *leaf,
    size_t leaf_capacity
) {
    size_t length = wdos_strlen(normalized);
    if (length < 2 || normalized[0] != '/') {
        return false;
    }
    const char *slash = wdos_strrchr(normalized, '/');
    if (slash == NULL) {
        return false;
    }
    const char *name = slash + 1;
    size_t name_length = wdos_strlen(name);
    if (name_length == 0 || name_length >= leaf_capacity) {
        return false;
    }
    for (size_t index = 0; index < name_length; index++) {
        leaf[index] = name[index];
    }
    leaf[name_length] = '\0';
    size_t parent_length = (size_t)(slash - normalized);
    if (parent_length == 0) {
        if (parent_capacity < 2) {
            return false;
        }
        parent[0] = '/';
        parent[1] = '\0';
        return true;
    }
    if (parent_length >= parent_capacity) {
        return false;
    }
    for (size_t index = 0; index < parent_length; index++) {
        parent[index] = normalized[index];
    }
    parent[parent_length] = '\0';
    return true;
}

const char *wdos_path_basename(const char *path) {
    const char *slash = wdos_strrchr(path, '/');
    if (slash == NULL) {
        return path;
    }
    return slash + 1;
}
