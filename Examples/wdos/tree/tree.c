#include "tree.h"
#include "wdos_abi.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define TREE_TYPE_MASK 0xF000U
#define TREE_TYPE_FIFO 0x1000U
#define TREE_TYPE_CHR 0x2000U
#define TREE_TYPE_DIR 0x4000U
#define TREE_TYPE_BLK 0x6000U
#define TREE_TYPE_REG 0x8000U
#define TREE_TYPE_LINK 0xA000U
#define TREE_TYPE_SOCK 0xC000U

#define TREE_MODE_SETUID 0x0800U
#define TREE_MODE_SETGID 0x0400U
#define TREE_MODE_STICKY 0x0200U
#define TREE_MODE_OWNER_EXEC 0x0040U
#define TREE_MODE_GROUP_EXEC 0x0008U
#define TREE_MODE_OTHER_EXEC 0x0001U
#define TREE_MODE_OTHER_WRITE 0x0002U

#define TREE_MAX_DEPTH 256

extern long wdos_syscall(long number, long a0, long a1, long a2, long a3, long a4);
extern int strverscmp(const char *left, const char *right);

static bool tree_stat_path(const char *path, WdosFileStat *stat) {
    long result = wdos_syscall(
        WDOS_SYSCALL_STAT,
        (long)(uintptr_t)path,
        (long)(uintptr_t)stat,
        0,
        0,
        0
    );
    if (result < 0) {
        errno = (int)(-result);
        return false;
    }
    return true;
}

// Returns 0 when an entry was read, 1 at end of directory, -1 on error.
static int tree_readdir(uint32_t inode, uint64_t index, WdosDirEntry *entry) {
    long result = wdos_syscall(
        WDOS_SYSCALL_READDIR,
        (long)inode,
        (long)index,
        (long)(uintptr_t)entry,
        0,
        0
    );
    if (result < 0) {
        errno = (int)(-result);
        return -1;
    }
    return (int)result;
}

typedef struct TreeLineDraw {
    const char *vert[3];
    const char *vert_left[3];
    const char *corner[3];
    const char *copy;
} TreeLineDraw;

static const TreeLineDraw line_draw_ascii = {
    { "|  ", "| ", "|" },
    { "|--", "|-", "+" },
    { "`--", "`-", "`" },
    "(c)",
};

static const TreeLineDraw line_draw_ansi = {
    { "\033(0\170  \033(B", "\033(0\170 \033(B", "\033(0\170\033(B" },
    { "\033(0\164\161\161\033(B", "\033(0\164\161\033(B", "\033(0\164\033(B" },
    { "\033(0\155\161\161\033(B", "\033(0\155\161\033(B", "\033(0\155\033(B" },
    "(c)",
};

static const TreeLineDraw line_draw_ibm437 = {
    { "\263  ", "\263 ", "\263" },
    { "\303\304\304", "\303\304", "\303" },
    { "\300\304\304", "\300\304", "\300" },
    "(c)",
};

static const TreeLineDraw line_draw_utf8 = {
    { "\342\224\202\302\240\302\240", "\342\224\202\302\240", "\342\224\202" },
    { "\342\224\234\342\224\200\342\224\200", "\342\224\234\342\224\200", "\342\224\234" },
    { "\342\224\224\342\224\200\342\224\200", "\342\224\224\342\224\200", "\342\224\224" },
    "\302\251",
};

static bool text_contains_case_insensitive(const char *text, const char *needle) {
    if (text == NULL || needle == NULL) {
        return false;
    }
    size_t text_length = strlen(text);
    size_t needle_length = strlen(needle);
    if (needle_length == 0 || needle_length > text_length) {
        return false;
    }
    for (size_t offset = 0; offset + needle_length <= text_length; ++offset) {
        size_t index = 0;
        while (index < needle_length
            && tolower((unsigned char)text[offset + index]) == tolower((unsigned char)needle[index])) {
            index++;
        }
        if (index == needle_length) {
            return true;
        }
    }
    return false;
}

