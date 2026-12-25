#include "wdos.h"
#include "wdos_lib.h"
#include "../include/wdos_abi.h"

#define WDOS_MAX_PROGRAM_FILES 16
#define WDOS_FIRST_FILE_DESCRIPTOR 3

typedef struct WdosProgramFile {
    bool used;
    Ext2File file;
    uint64_t offset;
    uint32_t flags;
} WdosProgramFile;

static WdosProgramFile program_files[WDOS_MAX_PROGRAM_FILES];
static WdosShell *active_shell = NULL;
static uint64_t program_heap_start = 0;
static uint64_t program_break = 0;
static uint64_t program_break_limit = 0;

static long syscall_error(int result) {
    switch (result) {
        case EXT2_OK:
            return 0;
        case EXT2_ERR_NOENT:
            return -WDOS_ENOENT;
        case EXT2_ERR_EXIST:
            return -WDOS_EEXIST;
        case EXT2_ERR_NOTDIR:
            return -WDOS_ENOTDIR;
        case EXT2_ERR_ISDIR:
            return -WDOS_EISDIR;
        case EXT2_ERR_NOTEMPTY:
            return -WDOS_ENOTEMPTY;
        case EXT2_ERR_NOSPC:
            return -WDOS_ENOSPC;
        case EXT2_ERR_NAMETOOLONG:
            return -WDOS_ENAMETOOLONG;
        case EXT2_ERR_RANGE:
            return -WDOS_ERANGE;
        case EXT2_ERR_NOMEM:
            return -WDOS_ENOMEM;
        case EXT2_ERR_INVALID:
            return -WDOS_EINVAL;
        default:
            return -WDOS_EIO;
    }
}

static void close_all_files(void) {
    for (int index = 0; index < WDOS_MAX_PROGRAM_FILES; index++) {
        if (program_files[index].used) {
            ext2_close(&program_files[index].file);
            program_files[index].used = false;
        }
    }
}

void wdos_syscalls_begin(WdosShell *shell, uint64_t heap_base) {
    active_shell = shell;
    close_all_files();
    wdos_console_reset_terminal();
    uint64_t limit = shell->memory_size > WDOS_PROGRAM_STACK_RESERVE
        ? shell->memory_size - WDOS_PROGRAM_STACK_RESERVE
        : 0;
    if (limit < heap_base) {
        limit = heap_base;
    }
    program_heap_start = heap_base;
    program_break = heap_base;
    program_break_limit = limit;
}

void wdos_syscalls_end(void) {
    close_all_files();
    wdos_console_reset_terminal();
    active_shell = NULL;
}

static WdosProgramFile *lookup_file(uint64_t fd) {
    if (fd < WDOS_FIRST_FILE_DESCRIPTOR) {
        return NULL;
    }
    uint64_t index = fd - WDOS_FIRST_FILE_DESCRIPTOR;
    if (index >= WDOS_MAX_PROGRAM_FILES) {
        return NULL;
    }
    WdosProgramFile *entry = &program_files[index];
    if (!entry->used) {
        return NULL;
    }
    return entry;
}

