#include "./linker_archive.h"
#include "../Image/object_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct ArchiveMember {
    char *name;
    const uint8_t *data;
    size_t size;
    char **exports;
    size_t export_count;
    bool loaded;
};

struct Archive {
    struct ArchiveMember *members;
    size_t member_count;
    size_t member_capacity;
};

static uint32_t read_le32(const uint8_t *source) {
    return (uint32_t)source[0]
        | ((uint32_t)source[1] << 8)
        | ((uint32_t)source[2] << 16)
        | ((uint32_t)source[3] << 24);
}

static void archive_error(char *error, size_t error_size, const char *message) {
    if (error != NULL && error_size > 0 && error[0] == '\0') {
        snprintf(error, error_size, "%s", message);
    }
}

static void free_member(struct ArchiveMember *member) {
    if (member == NULL) {
        return;
    }
    free(member->name);
    for (size_t index = 0; index < member->export_count; index++) {
        free(member->exports[index]);
    }
    free(member->exports);
    memset(member, 0, sizeof(*member));
}

static void free_archive(struct Archive *archive) {
    for (size_t index = 0; index < archive->member_count; index++) {
        free_member(&archive->members[index]);
    }
    free(archive->members);
    memset(archive, 0, sizeof(*archive));
}

static bool add_export_name(struct ArchiveMember *member, const char *name) {
    char **names = realloc(member->exports, (member->export_count + 1) * sizeof(char *));
    if (names == NULL) {
        return false;
    }
    member->exports = names;
    char *copy = malloc(strlen(name) + 1);
    if (copy == NULL) {
        return false;
    }
    strcpy(copy, name);
    member->exports[member->export_count++] = copy;
    return true;
}

/* Scan the RWINDOBJ symbol table and collect externally visible definitions. */
static bool parse_member_symbols(struct ArchiveMember *member) {
    const uint8_t *data = member->data;
    size_t size = member->size;
    if (size < OBJECT_HEADER_SIZE || memcmp(data, OBJECT_MAGIC_TEXT, 8) != 0) {
        return false;
    }
    uint32_t version = read_le32(data + OBJECT_HEADER_OFFSET_VERSION);
    uint32_t section_count = read_le32(data + OBJECT_HEADER_OFFSET_SECTION_COUNT);
    uint32_t symbol_count = read_le32(data + OBJECT_HEADER_OFFSET_SYMBOL_COUNT);
    uint32_t relocation_count = read_le32(data + OBJECT_HEADER_OFFSET_RELOCATION_COUNT);
    if (version != OBJECT_VERSION) {
        return false;
    }
    uint64_t table_size = (uint64_t)OBJECT_HEADER_SIZE
        + (uint64_t)section_count * OBJECT_SECTION_ENTRY_SIZE
        + (uint64_t)symbol_count * OBJECT_SYMBOL_ENTRY_SIZE
        + (uint64_t)relocation_count * OBJECT_RELOCATION_ENTRY_SIZE;
    if (table_size > size) {
        return false;
    }
    const uint8_t *cursor = data + OBJECT_HEADER_SIZE + (size_t)section_count * OBJECT_SECTION_ENTRY_SIZE;
    for (uint32_t index = 0; index < symbol_count; index++, cursor += OBJECT_SYMBOL_ENTRY_SIZE) {
        char name[OBJECT_SYMBOL_NAME_MAX + 1];
        memcpy(name, cursor + OBJECT_SYMBOL_OFFSET_NAME, OBJECT_SYMBOL_NAME_MAX);
        name[OBJECT_SYMBOL_NAME_MAX] = '\0';
        if (name[0] == '\0') {
            continue;
        }
        uint32_t section_index = read_le32(cursor + OBJECT_SYMBOL_OFFSET_SECTION_INDEX);
        uint32_t flags = read_le32(cursor + OBJECT_SYMBOL_OFFSET_FLAGS);
        if (section_index == OBJECT_SYMBOL_UNDEFINED_SECTION) {
            continue;
        }
        if ((flags & OBJECT_SYMBOL_FLAG_EXPORTED) == 0) {
            continue;
        }
        if (!add_export_name(member, name)) {
            return false;
        }
    }
    return true;
}

