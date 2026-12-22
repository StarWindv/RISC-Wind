#include "./linker.h"
#include "./linker_archive.h"
#include "./linker_script.h"
#include "../CPU/inst.h"
#include "../Image/image_format.h"
#include "../Image/object_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <inttypes.h>

struct InputSection {
    char name[OBJECT_SECTION_NAME_MAX + 1];
    uint32_t flags;
    uint32_t alignment;
    uint64_t size;
    uint64_t data_offset;
    uint8_t *data;
    bool placed;
    uint32_t output_index;
    uint64_t output_offset;
    uint64_t placed_address;
};

struct InputSymbol {
    char name[OBJECT_SYMBOL_NAME_MAX + 1];
    uint32_t section_index;
    uint32_t flags;
    uint64_t value;
    uint64_t placed_address;
};

struct InputRelocation {
    uint32_t section_index;
    uint32_t type;
    uint64_t offset;
    uint32_t symbol_index;
    uint32_t width;
    uint64_t base_word;
    int64_t addend;
};

struct InputObject {
    char *path;
    uint32_t section_count;
    uint32_t symbol_count;
    uint32_t relocation_count;
    struct InputSection *sections;
    struct InputSymbol *symbols;
    struct InputRelocation *relocations;
};

struct OutputSection {
    struct LinkerOutputSection *definition;
    uint64_t address;
    uint64_t size;
    uint32_t flags;
    uint8_t *data;
};

struct ExportEntry {
    char name[OBJECT_SYMBOL_NAME_MAX + 1];
    uint64_t address;
};

struct Linker {
    char *error;
    size_t error_size;
    struct InputObject *objects;
    size_t object_count;
    size_t object_capacity;
    struct OutputSection *outputs;
    size_t output_count;
    struct ExportEntry *exports;
    size_t export_count;
    size_t export_capacity;
    uint64_t entry_address;
};

static void link_error(struct Linker *linker, const char *format, ...) {
    if (linker->error == NULL || linker->error_size == 0 || linker->error[0] != '\0') {
        return;
    }
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(linker->error, linker->error_size, format, arguments);
    va_end(arguments);
}

static uint32_t read_le32(const uint8_t *source) {
    return (uint32_t)source[0]
        | ((uint32_t)source[1] << 8)
        | ((uint32_t)source[2] << 16)
        | ((uint32_t)source[3] << 24);
}

static uint64_t read_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

static void write_le32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8);
    destination[2] = (uint8_t)(value >> 16);
    destination[3] = (uint8_t)(value >> 24);
}

static void write_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
    }
}

static uint64_t align_up(uint64_t value, uint64_t alignment) {
    if (alignment <= 1) {
        return value;
    }
    return (value + alignment - 1ULL) & ~(alignment - 1ULL);
}

static int imm_len(uint64_t value) {
    uint64_t width = 1;
    while (width < 32 && value >= (1ULL << width)) {
        width <<= 1;
    }
    int exponent = 0;
    while ((1ULL << exponent) < width) {
        exponent++;
    }
    return exponent;
}

static uint8_t *read_whole_file(const char *path, size_t *size_out) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    long length = ftell(file);
    if (length < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    uint8_t *buffer = malloc((size_t)length + 1);
    if (buffer == NULL) {
        fclose(file);
        return NULL;
    }
    size_t received = fread(buffer, 1, (size_t)length, file);
    fclose(file);
    if (received != (size_t)length) {
        free(buffer);
        return NULL;
    }
    *size_out = (size_t)length;
    return buffer;
}

static void copy_fixed_string(char *destination, size_t capacity, const uint8_t *source, size_t source_size) {
    size_t length = 0;
    while (length + 1 < capacity && length < source_size && source[length] != '\0') {
        destination[length] = (char)source[length];
        length++;
    }
    destination[length] = '\0';
}

