#include "wdos.h"
#include "wdos_lib.h"
#include "wdos_commands.h"

static uint8_t wdos_io_buffer[4096];

static void command_usage(WdosShell *shell, const char *usage) {
    wdos_output_puts(&shell->output, "usage: ");
    wdos_output_puts(&shell->output, usage);
    wdos_output_putc(&shell->output, '\n');
}

static const char *mode_type_char(uint32_t mode) {
    switch (mode & EXT2_MODE_TYPE_MASK) {
        case EXT2_MODE_DIR:
            return "directory";
        case EXT2_MODE_FILE:
            return "file";
        case EXT2_MODE_SYMLINK:
            return "symlink";
        default:
            return "other";
    }
}

static void print_entry_line(WdosShell *shell, const char *name, const Ext2Stat *stat) {
    char digits[24];
    WdosBuffer digit_buffer;
    wdos_buffer_init(&digit_buffer, digits, sizeof(digits));
    uint64_t size = stat != NULL ? stat->size : 0;
    wdos_buffer_append_uint(&digit_buffer, size);
    char line[WDOS_PATH_MAX + 96];
    WdosBuffer buffer;
    wdos_buffer_init(&buffer, line, sizeof(line));
    char type = '?';
    if (stat != NULL) {
        uint32_t type_bits = stat->mode & EXT2_MODE_TYPE_MASK;
        type = type_bits == EXT2_MODE_DIR ? 'd' : (type_bits == EXT2_MODE_SYMLINK ? 'l' : '-');
    }
    wdos_buffer_append_char(&buffer, type);
    wdos_buffer_append_char(&buffer, ' ');
    if (digit_buffer.length < 10) {
        wdos_buffer_append_pad(&buffer, ' ', 10 - digit_buffer.length);
    }
    wdos_buffer_append_bytes(&buffer, digits, digit_buffer.length);
    wdos_buffer_append_char(&buffer, ' ');
    wdos_buffer_append_str(&buffer, name);
    wdos_buffer_append_char(&buffer, '\n');
    wdos_output_write(&shell->output, buffer.data, buffer.length);
}

typedef struct LsContext {
    WdosShell *shell;
} LsContext;

static int ls_visitor(const char *name, uint8_t file_type, uint32_t inode, void *context) {
    (void)file_type;
    LsContext *ls = (LsContext *)context;
    if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) {
        return 0;
    }
    Ext2Stat stat;
    int result = ext2_get_stat(ls->shell->volume, inode, &stat);
    print_entry_line(ls->shell, name, result == EXT2_OK ? &stat : NULL);
    return 0;
}

int wdos_cmd_ls(WdosShell *shell, int argc, char **argv) {
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    const char *target = argc > 1 ? argv[1] : ".";
    char normalized[WDOS_PATH_MAX];
    uint32_t inode = 0;
    int result = wdos_shell_resolve(shell, target, normalized, sizeof(normalized), &inode);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "ls", target, result);
        return 1;
    }
    Ext2Stat stat;
    result = ext2_get_stat(shell->volume, inode, &stat);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "ls", target, result);
        return 1;
    }
    if ((stat.mode & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
        print_entry_line(shell, wdos_path_basename(normalized), &stat);
        return 0;
    }
    LsContext context;
    context.shell = shell;
    result = ext2_read_dir(shell->volume, inode, ls_visitor, &context);
    if (result != EXT2_OK && result != EXT2_ERR_NOENT) {
        wdos_shell_error(shell, "ls", target, result);
        return 1;
    }
    return 0;
}

int wdos_cmd_cd(WdosShell *shell, int argc, char **argv) {
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    const char *target = argc > 1 ? argv[1] : "/";
    char normalized[WDOS_PATH_MAX];
    uint32_t inode = 0;
    int result = wdos_shell_resolve(shell, target, normalized, sizeof(normalized), &inode);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "cd", target, result);
        return 1;
    }
    Ext2Stat stat;
    result = ext2_get_stat(shell->volume, inode, &stat);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "cd", target, result);
        return 1;
    }
    if ((stat.mode & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
        wdos_shell_error(shell, "cd", target, EXT2_ERR_NOTDIR);
        return 1;
    }
    shell->cwd_inode = inode;
    wdos_strcpy(shell->cwd_path, normalized);
    return 0;
}