static const TreeLineDraw *select_line_draw(const TreeOptions *options) {
    const char *charset = options->charset;
    if (charset == NULL || charset[0] == '\0') {
        const char *env = getenv("TREE_CHARSET");
        if (env != NULL && env[0] != '\0') {
            charset = env;
        }
    }
    if (charset == NULL || charset[0] == '\0') {
        const char *locale = getenv("LC_ALL");
        if (locale == NULL || locale[0] == '\0') {
            locale = getenv("LC_CTYPE");
        }
        if (locale == NULL || locale[0] == '\0') {
            locale = getenv("LANG");
        }
        if (locale != NULL && locale[0] != '\0') {
            charset = text_contains_case_insensitive(locale, "utf-8")
                || text_contains_case_insensitive(locale, "utf8")
                ? "UTF-8"
                : "ASCII";
        } else {
            // The wdos console uses UTF-8; default to the modern tree look.
            charset = "UTF-8";
        }
    }
    if (strcasecmp(charset, "ANSI") == 0) {
        return &line_draw_ansi;
    }
    if (strcasecmp(charset, "IBM437") == 0
        || strcasecmp(charset, "CP437") == 0
        || strcasecmp(charset, "437") == 0) {
        return &line_draw_ibm437;
    }
    if (strcasecmp(charset, "UTF-8") == 0
        || strcasecmp(charset, "UTF8") == 0) {
        return &line_draw_utf8;
    }
    return &line_draw_ascii;
}

static void print_version(FILE *out, const TreeLineDraw *linedraw) {
    fprintf(
        out,
        "tree v2.3.2 %s 1996 - 2026 by Steve Baker, Thomas Moore, Francesc Rocher, "
        "Florian Sesser, Kyosuke Tokoro\n",
        linedraw->copy
    );
}

static void print_escaped_name(FILE *out, const TreeOptions *options, const char *name) {
    if (options->raw_nonprint) {
        if (options->quote) {
            fputc('"', out);
        }
        fputs(name, out);
        if (options->quote) {
            fputc('"', out);
        }
        return;
    }
    if (options->quote) {
        fputc('"', out);
    }
    for (const unsigned char *cursor = (const unsigned char *)name; *cursor != '\0'; cursor++) {
        unsigned int character = *cursor;
        if ((character >= 7 && character <= 13)
            || character == '\\'
            || (character == '"' && options->quote)
            || (character == ' ' && !options->quote)) {
            fputc('\\', out);
            if (character > 13) {
                fputc((int)character, out);
            } else {
                fputc("abtnvfr"[character - 7], out);
            }
        } else if (character >= 0x80 || isprint((int)character)) {
            fputc((int)character, out);
        } else if (options->question_nonprint) {
            fputc('?', out);
        } else {
            fprintf(out, "\\%03o", character);
        }
    }
    if (options->quote) {
        fputc('"', out);
    }
}

typedef struct TreeEntry {
    char *name;
    char *path;
    uint32_t inode;
    uint32_t mode;
    uint32_t links_count;
    uint32_t file_type;
    uint64_t size;
    uint64_t blocks_bytes;
    uint64_t total_size;
    unsigned int condensed;
    bool is_dir;
    char *error;
    struct TreeEntry **children;
    size_t child_count;
    size_t child_capacity;
} TreeEntry;

typedef struct TreeTotals {
    uint64_t directories;
    uint64_t files;
    uint64_t size;
} TreeTotals;

static bool entry_is_dir(uint32_t mode) {
    return (mode & TREE_TYPE_MASK) == TREE_TYPE_DIR;
}

static TreeEntry *tree_entry_new(const char *name, const char *path) {
    TreeEntry *entry = (TreeEntry *)tree_malloc(sizeof(*entry));
    memset(entry, 0, sizeof(*entry));
    entry->name = tree_strdup(name);
    entry->path = tree_strdup(path);
    return entry;
}

static TreeEntry *tree_entry_from_stat(const char *name, const char *path, const WdosFileStat *stat) {
    TreeEntry *entry = tree_entry_new(name, path);
    entry->inode = stat->inode;
    entry->mode = stat->mode;
    entry->links_count = stat->links_count;
    entry->file_type = stat->file_type;
    entry->size = stat->size;
    entry->blocks_bytes = stat->blocks_bytes;
    entry->total_size = stat->size;
    entry->is_dir = entry_is_dir(stat->mode);
    return entry;
}

static TreeEntry *tree_entry_from_dirent(const WdosDirEntry *dirent, const char *path) {
    TreeEntry *entry = tree_entry_new(dirent->name, path);
    entry->inode = dirent->inode;
    entry->mode = dirent->mode;
    entry->links_count = dirent->links_count;
    entry->file_type = dirent->file_type;
    entry->size = dirent->size;
    entry->blocks_bytes = dirent->blocks_bytes;
    entry->total_size = dirent->size;
    entry->is_dir = entry_is_dir(dirent->mode);
    return entry;
}

