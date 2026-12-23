#include "./assembler_internal.h"
#include "./source.h"

bool asm_split_operands(
    struct Assembler *a,
    char *rest,
    char *group_operands[],
    size_t *group_count,
    char **receiver
) {
    *group_count = 0;
    *receiver = NULL;
    rest = asm_trim(rest);
    if (*rest == '\0') {
        return true;
    }
    char *end = rest + strlen(rest);
    while (end > rest && (end[-1] == ' ' || end[-1] == '\t')) {
        end--;
    }
    char *receiver_start = end;
    while (receiver_start > rest && receiver_start[-1] != ' ' && receiver_start[-1] != '\t') {
        receiver_start--;
    }
    if (receiver_start == end) {
        asm_error(a, "missing receiver operand");
        return false;
    }
    *receiver = receiver_start;
    if (receiver_start == rest) {
        return true;
    }
    receiver_start[-1] = '\0';
    char *group_text = asm_trim(rest);
    if (*group_text == '\0') {
        return true;
    }
    char *cursor = group_text;
    while (*cursor != '\0') {
        char *comma = strchr(cursor, ',');
        if (comma != NULL) {
            *comma = '\0';
        }
        char *operand = asm_trim(cursor);
        if (*operand == '\0') {
            asm_error(a, "empty group operand");
            return false;
        }
        if (*group_count >= ASM_MAX_OPERANDS) {
            asm_error(a, "too many operands");
            return false;
        }
        group_operands[(*group_count)++] = operand;
        if (comma == NULL) {
            break;
        }
        cursor = comma + 1;
        if (*asm_trim(cursor) == '\0') {
            asm_error(a, "trailing comma in group");
            return false;
        }
    }
    return true;
}

bool asm_process_let(struct Assembler *a, const char *condition_text, const char *source_text, const char *name_text) {
    uint8_t condition_register = 0;
    if (!asm_parse_register(condition_text, &condition_register)) {
        asm_error(a, "LET condition must be a register");
        return false;
    }
    struct AddressExpression source;
    if (!asm_parse_address_expression(a, source_text, true, &source)) {
        return false;
    }
    if (!asm_is_identifier(name_text)) {
        asm_error(a, "invalid variable name '%s'", name_text);
        return false;
    }
    return asm_add_variable(a, name_text, condition_register, source);
}

