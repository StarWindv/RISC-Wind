#include "tree.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum {
    COL_NORMAL = 0,
    COL_FILE,
    COL_DIR,
    COL_LINK,
    COL_FIFO,
    COL_DOOR,
    COL_BLK,
    COL_CHR,
    COL_ORPHAN,
    COL_SOCK,
    COL_SETUID,
    COL_SETGID,
    COL_STICKY_OTHER_WRITABLE,
    COL_OTHER_WRITABLE,
    COL_STICKY,
    COL_EXEC,
    COL_MISSING,
    COL_COUNT
};

typedef struct ColorExtension {
    char *extension;
    char *code;
    struct ColorExtension *next;
} ColorExtension;

static char *color_codes[COL_COUNT];
static char *color_left_code = NULL;
static char *color_right_code = NULL;
static char *color_end_code = NULL;
static ColorExtension *color_extensions = NULL;
static bool colors_enabled = false;

static const char *const default_codes[COL_COUNT] = {
    [COL_NORMAL] = "00",
    [COL_FILE] = "00",
    [COL_DIR] = "01;34",
    [COL_LINK] = "01;36",
    [COL_FIFO] = "40;33",
    [COL_DOOR] = NULL,
    [COL_BLK] = "40;33;01",
    [COL_CHR] = "40;33;01",
    [COL_ORPHAN] = "40;31;01",
    [COL_SOCK] = "01;35",
    [COL_SETUID] = NULL,
    [COL_SETGID] = NULL,
    [COL_STICKY_OTHER_WRITABLE] = NULL,
    [COL_OTHER_WRITABLE] = NULL,
    [COL_STICKY] = NULL,
    [COL_EXEC] = "01;32",
    [COL_MISSING] = NULL,
};

typedef struct DefaultExtension {
    const char *extension;
    const char *code;
} DefaultExtension;

static const DefaultExtension default_extensions[] = {
    { ".bat", "01;32" }, { ".BAT", "01;32" },
    { ".btm", "01;32" }, { ".BTM", "01;32" },
    { ".cmd", "01;32" }, { ".CMD", "01;32" },
    { ".com", "01;32" }, { ".COM", "01;32" },
    { ".dll", "01;32" }, { ".DLL", "01;32" },
    { ".exe", "01;32" }, { ".EXE", "01;32" },
    { ".arj", "01;31" }, { ".bz2", "01;31" },
    { ".deb", "01;31" }, { ".gz", "01;31" },
    { ".lzh", "01;31" }, { ".rpm", "01;31" },
    { ".tar", "01;31" }, { ".taz", "01;31" },
    { ".tb2", "01;31" }, { ".tbz2", "01;31" },
    { ".tbz", "01;31" }, { ".tgz", "01;31" },
    { ".tz2", "01;31" }, { ".z", "01;31" },
    { ".Z", "01;31" }, { ".zip", "01;31" },
    { ".ZIP", "01;31" }, { ".zoo", "01;31" },
    { ".asf", "01;35" }, { ".ASF", "01;35" },
    { ".avi", "01;35" }, { ".AVI", "01;35" },
    { ".bmp", "01;35" }, { ".BMP", "01;35" },
    { ".flac", "01;35" }, { ".FLAC", "01;35" },
    { ".gif", "01;35" }, { ".GIF", "01;35" },
    { ".jpg", "01;35" }, { ".JPG", "01;35" },
    { ".jpeg", "01;35" }, { ".JPEG", "01;35" },
    { ".m2a", "01;35" }, { ".M2a", "01;35" },
    { ".m2v", "01;35" }, { ".M2V", "01;35" },
    { ".mov", "01;35" }, { ".MOV", "01;35" },
    { ".mp3", "01;35" }, { ".MP3", "01;35" },
    { ".mpeg", "01;35" }, { ".MPEG", "01;35" },
    { ".mpg", "01;35" }, { ".MPG", "01;35" },
    { ".ogg", "01;35" }, { ".OGG", "01;35" },
    { ".ppm", "01;35" }, { ".rm", "01;35" },
    { ".RM", "01;35" }, { ".tga", "01;35" },
    { ".TGA", "01;35" }, { ".tif", "01;35" },
    { ".TIF", "01;35" }, { ".wav", "01;35" },
    { ".WAV", "01;35" }, { ".wmv", "01;35" },
    { ".WMV", "01;35" }, { ".xbm", "01;35" },
    { ".xpm", "01;35" },
};

