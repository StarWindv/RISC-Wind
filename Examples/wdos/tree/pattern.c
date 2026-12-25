#include "tree.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

bool tree_pattern_list_add(TreePatternList *list, const char *pattern) {
    if (list->count + 1 >= list->capacity) {
        size_t capacity = list->capacity == 0 ? 4 : list->capacity * 2;
        list->items = (char **)tree_realloc(list->items, capacity * sizeof(char *));
        list->capacity = capacity;
    }
    list->items[list->count++] = tree_strdup(pattern);
    list->items[list->count] = NULL;
    return true;
}

void tree_pattern_list_free(TreePatternList *list) {
    for (size_t index = 0; index < list->count; ++index) {
        free(list->items[index]);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static bool char_equal_fold(char left, char right, bool ignore_case) {
    if (!ignore_case) {
        return left == right;
    }
    return tolower((unsigned char)left) == tolower((unsigned char)right);
}

static int tree_patmatch(const char *buffer, char *pattern, bool isdir, bool ignore_case) {
    if (pattern == NULL) {
        return 0;
    }
    char *bar = strchr(pattern, '|');
    if (bar != NULL) {
        if (bar == pattern || bar[1] == '\0') {
            return -1;
        }
        *bar = '\0';
        int result = tree_patmatch(buffer, pattern, isdir, ignore_case);
        if (!result) {
            result = tree_patmatch(buffer, bar + 1, isdir, ignore_case);
        }
        *bar = '|';
        return result;
    }

    const char *text = buffer;
    const char *cursor = pattern;
    while (*cursor != '\0') {
        switch (*cursor) {
            case '[': {
                cursor++;
                bool negate = false;
                if (*cursor == '^') {
                    negate = true;
                    cursor++;
                }
                bool matched = false;
                bool first = true;
                while (*cursor != ']' || first) {
                    first = false;
                    if (*cursor == '\0') {
                        return -1;
                    }
                    char low = *cursor;
                    if (low == '\\' && cursor[1] != '\0') {
                        cursor++;
                        low = *cursor;
                    }
                    if (cursor[1] == '-' && cursor[2] != '\0' && cursor[2] != ']') {
                        cursor += 2;
                        char high = *cursor;
                        if (high == '\\' && cursor[1] != '\0') {
                            cursor++;
                            high = *cursor;
                        }
                        unsigned char value = (unsigned char)*text;
                        unsigned char lo = (unsigned char)(ignore_case ? tolower((unsigned char)low) : low);
                        unsigned char hi = (unsigned char)(ignore_case ? tolower((unsigned char)high) : high);
                        unsigned char folded = (unsigned char)(ignore_case ? tolower(value) : value);
                        if (folded >= lo && folded <= hi) {
                            matched = true;
                        }
                    } else if (char_equal_fold(*text, low, ignore_case)) {
                        matched = true;
                    }
                    cursor++;
                }
                if (*cursor == ']') {
                    cursor++;
                }
                if (negate) {
                    matched = !matched;
                }
                if (!matched || *text == '\0') {
                    return 0;
                }
                text++;
                break;
            }
            case '*': {
                cursor++;
                if (*cursor == '*') {
                    cursor++;
                    if (*cursor == '\0') {
                        return 1;
                    }
                    for (;;) {
                        if (tree_patmatch(text, (char *)cursor, isdir, ignore_case)) {
                            return 1;
                        }
                        if (*text == '\0') {
                            return 0;
                        }
                        text++;
                    }
                }
                for (;;) {
                    if (tree_patmatch(text, (char *)cursor, isdir, ignore_case)) {
                        return 1;
                    }
                    if (*text == '\0' || *text == '/') {
                        return 0;
                    }
                    text++;
                }
            }
            case '?':
                if (*text == '\0') {
                    return 0;
                }
                text++;
                cursor++;
                break;
            case '/':
                if (cursor[1] == '\0' && *text == '\0') {
                    return isdir ? 1 : 0;
                }
                if (*text != '/') {
                    return 0;
                }
                text++;
                cursor++;
                break;
            case '\\':
                cursor++;
                if (*cursor == '\0') {
                    cursor--;
                }
                if (*text == '\0' || !char_equal_fold(*text, *cursor, ignore_case)) {
                    return 0;
                }
                text++;
                cursor++;
                break;
            default:
                if (*text == '\0' || !char_equal_fold(*text, *cursor, ignore_case)) {
                    return 0;
                }
                text++;
                cursor++;
                break;
        }
    }
    return *text == '\0' ? 1 : 0;
}

bool tree_pattern_list_match(
    const TreePatternList *list,
    const char *name,
    const char *path,
    bool isdir,
    bool ignore_case
) {
    for (size_t index = 0; index < list->count; ++index) {
        char *pattern = list->items[index];
        if (tree_patmatch(name, pattern, isdir, ignore_case)) {
            return true;
        }
        if (path != NULL) {
            const char *cursor = path;
            while (*cursor != '\0') {
                while (*cursor == '/') {
                    cursor++;
                }
                if (*cursor == '\0') {
                    break;
                }
                if (tree_patmatch(cursor, pattern, isdir, ignore_case)) {
                    return true;
                }
                const char *slash = strchr(cursor, '/');
                if (slash == NULL) {
                    break;
                }
                cursor = slash + 1;
            }
        }
    }
    return false;
}

