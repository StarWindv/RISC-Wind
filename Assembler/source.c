#include "./source.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>


struct Macro {
    char *name;
    char **params;
    size_t param_count;
    char *body;
};

struct PreprocessContext {
    SourceList_t *output;
    struct Macro *macros;
    size_t macro_count;
    size_t macro_capacity;
    size_t expansion_counter;
    char *error;
    size_t error_size;
    bool failed;
};

static void set_error(struct PreprocessContext *context, const char *message) {
    if (!context->failed && context->error != NULL && context->error_size > 0) {
        snprintf(context->error, context->error_size, "%s", message);
    }
    context->failed = true;
}

static bool source_list_push(SourceList_t *list, const char *text, int line_number) {
    if (list->count == list->capacity) {
        size_t new_capacity = list->capacity == 0 ? 64 : list->capacity * 2;
        SourceLine_t *new_lines = realloc(list->lines, new_capacity * sizeof(SourceLine_t));
        if (new_lines == NULL) {
            return false;
        }
        list->lines = new_lines;
        list->capacity = new_capacity;
    }
    char *copy = malloc(strlen(text) + 1);
    if (copy == NULL) {
        return false;
    }
    strcpy(copy, text);
    list->lines[list->count].text = copy;
    list->lines[list->count].line_number = line_number;
    list->count++;
    return true;
}

void source_list_free(SourceList_t *list) {
    for (size_t index = 0; index < list->count; index++) {
        free(list->lines[index].text);
    }
    free(list->lines);
    list->lines = NULL;
    list->count = 0;
    list->capacity = 0;
}

static char *trim(char *text) {
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') {
        text++;
    }
    size_t length = strlen(text);
    while (length > 0 && (text[length - 1] == ' ' || text[length - 1] == '\t' || text[length - 1] == '\r' || text[length - 1] == '\n')) {
        text[--length] = '\0';
    }
    return text;
}

static void free_macro_fields(struct Macro *macro) {
    free(macro->name);
    for (size_t index = 0; index < macro->param_count; index++) {
        free(macro->params[index]);
    }
    free(macro->params);
    free(macro->body);
    macro->name = NULL;
    macro->params = NULL;
    macro->param_count = 0;
    macro->body = NULL;
}