int wdos_cmd_pwd(WdosShell *shell, int argc, char **argv) {
    (void)argc;
    (void)argv;
    wdos_output_puts(&shell->output, shell->cwd_path);
    wdos_output_putc(&shell->output, '\n');
    return 0;
}

static int make_directories(WdosShell *shell, const char *normalized) {
    size_t length = wdos_strlen(normalized);
    if (length < 2) {
        return EXT2_OK;
    }
    char prefix[WDOS_PATH_MAX];
    size_t prefix_length = 0;
    uint32_t parent_inode = EXT2_ROOT_INODE;
    size_t position = 1;
    while (position < length) {
        while (position < length && normalized[position] == '/') {
            position++;
        }
        if (position >= length) {
            break;
        }
        size_t start = position;
        while (position < length && normalized[position] != '/') {
            position++;
        }
        size_t component_length = position - start;
        if (prefix_length + 1 + component_length >= sizeof(prefix)) {
            return EXT2_ERR_NAMETOOLONG;
        }
        prefix[prefix_length++] = '/';
        for (size_t index = 0; index < component_length; index++) {
            prefix[prefix_length + index] = normalized[start + index];
        }
        prefix_length += component_length;
        prefix[prefix_length] = '\0';
        uint32_t inode = 0;
        int result = ext2_resolve(shell->volume, EXT2_ROOT_INODE, prefix, &inode);
        if (result == EXT2_ERR_NOENT) {
            char component[WDOS_PATH_MAX];
            for (size_t index = 0; index < component_length; index++) {
                component[index] = normalized[start + index];
            }
            component[component_length] = '\0';
            result = ext2_mkdir(shell->volume, parent_inode, component, &inode);
            if (result != EXT2_OK) {
                return result;
            }
        } else if (result == EXT2_OK) {
            Ext2Stat stat;
            result = ext2_get_stat(shell->volume, inode, &stat);
            if (result != EXT2_OK) {
                return result;
            }
            if ((stat.mode & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
                return EXT2_ERR_NOTDIR;
            }
        } else {
            return result;
        }
        parent_inode = inode;
    }
    return EXT2_OK;
}

int wdos_cmd_mkdir(WdosShell *shell, int argc, char **argv) {
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    bool parents = false;
    int index = 1;
    if (index < argc && wdos_streq(argv[index], "-p")) {
        parents = true;
        index++;
    }
    if (index >= argc) {
        command_usage(shell, "mkdir [-p] <path>...");
        return 1;
    }
    int status = 0;
    for (; index < argc; index++) {
        char normalized[WDOS_PATH_MAX];
        if (!wdos_path_normalize(shell->cwd_path, argv[index], normalized, sizeof(normalized))) {
            wdos_shell_error(shell, "mkdir", argv[index], EXT2_ERR_NAMETOOLONG);
            status = 1;
            continue;
        }
        int result = EXT2_OK;
        if (parents) {
            result = make_directories(shell, normalized);
        } else {
            char parent[WDOS_PATH_MAX];
            char leaf[WDOS_PATH_MAX];
            if (!wdos_path_split_parent(normalized, parent, sizeof(parent), leaf, sizeof(leaf))) {
                result = EXT2_ERR_INVALID;
            } else {
                uint32_t parent_inode = 0;
                result = ext2_resolve(shell->volume, EXT2_ROOT_INODE, parent, &parent_inode);
                if (result == EXT2_OK) {
                    Ext2Stat stat;
                    result = ext2_get_stat(shell->volume, parent_inode, &stat);
                    if (result == EXT2_OK && (stat.mode & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
                        result = EXT2_ERR_NOTDIR;
                    }
                }
                if (result == EXT2_OK) {
                    result = ext2_mkdir(shell->volume, parent_inode, leaf, NULL);
                }
            }
        }
        if (result != EXT2_OK) {
            wdos_shell_error(shell, "mkdir", argv[index], result);
            status = 1;
        }
    }
    return status;
}

int wdos_cmd_rmdir(WdosShell *shell, int argc, char **argv) {
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    if (argc < 2) {
        command_usage(shell, "rmdir <path>");
        return 1;
    }
    int status = 0;
    for (int index = 1; index < argc; index++) {
        char normalized[WDOS_PATH_MAX];
        if (!wdos_path_normalize(shell->cwd_path, argv[index], normalized, sizeof(normalized))) {
            wdos_shell_error(shell, "rmdir", argv[index], EXT2_ERR_NAMETOOLONG);
            status = 1;
            continue;
        }
        char parent[WDOS_PATH_MAX];
        char leaf[WDOS_PATH_MAX];
        if (!wdos_path_split_parent(normalized, parent, sizeof(parent), leaf, sizeof(leaf))) {
            wdos_shell_error(shell, "rmdir", argv[index], EXT2_ERR_INVALID);
            status = 1;
            continue;
        }
        uint32_t parent_inode = 0;
        int result = ext2_resolve(shell->volume, EXT2_ROOT_INODE, parent, &parent_inode);
        if (result == EXT2_OK) {
            result = ext2_rmdir(shell->volume, parent_inode, leaf);
        }
        if (result != EXT2_OK) {
            wdos_shell_error(shell, "rmdir", argv[index], result);
            status = 1;
        }
    }
    return status;
}

typedef struct FirstChildInfo {
    char name[WDOS_PATH_MAX];
    bool found;
} FirstChildInfo;

static int first_child_visitor(const char *name, uint8_t file_type, uint32_t inode, void *context) {
    (void)file_type;
    (void)inode;
    if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) {
        return 0;
    }
    FirstChildInfo *info = (FirstChildInfo *)context;
    wdos_strcpy(info->name, name);
    info->found = true;
    return 1;
}

static int remove_directory_tree(WdosShell *shell, uint32_t directory_inode, int depth) {
    if (depth > 32) {
        return EXT2_ERR_RANGE;
    }
    for (;;) {
        FirstChildInfo info;
        info.name[0] = '\0';
        info.found = false;
        int result = ext2_read_dir(shell->volume, directory_inode, first_child_visitor, &info);
        if (result != EXT2_OK && result != 1) {
            return result;
        }
        if (!info.found) {
            return EXT2_OK;
        }
        uint32_t child_inode = 0;
        uint8_t child_type = 0;
        result = ext2_find_child(shell->volume, directory_inode, info.name, &child_inode, &child_type);
        if (result != EXT2_OK) {
            return result;
        }
        Ext2Stat stat;
        result = ext2_get_stat(shell->volume, child_inode, &stat);
        if (result != EXT2_OK) {
            return result;
        }
        if ((stat.mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR) {
            result = remove_directory_tree(shell, child_inode, depth + 1);
            if (result != EXT2_OK) {
                return result;
            }
            result = ext2_rmdir(shell->volume, directory_inode, info.name);
        } else {
            result = ext2_delete_file(shell->volume, directory_inode, info.name);
        }
        if (result != EXT2_OK) {
            return result;
        }
    }
}

int wdos_cmd_rm(WdosShell *shell, int argc, char **argv) {
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    bool recursive = false;
    int index = 1;
    if (index < argc && (wdos_streq(argv[index], "-r") || wdos_streq(argv[index], "-rf"))) {
        recursive = true;
        index++;
    }
    if (index >= argc) {
        command_usage(shell, "rm [-r] <path>...");
        return 1;
    }
    int status = 0;
    for (; index < argc; index++) {
        char normalized[WDOS_PATH_MAX];
        if (!wdos_path_normalize(shell->cwd_path, argv[index], normalized, sizeof(normalized))) {
            wdos_shell_error(shell, "rm", argv[index], EXT2_ERR_NAMETOOLONG);
            status = 1;
            continue;
        }
        uint32_t inode = 0;
        int result = ext2_resolve(shell->volume, EXT2_ROOT_INODE, normalized, &inode);
        if (result != EXT2_OK) {
            wdos_shell_error(shell, "rm", argv[index], result);
            status = 1;
            continue;
        }
        char parent[WDOS_PATH_MAX];
        char leaf[WDOS_PATH_MAX];
        if (!wdos_path_split_parent(normalized, parent, sizeof(parent), leaf, sizeof(leaf))) {
            wdos_shell_error(shell, "rm", argv[index], EXT2_ERR_INVALID);
            status = 1;
            continue;
        }
        Ext2Stat stat;
        result = ext2_get_stat(shell->volume, inode, &stat);
        if (result != EXT2_OK) {
            wdos_shell_error(shell, "rm", argv[index], result);
            status = 1;
            continue;
        }
        if ((stat.mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR) {
            if (!recursive) {
                wdos_shell_error(shell, "rm", argv[index], EXT2_ERR_ISDIR);
                status = 1;
                continue;
            }
            result = remove_directory_tree(shell, inode, 0);
            if (result == EXT2_OK) {
                uint32_t parent_inode = 0;
                result = ext2_resolve(shell->volume, EXT2_ROOT_INODE, parent, &parent_inode);
                if (result == EXT2_OK) {
                    result = ext2_rmdir(shell->volume, parent_inode, leaf);
                }
            }
        } else {
            uint32_t parent_inode = 0;
            result = ext2_resolve(shell->volume, EXT2_ROOT_INODE, parent, &parent_inode);
            if (result == EXT2_OK) {
                result = ext2_delete_file(shell->volume, parent_inode, leaf);
            }
        }
        if (result != EXT2_OK) {
            wdos_shell_error(shell, "rm", argv[index], result);
            status = 1;
        }
    }
    return status;
}

static int build_child_path(const char *directory, const char *name, char *out, size_t capacity) {
    size_t directory_length = wdos_strlen(directory);
    size_t name_length = wdos_strlen(name);
    if (directory_length + name_length + 2 >= capacity) {
        return EXT2_ERR_NAMETOOLONG;
    }
    size_t length = 0;
    for (size_t index = 0; index < directory_length; index++) {
        out[length++] = directory[index];
    }
    if (length == 0 || out[length - 1] != '/') {
        out[length++] = '/';
    }
    for (size_t index = 0; index < name_length; index++) {
        out[length++] = name[index];
    }
    out[length] = '\0';
    return EXT2_OK;
}

int wdos_cmd_mv(WdosShell *shell, int argc, char **argv) {
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    if (argc < 3) {
        command_usage(shell, "mv <src> <dst>");
        return 1;
    }
    char source_path[WDOS_PATH_MAX];
    char destination_path[WDOS_PATH_MAX];
    if (!wdos_path_normalize(shell->cwd_path, argv[1], source_path, sizeof(source_path))
        || !wdos_path_normalize(shell->cwd_path, argv[2], destination_path, sizeof(destination_path))) {
        wdos_shell_error(shell, "mv", argv[1], EXT2_ERR_NAMETOOLONG);
        return 1;
    }
    if (wdos_streq(source_path, destination_path)) {
        return 0;
    }
    char source_parent_path[WDOS_PATH_MAX];
    char source_name[WDOS_PATH_MAX];
    if (!wdos_path_split_parent(source_path, source_parent_path, sizeof(source_parent_path), source_name, sizeof(source_name))) {
        wdos_shell_error(shell, "mv", argv[1], EXT2_ERR_INVALID);
        return 1;
    }
    uint32_t source_inode = 0;
    int result = ext2_resolve(shell->volume, EXT2_ROOT_INODE, source_path, &source_inode);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "mv", argv[1], result);
        return 1;
    }
    uint32_t source_parent = 0;
    result = ext2_resolve(shell->volume, EXT2_ROOT_INODE, source_parent_path, &source_parent);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "mv", argv[1], result);
        return 1;
    }

    char new_parent_path[WDOS_PATH_MAX];
    char new_name[WDOS_PATH_MAX];
    uint32_t destination_inode = 0;
    int destination_result = ext2_resolve(shell->volume, EXT2_ROOT_INODE, destination_path, &destination_inode);
    if (destination_result == EXT2_OK) {
        Ext2Stat destination_stat;
        result = ext2_get_stat(shell->volume, destination_inode, &destination_stat);
        if (result != EXT2_OK) {
            wdos_shell_error(shell, "mv", argv[2], result);
            return 1;
        }
        if ((destination_stat.mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR) {
            wdos_strcpy(new_parent_path, destination_path);
            wdos_strcpy(new_name, source_name);
        } else {
            if (!wdos_path_split_parent(destination_path, new_parent_path, sizeof(new_parent_path), new_name, sizeof(new_name))) {
                wdos_shell_error(shell, "mv", argv[2], EXT2_ERR_INVALID);
                return 1;
            }
        }
    } else if (destination_result == EXT2_ERR_NOENT) {
        if (!wdos_path_split_parent(destination_path, new_parent_path, sizeof(new_parent_path), new_name, sizeof(new_name))) {
            wdos_shell_error(shell, "mv", argv[2], EXT2_ERR_INVALID);
            return 1;
        }
    } else {
        wdos_shell_error(shell, "mv", argv[2], destination_result);
        return 1;
    }
    uint32_t new_parent = 0;
    result = ext2_resolve(shell->volume, EXT2_ROOT_INODE, new_parent_path, &new_parent);
    if (result == EXT2_OK) {
        Ext2Stat parent_stat;
        result = ext2_get_stat(shell->volume, new_parent, &parent_stat);
        if (result == EXT2_OK && (parent_stat.mode & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
            result = EXT2_ERR_NOTDIR;
        }
    }
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "mv", argv[2], result);
        return 1;
    }
    result = ext2_rename(shell->volume, source_parent, source_name, new_parent, new_name);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "mv", argv[1], result);
        return 1;
    }
    return 0;
}