static bool load_object_memory(
    struct Linker *linker,
    const char *path,
    const uint8_t *file,
    size_t file_size,
    struct InputObject *object
) {
    memset(object, 0, sizeof(*object));
    if (file == NULL || file_size < OBJECT_HEADER_SIZE) {
        link_error(linker, "cannot read object file '%s'", path);
        return false;
    }
    if (memcmp(file + OBJECT_HEADER_OFFSET_MAGIC, OBJECT_MAGIC_TEXT, 8) != 0
        || read_le32(file + OBJECT_HEADER_OFFSET_VERSION) != OBJECT_VERSION) {
        link_error(linker, "invalid object header in '%s'", path);
        return false;
    }
    object->path = malloc(strlen(path) + 1);
    if (object->path == NULL) {
        link_error(linker, "out of memory");
        return false;
    }
    strcpy(object->path, path);
    object->section_count = read_le32(file + OBJECT_HEADER_OFFSET_SECTION_COUNT);
    object->symbol_count = read_le32(file + OBJECT_HEADER_OFFSET_SYMBOL_COUNT);
    object->relocation_count = read_le32(file + OBJECT_HEADER_OFFSET_RELOCATION_COUNT);
    uint64_t table_size = (uint64_t)OBJECT_HEADER_SIZE
        + (uint64_t)object->section_count * OBJECT_SECTION_ENTRY_SIZE
        + (uint64_t)object->symbol_count * OBJECT_SYMBOL_ENTRY_SIZE
        + (uint64_t)object->relocation_count * OBJECT_RELOCATION_ENTRY_SIZE;
    if (table_size > file_size) {
        link_error(linker, "truncated object file '%s'", path);
        return false;
    }
    object->sections = calloc(object->section_count == 0 ? 1 : object->section_count, sizeof(struct InputSection));
    object->symbols = calloc(object->symbol_count == 0 ? 1 : object->symbol_count, sizeof(struct InputSymbol));
    object->relocations = calloc(object->relocation_count == 0 ? 1 : object->relocation_count, sizeof(struct InputRelocation));
    if (object->sections == NULL || object->symbols == NULL || object->relocations == NULL) {
        link_error(linker, "out of memory");
        return false;
    }
    const uint8_t *cursor = file + OBJECT_HEADER_SIZE;
    for (uint32_t index = 0; index < object->section_count; index++, cursor += OBJECT_SECTION_ENTRY_SIZE) {
        struct InputSection *section = &object->sections[index];
        copy_fixed_string(section->name, sizeof(section->name), cursor + OBJECT_SECTION_OFFSET_NAME, OBJECT_SECTION_NAME_MAX);
        section->flags = read_le32(cursor + OBJECT_SECTION_OFFSET_FLAGS);
        section->alignment = read_le32(cursor + OBJECT_SECTION_OFFSET_ALIGNMENT);
        if (section->alignment == 0) {
            section->alignment = 8;
        }
        section->size = read_le64(cursor + OBJECT_SECTION_OFFSET_SIZE);
        section->data_offset = read_le64(cursor + OBJECT_SECTION_OFFSET_DATA_OFFSET);
        if (section->size > (uint64_t)SIZE_MAX) {
            link_error(linker, "section size overflow in '%s'", path);
            return false;
        }
        if ((section->flags & IMAGE_FLAG_BSS) == 0 && section->size > 0) {
            if (section->data_offset > file_size || section->size > file_size - section->data_offset) {
                link_error(linker, "section data out of bounds in '%s'", path);
                return false;
            }
        }
        section->data = calloc(1, section->size == 0 ? 1 : (size_t)section->size);
        if (section->data == NULL) {
            link_error(linker, "out of memory");
            return false;
        }
        if ((section->flags & IMAGE_FLAG_BSS) == 0 && section->size > 0) {
            memcpy(section->data, file + section->data_offset, (size_t)section->size);
        }
    }
    for (uint32_t index = 0; index < object->symbol_count; index++, cursor += OBJECT_SYMBOL_ENTRY_SIZE) {
        struct InputSymbol *symbol = &object->symbols[index];
        copy_fixed_string(symbol->name, sizeof(symbol->name), cursor + OBJECT_SYMBOL_OFFSET_NAME, OBJECT_SYMBOL_NAME_MAX);
        symbol->section_index = read_le32(cursor + OBJECT_SYMBOL_OFFSET_SECTION_INDEX);
        symbol->flags = read_le32(cursor + OBJECT_SYMBOL_OFFSET_FLAGS);
        symbol->value = read_le64(cursor + OBJECT_SYMBOL_OFFSET_VALUE);
        if (symbol->section_index == OBJECT_SYMBOL_UNDEFINED_SECTION) {
            continue;
        }
        if (symbol->section_index >= object->section_count
            || symbol->value > object->sections[symbol->section_index].size) {
            link_error(linker, "invalid symbol section/value in '%s'", path);
            return false;
        }
    }
    for (uint32_t index = 0; index < object->relocation_count; index++, cursor += OBJECT_RELOCATION_ENTRY_SIZE) {
        struct InputRelocation *reloc = &object->relocations[index];
        reloc->section_index = read_le32(cursor + OBJECT_RELOCATION_OFFSET_SECTION_INDEX);
        reloc->type = read_le32(cursor + OBJECT_RELOCATION_OFFSET_TYPE);
        reloc->offset = read_le64(cursor + OBJECT_RELOCATION_OFFSET_OFFSET);
        reloc->symbol_index = read_le32(cursor + OBJECT_RELOCATION_OFFSET_SYMBOL_INDEX);
        reloc->width = read_le32(cursor + OBJECT_RELOCATION_OFFSET_WIDTH);
        reloc->base_word = read_le64(cursor + OBJECT_RELOCATION_OFFSET_BASE_WORD);
        reloc->addend = (int64_t)read_le64(cursor + OBJECT_RELOCATION_OFFSET_ADDEND);
        if (reloc->section_index >= object->section_count
            || reloc->symbol_index >= object->symbol_count) {
            link_error(linker, "invalid relocation reference in '%s'", path);
            return false;
        }
        struct InputSection *section = &object->sections[reloc->section_index];
        uint64_t patch_size = reloc->type == OBJECT_RELOC_JUMP ? 8ULL : (uint64_t)reloc->width;
        bool valid_type = reloc->type == OBJECT_RELOC_ABS
            || reloc->type == OBJECT_RELOC_JUMP
            || reloc->type == OBJECT_RELOC_ABS_LOW
            || reloc->type == OBJECT_RELOC_ABS_HIGH;
        bool valid_width = reloc->width != 0 && reloc->width <= 8
            && ((reloc->type != OBJECT_RELOC_ABS_LOW && reloc->type != OBJECT_RELOC_ABS_HIGH)
                || reloc->width == 4);
        if (!valid_type || !valid_width
            || reloc->offset > section->size || patch_size > section->size - reloc->offset) {
            link_error(linker, "invalid relocation in '%s'", path);
            return false;
        }
    }
    return true;
}

