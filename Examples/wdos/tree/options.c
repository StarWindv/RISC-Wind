#include "tree.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static void print_usage(FILE *out) {
    fputs(
        "usage: tree [options] [directory ...]\n"
        "  -a            All files are listed.\n"
        "  -d            List directories only.\n"
        "  -f            Print the full path prefix for each file.\n"
        "  -L level      Descend only level directories deep.\n"
        "  -P pattern    List only files that match the wild-card pattern.\n"
        "  -I pattern    Do not list files that match the wild-card pattern.\n"
        "  -s            Print the size in bytes of each file.\n"
        "  -h            Print sizes in a human readable way (implies -s).\n"
        "  -C            Turn colorization on always (default colors).\n"
        "  -n            Turn colorization off always.\n"
        "  -F            Append '/', '*', '@', '|' or '=' as per ls -F.\n"
        "  -r            Reverse the order of the sort.\n"
        "  -v            Sort files alphanumerically by version.\n"
        "  -U            Leave files unsorted.\n"
        "  -i            Do not print indentation lines.\n"
        "  -A            Use ANSI line graphics.\n"
        "  -S            Use CP437 (IBM437) line graphics.\n"
        "  --charset X   Set the line-drawing charset (UTF-8, ANSI, IBM437, ASCII).\n"
        "  --noreport    Turn off the file/directory count at the end.\n"
        "  --dirsfirst   List directories before files.\n"
        "  --filesfirst  List files before directories.\n"
        "  --filelimit # Do not descend dirs with more than # entries.\n"
        "  --sort X      Select sort: name, version, size or none.\n"
        "  --ignore-case Ignore case when matching patterns.\n"
        "  --matchdirs   Include directory names in -P pattern matching.\n"
        "  --prune       Prune empty directories from the output.\n"
        "  --condense    Condense singleton directories onto one line.\n"
        "  --si          Like -h, but use SI units (powers of 1000).\n"
        "  --du          Report accumulated directory sizes (implies -s).\n"
        "  --inodes      Print the inode number of each file.\n"
        "  --metafirst   Print meta-data at the beginning of each line.\n"
        "  --compress #  Compress indentation lines (1..3, negative removes spaces).\n"
        "  -o filename   Output to file instead of stdout.\n"
        "  --version     Print version and exit.\n"
        "  --help        Print this help message and exit.\n",
        out
    );
}

static void print_help_extra(FILE *out) {
    fputs(
        "  -q            Print non-printable characters as '?'.\n"
        "  -N            Print non-printable characters as is.\n"
        "  -Q            Quote filenames with double quotes.\n"
        "  -x            Stay on current filesystem only (no-op on wdos).\n"
        "  -l            Follow symbolic links like directories (no-op on wdos).\n"
        "  -p, -u, -g    Permissions/owner/group metadata (ignored on wdos).\n"
        "  --\n"
        "  Permissions/owner/group, timestamps, HTML/JSON/XML output, gitignore\n"
        "  and .info files are not available in wdos.\n",
        out
    );
}

static bool option_flag(bool *value, bool toggle) {
    if (toggle) {
        *value = !*value;
    } else {
        *value = true;
    }
    return *value;
}

static bool consume_long_value(
    const char *argument,
    const char *name,
    int *index,
    int argc,
    char **argv,
    char **value_out
) {
    size_t length = strlen(name);
    if (strncmp(argument, name, length) != 0) {
        return false;
    }
    if (argument[length] == '=') {
        if (argument[length + 1] == '\0') {
            fprintf(stderr, "tree: Missing argument to %s=\n", name);
            return false;
        }
        *value_out = (char *)(argument + length + 1);
        return true;
    }
    if (argument[length] != '\0') {
        return false;
    }
    if (*index + 1 >= argc) {
        fprintf(stderr, "tree: Missing argument to %s\n", name);
        return false;
    }
    *index += 1;
    *value_out = argv[*index];
    return true;
}

static int parse_count(const char *text) {
    if (text == NULL) {
        return 0;
    }
    char *end = NULL;
    long value = strtol(text, &end, 0);
    if (end == text) {
        return 0;
    }
    if (value > INT_MAX) {
        return INT_MAX;
    }
    if (value < INT_MIN) {
        return INT_MIN;
    }
    return (int)value;
}