int wdos_cmd_cp(WdosShell *shell, int argc, char **argv) {
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    if (argc < 3) {
        command_usage(shell, "cp <src> <dst>");
        return 1;
    }
    char source_path[WDOS_PATH_MAX];
    char destination_path[WDOS_PATH_MAX];
    if (!wdos_path_normalize(shell->cwd_path, argv[1], source_path, sizeof(source_path))
        || !wdos_path_normalize(shell->cwd_path, argv[2], destination_path, sizeof(destination_path))) {
        wdos_shell_error(shell, "cp", argv[1], EXT2_ERR_NAMETOOLONG);
        return 1;
    }
    uint32_t source_inode = 0;
    int result = ext2_resolve(shell->volume, EXT2_ROOT_INODE, source_path, &source_inode);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "cp", argv[1], result);
        return 1;
    }
    Ext2Stat source_stat;
    result = ext2_get_stat(shell->volume, source_inode, &source_stat);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "cp", argv[1], result);
        return 1;
    }
    if ((source_stat.mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR) {
        wdos_shell_error(shell, "cp", argv[1], EXT2_ERR_ISDIR);
        return 1;
    }
    char target_path[WDOS_PATH_MAX];
    uint32_t destination_inode = 0;
    int destination_result = ext2_resolve(shell->volume, EXT2_ROOT_INODE, destination_path, &destination_inode);
    if (destination_result == EXT2_OK) {
        Ext2Stat destination_stat;
        result = ext2_get_stat(shell->volume, destination_inode, &destination_stat);
        if (result != EXT2_OK) {
            wdos_shell_error(shell, "cp", argv[2], result);
            return 1;
        }
        if ((destination_stat.mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR) {
            result = build_child_path(destination_path, wdos_path_basename(source_path), target_path, sizeof(target_path));
            if (result != EXT2_OK) {
                wdos_shell_error(shell, "cp", argv[2], result);
                return 1;
            }
        } else {
            if (destination_inode == source_inode) {
                wdos_shell_error(shell, "cp", argv[2], EXT2_ERR_INVALID);
                return 1;
            }
            wdos_strcpy(target_path, destination_path);
        }
    } else if (destination_result == EXT2_ERR_NOENT) {
        wdos_strcpy(target_path, destination_path);
    } else {
        wdos_shell_error(shell, "cp", argv[2], destination_result);
        return 1;
    }
    if (wdos_streq(target_path, source_path)) {
        wdos_shell_error(shell, "cp", argv[2], EXT2_ERR_INVALID);
        return 1;
    }
    Ext2File source_file;
    result = ext2_open(shell->volume, source_inode, &source_file);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "cp", argv[1], result);
        return 1;
    }
    Ext2File destination_file;
    uint64_t destination_offset = 0;
    result = wdos_shell_open_write_path(shell, target_path, false, &destination_file, &destination_offset);
    if (result != EXT2_OK) {
        ext2_close(&source_file);
        wdos_shell_error(shell, "cp", argv[2], result);
        return 1;
    }
    uint64_t source_size = ext2_file_size(&source_file);
    uint64_t source_offset = 0;
    bool ok = true;
    while (source_offset < source_size) {
        uint64_t remaining = source_size - source_offset;
        uint64_t chunk = remaining > sizeof(wdos_io_buffer) ? sizeof(wdos_io_buffer) : remaining;
        uint64_t read_bytes = 0;
        result = ext2_file_read(&source_file, source_offset, wdos_io_buffer, chunk, &read_bytes);
        if (result != EXT2_OK || read_bytes != chunk) {
            ok = false;
            break;
        }
        uint64_t written = 0;
        result = ext2_file_write(&destination_file, destination_offset, wdos_io_buffer, chunk, &written);
        if (result != EXT2_OK || written != chunk) {
            ok = false;
            break;
        }
        source_offset += chunk;
        destination_offset += written;
    }
    int source_close = ext2_close(&source_file);
    int destination_close = ext2_close(&destination_file);
    if (!ok) {
        wdos_shell_error(shell, "cp", argv[2], result != EXT2_OK ? result : EXT2_ERR_IO);
        return 1;
    }
    if (source_close != EXT2_OK || destination_close != EXT2_OK) {
        wdos_shell_error(shell, "cp", argv[2], EXT2_ERR_IO);
        return 1;
    }
    return 0;
}