static void free_object(struct InputObject *object) {
    if (object == NULL) {
        return;
    }
    for (uint32_t index = 0; index < object->section_count; index++) {
        free(object->sections[index].data);
    }
    free(object->sections);
    free(object->symbols);
    free(object->relocations);
    free(object->path);
}

static bool add_export(struct Linker *linker, const char *name, uint64_t address) {
    for (size_t index = 0; index < linker->export_count; index++) {
        if (strcmp(linker->exports[index].name, name) == 0) {
            link_error(linker, "duplicate exported symbol '%s'", name);
            return false;
        }
    }
    if (linker->export_count == linker->export_capacity) {
        size_t capacity = linker->export_capacity == 0 ? 32 : linker->export_capacity * 2;
        struct ExportEntry *entries = realloc(linker->exports, capacity * sizeof(struct ExportEntry));
        if (entries == NULL) {
            link_error(linker, "out of memory");
            return false;
        }
        linker->exports = entries;
        linker->export_capacity = capacity;
    }
    struct ExportEntry *entry = &linker->exports[linker->export_count++];
    memset(entry, 0, sizeof(*entry));
    snprintf(entry->name, sizeof(entry->name), "%s", name);
    entry->address = address;
    return true;
}

static struct ExportEntry *find_export(struct Linker *linker, const char *name) {
    for (size_t index = 0; index < linker->export_count; index++) {
        if (strcmp(linker->exports[index].name, name) == 0) {
            return &linker->exports[index];
        }
    }
    return NULL;
}

