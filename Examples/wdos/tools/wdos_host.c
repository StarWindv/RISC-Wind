#include "wdos_host.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#define WDOS_SSD_METADATA_MAGIC 0x445353444E495752ULL
#define WDOS_SSD_FORMAT_VERSION 1U
#define WDOS_SSD_DATA_START_BLOCK 1ULL

void wdos_host_write_le32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8);
    destination[2] = (uint8_t)(value >> 16);
    destination[3] = (uint8_t)(value >> 24);
}

void wdos_host_write_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
    }
}

uint32_t wdos_host_read_le32(const uint8_t *source) {
    return (uint32_t)source[0]
        | ((uint32_t)source[1] << 8)
        | ((uint32_t)source[2] << 16)
        | ((uint32_t)source[3] << 24);
}

uint64_t wdos_host_read_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

static void host_set_error(char *error, size_t error_size, const char *message) {
    if (error != NULL && error_size > 0) {
        snprintf(error, error_size, "%s", message);
    }
}

static bool host_file_seek(FILE *file, uint64_t offset) {
#ifdef _WIN32
    return _fseeki64(file, (int64_t)offset, SEEK_SET) == 0;
#else
    return fseeko(file, (off_t)offset, SEEK_SET) == 0;
#endif
}

static bool host_file_size(FILE *file, uint64_t *size_out) {
    if (fseek(file, 0, SEEK_END) != 0) {
        return false;
    }
#ifdef _WIN32
    int64_t position = _ftelli64(file);
#else
    off_t position = ftello(file);
#endif
    if (position < 0) {
        return false;
    }
    *size_out = (uint64_t)position;
    return true;
}

static uint64_t host_ssd_offset(const WdosHostDisk *disk, uint64_t block) {
    return (disk->data_start_block + block) * disk->block_size;
}

bool wdos_host_disk_create(const char *path, uint64_t data_block_count, WdosHostDisk *disk, char *error, size_t error_size) {
    if (path == NULL || disk == NULL || data_block_count == 0) {
        host_set_error(error, error_size, "invalid disk arguments");
        return false;
    }
    memset(disk, 0, sizeof(*disk));
    FILE *file = fopen(path, "w+b");
    if (file == NULL) {
        host_set_error(error, error_size, "cannot create SSD image file");
        return false;
    }
    uint64_t total_blocks = data_block_count + WDOS_SSD_DATA_START_BLOCK;
    uint8_t metadata[WDOS_HOST_BLOCK_SIZE];
    memset(metadata, 0, sizeof(metadata));
    wdos_host_write_le64(metadata + 0x00, WDOS_SSD_METADATA_MAGIC);
    wdos_host_write_le32(metadata + 0x08, WDOS_SSD_FORMAT_VERSION);
    wdos_host_write_le32(metadata + 0x0C, WDOS_HOST_BLOCK_SIZE);
    wdos_host_write_le64(metadata + 0x10, total_blocks);
    wdos_host_write_le64(metadata + 0x18, WDOS_SSD_DATA_START_BLOCK);
    wdos_host_write_le64(metadata + 0x20, data_block_count);
    bool ok = fwrite(metadata, 1, sizeof(metadata), file) == sizeof(metadata);
    if (ok) {
        uint64_t total_bytes = total_blocks * WDOS_HOST_BLOCK_SIZE;
        ok = host_file_seek(file, total_bytes - 1);
        if (ok) {
            uint8_t zero = 0;
            ok = fwrite(&zero, 1, 1, file) == 1;
        }
    }
    if (!ok || fflush(file) != 0) {
        fclose(file);
        host_set_error(error, error_size, "cannot prepare SSD image file");
        return false;
    }
    disk->file = file;
    disk->writable = true;
    disk->block_size = WDOS_HOST_BLOCK_SIZE;
    disk->data_start_block = WDOS_SSD_DATA_START_BLOCK;
    disk->data_block_count = data_block_count;
    disk->total_block_count = total_blocks;
    return true;
}