int wdos_cmd_cat(WdosShell *shell, int argc, char **argv) {
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    if (argc < 2) {
        command_usage(shell, "cat <file>...");
        return 1;
    }
    int status = 0;
    for (int index = 1; index < argc; index++) {
        char normalized[WDOS_PATH_MAX];
        uint32_t inode = 0;
        int result = wdos_shell_resolve(shell, argv[index], normalized, sizeof(normalized), &inode);
        if (result != EXT2_OK) {
            wdos_shell_error(shell, "cat", argv[index], result);
            status = 1;
            continue;
        }
        Ext2Stat stat;
        result = ext2_get_stat(shell->volume, inode, &stat);
        if (result != EXT2_OK) {
            wdos_shell_error(shell, "cat", argv[index], result);
            status = 1;
            continue;
        }
        if ((stat.mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR) {
            wdos_shell_error(shell, "cat", argv[index], EXT2_ERR_ISDIR);
            status = 1;
            continue;
        }
        Ext2File file;
        result = ext2_open(shell->volume, inode, &file);
        if (result != EXT2_OK) {
            wdos_shell_error(shell, "cat", argv[index], result);
            status = 1;
            continue;
        }
        uint64_t size = ext2_file_size(&file);
        uint64_t offset = 0;
        while (offset < size) {
            uint64_t remaining = size - offset;
            uint64_t chunk = remaining > sizeof(wdos_io_buffer) ? sizeof(wdos_io_buffer) : remaining;
            uint64_t read_bytes = 0;
            result = ext2_file_read(&file, offset, wdos_io_buffer, chunk, &read_bytes);
            if (result != EXT2_OK || read_bytes != chunk) {
                wdos_shell_error(shell, "cat", argv[index], result != EXT2_OK ? result : EXT2_ERR_IO);
                status = 1;
                break;
            }
            wdos_output_write(&shell->output, (const char *)wdos_io_buffer, chunk);
            offset += chunk;
        }
        ext2_close(&file);
    }
    return status;
}

int wdos_cmd_write(WdosShell *shell, int argc, char **argv) {
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    bool append = false;
    int index = 1;
    if (index < argc && wdos_streq(argv[index], "-a")) {
        append = true;
        index++;
    }
    if (index + 1 != argc) {
        command_usage(shell, "write [-a] <file>");
        return 1;
    }
    char normalized[WDOS_PATH_MAX];
    if (!wdos_path_normalize(shell->cwd_path, argv[index], normalized, sizeof(normalized))) {
        wdos_shell_error(shell, "write", argv[index], EXT2_ERR_NAMETOOLONG);
        return 1;
    }
    Ext2File file;
    uint64_t offset = 0;
    int result = wdos_shell_open_write_path(shell, normalized, append, &file, &offset);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "write", argv[index], result);
        return 1;
    }
    wdos_console_puts("write: enter text, finish with a line containing only '.'\n");
    bool failed = false;
    for (;;) {
        char line[WDOS_LINE_MAX];
        int length = wdos_readline_simple(line, sizeof(line), "| ");
        if (length < 0) {
            break;
        }
        if (length == 1 && line[0] == '.') {
            break;
        }
        line[length] = '\n';
        uint64_t written = 0;
        result = ext2_file_write(&file, offset, line, (uint64_t)length + 1U, &written);
        if (result != EXT2_OK || written != (uint64_t)length + 1U) {
            failed = true;
            break;
        }
        offset += written;
    }
    int close_result = ext2_close(&file);
    if (failed || close_result != EXT2_OK) {
        wdos_shell_error(shell, "write", argv[index], failed ? result : close_result);
        return 1;
    }
    return 0;
}