static void tree_entry_free(TreeEntry *entry) {
    if (entry == NULL) {
        return;
    }
    for (size_t index = 0; index < entry->child_count; ++index) {
        tree_entry_free(entry->children[index]);
    }
    free(entry->children);
    free(entry->error);
    free(entry->path);
    free(entry->name);
    free(entry);
}

static char *tree_path_join(const char *base, const char *name) {
    size_t base_length = strlen(base);
    size_t name_length = strlen(name);
    bool need_slash = base_length > 0 && base[base_length - 1] != '/';
    char *result = (char *)tree_malloc(base_length + (need_slash ? 1 : 0) + name_length + 1);
    memcpy(result, base, base_length);
    size_t position = base_length;
    if (need_slash) {
        result[position++] = '/';
    }
    memcpy(result + position, name, name_length + 1);
    return result;
}

static const TreeOptions *sort_options = NULL;

static int compare_entry_names(const TreeEntry *left, const TreeEntry *right, const TreeOptions *options) {
    int value;
    if (options->sort == TREE_SORT_VERSION) {
        value = strverscmp(left->name, right->name);
    } else if (options->sort == TREE_SORT_SIZE) {
        if (left->size == right->size) {
            value = strcoll(left->name, right->name);
        } else {
            value = left->size < right->size ? 1 : -1;
        }
    } else {
        value = strcoll(left->name, right->name);
    }
    return options->reverse ? -value : value;
}

static int entry_compare(const void *left_ptr, const void *right_ptr) {
    const TreeEntry *left = *(const TreeEntry *const *)left_ptr;
    const TreeEntry *right = *(const TreeEntry *const *)right_ptr;
    if (sort_options->dirsfirst && left->is_dir != right->is_dir) {
        return left->is_dir ? -1 : 1;
    }
    if (sort_options->filesfirst && left->is_dir != right->is_dir) {
        return left->is_dir ? 1 : -1;
    }
    return compare_entry_names(left, right, sort_options);
}

static void tree_condense_entry(TreeEntry *entry) {
    while (entry->is_dir && entry->child_count == 1 && entry->children[0]->is_dir) {
        TreeEntry *child = entry->children[0];
        size_t length = strlen(entry->name) + 1 + strlen(child->name) + 1;
        char *merged_name = (char *)tree_malloc(length);
        snprintf(merged_name, length, "%s/%s", entry->name, child->name);
        free(entry->name);
        entry->name = merged_name;
        free(entry->path);
        entry->path = tree_strdup(child->path);
        entry->condensed += 1 + child->condensed;
        entry->children = child->children;
        entry->child_count = child->child_count;
        entry->child_capacity = child->child_capacity;
        child->children = NULL;
        child->child_count = 0;
        child->child_capacity = 0;
        tree_entry_free(child);
    }
}

static bool prune_should_remove(const TreeOptions *options, TreeEntry *entry, bool pattern_active) {
    if (!options->prune || !entry->is_dir || entry->child_count > 0) {
        return false;
    }
    if (options->matchdirs && pattern_active && options->include_patterns.count > 0
        && tree_pattern_list_match(&options->include_patterns, entry->name, entry->path, true, options->ignore_case)) {
        return false;
    }
    return true;
}