bool asm_process_instruction(struct Assembler *a, char *line) {
    char *space = line;
    while (*space != '\0' && *space != ' ' && *space != '\t') {
        space++;
    }
    char *rest = space;
    if (*space != '\0') {
        *space = '\0';
        rest = space + 1;
    }
    char *mnemonic = asm_trim(line);
    rest = asm_trim(rest);

    if (asm_equals_ignore_case(mnemonic, "TRAP") && asm_equals_ignore_case(rest, "SOFT")) {
        return asm_emit_instruction(a, MK_TRAP(TRAP, SOFT, 0, 0, 0, 0));
    }
    if (asm_equals_ignore_case(mnemonic, "TRAP") && asm_equals_ignore_case(rest, "WAIT")) {
        return asm_emit_instruction(a, MK_TRAP(TRAP, WAIT, 0, 0, 0, 0));
    }

    char *group[ASM_MAX_OPERANDS];
    size_t group_count = 0;
    char *receiver = NULL;
    if (!asm_split_operands(a, rest, group, &group_count, &receiver)) {
        return false;
    }

    if (asm_equals_ignore_case(mnemonic, "HALT")) {
        if (group_count != 0 || receiver != NULL) {
            asm_error(a, "HALT takes no operands");
            return false;
        }
        return asm_emit_instruction(a, asm_mk_base(HALT, 0, 0, 0, 0, 0, 0));
    }
    if (asm_equals_ignore_case(mnemonic, "ERET")) {
        return asm_emit_eret_instruction(a, group, group_count, receiver);
    }
    if (receiver == NULL) {
        asm_error(a, "instruction '%s' requires operands", mnemonic);
        return false;
    }
    if (asm_equals_ignore_case(mnemonic, "LET")) {
        if (group_count != 2) {
            asm_error(a, "LET expects: LET Condition, source name");
            return false;
        }
        return asm_process_let(a, group[0], group[1], receiver);
    }
    if (asm_equals_ignore_case(mnemonic, "ADDR")) {
        if (group_count != 1) {
            asm_error(a, "ADDR expects: ADDR symbol receiver");
            return false;
        }
        uint8_t destination_register = 0;
        if (!asm_parse_register(receiver, &destination_register)) {
            asm_error(a, "ADDR receiver must be a register");
            return false;
        }
        if (!asm_is_identifier(group[0])) {
            asm_error(a, "ADDR symbol is invalid");
            return false;
        }
        if (!asm_emit_instruction(a, asm_mk_scalar(
                SSUB_S,
                destination_register,
                destination_register,
                destination_register,
                0,
                0,
                0))) {
            return false;
        }
        uint64_t high_word = asm_mk_scalar(
            SADD_S,
            0,
            destination_register,
            destination_register,
            5,
            IMM_TAG_ALU_HAS_IMMEDIATE,
            0
        );
        struct Segment *segment = NULL;
        uint64_t byte_offset = 0;
        if (!asm_emit_word_capture(a, high_word, &segment, &byte_offset)) {
            return false;
        }
        if (!asm_add_fixup(
                a,
                ASM_FIXUP_DATA_HIGH,
                segment,
                byte_offset,
                0,
                group[0],
                0,
                0,
                4)) {
            return false;
        }
        if (!asm_emit_instruction(a, asm_mk_scalar(
                LSFT_S,
                0,
                destination_register,
                destination_register,
                (uint64_t)asm_imm_len(32),
                IMM_TAG_ALU_HAS_IMMEDIATE,
                32))) {
            return false;
        }
        uint64_t low_word = asm_mk_scalar(
            SADD_S,
            0,
            destination_register,
            destination_register,
            5,
            IMM_TAG_ALU_HAS_IMMEDIATE,
            0
        );
        if (!asm_emit_word_capture(a, low_word, &segment, &byte_offset)) {
            return false;
        }
        return asm_add_fixup(
            a,
            ASM_FIXUP_DATA_LOW,
            segment,
            byte_offset,
            0,
            group[0],
            0,
            0,
            4
        );
    }
    if (asm_equals_ignore_case(mnemonic, "CSR")) {
        return asm_emit_csr_instruction(a, group, group_count, receiver);
    }
    if (asm_equals_ignore_case(mnemonic, "COPY")) {
        if (group_count != 1) {
            asm_error(a, "COPY expects source and receiver");
            return false;
        }
        uint8_t source_register = 0;
        uint8_t destination_register = 0;
        if (!asm_parse_register(group[0], &source_register) || !asm_parse_register(receiver, &destination_register)) {
            asm_error(a, "COPY operands must be registers");
            return false;
        }
        return asm_emit_instruction(a, asm_mk_base(COPY, source_register, 0, destination_register, 0, 0, 0));
    }
    if (asm_equals_ignore_case(mnemonic, "LOAD") || asm_equals_ignore_case(mnemonic, "ALOAD")) {
        if (group_count != 1) {
            asm_error(a, "%s expects: %s var rd", mnemonic, mnemonic);
            return false;
        }
        uint8_t destination_register = 0;
        if (!asm_parse_register(receiver, &destination_register)) {
            asm_error(a, "%s receiver must be a register", mnemonic);
            return false;
        }
        struct MemoryAddressPlan plan;
        if (!asm_emit_memory_address_prepare(a, group[0], ASM_SCRATCH_NONE, destination_register, &plan)) {
            return false;
        }
        uint64_t op = asm_equals_ignore_case(mnemonic, "LOAD") ? LOAD : ALOAD;
        uint64_t word = asm_mk_base(op, plan.address_register, 0, destination_register, 0, 0, 0);
        if (!asm_emit_instruction(a, word)) {
            return false;
        }
        return asm_emit_memory_address_finish(a, &plan);
    }
    if (asm_equals_ignore_case(mnemonic, "STR") || asm_equals_ignore_case(mnemonic, "STRA")) {
        if (group_count != 1) {
            asm_error(a, "%s expects: %s reg var", mnemonic, mnemonic);
            return false;
        }
        uint8_t source_register = 0;
        if (!asm_parse_register(group[0], &source_register)) {
            asm_error(a, "%s source must be a register", mnemonic);
            return false;
        }
        struct MemoryAddressPlan plan;
        if (!asm_emit_memory_address_prepare(a, receiver, source_register, ASM_SCRATCH_NONE, &plan)) {
            return false;
        }
        uint64_t op = asm_equals_ignore_case(mnemonic, "STR") ? STR : STRA;
        uint64_t word = asm_mk_base(op, source_register, 0, plan.address_register, 0, 0, 0);
        if (!asm_emit_instruction(a, word)) {
            return false;
        }
        return asm_emit_memory_address_finish(a, &plan);
    }
    if (asm_equals_ignore_case(mnemonic, "STRAI")) {
        if (group_count != 2) {
            asm_error(a, "STRAI expects: STRAI immlen, imm var");
            return false;
        }
        uint64_t immlen = 0;
        uint64_t immediate = 0;
        if (!asm_parse_number(group[0], &immlen) || immlen > 5) {
            asm_error(a, "STRAI immlen must be 0..5");
            return false;
        }
        if (!asm_parse_number(group[1], &immediate)) {
            asm_error(a, "STRAI immediate is invalid");
            return false;
        }
        uint64_t width = 1ULL << immlen;
        uint64_t maximum = width == 64 ? UINT64_MAX : ((1ULL << width) - 1ULL);
        if (immediate > maximum) {
            asm_error(a, "STRAI immediate does not fit in declared width");
            return false;
        }
        struct MemoryAddressPlan plan;
        if (!asm_emit_memory_address_prepare(a, receiver, ASM_SCRATCH_NONE, ASM_SCRATCH_NONE, &plan)) {
            return false;
        }
        uint64_t word = asm_mk_base(STRAI, 0, 0, plan.address_register, immlen, 0, immediate);
        if (!asm_emit_instruction(a, word)) {
            return false;
        }
        return asm_emit_memory_address_finish(a, &plan);
    }
    if (asm_equals_ignore_case(mnemonic, "ASTR")) {
        if (group_count != 1) {
            asm_error(a, "ASTR expects: ASTR s1 rd");
            return false;
        }
        uint8_t source_register = 0;
        uint8_t address_register = 0;
        if (!asm_parse_register(group[0], &source_register) || !asm_parse_register(receiver, &address_register)) {
            asm_error(a, "ASTR operands must be registers");
            return false;
        }
        return asm_emit_instruction(a, asm_mk_base(ASTR, source_register, 0, address_register, 0, 0, 0));
    }
    if (asm_equals_ignore_case(mnemonic, "SADD")
        || asm_equals_ignore_case(mnemonic, "SSUB")
        || asm_equals_ignore_case(mnemonic, "NANDT")
        || asm_equals_ignore_case(mnemonic, "LGR")) {
        if (group_count != 2) {
            asm_error(a, "%s expects two source operands and a receiver", mnemonic);
            return false;
        }
        uint64_t op = SADD_S;
        if (asm_equals_ignore_case(mnemonic, "SSUB")) {
            op = SSUB_S;
        } else if (asm_equals_ignore_case(mnemonic, "NANDT")) {
            op = NANDT_S;
        } else if (asm_equals_ignore_case(mnemonic, "LGR")) {
            op = LGR_S;
        }
        return asm_emit_alu_instruction(a, op, group[0], group[1], receiver, false);
    }
    if (asm_equals_ignore_case(mnemonic, "LSFT") || asm_equals_ignore_case(mnemonic, "LRSFT")) {
        if (group_count != 2) {
            asm_error(a, "%s expects: %s condition, object receiver", mnemonic, mnemonic);
            return false;
        }
        uint64_t op = asm_equals_ignore_case(mnemonic, "LSFT") ? LSFT_S : LRSFT_S;
        return asm_emit_alu_instruction(a, op, group[0], group[1], receiver, true);
    }
    if (asm_equals_ignore_case(mnemonic, "JMP")) {
        if (group_count != 0) {
            asm_error(a, "JMP expects only a target");
            return false;
        }
        return asm_emit_jump_instruction(a, JMP, NULL, receiver);
    }
    if (asm_equals_ignore_case(mnemonic, "JZ") || asm_equals_ignore_case(mnemonic, "JNZ")) {
        if (group_count != 1) {
            asm_error(a, "%s expects: %s condition target", mnemonic, mnemonic);
            return false;
        }
        uint64_t op = asm_equals_ignore_case(mnemonic, "JZ") ? JZ : JNZ;
        return asm_emit_jump_instruction(a, op, group[0], receiver);
    }
    if (asm_equals_ignore_case(mnemonic, "TRAP")) {
        return asm_emit_trap_instruction(a, group, group_count, receiver);
    }
    asm_error(a, "unknown instruction '%s'", mnemonic);
    return false;
}