static bool host_disk_open_mode(
    const char *path,
    WdosHostDisk *disk,
    bool writable,
    char *error,
    size_t error_size
) {
    if (path == NULL || disk == NULL) {
        host_set_error(error, error_size, "invalid disk arguments");
        return false;
    }
    memset(disk, 0, sizeof(*disk));
    FILE *file = fopen(path, writable ? "r+b" : "rb");
    if (file == NULL) {
        host_set_error(error, error_size, "cannot open SSD image file");
        return false;
    }
    uint8_t metadata[WDOS_HOST_BLOCK_SIZE];
    if (fread(metadata, 1, sizeof(metadata), file) != sizeof(metadata)) {
        fclose(file);
        host_set_error(error, error_size, "cannot read SSD metadata block");
        return false;
    }
    uint64_t magic = wdos_host_read_le64(metadata + 0x00);
    uint32_t version = wdos_host_read_le32(metadata + 0x08);
    uint32_t block_size = wdos_host_read_le32(metadata + 0x0C);
    uint64_t total_blocks = wdos_host_read_le64(metadata + 0x10);
    uint64_t data_start_block = wdos_host_read_le64(metadata + 0x18);
    uint64_t data_block_count = wdos_host_read_le64(metadata + 0x20);
    uint64_t file_size = 0;
    bool valid = magic == WDOS_SSD_METADATA_MAGIC
        && version == WDOS_SSD_FORMAT_VERSION
        && block_size == WDOS_HOST_BLOCK_SIZE
        && data_start_block == WDOS_SSD_DATA_START_BLOCK
        && data_block_count > 0
        && total_blocks == data_block_count + data_start_block
        && host_file_size(file, &file_size)
        && file_size == total_blocks * WDOS_HOST_BLOCK_SIZE;
    if (!valid) {
        fclose(file);
        host_set_error(error, error_size, "invalid SSD image metadata");
        return false;
    }
    disk->file = file;
    disk->writable = writable;
    disk->block_size = block_size;
    disk->data_start_block = data_start_block;
    disk->data_block_count = data_block_count;
    disk->total_block_count = total_blocks;
    return true;
}

bool wdos_host_disk_open(const char *path, WdosHostDisk *disk, char *error, size_t error_size) {
    return host_disk_open_mode(path, disk, true, error, error_size);
}

bool wdos_host_disk_open_readonly(const char *path, WdosHostDisk *disk, char *error, size_t error_size) {
    return host_disk_open_mode(path, disk, false, error, error_size);
}

bool wdos_host_disk_resize(WdosHostDisk *disk, uint64_t new_data_block_count, char *error, size_t error_size) {
    if (disk == NULL || disk->file == NULL || !disk->writable) {
        host_set_error(error, error_size, "SSD image is not open for writing");
        return false;
    }
    if (new_data_block_count <= disk->data_block_count) {
        host_set_error(error, error_size, "new SSD data area must be larger than the current one");
        return false;
    }
    if (new_data_block_count > UINT64_MAX - disk->data_start_block) {
        host_set_error(error, error_size, "SSD image is too large");
        return false;
    }
    uint64_t new_total_blocks = new_data_block_count + disk->data_start_block;
    if (new_total_blocks > (uint64_t)INT64_MAX / disk->block_size) {
        host_set_error(error, error_size, "SSD image is too large");
        return false;
    }
    uint64_t new_total_bytes = new_total_blocks * disk->block_size;
    if (!host_file_seek(disk->file, new_total_bytes - 1U)) {
        host_set_error(error, error_size, "cannot extend SSD image file");
        return false;
    }
    uint8_t zero = 0;
    if (fwrite(&zero, 1, 1, disk->file) != 1 || fflush(disk->file) != 0) {
        host_set_error(error, error_size, "cannot extend SSD image file");
        return false;
    }
    uint8_t metadata[WDOS_HOST_BLOCK_SIZE];
    if (!host_file_seek(disk->file, 0) || fread(metadata, 1, sizeof(metadata), disk->file) != sizeof(metadata)) {
        host_set_error(error, error_size, "cannot read SSD metadata block");
        return false;
    }
    wdos_host_write_le64(metadata + 0x10, new_total_blocks);
    wdos_host_write_le64(metadata + 0x20, new_data_block_count);
    if (!host_file_seek(disk->file, 0)
        || fwrite(metadata, 1, sizeof(metadata), disk->file) != sizeof(metadata)
        || fflush(disk->file) != 0) {
        host_set_error(error, error_size, "cannot update SSD metadata block");
        return false;
    }
    disk->total_block_count = new_total_blocks;
    disk->data_block_count = new_data_block_count;
    return true;
}

