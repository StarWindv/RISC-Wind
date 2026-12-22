#include "wdos_host.h"

#include <stdlib.h>
#include <string.h>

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
    disk->block_size = WDOS_HOST_BLOCK_SIZE;
    disk->data_start_block = WDOS_SSD_DATA_START_BLOCK;
    disk->data_block_count = data_block_count;
    disk->total_block_count = total_blocks;
    return true;
}

bool wdos_host_disk_open(const char *path, WdosHostDisk *disk, char *error, size_t error_size) {
    if (path == NULL || disk == NULL) {
        host_set_error(error, error_size, "invalid disk arguments");
        return false;
    }
    memset(disk, 0, sizeof(*disk));
    FILE *file = fopen(path, "r+b");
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
    disk->block_size = block_size;
    disk->data_start_block = data_start_block;
    disk->data_block_count = data_block_count;
    disk->total_block_count = total_blocks;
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
    if (disk == NULL || disk->file == NULL || block >= disk->data_block_count) {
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

Ext2Device wdos_host_ext2_device(WdosHostDisk *disk) {
    Ext2Device device;
    device.context = disk;
    device.read_block = wdos_host_disk_read;
    device.write_block = wdos_host_disk_write;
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
    bool ok = true;
    for (;;) {
        size_t received = fread(buffer, 1, sizeof(buffer), source);
        if (received == 0) {
            if (ferror(source)) {
                ok = false;
            }
            break;
        }
        uint64_t written = 0;
        result = ext2_file_write(&file, offset, buffer, received, &written);
        if (result != EXT2_OK || written != received) {
            ok = false;
            break;
        }
        offset += written;
    }
    int close_result = ext2_close(&file);
    fclose(source);
    if (!ok || close_result != EXT2_OK) {
        snprintf(error, error_size, "write to '%s' failed", normalized);
        return false;
    }
    return true;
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