static bool ensure_object_capacity(struct Linker *linker) {
    if (linker->object_count < linker->object_capacity) {
        return true;
    }
    size_t capacity = linker->object_capacity == 0 ? 8 : linker->object_capacity * 2;
    struct InputObject *objects = realloc(linker->objects, capacity * sizeof(*objects));
    if (objects == NULL) {
        link_error(linker, "out of memory");
        return false;
    }
    linker->objects = objects;
    linker->object_capacity = capacity;
    return true;
}

struct ArchiveLinkContext {
    struct Linker *linker;
    const char *archive_path;
};

static bool symbol_defined_in_loaded_objects(struct Linker *linker, const char *name) {
    for (size_t object_index = 0; object_index < linker->object_count; object_index++) {
        struct InputObject *object = &linker->objects[object_index];
        for (uint32_t symbol_index = 0; symbol_index < object->symbol_count; symbol_index++) {
            struct InputSymbol *symbol = &object->symbols[symbol_index];
            if (symbol->section_index != OBJECT_SYMBOL_UNDEFINED_SECTION
                && (symbol->flags & OBJECT_SYMBOL_FLAG_EXPORTED) != 0
                && strcmp(symbol->name, name) == 0) {
                return true;
            }
        }
    }
    return false;
}

static bool symbol_referenced_in_loaded_objects(struct Linker *linker, const char *name) {
    for (size_t object_index = 0; object_index < linker->object_count; object_index++) {
        struct InputObject *object = &linker->objects[object_index];
        for (uint32_t symbol_index = 0; symbol_index < object->symbol_count; symbol_index++) {
            struct InputSymbol *symbol = &object->symbols[symbol_index];
            if (symbol->section_index == OBJECT_SYMBOL_UNDEFINED_SECTION
                && strcmp(symbol->name, name) == 0) {
                return true;
            }
        }
    }
    return false;
}

static bool archive_symbol_needed(void *context, const char *name) {
    struct ArchiveLinkContext *archive = context;
    if (symbol_defined_in_loaded_objects(archive->linker, name)) {
        return false;
    }
    return symbol_referenced_in_loaded_objects(archive->linker, name);
}

static bool archive_load_member(
    void *context,
    const char *member_name,
    const uint8_t *data,
    size_t size
) {
    struct ArchiveLinkContext *archive = context;
    struct Linker *linker = archive->linker;
    if (!ensure_object_capacity(linker)) {
        return false;
    }
    size_t path_length = strlen(archive->archive_path) + strlen(member_name) + 3;
    char *display_name = malloc(path_length);
    if (display_name == NULL) {
        link_error(linker, "out of memory");
        return false;
    }
    snprintf(display_name, path_length, "%s(%s)", archive->archive_path, member_name);
    bool ok = load_object_memory(
        linker, display_name, data, size, &linker->objects[linker->object_count]);
    free(display_name);
    if (!ok) {
        return false;
    }
    linker->object_count++;
    return true;
}

static bool lookup_output_section(
    void *context,
    const char *name,
    uint64_t *address,
    uint64_t *size
) {
    struct Linker *linker = context;
    for (size_t index = 0; index < linker->output_count; index++) {
        struct OutputSection *output = &linker->outputs[index];
        if (strcmp(output->definition->name, name) == 0) {
            *address = output->address;
            *size = output->size;
            return true;
        }
    }
    return false;
}

static bool add_script_symbols(struct Linker *linker, const struct LinkerScript *script) {
    for (struct LinkerSymbol *symbol = script->symbols_head;
         symbol != NULL;
         symbol = symbol->next) {
        uint64_t dot = 0;
        if (symbol->dot_anchor > 0 && symbol->dot_anchor <= linker->output_count) {
            struct OutputSection *previous = &linker->outputs[symbol->dot_anchor - 1];
            dot = previous->address + previous->size;
        }
        uint64_t value = 0;
        if (!linker_script_eval_expr(symbol->expr, lookup_output_section, linker, dot, &value)) {
            link_error(linker, "cannot evaluate linker script symbol '%s'", symbol->name);
            return false;
        }
        if (!add_export(linker, symbol->name, value)) {
            return false;
        }
    }
    return true;
}

