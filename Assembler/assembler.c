#include "./assembler_internal.h"

void asm_error(struct Assembler *a, const char *format, ...) {
    if (a->failed) {
        return;
    }
    char message[256];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);
    if (a->error != NULL && a->error_size > 0) {
        snprintf(a->error, a->error_size, "line %d: %s", a->line_number, message);
    }
    a->failed = true;
}

char *asm_trim(char *text) {
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') {
        text++;
    }
    size_t length = strlen(text);
    while (length > 0 && (text[length - 1] == ' ' || text[length - 1] == '\t' || text[length - 1] == '\r' || text[length - 1] == '\n')) {
        text[--length] = '\0';
    }
    return text;
}

bool asm_equals_ignore_case(const char *left, const char *right) {
    while (*left != '\0' && *right != '\0') {
        char l = *left;
        char r = *right;
        if (l >= 'a' && l <= 'z') {
            l = (char)(l - 'a' + 'A');
        }
        if (r >= 'a' && r <= 'z') {
            r = (char)(r - 'a' + 'A');
        }
        if (l != r) {
            return false;
        }
        left++;
        right++;
    }
    return *left == '\0' && *right == '\0';
}

bool asm_is_identifier(const char *text) {
    if (text == NULL || text[0] == '\0') {
        return false;
    }
    char first = text[0];
    if (!((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || first == '_')) {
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

void asm_write_le32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)(value);
    destination[1] = (uint8_t)(value >> 8);
    destination[2] = (uint8_t)(value >> 16);
    destination[3] = (uint8_t)(value >> 24);
}

void asm_write_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
    }
}

