#include "./assembler_internal.h"

bool asm_split_strings(struct Assembler *a, const char *text, uint8_t **out_bytes, size_t *out_length) {
    size_t capacity = 64;
    size_t length = 0;
    uint8_t *bytes = malloc(capacity);
    if (bytes == NULL) {
        asm_error(a, "out of memory");
        return false;
    }
    const char *cursor = text;
    bool found_string = false;
    while (*cursor != '\0') {
        while (*cursor == ' ' || *cursor == '\t' || *cursor == ',') {
            cursor++;
        }
        if (*cursor == '\0') {
            break;
        }
        if (*cursor != '"') {
            free(bytes);
            asm_error(a, "expected string literal in chars data");
            return false;
        }
        cursor++;
        found_string = true;
        while (*cursor != '\0' && *cursor != '"') {
            unsigned char value;
            if (*cursor == '\\') {
                cursor++;
                if (*cursor == '\0') {
                    free(bytes);
                    asm_error(a, "unterminated escape sequence");
                    return false;
                }
                char escape = *cursor++;
                switch (escape) {
                    case 'n': value = '\n'; break;
                    case 'r': value = '\r'; break;
                    case 't': value = '\t'; break;
                    case '0': value = '\0'; break;
                    case '\\': value = '\\'; break;
                    case '"': value = '"'; break;
                    case 'x': {
                        if (cursor[0] == '\0' || cursor[1] == '\0') {
                            free(bytes);
                            asm_error(a, "invalid hex escape");
                            return false;
                        }
                        char hex_literal[5] = { '0', 'x', cursor[0], cursor[1], '\0' };
                        cursor += 2;
                        uint64_t escaped = 0;
                        if (!asm_parse_number(hex_literal, &escaped)) {
                            free(bytes);
                            asm_error(a, "invalid hex escape");
                            return false;
                        }
                        value = (unsigned char)escaped;
                        break;
                    }
                    default:
                        value = (unsigned char)escape;
                        break;
                }
            } else {
                value = (unsigned char)*cursor++;
            }
            if (length == capacity) {
                capacity *= 2;
                uint8_t *new_bytes = realloc(bytes, capacity);
                if (new_bytes == NULL) {
                    free(bytes);
                    asm_error(a, "out of memory");
                    return false;
                }
                bytes = new_bytes;
            }
            bytes[length++] = value;
        }
        if (*cursor != '"') {
            free(bytes);
            asm_error(a, "unterminated string literal");
            return false;
        }
        cursor++;
    }
    if (!found_string) {
        free(bytes);
        asm_error(a, "missing string literal");
        return false;
    }
    *out_bytes = bytes;
    *out_length = length;
    return true;
}

bool asm_emit_data_bytes(struct Assembler *a, const uint8_t *bytes, size_t length) {
    if (a->current_kind != SECTION_DATA) {
        asm_error(a, "data declarations are only allowed in data section");
        return false;
    }
    if (a->current_initialized) {
        return asm_emit_bytes(a, bytes, (uint64_t)length);
    }
    return asm_emit_zeros(a, (uint64_t)length);
}