static bool parse_archive(const uint8_t *data, size_t size, struct Archive *archive, char *error, size_t error_size) {
    memset(archive, 0, sizeof(*archive));
    if (size < 8 || memcmp(data, "!<arch>\n", 8) != 0) {
        archive_error(error, error_size, "invalid archive header");
        return false;
    }
    const uint8_t *long_names = NULL;
    size_t long_names_size = 0;
    size_t position = 8;
    while (position + 60 <= size) {
        const uint8_t *header = data + position;
        position += 60;
        if (header[58] != '`' || header[59] != '\n') {
            archive_error(error, error_size, "invalid archive member header");
            return false;
        }
        char name_field[17];
        memcpy(name_field, header, 16);
        name_field[16] = '\0';
        size_t name_trim = 16;
        while (name_trim > 0 && name_field[name_trim - 1] == ' ') {
            name_trim--;
        }
        name_field[name_trim] = '\0';
        char size_field[11];
        memcpy(size_field, header + 48, 10);
        size_field[10] = '\0';
        char *end = NULL;
        unsigned long long member_size = strtoull(size_field, &end, 10);
        if (end == size_field || member_size > size - position) {
            archive_error(error, error_size, "invalid archive member size");
            return false;
        }
        const uint8_t *body = data + position;
        position += (size_t)member_size;
        if (position & 1) {
            position++;
        }
        /* GNU long-name table */
        if (strncmp(name_field, "//", 2) == 0) {
            long_names = body;
            long_names_size = (size_t)member_size;
            continue;
        }
        /* symbol tables and other metadata members */
        if (strcmp(name_field, "/") == 0
            || strncmp(name_field, "/SYM64/", 7) == 0
            || strncmp(name_field, "__.SYMDEF", 9) == 0) {
            continue;
        }
        char member_name[256];
        member_name[0] = '\0';
        if (name_field[0] == '/' && name_field[1] >= '0' && name_field[1] <= '9') {
            size_t offset = (size_t)strtoull(name_field + 1, NULL, 10);
            if (long_names == NULL || offset >= long_names_size) {
                continue;
            }
            size_t end_offset = offset;
            while (end_offset < long_names_size
                && long_names[end_offset] != '\n' && long_names[end_offset] != '\0') {
                end_offset++;
            }
            size_t length = end_offset - offset;
            if (length > 0 && long_names[offset + length - 1] == '/') {
                length--;
            }
            if (length >= sizeof(member_name)) {
                length = sizeof(member_name) - 1;
            }
            memcpy(member_name, long_names + offset, length);
            member_name[length] = '\0';
        } else if (strncmp(name_field, "#1/", 3) == 0) {
            size_t name_length = (size_t)strtoull(name_field + 3, NULL, 10);
            if (name_length > (size_t)member_size) {
                continue;
            }
            size_t length = name_length;
            if (length >= sizeof(member_name)) {
                length = sizeof(member_name) - 1;
            }
            memcpy(member_name, body, length);
            member_name[length] = '\0';
            body += name_length;
            member_size -= name_length;
        } else {
            size_t length = strlen(name_field);
            if (length > 0 && name_field[length - 1] == '/') {
                name_field[length - 1] = '\0';
            }
            snprintf(member_name, sizeof(member_name), "%s", name_field);
        }
        if (member_size < OBJECT_HEADER_SIZE || memcmp(body, OBJECT_MAGIC_TEXT, 8) != 0) {
            continue;
        }
        if (archive->member_count == archive->member_capacity) {
            size_t capacity = archive->member_capacity == 0 ? 16 : archive->member_capacity * 2;
            struct ArchiveMember *members = realloc(archive->members, capacity * sizeof(*members));
            if (members == NULL) {
                archive_error(error, error_size, "out of memory");
                return false;
            }
            archive->members = members;
            archive->member_capacity = capacity;
        }
        struct ArchiveMember *member = &archive->members[archive->member_count];
        memset(member, 0, sizeof(*member));
        member->name = malloc(strlen(member_name) + 1);
        if (member->name == NULL) {
            archive_error(error, error_size, "out of memory");
            return false;
        }
        strcpy(member->name, member_name);
        member->data = body;
        member->size = (size_t)member_size;
        if (!parse_member_symbols(member)) {
            free_member(member);
            continue;
        }
        archive->member_count++;
    }
    return true;
}

bool linker_archive_link(
    const uint8_t *archive_data,
    size_t archive_size,
    LinkerArchiveNeededFn needed,
    LinkerArchiveLoadFn load,
    void *context,
    char *error,
    size_t error_size
) {
    struct Archive archive;
    if (!parse_archive(archive_data, archive_size, &archive, error, error_size)) {
        free_archive(&archive);
        return false;
    }
    bool progress = true;
    while (progress) {
        progress = false;
        for (size_t member_index = 0; member_index < archive.member_count; member_index++) {
            struct ArchiveMember *member = &archive.members[member_index];
            if (member->loaded) {
                continue;
            }
            bool member_needed = false;
            for (size_t export_index = 0; export_index < member->export_count; export_index++) {
                if (needed(context, member->exports[export_index])) {
                    member_needed = true;
                    break;
                }
            }
            if (!member_needed) {
                continue;
            }
            if (!load(context, member->name, member->data, member->size)) {
                free_archive(&archive);
                return false;
            }
            member->loaded = true;
            progress = true;
        }
    }
    free_archive(&archive);
    return true;
}
