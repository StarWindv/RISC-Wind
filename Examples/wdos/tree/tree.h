#ifndef WDOS_TREE_H
#define WDOS_TREE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef enum TreeSortMode {
    TREE_SORT_NAME,
    TREE_SORT_VERSION,
    TREE_SORT_SIZE,
    TREE_SORT_NONE
} TreeSortMode;

typedef struct TreePatternList {
    char **items;
    size_t count;
    size_t capacity;
} TreePatternList;

typedef struct TreeOptions {
    bool all;
    bool dirs_only;
    bool full_path;
    bool noindent;
    bool reverse;
    bool dirsfirst;
    bool filesfirst;
    bool ignore_case;
    bool matchdirs;
    bool prune;
    bool condense;
    bool noreport;
    bool metafirst;
    bool show_size;
    bool human;
    bool si;
    bool du;
    bool show_inode;
    bool type_suffix;
    bool quote;
    bool raw_nonprint;
    bool question_nonprint;
    bool force_color;
    bool nocolor;
    bool follow_links;
    bool xdev;
    bool show_version;
    int max_level;
    int filelimit;
    int compress_indent;
    bool remove_space;
    TreeSortMode sort;
    const char *charset;
    const char *output_file;
    TreePatternList include_patterns;
    TreePatternList exclude_patterns;
} TreeOptions;

// Memory helpers (util.c).
void *tree_malloc(size_t size);
void *tree_realloc(void *pointer, size_t size);
char *tree_strdup(const char *text);

// Wildcard pattern matching (pattern.c).
bool tree_pattern_list_add(TreePatternList *list, const char *pattern);
void tree_pattern_list_free(TreePatternList *list);
bool tree_pattern_list_match(
    const TreePatternList *list,
    const char *name,
    const char *path,
    bool isdir,
    bool ignore_case
);

// Command-line parsing (options.c).
bool tree_options_parse(
    TreeOptions *options,
    int argc,
    char **argv,
    const char ***paths_out,
    size_t *path_count_out
);
void tree_options_free(TreeOptions *options);

// Color support (color.c). Colored output follows the default LS_COLORS-style
// palette used by GNU/unix-tree and may be overridden with TREE_COLORS or
// LS_COLORS.
bool tree_colors_init(const TreeOptions *options, bool stdout_is_tty);
bool tree_color_begin(FILE *out, uint32_t mode, const char *name, bool orphan, bool islink);
void tree_color_end(FILE *out);
void tree_colors_free(void);

#endif