int wdos_cmd_stat(WdosShell *shell, int argc, char **argv) {
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    if (argc < 2) {
        command_usage(shell, "stat <path>");
        return 1;
    }
    char normalized[WDOS_PATH_MAX];
    uint32_t inode = 0;
    int result = wdos_shell_resolve(shell, argv[1], normalized, sizeof(normalized), &inode);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "stat", argv[1], result);
        return 1;
    }
    Ext2Stat stat;
    result = ext2_get_stat(shell->volume, inode, &stat);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "stat", argv[1], result);
        return 1;
    }
    char line[WDOS_PATH_MAX + 256];
    WdosBuffer buffer;
    wdos_buffer_init(&buffer, line, sizeof(line));
    wdos_buffer_append_str(&buffer, "path:  ");
    wdos_buffer_append_str(&buffer, normalized);
    wdos_buffer_append_char(&buffer, '\n');
    wdos_buffer_append_str(&buffer, "inode: ");
    wdos_buffer_append_uint(&buffer, stat.inode);
    wdos_buffer_append_char(&buffer, '\n');
    wdos_buffer_append_str(&buffer, "type:  ");
    wdos_buffer_append_str(&buffer, mode_type_char(stat.mode));
    wdos_buffer_append_char(&buffer, '\n');
    wdos_buffer_append_str(&buffer, "mode:  0x");
    wdos_buffer_append_hex(&buffer, stat.mode & 0xFFFFU, 4);
    wdos_buffer_append_char(&buffer, '\n');
    wdos_buffer_append_str(&buffer, "size:  ");
    wdos_buffer_append_uint(&buffer, stat.size);
    wdos_buffer_append_str(&buffer, " bytes\n");
    wdos_buffer_append_str(&buffer, "links: ");
    wdos_buffer_append_uint(&buffer, stat.links_count);
    wdos_buffer_append_char(&buffer, '\n');
    wdos_buffer_append_str(&buffer, "blocks:");
    wdos_buffer_append_uint(&buffer, stat.blocks_bytes);
    wdos_buffer_append_str(&buffer, " bytes\n");
    wdos_buffer_append_str(&buffer, "atime: ");
    wdos_buffer_append_uint(&buffer, stat.atime);
    wdos_buffer_append_char(&buffer, '\n');
    wdos_buffer_append_str(&buffer, "mtime: ");
    wdos_buffer_append_uint(&buffer, stat.mtime);
    wdos_buffer_append_char(&buffer, '\n');
    wdos_buffer_append_str(&buffer, "ctime: ");
    wdos_buffer_append_uint(&buffer, stat.ctime);
    wdos_buffer_append_char(&buffer, '\n');
    wdos_output_write(&shell->output, buffer.data, buffer.length);
    return 0;
}

