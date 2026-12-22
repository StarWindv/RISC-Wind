#include "./ext2_internal.h"

uint32_t ext2_inode_group(const Ext2Volume *volume, uint32_t inode) {
    return (inode - 1U) / volume->inodes_per_group;
}

static int ext2_inode_location(
    Ext2Volume *volume,
    uint32_t inode,
    uint32_t *block_out,
    uint32_t *offset_out
) {
    if (inode < 1U || inode > volume->inodes_count) {
        return EXT2_ERR_RANGE;
    }
    uint32_t group = (inode - 1U) / volume->inodes_per_group;
    uint32_t index = (inode - 1U) % volume->inodes_per_group;
    uint8_t descriptor[EXT2_GROUP_DESC_SIZE];
    int result = ext2_group_desc_read(volume, group, descriptor);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t inode_table = ext2_le32(descriptor + EXT2_GD_INODE_TABLE);
    uint32_t table_offset = index * volume->inode_size;
    uint32_t block = inode_table + table_offset / volume->block_size;
    if (block >= volume->blocks_count) {
        return EXT2_ERR_CORRUPT;
    }
    *block_out = block;
    *offset_out = table_offset % volume->block_size;
    return EXT2_OK;
}

int ext2_inode_read(Ext2Volume *volume, uint32_t inode, uint8_t *inode_data) {
    uint32_t block = 0;
    uint32_t offset = 0;
    int result = ext2_inode_location(volume, inode, &block, &offset);
    if (result != EXT2_OK) {
        return result;
    }
    uint8_t *data = ext2_cache_get(volume, block);
    if (data == NULL) {
        return EXT2_ERR_IO;
    }
    for (uint32_t index = 0; index < EXT2_INODE_CORE_SIZE; index++) {
        inode_data[index] = data[offset + index];
    }
    return EXT2_OK;
}

int ext2_inode_write(Ext2Volume *volume, uint32_t inode, const uint8_t *inode_data) {
    uint32_t block = 0;
    uint32_t offset = 0;
    int result = ext2_inode_location(volume, inode, &block, &offset);
    if (result != EXT2_OK) {
        return result;
    }
    uint8_t *data = ext2_cache_get(volume, block);
    if (data == NULL) {
        return EXT2_ERR_IO;
    }
    for (uint32_t index = 0; index < EXT2_INODE_CORE_SIZE; index++) {
        data[offset + index] = inode_data[index];
    }
    ext2_cache_mark_dirty(volume, block);
    return EXT2_OK;
}