void wdos_host_disk_close(WdosHostDisk *disk) {
    if (disk == NULL) {
        return;
    }
    if (disk->file != NULL) {
        fclose(disk->file);
        disk->file = NULL;
    }
}

int wdos_host_disk_read(void *context, uint64_t block, void *buffer) {
    WdosHostDisk *disk = (WdosHostDisk *)context;
    if (disk == NULL || disk->file == NULL || block >= disk->data_block_count) {
        return -1;
    }
    if (!host_file_seek(disk->file, host_ssd_offset(disk, block))) {
        return -1;
    }
    return fread(buffer, 1, WDOS_HOST_BLOCK_SIZE, disk->file) == WDOS_HOST_BLOCK_SIZE ? 0 : -1;
}

int wdos_host_disk_write(void *context, uint64_t block, const void *buffer) {
    WdosHostDisk *disk = (WdosHostDisk *)context;
    if (disk == NULL || disk->file == NULL || !disk->writable || block >= disk->data_block_count) {
        return -1;
    }
    if (!host_file_seek(disk->file, host_ssd_offset(disk, block))) {
        return -1;
    }
    if (fwrite(buffer, 1, WDOS_HOST_BLOCK_SIZE, disk->file) != WDOS_HOST_BLOCK_SIZE) {
        return -1;
    }
    return fflush(disk->file) == 0 ? 0 : -1;
}

static uint64_t wdos_host_time(void *context) {
    (void)context;
    time_t now = time(NULL);
    return now > 0 ? (uint64_t)now : 0;
}

Ext2Device wdos_host_ext2_device(WdosHostDisk *disk) {
    Ext2Device device;
    device.context = disk;
    device.read_block = wdos_host_disk_read;
    device.write_block = wdos_host_disk_write;
    device.get_time = wdos_host_time;
    device.read_only = !disk->writable;
    return device;
}

bool wdos_host_image_span_blocks(WdosHostDisk *disk, uint64_t *blocks_out, char *error, size_t error_size) {
    uint8_t header[WDOS_HOST_BLOCK_SIZE];
    if (wdos_host_disk_read(disk, 0, header) != 0) {
        host_set_error(error, error_size, "cannot read image block 0");
        return false;
    }
    if (memcmp(header, "RWINDIMG", 8) != 0 || wdos_host_read_le32(header + 8) != 1) {
        host_set_error(error, error_size, "block 0 is not a RWINDIMG image");
        return false;
    }
    uint32_t segment_count = wdos_host_read_le32(header + 12);
    uint64_t maximum_end = WDOS_HOST_BLOCK_SIZE;
    uint64_t cached_block = 0;
    for (uint32_t index = 0; index < segment_count; index++) {
        uint64_t entry_offset = 32ULL + (uint64_t)index * 32ULL;
        uint64_t block = entry_offset / WDOS_HOST_BLOCK_SIZE;
        uint64_t in_block = entry_offset % WDOS_HOST_BLOCK_SIZE;
        if (block != cached_block) {
            if (wdos_host_disk_read(disk, block, header) != 0) {
                host_set_error(error, error_size, "cannot read image segment table");
                return false;
            }
            cached_block = block;
        }
        uint64_t length = wdos_host_read_le64(header + in_block + 8);
        uint64_t file_offset = wdos_host_read_le64(header + in_block + 16);
        uint32_t flags = wdos_host_read_le32(header + in_block + 24);
        if ((flags & 0x10U) != 0 && length > 0) {
            uint64_t end = file_offset + length;
            if (end > maximum_end) {
                maximum_end = end;
            }
        }
    }
    uint64_t blocks = (maximum_end + WDOS_HOST_BLOCK_SIZE - 1) / WDOS_HOST_BLOCK_SIZE;
    if (blocks == 0) {
        blocks = 1;
    }
    *blocks_out = blocks;
    return true;
}

