#include "./ext2_internal.h"

uint32_t ext2_super_block_number(void) {
    return 0;
}

uint32_t ext2_group_first_block(const Ext2Volume *volume, uint32_t group) {
    return volume->first_data_block + group * volume->blocks_per_group;
}

uint32_t ext2_group_block_count(const Ext2Volume *volume, uint32_t group) {
    uint32_t first = ext2_group_first_block(volume, group);
    if (first >= volume->blocks_count) {
        return 0;
    }
    uint32_t remaining = volume->blocks_count - first;
    return remaining < volume->blocks_per_group ? remaining : volume->blocks_per_group;
}

static bool ext2_is_power_of(uint32_t value, uint32_t base) {
    if (value == 0) {
        return false;
    }
    while (value % base == 0) {
        value /= base;
    }
    return value == 1;
}

bool ext2_group_has_super(uint32_t group) {
    if (group == 0 || group == 1) {
        return true;
    }
    return ext2_is_power_of(group, 3)
        || ext2_is_power_of(group, 5)
        || ext2_is_power_of(group, 7);
}

int ext2_group_desc_read(Ext2Volume *volume, uint32_t group, uint8_t *descriptor) {
    if (group >= volume->group_count) {
        return EXT2_ERR_RANGE;
    }
    uint32_t byte_offset = group * EXT2_GROUP_DESC_SIZE;
    uint32_t gdt_start = volume->first_data_block + 1U;
    uint32_t block = gdt_start + (byte_offset / volume->block_size);
    uint32_t offset = byte_offset % volume->block_size;
    uint8_t *data = ext2_cache_get(volume, block);
    if (data == NULL) {
        return EXT2_ERR_IO;
    }
    for (uint32_t index = 0; index < EXT2_GROUP_DESC_SIZE; index++) {
        descriptor[index] = data[offset + index];
    }
    return EXT2_OK;
}

int ext2_group_desc_write(Ext2Volume *volume, uint32_t group, const uint8_t *descriptor) {
    if (group >= volume->group_count) {
        return EXT2_ERR_RANGE;
    }
    uint32_t byte_offset = group * EXT2_GROUP_DESC_SIZE;
    uint32_t gdt_start = volume->first_data_block + 1U;
    uint32_t block = gdt_start + (byte_offset / volume->block_size);
    uint32_t offset = byte_offset % volume->block_size;
    uint8_t *data = ext2_cache_get(volume, block);
    if (data == NULL) {
        return EXT2_ERR_IO;
    }
    for (uint32_t index = 0; index < EXT2_GROUP_DESC_SIZE; index++) {
        data[offset + index] = descriptor[index];
    }
    ext2_cache_mark_dirty(volume, block);
    return EXT2_OK;
}

int ext2_update_super_counts(Ext2Volume *volume) {
    if (volume != NULL && volume->device.read_only) {
        return EXT2_OK;
    }
    uint8_t *block = ext2_cache_get(volume, 0);
    if (block == NULL) {
        return EXT2_ERR_IO;
    }
    uint8_t *super = block + EXT2_SUPER_OFFSET;
    ext2_put_le32(super + EXT2_SUPER_FREE_BLOCKS_COUNT, volume->free_blocks_count);
    ext2_put_le32(super + EXT2_SUPER_FREE_INODES_COUNT, volume->free_inodes_count);
    if (volume->device.get_time != NULL) {
        ext2_put_le32(super + EXT2_SUPER_WTIME, ext2_now(volume));
    }
    ext2_cache_mark_dirty(volume, 0);
    return EXT2_OK;
}

int ext2_super_write(Ext2Volume *volume) {
    return ext2_update_super_counts(volume);
}

