#include "./assembler_internal.h"
#include "./assembler.h"
#include "./source.h"
#include "../Image/object_format.h"

struct ObjectSymbolEntry {
    char name[ASM_NAME_MAX];
    uint32_t section_index;
    uint32_t flags;
    uint64_t offset;
};

struct ObjectRelocationEntry {
    uint32_t section_index;
    uint32_t type;
    uint64_t offset;
    uint32_t symbol_index;
    uint32_t width;
    uint64_t base_word;
    int64_t addend;
};

static size_t segment_count(struct Assembler *a) {
    size_t count = 0;
    for (struct Segment *segment = a->segments_head; segment != NULL; segment = segment->next) {
        count++;
    }
    return count;
}

static struct Segment *segment_at(struct Assembler *a, size_t index) {
    struct Segment *segment = a->segments_head;
    while (segment != NULL && index > 0) {
        segment = segment->next;
        index--;
    }
    return segment;
}

static bool segment_index_of(struct Assembler *a, struct Segment *target, uint32_t *index_out) {
    struct Segment *segment = a->segments_head;
    for (uint32_t index = 0; segment != NULL; segment = segment->next, index++) {
        if (segment == target) {
            *index_out = index;
            return true;
        }
    }
    return false;
}

static bool add_undefined_symbol(
    struct Assembler *a,
    struct ObjectSymbolEntry *symbols,
    size_t *symbol_count,
    const char *name,
    uint32_t *index_out
) {
    for (size_t index = a->label_count; index < *symbol_count; index++) {
        if (symbols[index].section_index == OBJECT_SYMBOL_UNDEFINED_SECTION
            && strcmp(symbols[index].name, name) == 0) {
            *index_out = (uint32_t)index;
            return true;
        }
    }
    struct ObjectSymbolEntry *entry = &symbols[*symbol_count];
    memset(entry, 0, sizeof(*entry));
    snprintf(entry->name, sizeof(entry->name), "%s", name);
    entry->section_index = OBJECT_SYMBOL_UNDEFINED_SECTION;
    *index_out = (uint32_t)(*symbol_count);
    (*symbol_count)++;
    return true;
}