static struct OutputSection *find_output_for_section(struct Linker *linker, struct InputSection *section) {
    if (!section->placed || section->output_index >= linker->output_count) {
        return NULL;
    }
    return &linker->outputs[section->output_index];
}

static bool layout_sections(struct Linker *linker, const struct LinkerScript *script) {
    size_t count = 0;
    for (struct LinkerOutputSection *section = script->sections_head; section != NULL; section = section->next) {
        count++;
    }
    linker->output_count = count;
    linker->outputs = calloc(count == 0 ? 1 : count, sizeof(struct OutputSection));
    if (linker->outputs == NULL) {
        link_error(linker, "out of memory");
        return false;
    }
    uint64_t next_auto_address = 0;
    size_t output_index = 0;
    for (struct LinkerOutputSection *definition = script->sections_head;
         definition != NULL;
         definition = definition->next, output_index++) {
        struct OutputSection *output = &linker->outputs[output_index];
        output->definition = definition;
        if (definition->auto_address) {
            output->address = align_up(next_auto_address, 8);
        } else {
            output->address = definition->address;
        }
        if ((output->address & 7ULL) != 0) {
            link_error(linker, "output section '%s' address is not 8-byte aligned", definition->name);
            return false;
        }
        uint64_t cursor = output->address;
        uint32_t permissions = 0;
        bool any = false;
        bool all_bss = true;
        for (struct LinkerPattern *pattern = definition->patterns_head; pattern != NULL; pattern = pattern->next) {
            for (size_t object_index = 0; object_index < linker->object_count; object_index++) {
                struct InputObject *object = &linker->objects[object_index];
                for (uint32_t section_index = 0; section_index < object->section_count; section_index++) {
                    struct InputSection *section = &object->sections[section_index];
                    if (section->placed || !linker_pattern_match(pattern->pattern, section->name)) {
                        continue;
                    }
                    uint64_t alignment = section->alignment < 8 ? 8 : section->alignment;
                    cursor = align_up(cursor, alignment);
                    section->placed = true;
                    section->output_index = (uint32_t)output_index;
                    section->output_offset = cursor - output->address;
                    section->placed_address = cursor;
                    cursor += section->size;
                    permissions |= section->flags & (IMAGE_FLAG_READ | IMAGE_FLAG_WRITE | IMAGE_FLAG_EXECUTE | IMAGE_FLAG_USER);
                    if ((section->flags & IMAGE_FLAG_BSS) == 0) {
                        all_bss = false;
                    }
                    any = true;
                }
            }
        }
        output->size = cursor - output->address;
        next_auto_address = output->address + output->size;
        output->flags = any
            ? (permissions | (all_bss ? IMAGE_FLAG_BSS : IMAGE_FLAG_OCCUPIES_FILE))
            : 0;
        if (output->size > 0) {
            output->data = calloc(1, (size_t)output->size);
            if (output->data == NULL) {
                link_error(linker, "out of memory");
                return false;
            }
        }
    }
    for (size_t object_index = 0; object_index < linker->object_count; object_index++) {
        struct InputObject *object = &linker->objects[object_index];
        for (uint32_t section_index = 0; section_index < object->section_count; section_index++) {
            struct InputSection *section = &object->sections[section_index];
            if (!section->placed) {
                link_error(linker, "input section '%s' from '%s' is not placed by linker script",
                    section->name, object->path);
                return false;
            }
            struct OutputSection *output = find_output_for_section(linker, section);
            if (output == NULL || section->output_offset > output->size
                || section->size > output->size - section->output_offset) {
                link_error(linker, "input section placement overflow");
                return false;
            }
            if (section->size > 0) {
                memcpy(output->data + section->output_offset, section->data, (size_t)section->size);
            }
        }
    }
    for (size_t left = 0; left < linker->output_count; left++) {
        if (linker->outputs[left].size == 0) {
            continue;
        }
        for (size_t right = left + 1; right < linker->output_count; right++) {
            if (linker->outputs[right].size == 0) {
                continue;
            }
            uint64_t left_start = linker->outputs[left].address;
            uint64_t left_end = left_start + linker->outputs[left].size;
            uint64_t right_start = linker->outputs[right].address;
            uint64_t right_end = right_start + linker->outputs[right].size;
            if (left_start < right_end && right_start < left_end) {
                link_error(linker, "output sections '%s' and '%s' overlap",
                    linker->outputs[left].definition->name,
                    linker->outputs[right].definition->name);
                return false;
            }
        }
    }
    return true;
}