uint64_t ext2_inode_size_of(const uint8_t *inode_data, uint32_t mode) {
    uint64_t size = ext2_le32(inode_data + EXT2_INODE_SIZE);
    if ((mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_FILE) {
        size |= (uint64_t)ext2_le32(inode_data + EXT2_INODE_SIZE_HIGH) << 32;
    }
    return size;
}

void ext2_inode_set_size_value(uint8_t *inode_data, uint32_t mode, uint64_t size) {
    ext2_put_le32(inode_data + EXT2_INODE_SIZE, (uint32_t)size);
    if ((mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_FILE) {
        ext2_put_le32(inode_data + EXT2_INODE_SIZE_HIGH, (uint32_t)(size >> 32));
    } else {
        ext2_put_le32(inode_data + EXT2_INODE_SIZE_HIGH, 0);
    }
}

static uint32_t ext2_sectors_per_block(const Ext2Volume *volume) {
    return volume->block_size / 512U;
}

static int ext2_inode_add_blocks(Ext2Volume *volume, uint8_t *inode_data, int64_t sectors) {
    (void)volume;
    uint32_t current = ext2_le32(inode_data + EXT2_INODE_BLOCKS);
    uint64_t updated = (uint64_t)current;
    if (sectors >= 0) {
        updated += (uint64_t)sectors;
        if (updated > 0xFFFFFFFFULL) {
            return EXT2_ERR_NOSPC;
        }
    } else {
        uint64_t amount = (uint64_t)(-sectors);
        updated = updated >= amount ? updated - amount : 0;
    }
    ext2_put_le32(inode_data + EXT2_INODE_BLOCKS, (uint32_t)updated);
    return EXT2_OK;
}

static int ext2_indirect_read_entry(
    Ext2Volume *volume,
    uint32_t block,
    uint32_t index,
    uint32_t *value_out
) {
    if (block == 0 || block >= volume->blocks_count || index >= EXT2_POINTERS_PER_BLOCK) {
        return EXT2_ERR_CORRUPT;
    }
    uint8_t *data = ext2_cache_get(volume, block);
    if (data == NULL) {
        return EXT2_ERR_IO;
    }
    *value_out = ext2_le32(data + index * 4U);
    return EXT2_OK;
}

static int ext2_indirect_write_entry(
    Ext2Volume *volume,
    uint32_t block,
    uint32_t index,
    uint32_t value
) {
    if (block == 0 || block >= volume->blocks_count || index >= EXT2_POINTERS_PER_BLOCK) {
        return EXT2_ERR_CORRUPT;
    }
    uint8_t *data = ext2_cache_get(volume, block);
    if (data == NULL) {
        return EXT2_ERR_IO;
    }
    ext2_put_le32(data + index * 4U, value);
    ext2_cache_mark_dirty(volume, block);
    return EXT2_OK;
}

static int ext2_alloc_zeroed_block(Ext2Volume *volume, uint32_t preferred_group, uint32_t *block_out) {
    uint32_t block = 0;
    int result = ext2_alloc_block(volume, preferred_group, &block);
    if (result != EXT2_OK) {
        return result;
    }
    uint8_t *data = ext2_cache_get(volume, block);
    if (data == NULL) {
        return EXT2_ERR_IO;
    }
    for (uint32_t index = 0; index < volume->block_size; index++) {
        data[index] = 0;
    }
    ext2_cache_mark_dirty(volume, block);
    *block_out = block;
    return EXT2_OK;
}

static int ext2_map_pointer_block(
    Ext2Volume *volume,
    uint8_t *inode_data,
    uint32_t pointer_index,
    uint32_t entry_index,
    bool create,
    uint32_t preferred_group,
    uint32_t *physical_out
) {
    uint32_t indirect = ext2_inode_pointer(inode_data, pointer_index);
    if (indirect == 0) {
        if (!create) {
            *physical_out = 0;
            return EXT2_OK;
        }
        int result = ext2_alloc_zeroed_block(volume, preferred_group, &indirect);
        if (result != EXT2_OK) {
            return result;
        }
        ext2_inode_set_pointer_value(inode_data, pointer_index, indirect);
        result = ext2_inode_add_blocks(volume, inode_data, (int64_t)ext2_sectors_per_block(volume));
        if (result != EXT2_OK) {
            return result;
        }
    }
    uint32_t physical = 0;
    int result = ext2_indirect_read_entry(volume, indirect, entry_index, &physical);
    if (result != EXT2_OK) {
        return result;
    }
    if (physical == 0) {
        if (!create) {
            *physical_out = 0;
            return EXT2_OK;
        }
        result = ext2_alloc_zeroed_block(volume, preferred_group, &physical);
        if (result != EXT2_OK) {
            return result;
        }
        result = ext2_indirect_write_entry(volume, indirect, entry_index, physical);
        if (result != EXT2_OK) {
            return result;
        }
        result = ext2_inode_add_blocks(volume, inode_data, (int64_t)ext2_sectors_per_block(volume));
        if (result != EXT2_OK) {
            return result;
        }
    }
    *physical_out = physical;
    return EXT2_OK;
}

static int ext2_map_double_block(
    Ext2Volume *volume,
    uint8_t *inode_data,
    uint32_t entry_index,
    bool create,
    uint32_t preferred_group,
    uint32_t *physical_out
) {
    uint32_t outer_index = entry_index / EXT2_POINTERS_PER_BLOCK;
    uint32_t inner_index = entry_index % EXT2_POINTERS_PER_BLOCK;
    uint32_t pointer = ext2_inode_pointer(inode_data, EXT2_DOUBLE_INDIRECT_BLOCK);
    if (pointer == 0) {
        if (!create) {
            *physical_out = 0;
            return EXT2_OK;
        }
        int result = ext2_alloc_zeroed_block(volume, preferred_group, &pointer);
        if (result != EXT2_OK) {
            return result;
        }
        ext2_inode_set_pointer_value(inode_data, EXT2_DOUBLE_INDIRECT_BLOCK, pointer);
        result = ext2_inode_add_blocks(volume, inode_data, (int64_t)ext2_sectors_per_block(volume));
        if (result != EXT2_OK) {
            return result;
        }
    }
    uint32_t inner = 0;
    int result = ext2_indirect_read_entry(volume, pointer, outer_index, &inner);
    if (result != EXT2_OK) {
        return result;
    }
    if (inner == 0) {
        if (!create) {
            *physical_out = 0;
            return EXT2_OK;
        }
        result = ext2_alloc_zeroed_block(volume, preferred_group, &inner);
        if (result != EXT2_OK) {
            return result;
        }
        result = ext2_indirect_write_entry(volume, pointer, outer_index, inner);
        if (result != EXT2_OK) {
            return result;
        }
        result = ext2_inode_add_blocks(volume, inode_data, (int64_t)ext2_sectors_per_block(volume));
        if (result != EXT2_OK) {
            return result;
        }
    }
    uint32_t physical = 0;
    result = ext2_indirect_read_entry(volume, inner, inner_index, &physical);
    if (result != EXT2_OK) {
        return result;
    }
    if (physical == 0) {
        if (!create) {
            *physical_out = 0;
            return EXT2_OK;
        }
        result = ext2_alloc_zeroed_block(volume, preferred_group, &physical);
        if (result != EXT2_OK) {
            return result;
        }
        result = ext2_indirect_write_entry(volume, inner, inner_index, physical);
        if (result != EXT2_OK) {
            return result;
        }
        result = ext2_inode_add_blocks(volume, inode_data, (int64_t)ext2_sectors_per_block(volume));
        if (result != EXT2_OK) {
            return result;
        }
    }
    *physical_out = physical;
    return EXT2_OK;
}

static int ext2_map_triple_block(
    Ext2Volume *volume,
    uint8_t *inode_data,
    uint32_t entry_index,
    bool create,
    uint32_t preferred_group,
    uint32_t *physical_out
) {
    const uint32_t per_block = EXT2_POINTERS_PER_BLOCK;
    uint32_t first_index = entry_index / (per_block * per_block);
    uint32_t remainder = entry_index % (per_block * per_block);
    uint32_t second_index = remainder / per_block;
    uint32_t third_index = remainder % per_block;

    uint32_t first = ext2_inode_pointer(inode_data, EXT2_TRIPLE_INDIRECT_BLOCK);
    if (first == 0) {
        if (!create) {
            *physical_out = 0;
            return EXT2_OK;
        }
        int result = ext2_alloc_zeroed_block(volume, preferred_group, &first);
        if (result != EXT2_OK) {
            return result;
        }
        ext2_inode_set_pointer_value(inode_data, EXT2_TRIPLE_INDIRECT_BLOCK, first);
        result = ext2_inode_add_blocks(volume, inode_data, (int64_t)ext2_sectors_per_block(volume));
        if (result != EXT2_OK) {
            return result;
        }
    }
    uint32_t second = 0;
    int result = ext2_indirect_read_entry(volume, first, first_index, &second);
    if (result != EXT2_OK) {
        return result;
    }
    if (second == 0) {
        if (!create) {
            *physical_out = 0;
            return EXT2_OK;
        }
        result = ext2_alloc_zeroed_block(volume, preferred_group, &second);
        if (result != EXT2_OK) {
            return result;
        }
        result = ext2_indirect_write_entry(volume, first, first_index, second);
        if (result != EXT2_OK) {
            return result;
        }
        result = ext2_inode_add_blocks(volume, inode_data, (int64_t)ext2_sectors_per_block(volume));
        if (result != EXT2_OK) {
            return result;
        }
    }
    uint32_t third = 0;
    result = ext2_indirect_read_entry(volume, second, second_index, &third);
    if (result != EXT2_OK) {
        return result;
    }
    if (third == 0) {
        if (!create) {
            *physical_out = 0;
            return EXT2_OK;
        }
        result = ext2_alloc_zeroed_block(volume, preferred_group, &third);
        if (result != EXT2_OK) {
            return result;
        }
        result = ext2_indirect_write_entry(volume, second, second_index, third);
        if (result != EXT2_OK) {
            return result;
        }
        result = ext2_inode_add_blocks(volume, inode_data, (int64_t)ext2_sectors_per_block(volume));
        if (result != EXT2_OK) {
            return result;
        }
    }
    uint32_t physical = 0;
    result = ext2_indirect_read_entry(volume, third, third_index, &physical);
    if (result != EXT2_OK) {
        return result;
    }
    if (physical == 0) {
        if (!create) {
            *physical_out = 0;
            return EXT2_OK;
        }
        result = ext2_alloc_zeroed_block(volume, preferred_group, &physical);
        if (result != EXT2_OK) {
            return result;
        }
        result = ext2_indirect_write_entry(volume, third, third_index, physical);
        if (result != EXT2_OK) {
            return result;
        }
        result = ext2_inode_add_blocks(volume, inode_data, (int64_t)ext2_sectors_per_block(volume));
        if (result != EXT2_OK) {
            return result;
        }
    }
    *physical_out = physical;
    return EXT2_OK;
}

int ext2_inode_map_block(
    Ext2Volume *volume,
    uint8_t *inode_data,
    uint32_t logical_block,
    bool create,
    uint32_t preferred_group,
    uint32_t *physical_block
) {
    const uint32_t per_block = EXT2_POINTERS_PER_BLOCK;
    uint64_t max_blocks = (uint64_t)EXT2_DIRECT_BLOCKS
        + per_block
        + (uint64_t)per_block * per_block
        + (uint64_t)per_block * per_block * per_block;
    if ((uint64_t)logical_block >= max_blocks) {
        return EXT2_ERR_RANGE;
    }
    if (logical_block < EXT2_DIRECT_BLOCKS) {
        uint32_t physical = ext2_inode_pointer(inode_data, logical_block);
        if (physical == 0) {
            if (!create) {
                *physical_block = 0;
                return EXT2_OK;
            }
            int result = ext2_alloc_zeroed_block(volume, preferred_group, &physical);
            if (result != EXT2_OK) {
                return result;
            }
            ext2_inode_set_pointer_value(inode_data, logical_block, physical);
            result = ext2_inode_add_blocks(volume, inode_data, (int64_t)ext2_sectors_per_block(volume));
            if (result != EXT2_OK) {
                return result;
            }
        }
        *physical_block = physical;
        return EXT2_OK;
    }
    uint64_t relative = (uint64_t)logical_block - EXT2_DIRECT_BLOCKS;
    if (relative < per_block) {
        return ext2_map_pointer_block(
            volume,
            inode_data,
            EXT2_INDIRECT_BLOCK,
            (uint32_t)relative,
            create,
            preferred_group,
            physical_block
        );
    }
    relative -= per_block;
    uint64_t double_capacity = (uint64_t)per_block * per_block;
    if (relative < double_capacity) {
        return ext2_map_double_block(volume, inode_data, (uint32_t)relative, create, preferred_group, physical_block);
    }
    relative -= double_capacity;
    return ext2_map_triple_block(volume, inode_data, (uint32_t)relative, create, preferred_group, physical_block);
}

static int ext2_free_tree(
    Ext2Volume *volume,
    uint32_t block,
    uint32_t level,
    uint32_t keep,
    uint32_t *freed_out
) {
    if (block == 0) {
        return EXT2_OK;
    }
    if (block >= volume->blocks_count) {
        return EXT2_ERR_CORRUPT;
    }
    uint32_t capacity = 1;
    for (uint32_t index = 0; index < level; index++) {
        capacity *= EXT2_POINTERS_PER_BLOCK;
    }
    if (keep >= capacity) {
        return EXT2_OK;
    }
    const uint32_t per_block = EXT2_POINTERS_PER_BLOCK;
    for (uint32_t index = 0; index < per_block; index++) {
        uint32_t entry = 0;
        int result = ext2_indirect_read_entry(volume, block, index, &entry);
        if (result != EXT2_OK) {
            return result;
        }
        if (entry == 0) {
            continue;
        }
        if (level == 1U) {
            if (index < keep) {
                continue;
            }
            result = ext2_free_block(volume, entry);
            if (result != EXT2_OK) {
                return result;
            }
            (*freed_out)++;
            result = ext2_indirect_write_entry(volume, block, index, 0);
            if (result != EXT2_OK) {
                return result;
            }
        } else {
            uint32_t child_capacity = capacity / per_block;
            uint32_t child_keep = 0;
            if (index < keep) {
                uint32_t remaining = keep - index * child_capacity;
                child_keep = remaining < child_capacity ? remaining : child_capacity;
            }
            if (child_keep >= child_capacity) {
                continue;
            }
            result = ext2_free_tree(volume, entry, level - 1U, child_keep, freed_out);
            if (result != EXT2_OK) {
                return result;
            }
            if (child_keep == 0) {
                result = ext2_indirect_write_entry(volume, block, index, 0);
                if (result != EXT2_OK) {
                    return result;
                }
            }
        }
    }
    if (keep == 0) {
        int result = ext2_free_block(volume, block);
        if (result != EXT2_OK) {
            return result;
        }
        (*freed_out)++;
    }
    return EXT2_OK;
}

static int ext2_trim_directory_tree(
    Ext2Volume *volume,
    uint8_t *inode_data,
    uint32_t pointer_index,
    uint32_t level,
    uint64_t keep_blocks,
    uint32_t *freed_blocks
) {
    uint32_t root = ext2_inode_pointer(inode_data, pointer_index);
    if (root == 0) {
        return EXT2_OK;
    }
    uint64_t capacity = 1;
    for (uint32_t index = 0; index < level; index++) {
        capacity *= EXT2_POINTERS_PER_BLOCK;
    }
    if (keep_blocks >= capacity) {
        return EXT2_OK;
    }
    uint32_t keep = (uint32_t)keep_blocks;
    int result = ext2_free_tree(volume, root, level, keep, freed_blocks);
    if (result != EXT2_OK) {
        return result;
    }
    if (keep == 0) {
        ext2_inode_set_pointer_value(inode_data, pointer_index, 0);
    }
    return EXT2_OK;
}

int ext2_inode_truncate_blocks(Ext2Volume *volume, uint8_t *inode_data, uint64_t new_size) {
    uint32_t mode = ext2_le16(inode_data + EXT2_INODE_MODE);
    uint64_t old_size = ext2_inode_size_of(inode_data, mode);
    uint64_t block_size = volume->block_size;
    uint64_t kept_blocks = (new_size + block_size - 1U) / block_size;
    uint64_t old_blocks = (old_size + block_size - 1U) / block_size;
    if (kept_blocks >= old_blocks && new_size >= old_size) {
        ext2_inode_set_size_value(inode_data, mode, new_size);
        return EXT2_OK;
    }

    uint32_t direct_limit = EXT2_DIRECT_BLOCKS;
    const uint64_t per_block = EXT2_POINTERS_PER_BLOCK;
    uint32_t freed_blocks = 0;

    for (uint32_t index = 0; index < EXT2_DIRECT_BLOCKS; index++) {
        uint32_t physical = ext2_inode_pointer(inode_data, index);
        if (physical == 0) {
            continue;
        }
        if (index >= kept_blocks) {
            int result = ext2_free_block(volume, physical);
            if (result != EXT2_OK) {
                return result;
            }
            freed_blocks++;
            ext2_inode_set_pointer_value(inode_data, index, 0);
        }
    }

    uint64_t single_start = direct_limit;
    uint64_t single_capacity = per_block;
    if (kept_blocks <= single_start) {
        int result = ext2_trim_directory_tree(volume, inode_data, EXT2_INDIRECT_BLOCK, 1U, 0, &freed_blocks);
        if (result != EXT2_OK) {
            return result;
        }
    } else if (kept_blocks < single_start + single_capacity) {
        int result = ext2_trim_directory_tree(
            volume,
            inode_data,
            EXT2_INDIRECT_BLOCK,
            1U,
            kept_blocks - single_start,
            &freed_blocks
        );
        if (result != EXT2_OK) {
            return result;
        }
    }

    uint64_t double_start = single_start + single_capacity;
    uint64_t double_capacity = per_block * per_block;
    if (kept_blocks <= double_start) {
        int result = ext2_trim_directory_tree(volume, inode_data, EXT2_DOUBLE_INDIRECT_BLOCK, 2U, 0, &freed_blocks);
        if (result != EXT2_OK) {
            return result;
        }
    } else if (kept_blocks < double_start + double_capacity) {
        int result = ext2_trim_directory_tree(
            volume,
            inode_data,
            EXT2_DOUBLE_INDIRECT_BLOCK,
            2U,
            kept_blocks - double_start,
            &freed_blocks
        );
        if (result != EXT2_OK) {
            return result;
        }
    }

    uint64_t triple_start = double_start + double_capacity;
    if (kept_blocks <= triple_start) {
        int result = ext2_trim_directory_tree(volume, inode_data, EXT2_TRIPLE_INDIRECT_BLOCK, 3U, 0, &freed_blocks);
        if (result != EXT2_OK) {
            return result;
        }
    } else {
        int result = ext2_trim_directory_tree(
            volume,
            inode_data,
            EXT2_TRIPLE_INDIRECT_BLOCK,
            3U,
            kept_blocks - triple_start,
            &freed_blocks
        );
        if (result != EXT2_OK) {
            return result;
        }
    }

    int adjust = ext2_inode_add_blocks(
        volume,
        inode_data,
        -(int64_t)((uint64_t)freed_blocks * ext2_sectors_per_block(volume))
    );
    if (adjust != EXT2_OK) {
        return adjust;
    }
    ext2_inode_set_size_value(inode_data, mode, new_size);
    return EXT2_OK;
}