int wdos_cmd_df(WdosShell *shell, int argc, char **argv) {
    (void)argc;
    (void)argv;
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    Ext2Info info;
    ext2_get_info(shell->volume, &info);
    uint64_t used_blocks = info.total_blocks - info.free_blocks;
    char line[WDOS_PATH_MAX + 128];
    WdosBuffer buffer;
    wdos_buffer_init(&buffer, line, sizeof(line));
    wdos_buffer_append_str(&buffer, "volume \"");
    wdos_buffer_append_str(&buffer, info.volume_name);
    wdos_buffer_append_str(&buffer, "\"  block size ");
    wdos_buffer_append_uint(&buffer, info.block_size);
    wdos_buffer_append_char(&buffer, '\n');
    wdos_buffer_append_str(&buffer, "blocks  total ");
    wdos_buffer_append_uint(&buffer, info.total_blocks);
    wdos_buffer_append_str(&buffer, "  free ");
    wdos_buffer_append_uint(&buffer, info.free_blocks);
    wdos_buffer_append_str(&buffer, "  used ");
    wdos_buffer_append_uint(&buffer, used_blocks);
    wdos_buffer_append_char(&buffer, '\n');
    wdos_buffer_append_str(&buffer, "inodes  total ");
    wdos_buffer_append_uint(&buffer, info.total_inodes);
    wdos_buffer_append_str(&buffer, "  free ");
    wdos_buffer_append_uint(&buffer, info.free_inodes);
    wdos_buffer_append_char(&buffer, '\n');
    wdos_buffer_append_str(&buffer, "memory  ");
    wdos_buffer_append_uint(&buffer, shell->memory_size);
    wdos_buffer_append_str(&buffer, " bytes\n");
    wdos_output_write(&shell->output, buffer.data, buffer.length);
    return 0;
}