static bool resolve_symbols(struct Linker *linker, const char *entry_override, const struct LinkerScript *script) {
    for (size_t object_index = 0; object_index < linker->object_count; object_index++) {
        struct InputObject *object = &linker->objects[object_index];
        for (uint32_t symbol_index = 0; symbol_index < object->symbol_count; symbol_index++) {
            struct InputSymbol *symbol = &object->symbols[symbol_index];
            if (symbol->section_index == OBJECT_SYMBOL_UNDEFINED_SECTION) {
                continue;
            }
            struct InputSection *section = &object->sections[symbol->section_index];
            if (!section->placed || symbol->value > section->size) {
                link_error(linker, "symbol '%s' in '%s' cannot be resolved", symbol->name, object->path);
                return false;
            }
            symbol->placed_address = section->placed_address + symbol->value;
            if ((symbol->flags & OBJECT_SYMBOL_FLAG_EXPORTED) != 0
                && !add_export(linker, symbol->name, symbol->placed_address)) {
                return false;
            }
        }
    }
    const char *entry_name = (entry_override != NULL && entry_override[0] != '\0')
        ? entry_override
        : (script->has_entry ? script->entry : NULL);
    if (entry_name == NULL || entry_name[0] == '\0') {
        link_error(linker, "no entry symbol specified (use ENTRY(...) or -e)");
        return false;
    }
    struct ExportEntry *entry = find_export(linker, entry_name);
    if (entry == NULL) {
        link_error(linker, "entry symbol '%s' is not exported", entry_name);
        return false;
    }
    linker->entry_address = entry->address;
    return true;
}