bool asm_process_byte_data(struct Assembler *a, const char *line) {
    const char *prefix = "@[byte(";
    if (strncmp(line, prefix, strlen(prefix)) != 0) {
        return false;
    }
    const char *length_start = line + strlen(prefix);
    const char *close_parenthesis = strchr(length_start, ')');
    if (close_parenthesis == NULL) {
        asm_error(a, "byte directive is missing ')'");
        return false;
    }
    char length_text[32];
    size_t length_size = (size_t)(close_parenthesis - length_start);
    if (length_size == 0 || length_size >= sizeof(length_text)) {
        asm_error(a, "invalid byte length");
        return false;
    }
    memcpy(length_text, length_start, length_size);
    length_text[length_size] = '\0';
    uint64_t byte_length = 0;
    if (!asm_parse_number(asm_trim(length_text), &byte_length) || byte_length == 0 || byte_length > 8) {
        asm_error(a, "byte length must be 1..8");
        return false;
    }
    const char *after_parenthesis = close_parenthesis + 1;
    while (*after_parenthesis == ' ' || *after_parenthesis == '\t') {
        after_parenthesis++;
    }
    if (*after_parenthesis == ']') {
        after_parenthesis++;
    }
    const char *values_text = asm_trim((char *)after_parenthesis);
    if (*values_text == '\0') {
        uint8_t zero[8];
        memset(zero, 0, sizeof(zero));
        return asm_emit_data_bytes(a, zero, (size_t)byte_length);
    }
    const char *cursor = values_text;
    while (*cursor != '\0') {
        while (*cursor == ' ' || *cursor == '\t') {
            cursor++;
        }
        if (*cursor == '\0') {
            break;
        }
        const char *token_start = cursor;
        while (*cursor != '\0' && *cursor != ',') {
            cursor++;
        }
        char token[128];
        size_t token_length = (size_t)(cursor - token_start);
        while (token_length > 0 && (token_start[token_length - 1] == ' ' || token_start[token_length - 1] == '\t')) {
            token_length--;
        }
        if (token_length == 0 || token_length >= sizeof(token)) {
            asm_error(a, "invalid byte data value");
            return false;
        }
        memcpy(token, token_start, token_length);
        token[token_length] = '\0';
        char *trimmed_token = asm_trim(token);
        uint64_t value = 0;
        if (!asm_parse_number(trimmed_token, &value)) {
            char symbol[128];
            int64_t addend = 0;
            const char *plus = strchr(trimmed_token, '+');
            const char *minus = strchr(trimmed_token, '-');
            const char *split = plus != NULL ? plus : minus;
            if (split != NULL) {
                size_t symbol_length = (size_t)(split - trimmed_token);
                if (symbol_length == 0 || symbol_length >= sizeof(symbol)) {
                    asm_error(a, "invalid data value '%s'", token);
                    return false;
                }
                memcpy(symbol, trimmed_token, symbol_length);
                symbol[symbol_length] = '\0';
                uint64_t magnitude = 0;
                if (!asm_parse_number(split + 1, &magnitude)) {
                    asm_error(a, "invalid data value '%s'", token);
                    return false;
                }
                addend = split == minus ? -(int64_t)magnitude : (int64_t)magnitude;
            } else {
                if (strlen(trimmed_token) >= sizeof(symbol)) {
                    asm_error(a, "invalid data value '%s'", token);
                    return false;
                }
                strcpy(symbol, trimmed_token);
            }
            if (!asm_is_identifier(symbol)) {
                asm_error(a, "invalid data value '%s'", token);
                return false;
            }
            uint8_t zeros[8] = { 0 };
            if (a->current_initialized) {
                if (!asm_ensure_segment(a)) {
                    return false;
                }
                struct Segment *segment = a->current_segment;
                uint64_t byte_offset = segment->size;
                if (!asm_emit_data_bytes(a, zeros, (size_t)byte_length)) {
                    return false;
                }
                if (!asm_add_fixup(
                        a,
                        ASM_FIXUP_DATA,
                        segment,
                        byte_offset,
                        0,
                        symbol,
                        0,
                        addend,
                        (uint32_t)byte_length)) {
                    return false;
                }
            } else {
                if (!asm_emit_data_bytes(a, zeros, (size_t)byte_length)) {
                    return false;
                }
            }
        } else {
            if (byte_length < 8 && (value >> (byte_length * 8)) != 0) {
                asm_error(a, "value %" PRIu64 " does not fit in %" PRIu64 " bytes", value, byte_length);
                return false;
            }
            uint8_t encoded[8];
            asm_write_le64(encoded, value);
            if (!asm_emit_data_bytes(a, encoded, (size_t)byte_length)) {
                return false;
            }
        }
        if (*cursor == ',') {
            cursor++;
        }
    }
    return true;
}