bool asm_parse_number(const char *text, uint64_t *value) {
    if (text == NULL || *text == '\0') {
        return false;
    }
    const char *cursor = text;
    uint64_t result = 0;
    if (cursor[0] == '0' && (cursor[1] == 'x' || cursor[1] == 'X')) {
        cursor += 2;
        if (*cursor == '\0') {
            return false;
        }
        while (*cursor != '\0') {
            uint64_t digit;
            char c = *cursor++;
            if (c >= '0' && c <= '9') {
                digit = (uint64_t)(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                digit = (uint64_t)(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                digit = (uint64_t)(c - 'A' + 10);
            } else {
                return false;
            }
            if (result > (UINT64_MAX - digit) / 16) {
                return false;
            }
            result = result * 16 + digit;
        }
    } else if (cursor[0] == '0' && (cursor[1] == 'b' || cursor[1] == 'B')) {
        cursor += 2;
        if (*cursor == '\0') {
            return false;
        }
        while (*cursor != '\0') {
            char c = *cursor++;
            if (c != '0' && c != '1') {
                return false;
            }
            uint64_t digit = (uint64_t)(c - '0');
            if (result > (UINT64_MAX - digit) / 2) {
                return false;
            }
            result = result * 2 + digit;
        }
    } else {
        while (*cursor != '\0') {
            char c = *cursor++;
            if (c < '0' || c > '9') {
                return false;
            }
            uint64_t digit = (uint64_t)(c - '0');
            if (result > (UINT64_MAX - digit) / 10) {
                return false;
            }
            result = result * 10 + digit;
        }
    }
    *value = result;
    return true;
}

bool asm_parse_register(const char *text, uint8_t *reg) {
    static const struct {
        const char *name;
        uint8_t value;
    } table[] = {
        { "MR", MR }, { "NR1", NR1 }, { "NR2", NR2 }, { "NR3", NR3 }, { "NR4", NR4 },
        { "NR5", NR5 }, { "NR6", NR6 }, { "NR7", NR7 }, { "NR8", NR8 }, { "NR9", NR9 },
        { "NRA", NRA }, { "TPR", TPR }, { "BPR", BPR }, { "LR", LR },
        { "NIP", NIP }, { "FPR", FPR },
    };
    for (size_t index = 0; index < sizeof(table) / sizeof(table[0]); index++) {
        if (asm_equals_ignore_case(text, table[index].name)) {
            *reg = table[index].value;
            return true;
        }
    }
    return false;
}

struct VariableSymbol *asm_find_variable(struct Assembler *a, const char *name) {
    for (size_t index = 0; index < a->variable_count; index++) {
        if (strcmp(a->variables[index].name, name) == 0) {
            return &a->variables[index];
        }
    }
    return NULL;
}

bool asm_add_variable(
    struct Assembler *a,
    const char *name,
    uint8_t condition_register,
    struct AddressExpression source
) {
    if (asm_find_variable(a, name) != NULL) {
        asm_error(a, "variable '%s' is already defined", name);
        return false;
    }
    if (a->variable_count == a->variable_capacity) {
        size_t new_capacity = a->variable_capacity == 0 ? 32 : a->variable_capacity * 2;
        struct VariableSymbol *new_variables = realloc(a->variables, new_capacity * sizeof(struct VariableSymbol));
        if (new_variables == NULL) {
            asm_error(a, "out of memory");
            return false;
        }
        a->variables = new_variables;
        a->variable_capacity = new_capacity;
    }
    struct VariableSymbol *variable = &a->variables[a->variable_count++];
    memset(variable, 0, sizeof(*variable));
    snprintf(variable->name, sizeof(variable->name), "%s", name);
    variable->condition_register = condition_register;
    variable->source = source;
    return true;
}

struct LabelSymbol *asm_find_label(struct Assembler *a, const char *name) {
    for (size_t index = 0; index < a->label_count; index++) {
        if (strcmp(a->labels[index].name, name) == 0) {
            return &a->labels[index];
        }
    }
    return NULL;
}

bool asm_define_label(struct Assembler *a, const char *name, uint64_t address) {
    if (asm_find_label(a, name) != NULL) {
        asm_error(a, "label '%s' is already defined", name);
        return false;
    }
    if (a->relocatable && a->current_segment == NULL) {
        if (!asm_ensure_segment(a)) {
            return false;
        }
    }
    if (a->label_count == a->label_capacity) {
        size_t new_capacity = a->label_capacity == 0 ? 32 : a->label_capacity * 2;
        struct LabelSymbol *new_labels = realloc(a->labels, new_capacity * sizeof(struct LabelSymbol));
        if (new_labels == NULL) {
            asm_error(a, "out of memory");
            return false;
        }
        a->labels = new_labels;
        a->label_capacity = new_capacity;
    }
    struct LabelSymbol *label = &a->labels[a->label_count++];
    memset(label, 0, sizeof(*label));
    snprintf(label->name, sizeof(label->name), "%s", name);
    label->address = address;
    label->segment = a->current_segment;
    label->offset = address;
    label->exported = false;
    return true;
}

int asm_imm_len(uint64_t value) {
    if (value <= 1ULL) {
        return 0;
    }
    if (value <= 3ULL) {
        return 1;
    }
    if (value <= 15ULL) {
        return 2;
    }
    if (value <= 255ULL) {
        return 3;
    }
    if (value <= 65535ULL) {
        return 4;
    }
    if (value <= ASM_MAX_IMMEDIATE) {
        return 5;
    }
    return -1;
}

uint64_t asm_mk_base(
    uint64_t op,
    uint64_t s1,
    uint64_t s2,
    uint64_t rd,
    uint64_t immlen,
    uint64_t tag,
    uint64_t immediate
) {
    return MK_INST(NORMAL, BASE, op, s1, s2, rd, immlen, MK_IMM(tag, immediate));
}

uint64_t asm_mk_scalar(
    uint64_t op,
    uint64_t s1,
    uint64_t s2,
    uint64_t rd,
    uint64_t immlen,
    uint64_t tag,
    uint64_t immediate
) {
    return MK_INST(NORMAL, SCALAR, op, s1, s2, rd, immlen, MK_IMM(tag, immediate));
}

bool asm_ensure_segment(struct Assembler *a) {
    if (a->current_segment != NULL
        && a->current_segment->start_address + a->current_segment->size == a->location) {
        return true;
    }
    struct Segment *segment = calloc(1, sizeof(struct Segment));
    if (segment == NULL) {
        asm_error(a, "out of memory");
        return false;
    }
    segment->start_address = a->relocatable ? 0 : a->location;
    if (a->current_section_name[0] != '\0') {
        snprintf(segment->name, sizeof(segment->name), "%s", a->current_section_name);
    } else if (a->current_kind == SECTION_CODE) {
        snprintf(segment->name, sizeof(segment->name), "%s", ".text");
    } else {
        snprintf(segment->name, sizeof(segment->name), "%s", a->current_initialized ? ".data" : ".bss");
    }
    segment->flags = a->current_permission
        | (a->current_initialized ? IMAGE_FLAG_OCCUPIES_FILE : IMAGE_FLAG_BSS);
    segment->alignment = 8;
    segment->initialized = a->current_initialized;
    if (a->segments_tail == NULL) {
        a->segments_head = segment;
    } else {
        a->segments_tail->next = segment;
    }
    a->segments_tail = segment;
    a->current_segment = segment;
    return true;
}

bool asm_emit_bytes(struct Assembler *a, const uint8_t *bytes, uint64_t length) {
    if (length == 0) {
        return true;
    }
    if (!asm_ensure_segment(a)) {
        return false;
    }
    struct Segment *segment = a->current_segment;
    uint64_t needed = segment->size + length;
    if (needed > segment->capacity) {
        uint64_t new_capacity = segment->capacity == 0 ? 64 : segment->capacity;
        while (new_capacity < needed) {
            new_capacity *= 2;
        }
        uint8_t *new_bytes = realloc(segment->bytes, (size_t)new_capacity);
        if (new_bytes == NULL) {
            asm_error(a, "out of memory");
            return false;
        }
        memset(new_bytes + segment->capacity, 0, (size_t)(new_capacity - segment->capacity));
        segment->bytes = new_bytes;
        segment->capacity = new_capacity;
    }
    if (segment->initialized) {
        memcpy(segment->bytes + segment->size, bytes, (size_t)length);
    } else {
        memset(segment->bytes + segment->size, 0, (size_t)length);
    }
    segment->size += length;
    a->location += length;
    return true;
}

bool asm_emit_zeros(struct Assembler *a, uint64_t length) {
    if (length == 0) {
        return true;
    }
    if (!asm_ensure_segment(a)) {
        return false;
    }
    uint8_t zeros[64];
    memset(zeros, 0, sizeof(zeros));
    uint64_t remaining = length;
    while (remaining > 0) {
        uint64_t chunk = remaining > sizeof(zeros) ? sizeof(zeros) : remaining;
        if (!asm_emit_bytes(a, zeros, chunk)) {
            return false;
        }
        remaining -= chunk;
    }
    return true;
}

bool asm_emit_word_capture(
    struct Assembler *a,
    uint64_t word,
    struct Segment **out_segment,
    uint64_t *out_offset
) {
    if (a->failed) {
        return false;
    }
    if (a->current_kind != SECTION_CODE) {
        asm_error(a, "instructions are only allowed in code section");
        return false;
    }
    if (!asm_ensure_segment(a)) {
        return false;
    }
    if (out_segment != NULL) {
        *out_segment = a->current_segment;
    }
    if (out_offset != NULL) {
        *out_offset = a->current_segment->size;
    }
    uint8_t bytes[8];
    asm_write_le64(bytes, word);
    return asm_emit_bytes(a, bytes, 8);
}

bool asm_emit_word(struct Assembler *a, uint64_t word) {
    return asm_emit_word_capture(a, word, NULL, NULL);
}

bool asm_add_fixup(
    struct Assembler *a,
    uint32_t kind,
    struct Segment *segment,
    uint64_t byte_offset,
    uint64_t instruction_address,
    const char *label,
    uint64_t base_word,
    int64_t addend,
    uint32_t width
) {
    if (a->fixup_count == a->fixup_capacity) {
        size_t new_capacity = a->fixup_capacity == 0 ? 16 : a->fixup_capacity * 2;
        struct JumpFixup *new_fixups = realloc(a->fixups, new_capacity * sizeof(struct JumpFixup));
        if (new_fixups == NULL) {
            asm_error(a, "out of memory");
            return false;
        }
        a->fixups = new_fixups;
        a->fixup_capacity = new_capacity;
    }
    struct JumpFixup *fixup = &a->fixups[a->fixup_count++];
    memset(fixup, 0, sizeof(*fixup));
    fixup->kind = kind;
    fixup->segment = segment;
    fixup->byte_offset = byte_offset;
    fixup->instruction_address = instruction_address;
    fixup->base_word = base_word;
    fixup->addend = addend;
    fixup->width = width;
    snprintf(fixup->label, sizeof(fixup->label), "%s", label);
    return true;
}

void asm_close_segment(struct Assembler *a) {
    a->current_segment = NULL;
    if (a->relocatable) {
        a->location = 0;
    }
}

bool asm_parse_address_expression(
    struct Assembler *a,
    const char *text,
    bool allow_variable,
    struct AddressExpression *expression
) {
    memset(expression, 0, sizeof(*expression));
    const char *cursor = text;
    while (*cursor == ' ' || *cursor == '\t') {
        cursor++;
    }
    char term[128];
    size_t term_length = 0;
    while (*cursor != '\0' && *cursor != '+' && *cursor != '-' && *cursor != ' ' && *cursor != '\t') {
        if (term_length + 1 >= sizeof(term)) {
            asm_error(a, "operand expression is too long");
            return false;
        }
        term[term_length++] = *cursor++;
    }
    term[term_length] = '\0';
    if (term_length == 0) {
        asm_error(a, "missing expression operand");
        return false;
    }
    uint8_t reg = 0;
    uint64_t number = 0;
    if (asm_parse_register(term, &reg)) {
        expression->has_register = true;
        expression->base_register = reg;
        expression->offset = 0;
    } else if (allow_variable && asm_find_variable(a, term) != NULL) {
        *expression = asm_find_variable(a, term)->source;
    } else if (asm_parse_number(term, &number)) {
        if (number > (uint64_t)INT64_MAX) {
            asm_error(a, "expression constant is too large");
            return false;
        }
        expression->has_register = false;
        expression->offset = (int64_t)number;
    } else {
        struct LabelSymbol *label = asm_find_label(a, term);
        if (label != NULL) {
            expression->has_register = false;
            expression->offset = (int64_t)label->address;
        } else {
            asm_error(a, "invalid expression term '%s'", term);
            return false;
        }
    }

    for (;;) {
        while (*cursor == ' ' || *cursor == '\t') {
            cursor++;
        }
        if (*cursor == '\0') {
            break;
        }
        char operation = *cursor++;
        if (operation != '+' && operation != '-') {
            asm_error(a, "invalid expression operator '%c'", operation);
            return false;
        }
        while (*cursor == ' ' || *cursor == '\t') {
            cursor++;
        }
        size_t number_length = 0;
        while (*cursor != '\0' && *cursor != '+' && *cursor != '-' && *cursor != ' ' && *cursor != '\t') {
            if (number_length + 1 >= sizeof(term)) {
                asm_error(a, "operand expression is too long");
                return false;
            }
            term[number_length++] = *cursor++;
        }
        term[number_length] = '\0';
        if (number_length == 0 || !asm_parse_number(term, &number)) {
            asm_error(a, "invalid expression number");
            return false;
        }
        if (number > (uint64_t)INT64_MAX) {
            asm_error(a, "expression constant is too large");
            return false;
        }
        if (operation == '+') {
            expression->offset += (int64_t)number;
        } else {
            expression->offset -= (int64_t)number;
        }
    }
    return true;
}