int wdos_cmd_format(WdosShell *shell, int argc, char **argv) {
    if (shell->volume_block_count == 0) {
        wdos_output_puts(&shell->output, "format: no disk volume available\n");
        return 1;
    }
    if (shell->volume_block_count > 0xFFFFFFFFULL) {
        wdos_output_puts(&shell->output, "format: volume is too large for ext2\n");
        return 1;
    }
    const char *label = NULL;
    bool assume_yes = false;
    for (int index = 1; index < argc; index++) {
        if (wdos_streq(argv[index], "-y")) {
            assume_yes = true;
        } else if (label == NULL) {
            label = argv[index];
        } else {
            command_usage(shell, "format [-y] [label]");
            return 1;
        }
    }
    if (!assume_yes) {
        wdos_console_puts("format: erase the volume and create a new ext2 filesystem? (y/N) ");
        char answer[8];
        int length = wdos_readline_simple(answer, sizeof(answer), NULL);
        if (length <= 0 || (answer[0] != 'y' && answer[0] != 'Y')) {
            wdos_console_puts("format: cancelled\n");
            return 0;
        }
    }

    Ext2FormatOptions options;
    wdos_memset(&options, 0, sizeof(options));
    options.first_block = shell->volume_start_block;
    options.block_count = shell->volume_block_count;
    options.volume_name = label != NULL ? label : "wdos";
    int result = ext2_format(&shell->device, &options);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "format", NULL, result);
        return 1;
    }
    shell->volume_mounted = false;
    result = ext2_mount(shell->volume, &shell->device, shell->volume_start_block);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "format", "mount", result);
        return 1;
    }
    shell->volume_mounted = true;
    shell->cwd_inode = EXT2_ROOT_INODE;
    wdos_strcpy(shell->cwd_path, "/");
    char line[160];
    WdosBuffer buffer;
    wdos_buffer_init(&buffer, line, sizeof(line));
    wdos_buffer_append_str(&buffer, "format: created ext2 volume (");
    wdos_buffer_append_uint(&buffer, shell->volume_block_count);
    wdos_buffer_append_str(&buffer, " blocks of 4096 bytes)\n");
    wdos_output_write(&shell->output, buffer.data, buffer.length);
    return 0;
}