static bool apply_relocations(struct Linker *linker) {
    for (size_t object_index = 0; object_index < linker->object_count; object_index++) {
        struct InputObject *object = &linker->objects[object_index];
        for (uint32_t relocation_index = 0; relocation_index < object->relocation_count; relocation_index++) {
            struct InputRelocation *reloc = &object->relocations[relocation_index];
            struct InputSymbol *symbol = &object->symbols[reloc->symbol_index];
            uint64_t target = 0;
            if (symbol->section_index == OBJECT_SYMBOL_UNDEFINED_SECTION) {
                struct ExportEntry *export_entry = find_export(linker, symbol->name);
                if (export_entry == NULL) {
                    if ((symbol->flags & OBJECT_SYMBOL_FLAG_WEAK) != 0) {
                        target = 0;
                    } else {
                        link_error(linker, "undefined symbol '%s' referenced by '%s'", symbol->name, object->path);
                        return false;
                    }
                } else {
                    target = export_entry->address;
                }
            } else {
                target = symbol->placed_address;
            }
            struct InputSection *section = &object->sections[reloc->section_index];
            struct OutputSection *output = find_output_for_section(linker, section);
            if (output == NULL || reloc->offset > section->size) {
                link_error(linker, "relocation target section not placed");
                return false;
            }
            uint64_t patch_size = reloc->type == OBJECT_RELOC_JUMP ? 8ULL : (uint64_t)reloc->width;
            if (section->output_offset > output->size
                || reloc->offset > section->size - patch_size
                || section->output_offset + reloc->offset > output->size - patch_size) {
                link_error(linker, "relocation patch exceeds output section");
                return false;
            }
            uint8_t *patch = output->data + section->output_offset + reloc->offset;
            uint64_t value = target + (uint64_t)reloc->addend;
            if (reloc->type == OBJECT_RELOC_ABS
                || reloc->type == OBJECT_RELOC_ABS_LOW
                || reloc->type == OBJECT_RELOC_ABS_HIGH) {
                uint64_t patched = value;
                if (reloc->type == OBJECT_RELOC_ABS) {
                    if (reloc->width < 8 && (value >> (reloc->width * 8)) != 0) {
                        link_error(linker, "relocated symbol '%s' address does not fit in %u bytes",
                            symbol->name, reloc->width);
                        return false;
                    }
                } else if (reloc->type == OBJECT_RELOC_ABS_LOW) {
                    patched = value & 0xFFFFFFFFULL;
                } else {
                    patched = value >> 32;
                }
                for (uint32_t byte = 0; byte < reloc->width; byte++) {
                    patch[byte] = (uint8_t)(patched >> (byte * 8));
                }
                continue;
            }
            uint64_t instruction_address = section->placed_address + reloc->offset;
            uint64_t next_address = instruction_address + 8ULL;
            bool backward = value < next_address;
            uint64_t magnitude = backward ? next_address - value : value - next_address;
            if (magnitude > 0xFFFFFFFFULL) {
                link_error(linker, "jump to '%s' exceeds 32-bit immediate capacity", symbol->name);
                return false;
            }
            int immlen = imm_len(magnitude);
            uint64_t word = reloc->base_word
                | ((uint64_t)immlen << IDX_6)
                | ((uint64_t)(backward ? IMM_TAG_JUMP_BACKWARD : 0U) << 32)
                | (magnitude & 0xFFFFFFFFULL);
            write_le64(patch, word);
        }
    }
    return true;
}

static bool write_image(struct Linker *linker, const char *output_path) {
    size_t segment_count = 0;
    for (size_t index = 0; index < linker->output_count; index++) {
        if (linker->outputs[index].size > 0) {
            segment_count++;
        }
    }
    size_t table_size = IMAGE_HEADER_SIZE + segment_count * IMAGE_SEGMENT_ENTRY_SIZE;
    uint8_t *table = calloc(1, table_size);
    if (table == NULL) {
        link_error(linker, "out of memory");
        return false;
    }
    memcpy(table + IMAGE_HEADER_OFFSET_MAGIC, IMAGE_MAGIC_TEXT, 8);
    write_le32(table + IMAGE_HEADER_OFFSET_VERSION, IMAGE_VERSION);
    write_le32(table + IMAGE_HEADER_OFFSET_SEGMENT_COUNT, (uint32_t)segment_count);
    write_le64(table + IMAGE_HEADER_OFFSET_ENTRY_ADDRESS, linker->entry_address);
    uint64_t payload_offset = table_size;
    size_t entry_index = 0;
    for (size_t index = 0; index < linker->output_count; index++) {
        struct OutputSection *output = &linker->outputs[index];
        if (output->size == 0) {
            continue;
        }
        uint8_t *entry = table + IMAGE_HEADER_SIZE + entry_index * IMAGE_SEGMENT_ENTRY_SIZE;
        bool occupies_file = (output->flags & IMAGE_FLAG_OCCUPIES_FILE) != 0;
        write_le64(entry + IMAGE_SEGMENT_OFFSET_START_ADDRESS, output->address);
        write_le64(entry + IMAGE_SEGMENT_OFFSET_LENGTH, output->size);
        write_le64(entry + IMAGE_SEGMENT_OFFSET_FILE_OFFSET, occupies_file ? payload_offset : 0);
        write_le32(entry + IMAGE_SEGMENT_OFFSET_FLAGS, output->flags);
        if (occupies_file) {
            payload_offset += (output->size + 7ULL) & ~7ULL;
        }
        entry_index++;
    }
    FILE *file = fopen(output_path, "wb");
    if (file == NULL) {
        free(table);
        link_error(linker, "cannot open output file '%s'", output_path);
        return false;
    }
    bool success = fwrite(table, 1, table_size, file) == table_size;
    for (size_t index = 0; index < linker->output_count && success; index++) {
        struct OutputSection *output = &linker->outputs[index];
        if (output->size == 0 || (output->flags & IMAGE_FLAG_OCCUPIES_FILE) == 0) {
            continue;
        }
        success = fwrite(output->data, 1, (size_t)output->size, file) == (size_t)output->size;
        if (success) {
            uint64_t padded_size = (output->size + 7ULL) & ~7ULL;
            uint64_t padding = padded_size - output->size;
            uint8_t zeros[8] = { 0 };
            if (padding > 0) {
                success = fwrite(zeros, 1, (size_t)padding, file) == (size_t)padding;
            }
        }
    }
    if (fclose(file) != 0) {
        success = false;
    }
    free(table);
    if (!success) {
        link_error(linker, "failed to write output image");
        return false;
    }
    return true;
}

