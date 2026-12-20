#ifndef LINKER_SCRIPT_H
#define LINKER_SCRIPT_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#define LINKER_NAME_MAX 64U

struct LinkerPattern {
    char pattern[LINKER_NAME_MAX];
    struct LinkerPattern *next;
};

struct LinkerOutputSection {
    char name[LINKER_NAME_MAX];
    uint64_t address;
    struct LinkerPattern *patterns_head;
    struct LinkerPattern *patterns_tail;
    struct LinkerOutputSection *next;
};

struct LinkerScript {
    char entry[LINKER_NAME_MAX];
    bool has_entry;
    struct LinkerOutputSection *sections_head;
    struct LinkerOutputSection *sections_tail;
};

bool linker_script_load(const char *path, struct LinkerScript *script, char *error, size_t error_size);
void linker_script_free(struct LinkerScript *script);
bool linker_pattern_match(const char *pattern, const char *name);

#endif