int wdos_cmd_fsck(WdosShell *shell, int argc, char **argv) {
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    bool repair = false;
    for (int index = 1; index < argc; index++) {
        if (wdos_streq(argv[index], "-r")) {
            repair = true;
        } else {
            command_usage(shell, "fsck [-r]");
            return 1;
        }
    }
    Ext2CheckReport report;
    int result = ext2_check(shell->volume, repair, &report);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "fsck", NULL, result);
        return 1;
    }
    char line[256];
    WdosBuffer buffer;
    wdos_buffer_init(&buffer, line, sizeof(line));
    wdos_buffer_append_str(&buffer, "fsck: ");
    wdos_buffer_append_uint(&buffer, report.errors);
    wdos_buffer_append_str(&buffer, " error(s), ");
    wdos_buffer_append_uint(&buffer, report.repaired);
    wdos_buffer_append_str(&buffer, " repaired, checked ");
    wdos_buffer_append_uint(&buffer, report.inodes_checked);
    wdos_buffer_append_str(&buffer, " inode(s), ");
    wdos_buffer_append_uint(&buffer, report.blocks_checked);
    wdos_buffer_append_str(&buffer, " block(s)\n");
    wdos_output_write(&shell->output, buffer.data, buffer.length);
    if (report.first_error[0] != '\0') {
        wdos_output_puts(&shell->output, "fsck: first error: ");
        wdos_output_puts(&shell->output, report.first_error);
        wdos_output_putc(&shell->output, '\n');
    }
    return report.errors > report.repaired ? 1 : 0;
}

int wdos_cmd_sync(WdosShell *shell, int argc, char **argv) {
    (void)argc;
    (void)argv;
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    int result = ext2_sync(shell->volume);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "sync", NULL, result);
        return 1;
    }
    return 0;
}
