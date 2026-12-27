#include "./ext2_internal.h"

static uint32_t ext2_inode_file_type(const uint8_t *inode_data) {
    uint32_t mode = ext2_le16(inode_data + EXT2_INODE_MODE);
    if ((mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR) {
        return EXT2_DIR_ENTRY_DIR;
    }
    if ((mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_SYMLINK) {
        return EXT2_DIR_ENTRY_SYMLINK;
    }
    return EXT2_DIR_ENTRY_FILE;
}

int ext2_open(Ext2Volume *volume, uint32_t inode, Ext2File *file) {
    if (volume == NULL || file == NULL) {
        return EXT2_ERR_INVALID;
    }
    int result = ext2_inode_read(volume, inode, file->inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    file->volume = volume;
    file->inode = inode;
    file->dirty = 0;
    return EXT2_OK;
}

int ext2_sync_file(Ext2File *file) {
    if (file == NULL || file->volume == NULL) {
        return EXT2_ERR_INVALID;
    }
    if (!file->dirty) {
        return EXT2_OK;
    }
    int result = ext2_inode_write(file->volume, file->inode, file->inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    file->dirty = 0;
    return EXT2_OK;
}

int ext2_close(Ext2File *file) {
    if (file == NULL || file->volume == NULL) {
        return EXT2_ERR_INVALID;
    }
    int result = ext2_sync_file(file);
    file->volume = NULL;
    return result;
}

uint64_t ext2_file_size(const Ext2File *file) {
    if (file == NULL) {
        return 0;
    }
    uint32_t mode = ext2_le16(file->inode_data + EXT2_INODE_MODE);
    return ext2_inode_size_of(file->inode_data, mode);
}

uint32_t ext2_file_mode(const Ext2File *file) {
    if (file == NULL) {
        return 0;
    }
    return ext2_le16(file->inode_data + EXT2_INODE_MODE);
}

static bool ext2_file_is_directory(const Ext2File *file) {
    return (ext2_file_mode(file) & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR;
}

int ext2_file_read(Ext2File *file, uint64_t offset, void *buffer, uint64_t length, uint64_t *bytes_read) {
    if (file == NULL || file->volume == NULL || bytes_read == NULL) {
        return EXT2_ERR_INVALID;
    }
    *bytes_read = 0;
    if (buffer == NULL && length != 0) {
        return EXT2_ERR_INVALID;
    }
    if (ext2_file_is_directory(file)) {
        return EXT2_ERR_ISDIR;
    }
    Ext2Volume *volume = file->volume;
    uint64_t size = ext2_file_size(file);
    if (offset >= size || length == 0) {
        return EXT2_OK;
    }
    if (length > size - offset) {
        length = size - offset;
    }
    uint32_t preferred_group = ext2_inode_group(volume, file->inode);
    uint8_t *destination = (uint8_t *)buffer;
    uint64_t remaining = length;
    uint64_t position = offset;
    while (remaining > 0) {
        uint32_t logical = (uint32_t)(position / volume->block_size);
        uint32_t block_offset = (uint32_t)(position % volume->block_size);
        uint64_t chunk = (uint64_t)volume->block_size - block_offset;
        if (chunk > remaining) {
            chunk = remaining;
        }
        uint32_t physical = 0;
        int result = ext2_inode_map_block(volume, file->inode_data, logical, false, preferred_group, &physical);
        if (result != EXT2_OK) {
            return result;
        }
        if (physical == 0) {
            for (uint64_t index = 0; index < chunk; index++) {
                destination[index] = 0;
            }
        } else {
            uint8_t *block = ext2_cache_get(volume, physical);
            if (block == NULL) {
                return EXT2_ERR_IO;
            }
            for (uint64_t index = 0; index < chunk; index++) {
                destination[index] = block[block_offset + index];
            }
        }
        destination += chunk;
        position += chunk;
        remaining -= chunk;
        *bytes_read += chunk;
    }
    if (!volume->device.read_only && volume->device.get_time != NULL) {
        ext2_put_le32(file->inode_data + EXT2_INODE_ATIME, ext2_now(volume));
        file->dirty = 1;
    }
    return EXT2_OK;
}

int ext2_file_write(
    Ext2File *file,
    uint64_t offset,
    const void *buffer,
    uint64_t length,
    uint64_t *bytes_written
) {
    if (file == NULL || file->volume == NULL || bytes_written == NULL) {
        return EXT2_ERR_INVALID;
    }
    *bytes_written = 0;
    if (buffer == NULL && length != 0) {
        return EXT2_ERR_INVALID;
    }
    if (ext2_file_is_directory(file)) {
        return EXT2_ERR_ISDIR;
    }
    if (length == 0) {
        return EXT2_OK;
    }
    if (length > UINT64_MAX - offset) {
        return EXT2_ERR_RANGE;
    }
    Ext2Volume *volume = file->volume;
    const uint8_t *source = (const uint8_t *)buffer;
    uint32_t preferred_group = ext2_inode_group(volume, file->inode);
    uint64_t remaining = length;
    uint64_t position = offset;
    int write_error = EXT2_OK;
    while (remaining > 0) {
        uint32_t logical = (uint32_t)(position / volume->block_size);
        uint32_t block_offset = (uint32_t)(position % volume->block_size);
        uint64_t chunk = (uint64_t)volume->block_size - block_offset;
        if (chunk > remaining) {
            chunk = remaining;
        }
        uint32_t physical = 0;
        int result = ext2_inode_map_block(volume, file->inode_data, logical, true, preferred_group, &physical);
        if (result != EXT2_OK) {
            write_error = result;
            break;
        }
        if (physical == 0) {
            write_error = EXT2_ERR_CORRUPT;
            break;
        }
        uint8_t *block = ext2_cache_get(volume, physical);
        if (block == NULL) {
            write_error = EXT2_ERR_IO;
            break;
        }
        for (uint64_t index = 0; index < chunk; index++) {
            block[block_offset + index] = source[index];
        }
        ext2_cache_mark_dirty(volume, physical);
        source += chunk;
        position += chunk;
        remaining -= chunk;
        *bytes_written += chunk;
    }
    uint32_t mode = ext2_le16(file->inode_data + EXT2_INODE_MODE);
    uint64_t old_size = ext2_inode_size_of(file->inode_data, mode);
    if (*bytes_written > 0 && position > old_size) {
        ext2_inode_set_size_value(file->inode_data, mode, position);
    }
    if (*bytes_written > 0 && volume->device.get_time != NULL) {
        ext2_inode_touch_times(file->inode_data, ext2_now(volume));
    }
    int commit_result = ext2_inode_write(volume, file->inode, file->inode_data);
    if (commit_result != EXT2_OK) {
        return commit_result;
    }
    file->dirty = 0;
    return write_error;
}

static int ext2_file_zero_block_tail(Ext2Volume *volume, Ext2File *file, uint64_t offset, uint64_t limit) {
    uint64_t block_size = volume->block_size;
    uint32_t logical = (uint32_t)(offset / block_size);
    uint32_t start = (uint32_t)(offset % block_size);
    uint32_t end = (uint32_t)(limit - (uint64_t)logical * block_size);
    uint32_t preferred_group = ext2_inode_group(volume, file->inode);
    uint32_t physical = 0;
    int result = ext2_inode_map_block(volume, file->inode_data, logical, false, preferred_group, &physical);
    if (result != EXT2_OK || physical == 0) {
        return result;
    }
    uint8_t *block = ext2_cache_get(volume, physical);
    if (block == NULL) {
        return EXT2_ERR_IO;
    }
    for (uint32_t index = start; index < end; index++) {
        block[index] = 0;
    }
    ext2_cache_mark_dirty(volume, physical);
    return EXT2_OK;
}

int ext2_file_truncate(Ext2File *file, uint64_t new_size) {
    if (file == NULL || file->volume == NULL) {
        return EXT2_ERR_INVALID;
    }
    if (ext2_file_is_directory(file)) {
        return EXT2_ERR_ISDIR;
    }
    Ext2Volume *volume = file->volume;
    uint64_t old_size = ext2_file_size(file);
    int result = ext2_inode_truncate_blocks(volume, file->inode_data, new_size);
    if (result != EXT2_OK) {
        return result;
    }
    uint64_t block_size = volume->block_size;
    if (new_size < old_size && new_size > 0 && (new_size % block_size) != 0) {
        uint64_t block_end = new_size + (block_size - new_size % block_size);
        result = ext2_file_zero_block_tail(volume, file, new_size, block_end);
        if (result != EXT2_OK) {
            return result;
        }
    } else if (new_size > old_size && old_size > 0 && (old_size % block_size) != 0) {
        uint64_t block_end = old_size + (block_size - old_size % block_size);
        uint64_t zero_end = new_size < block_end ? new_size : block_end;
        result = ext2_file_zero_block_tail(volume, file, old_size, zero_end);
        if (result != EXT2_OK) {
            return result;
        }
    }
    if (volume->device.get_time != NULL) {
        ext2_inode_touch_times(file->inode_data, ext2_now(volume));
    }
    result = ext2_inode_write(volume, file->inode, file->inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    file->dirty = 0;
    return EXT2_OK;
}

int ext2_create_file(Ext2Volume *volume, uint32_t directory_inode, const char *name, Ext2File *file) {
    if (volume == NULL || file == NULL || name == NULL) {
        return EXT2_ERR_INVALID;
    }
    int result = ext2_dir_validate_name(name);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t existing_inode = 0;
    uint8_t existing_type = 0;
    result = ext2_dir_lookup_entry(volume, directory_inode, name, &existing_inode, &existing_type);
    if (result == EXT2_OK) {
        return EXT2_ERR_EXIST;
    }
    if (result != EXT2_ERR_NOENT) {
        return result;
    }
    uint32_t group = ext2_inode_group(volume, directory_inode);
    uint32_t inode = 0;
    result = ext2_alloc_inode(volume, group, false, &inode);
    if (result != EXT2_OK) {
        return result;
    }
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    for (uint32_t index = 0; index < EXT2_INODE_CORE_SIZE; index++) {
        inode_data[index] = 0;
    }
    uint32_t now = ext2_now(volume);
    ext2_put_le16(inode_data + EXT2_INODE_MODE, EXT2_DEFAULT_FILE_MODE);
    ext2_put_le16(inode_data + EXT2_INODE_LINKS_COUNT, 1);
    ext2_inode_set_times_value(inode_data, now, now, now);
    result = ext2_inode_write(volume, inode, inode_data);
    if (result != EXT2_OK) {
        ext2_free_inode(volume, inode, false);
        return result;
    }
    result = ext2_dir_add_entry(volume, directory_inode, name, inode, EXT2_DIR_ENTRY_FILE);
    if (result != EXT2_OK) {
        ext2_free_inode(volume, inode, false);
        return result;
    }
    file->volume = volume;
    file->inode = inode;
    file->dirty = 0;
    for (uint32_t index = 0; index < EXT2_INODE_CORE_SIZE; index++) {
        file->inode_data[index] = inode_data[index];
    }
    return EXT2_OK;
}

static int ext2_release_inode(Ext2Volume *volume, uint32_t inode, bool is_directory) {
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    int result = ext2_inode_read(volume, inode, inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    result = ext2_inode_truncate_blocks(volume, inode_data, 0);
    if (result != EXT2_OK) {
        return result;
    }
    return ext2_free_inode(volume, inode, is_directory);
}

int ext2_delete_file(Ext2Volume *volume, uint32_t directory_inode, const char *name) {
    if (volume == NULL || name == NULL) {
        return EXT2_ERR_INVALID;
    }
    int result = ext2_dir_validate_name(name);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t inode = 0;
    uint8_t file_type = 0;
    result = ext2_dir_lookup_entry(volume, directory_inode, name, &inode, &file_type);
    if (result != EXT2_OK) {
        return result;
    }
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    result = ext2_inode_read(volume, inode, inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    if ((ext2_le16(inode_data + EXT2_INODE_MODE) & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR) {
        return EXT2_ERR_ISDIR;
    }
    result = ext2_dir_remove_entry(volume, directory_inode, name);
    if (result != EXT2_OK) {
        return result;
    }
    uint16_t links = ext2_le16(inode_data + EXT2_INODE_LINKS_COUNT);
    if (links > 1U) {
        ext2_put_le16(inode_data + EXT2_INODE_LINKS_COUNT, (uint16_t)(links - 1U));
        if (volume->device.get_time != NULL) {
            ext2_put_le32(inode_data + EXT2_INODE_CTIME, ext2_now(volume));
        }
        return ext2_inode_write(volume, inode, inode_data);
    }
    return ext2_release_inode(volume, inode, false);
}

int ext2_mkdir(Ext2Volume *volume, uint32_t directory_inode, const char *name, uint32_t *inode_out) {
    if (volume == NULL || name == NULL) {
        return EXT2_ERR_INVALID;
    }
    int result = ext2_dir_validate_name(name);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t existing_inode = 0;
    uint8_t existing_type = 0;
    result = ext2_dir_lookup_entry(volume, directory_inode, name, &existing_inode, &existing_type);
    if (result == EXT2_OK) {
        return EXT2_ERR_EXIST;
    }
    if (result != EXT2_ERR_NOENT) {
        return result;
    }
    uint32_t group = ext2_inode_group(volume, directory_inode);
    uint32_t inode = 0;
    result = ext2_alloc_inode(volume, group, true, &inode);
    if (result != EXT2_OK) {
        return result;
    }
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    for (uint32_t index = 0; index < EXT2_INODE_CORE_SIZE; index++) {
        inode_data[index] = 0;
    }
    uint32_t now = ext2_now(volume);
    ext2_put_le16(inode_data + EXT2_INODE_MODE, EXT2_DEFAULT_DIR_MODE);
    ext2_put_le16(inode_data + EXT2_INODE_LINKS_COUNT, 2);
    ext2_inode_set_times_value(inode_data, now, now, now);

    uint32_t physical = 0;
    result = ext2_inode_map_block(volume, inode_data, 0, true, group, &physical);
    if (result == EXT2_OK) {
        uint8_t *block = ext2_cache_get(volume, physical);
        if (block == NULL) {
            result = EXT2_ERR_IO;
        } else {
            for (uint32_t index = 0; index < volume->block_size; index++) {
                block[index] = 0;
            }
            ext2_put_le32(block + EXT2_DE_INODE, inode);
            ext2_put_le16(block + EXT2_DE_REC_LEN, 12);
            block[EXT2_DE_NAME_LEN] = 1;
            block[EXT2_DE_FILE_TYPE] = EXT2_DIR_ENTRY_DIR;
            block[EXT2_DE_NAME] = '.';

            uint8_t *parent_entry = block + 12;
            ext2_put_le32(parent_entry + EXT2_DE_INODE, directory_inode);
            ext2_put_le16(parent_entry + EXT2_DE_REC_LEN, (uint16_t)(volume->block_size - 12U));
            parent_entry[EXT2_DE_NAME_LEN] = 2;
            parent_entry[EXT2_DE_FILE_TYPE] = EXT2_DIR_ENTRY_DIR;
            parent_entry[EXT2_DE_NAME] = '.';
            parent_entry[EXT2_DE_NAME + 1] = '.';
            ext2_cache_mark_dirty(volume, physical);
        }
    }
    if (result == EXT2_OK) {
        uint32_t mode = ext2_le16(inode_data + EXT2_INODE_MODE);
        ext2_inode_set_size_value(inode_data, mode, volume->block_size);
        result = ext2_inode_write(volume, inode, inode_data);
    }
    if (result == EXT2_OK) {
        result = ext2_dir_add_entry(volume, directory_inode, name, inode, EXT2_DIR_ENTRY_DIR);
    }
    if (result == EXT2_OK) {
        uint8_t parent_data[EXT2_INODE_CORE_SIZE];
        result = ext2_inode_read(volume, directory_inode, parent_data);
        if (result == EXT2_OK) {
            uint16_t links = ext2_le16(parent_data + EXT2_INODE_LINKS_COUNT);
            ext2_put_le16(parent_data + EXT2_INODE_LINKS_COUNT, (uint16_t)(links + 1U));
            result = ext2_inode_write(volume, directory_inode, parent_data);
        }
    }
    if (result != EXT2_OK) {
        ext2_release_inode(volume, inode, true);
        return result;
    }
    if (inode_out != NULL) {
        *inode_out = inode;
    }
    return EXT2_OK;
}

int ext2_rmdir(Ext2Volume *volume, uint32_t directory_inode, const char *name) {
    if (volume == NULL || name == NULL) {
        return EXT2_ERR_INVALID;
    }
    int result = ext2_dir_validate_name(name);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t inode = 0;
    uint8_t file_type = 0;
    result = ext2_dir_lookup_entry(volume, directory_inode, name, &inode, &file_type);
    if (result != EXT2_OK) {
        return result;
    }
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    result = ext2_inode_read(volume, inode, inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    if ((ext2_le16(inode_data + EXT2_INODE_MODE) & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
        return EXT2_ERR_NOTDIR;
    }
    int empty = ext2_dir_is_empty(volume, inode);
    if (empty < 0) {
        return empty;
    }
    if (empty == 0) {
        return EXT2_ERR_NOTEMPTY;
    }
    result = ext2_dir_remove_entry(volume, directory_inode, name);
    if (result != EXT2_OK) {
        return result;
    }
    result = ext2_release_inode(volume, inode, true);
    if (result != EXT2_OK) {
        return result;
    }
    uint8_t parent_data[EXT2_INODE_CORE_SIZE];
    result = ext2_inode_read(volume, directory_inode, parent_data);
    if (result != EXT2_OK) {
        return result;
    }
    uint16_t links = ext2_le16(parent_data + EXT2_INODE_LINKS_COUNT);
    if (links > 0) {
        ext2_put_le16(parent_data + EXT2_INODE_LINKS_COUNT, (uint16_t)(links - 1U));
        result = ext2_inode_write(volume, directory_inode, parent_data);
    }
    return result;
}

int ext2_rename(
    Ext2Volume *volume,
    uint32_t old_directory_inode,
    const char *old_name,
    uint32_t new_directory_inode,
    const char *new_name
) {
    if (volume == NULL || old_name == NULL || new_name == NULL) {
        return EXT2_ERR_INVALID;
    }
    int result = ext2_dir_validate_name(old_name);
    if (result != EXT2_OK) {
        return result;
    }
    result = ext2_dir_validate_name(new_name);
    if (result != EXT2_OK) {
        return result;
    }
    if (old_directory_inode == new_directory_inode) {
        uint32_t left = 0;
        uint32_t right = 0;
        const char *a = old_name;
        const char *b = new_name;
        while (a[left] != '\0' && a[left] == b[left]) {
            left++;
        }
        while (b[right] != '\0') {
            right++;
        }
        if (left == right && old_name[left] == '\0') {
            return EXT2_OK;
        }
    }

    uint32_t source_inode = 0;
    uint8_t source_type = 0;
    result = ext2_dir_lookup_entry(volume, old_directory_inode, old_name, &source_inode, &source_type);
    if (result != EXT2_OK) {
        return result;
    }
    uint8_t source_data[EXT2_INODE_CORE_SIZE];
    result = ext2_inode_read(volume, source_inode, source_data);
    if (result != EXT2_OK) {
        return result;
    }
    bool source_is_dir = (ext2_le16(source_data + EXT2_INODE_MODE) & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR;

    if (source_is_dir) {
        uint32_t cursor = new_directory_inode;
        for (uint32_t guard = 0; guard <= volume->inodes_count; guard++) {
            if (cursor == source_inode) {
                return EXT2_ERR_INVALID;
            }
            if (cursor == EXT2_ROOT_INODE) {
                break;
            }
            uint32_t parent = 0;
            uint8_t parent_type = 0;
            int parent_result = ext2_dir_lookup_entry(volume, cursor, "..", &parent, &parent_type);
            if (parent_result != EXT2_OK || parent == cursor) {
                break;
            }
            cursor = parent;
        }
    }

    uint32_t target_inode = 0;
    uint8_t target_type = 0;
    int target_result = ext2_dir_lookup_entry(volume, new_directory_inode, new_name, &target_inode, &target_type);
    if (target_result == EXT2_OK) {
        if (target_inode == source_inode) {
            return EXT2_ERR_EXIST;
        }
        uint8_t target_data[EXT2_INODE_CORE_SIZE];
        result = ext2_inode_read(volume, target_inode, target_data);
        if (result != EXT2_OK) {
            return result;
        }
        bool target_is_dir = (ext2_le16(target_data + EXT2_INODE_MODE) & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR;
        if (target_is_dir != source_is_dir) {
            return EXT2_ERR_EXIST;
        }
        if (target_is_dir) {
            int empty = ext2_dir_is_empty(volume, target_inode);
            if (empty < 0) {
                return empty;
            }
            if (empty == 0) {
                return EXT2_ERR_NOTEMPTY;
            }
        }
        result = ext2_dir_remove_entry(volume, new_directory_inode, new_name);
        if (result != EXT2_OK) {
            return result;
        }
        if (target_is_dir) {
            result = ext2_release_inode(volume, target_inode, true);
            if (result != EXT2_OK) {
                return result;
            }
            uint8_t parent_data[EXT2_INODE_CORE_SIZE];
            result = ext2_inode_read(volume, new_directory_inode, parent_data);
            if (result == EXT2_OK) {
                uint16_t links = ext2_le16(parent_data + EXT2_INODE_LINKS_COUNT);
                if (links > 0) {
                    ext2_put_le16(parent_data + EXT2_INODE_LINKS_COUNT, (uint16_t)(links - 1U));
                    result = ext2_inode_write(volume, new_directory_inode, parent_data);
                }
            }
            if (result != EXT2_OK) {
                return result;
            }
        } else {
            uint16_t links = ext2_le16(target_data + EXT2_INODE_LINKS_COUNT);
            if (links > 1U) {
                ext2_put_le16(target_data + EXT2_INODE_LINKS_COUNT, (uint16_t)(links - 1U));
                if (volume->device.get_time != NULL) {
                    ext2_put_le32(target_data + EXT2_INODE_CTIME, ext2_now(volume));
                }
                result = ext2_inode_write(volume, target_inode, target_data);
            } else {
                result = ext2_release_inode(volume, target_inode, false);
            }
            if (result != EXT2_OK) {
                return result;
            }
        }
    } else if (target_result != EXT2_ERR_NOENT) {
        return target_result;
    }

    uint8_t entry_type = (uint8_t)ext2_inode_file_type(source_data);
    result = ext2_dir_add_entry(volume, new_directory_inode, new_name, source_inode, entry_type);
    if (result != EXT2_OK) {
        return result;
    }
    result = ext2_dir_remove_entry(volume, old_directory_inode, old_name);
    if (result != EXT2_OK) {
        return result;
    }

    if (source_is_dir && old_directory_inode != new_directory_inode) {
        result = ext2_dir_update_parent(volume, source_inode, new_directory_inode);
        if (result != EXT2_OK) {
            return result;
        }
        uint8_t directory_data[EXT2_INODE_CORE_SIZE];
        result = ext2_inode_read(volume, old_directory_inode, directory_data);
        if (result != EXT2_OK) {
            return result;
        }
        uint16_t old_links = ext2_le16(directory_data + EXT2_INODE_LINKS_COUNT);
        if (old_links > 0) {
            ext2_put_le16(directory_data + EXT2_INODE_LINKS_COUNT, (uint16_t)(old_links - 1U));
            result = ext2_inode_write(volume, old_directory_inode, directory_data);
            if (result != EXT2_OK) {
                return result;
            }
        }
        result = ext2_inode_read(volume, new_directory_inode, directory_data);
        if (result != EXT2_OK) {
            return result;
        }
        uint16_t new_links = ext2_le16(directory_data + EXT2_INODE_LINKS_COUNT);
        ext2_put_le16(directory_data + EXT2_INODE_LINKS_COUNT, (uint16_t)(new_links + 1U));
        result = ext2_inode_write(volume, new_directory_inode, directory_data);
    }
    if (result == EXT2_OK && volume->device.get_time != NULL) {
        uint8_t source_times[EXT2_INODE_CORE_SIZE];
        result = ext2_inode_read(volume, source_inode, source_times);
        if (result == EXT2_OK) {
            ext2_put_le32(source_times + EXT2_INODE_CTIME, ext2_now(volume));
            result = ext2_inode_write(volume, source_inode, source_times);
        }
    }
    return result;
}

int ext2_get_stat(Ext2Volume *volume, uint32_t inode, Ext2Stat *stat_out) {
    if (volume == NULL || stat_out == NULL) {
        return EXT2_ERR_INVALID;
    }
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    int result = ext2_inode_read(volume, inode, inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t mode = ext2_le16(inode_data + EXT2_INODE_MODE);
    stat_out->inode = inode;
    stat_out->mode = mode;
    stat_out->links_count = ext2_le16(inode_data + EXT2_INODE_LINKS_COUNT);
    stat_out->size = ext2_inode_size_of(inode_data, mode);
    stat_out->blocks_bytes = (uint64_t)ext2_le32(inode_data + EXT2_INODE_BLOCKS) * 512U;
    stat_out->atime = ext2_le32(inode_data + EXT2_INODE_ATIME);
    stat_out->mtime = ext2_le32(inode_data + EXT2_INODE_MTIME);
    stat_out->ctime = ext2_le32(inode_data + EXT2_INODE_CTIME);
    return EXT2_OK;
}

int ext2_set_times(Ext2Volume *volume, uint32_t inode, uint64_t atime, uint64_t mtime) {
    if (volume == NULL || inode == 0) {
        return EXT2_ERR_INVALID;
    }
    if (atime > 0xFFFFFFFFULL || mtime > 0xFFFFFFFFULL) {
        return EXT2_ERR_RANGE;
    }
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    int result = ext2_inode_read(volume, inode, inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    ext2_put_le32(inode_data + EXT2_INODE_ATIME, (uint32_t)atime);
    ext2_put_le32(inode_data + EXT2_INODE_MTIME, (uint32_t)mtime);
    ext2_put_le32(inode_data + EXT2_INODE_CTIME, ext2_now(volume));
    return ext2_inode_write(volume, inode, inode_data);
}

int ext2_resolve(Ext2Volume *volume, uint32_t start_inode, const char *path, uint32_t *inode_out) {
    if (volume == NULL || path == NULL || inode_out == NULL) {
        return EXT2_ERR_INVALID;
    }
    if (path[0] == '\0') {
        return EXT2_ERR_INVALID;
    }
    uint32_t current = path[0] == '/' ? EXT2_ROOT_INODE : start_inode;
    const char *cursor = path;
    while (*cursor == '/') {
        cursor++;
    }
    if (*cursor == '\0') {
        *inode_out = current;
        return EXT2_OK;
    }
    while (*cursor != '\0') {
        char component[EXT2_NAME_MAX + 1];
        uint32_t length = 0;
        while (*cursor != '\0' && *cursor != '/') {
            if (length >= EXT2_NAME_MAX) {
                return EXT2_ERR_NAMETOOLONG;
            }
            component[length++] = *cursor++;
        }
        component[length] = '\0';
        uint32_t next = 0;
        uint8_t file_type = 0;
        int result = ext2_dir_lookup_entry(volume, current, component, &next, &file_type);
        if (result != EXT2_OK) {
            return result;
        }
        current = next;
        while (*cursor == '/') {
            cursor++;
        }
    }
    *inode_out = current;
    return EXT2_OK;
}

int ext2_find_child(
    Ext2Volume *volume,
    uint32_t directory_inode,
    const char *name,
    uint32_t *inode_out,
    uint8_t *file_type_out
) {
    return ext2_dir_lookup_entry(volume, directory_inode, name, inode_out, file_type_out);
}