static bool is_identifier_text(const char *text) {
    if (text == NULL || text[0] == '\0') {
        return false;
    }
    if (!((text[0] >= 'A' && text[0] <= 'Z') || (text[0] >= 'a' && text[0] <= 'z') || text[0] == '_')) {
        return false;
    }
    for (size_t index = 1; text[index] != '\0'; index++) {
        char c = text[index];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return true;
}

static struct Macro *find_macro(struct PreprocessContext *context, const char *name, size_t name_length) {
    for (size_t index = 0; index < context->macro_count; index++) {
        if (strlen(context->macros[index].name) == name_length
            && strncmp(context->macros[index].name, name, name_length) == 0) {
            return &context->macros[index];
        }
    }
    return NULL;
}

static bool add_macro(
    struct PreprocessContext *context,
    const char *name,
    char **params,
    size_t param_count,
    const char *body
) {
    struct Macro *existing = find_macro(context, name, strlen(name));
    if (existing == NULL) {
        if (context->macro_count == context->macro_capacity) {
            size_t new_capacity = context->macro_capacity == 0 ? 16 : context->macro_capacity * 2;
            struct Macro *new_macros = realloc(context->macros, new_capacity * sizeof(struct Macro));
            if (new_macros == NULL) {
                return false;
            }
            context->macros = new_macros;
            context->macro_capacity = new_capacity;
        }
        existing = &context->macros[context->macro_count++];
        memset(existing, 0, sizeof(*existing));
        existing->name = malloc(strlen(name) + 1);
        if (existing->name == NULL) {
            context->macro_count--;
            return false;
        }
        strcpy(existing->name, name);
    }
    char *body_copy = malloc(strlen(body) + 1);
    if (body_copy == NULL) {
        return false;
    }
    strcpy(body_copy, body);
    free(existing->body);
    existing->body = body_copy;

    for (size_t index = 0; index < existing->param_count; index++) {
        free(existing->params[index]);
    }
    free(existing->params);
    existing->params = NULL;
    existing->param_count = 0;
    if (param_count > 0) {
        existing->params = calloc(param_count, sizeof(char *));
        if (existing->params == NULL) {
            return false;
        }
        for (size_t index = 0; index < param_count; index++) {
            existing->params[index] = malloc(strlen(params[index]) + 1);
            if (existing->params[index] == NULL) {
                return false;
            }
            strcpy(existing->params[index], params[index]);
            existing->param_count++;
        }
    }
    return true;
}

static bool parse_macro_header(
    struct PreprocessContext *context,
    const char *header,
    char **name_out,
    char ***params_out,
    size_t *param_count_out
) {
    char buffer[512];
    if (strlen(header) >= sizeof(buffer)) {
        set_error(context, "macro header is too long");
        return false;
    }
    snprintf(buffer, sizeof(buffer), "%s", header);
    char *text = trim(buffer);
    *name_out = NULL;
    *params_out = NULL;
    *param_count_out = 0;

    if (strncmp(text, "@[", 2) != 0) {
        if (!is_identifier_text(text)) {
            set_error(context, "invalid macro name");
            return false;
        }
        *name_out = malloc(strlen(text) + 1);
        if (*name_out == NULL) {
            set_error(context, "out of memory");
            return false;
        }
        strcpy(*name_out, text);
        return true;
    }

    char *close = strchr(text + 2, ']');
    if (close == NULL) {
        set_error(context, "macro header is missing ']'");
        return false;
    }
    *close = '\0';
    if (*trim(close + 1) != '\0') {
        set_error(context, "unexpected text after macro header");
        return false;
    }
    char *inner = trim(text + 2);
    if (*inner == '\0') {
        set_error(context, "macro name is empty");
        return false;
    }
    char *paren = strchr(inner, '(');
    if (paren == NULL) {
        if (!is_identifier_text(inner)) {
            set_error(context, "invalid macro name");
            return false;
        }
        size_t name_length = strlen(inner) + 4;
        *name_out = malloc(name_length);
        if (*name_out == NULL) {
            set_error(context, "out of memory");
            return false;
        }
        snprintf(*name_out, name_length, "@[%s]", inner);
        return true;
    }
    *paren = '\0';
    char *base = trim(inner);
    if (!is_identifier_text(base)) {
        set_error(context, "invalid macro name");
        return false;
    }
    char *params_text = trim(paren + 1);
    size_t params_length = strlen(params_text);
    if (params_length == 0 || params_text[params_length - 1] != ')') {
        set_error(context, "invalid macro parameter list");
        return false;
    }
    params_text[params_length - 1] = '\0';
    char *params_copy = malloc(strlen(params_text) + 1);
    if (params_copy == NULL) {
        set_error(context, "out of memory");
        return false;
    }
    strcpy(params_copy, params_text);
    char **params = NULL;
    size_t param_count = 0;
    char *cursor = params_copy;
    if (*trim(cursor) != '\0') {
        for (;;) {
            char *comma = strchr(cursor, ',');
            if (comma != NULL) {
                *comma = '\0';
            }
            char *parameter = trim(cursor);
            if (!is_identifier_text(parameter)) {
                free(params_copy);
                for (size_t index = 0; index < param_count; index++) {
                    free(params[index]);
                }
                free(params);
                set_error(context, "invalid macro parameter name");
                return false;
            }
            for (size_t index = 0; index < param_count; index++) {
                if (strcmp(params[index], parameter) == 0) {
                    free(params_copy);
                    for (size_t index2 = 0; index2 < param_count; index2++) {
                        free(params[index2]);
                    }
                    free(params);
                    set_error(context, "duplicate macro parameter");
                    return false;
                }
            }
            char **new_params = realloc(params, (param_count + 1) * sizeof(char *));
            if (new_params == NULL) {
                free(params_copy);
                for (size_t index = 0; index < param_count; index++) {
                    free(params[index]);
                }
                free(params);
                set_error(context, "out of memory");
                return false;
            }
            params = new_params;
            params[param_count] = malloc(strlen(parameter) + 1);
            if (params[param_count] == NULL) {
                free(params_copy);
                for (size_t index = 0; index < param_count; index++) {
                    free(params[index]);
                }
                free(params);
                set_error(context, "out of memory");
                return false;
            }
            strcpy(params[param_count], parameter);
            param_count++;
            if (comma == NULL) {
                break;
            }
            cursor = comma + 1;
        }
    }
    free(params_copy);
    size_t name_length = strlen(base) + 4;
    *name_out = malloc(name_length);
    if (*name_out == NULL) {
        for (size_t index = 0; index < param_count; index++) {
            free(params[index]);
        }
        free(params);
        set_error(context, "out of memory");
        return false;
    }
    snprintf(*name_out, name_length, "@[%s]", base);
    *params_out = params;
    *param_count_out = param_count;
    return true;
}

static bool process_file(struct PreprocessContext *context, const char *path, int depth);

static bool parse_include_path(struct PreprocessContext *context, const char *line, char *path, size_t path_size) {
    const char *prefix = "@[include(";
    if (strncmp(line, prefix, strlen(prefix)) != 0) {
        return false;
    }
    const char *path_key = strstr(line, "path");
    if (path_key == NULL) {
        set_error(context, "include directive missing path");
        return false;
    }
    const char *quote = strchr(path_key, '"');
    if (quote == NULL) {
        set_error(context, "include directive missing path string");
        return false;
    }
    const char *end_quote = strchr(quote + 1, '"');
    if (end_quote == NULL) {
        set_error(context, "include directive path string is not closed");
        return false;
    }
    size_t length = (size_t)(end_quote - quote - 1);
    if (length >= path_size) {
        set_error(context, "include path is too long");
        return false;
    }
    memcpy(path, quote + 1, length);
    path[length] = '\0';
    return true;
}

static bool is_absolute_path(const char *path) {
    if (path[0] == '/' || path[0] == '\\') {
        return true;
    }
    return ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) && path[1] == ':';
}