static void tree_build_children(
    const TreeOptions *options,
    TreeEntry *directory,
    int depth,
    bool pattern_active,
    int *errors
) {
    if (!directory->is_dir) {
        return;
    }
    if (options->max_level >= 0 && depth >= options->max_level) {
        return;
    }
    if (depth > TREE_MAX_DEPTH) {
        directory->error = tree_strdup("recursive, not followed");
        return;
    }
    TreeEntry **candidates = NULL;
    size_t candidate_count = 0;
    size_t candidate_capacity = 0;
    for (uint64_t index = 0;; index++) {
        WdosDirEntry dirent;
        int result = tree_readdir(directory->inode, index, &dirent);
        if (result == 1) {
            break;
        }
        if (result < 0) {
            directory->error = tree_strdup("error opening dir");
            (*errors)++;
            break;
        }
        if (!options->all && dirent.name[0] == '.') {
            continue;
        }
        bool is_dir = entry_is_dir(dirent.mode);
        if (options->dirs_only && !is_dir) {
            continue;
        }
        char *child_path = tree_path_join(directory->path, dirent.name);
        if (options->exclude_patterns.count > 0
            && tree_pattern_list_match(&options->exclude_patterns, dirent.name, child_path, is_dir, options->ignore_case)) {
            free(child_path);
            continue;
        }
        if (!is_dir && pattern_active && options->include_patterns.count > 0
            && !tree_pattern_list_match(&options->include_patterns, dirent.name, child_path, is_dir, options->ignore_case)) {
            free(child_path);
            continue;
        }
        TreeEntry *entry = tree_entry_from_dirent(&dirent, child_path);
        free(child_path);
        if (candidate_count + 1 >= candidate_capacity) {
            size_t capacity = candidate_capacity == 0 ? 8 : candidate_capacity * 2;
            candidates = (TreeEntry **)tree_realloc(candidates, capacity * sizeof(TreeEntry *));
            candidate_capacity = capacity;
        }
        candidates[candidate_count++] = entry;
    }
    if (options->filelimit > 0 && (int)candidate_count > options->filelimit) {
        char buffer[96];
        snprintf(buffer, sizeof(buffer), "%d entries exceeds filelimit, not opening dir", (int)candidate_count);
        directory->error = tree_strdup(buffer);
        (*errors)++;
        for (size_t index = 0; index < candidate_count; ++index) {
            tree_entry_free(candidates[index]);
        }
        free(candidates);
        return;
    }
    for (size_t index = 0; index < candidate_count; ++index) {
        TreeEntry *entry = candidates[index];
        if (entry->is_dir) {
            bool child_pattern_active = pattern_active;
            if (child_pattern_active && options->matchdirs && options->include_patterns.count > 0
                && tree_pattern_list_match(&options->include_patterns, entry->name, entry->path, true, options->ignore_case)) {
                child_pattern_active = false;
            }
            tree_build_children(options, entry, depth + 1, child_pattern_active, errors);
            if (options->condense) {
                tree_condense_entry(entry);
            }
        }
    }
    for (size_t index = 0; index < candidate_count; ++index) {
        TreeEntry *entry = candidates[index];
        if (prune_should_remove(options, entry, pattern_active)) {
            tree_entry_free(entry);
            candidates[index] = NULL;
        }
    }
    size_t kept = 0;
    for (size_t index = 0; index < candidate_count; ++index) {
        if (candidates[index] != NULL) {
            candidates[kept++] = candidates[index];
        }
    }
    candidate_count = kept;
    directory->children = candidates;
    directory->child_count = candidate_count;
    directory->child_capacity = candidate_capacity;
    directory->children = (TreeEntry **)tree_realloc(directory->children, (candidate_count + 1) * sizeof(TreeEntry *));
    directory->children[candidate_count] = NULL;
    directory->child_capacity = candidate_count + 1;
    if (directory->child_count > 1 && options->sort != TREE_SORT_NONE) {
        sort_options = options;
        qsort(directory->children, directory->child_count, sizeof(TreeEntry *), entry_compare);
    }
}

static uint64_t tree_compute_size(TreeEntry *entry) {
    if (!entry->is_dir) {
        entry->total_size = entry->size;
        return entry->total_size;
    }
    uint64_t total = entry->size;
    for (size_t index = 0; index < entry->child_count; ++index) {
        total += tree_compute_size(entry->children[index]);
    }
    entry->total_size = total;
    return total;
}