int ext2_mount(Ext2Volume *volume, const Ext2Device *device, uint64_t first_block) {
    if (volume == NULL || device == NULL || device->read_block == NULL || device->write_block == NULL) {
        return EXT2_ERR_INVALID;
    }
    for (size_t index = 0; index < sizeof(*volume); index++) {
        ((uint8_t *)volume)[index] = 0;
    }
    volume->device = *device;
    volume->first_block = first_block;

    uint8_t super_block[EXT2_BLOCK_SIZE];
    if (device->read_block(device->context, first_block, super_block) != 0) {
        return EXT2_ERR_IO;
    }
    const uint8_t *super = super_block + EXT2_SUPER_OFFSET;
    if (ext2_le16(super + EXT2_SUPER_OFFSET_MAGIC) != EXT2_SUPER_MAGIC) {
        return EXT2_ERR_INVALID;
    }
    uint32_t log_block_size = ext2_le32(super + EXT2_SUPER_LOG_BLOCK_SIZE);
    if (log_block_size != 2U) {
        return EXT2_ERR_INVALID;
    }
    volume->block_size = EXT2_BLOCK_SIZE;
    volume->blocks_count = ext2_le32(super + EXT2_SUPER_BLOCKS_COUNT);
    volume->inodes_count = ext2_le32(super + EXT2_SUPER_INODES_COUNT);
    volume->first_data_block = ext2_le32(super + EXT2_SUPER_FIRST_DATA_BLOCK);
    volume->blocks_per_group = ext2_le32(super + EXT2_SUPER_BLOCKS_PER_GROUP);
    volume->inodes_per_group = ext2_le32(super + EXT2_SUPER_INODES_PER_GROUP);
    volume->free_blocks_count = ext2_le32(super + EXT2_SUPER_FREE_BLOCKS_COUNT);
    volume->free_inodes_count = ext2_le32(super + EXT2_SUPER_FREE_INODES_COUNT);
    volume->feature_compat = ext2_le32(super + EXT2_SUPER_FEATURE_COMPAT);
    volume->feature_incompat = ext2_le32(super + EXT2_SUPER_FEATURE_INCOMPAT);
    volume->feature_ro_compat = ext2_le32(super + EXT2_SUPER_FEATURE_RO_COMPAT);

    uint32_t revision = ext2_le32(super + EXT2_SUPER_REV_LEVEL);
    if (revision == EXT2_GODD_OLD_REV) {
        volume->inode_size = EXT2_INODE_CORE_SIZE;
        volume->first_ino = 11U;
    } else if (revision == EXT2_DYNAMIC_REV) {
        volume->inode_size = ext2_le16(super + EXT2_SUPER_INODE_SIZE);
        volume->first_ino = ext2_le32(super + EXT2_SUPER_FIRST_INO);
    } else {
        return EXT2_ERR_INVALID;
    }

    bool valid = volume->blocks_count > 0
        && volume->inodes_count > 0
        && volume->first_data_block == 0
        && volume->blocks_per_group > 0
        && volume->blocks_per_group <= volume->block_size * 8U
        && volume->inodes_per_group > 0
        && volume->inodes_per_group <= volume->blocks_per_group
        && volume->inode_size >= EXT2_INODE_CORE_SIZE
        && volume->inode_size <= volume->block_size
        && (volume->block_size % volume->inode_size) == 0
        && volume->first_ino >= 2U
        && volume->first_ino <= volume->inodes_count;
    if (!valid) {
        return EXT2_ERR_INVALID;
    }
    if ((volume->feature_incompat & ~EXT2_FEATURE_INCOMPAT_FILETYPE) != 0) {
        return EXT2_ERR_INVALID;
    }
    if ((volume->feature_ro_compat & ~(EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER | EXT2_FEATURE_RO_COMPAT_LARGE_FILE)) != 0) {
        return EXT2_ERR_INVALID;
    }
    volume->group_count = (volume->blocks_count + volume->blocks_per_group - 1U) / volume->blocks_per_group;
    if (volume->group_count == 0) {
        return EXT2_ERR_INVALID;
    }

    uint32_t name_index = 0;
    while (name_index < 16U && super[EXT2_SUPER_VOLUME_NAME + name_index] != 0) {
        volume->volume_name[name_index] = (char)super[EXT2_SUPER_VOLUME_NAME + name_index];
        name_index++;
    }
    volume->volume_name[name_index] = '\0';

    // Seed block 0 (boot sector + superblock) into the cache.
    for (unsigned int index = 0; index < EXT2_BLOCK_SIZE; index++) {
        volume->cache_data[0][index] = super_block[index];
    }
    volume->cache[0].block = 0;
    volume->cache[0].stamp = 1;
    volume->cache[0].valid = 1;
    volume->cache[0].dirty = 0;
    volume->cache_clock = 1;
    if (!volume->device.read_only && volume->device.get_time != NULL) {
        ext2_put_le32(
            volume->cache_data[0] + EXT2_SUPER_OFFSET + EXT2_SUPER_MTIME,
            ext2_now(volume)
        );
        volume->cache[0].dirty = 1;
    }
    return EXT2_OK;
}