static bool process_line(struct PreprocessContext *context, const char *path, const char *line, int line_number, int depth);

static bool process_file(struct PreprocessContext *context, const char *path, int depth) {
    if (depth > 16) {
        set_error(context, "include depth limit exceeded");
        return false;
    }
    char *content = source_read_whole_file(path);
    if (content == NULL) {
        set_error(context, "cannot read source file");
        return false;
    }
    bool closed_block_comment = true;
    char *cleaned = source_strip_comments(content, &closed_block_comment);
    free(content);
    if (cleaned == NULL) {
        set_error(context, "cannot process source comments");
        return false;
    }
    if (!closed_block_comment) {
        free(cleaned);
        set_error(context, "unclosed block comment");
        return false;
    }

    char **lines = NULL;
    size_t line_count = 0;
    size_t line_capacity = 0;
    char *cursor = cleaned;
    while (cursor != NULL) {
        char *newline = strchr(cursor, '\n');
        if (newline != NULL) {
            *newline = '\0';
        }
        size_t length = strlen(cursor);
        if (length > 0 && cursor[length - 1] == '\r') {
            cursor[length - 1] = '\0';
        }
        if (line_count == line_capacity) {
            size_t new_capacity = line_capacity == 0 ? 128 : line_capacity * 2;
            char **new_lines = realloc(lines, new_capacity * sizeof(char *));
            if (new_lines == NULL) {
                free(lines);
                free(cleaned);
                set_error(context, "out of memory reading source");
                return false;
            }
            lines = new_lines;
            line_capacity = new_capacity;
        }
        lines[line_count++] = cursor;
        cursor = (newline != NULL) ? newline + 1 : NULL;
    }

    char current_dir[1024] = "";
    const char *last_separator = strrchr(path, '\\');
    const char *last_forward = strrchr(path, '/');
    if (last_forward > last_separator) {
        last_separator = last_forward;
    }
    if (last_separator != NULL) {
        size_t directory_length = (size_t)(last_separator - path + 1);
        if (directory_length < sizeof(current_dir)) {
            memcpy(current_dir, path, directory_length);
            current_dir[directory_length] = '\0';
        }
    }

    bool success = true;
    for (size_t index = 0; index < line_count && success; index++) {
        char *line = trim(lines[index]);
        if (line[0] == '\0') {
            continue;
        }
        if (strncmp(line, "#define", 7) == 0) {
            char *header = trim(line + 7);
            if (header[0] == '\0') {
                set_error(context, "macro name is empty");
                success = false;
                break;
            }
            char *macro_name = NULL;
            char **macro_params = NULL;
            size_t macro_param_count = 0;
            if (!parse_macro_header(context, header, &macro_name, &macro_params, &macro_param_count)) {
                success = false;
                break;
            }
            size_t body_capacity = 256;
            size_t body_length = 0;
            char *body = malloc(body_capacity);
            if (body == NULL) {
                free(macro_name);
                set_error(context, "out of memory for macro");
                success = false;
                break;
            }
            body[0] = '\0';
            bool found_end = false;
            while (index + 1 < line_count) {
                index++;
                char *body_line = trim(lines[index]);
                if (strcmp(body_line, "#endef") == 0) {
                    found_end = true;
                    break;
                }
                size_t needed = body_length + strlen(body_line) + 2;
                if (needed > body_capacity) {
                    while (body_capacity < needed) {
                        body_capacity *= 2;
                    }
                    char *new_body = realloc(body, body_capacity);
                    if (new_body == NULL) {
                        free(body);
                        free(macro_name);
                        set_error(context, "out of memory for macro body");
                        success = false;
                        break;
                    }
                    body = new_body;
                }
                if (body_length > 0) {
                    body[body_length++] = '\n';
                }
                strcpy(body + body_length, body_line);
                body_length = strlen(body);
            }
            if (!success) {
                free(body);
                free(macro_name);
                for (size_t param_index = 0; param_index < macro_param_count; param_index++) {
                    free(macro_params[param_index]);
                }
                free(macro_params);
                break;
            }
            if (!found_end) {
                free(body);
                free(macro_name);
                for (size_t param_index = 0; param_index < macro_param_count; param_index++) {
                    free(macro_params[param_index]);
                }
                free(macro_params);
                set_error(context, "missing #endef for macro");
                success = false;
                break;
            }
            bool stored = add_macro(context, macro_name, macro_params, macro_param_count, body);
            free(macro_name);
            for (size_t param_index = 0; param_index < macro_param_count; param_index++) {
                free(macro_params[param_index]);
            }
            free(macro_params);
            if (!stored) {
                free(body);
                set_error(context, "cannot store macro");
                success = false;
                break;
            }
            free(body);
            continue;
        }
        if (strncmp(line, "@[include(", 10) == 0) {
            char include_path[1024];
            if (!parse_include_path(context, line, include_path, sizeof(include_path))) {
                success = false;
                break;
            }
            char resolved[2048];
            if (is_absolute_path(include_path)) {
                snprintf(resolved, sizeof(resolved), "%s", include_path);
            } else {
                snprintf(resolved, sizeof(resolved), "%s%s", current_dir, include_path);
            }
            if (!process_file(context, resolved, depth + 1)) {
                success = false;
                break;
            }
            continue;
        }
        if (!process_line(context, path, line, (int)(index + 1), depth)) {
            success = false;
            break;
        }
    }

    free(lines);
    free(cleaned);
    return success;
}