static bool fill_metadata(
    const TreeOptions *options,
    const TreeEntry *entry,
    char *buffer,
    size_t capacity
) {
    if (capacity == 0) {
        return false;
    }
    buffer[0] = '\0';
    size_t used = 0;
    if (options->show_inode) {
        int written = snprintf(buffer + used, capacity - used, " %7llu", (unsigned long long)entry->inode);
        if (written > 0) {
            used += (size_t)written;
            if (used >= capacity) {
                used = capacity - 1;
            }
        }
    }
    if (options->show_size) {
        uint64_t size = (options->du && entry->is_dir) ? entry->total_size : entry->size;
        char number[64];
        if (options->human || options->si) {
            const char *units = options->si ? "dkMGTPEZY" : "BKMGTPEZY";
            uint64_t base = options->si ? 1000ULL : 1024ULL;
            int unit_index = size < base ? 0 : 1;
            uint64_t scaled = size;
            while (scaled >= base * base) {
                unit_index++;
                scaled /= base;
            }
            if (unit_index == 0) {
                snprintf(number, sizeof(number), " %4d", (int)scaled);
            } else {
                double value = (double)scaled / (double)base;
                if (((scaled + (base / 2)) / base) >= 10) {
                    snprintf(number, sizeof(number), " %3.0f%c", value, units[unit_index]);
                } else {
                    snprintf(number, sizeof(number), " %3.1f%c", value, units[unit_index]);
                }
            }
        } else {
            snprintf(number, sizeof(number), " %11lld", (long long)size);
        }
        int written = snprintf(buffer + used, capacity - used, "%s", number);
        if (written > 0) {
            used += (size_t)written;
            if (used >= capacity) {
                used = capacity - 1;
            }
        }
    }
    if (used > 0 && buffer[0] == ' ') {
        buffer[0] = '[';
        if (used + 2 < capacity) {
            buffer[used++] = ']';
            buffer[used] = '\0';
        }
    }
    return used > 0;
}

static char ftype_character(uint32_t mode) {
    uint32_t type = mode & TREE_TYPE_MASK;
    if (type == TREE_TYPE_DIR) {
        return '/';
    }
    if (type == TREE_TYPE_SOCK) {
        return '=';
    }
    if (type == TREE_TYPE_FIFO) {
        return '|';
    }
    if (type == TREE_TYPE_LINK) {
        return '@';
    }
    if (type == TREE_TYPE_REG
        && (mode & (TREE_MODE_OWNER_EXEC | TREE_MODE_GROUP_EXEC | TREE_MODE_OTHER_EXEC)) != 0) {
        return '*';
    }
    return '\0';
}

static void print_indent(
    FILE *out,
    const TreeOptions *options,
    const TreeLineDraw *linedraw,
    int depth,
    bool is_last,
    const bool *ancestors
) {
    if (depth <= 0 || options->noindent) {
        return;
    }
    static const char *const blanks[3] = { "   ", "  ", " " };
    int index = options->compress_indent;
    if (index < 0 || index > 2) {
        index = 0;
    }
    for (int level = 1; level <= depth; ++level) {
        if (level < depth) {
            fputs(ancestors[level] ? linedraw->vert[index] : blanks[index], out);
        } else {
            fputs(is_last ? linedraw->corner[index] : linedraw->vert_left[index], out);
        }
        if (!options->remove_space) {
            fputs(" ", out);
        }
    }
}

static void print_tree_entry(
    FILE *out,
    const TreeOptions *options,
    const TreeLineDraw *linedraw,
    TreeEntry *entry,
    int depth,
    bool is_last,
    bool *ancestors,
    TreeTotals *totals
) {
    char metadata[256];
    bool has_metadata = fill_metadata(options, entry, metadata, sizeof(metadata));
    if (options->metafirst && has_metadata) {
        fputs(metadata, out);
        fputs("  ", out);
    }
    print_indent(out, options, linedraw, depth, is_last, ancestors);
    if (!options->metafirst && has_metadata) {
        fputs(metadata, out);
        fputs("  ", out);
    }
    const char *display_name = options->full_path ? entry->path : entry->name;
    bool colored = tree_color_begin(out, entry->mode, display_name, false, false);
    print_escaped_name(out, options, display_name);
    if (colored) {
        tree_color_end(out);
    }
    if (options->type_suffix) {
        char suffix = ftype_character(entry->mode);
        if (suffix != '\0') {
            fputc(suffix, out);
        }
    }
    if (entry->error != NULL) {
        fprintf(out, "  [%s]", entry->error);
    }
    fputc('\n', out);

    if (entry->is_dir) {
        totals->directories += 1 + entry->condensed;
    } else {
        totals->files++;
    }
    if (!entry->is_dir || entry->child_count == 0) {
        return;
    }
    if (depth > 0) {
        ancestors[depth] = !is_last;
    }
    for (size_t index = 0; index < entry->child_count; ++index) {
        bool child_last = index + 1 == entry->child_count;
        print_tree_entry(
            out,
            options,
            linedraw,
            entry->children[index],
            depth + 1,
            child_last,
            ancestors,
            totals
        );
    }
}

static void strip_trailing_slashes(char *path) {
    size_t length = strlen(path);
    while (length > 1 && path[length - 1] == '/') {
        path[--length] = '\0';
    }
}