int ext2_unmount(Ext2Volume *volume) {
    if (volume == NULL || volume->block_size == 0) {
        return EXT2_ERR_INVALID;
    }
    int result = ext2_update_super_counts(volume);
    int flush_result = ext2_cache_flush(volume);
    if (result == EXT2_OK) {
        result = flush_result;
    }
    ext2_cache_invalidate(volume);
    volume->block_size = 0;
    return result;
}

int ext2_sync(Ext2Volume *volume) {
    if (volume == NULL || volume->block_size == 0) {
        return EXT2_ERR_INVALID;
    }
    int result = ext2_update_super_counts(volume);
    int flush_result = ext2_cache_flush(volume);
    return result != EXT2_OK ? result : flush_result;
}

void ext2_get_info(const Ext2Volume *volume, Ext2Info *info) {
    if (volume == NULL || info == NULL) {
        return;
    }
    info->total_blocks = volume->blocks_count;
    info->block_size = volume->block_size;
    info->free_blocks = volume->free_blocks_count;
    info->total_inodes = volume->inodes_count;
    info->free_inodes = volume->free_inodes_count;
    info->block_groups = volume->group_count;
    for (unsigned int index = 0; index < sizeof(info->volume_name); index++) {
        info->volume_name[index] = volume->volume_name[index];
    }
}

int ext2_alloc_block(Ext2Volume *volume, uint32_t preferred_group, uint32_t *block_out) {
    if (volume == NULL || block_out == NULL) {
        return EXT2_ERR_INVALID;
    }
    if (volume->free_blocks_count == 0) {
        return EXT2_ERR_NOSPC;
    }
    uint32_t start_group = volume->group_count == 0 ? 0 : preferred_group % volume->group_count;
    for (uint32_t attempt = 0; attempt < volume->group_count; attempt++) {
        uint32_t group = (start_group + attempt) % volume->group_count;
        uint8_t descriptor[EXT2_GROUP_DESC_SIZE];
        int result = ext2_group_desc_read(volume, group, descriptor);
        if (result != EXT2_OK) {
            return result;
        }
        if (ext2_le16(descriptor + EXT2_GD_FREE_BLOCKS_COUNT) == 0) {
            continue;
        }
        uint32_t bitmap_block = ext2_le32(descriptor + EXT2_GD_BLOCK_BITMAP);
        uint32_t group_start = ext2_group_first_block(volume, group);
        uint32_t group_blocks = ext2_group_block_count(volume, group);
        uint8_t *bitmap = ext2_cache_get(volume, bitmap_block);
        if (bitmap == NULL) {
            return EXT2_ERR_IO;
        }
        uint32_t byte_count = (group_blocks + 7U) / 8U;
        for (uint32_t byte_index = 0; byte_index < byte_count; byte_index++) {
            if (bitmap[byte_index] == 0xFFU) {
                continue;
            }
            for (uint32_t bit = 0; bit < 8U; bit++) {
                uint32_t index = byte_index * 8U + bit;
                if (index >= group_blocks) {
                    break;
                }
                if ((bitmap[byte_index] & (uint8_t)(1U << bit)) != 0) {
                    continue;
                }
                bitmap[byte_index] |= (uint8_t)(1U << bit);
                ext2_cache_mark_dirty(volume, bitmap_block);
                uint16_t free_count = ext2_le16(descriptor + EXT2_GD_FREE_BLOCKS_COUNT);
                ext2_put_le16(descriptor + EXT2_GD_FREE_BLOCKS_COUNT, (uint16_t)(free_count - 1U));
                result = ext2_group_desc_write(volume, group, descriptor);
                if (result != EXT2_OK) {
                    return result;
                }
                volume->free_blocks_count--;
                volume->block_group_hint = group;
                *block_out = group_start + index;
                return EXT2_OK;
            }
        }
        return EXT2_ERR_CORRUPT;
    }
    return EXT2_ERR_NOSPC;
}