bool wdos_host_normalize_path(const char *input, char *output, size_t output_capacity) {
    if (input == NULL || output == NULL || output_capacity < 2) {
        return false;
    }
    size_t length = 0;
    output[length++] = '/';
    const char *cursor = input;
    while (*cursor == '/') {
        cursor++;
    }
    bool any = false;
    while (*cursor != '\0') {
        const char *start = cursor;
        while (*cursor != '\0' && *cursor != '/') {
            cursor++;
        }
        size_t component_length = (size_t)(cursor - start);
        if (component_length > 0) {
            if ((component_length == 1 && start[0] == '.')
                || (component_length == 2 && start[0] == '.' && start[1] == '.')) {
                return false;
            }
            if (length > 1) {
                if (length + 1 >= output_capacity) {
                    return false;
                }
                output[length++] = '/';
            }
            if (length + component_length >= output_capacity) {
                return false;
            }
            for (size_t index = 0; index < component_length; index++) {
                output[length + index] = start[index];
            }
            length += component_length;
            any = true;
        }
        while (*cursor == '/') {
            cursor++;
        }
    }
    if (!any || length < 2) {
        return false;
    }
    output[length] = '\0';
    return true;
}

bool wdos_host_ensure_parents(Ext2Volume *volume, const char *normalized, char *error, size_t error_size) {
    size_t length = strlen(normalized);
    char prefix[256];
    size_t prefix_length = 0;
    uint32_t parent_inode = EXT2_ROOT_INODE;
    size_t position = 1;
    while (position < length) {
        const char *slash = strchr(normalized + position, '/');
        if (slash == NULL) {
            break;
        }
        size_t component_length = (size_t)(slash - (normalized + position));
        if (prefix_length + 1 + component_length + 1 > sizeof(prefix)) {
            host_set_error(error, error_size, "DOS path is too long");
            return false;
        }
        prefix[prefix_length++] = '/';
        memcpy(prefix + prefix_length, normalized + position, component_length);
        prefix_length += component_length;
        prefix[prefix_length] = '\0';

        char component[256];
        memcpy(component, normalized + position, component_length);
        component[component_length] = '\0';

        uint32_t child_inode = 0;
        uint8_t child_type = 0;
        int result = ext2_find_child(volume, parent_inode, component, &child_inode, &child_type);
        if (result == EXT2_ERR_NOENT) {
            result = ext2_mkdir(volume, parent_inode, component, &child_inode);
            if (result != EXT2_OK) {
                snprintf(error, error_size, "mkdir '%s' failed (%d)", prefix, result);
                return false;
            }
            parent_inode = child_inode;
        } else if (result == EXT2_OK) {
            Ext2Stat stat;
            result = ext2_get_stat(volume, child_inode, &stat);
            if (result != EXT2_OK || (stat.mode & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
                snprintf(error, error_size, "'%s' is not a directory", prefix);
                return false;
            }
            parent_inode = child_inode;
        } else {
            snprintf(error, error_size, "cannot resolve '%s' (%d)", prefix, result);
            return false;
        }
        position += component_length + 1;
    }
    return true;
}

bool wdos_host_add_file(Ext2Volume *volume, const char *host_path, const char *dos_path, char *error, size_t error_size) {
    char normalized[256];
    if (!wdos_host_normalize_path(dos_path, normalized, sizeof(normalized))) {
        host_set_error(error, error_size, "invalid DOS path");
        return false;
    }
    FILE *source = fopen(host_path, "rb");
    if (source == NULL) {
        snprintf(error, error_size, "cannot open host file '%s'", host_path);
        return false;
    }
    if (!wdos_host_ensure_parents(volume, normalized, error, error_size)) {
        fclose(source);
        return false;
    }
    const char *slash = strrchr(normalized, '/');
    const char *leaf = slash + 1;
    char parent_path[256];
    size_t parent_length = (size_t)(slash - normalized);
    if (parent_length == 0) {
        strcpy(parent_path, "/");
    } else {
        memcpy(parent_path, normalized, parent_length);
        parent_path[parent_length] = '\0';
    }
    uint32_t parent_inode = 0;
    int result = ext2_resolve(volume, EXT2_ROOT_INODE, parent_path, &parent_inode);
    if (result != EXT2_OK) {
        fclose(source);
        snprintf(error, error_size, "cannot resolve parent directory of '%s' (%d)", normalized, result);
        return false;
    }
    uint32_t existing_inode = 0;
    uint8_t existing_type = 0;
    result = ext2_find_child(volume, parent_inode, leaf, &existing_inode, &existing_type);
    if (result == EXT2_OK) {
        Ext2Stat stat;
        result = ext2_get_stat(volume, existing_inode, &stat);
        if (result == EXT2_OK && (stat.mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR) {
            fclose(source);
            snprintf(error, error_size, "'%s' is a directory", normalized);
            return false;
        }
        result = ext2_delete_file(volume, parent_inode, leaf);
        if (result != EXT2_OK) {
            fclose(source);
            snprintf(error, error_size, "cannot replace '%s' (%d)", normalized, result);
            return false;
        }
    } else if (result != EXT2_ERR_NOENT) {
        fclose(source);
        snprintf(error, error_size, "cannot inspect '%s' (%d)", normalized, result);
        return false;
    }
    Ext2File file;
    result = ext2_create_file(volume, parent_inode, leaf, &file);
    if (result != EXT2_OK) {
        fclose(source);
        snprintf(error, error_size, "cannot create '%s' (%d)", normalized, result);
        return false;
    }
    uint8_t buffer[WDOS_HOST_BLOCK_SIZE];
    uint64_t offset = 0;
    int write_result = EXT2_OK;
    bool source_read_failed = false;
    for (;;) {
        size_t received = fread(buffer, 1, sizeof(buffer), source);
        if (received == 0) {
            if (ferror(source)) {
                source_read_failed = true;
            }
            break;
        }
        uint64_t written = 0;
        result = ext2_file_write(&file, offset, buffer, received, &written);
        if (result != EXT2_OK) {
            write_result = result;
            break;
        }
        if (written != received) {
            write_result = EXT2_ERR_IO;
            break;
        }
        offset += written;
    }
    int close_result = ext2_close(&file);
    fclose(source);
    if (write_result != EXT2_OK || close_result != EXT2_OK || source_read_failed) {
        int cleanup_result = ext2_delete_file(volume, parent_inode, leaf);
        if (source_read_failed) {
            if (cleanup_result == EXT2_OK) {
                snprintf(error, error_size, "read from '%s' failed", host_path);
            } else {
                snprintf(
                    error,
                    error_size,
                    "read from '%s' failed; removing partial '%s' failed (%d)",
                    host_path,
                    normalized,
                    cleanup_result
                );
            }
        } else if (write_result != EXT2_OK) {
            if (cleanup_result == EXT2_OK) {
                snprintf(error, error_size, "write to '%s' failed (%d)", normalized, write_result);
            } else {
                snprintf(
                    error,
                    error_size,
                    "write to '%s' failed (%d); removing partial file failed (%d)",
                    normalized,
                    write_result,
                    cleanup_result
                );
            }
        } else {
            if (cleanup_result == EXT2_OK) {
                snprintf(error, error_size, "close of '%s' failed (%d)", normalized, close_result);
            } else {
                snprintf(
                    error,
                    error_size,
                    "close of '%s' failed (%d); removing partial file failed (%d)",
                    normalized,
                    close_result,
                    cleanup_result
                );
            }
        }
        return false;
    }
    return true;
}

#define WDOS_HOST_PATH_MAX 1024U
#define WDOS_HOST_DOS_PATH_MAX 512U
#define WDOS_HOST_EXTRACT_MAX_DEPTH 64U

static bool host_join_path(const char *directory, const char *name, char *output, size_t output_capacity) {
    if (directory == NULL || name == NULL || output == NULL) {
        return false;
    }
    size_t directory_length = strlen(directory);
    size_t name_length = strlen(name);
    if (directory_length == 0 || name_length == 0) {
        return false;
    }
    bool need_separator = directory[directory_length - 1] != '/'
        && directory[directory_length - 1] != '\\';
    size_t total = directory_length + (need_separator ? 1U : 0U) + name_length;
    if (total + 1 > output_capacity) {
        return false;
    }
    memcpy(output, directory, directory_length);
    size_t position = directory_length;
    if (need_separator) {
        output[position++] = '/';
    }
    memcpy(output + position, name, name_length);
    output[position + name_length] = '\0';
    return true;
}

static bool host_entry_name_is_safe(const char *name) {
    if (name == NULL || name[0] == '\0') {
        return false;
    }
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return false;
    }
    for (const char *cursor = name; *cursor != '\0'; cursor++) {
        if (*cursor == '/' || *cursor == '\\' || *cursor == ':') {
            return false;
        }
    }
    return true;
}

static bool host_make_parent_directories(const char *path, char *error, size_t error_size) {
    if (path == NULL) {
        host_set_error(error, error_size, "invalid host path");
        return false;
    }
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    const char *separator = slash;
    if (backslash != NULL && (separator == NULL || backslash > separator)) {
        separator = backslash;
    }
    if (separator == NULL || separator == path) {
        return true;
    }
    size_t length = (size_t)(separator - path);
    if (length >= WDOS_HOST_PATH_MAX) {
        host_set_error(error, error_size, "host path is too long");
        return false;
    }
    char directory[WDOS_HOST_PATH_MAX];
    memcpy(directory, path, length);
    directory[length] = '\0';
    return wdos_host_make_directories(directory, error, error_size);
}

static bool host_extract_file(
    Ext2Volume *volume,
    uint32_t inode,
    uint64_t size,
    const char *host_path,
    char *error,
    size_t error_size
) {
    if (!host_make_parent_directories(host_path, error, error_size)) {
        return false;
    }
    Ext2File file;
    int result = ext2_open(volume, inode, &file);
    if (result != EXT2_OK) {
        snprintf(error, error_size, "cannot open inode %u (%d)", inode, result);
        return false;
    }
    FILE *target = fopen(host_path, "wb");
    if (target == NULL) {
        ext2_close(&file);
        snprintf(error, error_size, "cannot create host file '%s'", host_path);
        return false;
    }
    uint8_t buffer[WDOS_HOST_BLOCK_SIZE];
    uint64_t offset = 0;
    bool ok = true;
    while (offset < size) {
        uint64_t remaining = size - offset;
        uint64_t chunk = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
        uint64_t bytes_read = 0;
        result = ext2_file_read(&file, offset, buffer, chunk, &bytes_read);
        if (result != EXT2_OK || bytes_read != chunk) {
            snprintf(error, error_size, "read of '%s' failed (%d)", host_path, result);
            ok = false;
            break;
        }
        if (fwrite(buffer, 1, (size_t)chunk, target) != (size_t)chunk) {
            snprintf(error, error_size, "write to '%s' failed", host_path);
            ok = false;
            break;
        }
        offset += chunk;
    }
    if (fclose(target) != 0 && ok) {
        snprintf(error, error_size, "close of '%s' failed", host_path);
        ok = false;
    }
    int close_result = ext2_close(&file);
    if (close_result != EXT2_OK && ok) {
        snprintf(error, error_size, "close of inode %u failed (%d)", inode, close_result);
        ok = false;
    }
    return ok;
}

typedef struct WdosExtractState {
    Ext2Volume *volume;
    const char *dos_path;
    const char *host_path;
    uint32_t depth;
    uint64_t *files_extracted;
    char *error;
    size_t error_size;
} WdosExtractState;

static bool host_extract_directory(WdosExtractState *state, uint32_t directory_inode);

static int host_extract_visitor(const char *name, uint8_t file_type, uint32_t inode, void *context) {
    (void)file_type;
    WdosExtractState *state = (WdosExtractState *)context;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return 0;
    }
    if (!host_entry_name_is_safe(name)) {
        snprintf(state->error, state->error_size, "unsafe DOS entry name '%s'", name);
        return 1;
    }
    char host_child[WDOS_HOST_PATH_MAX];
    if (!host_join_path(state->host_path, name, host_child, sizeof(host_child))) {
        snprintf(state->error, state->error_size, "host path is too long for '%s'", name);
        return 1;
    }
    char dos_child[WDOS_HOST_DOS_PATH_MAX];
    bool root_directory = strcmp(state->dos_path, "/") == 0;
    size_t dos_path_length = strlen(state->dos_path);
    size_t name_length = strlen(name);
    size_t child_length = root_directory
        ? 1 + name_length
        : dos_path_length + 1 + name_length;
    if (child_length + 1 > sizeof(dos_child)) {
        snprintf(state->error, state->error_size, "DOS path is too long for '%s'", name);
        return 1;
    }
    if (root_directory) {
        snprintf(dos_child, sizeof(dos_child), "/%s", name);
    } else {
        snprintf(dos_child, sizeof(dos_child), "%s/%s", state->dos_path, name);
    }
    Ext2Stat stat;
    int result = ext2_get_stat(state->volume, inode, &stat);
    if (result != EXT2_OK) {
        snprintf(state->error, state->error_size, "cannot stat '%s' (%d)", dos_child, result);
        return 1;
    }
    uint32_t type = stat.mode & EXT2_MODE_TYPE_MASK;
    if (type == EXT2_MODE_DIR) {
        if (state->depth >= WDOS_HOST_EXTRACT_MAX_DEPTH) {
            snprintf(state->error, state->error_size, "directory nesting too deep at '%s'", dos_child);
            return 1;
        }
        if (!wdos_host_make_directories(host_child, state->error, state->error_size)) {
            return 1;
        }
        WdosExtractState child = *state;
        child.dos_path = dos_child;
        child.host_path = host_child;
        child.depth = state->depth + 1;
        if (!host_extract_directory(&child, inode)) {
            return 1;
        }
    } else if (type == EXT2_MODE_FILE) {
        if (!host_extract_file(
            state->volume,
            inode,
            stat.size,
            host_child,
            state->error,
            state->error_size
        )) {
            return 1;
        }
        (*state->files_extracted)++;
    } else {
        snprintf(state->error, state->error_size, "unsupported entry type for '%s'", dos_child);
        return 1;
    }
    return 0;
}