static char *color_copy(const char *text) {
    size_t length = strlen(text);
    char *result = (char *)malloc(length + 1);
    if (result == NULL) {
        fprintf(stderr, "tree: virtual memory exhausted.\n");
        exit(1);
    }
    memcpy(result, text, length + 1);
    return result;
}

static void color_set(char **slot, const char *value) {
    free(*slot);
    *slot = value != NULL ? color_copy(value) : NULL;
}

static void color_add_extension(const char *extension, const char *code) {
    ColorExtension *item = (ColorExtension *)malloc(sizeof(*item));
    if (item == NULL) {
        fprintf(stderr, "tree: virtual memory exhausted.\n");
        exit(1);
    }
    item->extension = color_copy(extension);
    item->code = color_copy(code);
    item->next = color_extensions;
    color_extensions = item;
}

static void color_reset_defaults(void) {
    for (int index = 0; index < COL_COUNT; ++index) {
        color_set(&color_codes[index], default_codes[index]);
    }
    color_set(&color_left_code, "\033[");
    color_set(&color_right_code, "m");
    color_set(&color_end_code, "\033[0m");
    while (color_extensions != NULL) {
        ColorExtension *next = color_extensions->next;
        free(color_extensions->extension);
        free(color_extensions->code);
        free(color_extensions);
        color_extensions = next;
    }
    for (size_t index = 0; index < sizeof(default_extensions) / sizeof(default_extensions[0]); ++index) {
        color_add_extension(default_extensions[index].extension, default_extensions[index].code);
    }
}

static int color_keyword(const char *key) {
    if (strcmp(key, "no") == 0) return COL_NORMAL;
    if (strcmp(key, "fi") == 0) return COL_FILE;
    if (strcmp(key, "di") == 0) return COL_DIR;
    if (strcmp(key, "ln") == 0) return COL_LINK;
    if (strcmp(key, "pi") == 0) return COL_FIFO;
    if (strcmp(key, "do") == 0) return COL_DOOR;
    if (strcmp(key, "bd") == 0) return COL_BLK;
    if (strcmp(key, "cd") == 0) return COL_CHR;
    if (strcmp(key, "or") == 0) return COL_ORPHAN;
    if (strcmp(key, "so") == 0) return COL_SOCK;
    if (strcmp(key, "su") == 0) return COL_SETUID;
    if (strcmp(key, "sg") == 0) return COL_SETGID;
    if (strcmp(key, "tw") == 0) return COL_STICKY_OTHER_WRITABLE;
    if (strcmp(key, "ow") == 0) return COL_OTHER_WRITABLE;
    if (strcmp(key, "st") == 0) return COL_STICKY;
    if (strcmp(key, "ex") == 0) return COL_EXEC;
    if (strcmp(key, "mi") == 0) return COL_MISSING;
    if (strcmp(key, "rs") == 0) return COL_COUNT;
    return -1;
}

static void color_parse(const char *description) {
    char *storage = color_copy(description);
    char *cursor = storage;
    while (cursor != NULL && *cursor != '\0') {
        char *entry = cursor;
        char *separator = strchr(entry, ':');
        if (separator != NULL) {
            *separator = '\0';
            cursor = separator + 1;
        } else {
            cursor = NULL;
        }
        char *equals = strchr(entry, '=');
        if (equals == NULL) {
            continue;
        }
        *equals = '\0';
        char *key = entry;
        char *value = equals + 1;
        if (key[0] == '*') {
            color_add_extension(key + 1, value);
        } else if (strcmp(key, "lc") == 0) {
            color_set(&color_left_code, value);
        } else if (strcmp(key, "rc") == 0) {
            color_set(&color_right_code, value);
        } else if (strcmp(key, "ec") == 0) {
            color_set(&color_end_code, value);
        } else if (strcmp(key, "ln") == 0 && strcasecmp(value, "target") == 0) {
            color_set(&color_codes[COL_LINK], "01;36");
        } else {
            int index = color_keyword(key);
            if (index == COL_COUNT) {
                // "rs" resets attributes; the default end code already does this.
            } else if (index >= 0) {
                color_set(&color_codes[index], value);
            }
        }
    }
    free(storage);
}