int ext2_free_block(Ext2Volume *volume, uint32_t block) {
    if (volume == NULL) {
        return EXT2_ERR_INVALID;
    }
    if (block < volume->first_data_block || block >= volume->blocks_count) {
        return EXT2_ERR_RANGE;
    }
    uint32_t relative = block - volume->first_data_block;
    uint32_t group = relative / volume->blocks_per_group;
    uint32_t index = relative % volume->blocks_per_group;
    uint8_t descriptor[EXT2_GROUP_DESC_SIZE];
    int result = ext2_group_desc_read(volume, group, descriptor);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t bitmap_block = ext2_le32(descriptor + EXT2_GD_BLOCK_BITMAP);
    uint8_t *bitmap = ext2_cache_get(volume, bitmap_block);
    if (bitmap == NULL) {
        return EXT2_ERR_IO;
    }
    uint8_t mask = (uint8_t)(1U << (index & 7U));
    if ((bitmap[index >> 3U] & mask) == 0) {
        return EXT2_ERR_CORRUPT;
    }
    bitmap[index >> 3U] &= (uint8_t)~mask;
    ext2_cache_mark_dirty(volume, bitmap_block);
    uint16_t free_count = ext2_le16(descriptor + EXT2_GD_FREE_BLOCKS_COUNT);
    ext2_put_le16(descriptor + EXT2_GD_FREE_BLOCKS_COUNT, (uint16_t)(free_count + 1U));
    result = ext2_group_desc_write(volume, group, descriptor);
    if (result != EXT2_OK) {
        return result;
    }
    volume->free_blocks_count++;
    return EXT2_OK;
}

int ext2_alloc_inode(Ext2Volume *volume, uint32_t preferred_group, bool is_directory, uint32_t *inode_out) {
    if (volume == NULL || inode_out == NULL) {
        return EXT2_ERR_INVALID;
    }
    if (volume->free_inodes_count == 0) {
        return EXT2_ERR_NOSPC;
    }
    uint32_t start_group = volume->group_count == 0 ? 0 : preferred_group % volume->group_count;
    for (uint32_t attempt = 0; attempt < volume->group_count; attempt++) {
        uint32_t group = (start_group + attempt) % volume->group_count;
        uint8_t descriptor[EXT2_GROUP_DESC_SIZE];
        int result = ext2_group_desc_read(volume, group, descriptor);
        if (result != EXT2_OK) {
            return result;
        }
        if (ext2_le16(descriptor + EXT2_GD_FREE_INODES_COUNT) == 0) {
            continue;
        }
        uint32_t bitmap_block = ext2_le32(descriptor + EXT2_GD_INODE_BITMAP);
        uint32_t inode_table_block = ext2_le32(descriptor + EXT2_GD_INODE_TABLE);
        uint8_t *bitmap = ext2_cache_get(volume, bitmap_block);
        if (bitmap == NULL) {
            return EXT2_ERR_IO;
        }
        for (uint32_t index = 0; index < volume->inodes_per_group; index++) {
            uint32_t inode = group * volume->inodes_per_group + index + 1U;
            if (inode >= volume->inodes_count) {
                break;
            }
            if (inode < volume->first_ino) {
                continue;
            }
            uint8_t mask = (uint8_t)(1U << (index & 7U));
            if ((bitmap[index >> 3U] & mask) != 0) {
                continue;
            }
            bitmap[index >> 3U] |= mask;
            ext2_cache_mark_dirty(volume, bitmap_block);

            uint32_t table_offset = index * volume->inode_size;
            uint32_t table_block = inode_table_block + table_offset / volume->block_size;
            uint32_t in_block_offset = table_offset % volume->block_size;
            uint8_t *table = ext2_cache_get(volume, table_block);
            if (table == NULL) {
                return EXT2_ERR_IO;
            }
            for (uint32_t byte = 0; byte < volume->inode_size; byte++) {
                table[in_block_offset + byte] = 0;
            }
            ext2_cache_mark_dirty(volume, table_block);

            uint16_t free_inodes = ext2_le16(descriptor + EXT2_GD_FREE_INODES_COUNT);
            ext2_put_le16(descriptor + EXT2_GD_FREE_INODES_COUNT, (uint16_t)(free_inodes - 1U));
            if (is_directory) {
                uint16_t used_dirs = ext2_le16(descriptor + EXT2_GD_USED_DIRS_COUNT);
                ext2_put_le16(descriptor + EXT2_GD_USED_DIRS_COUNT, (uint16_t)(used_dirs + 1U));
            }
            result = ext2_group_desc_write(volume, group, descriptor);
            if (result != EXT2_OK) {
                return result;
            }
            volume->free_inodes_count--;
            volume->inode_group_hint = group;
            *inode_out = inode;
            return EXT2_OK;
        }
        return EXT2_ERR_CORRUPT;
    }
    return EXT2_ERR_NOSPC;
}