bool asm_assemble_line(struct Assembler *a, char *line_text) {
    char *line = asm_trim(line_text);
    if (*line == '\0') {
        return true;
    }
    if (strcmp(line, "@[export]") == 0) {
        if (a->pending_export) {
            asm_error(a, "@[export] must be immediately followed by a label");
            return false;
        }
        a->pending_export = true;
        a->pending_export_line = a->line_number;
        return true;
    }
    for (;;) {
        char *colon = strchr(line, ':');
        if (colon == NULL) {
            break;
        }
        *colon = '\0';
        char *label_name = asm_trim(line);
        if (!asm_is_identifier(label_name)) {
            *colon = ':';
            break;
        }
        if (a->pending_export && a->line_number != a->pending_export_line + 1) {
            asm_error(a, "@[export] must be immediately followed by a label");
            return false;
        }
        if (!asm_define_label(a, label_name, a->location)) {
            return false;
        }
        if (a->pending_export) {
            struct LabelSymbol *label = asm_find_label(a, label_name);
            if (label != NULL) {
                label->exported = true;
            }
            a->pending_export = false;
        }
        line = asm_trim(colon + 1);
        if (*line == '\0') {
            return true;
        }
    }
    if (a->pending_export) {
        asm_error(a, "@[export] must be immediately followed by a label");
        return false;
    }
    if (*line == '@') {
        return asm_process_directive(a, line);
    }
    return asm_process_instruction(a, line);
}