static bool append_buffer(char **buffer, size_t *length, size_t *capacity, const char *text, size_t count) {
    if (*length + count + 1 > *capacity) {
        size_t new_capacity = *capacity == 0 ? 64 : *capacity;
        while (new_capacity < *length + count + 1) {
            new_capacity *= 2;
        }
        char *new_buffer = realloc(*buffer, new_capacity);
        if (new_buffer == NULL) {
            return false;
        }
        *buffer = new_buffer;
        *capacity = new_capacity;
    }
    if (count > 0) {
        memcpy(*buffer + *length, text, count);
        *length += count;
    }
    (*buffer)[*length] = '\0';
    return true;
}

static bool substitute_macro_body(
    struct PreprocessContext *context,
    struct Macro *macro,
    char **arguments,
    size_t argument_count,
    size_t invocation_id,
    char **output
) {
    (void)argument_count;
    size_t capacity = 128;
    size_t length = 0;
    char *result = malloc(capacity);
    if (result == NULL) {
        set_error(context, "out of memory expanding macro");
        return false;
    }
    result[0] = '\0';
    const char *body = macro->body;
    for (size_t index = 0; body[index] != '\0';) {
        if (body[index] == '$' && ((body[index + 1] >= 'A' && body[index + 1] <= 'Z')
                || (body[index + 1] >= 'a' && body[index + 1] <= 'z')
                || body[index + 1] == '_')) {
            size_t end = index + 2;
            while ((body[end] >= 'A' && body[end] <= 'Z') || (body[end] >= 'a' && body[end] <= 'z')
                || (body[end] >= '0' && body[end] <= '9') || body[end] == '_') {
                end++;
            }
            size_t name_length = end - (index + 1);
            size_t parameter_index = SIZE_MAX;
            for (size_t param = 0; param < macro->param_count; param++) {
                if (strlen(macro->params[param]) == name_length
                    && strncmp(macro->params[param], body + index + 1, name_length) == 0) {
                    parameter_index = param;
                    break;
                }
            }
            if (parameter_index == SIZE_MAX) {
                free(result);
                set_error(context, "unknown macro parameter in body");
                return false;
            }
            const char *argument = arguments[parameter_index];
            if (!append_buffer(&result, &length, &capacity, argument, strlen(argument))) {
                free(result);
                set_error(context, "out of memory expanding macro");
                return false;
            }
            index = end;
            continue;
        }
        if (body[index] == '%' && body[index + 1] == '%') {
            size_t end = index + 2;
            if (!((body[end] >= 'A' && body[end] <= 'Z') || (body[end] >= 'a' && body[end] <= 'z') || body[end] == '_')) {
                free(result);
                set_error(context, "macro local label requires an identifier after %%");
                return false;
            }
            end++;
            while ((body[end] >= 'A' && body[end] <= 'Z') || (body[end] >= 'a' && body[end] <= 'z')
                || (body[end] >= '0' && body[end] <= '9') || body[end] == '_') {
                end++;
            }
            char label[256];
            int label_length = snprintf(
                label,
                sizeof(label),
                "__macro%zu_%.*s",
                invocation_id,
                (int)(end - (index + 2)),
                body + index + 2
            );
            if (label_length < 0 || (size_t)label_length >= sizeof(label)) {
                free(result);
                set_error(context, "macro local label is too long");
                return false;
            }
            if (!append_buffer(&result, &length, &capacity, label, (size_t)label_length)) {
                free(result);
                set_error(context, "out of memory expanding macro");
                return false;
            }
            index = end;
            continue;
        }
        if (!append_buffer(&result, &length, &capacity, body + index, 1)) {
            free(result);
            set_error(context, "out of memory expanding macro");
            return false;
        }
        index++;
    }
    *output = result;
    return true;
}

