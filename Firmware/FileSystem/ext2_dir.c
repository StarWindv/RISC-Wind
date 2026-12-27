#include "./ext2_internal.h"

int ext2_dir_validate_name(const char *name) {
    if (name == NULL) {
        return EXT2_ERR_INVALID;
    }
    uint32_t length = 0;
    while (name[length] != '\0') {
        if (name[length] == '/') {
            return EXT2_ERR_INVALID;
        }
        length++;
        if (length > EXT2_NAME_MAX) {
            return EXT2_ERR_NAMETOOLONG;
        }
    }
    if (length == 0) {
        return EXT2_ERR_INVALID;
    }
    if ((length == 1 && name[0] == '.')
        || (length == 2 && name[0] == '.' && name[1] == '.')) {
        return EXT2_ERR_INVALID;
    }
    return EXT2_OK;
}

static uint32_t ext2_name_length(const char *name) {
    uint32_t length = 0;
    while (name[length] != '\0') {
        length++;
    }
    return length;
}

static bool ext2_dir_inode_is_directory(const uint8_t *inode_data) {
    return (ext2_le16(inode_data + EXT2_INODE_MODE) & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR;
}

static int ext2_dir_read_inode(Ext2Volume *volume, uint32_t directory_inode, uint8_t *inode_data) {
    int result = ext2_inode_read(volume, directory_inode, inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    if (!ext2_dir_inode_is_directory(inode_data)) {
        return EXT2_ERR_NOTDIR;
    }
    return EXT2_OK;
}

static int ext2_dir_touch(Ext2Volume *volume, uint32_t directory_inode, uint8_t *inode_data) {
    if (volume->device.get_time == NULL) {
        return EXT2_OK;
    }
    ext2_inode_touch_times(inode_data, ext2_now(volume));
    return ext2_inode_write(volume, directory_inode, inode_data);
}

// Parses the next valid directory entry at *offset inside a block.
// Returns 1 when an entry was parsed, 0 at end of block, negative on corruption.
// An entry with inode 0 is returned as inode 0 so callers can skip or reuse it.
static int ext2_dir_next_entry(
    const uint8_t *block,
    uint32_t block_size,
    uint32_t *offset_io,
    uint32_t *inode_out,
    uint16_t *rec_len_out,
    uint8_t *name_len_out,
    uint8_t *file_type_out
) {
    uint32_t offset = *offset_io;
    if (offset + EXT2_DIR_ENTRY_HEADER_SIZE > block_size) {
        return 0;
    }
    uint32_t inode = ext2_le32(block + offset + EXT2_DE_INODE);
    uint16_t rec_len = ext2_le16(block + offset + EXT2_DE_REC_LEN);
    uint8_t name_len = block[offset + EXT2_DE_NAME_LEN];
    uint8_t file_type = block[offset + EXT2_DE_FILE_TYPE];
    if (rec_len < EXT2_DIR_ENTRY_HEADER_SIZE
        || (rec_len & 3U) != 0
        || rec_len > block_size - offset) {
        return EXT2_ERR_CORRUPT;
    }
    if ((uint32_t)name_len > (uint32_t)(rec_len - EXT2_DIR_ENTRY_HEADER_SIZE)) {
        return EXT2_ERR_CORRUPT;
    }
    *offset_io = offset + rec_len;
    *inode_out = inode;
    *rec_len_out = rec_len;
    *name_len_out = name_len;
    *file_type_out = file_type;
    return 1;
}

int ext2_dir_lookup_entry(
    Ext2Volume *volume,
    uint32_t directory_inode,
    const char *name,
    uint32_t *inode_out,
    uint8_t *file_type_out
) {
    if (volume == NULL || name == NULL) {
        return EXT2_ERR_INVALID;
    }
    uint32_t name_length = ext2_name_length(name);
    if (name_length == 0 || name_length > EXT2_NAME_MAX) {
        return EXT2_ERR_NOENT;
    }
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    int result = ext2_dir_read_inode(volume, directory_inode, inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t mode = ext2_le16(inode_data + EXT2_INODE_MODE);
    uint64_t size = ext2_inode_size_of(inode_data, mode);
    uint32_t blocks = (uint32_t)((size + volume->block_size - 1U) / volume->block_size);
    uint32_t preferred_group = ext2_inode_group(volume, directory_inode);
    for (uint32_t logical = 0; logical < blocks; logical++) {
        uint32_t physical = 0;
        result = ext2_inode_map_block(volume, inode_data, logical, false, preferred_group, &physical);
        if (result != EXT2_OK) {
            return result;
        }
        if (physical == 0) {
            continue;
        }
        uint8_t *block = ext2_cache_get(volume, physical);
        if (block == NULL) {
            return EXT2_ERR_IO;
        }
        uint32_t offset = 0;
        for (;;) {
            uint32_t inode = 0;
            uint16_t rec_len = 0;
            uint8_t entry_name_len = 0;
            uint8_t entry_file_type = 0;
            int next = ext2_dir_next_entry(
                block,
                volume->block_size,
                &offset,
                &inode,
                &rec_len,
                &entry_name_len,
                &entry_file_type
            );
            if (next < 0) {
                return next;
            }
            if (next == 0) {
                break;
            }
            if (inode == 0 || entry_name_len != name_length) {
                continue;
            }
            const uint8_t *entry_name = block + offset - rec_len + EXT2_DE_NAME;
            bool match = true;
            for (uint32_t index = 0; index < name_length; index++) {
                if (entry_name[index] != (uint8_t)name[index]) {
                    match = false;
                    break;
                }
            }
            if (match) {
                if (inode_out != NULL) {
                    *inode_out = inode;
                }
                if (file_type_out != NULL) {
                    *file_type_out = entry_file_type;
                }
                return EXT2_OK;
            }
        }
    }
    return EXT2_ERR_NOENT;
}

int ext2_read_dir(Ext2Volume *volume, uint32_t directory_inode, Ext2DirVisitor visitor, void *context) {
    if (volume == NULL || visitor == NULL) {
        return EXT2_ERR_INVALID;
    }
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    int result = ext2_dir_read_inode(volume, directory_inode, inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t mode = ext2_le16(inode_data + EXT2_INODE_MODE);
    uint64_t size = ext2_inode_size_of(inode_data, mode);
    uint32_t blocks = (uint32_t)((size + volume->block_size - 1U) / volume->block_size);
    uint32_t preferred_group = ext2_inode_group(volume, directory_inode);
    for (uint32_t logical = 0; logical < blocks; logical++) {
        uint32_t physical = 0;
        result = ext2_inode_map_block(volume, inode_data, logical, false, preferred_group, &physical);
        if (result != EXT2_OK) {
            return result;
        }
        if (physical == 0) {
            continue;
        }
        uint8_t *block = ext2_cache_get(volume, physical);
        if (block == NULL) {
            return EXT2_ERR_IO;
        }
        // Copy the block so a visiting callback cannot be invalidated by cache
        // eviction while the block is being parsed.
        uint8_t copy[EXT2_BLOCK_SIZE];
        for (uint32_t index = 0; index < volume->block_size; index++) {
            copy[index] = block[index];
        }
        uint32_t offset = 0;
        for (;;) {
            uint32_t inode = 0;
            uint16_t rec_len = 0;
            uint8_t entry_name_len = 0;
            uint8_t entry_file_type = 0;
            int next = ext2_dir_next_entry(
                copy,
                volume->block_size,
                &offset,
                &inode,
                &rec_len,
                &entry_name_len,
                &entry_file_type
            );
            if (next < 0) {
                return next;
            }
            if (next == 0) {
                break;
            }
            if (inode == 0) {
                continue;
            }
            char name[EXT2_NAME_MAX + 1];
            const uint8_t *entry_name = copy + offset - rec_len + EXT2_DE_NAME;
            for (uint32_t index = 0; index < entry_name_len; index++) {
                name[index] = (char)entry_name[index];
            }
            name[entry_name_len] = '\0';
            int visitor_result = visitor(name, entry_file_type, inode, context);
            if (visitor_result != 0) {
                return visitor_result;
            }
        }
    }
    return EXT2_OK;
}

int ext2_dir_add_entry(
    Ext2Volume *volume,
    uint32_t directory_inode,
    const char *name,
    uint32_t inode,
    uint8_t file_type
) {
    int result = ext2_dir_validate_name(name);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t name_length = ext2_name_length(name);
    uint32_t needed = EXT2_DIR_ENTRY_HEADER_SIZE + ext2_align4(name_length);
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    result = ext2_dir_read_inode(volume, directory_inode, inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t mode = ext2_le16(inode_data + EXT2_INODE_MODE);
    uint64_t size = ext2_inode_size_of(inode_data, mode);
    uint32_t blocks = (uint32_t)((size + volume->block_size - 1U) / volume->block_size);
    uint32_t preferred_group = ext2_inode_group(volume, directory_inode);

    for (uint32_t logical = 0; logical < blocks; logical++) {
        uint32_t physical = 0;
        result = ext2_inode_map_block(volume, inode_data, logical, false, preferred_group, &physical);
        if (result != EXT2_OK) {
            return result;
        }
        if (physical == 0) {
            continue;
        }
        uint8_t *block = ext2_cache_get(volume, physical);
        if (block == NULL) {
            return EXT2_ERR_IO;
        }
        uint32_t offset = 0;
        for (;;) {
            if (offset + EXT2_DIR_ENTRY_HEADER_SIZE > volume->block_size) {
                break;
            }
            uint32_t entry_inode = ext2_le32(block + offset + EXT2_DE_INODE);
            uint16_t rec_len = ext2_le16(block + offset + EXT2_DE_REC_LEN);
            uint8_t entry_name_len = block[offset + EXT2_DE_NAME_LEN];
            if (rec_len < EXT2_DIR_ENTRY_HEADER_SIZE
                || (rec_len & 3U) != 0
                || rec_len > volume->block_size - offset
                || (uint32_t)entry_name_len > (uint32_t)(rec_len - EXT2_DIR_ENTRY_HEADER_SIZE)) {
                return EXT2_ERR_CORRUPT;
            }
            uint32_t used = entry_inode == 0
                ? 0
                : EXT2_DIR_ENTRY_HEADER_SIZE + ext2_align4(entry_name_len);
            if (entry_inode == 0 && rec_len >= needed) {
                uint32_t remaining = rec_len - needed;
                if (remaining >= EXT2_DIR_ENTRY_HEADER_SIZE) {
                    uint8_t *remainder = block + offset + needed;
                    ext2_put_le32(remainder + EXT2_DE_INODE, 0);
                    ext2_put_le16(remainder + EXT2_DE_REC_LEN, (uint16_t)remaining);
                    remainder[EXT2_DE_NAME_LEN] = 0;
                    remainder[EXT2_DE_FILE_TYPE] = 0;
                    ext2_put_le16(block + offset + EXT2_DE_REC_LEN, (uint16_t)needed);
                }
                ext2_put_le32(block + offset + EXT2_DE_INODE, inode);
                block[offset + EXT2_DE_NAME_LEN] = (uint8_t)name_length;
                block[offset + EXT2_DE_FILE_TYPE] = file_type;
                for (uint32_t index = 0; index < name_length; index++) {
                    block[offset + EXT2_DE_NAME + index] = (uint8_t)name[index];
                }
                ext2_cache_mark_dirty(volume, physical);
                return ext2_dir_touch(volume, directory_inode, inode_data);
            }
            if (entry_inode != 0 && rec_len >= used + needed) {
                uint32_t remaining = rec_len - used;
                uint8_t *remainder = block + offset + used;
                ext2_put_le32(remainder + EXT2_DE_INODE, inode);
                ext2_put_le16(remainder + EXT2_DE_REC_LEN, (uint16_t)remaining);
                remainder[EXT2_DE_NAME_LEN] = (uint8_t)name_length;
                remainder[EXT2_DE_FILE_TYPE] = file_type;
                for (uint32_t index = 0; index < name_length; index++) {
                    remainder[EXT2_DE_NAME + index] = (uint8_t)name[index];
                }
                ext2_put_le16(block + offset + EXT2_DE_REC_LEN, (uint16_t)used);
                ext2_cache_mark_dirty(volume, physical);
                return ext2_dir_touch(volume, directory_inode, inode_data);
            }
            offset += rec_len;
        }
    }

    // No existing entry has room: append a fresh directory block.
    uint32_t new_logical = blocks;
    uint32_t physical = 0;
    result = ext2_inode_map_block(volume, inode_data, new_logical, true, preferred_group, &physical);
    if (result != EXT2_OK) {
        return result;
    }
    uint8_t *block = ext2_cache_get(volume, physical);
    if (block == NULL) {
        return EXT2_ERR_IO;
    }
    for (uint32_t index = 0; index < volume->block_size; index++) {
        block[index] = 0;
    }
    ext2_put_le32(block + EXT2_DE_INODE, inode);
    ext2_put_le16(block + EXT2_DE_REC_LEN, (uint16_t)volume->block_size);
    block[EXT2_DE_NAME_LEN] = (uint8_t)name_length;
    block[EXT2_DE_FILE_TYPE] = file_type;
    for (uint32_t index = 0; index < name_length; index++) {
        block[EXT2_DE_NAME + index] = (uint8_t)name[index];
    }
    ext2_cache_mark_dirty(volume, physical);

    ext2_inode_set_size_value(inode_data, mode, size + volume->block_size);
    if (volume->device.get_time != NULL) {
        ext2_inode_touch_times(inode_data, ext2_now(volume));
    }
    return ext2_inode_write(volume, directory_inode, inode_data);
}

int ext2_dir_remove_entry(Ext2Volume *volume, uint32_t directory_inode, const char *name) {
    int result = ext2_dir_validate_name(name);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t name_length = ext2_name_length(name);
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    result = ext2_dir_read_inode(volume, directory_inode, inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t mode = ext2_le16(inode_data + EXT2_INODE_MODE);
    uint64_t size = ext2_inode_size_of(inode_data, mode);
    uint32_t blocks = (uint32_t)((size + volume->block_size - 1U) / volume->block_size);
    uint32_t preferred_group = ext2_inode_group(volume, directory_inode);

    for (uint32_t logical = 0; logical < blocks; logical++) {
        uint32_t physical = 0;
        result = ext2_inode_map_block(volume, inode_data, logical, false, preferred_group, &physical);
        if (result != EXT2_OK) {
            return result;
        }
        if (physical == 0) {
            continue;
        }
        uint8_t *block = ext2_cache_get(volume, physical);
        if (block == NULL) {
            return EXT2_ERR_IO;
        }
        uint32_t offset = 0;
        uint32_t previous_offset = 0;
        bool has_previous = false;
        for (;;) {
            if (offset + EXT2_DIR_ENTRY_HEADER_SIZE > volume->block_size) {
                break;
            }
            uint32_t entry_inode = ext2_le32(block + offset + EXT2_DE_INODE);
            uint16_t rec_len = ext2_le16(block + offset + EXT2_DE_REC_LEN);
            uint8_t entry_name_len = block[offset + EXT2_DE_NAME_LEN];
            if (rec_len < EXT2_DIR_ENTRY_HEADER_SIZE
                || (rec_len & 3U) != 0
                || rec_len > volume->block_size - offset
                || (uint32_t)entry_name_len > (uint32_t)(rec_len - EXT2_DIR_ENTRY_HEADER_SIZE)) {
                return EXT2_ERR_CORRUPT;
            }
            if (entry_inode != 0 && entry_name_len == name_length) {
                bool match = true;
                const uint8_t *entry_name = block + offset + EXT2_DE_NAME;
                for (uint32_t index = 0; index < name_length; index++) {
                    if (entry_name[index] != (uint8_t)name[index]) {
                        match = false;
                        break;
                    }
                }
                if (match) {
                    if (has_previous) {
                        uint16_t previous_rec_len = ext2_le16(block + previous_offset + EXT2_DE_REC_LEN);
                        ext2_put_le16(
                            block + previous_offset + EXT2_DE_REC_LEN,
                            (uint16_t)(previous_rec_len + rec_len)
                        );
                    } else {
                        ext2_put_le32(block + offset + EXT2_DE_INODE, 0);
                    }
                    ext2_cache_mark_dirty(volume, physical);
                    return ext2_dir_touch(volume, directory_inode, inode_data);
                }
            }
            previous_offset = offset;
            has_previous = true;
            offset += rec_len;
        }
    }
    return EXT2_ERR_NOENT;
}

int ext2_dir_is_empty(Ext2Volume *volume, uint32_t directory_inode) {
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    int result = ext2_dir_read_inode(volume, directory_inode, inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t mode = ext2_le16(inode_data + EXT2_INODE_MODE);
    uint64_t size = ext2_inode_size_of(inode_data, mode);
    uint32_t blocks = (uint32_t)((size + volume->block_size - 1U) / volume->block_size);
    uint32_t preferred_group = ext2_inode_group(volume, directory_inode);
    for (uint32_t logical = 0; logical < blocks; logical++) {
        uint32_t physical = 0;
        result = ext2_inode_map_block(volume, inode_data, logical, false, preferred_group, &physical);
        if (result != EXT2_OK) {
            return result;
        }
        if (physical == 0) {
            continue;
        }
        uint8_t *block = ext2_cache_get(volume, physical);
        if (block == NULL) {
            return EXT2_ERR_IO;
        }
        uint32_t offset = 0;
        for (;;) {
            uint32_t entry_inode = 0;
            uint16_t rec_len = 0;
            uint8_t entry_name_len = 0;
            uint8_t entry_file_type = 0;
            int next = ext2_dir_next_entry(
                block,
                volume->block_size,
                &offset,
                &entry_inode,
                &rec_len,
                &entry_name_len,
                &entry_file_type
            );
            if (next < 0) {
                return next;
            }
            if (next == 0) {
                break;
            }
            if (entry_inode == 0) {
                continue;
            }
            const uint8_t *entry_name = block + offset - rec_len + EXT2_DE_NAME;
            bool is_dot = entry_name_len == 1 && entry_name[0] == '.';
            bool is_dotdot = entry_name_len == 2 && entry_name[0] == '.' && entry_name[1] == '.';
            if (!is_dot && !is_dotdot) {
                return 0;
            }
        }
    }
    return 1;
}

int ext2_dir_update_parent(Ext2Volume *volume, uint32_t directory_inode, uint32_t new_parent) {
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    int result = ext2_dir_read_inode(volume, directory_inode, inode_data);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t mode = ext2_le16(inode_data + EXT2_INODE_MODE);
    uint64_t size = ext2_inode_size_of(inode_data, mode);
    uint32_t blocks = (uint32_t)((size + volume->block_size - 1U) / volume->block_size);
    uint32_t preferred_group = ext2_inode_group(volume, directory_inode);
    for (uint32_t logical = 0; logical < blocks; logical++) {
        uint32_t physical = 0;
        result = ext2_inode_map_block(volume, inode_data, logical, false, preferred_group, &physical);
        if (result != EXT2_OK) {
            return result;
        }
        if (physical == 0) {
            continue;
        }
        uint8_t *block = ext2_cache_get(volume, physical);
        if (block == NULL) {
            return EXT2_ERR_IO;
        }
        uint32_t offset = 0;
        for (;;) {
            uint32_t entry_inode = 0;
            uint16_t rec_len = 0;
            uint8_t entry_name_len = 0;
            uint8_t entry_file_type = 0;
            int next = ext2_dir_next_entry(
                block,
                volume->block_size,
                &offset,
                &entry_inode,
                &rec_len,
                &entry_name_len,
                &entry_file_type
            );
            if (next < 0) {
                return next;
            }
            if (next == 0) {
                break;
            }
            if (entry_inode == 0 || entry_name_len != 2) {
                continue;
            }
            const uint8_t *entry_name = block + offset - rec_len + EXT2_DE_NAME;
            if (entry_name[0] == '.' && entry_name[1] == '.') {
                uint32_t entry_offset = offset - rec_len;
                ext2_put_le32(block + entry_offset + EXT2_DE_INODE, new_parent);
                ext2_cache_mark_dirty(volume, physical);
                return ext2_dir_touch(volume, directory_inode, inode_data);
            }
        }
    }
    return EXT2_ERR_CORRUPT;
}