bool asm_patch_fixups(struct Assembler *a) {
    for (size_t index = 0; index < a->fixup_count; index++) {
        struct JumpFixup *fixup = &a->fixups[index];
        struct LabelSymbol *label = asm_find_label(a, fixup->label);
        if (label == NULL) {
            asm_error(a, "unresolved label '%s'", fixup->label);
            return false;
        }
        if (fixup->kind == ASM_FIXUP_DATA) {
            int64_t signed_value = (int64_t)label->address + fixup->addend;
            uint64_t value = (uint64_t)signed_value;
            if (fixup->width < 8) {
                uint64_t maximum = (1ULL << (fixup->width * 8)) - 1ULL;
                if (signed_value < 0 || value > maximum) {
                    asm_error(a, "label address '%s' does not fit in %u bytes", fixup->label, fixup->width);
                    return false;
                }
            }
            uint8_t encoded[8];
            asm_write_le64(encoded, value);
            memcpy(fixup->segment->bytes + fixup->byte_offset, encoded, fixup->width);
            continue;
        }
        if (fixup->kind == ASM_FIXUP_DATA_LOW || fixup->kind == ASM_FIXUP_DATA_HIGH) {
            uint64_t address = label->address + (uint64_t)fixup->addend;
            uint64_t value = fixup->kind == ASM_FIXUP_DATA_HIGH
                ? (address >> 32)
                : (address & 0xFFFFFFFFULL);
            uint8_t encoded[8];
            asm_write_le64(encoded, value);
            memcpy(fixup->segment->bytes + fixup->byte_offset, encoded, fixup->width);
            continue;
        }
        uint64_t next_address = fixup->instruction_address + 8;
        bool backward = label->address < next_address;
        uint64_t magnitude = backward ? (next_address - label->address) : (label->address - next_address);
        if (magnitude > ASM_MAX_IMMEDIATE) {
            asm_error(a, "jump to '%s' exceeds 32-bit immediate capacity", fixup->label);
            return false;
        }
        int immlen = asm_imm_len(magnitude);
        if (immlen < 0) {
            asm_error(a, "invalid jump distance width");
            return false;
        }
        uint64_t tag = backward ? IMM_TAG_JUMP_BACKWARD : 0;
        uint64_t word = fixup->base_word
            | ((uint64_t)immlen << IDX_6)
            | ((uint64_t)tag << 32)
            | (magnitude & ASM_MAX_IMMEDIATE);
        asm_write_le64(fixup->segment->bytes + fixup->byte_offset, word);
    }
    return true;
}

uint64_t asm_default_entry(struct Assembler *a) {
    for (struct Segment *segment = a->segments_head; segment != NULL; segment = segment->next) {
        if ((segment->flags & IMAGE_FLAG_EXECUTE) != 0 && segment->size > 0) {
            return segment->start_address;
        }
    }
    return 0;
}