static bool expand_text(
    struct PreprocessContext *context,
    const char *input,
    char **output,
    int depth
) {
    if (depth > 64) {
        set_error(context, "macro expansion depth limit exceeded");
        return false;
    }
    size_t capacity = strlen(input) + 64;
    size_t length = 0;
    char *result = malloc(capacity);
    if (result == NULL) {
        set_error(context, "out of memory expanding macros");
        return false;
    }
    result[0] = '\0';
    for (size_t index = 0; input[index] != '\0';) {
        if (input[index] != '@' || input[index + 1] != '[') {
            if (!append_buffer(&result, &length, &capacity, input + index, 1)) {
                free(result);
                set_error(context, "out of memory expanding macros");
                return false;
            }
            index++;
            continue;
        }
        const char *close = strchr(input + index + 2, ']');
        if (close == NULL) {
            if (!append_buffer(&result, &length, &capacity, input + index, strlen(input + index))) {
                free(result);
                set_error(context, "out of memory expanding macros");
                return false;
            }
            break;
        }
        size_t inner_length = (size_t)(close - (input + index + 2));
        char *inner = malloc(inner_length + 1);
        if (inner == NULL) {
            free(result);
            set_error(context, "out of memory expanding macros");
            return false;
        }
        memcpy(inner, input + index + 2, inner_length);
        inner[inner_length] = '\0';
        char *inner_trimmed = trim(inner);
        char *paren = strchr(inner_trimmed, '(');
        if (paren != NULL) {
            *paren = '\0';
        }
        char *base_name = trim(inner_trimmed);
        size_t lookup_length = strlen(base_name) + 4;
        char *lookup_name = malloc(lookup_length);
        if (lookup_name == NULL) {
            free(inner);
            free(result);
            set_error(context, "out of memory expanding macros");
            return false;
        }
        snprintf(lookup_name, lookup_length, "@[%s]", base_name);
        struct Macro *macro = find_macro(context, lookup_name, strlen(lookup_name));
        free(lookup_name);
        if (macro == NULL) {
            size_t original_length = (size_t)(close - (input + index)) + 1;
            if (!append_buffer(&result, &length, &capacity, input + index, original_length)) {
                free(inner);
                free(result);
                set_error(context, "out of memory expanding macros");
                return false;
            }
            free(inner);
            index = (size_t)(close - input) + 1;
            continue;
        }
        char **arguments = NULL;
        size_t argument_count = 0;
        bool args_ok = true;
        if (paren != NULL) {
            char *args_text = trim(paren + 1);
            size_t args_length = strlen(args_text);
            if (args_length == 0 || args_text[args_length - 1] != ')') {
                args_ok = false;
            } else {
                args_text[args_length - 1] = '\0';
                char *args_copy = malloc(strlen(args_text) + 1);
                if (args_copy == NULL) {
                    args_ok = false;
                } else {
                    strcpy(args_copy, args_text);
                    if (*trim(args_copy) != '\0') {
                        char *cursor = args_copy;
                        int nesting = 0;
                        for (;;) {
                            char *comma = NULL;
                            for (char *scan = cursor; *scan != '\0'; scan++) {
                                if (*scan == '(') {
                                    nesting++;
                                } else if (*scan == ')') {
                                    nesting--;
                                } else if (*scan == ',' && nesting == 0) {
                                    comma = scan;
                                    break;
                                }
                            }
                            if (comma != NULL) {
                                *comma = '\0';
                            }
                            char *argument = trim(cursor);
                            if (*argument == '\0') {
                                args_ok = false;
                                break;
                            }
                            char **new_arguments = realloc(arguments, (argument_count + 1) * sizeof(char *));
                            if (new_arguments == NULL) {
                                args_ok = false;
                                break;
                            }
                            arguments = new_arguments;
                            arguments[argument_count] = malloc(strlen(argument) + 1);
                            if (arguments[argument_count] == NULL) {
                                args_ok = false;
                                break;
                            }
                            strcpy(arguments[argument_count], argument);
                            argument_count++;
                            if (comma == NULL) {
                                break;
                            }
                            cursor = comma + 1;
                        }
                    }
                    free(args_copy);
                }
            }
        }
        if (!args_ok || argument_count != macro->param_count) {
            for (size_t arg = 0; arg < argument_count; arg++) {
                free(arguments[arg]);
            }
            free(arguments);
            free(inner);
            free(result);
            set_error(context, "macro argument count mismatch");
            return false;
        }
        char *substituted = NULL;
        size_t invocation_id = context->expansion_counter++;
        if (!substitute_macro_body(context, macro, arguments, argument_count, invocation_id, &substituted)) {
            for (size_t arg = 0; arg < argument_count; arg++) {
                free(arguments[arg]);
            }
            free(arguments);
            free(inner);
            free(result);
            return false;
        }
        for (size_t arg = 0; arg < argument_count; arg++) {
            free(arguments[arg]);
        }
        free(arguments);
        free(inner);
        char *recursive = NULL;
        if (!expand_text(context, substituted, &recursive, depth + 1)) {
            free(substituted);
            free(result);
            return false;
        }
        free(substituted);
        bool appended = append_buffer(&result, &length, &capacity, recursive, strlen(recursive));
        free(recursive);
        if (!appended) {
            free(result);
            set_error(context, "out of memory expanding macros");
            return false;
        }
        index = (size_t)(close - input) + 1;
    }
    *output = result;
    return true;
}