static long syscall_open(uint64_t path_address, uint64_t flags_value, uint64_t mode_value) {
    (void)mode_value;
    if (active_shell == NULL || !active_shell->volume_mounted) {
        return -WDOS_ENOENT;
    }
    if (path_address == 0) {
        return -WDOS_EINVAL;
    }
    const char *path = (const char *)(uintptr_t)path_address;
    char normalized[WDOS_PATH_MAX];
    if (!wdos_path_normalize(active_shell->cwd_path, path, normalized, sizeof(normalized))) {
        return -WDOS_ENAMETOOLONG;
    }
    uint32_t flags = (uint32_t)flags_value;
    bool create = (flags & WDOS_O_CREAT) != 0;
    bool exclusive = (flags & WDOS_O_EXCL) != 0;
    bool truncate = (flags & WDOS_O_TRUNC) != 0;
    bool append = (flags & WDOS_O_APPEND) != 0;
    if ((flags & WDOS_O_ACCMODE) == WDOS_O_RDONLY && append) {
        append = false;
    }

    Ext2Volume *volume = active_shell->volume;
    Ext2File file;
    uint64_t offset = 0;
    uint32_t inode = 0;
    int result = ext2_resolve(volume, EXT2_ROOT_INODE, normalized, &inode);
    if (result == EXT2_OK) {
        if (create && exclusive) {
            return -WDOS_EEXIST;
        }
        Ext2Stat stat;
        result = ext2_get_stat(volume, inode, &stat);
        if (result != EXT2_OK) {
            return syscall_error(result);
        }
        if ((stat.mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR) {
            return -WDOS_EISDIR;
        }
        result = ext2_open(volume, inode, &file);
        if (result != EXT2_OK) {
            return syscall_error(result);
        }
        if (truncate) {
            result = ext2_file_truncate(&file, 0);
            if (result != EXT2_OK) {
                ext2_close(&file);
                return syscall_error(result);
            }
        }
        offset = append ? ext2_file_size(&file) : 0;
    } else if (result == EXT2_ERR_NOENT && create) {
        char parent_path[WDOS_PATH_MAX];
        char leaf[WDOS_PATH_MAX];
        if (!wdos_path_split_parent(normalized, parent_path, sizeof(parent_path), leaf, sizeof(leaf))) {
            return -WDOS_EINVAL;
        }
        uint32_t parent_inode = 0;
        result = ext2_resolve(volume, EXT2_ROOT_INODE, parent_path, &parent_inode);
        if (result != EXT2_OK) {
            return syscall_error(result);
        }
        Ext2Stat parent_stat;
        result = ext2_get_stat(volume, parent_inode, &parent_stat);
        if (result != EXT2_OK) {
            return syscall_error(result);
        }
        if ((parent_stat.mode & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
            return -WDOS_ENOTDIR;
        }
        result = ext2_create_file(volume, parent_inode, leaf, &file);
        if (result != EXT2_OK) {
            return syscall_error(result);
        }
        offset = 0;
    } else {
        return syscall_error(result);
    }

    int slot = -1;
    for (int index = 0; index < WDOS_MAX_PROGRAM_FILES; index++) {
        if (!program_files[index].used) {
            slot = index;
            break;
        }
    }
    if (slot < 0) {
        ext2_close(&file);
        return -WDOS_EMFILE;
    }
    program_files[slot].used = true;
    program_files[slot].file = file;
    program_files[slot].offset = offset;
    program_files[slot].flags = flags;
    return WDOS_FIRST_FILE_DESCRIPTOR + slot;
}

static long syscall_read(uint64_t fd, uint64_t buffer_address, uint64_t count) {
    if (count == 0) {
        return 0;
    }
    if (buffer_address == 0) {
        return -WDOS_EINVAL;
    }
    if (fd == 0) {
        return (long)wdos_console_read((char *)(uintptr_t)buffer_address, (size_t)count);
    }
    WdosProgramFile *entry = lookup_file(fd);
    if (entry == NULL) {
        return -WDOS_EBADF;
    }
    uint64_t read_bytes = 0;
    int result = ext2_file_read(
        &entry->file,
        entry->offset,
        (void *)(uintptr_t)buffer_address,
        count,
        &read_bytes
    );
    if (result != EXT2_OK) {
        return syscall_error(result);
    }
    entry->offset += read_bytes;
    return (long)read_bytes;
}

static long syscall_write(uint64_t fd, uint64_t buffer_address, uint64_t count) {
    if (count == 0) {
        return 0;
    }
    if (buffer_address == 0) {
        return -WDOS_EINVAL;
    }
    if (fd == 1 || fd == 2) {
        const char *bytes = (const char *)(uintptr_t)buffer_address;
        if (active_shell != NULL) {
            wdos_output_write(&active_shell->output, bytes, (size_t)count);
        } else {
            wdos_console_write(bytes, (size_t)count);
        }
        return (long)count;
    }
    WdosProgramFile *entry = lookup_file(fd);
    if (entry == NULL) {
        return -WDOS_EBADF;
    }
    if ((entry->flags & WDOS_O_ACCMODE) == WDOS_O_RDONLY) {
        return -WDOS_EBADF;
    }
    if ((entry->flags & WDOS_O_APPEND) != 0) {
        entry->offset = ext2_file_size(&entry->file);
    }
    uint64_t written = 0;
    int result = ext2_file_write(
        &entry->file,
        entry->offset,
        (const void *)(uintptr_t)buffer_address,
        count,
        &written
    );
    if (result != EXT2_OK) {
        return syscall_error(result);
    }
    entry->offset += written;
    return (long)written;
}

static long syscall_close(uint64_t fd) {
    if (fd < WDOS_FIRST_FILE_DESCRIPTOR) {
        return 0;
    }
    WdosProgramFile *entry = lookup_file(fd);
    if (entry == NULL) {
        return -WDOS_EBADF;
    }
    int result = ext2_close(&entry->file);
    entry->used = false;
    return result == EXT2_OK ? 0 : syscall_error(result);
}

static long syscall_lseek(uint64_t fd, uint64_t offset_value, uint64_t whence) {
    if (fd == 0 || fd == 1 || fd == 2) {
        return -WDOS_ESPIPE;
    }
    WdosProgramFile *entry = lookup_file(fd);
    if (entry == NULL) {
        return -WDOS_EBADF;
    }
    int64_t offset = (int64_t)offset_value;
    int64_t base = 0;
    if (whence == WDOS_SEEK_SET) {
        base = 0;
    } else if (whence == WDOS_SEEK_CUR) {
        base = (int64_t)entry->offset;
    } else if (whence == WDOS_SEEK_END) {
        base = (int64_t)ext2_file_size(&entry->file);
    } else {
        return -WDOS_EINVAL;
    }
    int64_t target = base + offset;
    if (target < 0) {
        return -WDOS_EINVAL;
    }
    entry->offset = (uint64_t)target;
    return (long)entry->offset;
}

static long syscall_brk(uint64_t requested) {
    if (requested == 0) {
        return (long)program_break;
    }
    if (requested < program_heap_start || requested > program_break_limit) {
        return -1;
    }
    program_break = requested;
    return (long)program_break;
}

static long syscall_ftruncate(uint64_t fd, uint64_t length_value) {
    WdosProgramFile *entry = lookup_file(fd);
    if (entry == NULL) {
        return -WDOS_EBADF;
    }
    if ((entry->flags & WDOS_O_ACCMODE) == WDOS_O_RDONLY) {
        return -WDOS_EBADF;
    }
    int64_t length = (int64_t)length_value;
    if (length < 0) {
        return -WDOS_EINVAL;
    }
    int result = ext2_file_truncate(&entry->file, (uint64_t)length);
    if (result != EXT2_OK) {
        return syscall_error(result);
    }
    return 0;
}

static long syscall_ioctl(uint64_t fd, uint64_t request, uint64_t value) {
    if (fd > 2) {
        return -WDOS_ENOTTY;
    }
    switch (request) {
        case WDOS_IOCTL_GET_TERMIOS: {
            WdosTerminalMode mode;
            wdos_console_get_terminal(&mode);
            return (long)mode.flags
                | ((long)mode.vmin << 8)
                | ((long)mode.vtime << 16);
        }
        case WDOS_IOCTL_SET_TERMIOS: {
            if (value > 0xFFFFFFULL) {
                return -WDOS_EINVAL;
            }
            WdosTerminalMode mode;
            mode.flags = (uint32_t)(value & 0xFFU);
            mode.vmin = (uint8_t)((value >> 8) & 0xFFU);
            mode.vtime = (uint8_t)((value >> 16) & 0xFFU);
            wdos_console_set_terminal(&mode);
            return 0;
        }
        case WDOS_IOCTL_GET_WINSIZE: {
            uint16_t rows = 0;
            uint16_t columns = 0;
            wdos_console_get_winsize(&rows, &columns);
            return ((long)rows << 16) | (long)columns;
        }
        case WDOS_IOCTL_ISATTY:
            if (fd == 0) {
                return 1;
            }
            return active_shell != NULL && active_shell->output.to_file ? 0 : 1;
        default:
            return -WDOS_ENOTTY;
    }
}

static long syscall_unlink(uint64_t path_address) {
    if (active_shell == NULL || !active_shell->volume_mounted || path_address == 0) {
        return -WDOS_EINVAL;
    }
    const char *path = (const char *)(uintptr_t)path_address;
    char normalized[WDOS_PATH_MAX];
    if (!wdos_path_normalize(active_shell->cwd_path, path, normalized, sizeof(normalized))) {
        return -WDOS_ENAMETOOLONG;
    }
    char parent_path[WDOS_PATH_MAX];
    char leaf[WDOS_PATH_MAX];
    if (!wdos_path_split_parent(normalized, parent_path, sizeof(parent_path), leaf, sizeof(leaf))) {
        return -WDOS_EINVAL;
    }
    uint32_t parent_inode = 0;
    int result = ext2_resolve(active_shell->volume, EXT2_ROOT_INODE, parent_path, &parent_inode);
    if (result == EXT2_OK) {
        result = ext2_delete_file(active_shell->volume, parent_inode, leaf);
    }
    return syscall_error(result);
}

static void fill_file_stat(WdosFileStat *output, const Ext2Stat *stat) {
    wdos_memset(output, 0, sizeof(*output));
    output->inode = stat->inode;
    output->mode = stat->mode;
    output->links_count = stat->links_count;
    uint32_t type = stat->mode & EXT2_MODE_TYPE_MASK;
    if (type == EXT2_MODE_DIR) {
        output->file_type = EXT2_DIR_ENTRY_DIR;
    } else if (type == EXT2_MODE_SYMLINK) {
        output->file_type = EXT2_DIR_ENTRY_SYMLINK;
    } else {
        output->file_type = EXT2_DIR_ENTRY_FILE;
    }
    output->size = stat->size;
    output->blocks_bytes = stat->blocks_bytes;
}

static long syscall_stat(uint64_t path_address, uint64_t output_address) {
    if (active_shell == NULL || !active_shell->volume_mounted
        || path_address == 0 || output_address == 0) {
        return -WDOS_EINVAL;
    }
    const char *path = (const char *)(uintptr_t)path_address;
    char normalized[WDOS_PATH_MAX];
    if (!wdos_path_normalize(active_shell->cwd_path, path, normalized, sizeof(normalized))) {
        return -WDOS_ENAMETOOLONG;
    }
    uint32_t inode = 0;
    int result = ext2_resolve(active_shell->volume, EXT2_ROOT_INODE, normalized, &inode);
    if (result != EXT2_OK) {
        return syscall_error(result);
    }
    Ext2Stat stat;
    result = ext2_get_stat(active_shell->volume, inode, &stat);
    if (result != EXT2_OK) {
        return syscall_error(result);
    }
    fill_file_stat((WdosFileStat *)(uintptr_t)output_address, &stat);
    return 0;
}

typedef struct ReaddirContext {
    Ext2Volume *volume;
    uint64_t target_index;
    uint64_t current_index;
    WdosDirEntry *output;
    bool found;
    int error;
} ReaddirContext;

static int readdir_visitor(const char *name, uint8_t file_type, uint32_t inode, void *context) {
    ReaddirContext *state = (ReaddirContext *)context;
    if (wdos_streq(name, ".") || wdos_streq(name, "..")) {
        return 0;
    }
    if (state->current_index++ != state->target_index) {
        return 0;
    }
    Ext2Stat stat;
    int result = ext2_get_stat(state->volume, inode, &stat);
    if (result != EXT2_OK) {
        state->error = result;
        return 1;
    }
    wdos_memset(state->output, 0, sizeof(*state->output));
    size_t length = wdos_strlen(name);
    if (length >= WDOS_NAME_MAX) {
        length = WDOS_NAME_MAX - 1;
    }
    wdos_memcpy(state->output->name, name, length);
    state->output->name[length] = '\0';
    state->output->inode = inode;
    state->output->mode = stat.mode;
    state->output->links_count = stat.links_count;
    state->output->file_type = file_type;
    state->output->size = stat.size;
    state->output->blocks_bytes = stat.blocks_bytes;
    state->found = true;
    return 1;
}

static long syscall_readdir(uint64_t inode_value, uint64_t index, uint64_t output_address) {
    if (active_shell == NULL || !active_shell->volume_mounted || output_address == 0) {
        return -WDOS_EINVAL;
    }
    if (inode_value > 0xFFFFFFFFULL) {
        return -WDOS_EINVAL;
    }
    uint32_t inode = (uint32_t)inode_value;
    Ext2Stat stat;
    int result = ext2_get_stat(active_shell->volume, inode, &stat);
    if (result != EXT2_OK) {
        return syscall_error(result);
    }
    if ((stat.mode & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
        return -WDOS_ENOTDIR;
    }
    ReaddirContext context;
    context.volume = active_shell->volume;
    context.target_index = index;
    context.current_index = 0;
    context.output = (WdosDirEntry *)(uintptr_t)output_address;
    context.found = false;
    context.error = EXT2_OK;
    result = ext2_read_dir(active_shell->volume, inode, readdir_visitor, &context);
    if (context.error != EXT2_OK) {
        return syscall_error(context.error);
    }
    if (result != EXT2_OK && result != 1) {
        return syscall_error(result);
    }
    return context.found ? 0 : 1;
}

static long syscall_rename(uint64_t old_path_address, uint64_t new_path_address) {
    if (active_shell == NULL || !active_shell->volume_mounted
        || old_path_address == 0 || new_path_address == 0) {
        return -WDOS_EINVAL;
    }
    const char *old_path = (const char *)(uintptr_t)old_path_address;
    const char *new_path = (const char *)(uintptr_t)new_path_address;
    char old_normalized[WDOS_PATH_MAX];
    char new_normalized[WDOS_PATH_MAX];
    if (!wdos_path_normalize(active_shell->cwd_path, old_path, old_normalized, sizeof(old_normalized))
        || !wdos_path_normalize(active_shell->cwd_path, new_path, new_normalized, sizeof(new_normalized))) {
        return -WDOS_ENAMETOOLONG;
    }
    char old_parent_path[WDOS_PATH_MAX];
    char old_leaf[WDOS_PATH_MAX];
    char new_parent_path[WDOS_PATH_MAX];
    char new_leaf[WDOS_PATH_MAX];
    if (!wdos_path_split_parent(old_normalized, old_parent_path, sizeof(old_parent_path), old_leaf, sizeof(old_leaf))
        || !wdos_path_split_parent(new_normalized, new_parent_path, sizeof(new_parent_path), new_leaf, sizeof(new_leaf))) {
        return -WDOS_EINVAL;
    }
    Ext2Volume *volume = active_shell->volume;
    uint32_t old_parent_inode = 0;
    uint32_t new_parent_inode = 0;
    int result = ext2_resolve(volume, EXT2_ROOT_INODE, old_parent_path, &old_parent_inode);
    if (result != EXT2_OK) {
        return syscall_error(result);
    }
    result = ext2_resolve(volume, EXT2_ROOT_INODE, new_parent_path, &new_parent_inode);
    if (result != EXT2_OK) {
        return syscall_error(result);
    }
    Ext2Stat old_parent_stat;
    Ext2Stat new_parent_stat;
    result = ext2_get_stat(volume, old_parent_inode, &old_parent_stat);
    if (result != EXT2_OK) {
        return syscall_error(result);
    }
    if ((old_parent_stat.mode & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
        return -WDOS_ENOTDIR;
    }
    result = ext2_get_stat(volume, new_parent_inode, &new_parent_stat);
    if (result != EXT2_OK) {
        return syscall_error(result);
    }
    if ((new_parent_stat.mode & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
        return -WDOS_ENOTDIR;
    }
    result = ext2_rename(volume, old_parent_inode, old_leaf, new_parent_inode, new_leaf);
    return syscall_error(result);
}

long wdos_syscall_dispatch(
    uint64_t number,
    uint64_t argument0,
    uint64_t argument1,
    uint64_t argument2,
    uint64_t argument3,
    uint64_t argument4
) {
    (void)argument3;
    (void)argument4;
    switch (number) {
        case WDOS_SYSCALL_OPEN:
            return syscall_open(argument0, argument1, argument2);
        case WDOS_SYSCALL_READ:
            return syscall_read(argument0, argument1, argument2);
        case WDOS_SYSCALL_WRITE:
            return syscall_write(argument0, argument1, argument2);
        case WDOS_SYSCALL_CLOSE:
            return syscall_close(argument0);
        case WDOS_SYSCALL_LSEEK:
            return syscall_lseek(argument0, argument1, argument2);
        case WDOS_SYSCALL_BRK:
            return syscall_brk(argument0);
        case WDOS_SYSCALL_UNLINK:
            return syscall_unlink(argument0);
        case WDOS_SYSCALL_FTRUNCATE:
            return syscall_ftruncate(argument0, argument1);
        case WDOS_SYSCALL_IOCTL:
            return syscall_ioctl(argument0, argument1, argument2);
        case WDOS_SYSCALL_RENAME:
            return syscall_rename(argument0, argument1);
        case WDOS_SYSCALL_STAT:
            return syscall_stat(argument0, argument1);
        case WDOS_SYSCALL_READDIR:
            return syscall_readdir(argument0, argument1, argument2);
        case WDOS_SYSCALL_EXIT:
            return 0;
        default:
            return -WDOS_ENOSYS;
    }
}