static void print_report(FILE *out, const TreeOptions *options, const TreeTotals *totals) {
    fputc('\n', out);
    if (options->du) {
        char buffer[64];
        if (options->human || options->si) {
            const char *units = options->si ? "dkMGTPEZY" : "BKMGTPEZY";
            uint64_t base = options->si ? 1000ULL : 1024ULL;
            uint64_t size = totals->size;
            int unit_index = size < base ? 0 : 1;
            uint64_t scaled = size;
            while (scaled >= base * base) {
                unit_index++;
                scaled /= base;
            }
            if (unit_index == 0) {
                snprintf(buffer, sizeof(buffer), " %4d", (int)scaled);
            } else {
                double value = (double)scaled / (double)base;
                if (((scaled + (base / 2)) / base) >= 10) {
                    snprintf(buffer, sizeof(buffer), " %3.0f%c", value, units[unit_index]);
                } else {
                    snprintf(buffer, sizeof(buffer), " %3.1f%c", value, units[unit_index]);
                }
            }
        } else {
            snprintf(buffer, sizeof(buffer), " %11lld", (long long)totals->size);
        }
        fprintf(out, "%s%s used in ", buffer, (options->human || options->si) ? "" : " bytes");
    }
    if (options->dirs_only) {
        fprintf(
            out,
            "%llu director%s\n",
            (unsigned long long)totals->directories,
            totals->directories == 1 ? "y" : "ies"
        );
    } else {
        fprintf(
            out,
            "%llu director%s, %llu file%s\n",
            (unsigned long long)totals->directories,
            totals->directories == 1 ? "y" : "ies",
            (unsigned long long)totals->files,
            totals->files == 1 ? "" : "s"
        );
    }
}

int main(int argc, char **argv) {
    TreeOptions options;
    const char **paths = NULL;
    size_t path_count = 0;
    if (!tree_options_parse(&options, argc, argv, &paths, &path_count)) {
        tree_options_free(&options);
        return 1;
    }

    const TreeLineDraw *linedraw = select_line_draw(&options);
    FILE *out = stdout;
    if (options.output_file != NULL) {
        out = fopen(options.output_file, "w");
        if (out == NULL) {
            fprintf(stderr, "tree: invalid filename '%s'\n", options.output_file);
            tree_options_free(&options);
            free(paths);
            return 1;
        }
    }
    tree_colors_init(&options, isatty(1) != 0);

    if (options.show_version) {
        print_version(out, linedraw);
        if (out != stdout) {
            fclose(out);
        }
        tree_colors_free();
        tree_options_free(&options);
        free(paths);
        return 0;
    }

    int errors = 0;
    TreeTotals totals;
    memset(&totals, 0, sizeof(totals));
    for (size_t path_index = 0; path_index < path_count; ++path_index) {
        const char *argument = paths[path_index];
        char *root_path = tree_strdup(argument);
        if (options.full_path) {
            strip_trailing_slashes(root_path);
        }
        WdosFileStat stat;
        if (!tree_stat_path(root_path, &stat)) {
            print_escaped_name(out, &options, argument);
            fputs("  [error opening dir]\n", out);
            errors++;
            free(root_path);
            continue;
        }
        TreeEntry *root = tree_entry_from_stat(root_path, root_path, &stat);
        bool pattern_active = options.include_patterns.count > 0;
        if (root->is_dir) {
            if (pattern_active && options.matchdirs && options.include_patterns.count > 0
                && tree_pattern_list_match(&options.include_patterns, root->name, root->path, true, options.ignore_case)) {
                pattern_active = false;
            }
            tree_build_children(&options, root, 0, pattern_active, &errors);
        } else {
            root->error = tree_strdup("error opening dir");
        }
        if (options.du) {
            tree_compute_size(root);
            totals.size += root->total_size;
        }
        bool ancestors[TREE_MAX_DEPTH + 2];
        memset(ancestors, 0, sizeof(ancestors));
        print_tree_entry(out, &options, linedraw, root, 0, true, ancestors, &totals);
        tree_entry_free(root);
        free(root_path);
    }
    if (!options.noreport) {
        print_report(out, &options, &totals);
    }
    if (out != stdout) {
        fclose(out);
    }
    tree_colors_free();
    tree_options_free(&options);
    free(paths);
    return errors ? 2 : 0;
}