bool tree_options_parse(
    TreeOptions *options,
    int argc,
    char **argv,
    const char ***paths_out,
    size_t *path_count_out
) {
    memset(options, 0, sizeof(*options));
    options->max_level = -1;
    options->sort = TREE_SORT_NAME;
    bool toggle = false;
    bool options_done = false;
    const char **paths = NULL;
    size_t path_count = 0;
    size_t path_capacity = 0;

    for (int index = 1; index < argc; ++index) {
        char *argument = argv[index];
        if (!options_done && argument[0] == '-' && argument[1] != '\0') {
            if (argument[1] == '-') {
                if (strcmp(argument, "--") == 0) {
                    options_done = true;
                    continue;
                }
                if (strcmp(argument, "--help") == 0) {
                    print_usage(stdout);
                    print_help_extra(stdout);
                    free(paths);
                    exit(0);
                }
                if (strcmp(argument, "--version") == 0) {
                    options->show_version = true;
                    continue;
                }
                if (strcmp(argument, "--inodes") == 0) {
                    option_flag(&options->show_inode, toggle);
                    continue;
                }
                if (strcmp(argument, "--noreport") == 0) {
                    option_flag(&options->noreport, toggle);
                    continue;
                }
                if (strcmp(argument, "--dirsfirst") == 0) {
                    options->dirsfirst = option_flag(&options->dirsfirst, toggle);
                    if (options->dirsfirst) {
                        options->filesfirst = false;
                    }
                    continue;
                }
                if (strcmp(argument, "--filesfirst") == 0) {
                    options->filesfirst = option_flag(&options->filesfirst, toggle);
                    if (options->filesfirst) {
                        options->dirsfirst = false;
                    }
                    continue;
                }
                if (strcmp(argument, "--ignore-case") == 0) {
                    option_flag(&options->ignore_case, toggle);
                    continue;
                }
                if (strcmp(argument, "--matchdirs") == 0) {
                    option_flag(&options->matchdirs, toggle);
                    continue;
                }
                if (strcmp(argument, "--prune") == 0) {
                    option_flag(&options->prune, toggle);
                    continue;
                }
                if (strcmp(argument, "--condense") == 0) {
                    option_flag(&options->condense, toggle);
                    continue;
                }
                if (strcmp(argument, "--metafirst") == 0) {
                    option_flag(&options->metafirst, toggle);
                    continue;
                }
                if (strcmp(argument, "--si") == 0) {
                    bool value = option_flag(&options->si, toggle);
                    options->human = value;
                    options->show_size = value;
                    continue;
                }
                if (strcmp(argument, "--du") == 0) {
                    bool value = option_flag(&options->du, toggle);
                    options->show_size = value;
                    continue;
                }
                if (strcmp(argument, "--opt-toggle") == 0) {
                    toggle = !toggle;
                    continue;
                }
                char *value = NULL;
                if (strncmp(argument, "--filelimit", 11) == 0
                    && (argument[11] == '\0' || argument[11] == '=')) {
                    if (!consume_long_value(argument, "--filelimit", &index, argc, argv, &value)) {
                        free(paths);
                        return false;
                    }
                    options->filelimit = parse_count(value);
                    continue;
                }
                if (strncmp(argument, "--sort", 6) == 0
                    && (argument[6] == '\0' || argument[6] == '=')) {
                    if (!consume_long_value(argument, "--sort", &index, argc, argv, &value)) {
                        free(paths);
                        return false;
                    }
                    if (strcasecmp(value, "name") == 0) {
                        options->sort = TREE_SORT_NAME;
                    } else if (strcasecmp(value, "version") == 0) {
                        options->sort = TREE_SORT_VERSION;
                    } else if (strcasecmp(value, "size") == 0) {
                        options->sort = TREE_SORT_SIZE;
                    } else if (strcasecmp(value, "none") == 0) {
                        options->sort = TREE_SORT_NONE;
                        options->dirsfirst = false;
                        options->filesfirst = false;
                    } else {
                        fprintf(stderr, "tree: Sort type '%s' not valid, should be one of: name,version,size,none\n", value);
                        free(paths);
                        return false;
                    }
                    continue;
                }
                if (strncmp(argument, "--charset", 9) == 0
                    && (argument[9] == '\0' || argument[9] == '=')) {
                    if (!consume_long_value(argument, "--charset", &index, argc, argv, &value)) {
                        free(paths);
                        return false;
                    }
                    options->charset = value;
                    continue;
                }
                if (strncmp(argument, "--compress", 10) == 0
                    && (argument[10] == '\0' || argument[10] == '=')) {
                    if (!consume_long_value(argument, "--compress", &index, argc, argv, &value)) {
                        free(paths);
                        return false;
                    }
                    int compress = parse_count(value);
                    options->remove_space = compress < 0;
                    if (compress < 0) {
                        compress = -compress;
                    }
                    if (compress > 3) {
                        options->compress_indent = 0;
                        options->noindent = true;
                    } else {
                        options->compress_indent = compress > 0 ? compress - 1 : 0;
                    }
                    continue;
                }
                fprintf(stderr, "tree: Invalid argument `%s'.\n", argument);
                print_usage(stderr);
                free(paths);
                return false;
            }
            for (size_t letter = 1; argument[letter] != '\0'; ++letter) {
                char option = argument[letter];
                switch (option) {
                    case 'a':
                        option_flag(&options->all, toggle);
                        break;
                    case 'd':
                        option_flag(&options->dirs_only, toggle);
                        break;
                    case 'f':
                        option_flag(&options->full_path, toggle);
                        break;
                    case 'F':
                        option_flag(&options->type_suffix, toggle);
                        break;
                    case 's':
                        option_flag(&options->show_size, toggle);
                        break;
                    case 'h': {
                        bool value = option_flag(&options->human, toggle);
                        options->show_size = value;
                        break;
                    }
                    case 'i':
                        option_flag(&options->noindent, toggle);
                        break;
                    case 'p':
                    case 'u':
                    case 'g':
                        // Permissions and owner/group metadata are not modelled by wdos.
                        break;
                    case 'q':
                        option_flag(&options->question_nonprint, toggle);
                        break;
                    case 'N':
                        option_flag(&options->raw_nonprint, toggle);
                        break;
                    case 'Q':
                        option_flag(&options->quote, toggle);
                        break;
                    case 'r':
                        option_flag(&options->reverse, toggle);
                        break;
                    case 'v':
                        options->sort = TREE_SORT_VERSION;
                        break;
                    case 'U':
                        options->sort = TREE_SORT_NONE;
                        options->dirsfirst = false;
                        options->filesfirst = false;
                        break;
                    case 'C':
                        option_flag(&options->force_color, toggle);
                        break;
                    case 'n':
                        option_flag(&options->nocolor, toggle);
                        break;
                    case 'A':
                        options->charset = "ANSI";
                        break;
                    case 'S':
                        options->charset = "IBM437";
                        break;
                    case 'l':
                        option_flag(&options->follow_links, toggle);
                        break;
                    case 'x':
                        option_flag(&options->xdev, toggle);
                        break;
                    case 'L': {
                        const char *value = NULL;
                        if (argument[letter + 1] != '\0') {
                            value = argument + letter + 1;
                            letter = strlen(argument) - 1;
                        } else if (index + 1 < argc) {
                            index++;
                            value = argv[index];
                        } else {
                            fprintf(stderr, "tree: Missing argument to -L option.\n");
                            free(paths);
                            return false;
                        }
                        int level = parse_count(value);
                        if (level <= 0) {
                            fprintf(stderr, "tree: Invalid level, must be greater than 0.\n");
                            free(paths);
                            return false;
                        }
                        options->max_level = level;
                        break;
                    }
                    case 'P':
                    case 'I': {
                        const char *value = NULL;
                        if (argument[letter + 1] != '\0') {
                            value = argument + letter + 1;
                            letter = strlen(argument) - 1;
                        } else if (index + 1 < argc) {
                            index++;
                            value = argv[index];
                        } else {
                            fprintf(stderr, "tree: Missing argument to -%c option.\n", option);
                            free(paths);
                            return false;
                        }
                        tree_pattern_list_add(
                            option == 'P' ? &options->include_patterns : &options->exclude_patterns,
                            value
                        );
                        break;
                    }
                    case 'o': {
                        const char *value = NULL;
                        if (argument[letter + 1] != '\0') {
                            value = argument + letter + 1;
                            letter = strlen(argument) - 1;
                        } else if (index + 1 < argc) {
                            index++;
                            value = argv[index];
                        } else {
                            fprintf(stderr, "tree: Missing argument to -o option.\n");
                            free(paths);
                            return false;
                        }
                        options->output_file = value;
                        break;
                    }
                    default:
                        fprintf(stderr, "tree: Invalid argument -`%c'.\n", option);
                        print_usage(stderr);
                        free(paths);
                        return false;
                }
            }
            continue;
        }
        if (path_count + 1 >= path_capacity) {
            size_t capacity = path_capacity == 0 ? 4 : path_capacity * 2;
            paths = (const char **)tree_realloc(paths, capacity * sizeof(const char *));
            path_capacity = capacity;
        }
        paths[path_count++] = argument;
        continue;
    }

    if (options->du) {
        options->show_size = true;
    }
    if (options->dirs_only) {
        options->prune = false;
    }
    if (path_count == 0) {
        if (path_capacity < 2) {
            paths = (const char **)tree_realloc(paths, 2 * sizeof(const char *));
        }
        paths[0] = ".";
        paths[1] = NULL;
        path_count = 1;
    } else {
        if (path_count + 1 >= path_capacity) {
            paths = (const char **)tree_realloc(paths, (path_count + 1) * sizeof(const char *));
        }
        paths[path_count] = NULL;
    }
    *paths_out = paths;
    *path_count_out = path_count;
    return true;
}

void tree_options_free(TreeOptions *options) {
    tree_pattern_list_free(&options->include_patterns);
    tree_pattern_list_free(&options->exclude_patterns);
}