bool asm_write_object(struct Assembler *a, const char *output_path) {
    size_t section_count = segment_count(a);
    size_t symbol_capacity = a->label_count + a->fixup_count + 8;
    struct ObjectSymbolEntry *symbols = calloc(symbol_capacity == 0 ? 1 : symbol_capacity, sizeof(struct ObjectSymbolEntry));
    struct ObjectRelocationEntry *relocations = calloc(a->fixup_count == 0 ? 1 : a->fixup_count, sizeof(struct ObjectRelocationEntry));
    if (symbols == NULL || relocations == NULL) {
        free(symbols);
        free(relocations);
        asm_error(a, "out of memory writing object");
        return false;
    }
    size_t symbol_count = 0;
    for (size_t index = 0; index < a->label_count; index++) {
        struct LabelSymbol *label = &a->labels[index];
        if (label->segment == NULL) {
            asm_error(a, "label '%s' is not in any section", label->name);
            free(symbols);
            free(relocations);
            return false;
        }
        uint32_t section_index = 0;
        if (!segment_index_of(a, label->segment, &section_index)) {
            asm_error(a, "label '%s' references unknown section", label->name);
            free(symbols);
            free(relocations);
            return false;
        }
        struct ObjectSymbolEntry *entry = &symbols[symbol_count++];
        memset(entry, 0, sizeof(*entry));
        snprintf(entry->name, sizeof(entry->name), "%s", label->name);
        entry->section_index = section_index;
        entry->flags = label->exported ? OBJECT_SYMBOL_FLAG_EXPORTED : 0U;
        entry->offset = label->offset;
    }
    size_t relocation_count = 0;
    for (size_t index = 0; index < a->fixup_count; index++) {
        struct JumpFixup *fixup = &a->fixups[index];
        uint32_t section_index = 0;
        if (!segment_index_of(a, fixup->segment, &section_index)) {
            asm_error(a, "fixup references unknown section");
            free(symbols);
            free(relocations);
            return false;
        }
        uint32_t symbol_index = 0;
        bool found = false;
        for (size_t label_index = 0; label_index < a->label_count; label_index++) {
            if (strcmp(a->labels[label_index].name, fixup->label) == 0) {
                symbol_index = (uint32_t)label_index;
                found = true;
                break;
            }
        }
        if (!found) {
            if (!add_undefined_symbol(a, symbols, &symbol_count, fixup->label, &symbol_index)) {
                free(symbols);
                free(relocations);
                asm_error(a, "out of memory writing object");
                return false;
            }
        }
        struct ObjectRelocationEntry *entry = &relocations[relocation_count++];
        memset(entry, 0, sizeof(*entry));
        entry->section_index = section_index;
        if (fixup->kind == ASM_FIXUP_JUMP) {
            entry->type = OBJECT_RELOC_JUMP;
        } else if (fixup->kind == ASM_FIXUP_DATA_LOW) {
            entry->type = OBJECT_RELOC_ABS_LOW;
        } else if (fixup->kind == ASM_FIXUP_DATA_HIGH) {
            entry->type = OBJECT_RELOC_ABS_HIGH;
        } else {
            entry->type = OBJECT_RELOC_ABS;
        }
        entry->offset = fixup->byte_offset;
        entry->symbol_index = symbol_index;
        entry->width = fixup->width == 0 ? 8U : fixup->width;
        entry->base_word = fixup->base_word;
        entry->addend = fixup->addend;
    }
    for (size_t index = 0; index < symbol_count; index++) {
        if (symbols[index].section_index != OBJECT_SYMBOL_UNDEFINED_SECTION) {
            continue;
        }
        for (size_t weak_index = 0; weak_index < a->weak_import_count; weak_index++) {
            if (strcmp(symbols[index].name, a->weak_imports[weak_index]) == 0) {
                symbols[index].flags |= OBJECT_SYMBOL_FLAG_WEAK;
                break;
            }
        }
    }

    uint64_t table_size = (uint64_t)OBJECT_HEADER_SIZE
        + (uint64_t)section_count * OBJECT_SECTION_ENTRY_SIZE
        + (uint64_t)symbol_count * OBJECT_SYMBOL_ENTRY_SIZE
        + (uint64_t)relocation_count * OBJECT_RELOCATION_ENTRY_SIZE;
    uint64_t payload_start = (table_size + 7ULL) & ~7ULL;
    uint64_t payload_offset = payload_start;
    uint64_t *data_offsets = calloc(section_count == 0 ? 1 : section_count, sizeof(uint64_t));
    if (data_offsets == NULL) {
        free(symbols);
        free(relocations);
        asm_error(a, "out of memory writing object");
        return false;
    }
    for (size_t index = 0; index < section_count; index++) {
        struct Segment *segment = segment_at(a, index);
        if ((segment->flags & IMAGE_FLAG_BSS) == 0 && segment->size > 0) {
            data_offsets[index] = payload_offset;
            payload_offset += segment->size;
            payload_offset = (payload_offset + 7ULL) & ~7ULL;
        }
    }
    uint8_t *header = calloc(1, (size_t)table_size);
    if (header == NULL) {
        free(data_offsets);
        free(symbols);
        free(relocations);
        asm_error(a, "out of memory writing object");
        return false;
    }
    memcpy(header + OBJECT_HEADER_OFFSET_MAGIC, OBJECT_MAGIC_TEXT, 8);
    asm_write_le32(header + OBJECT_HEADER_OFFSET_VERSION, OBJECT_VERSION);
    asm_write_le32(header + OBJECT_HEADER_OFFSET_SECTION_COUNT, (uint32_t)section_count);
    asm_write_le32(header + OBJECT_HEADER_OFFSET_SYMBOL_COUNT, (uint32_t)symbol_count);
    asm_write_le32(header + OBJECT_HEADER_OFFSET_RELOCATION_COUNT, (uint32_t)relocation_count);
    uint8_t *cursor = header + OBJECT_HEADER_SIZE;
    for (size_t index = 0; index < section_count; index++, cursor += OBJECT_SECTION_ENTRY_SIZE) {
        struct Segment *segment = segment_at(a, index);
        char name[OBJECT_SECTION_NAME_MAX];
        memset(name, 0, sizeof(name));
        snprintf(name, sizeof(name), "%s", segment->name);
        memcpy(cursor + OBJECT_SECTION_OFFSET_NAME, name, OBJECT_SECTION_NAME_MAX);
        asm_write_le32(cursor + OBJECT_SECTION_OFFSET_FLAGS, segment->flags);
        asm_write_le32(cursor + OBJECT_SECTION_OFFSET_ALIGNMENT, segment->alignment == 0 ? 8U : segment->alignment);
        asm_write_le64(cursor + OBJECT_SECTION_OFFSET_SIZE, segment->size);
        asm_write_le64(cursor + OBJECT_SECTION_OFFSET_DATA_OFFSET, data_offsets[index]);
    }
    for (size_t index = 0; index < symbol_count; index++, cursor += OBJECT_SYMBOL_ENTRY_SIZE) {
        memset(cursor, 0, OBJECT_SYMBOL_ENTRY_SIZE);
        memset(cursor + OBJECT_SYMBOL_OFFSET_NAME, 0, OBJECT_SYMBOL_NAME_MAX);
        size_t name_length = strlen(symbols[index].name);
        if (name_length >= OBJECT_SYMBOL_NAME_MAX) {
            name_length = OBJECT_SYMBOL_NAME_MAX - 1;
        }
        memcpy(cursor + OBJECT_SYMBOL_OFFSET_NAME, symbols[index].name, name_length);
        asm_write_le32(cursor + OBJECT_SYMBOL_OFFSET_SECTION_INDEX, symbols[index].section_index);
        asm_write_le32(cursor + OBJECT_SYMBOL_OFFSET_FLAGS, symbols[index].flags);
        asm_write_le64(cursor + OBJECT_SYMBOL_OFFSET_VALUE, symbols[index].offset);
    }
    for (size_t index = 0; index < relocation_count; index++, cursor += OBJECT_RELOCATION_ENTRY_SIZE) {
        asm_write_le32(cursor + OBJECT_RELOCATION_OFFSET_SECTION_INDEX, relocations[index].section_index);
        asm_write_le32(cursor + OBJECT_RELOCATION_OFFSET_TYPE, relocations[index].type);
        asm_write_le64(cursor + OBJECT_RELOCATION_OFFSET_OFFSET, relocations[index].offset);
        asm_write_le32(cursor + OBJECT_RELOCATION_OFFSET_SYMBOL_INDEX, relocations[index].symbol_index);
        asm_write_le32(cursor + OBJECT_RELOCATION_OFFSET_WIDTH, relocations[index].width);
        asm_write_le64(cursor + OBJECT_RELOCATION_OFFSET_BASE_WORD, relocations[index].base_word);
        asm_write_le64(cursor + OBJECT_RELOCATION_OFFSET_ADDEND, (uint64_t)relocations[index].addend);
    }

    FILE *file = fopen(output_path, "wb");
    if (file == NULL) {
        free(header);
        free(data_offsets);
        free(symbols);
        free(relocations);
        asm_error(a, "cannot open object output file '%s'", output_path);
        return false;
    }
    bool success = fwrite(header, 1, (size_t)table_size, file) == (size_t)table_size;
    uint8_t zeros[8] = { 0 };
    if (success && table_size < payload_start) {
        uint64_t padding = payload_start - table_size;
        while (padding > 0 && success) {
            size_t chunk = padding > sizeof(zeros) ? sizeof(zeros) : (size_t)padding;
            success = fwrite(zeros, 1, chunk, file) == chunk;
            padding -= chunk;
        }
    }
    for (size_t index = 0; index < section_count && success; index++) {
        struct Segment *segment = segment_at(a, index);
        if ((segment->flags & IMAGE_FLAG_BSS) != 0 || segment->size == 0) {
            continue;
        }
        uint64_t expected_offset = data_offsets[index];
        long current = ftell(file);
        if (current < 0 || (uint64_t)current < expected_offset) {
            uint64_t padding = current < 0 ? 0 : expected_offset - (uint64_t)current;
            while (padding > 0 && success) {
                size_t chunk = padding > sizeof(zeros) ? sizeof(zeros) : (size_t)padding;
                success = fwrite(zeros, 1, chunk, file) == chunk;
                padding -= chunk;
            }
        }
        if (success) {
            success = fwrite(segment->bytes, 1, (size_t)segment->size, file) == (size_t)segment->size;
        }
    }
    if (fclose(file) != 0) {
        success = false;
    }
    free(header);
    free(data_offsets);
    free(symbols);
    free(relocations);
    if (!success) {
        asm_error(a, "failed to write object output");
        return false;
    }
    return true;
}

bool assembler_assemble_object_file(
    const char *source_path,
    const char *output_path,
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
    assembler.relocatable = true;
    snprintf(assembler.current_section_name, sizeof(assembler.current_section_name), "%s", ".text");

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
        success = asm_write_object(&assembler, output_path);
    }
    asm_free(&assembler);
    source_list_free(&lines);
    return success;
}