static bool host_extract_directory(WdosExtractState *state, uint32_t directory_inode) {
    int result = ext2_read_dir(state->volume, directory_inode, host_extract_visitor, state);
    if (result == EXT2_OK) {
        return true;
    }
    if (result == 1) {
        return false;
    }
    snprintf(state->error, state->error_size, "cannot read directory '%s' (%d)", state->dos_path, result);
    return false;
}

bool wdos_host_extract_path(
    Ext2Volume *volume,
    const char *dos_path,
    const char *host_path,
    uint64_t *files_extracted,
    char *error,
    size_t error_size
) {
    if (volume == NULL || dos_path == NULL || host_path == NULL || host_path[0] == '\0') {
        host_set_error(error, error_size, "invalid extraction arguments");
        return false;
    }
    char normalized[256];
    if (strcmp(dos_path, "/") == 0) {
        strcpy(normalized, "/");
    } else if (!wdos_host_normalize_path(dos_path, normalized, sizeof(normalized))) {
        host_set_error(error, error_size, "invalid DOS path");
        return false;
    }
    uint32_t inode = EXT2_ROOT_INODE;
    if (strcmp(normalized, "/") != 0) {
        int result = ext2_resolve(volume, EXT2_ROOT_INODE, normalized, &inode);
        if (result != EXT2_OK) {
            snprintf(error, error_size, "cannot resolve '%s' (%d)", normalized, result);
            return false;
        }
    }
    Ext2Stat stat;
    int result = ext2_get_stat(volume, inode, &stat);
    if (result != EXT2_OK) {
        snprintf(error, error_size, "cannot stat '%s' (%d)", normalized, result);
        return false;
    }
    uint64_t count = 0;
    bool ok = false;
    uint32_t type = stat.mode & EXT2_MODE_TYPE_MASK;
    if (type == EXT2_MODE_DIR) {
        if (wdos_host_make_directories(host_path, error, error_size)) {
            WdosExtractState state;
            state.volume = volume;
            state.dos_path = normalized;
            state.host_path = host_path;
            state.depth = 0;
            state.files_extracted = &count;
            state.error = error;
            state.error_size = error_size;
            ok = host_extract_directory(&state, inode);
        }
    } else if (type == EXT2_MODE_FILE) {
        ok = host_extract_file(volume, inode, stat.size, host_path, error, error_size);
        if (ok) {
            count = 1;
        }
    } else {
        snprintf(error, error_size, "unsupported entry type for '%s'", normalized);
    }
    if (ok && files_extracted != NULL) {
        *files_extracted = count;
    }
    return ok;
}