bool windld_link(
    const char *const *object_paths,
    size_t object_count,
    const char *script_path,
    const char *entry_override,
    const char *output_path,
    char *error,
    size_t error_size
) {
    struct Linker linker;
    memset(&linker, 0, sizeof(linker));
    linker.error = error;
    linker.error_size = error_size;
    if (error != NULL && error_size > 0) {
        error[0] = '\0';
    }
    if (object_count == 0 || object_paths == NULL || script_path == NULL || output_path == NULL) {
        link_error(&linker, "missing linker input");
        return false;
    }
    struct LinkerScript script;
    bool script_ok = linker_script_load(script_path, &script, error, error_size);
    if (!script_ok) {
        return false;
    }
    struct PendingArchive {
        const char *path;
        uint8_t *data;
        size_t size;
    };
    struct PendingArchive *archives = calloc(object_count, sizeof(*archives));
    size_t archive_count = 0;
    bool ok = archives != NULL;
    if (!ok) {
        link_error(&linker, "out of memory");
    }
    for (size_t index = 0; index < object_count && ok; index++) {
        const char *path = object_paths[index];
        size_t file_size = 0;
        uint8_t *file = read_whole_file(path, &file_size);
        if (file == NULL) {
            link_error(&linker, "cannot read input file '%s'", path);
            ok = false;
            break;
        }
        if (file_size >= 8 && memcmp(file, "!<arch>\n", 8) == 0) {
            archives[archive_count].path = path;
            archives[archive_count].data = file;
            archives[archive_count].size = file_size;
            archive_count++;
        } else {
            ok = ensure_object_capacity(&linker);
            if (ok) {
                ok = load_object_memory(
                    &linker, path, file, file_size, &linker.objects[linker.object_count]);
                if (ok) {
                    linker.object_count++;
                }
            }
            free(file);
        }
    }
    bool archive_progress = true;
    while (ok && archive_progress) {
        archive_progress = false;
        for (size_t index = 0; index < archive_count && ok; index++) {
            size_t before = linker.object_count;
            struct ArchiveLinkContext archive = { &linker, archives[index].path };
            ok = linker_archive_link(
                archives[index].data, archives[index].size,
                archive_symbol_needed, archive_load_member,
                &archive, error, error_size);
            if (linker.object_count != before) {
                archive_progress = true;
            }
        }
    }
    for (size_t index = 0; index < archive_count; index++) {
        free(archives[index].data);
    }
    free(archives);
    if (ok) {
        ok = layout_sections(&linker, &script)
            && add_script_symbols(&linker, &script)
            && resolve_symbols(&linker, entry_override, &script)
            && apply_relocations(&linker)
            && write_image(&linker, output_path);
    }
    for (size_t index = 0; index < linker.object_count; index++) {
        free_object(&linker.objects[index]);
    }
    for (size_t index = 0; index < linker.output_count; index++) {
        free(linker.outputs[index].data);
    }
    free(linker.outputs);
    free(linker.objects);
    free(linker.exports);
    linker_script_free(&script);
    return ok;
}