int ext2_free_inode(Ext2Volume *volume, uint32_t inode, bool is_directory) {
    if (volume == NULL) {
        return EXT2_ERR_INVALID;
    }
    if (inode < 1U || inode > volume->inodes_count) {
        return EXT2_ERR_RANGE;
    }
    uint32_t relative = inode - 1U;
    uint32_t group = relative / volume->inodes_per_group;
    uint32_t index = relative % volume->inodes_per_group;
    uint8_t descriptor[EXT2_GROUP_DESC_SIZE];
    int result = ext2_group_desc_read(volume, group, descriptor);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t bitmap_block = ext2_le32(descriptor + EXT2_GD_INODE_BITMAP);
    uint32_t inode_table_block = ext2_le32(descriptor + EXT2_GD_INODE_TABLE);
    uint8_t *bitmap = ext2_cache_get(volume, bitmap_block);
    if (bitmap == NULL) {
        return EXT2_ERR_IO;
    }
    uint8_t mask = (uint8_t)(1U << (index & 7U));
    if ((bitmap[index >> 3U] & mask) == 0) {
        return EXT2_ERR_CORRUPT;
    }
    bitmap[index >> 3U] &= (uint8_t)~mask;
    ext2_cache_mark_dirty(volume, bitmap_block);

    uint32_t table_offset = index * volume->inode_size;
    uint32_t table_block = inode_table_block + table_offset / volume->block_size;
    uint32_t in_block_offset = table_offset % volume->block_size;
    uint8_t *table = ext2_cache_get(volume, table_block);
    if (table == NULL) {
        return EXT2_ERR_IO;
    }
    for (uint32_t byte = 0; byte < volume->inode_size; byte++) {
        table[in_block_offset + byte] = 0;
    }
    ext2_cache_mark_dirty(volume, table_block);

    uint16_t free_inodes = ext2_le16(descriptor + EXT2_GD_FREE_INODES_COUNT);
    ext2_put_le16(descriptor + EXT2_GD_FREE_INODES_COUNT, (uint16_t)(free_inodes + 1U));
    if (is_directory) {
        uint16_t used_dirs = ext2_le16(descriptor + EXT2_GD_USED_DIRS_COUNT);
        if (used_dirs > 0) {
            ext2_put_le16(descriptor + EXT2_GD_USED_DIRS_COUNT, (uint16_t)(used_dirs - 1U));
        }
    }
    result = ext2_group_desc_write(volume, group, descriptor);
    if (result != EXT2_OK) {
        return result;
    }
    volume->free_inodes_count++;
    return EXT2_OK;
}