bool wdos_host_make_directory(const char *path, char *error, size_t error_size) {
    if (path == NULL || path[0] == '\0') {
        return true;
    }
#ifdef _WIN32
    DWORD attributes = GetFileAttributesA(path);
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            return true;
        }
        host_set_error(error, error_size, "output path exists and is not a directory");
        return false;
    }
    if (_mkdir(path) != 0) {
        host_set_error(error, error_size, "cannot create output directory");
        return false;
    }
    return true;
#else
    struct stat status;
    if (stat(path, &status) == 0) {
        if (S_ISDIR(status.st_mode)) {
            return true;
        }
        host_set_error(error, error_size, "output path exists and is not a directory");
        return false;
    }
    if (mkdir(path, 0755) != 0) {
        host_set_error(error, error_size, "cannot create output directory");
        return false;
    }
    return true;
#endif
}

bool wdos_host_make_directories(const char *path, char *error, size_t error_size) {
    if (path == NULL) {
        host_set_error(error, error_size, "invalid output directory");
        return false;
    }
    size_t length = strlen(path);
    if (length == 0) {
        return true;
    }
    if (length >= WDOS_HOST_PATH_MAX) {
        host_set_error(error, error_size, "output path is too long");
        return false;
    }
    char buffer[WDOS_HOST_PATH_MAX];
    memcpy(buffer, path, length + 1);
    size_t start = 0;
    if (length >= 3 && buffer[1] == ':'
        && (buffer[2] == '/' || buffer[2] == '\\')) {
        start = 3;
    } else if (buffer[0] == '/' || buffer[0] == '\\') {
        start = 1;
    }
    for (size_t index = start; index <= length; index++) {
        char character = buffer[index];
        if (character != '/' && character != '\\' && character != '\0') {
            continue;
        }
        if (index == 0 || (buffer[index - 1] == '/' || buffer[index - 1] == '\\')) {
            if (character == '\0') {
                break;
            }
            continue;
        }
        if ((index == 1 && (buffer[0] == '/' || buffer[0] == '\\'))
            || (index == 2 && buffer[1] == ':')
            || (index == 3 && buffer[1] == ':' && (buffer[2] == '/' || buffer[2] == '\\'))) {
            if (character == '\0') {
                break;
            }
            continue;
        }
        char saved = buffer[index];
        buffer[index] = '\0';
        bool ok = wdos_host_make_directory(buffer, error, error_size);
        buffer[index] = saved;
        if (!ok) {
            return false;
        }
        if (character == '\0') {
            break;
        }
    }
    return true;
}