bool tree_colors_init(const TreeOptions *options, bool stdout_is_tty) {
    color_reset_defaults();
    colors_enabled = false;

    const char *no_color = getenv("NO_COLOR");
    bool nocolor = options->nocolor || (no_color != NULL && no_color[0] != '\0');
    const char *force_env = getenv("CLICOLOR_FORCE");
    bool force = options->force_color || (!nocolor && force_env != NULL);
    const char *env_colors = getenv("TREE_COLORS");
    if (env_colors == NULL || env_colors[0] == '\0') {
        env_colors = getenv("LS_COLORS");
    }
    bool has_env_colors = env_colors != NULL && env_colors[0] != '\0';
    if (has_env_colors) {
        color_parse(env_colors);
    }
    bool clicolor = getenv("CLICOLOR") != NULL || has_env_colors;
    if (force) {
        colors_enabled = true;
    } else if (nocolor) {
        colors_enabled = false;
    } else if (clicolor || stdout_is_tty) {
        colors_enabled = stdout_is_tty;
    }
    return colors_enabled;
}

static void color_write(FILE *out, const char *code) {
    if (code == NULL) {
        return;
    }
    fputs(color_left_code != NULL ? color_left_code : "\033[", out);
    fputs(code, out);
    fputs(color_right_code != NULL ? color_right_code : "m", out);
}

static bool color_extension_match(FILE *out, const char *name) {
    size_t name_length = strlen(name);
    for (ColorExtension *extension = color_extensions;
         extension != NULL;
         extension = extension->next) {
        size_t extension_length = strlen(extension->extension);
        const char *candidate = name_length > extension_length
            ? name + (name_length - extension_length)
            : name;
        if (strcmp(candidate, extension->extension) == 0) {
            color_write(out, extension->code);
            return true;
        }
    }
    return false;
}

bool tree_color_begin(FILE *out, uint32_t mode, const char *name, bool orphan, bool islink) {
    if (!colors_enabled) {
        return false;
    }
    if (orphan) {
        if (islink && color_codes[COL_MISSING] != NULL) {
            color_write(out, color_codes[COL_MISSING]);
            return true;
        }
        if (!islink && color_codes[COL_ORPHAN] != NULL) {
            color_write(out, color_codes[COL_ORPHAN]);
            return true;
        }
    }
    uint32_t type = mode & 0xF000U;
    int index = COL_NORMAL;
    switch (type) {
        case 0x1000U: // FIFO
            index = COL_FIFO;
            break;
        case 0x2000U: // character device
            index = COL_CHR;
            break;
        case 0x4000U: // directory
            if ((mode & 0x200U) != 0) {
                if ((mode & 0x2U) != 0) {
                    if (color_codes[COL_STICKY_OTHER_WRITABLE] != NULL) {
                        index = COL_STICKY_OTHER_WRITABLE;
                        break;
                    }
                } else if (color_codes[COL_STICKY] != NULL) {
                    index = COL_STICKY;
                    break;
                }
            }
            if ((mode & 0x2U) != 0 && color_codes[COL_OTHER_WRITABLE] != NULL) {
                index = COL_OTHER_WRITABLE;
            } else {
                index = COL_DIR;
            }
            break;
        case 0x6000U: // block device
            index = COL_BLK;
            break;
        case 0xA000U: // symbolic link
            index = COL_LINK;
            break;
        case 0xC000U: // socket
            index = COL_SOCK;
            break;
        case 0x8000U: // regular file
            if ((mode & 0x800U) != 0 && color_codes[COL_SETUID] != NULL) {
                index = COL_SETUID;
            } else if ((mode & 0x400U) != 0 && color_codes[COL_SETGID] != NULL) {
                index = COL_SETGID;
            } else if ((mode & 0x49U) != 0 && color_codes[COL_EXEC] != NULL) {
                index = COL_EXEC;
            } else if (color_extension_match(out, name)) {
                return true;
            } else {
                index = COL_FILE;
            }
            break;
        default:
            index = COL_NORMAL;
            break;
    }
    if (color_codes[index] == NULL) {
        return false;
    }
    color_write(out, color_codes[index]);
    return true;
}

void tree_color_end(FILE *out) {
    if (!colors_enabled) {
        return;
    }
    if (color_end_code != NULL) {
        fputs(color_end_code, out);
    }
}

void tree_colors_free(void) {
    color_set(&color_left_code, NULL);
    color_set(&color_right_code, NULL);
    color_set(&color_end_code, NULL);
    for (int index = 0; index < COL_COUNT; ++index) {
        color_set(&color_codes[index], NULL);
    }
    while (color_extensions != NULL) {
        ColorExtension *next = color_extensions->next;
        free(color_extensions->extension);
        free(color_extensions->code);
        free(color_extensions);
        color_extensions = next;
    }
    colors_enabled = false;
}