static bool process_line(struct PreprocessContext *context, const char *path, const char *line, int line_number, int depth) {
    if (depth > 16) {
        set_error(context, "macro expansion depth limit exceeded");
        return false;
    }
    char *expanded = NULL;
    if (!expand_text(context, line, &expanded, 0)) {
        return false;
    }
    char *cursor = expanded;
    while (cursor != NULL) {
        char *newline = strchr(cursor, '\n');
        if (newline != NULL) {
            *newline = '\0';
        }
        char *trimmed = trim(cursor);
        if (trimmed[0] != '\0') {
            if (strncmp(trimmed, "@[include(", 10) == 0) {
                char include_path[1024];
                if (!parse_include_path(context, trimmed, include_path, sizeof(include_path))) {
                    free(expanded);
                    return false;
                }
                char resolved[2048];
                if (is_absolute_path(include_path)) {
                    snprintf(resolved, sizeof(resolved), "%s", include_path);
                } else {
                    char current_dir[1024] = "";
                    const char *last_separator = strrchr(path, '\\');
                    const char *last_forward = strrchr(path, '/');
                    if (last_forward > last_separator) {
                        last_separator = last_forward;
                    }
                    if (last_separator != NULL) {
                        size_t directory_length = (size_t)(last_separator - path + 1);
                        if (directory_length < sizeof(current_dir)) {
                            memcpy(current_dir, path, directory_length);
                            current_dir[directory_length] = '\0';
                        }
                    }
                    snprintf(resolved, sizeof(resolved), "%s%s", current_dir, include_path);
                }
                (void)depth;
                if (!process_file(context, resolved, depth + 1)) {
                    free(expanded);
                    return false;
                }
            } else if (!source_list_push(context->output, trimmed, line_number)) {
                free(expanded);
                set_error(context, "out of memory storing source line");
                return false;
            }
        }
        cursor = (newline != NULL) ? newline + 1 : NULL;
    }
    free(expanded);
    return true;
}

bool source_load_file(const char *path, SourceList_t *list, char *error, size_t error_size) {
    if (path == NULL || list == NULL) {
        return false;
    }
    memset(list, 0, sizeof(SourceList_t));
    struct PreprocessContext context;
    memset(&context, 0, sizeof(context));
    context.output = list;
    context.error = error;
    context.error_size = error_size;
    if (error != NULL && error_size > 0) {
        error[0] = '\0';
    }
    bool success = process_file(&context, path, 0);
    for (size_t index = 0; index < context.macro_count; index++) {
        free_macro_fields(&context.macros[index]);
    }
    free(context.macros);
    if (!success) {
        source_list_free(list);
    }
    return success;
}
