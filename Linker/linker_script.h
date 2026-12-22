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
    bool auto_address;
    struct LinkerPattern *patterns_head;
    struct LinkerPattern *patterns_tail;
    struct LinkerOutputSection *next;
};

enum LinkerExprKind {
    LINKER_EXPR_NUMBER,
    LINKER_EXPR_DOT,
    LINKER_EXPR_ADDR,
    LINKER_EXPR_SIZE,
    LINKER_EXPR_ADD,
    LINKER_EXPR_SUB,
};

struct LinkerExpr {
    enum LinkerExprKind kind;
    uint64_t number;
    char section[LINKER_NAME_MAX];
    struct LinkerExpr *left;
    struct LinkerExpr *right;
};

struct LinkerSymbol {
    char name[LINKER_NAME_MAX];
    struct LinkerExpr *expr;
    unsigned dot_anchor;
    struct LinkerSymbol *next;
};

struct LinkerScript {
    char entry[LINKER_NAME_MAX];
    bool has_entry;
    struct LinkerOutputSection *sections_head;
    struct LinkerOutputSection *sections_tail;
    struct LinkerSymbol *symbols_head;
    struct LinkerSymbol *symbols_tail;
    unsigned section_count;
};

typedef bool (*LinkerSectionLookupFn)(
    void *context,
    const char *name,
    uint64_t *address,
    uint64_t *size
);

bool linker_script_load(const char *path, struct LinkerScript *script, char *error, size_t error_size);
void linker_script_free(struct LinkerScript *script);
bool linker_pattern_match(const char *pattern, const char *name);
bool linker_script_eval_expr(
    const struct LinkerExpr *expr,
    LinkerSectionLookupFn lookup,
    void *context,
    uint64_t dot,
    uint64_t *value_out
);

#endif