bool asm_process_chars_data(struct Assembler *a, const char *line) {
    const char *prefix = "@[chars(";
    if (strncmp(line, prefix, strlen(prefix)) != 0) {
        return false;
    }
    const char *params_start = line + strlen(prefix);
    const char *close_parenthesis = strchr(params_start, ')');
    if (close_parenthesis == NULL) {
        asm_error(a, "chars directive is missing ')'");
        return false;
    }
    char params[128];
    size_t params_length = (size_t)(close_parenthesis - params_start);
    if (params_length >= sizeof(params)) {
        asm_error(a, "chars parameters are too long");
        return false;
    }
    memcpy(params, params_start, params_length);
    params[params_length] = '\0';
    bool zero_end = false;
    if (params_length > 0) {
        char *zero_key = strstr(params, "zero_end");
        if (zero_key != NULL) {
            char *equals = strchr(zero_key, '=');
            if (equals == NULL) {
                asm_error(a, "invalid zero_end parameter");
                return false;
            }
            char *value = asm_trim(equals + 1);
            if (asm_equals_ignore_case(value, "true")) {
                zero_end = true;
            } else if (asm_equals_ignore_case(value, "false")) {
                zero_end = false;
            } else {
                asm_error(a, "invalid zero_end value");
                return false;
            }
        }
    }
    const char *after_parenthesis = close_parenthesis + 1;
    while (*after_parenthesis == ' ' || *after_parenthesis == '\t') {
        after_parenthesis++;
    }
    if (*after_parenthesis == ']') {
        after_parenthesis++;
    }
    const char *strings_text = asm_trim((char *)after_parenthesis);
    uint8_t *bytes = NULL;
    size_t length = 0;
    if (!asm_split_strings(a, strings_text, &bytes, &length)) {
        return false;
    }
    if (zero_end) {
        uint8_t *new_bytes = realloc(bytes, length + 1);
        if (new_bytes == NULL) {
            free(bytes);
            asm_error(a, "out of memory");
            return false;
        }
        bytes = new_bytes;
        bytes[length++] = 0;
    }
    bool ok = asm_emit_data_bytes(a, bytes, length);
    free(bytes);
    return ok;
}

bool asm_parse_permission(const char *text, uint32_t *flags) {
    if (text == NULL || *text == '\0' || flags == NULL) {
        return false;
    }
    uint32_t result = 0;
    for (const char *cursor = text; *cursor != '\0'; cursor++) {
        char c = *cursor;
        if (c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 'a');
        }
        if (c == 'r') {
            result |= IMAGE_FLAG_READ;
        } else if (c == 'w') {
            result |= IMAGE_FLAG_WRITE;
        } else if (c == 'x') {
            result |= IMAGE_FLAG_EXECUTE;
        } else if (c == 'u') {
            result |= IMAGE_FLAG_USER;
        } else {
            return false;
        }
    }
    *flags = result;
    return true;
}

bool asm_process_data_directive(struct Assembler *a, const char *line) {
    bool initialized = true;
    uint32_t permission = IMAGE_FLAG_READ | IMAGE_FLAG_WRITE;
    bool permission_explicit = false;
    char section_name[ASM_NAME_MAX];
    section_name[0] = '\0';
    if (strcmp(line, "@[data]") != 0) {
        const char *prefix = "@[data(";
        if (strncmp(line, prefix, strlen(prefix)) != 0) {
            asm_error(a, "invalid data directive");
            return false;
        }
        const char *close_parenthesis = strrchr(line, ')');
        if (close_parenthesis == NULL) {
            asm_error(a, "data directive is missing ')'");
            return false;
        }
        char params[256];
        size_t params_length = (size_t)(close_parenthesis - (line + strlen(prefix)));
        if (params_length >= sizeof(params)) {
            asm_error(a, "data parameters are too long");
            return false;
        }
        memcpy(params, line + strlen(prefix), params_length);
        params[params_length] = '\0';
        char *cursor = params;
        while (*cursor != '\0') {
            char *comma = strchr(cursor, ',');
            if (comma != NULL) {
                *comma = '\0';
            }
            char *parameter = asm_trim(cursor);
            if (*parameter != '\0') {
                char *equals = strchr(parameter, '=');
                if (equals == NULL) {
                    asm_error(a, "invalid data parameter '%s'", parameter);
                    return false;
                }
                *equals = '\0';
                char *key = asm_trim(parameter);
                char *value = asm_trim(equals + 1);
                if (asm_equals_ignore_case(key, "init")) {
                    if (asm_equals_ignore_case(value, "true")) {
                        initialized = true;
                    } else if (asm_equals_ignore_case(value, "false")) {
                        initialized = false;
                    } else {
                        asm_error(a, "invalid init value");
                        return false;
                    }
                } else if (asm_equals_ignore_case(key, "permission")) {
                    size_t value_length = strlen(value);
                    if (value_length >= 2 && value[0] == '"' && value[value_length - 1] == '"') {
                        value[value_length - 1] = '\0';
                        value++;
                    }
                    if (!asm_parse_permission(value, &permission)) {
                        asm_error(a, "invalid permission '%s'", value);
                        return false;
                    }
                    permission_explicit = true;
                } else if (asm_equals_ignore_case(key, "name")) {
                    size_t value_length = strlen(value);
                    if (value_length >= 2 && value[0] == '"' && value[value_length - 1] == '"') {
                        value[value_length - 1] = '\0';
                        value++;
                    }
                    if (value[0] == '\0' || strlen(value) >= sizeof(section_name)) {
                        asm_error(a, "invalid data section name");
                        return false;
                    }
                    snprintf(section_name, sizeof(section_name), "%s", value);
                } else {
                    asm_error(a, "unknown data parameter '%s'", key);
                    return false;
                }
            }
            if (comma == NULL) {
                break;
            }
            cursor = comma + 1;
        }
    }
    if (!initialized) {
        if (permission_explicit && (permission & (IMAGE_FLAG_READ | IMAGE_FLAG_WRITE | IMAGE_FLAG_EXECUTE)) != (IMAGE_FLAG_READ | IMAGE_FLAG_WRITE)) {
            asm_error(a, "uninitialized data permission must be rw");
            return false;
        }
        permission = IMAGE_FLAG_READ | IMAGE_FLAG_WRITE | (permission & IMAGE_FLAG_USER);
    }
    a->current_kind = SECTION_DATA;
    a->current_permission = permission;
    a->current_initialized = initialized;
    if (section_name[0] != '\0') {
        snprintf(a->current_section_name, sizeof(a->current_section_name), "%s", section_name);
    } else {
        snprintf(a->current_section_name, sizeof(a->current_section_name), "%s", initialized ? ".data" : ".bss");
    }
    asm_close_segment(a);
    return true;
}

