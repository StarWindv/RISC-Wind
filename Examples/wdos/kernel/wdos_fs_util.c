#include "wdos.h"
#include "wdos_lib.h"

const char *wdos_result_string(int result) {
    switch (result) {
        case EXT2_OK:
            return "ok";
        case EXT2_ERR_IO:
            return "I/O error";
        case EXT2_ERR_NOENT:
            return "no such file or directory";
        case EXT2_ERR_EXIST:
            return "file exists";
        case EXT2_ERR_NOTDIR:
            return "not a directory";
        case EXT2_ERR_ISDIR:
            return "is a directory";
        case EXT2_ERR_NOTEMPTY:
            return "directory not empty";
        case EXT2_ERR_NOSPC:
            return "no space left on device";
        case EXT2_ERR_NAMETOOLONG:
            return "name too long";
        case EXT2_ERR_CORRUPT:
            return "corrupt filesystem";
        case EXT2_ERR_INVALID:
            return "invalid argument";
        case EXT2_ERR_RANGE:
            return "out of range";
        case EXT2_ERR_NOMEM:
            return "out of memory";
        default:
            return "unknown error";
    }
}

bool wdos_shell_require_volume(WdosShell *shell) {
    if (shell->volume_mounted) {
        return true;
    }
    wdos_output_puts(&shell->output, "no filesystem: run 'format' to create one\n");
    return false;
}

int wdos_shell_resolve(WdosShell *shell, const char *arg, char *normalized, size_t capacity, uint32_t *inode_out) {
    if (!wdos_path_normalize(shell->cwd_path, arg, normalized, capacity)) {
        return EXT2_ERR_NAMETOOLONG;
    }
    return ext2_resolve(shell->volume, EXT2_ROOT_INODE, normalized, inode_out);
}

int wdos_shell_open_write_path(
    WdosShell *shell,
    const char *normalized,
    bool append,
    Ext2File *file,
    uint64_t *offset_out
) {
    Ext2Volume *volume = shell->volume;
    uint32_t inode = 0;
    int result = ext2_resolve(volume, EXT2_ROOT_INODE, normalized, &inode);
    if (result == EXT2_OK) {
        Ext2Stat stat;
        result = ext2_get_stat(volume, inode, &stat);
        if (result != EXT2_OK) {
            return result;
        }
        if ((stat.mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR) {
            return EXT2_ERR_ISDIR;
        }
        result = ext2_open(volume, inode, file);
        if (result != EXT2_OK) {
            return result;
        }
        if (!append) {
            result = ext2_file_truncate(file, 0);
            if (result != EXT2_OK) {
                ext2_close(file);
                return result;
            }
            *offset_out = 0;
        } else {
            *offset_out = ext2_file_size(file);
        }
        return EXT2_OK;
    }
    if (result != EXT2_ERR_NOENT) {
        return result;
    }
    char parent[WDOS_PATH_MAX];
    char leaf[WDOS_PATH_MAX];
    if (!wdos_path_split_parent(normalized, parent, sizeof(parent), leaf, sizeof(leaf))) {
        return EXT2_ERR_INVALID;
    }
    uint32_t parent_inode = 0;
    result = ext2_resolve(volume, EXT2_ROOT_INODE, parent, &parent_inode);
    if (result != EXT2_OK) {
        return result;
    }
    Ext2Stat parent_stat;
    result = ext2_get_stat(volume, parent_inode, &parent_stat);
    if (result != EXT2_OK) {
        return result;
    }
    if ((parent_stat.mode & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
        return EXT2_ERR_NOTDIR;
    }
    result = ext2_create_file(volume, parent_inode, leaf, file);
    if (result != EXT2_OK) {
        return result;
    }
    *offset_out = 0;
    return EXT2_OK;
}

void wdos_shell_error(WdosShell *shell, const char *command, const char *target, int result) {
    char line[WDOS_PATH_MAX + 128];
    WdosBuffer buffer;
    wdos_buffer_init(&buffer, line, sizeof(line));
    wdos_buffer_append_str(&buffer, command);
    if (target != NULL) {
        wdos_buffer_append_str(&buffer, ": ");
        wdos_buffer_append_str(&buffer, target);
    }
    wdos_buffer_append_str(&buffer, ": ");
    wdos_buffer_append_str(&buffer, wdos_result_string(result));
    wdos_buffer_append_char(&buffer, '\n');
    wdos_output_write(&shell->output, buffer.data, buffer.length);
}

void wdos_shell_write_uint(WdosShell *shell, uint64_t value) {
    char line[32];
    WdosBuffer buffer;
    wdos_buffer_init(&buffer, line, sizeof(line));
    wdos_buffer_append_uint(&buffer, value);
    wdos_output_write(&shell->output, buffer.data, buffer.length);
}

void wdos_shell_write_hex(WdosShell *shell, uint64_t value) {
    char line[32];
    WdosBuffer buffer;
    wdos_buffer_init(&buffer, line, sizeof(line));
    wdos_buffer_append_str(&buffer, "0x");
    wdos_buffer_append_hex(&buffer, value, 16);
    wdos_output_write(&shell->output, buffer.data, buffer.length);
}