bool asm_write_image(struct Assembler *a, const char *output_path, const char *entry_label) {
    uint64_t entry_address = asm_default_entry(a);
    if (entry_label != NULL && entry_label[0] != '\0') {
        uint64_t numeric = 0;
        if (asm_parse_number(entry_label, &numeric)) {
            entry_address = numeric;
        } else {
            struct LabelSymbol *label = asm_find_label(a, entry_label);
            if (label == NULL) {
                asm_error(a, "entry label '%s' is not defined", entry_label);
                return false;
            }
            entry_address = label->address;
        }
    }

    size_t segment_count = 0;
    for (struct Segment *segment = a->segments_head; segment != NULL; segment = segment->next) {
        segment_count++;
    }
    uint64_t payload_offset = IMAGE_HEADER_SIZE + (uint64_t)segment_count * IMAGE_SEGMENT_ENTRY_SIZE;
    size_t table_size = IMAGE_HEADER_SIZE + segment_count * IMAGE_SEGMENT_ENTRY_SIZE;
    uint8_t *table = calloc(1, table_size);
    if (table == NULL) {
        asm_error(a, "out of memory");
        return false;
    }
    memcpy(table + IMAGE_HEADER_OFFSET_MAGIC, IMAGE_MAGIC_TEXT, 8);
    asm_write_le32(table + IMAGE_HEADER_OFFSET_VERSION, IMAGE_VERSION);
    asm_write_le32(table + IMAGE_HEADER_OFFSET_SEGMENT_COUNT, (uint32_t)segment_count);
    asm_write_le64(table + IMAGE_HEADER_OFFSET_ENTRY_ADDRESS, entry_address);

    size_t index = 0;
    for (struct Segment *segment = a->segments_head; segment != NULL; segment = segment->next, index++) {
        uint8_t *entry = table + IMAGE_HEADER_SIZE + index * IMAGE_SEGMENT_ENTRY_SIZE;
        bool occupies_file = (segment->flags & IMAGE_FLAG_OCCUPIES_FILE) != 0;
        asm_write_le64(entry + IMAGE_SEGMENT_OFFSET_START_ADDRESS, segment->start_address);
        asm_write_le64(entry + IMAGE_SEGMENT_OFFSET_LENGTH, segment->size);
        asm_write_le64(entry + IMAGE_SEGMENT_OFFSET_FILE_OFFSET, occupies_file ? payload_offset : 0);
        asm_write_le32(entry + IMAGE_SEGMENT_OFFSET_FLAGS, segment->flags);
        if (occupies_file) {
            uint64_t padded_size = (segment->size + 7ULL) & ~7ULL;
            payload_offset += padded_size;
        }
    }

    FILE *file = fopen(output_path, "wb");
    if (file == NULL) {
        free(table);
        asm_error(a, "cannot open output file '%s'", output_path);
        return false;
    }
    bool success = fwrite(table, 1, table_size, file) == table_size;
    for (struct Segment *segment = a->segments_head; segment != NULL && success; segment = segment->next) {
        if ((segment->flags & IMAGE_FLAG_OCCUPIES_FILE) != 0 && segment->size > 0) {
            success = fwrite(segment->bytes, 1, (size_t)segment->size, file) == (size_t)segment->size;
            if (success) {
                uint64_t padded_size = (segment->size + 7ULL) & ~7ULL;
                uint64_t padding = padded_size - segment->size;
                uint8_t zeros[8] = { 0 };
                if (padding > 0) {
                    success = fwrite(zeros, 1, (size_t)padding, file) == (size_t)padding;
                }
            }
        }
    }
    if (fclose(file) != 0) {
        success = false;
    }
    free(table);
    if (!success) {
        asm_error(a, "failed to write output image");
        return false;
    }
    return true;
}

void asm_free(struct Assembler *a) {
    free(a->variables);
    free(a->labels);
    free(a->fixups);
    for (size_t index = 0; index < a->weak_import_count; index++) {
        free(a->weak_imports[index]);
    }
    free(a->weak_imports);
    struct Segment *segment = a->segments_head;
    while (segment != NULL) {
        struct Segment *next = segment->next;
        free(segment->bytes);
        free(segment);
        segment = next;
    }
}

bool assembler_assemble_file(
    const char *source_path,
    const char *output_path,
    const char *entry_label,
    char *error,
    size_t error_size
) {
    if (error != NULL && error_size > 0) {
        error[0] = '\0';
    }
    SourceList_t lines;
    if (!source_load_file(source_path, &lines, error, error_size)) {
        return false;
    }
    struct Assembler assembler;
    memset(&assembler, 0, sizeof(assembler));
    assembler.error = error;
    assembler.error_size = error_size;
    assembler.current_kind = SECTION_CODE;
    assembler.current_permission = IMAGE_FLAG_READ | IMAGE_FLAG_EXECUTE;
    assembler.current_initialized = true;

    bool success = true;
    for (size_t index = 0; index < lines.count; index++) {
        assembler.line_number = lines.lines[index].line_number;
        if (!asm_assemble_line(&assembler, lines.lines[index].text)) {
            success = false;
            break;
        }
        if (assembler.failed) {
            success = false;
            break;
        }
    }
    if (success && assembler.pending_export) {
        asm_error(&assembler, "@[export] must be immediately followed by a label");
        success = false;
    }
    if (success) {
        success = asm_patch_fixups(&assembler);
    }
    if (success) {
        success = asm_write_image(&assembler, output_path, entry_label);
    }
    asm_free(&assembler);
    source_list_free(&lines);
    return success;
}