bool asm_process_directive(struct Assembler *a, char *line) {
    if (strcmp(line, "@[code]") == 0) {
        a->current_kind = SECTION_CODE;
        a->current_permission = IMAGE_FLAG_READ | IMAGE_FLAG_EXECUTE;
        a->current_initialized = true;
        snprintf(a->current_section_name, sizeof(a->current_section_name), "%s", ".text");
        asm_close_segment(a);
        return true;
    }
    if (strncmp(line, "@[code(", 7) == 0) {
        const char *close_parenthesis = strrchr(line, ')');
        if (close_parenthesis == NULL) {
            asm_error(a, "code directive is missing ')'");
            return false;
        }
        char params[128];
        size_t params_length = (size_t)(close_parenthesis - (line + 7));
        if (params_length >= sizeof(params)) {
            asm_error(a, "code parameters are too long");
            return false;
        }
        memcpy(params, line + 7, params_length);
        params[params_length] = '\0';
        bool user = false;
        char section_name[ASM_NAME_MAX];
        section_name[0] = '\0';
        char *cursor = params;
        while (*cursor != '\0') {
            char *comma = strchr(cursor, ',');
            if (comma != NULL) {
                *comma = '\0';
            }
            char *parameter = asm_trim(cursor);
            if (*parameter != '\0') {
                char *equals = strchr(parameter, '=');
                if (equals == NULL) {
                    asm_error(a, "invalid code parameter '%s'", parameter);
                    return false;
                }
                *equals = '\0';
                char *key = asm_trim(parameter);
                char *value = asm_trim(equals + 1);
                if (asm_equals_ignore_case(key, "name")) {
                    size_t value_length = strlen(value);
                    if (value_length >= 2 && value[0] == '"' && value[value_length - 1] == '"') {
                        value[value_length - 1] = '\0';
                        value++;
                    }
                    if (value[0] == '\0' || strlen(value) >= sizeof(section_name)) {
                        asm_error(a, "invalid code section name");
                        return false;
                    }
                    snprintf(section_name, sizeof(section_name), "%s", value);
                    if (comma != NULL) {
                        cursor = comma + 1;
                    } else {
                        break;
                    }
                    continue;
                }
                if (!asm_equals_ignore_case(key, "user")) {
                    asm_error(a, "unknown code parameter '%s'", key);
                    return false;
                }
                if (asm_equals_ignore_case(value, "true")) {
                    user = true;
                } else if (asm_equals_ignore_case(value, "false")) {
                    user = false;
                } else {
                    asm_error(a, "invalid user value");
                    return false;
                }
            }
            if (comma == NULL) {
                break;
            }
            cursor = comma + 1;
        }
        a->current_kind = SECTION_CODE;
        a->current_permission = IMAGE_FLAG_READ | IMAGE_FLAG_EXECUTE | (user ? IMAGE_FLAG_USER : 0U);
        a->current_initialized = true;
        if (section_name[0] != '\0') {
            snprintf(a->current_section_name, sizeof(a->current_section_name), "%s", section_name);
        } else {
            snprintf(a->current_section_name, sizeof(a->current_section_name), "%s", ".text");
        }
        asm_close_segment(a);
        return true;
    }
    if (strncmp(line, "@[data", 6) == 0) {
        return asm_process_data_directive(a, line);
    }
    if (strncmp(line, "@[set_locate(", 13) == 0) {
        if (a->relocatable) {
            asm_error(a, "set_locate is not allowed in relocatable object mode");
            return false;
        }
        const char *key = strstr(line, "target");
        if (key == NULL) {
            asm_error(a, "set_locate directive missing target");
            return false;
        }
        const char *equals = strchr(key, '=');
        const char *close_parenthesis = strrchr(line, ')');
        if (equals == NULL || close_parenthesis == NULL || close_parenthesis <= equals) {
            asm_error(a, "invalid set_locate directive");
            return false;
        }
        char value_text[64];
        size_t value_length = (size_t)(close_parenthesis - (equals + 1));
        if (value_length == 0 || value_length >= sizeof(value_text)) {
            asm_error(a, "invalid set_locate target");
            return false;
        }
        memcpy(value_text, equals + 1, value_length);
        value_text[value_length] = '\0';
        uint64_t target = 0;
        if (!asm_parse_number(asm_trim(value_text), &target)) {
            asm_error(a, "invalid set_locate target");
            return false;
        }
        if (target < a->location) {
            asm_error(a, "set_locate target is behind current location");
            return false;
        }
        asm_close_segment(a);
        a->location = target;
        return true;
    }
    if (strncmp(line, "@[weak_import(", 14) == 0) {
        const char *close_parenthesis = strrchr(line, ')');
        const char *name_key = strstr(line, "name");
        if (close_parenthesis == NULL || name_key == NULL) {
            asm_error(a, "invalid weak_import directive");
            return false;
        }
        const char *equals = strchr(name_key, '=');
        if (equals == NULL || equals > close_parenthesis) {
            asm_error(a, "invalid weak_import directive");
            return false;
        }
        const char *value = equals + 1;
        while (*value == ' ' || *value == '\t') {
            value++;
        }
        char symbol[ASM_NAME_MAX];
        size_t length = (size_t)(close_parenthesis - value);
        if (length >= 2 && value[0] == '"' && value[length - 1] == '"') {
            value++;
            length -= 2;
        }
        if (length == 0 || length >= sizeof(symbol)) {
            asm_error(a, "invalid weak_import symbol name");
            return false;
        }
        memcpy(symbol, value, length);
        symbol[length] = '\0';
        if (a->weak_import_count == a->weak_import_capacity) {
            size_t capacity = a->weak_import_capacity == 0 ? 8 : a->weak_import_capacity * 2;
            char **names = realloc(a->weak_imports, capacity * sizeof(char *));
            if (names == NULL) {
                asm_error(a, "out of memory");
                return false;
            }
            a->weak_imports = names;
            a->weak_import_capacity = capacity;
        }
        char *copy = malloc(length + 1);
        if (copy == NULL) {
            asm_error(a, "out of memory");
            return false;
        }
        memcpy(copy, symbol, length + 1);
        a->weak_imports[a->weak_import_count++] = copy;
        return true;
    }
    if (strncmp(line, "@[byte(", 7) == 0) {
        return asm_process_byte_data(a, line);
    }
    if (strncmp(line, "@[chars(", 8) == 0) {
        return asm_process_chars_data(a, line);
    }
    asm_error(a, "unknown directive '%s'", line);
    return false;
}
