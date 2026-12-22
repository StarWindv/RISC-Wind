#include "./ext2_internal.h"

#ifndef EXT2_CHECK_MAX_BLOCKS
#define EXT2_CHECK_MAX_BLOCKS (1U << 20)
#endif

static uint8_t ext2_check_seen[EXT2_CHECK_MAX_BLOCKS / 8U];

static bool ext2_check_seen_get(uint32_t block) {
    return (ext2_check_seen[block >> 3U] & (uint8_t)(1U << (block & 7U))) != 0;
}

static void ext2_check_seen_set(uint32_t block, bool value) {
    uint8_t mask = (uint8_t)(1U << (block & 7U));
    if (value) {
        ext2_check_seen[block >> 3U] |= mask;
    } else {
        ext2_check_seen[block >> 3U] &= (uint8_t)~mask;
    }
}

static void ext2_check_clear_seen(void) {
    for (uint32_t index = 0; index < sizeof(ext2_check_seen); index++) {
        ext2_check_seen[index] = 0;
    }
}

static void ext2_check_error(Ext2CheckReport *report, const char *message) {
    if (report == NULL) {
        return;
    }
    report->errors++;
    if (report->first_error[0] == '\0') {
        uint32_t index = 0;
        while (index + 1U < sizeof(report->first_error) && message[index] != '\0') {
            report->first_error[index] = message[index];
            index++;
        }
        report->first_error[index] = '\0';
    }
}

static void ext2_check_repaired(Ext2CheckReport *report) {
    if (report != NULL) {
        report->repaired++;
    }
}

static uint32_t ext2_check_itable_blocks(const Ext2Volume *volume) {
    return (volume->inodes_per_group * volume->inode_size + volume->block_size - 1U) / volume->block_size;
}

static uint32_t ext2_check_gdt_blocks(const Ext2Volume *volume) {
    return (volume->group_count * EXT2_GROUP_DESC_SIZE + volume->block_size - 1U) / volume->block_size;
}

static bool ext2_check_block_is_metadata(
    const Ext2Volume *volume,
    uint32_t group,
    const uint8_t *descriptor,
    uint32_t block
) {
    uint32_t group_start = ext2_group_first_block(volume, group);
    if (ext2_group_has_super(group)) {
        uint32_t gdt_blocks = ext2_check_gdt_blocks(volume);
        if (block >= group_start && block < group_start + 1U + gdt_blocks) {
            return true;
        }
    }
    uint32_t block_bitmap = ext2_le32(descriptor + EXT2_GD_BLOCK_BITMAP);
    uint32_t inode_bitmap = ext2_le32(descriptor + EXT2_GD_INODE_BITMAP);
    uint32_t inode_table = ext2_le32(descriptor + EXT2_GD_INODE_TABLE);
    if (block == block_bitmap || block == inode_bitmap) {
        return true;
    }
    uint32_t table_blocks = ext2_check_itable_blocks(volume);
    return block >= inode_table && block < inode_table + table_blocks;
}

static bool ext2_check_group_descriptor_valid(
    const Ext2Volume *volume,
    uint32_t group,
    const uint8_t *descriptor
) {
    uint32_t group_start = ext2_group_first_block(volume, group);
    uint32_t group_blocks = ext2_group_block_count(volume, group);
    uint32_t group_end = group_start + group_blocks;
    uint32_t block_bitmap = ext2_le32(descriptor + EXT2_GD_BLOCK_BITMAP);
    uint32_t inode_bitmap = ext2_le32(descriptor + EXT2_GD_INODE_BITMAP);
    uint32_t inode_table = ext2_le32(descriptor + EXT2_GD_INODE_TABLE);
    uint32_t table_blocks = ext2_check_itable_blocks(volume);
    bool valid = block_bitmap >= group_start && block_bitmap < group_end;
    valid = valid && inode_bitmap >= group_start && inode_bitmap < group_end;
    valid = valid && inode_table >= group_start && inode_table < group_end;
    valid = valid && table_blocks <= group_end - inode_table;
    return valid;
}

static int ext2_check_mark_block(
    Ext2Volume *volume,
    Ext2CheckReport *report,
    uint32_t block,
    uint32_t *counted
) {
    if (block == 0 || block >= volume->blocks_count) {
        ext2_check_error(report, "inode references a block outside the volume");
        return EXT2_ERR_CORRUPT;
    }
    if (ext2_check_seen_get(block)) {
        ext2_check_error(report, "block is referenced more than once");
    } else {
        ext2_check_seen_set(block, true);
    }
    (*counted)++;
    return EXT2_OK;
}

static void ext2_check_walk_indirect(
    Ext2Volume *volume,
    Ext2CheckReport *report,
    uint32_t block,
    uint32_t level,
    uint32_t *counted
) {
    if (ext2_check_mark_block(volume, report, block, counted) != EXT2_OK) {
        return;
    }
    uint8_t *data = ext2_cache_get(volume, block);
    if (data == NULL) {
        ext2_check_error(report, "cannot read indirect block");
        return;
    }
    uint32_t pointers[EXT2_POINTERS_PER_BLOCK];
    for (uint32_t index = 0; index < EXT2_POINTERS_PER_BLOCK; index++) {
        pointers[index] = ext2_le32(data + index * 4U);
    }
    for (uint32_t index = 0; index < EXT2_POINTERS_PER_BLOCK; index++) {
        uint32_t entry = pointers[index];
        if (entry == 0) {
            continue;
        }
        if (level <= 1U) {
            ext2_check_mark_block(volume, report, entry, counted);
        } else {
            ext2_check_walk_indirect(volume, report, entry, level - 1U, counted);
        }
    }
}

static bool ext2_check_inode_allocated(Ext2Volume *volume, uint32_t inode) {
    uint32_t group = (inode - 1U) / volume->inodes_per_group;
    uint32_t index = (inode - 1U) % volume->inodes_per_group;
    uint8_t descriptor[EXT2_GROUP_DESC_SIZE];
    if (ext2_group_desc_read(volume, group, descriptor) != EXT2_OK) {
        return false;
    }
    uint32_t bitmap_block = ext2_le32(descriptor + EXT2_GD_INODE_BITMAP);
    uint8_t *bitmap = ext2_cache_get(volume, bitmap_block);
    if (bitmap == NULL) {
        return false;
    }
    return (bitmap[index >> 3U] & (uint8_t)(1U << (index & 7U))) != 0;
}

static void ext2_check_validate_inode(
    Ext2Volume *volume,
    Ext2CheckReport *report,
    bool repair,
    uint32_t inode
) {
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    if (ext2_inode_read(volume, inode, inode_data) != EXT2_OK) {
        ext2_check_error(report, "cannot read inode");
        return;
    }
    report->inodes_checked++;
    uint32_t mode = ext2_le16(inode_data + EXT2_INODE_MODE);
    uint32_t type = mode & EXT2_MODE_TYPE_MASK;
    if (type == 0) {
        ext2_check_error(report, "allocated inode has no mode");
        if (repair && inode >= volume->first_ino) {
            if (ext2_free_inode(volume, inode, false) == EXT2_OK) {
                ext2_check_repaired(report);
            }
        }
        return;
    }
    if (type != EXT2_MODE_FILE && type != EXT2_MODE_DIR && type != EXT2_MODE_SYMLINK) {
        return;
    }
    if (ext2_le16(inode_data + EXT2_INODE_LINKS_COUNT) == 0) {
        ext2_check_error(report, "allocated inode has zero link count");
    }
    uint32_t counted = 0;
    for (uint32_t index = 0; index < EXT2_INODE_POINTERS; index++) {
        uint32_t block = ext2_inode_pointer(inode_data, index);
        if (block == 0) {
            continue;
        }
        if (index < EXT2_DIRECT_BLOCKS) {
            ext2_check_mark_block(volume, report, block, &counted);
        } else if (index == EXT2_INDIRECT_BLOCK) {
            ext2_check_walk_indirect(volume, report, block, 1U, &counted);
        } else if (index == EXT2_DOUBLE_INDIRECT_BLOCK) {
            ext2_check_walk_indirect(volume, report, block, 2U, &counted);
        } else {
            ext2_check_walk_indirect(volume, report, block, 3U, &counted);
        }
    }
    uint32_t expected_sectors = counted * (volume->block_size / 512U);
    uint32_t recorded_sectors = ext2_le32(inode_data + EXT2_INODE_BLOCKS);
    if (expected_sectors != recorded_sectors) {
        ext2_check_error(report, "inode block count does not match its block tree");
        if (repair) {
            ext2_put_le32(inode_data + EXT2_INODE_BLOCKS, expected_sectors);
            if (ext2_inode_write(volume, inode, inode_data) == EXT2_OK) {
                ext2_check_repaired(report);
            }
        }
    }
}

static void ext2_check_validate_directory(
    Ext2Volume *volume,
    Ext2CheckReport *report,
    bool repair,
    uint32_t directory_inode
) {
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    if (ext2_inode_read(volume, directory_inode, inode_data) != EXT2_OK) {
        return;
    }
    uint32_t mode = ext2_le16(inode_data + EXT2_INODE_MODE);
    uint64_t size = ext2_inode_size_of(inode_data, mode);
    if (size == 0 || (size % volume->block_size) != 0) {
        ext2_check_error(report, "directory size is not a block multiple");
        return;
    }
    uint32_t blocks = (uint32_t)(size / volume->block_size);
    uint32_t preferred_group = ext2_inode_group(volume, directory_inode);
    uint32_t dot_count = 0;
    uint32_t dotdot_count = 0;
    uint32_t subdirectories = 0;
    bool has_filetype = (volume->feature_incompat & EXT2_FEATURE_INCOMPAT_FILETYPE) != 0;
    for (uint32_t logical = 0; logical < blocks; logical++) {
        uint32_t physical = 0;
        if (ext2_inode_map_block(volume, inode_data, logical, false, preferred_group, &physical) != EXT2_OK) {
            ext2_check_error(report, "cannot map directory block");
            continue;
        }
        if (physical == 0) {
            continue;
        }
        uint8_t *block_pointer = ext2_cache_get(volume, physical);
        if (block_pointer == NULL) {
            ext2_check_error(report, "cannot read directory block");
            continue;
        }
        uint8_t copy[EXT2_BLOCK_SIZE];
        for (uint32_t index = 0; index < volume->block_size; index++) {
            copy[index] = block_pointer[index];
        }
        bool modified = false;
        uint32_t offset = 0;
        while (offset + EXT2_DIR_ENTRY_HEADER_SIZE <= volume->block_size) {
            uint32_t entry_inode = ext2_le32(copy + offset + EXT2_DE_INODE);
            uint16_t rec_len = ext2_le16(copy + offset + EXT2_DE_REC_LEN);
            uint8_t name_len = copy[offset + EXT2_DE_NAME_LEN];
            uint8_t file_type = copy[offset + EXT2_DE_FILE_TYPE];
            if (rec_len < EXT2_DIR_ENTRY_HEADER_SIZE
                || (rec_len & 3U) != 0
                || rec_len > volume->block_size - offset
                || (uint32_t)name_len > (uint32_t)(rec_len - EXT2_DIR_ENTRY_HEADER_SIZE)) {
                ext2_check_error(report, "directory block has a corrupt entry");
                break;
            }
            const uint8_t *entry_name = copy + offset + EXT2_DE_NAME;
            if (entry_inode != 0 && name_len == 0) {
                ext2_check_error(report, "directory entry has an empty name");
            }
            if (entry_inode != 0) {
                bool is_dot = name_len == 1 && entry_name[0] == '.';
                bool is_dotdot = name_len == 2 && entry_name[0] == '.' && entry_name[1] == '.';
                if (is_dot) {
                    dot_count++;
                    if (entry_inode != directory_inode) {
                        ext2_check_error(report, "directory '.' entry has the wrong inode");
                        if (repair) {
                            ext2_put_le32(copy + offset + EXT2_DE_INODE, directory_inode);
                            modified = true;
                        }
                    }
                } else if (is_dotdot) {
                    dotdot_count++;
                    if (entry_inode > volume->inodes_count || !ext2_check_inode_allocated(volume, entry_inode)) {
                        ext2_check_error(report, "directory '..' points to a free inode");
                    } else {
                        uint8_t target_data[EXT2_INODE_CORE_SIZE];
                        if (ext2_inode_read(volume, entry_inode, target_data) == EXT2_OK
                            && (ext2_le16(target_data + EXT2_INODE_MODE) & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
                            ext2_check_error(report, "directory '..' does not point to a directory");
                        }
                    }
                } else {
                    if (entry_inode > volume->inodes_count || !ext2_check_inode_allocated(volume, entry_inode)) {
                        ext2_check_error(report, "directory entry points to a free inode");
                        if (repair) {
                            ext2_put_le32(copy + offset + EXT2_DE_INODE, 0);
                            modified = true;
                            entry_inode = 0;
                        }
                    }
                }
                if (entry_inode != 0) {
                    uint8_t target_data[EXT2_INODE_CORE_SIZE];
                    uint32_t target_type = EXT2_MODE_FILE;
                    if (ext2_inode_read(volume, entry_inode, target_data) == EXT2_OK) {
                        target_type = ext2_le16(target_data + EXT2_INODE_MODE) & EXT2_MODE_TYPE_MASK;
                    }
                    if (target_type == EXT2_MODE_DIR && !is_dot && !is_dotdot) {
                        subdirectories++;
                    }
                    if (has_filetype && file_type != EXT2_DIR_ENTRY_UNKNOWN) {
                        uint8_t expected_type = EXT2_DIR_ENTRY_FILE;
                        if (target_type == EXT2_MODE_DIR) {
                            expected_type = EXT2_DIR_ENTRY_DIR;
                        } else if (target_type == EXT2_MODE_SYMLINK) {
                            expected_type = EXT2_DIR_ENTRY_SYMLINK;
                        }
                        if (file_type != expected_type) {
                            ext2_check_error(report, "directory entry file type disagrees with inode mode");
                            if (repair) {
                                copy[offset + EXT2_DE_FILE_TYPE] = expected_type;
                                modified = true;
                            }
                        }
                    }
                }
            }
            offset += rec_len;
        }
        if (modified) {
            uint8_t *destination = ext2_cache_get(volume, physical);
            if (destination != NULL) {
                for (uint32_t index = 0; index < volume->block_size; index++) {
                    destination[index] = copy[index];
                }
                ext2_cache_mark_dirty(volume, physical);
                ext2_check_repaired(report);
            }
        }
    }
    if (dot_count != 1 || dotdot_count != 1) {
        ext2_check_error(report, "directory is missing '.' or '..' entries");
    }
    uint32_t expected_links = 2U + subdirectories;
    uint16_t links = ext2_le16(inode_data + EXT2_INODE_LINKS_COUNT);
    if (links != expected_links) {
        ext2_check_error(report, "directory link count mismatch");
        if (repair) {
            ext2_put_le16(inode_data + EXT2_INODE_LINKS_COUNT, (uint16_t)expected_links);
            if (ext2_inode_write(volume, directory_inode, inode_data) == EXT2_OK) {
                ext2_check_repaired(report);
            }
        }
    }
}

static int ext2_check_block_bitmaps(Ext2Volume *volume, Ext2CheckReport *report, bool repair) {
    uint32_t total_free = 0;
    for (uint32_t group = 0; group < volume->group_count; group++) {
        uint8_t descriptor[EXT2_GROUP_DESC_SIZE];
        int result = ext2_group_desc_read(volume, group, descriptor);
        if (result != EXT2_OK) {
            return result;
        }
        uint32_t group_start = ext2_group_first_block(volume, group);
        uint32_t group_blocks = ext2_group_block_count(volume, group);
        uint32_t bitmap_block = ext2_le32(descriptor + EXT2_GD_BLOCK_BITMAP);
        uint8_t *bitmap = ext2_cache_get(volume, bitmap_block);
        if (bitmap == NULL) {
            return EXT2_ERR_IO;
        }
        bool modified = false;
        uint32_t used = 0;
        for (uint32_t index = 0; index < group_blocks; index++) {
            uint32_t block = group_start + index;
            bool metadata = ext2_check_block_is_metadata(volume, group, descriptor, block);
            bool seen = ext2_check_seen_get(block);
            if (metadata && seen) {
                ext2_check_error(report, "metadata block is also referenced by an inode");
            }
            bool expected_used = metadata || seen;
            uint8_t mask = (uint8_t)(1U << (index & 7U));
            bool bit = (bitmap[index >> 3U] & mask) != 0;
            bool bit_after = bit;
            if (bit != expected_used) {
                ext2_check_error(report, "block bitmap disagrees with inode block references");
                if (repair) {
                    if (expected_used) {
                        bitmap[index >> 3U] |= mask;
                    } else {
                        bitmap[index >> 3U] &= (uint8_t)~mask;
                    }
                    bit_after = expected_used;
                    modified = true;
                    ext2_check_repaired(report);
                }
            }
            if (bit_after) {
                used++;
            }
            report->blocks_checked++;
        }
        if (modified) {
            ext2_cache_mark_dirty(volume, bitmap_block);
        }
        uint32_t free_blocks = group_blocks - used;
        total_free += free_blocks;
        uint16_t recorded_free = ext2_le16(descriptor + EXT2_GD_FREE_BLOCKS_COUNT);
        if (recorded_free != free_blocks) {
            ext2_check_error(report, "block group free block count mismatch");
            if (repair) {
                ext2_put_le16(descriptor + EXT2_GD_FREE_BLOCKS_COUNT, (uint16_t)free_blocks);
                result = ext2_group_desc_write(volume, group, descriptor);
                if (result != EXT2_OK) {
                    return result;
                }
                ext2_check_repaired(report);
            }
        }
    }
    if (volume->free_blocks_count != total_free) {
        ext2_check_error(report, "superblock free block count mismatch");
        if (repair) {
            volume->free_blocks_count = total_free;
            ext2_check_repaired(report);
        }
    }
    return EXT2_OK;
}

static int ext2_check_inode_bitmaps(Ext2Volume *volume, Ext2CheckReport *report, bool repair) {
    uint32_t total_free = 0;
    for (uint32_t group = 0; group < volume->group_count; group++) {
        uint8_t descriptor[EXT2_GROUP_DESC_SIZE];
        int result = ext2_group_desc_read(volume, group, descriptor);
        if (result != EXT2_OK) {
            return result;
        }
        uint32_t bitmap_block = ext2_le32(descriptor + EXT2_GD_INODE_BITMAP);
        uint8_t *bitmap = ext2_cache_get(volume, bitmap_block);
        if (bitmap == NULL) {
            return EXT2_ERR_IO;
        }
        uint32_t used = 0;
        uint32_t directories = 0;
        for (uint32_t index = 0; index < volume->inodes_per_group; index++) {
            uint32_t inode = group * volume->inodes_per_group + index + 1U;
            if (inode > volume->inodes_count) {
                break;
            }
            uint8_t mask = (uint8_t)(1U << (index & 7U));
            if ((bitmap[index >> 3U] & mask) == 0) {
                continue;
            }
            used++;
            if (inode >= 2U) {
                uint8_t inode_data[EXT2_INODE_CORE_SIZE];
                if (ext2_inode_read(volume, inode, inode_data) == EXT2_OK
                    && (ext2_le16(inode_data + EXT2_INODE_MODE) & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR) {
                    directories++;
                }
            }
        }
        uint32_t valid_inodes = volume->inodes_per_group;
        uint32_t group_start_inode = group * volume->inodes_per_group;
        if (group_start_inode >= volume->inodes_count) {
            valid_inodes = 0;
        } else if (volume->inodes_count - group_start_inode < valid_inodes) {
            valid_inodes = volume->inodes_count - group_start_inode;
        }
        uint32_t free_inodes = valid_inodes - used;
        total_free += free_inodes;
        uint16_t recorded_free = ext2_le16(descriptor + EXT2_GD_FREE_INODES_COUNT);
        uint16_t recorded_dirs = ext2_le16(descriptor + EXT2_GD_USED_DIRS_COUNT);
        bool changed = false;
        if (recorded_free != free_inodes) {
            ext2_check_error(report, "inode group free count mismatch");
            if (repair) {
                ext2_put_le16(descriptor + EXT2_GD_FREE_INODES_COUNT, (uint16_t)free_inodes);
                changed = true;
            }
        }
        if (recorded_dirs != directories) {
            ext2_check_error(report, "inode group directory count mismatch");
            if (repair) {
                ext2_put_le16(descriptor + EXT2_GD_USED_DIRS_COUNT, (uint16_t)directories);
                changed = true;
            }
        }
        if (changed) {
            result = ext2_group_desc_write(volume, group, descriptor);
            if (result != EXT2_OK) {
                return result;
            }
            ext2_check_repaired(report);
        }
    }
    if (volume->free_inodes_count != total_free) {
        ext2_check_error(report, "superblock free inode count mismatch");
        if (repair) {
            volume->free_inodes_count = total_free;
            ext2_check_repaired(report);
        }
    }
    return EXT2_OK;
}

int ext2_check(Ext2Volume *volume, bool repair, Ext2CheckReport *report) {
    if (volume == NULL || report == NULL) {
        return EXT2_ERR_INVALID;
    }
    for (uint32_t index = 0; index < sizeof(*report); index++) {
        ((uint8_t *)report)[index] = 0;
    }
    if (volume->block_size != EXT2_BLOCK_SIZE) {
        return EXT2_ERR_INVALID;
    }
    if (volume->blocks_count > EXT2_CHECK_MAX_BLOCKS) {
        ext2_check_error(report, "volume is larger than the check buffer supports");
        return EXT2_ERR_RANGE;
    }
    ext2_check_clear_seen();

    for (uint32_t group = 0; group < volume->group_count; group++) {
        uint8_t descriptor[EXT2_GROUP_DESC_SIZE];
        int result = ext2_group_desc_read(volume, group, descriptor);
        if (result != EXT2_OK) {
            return result;
        }
        if (!ext2_check_group_descriptor_valid(volume, group, descriptor)) {
            ext2_check_error(report, "group descriptor points outside its block group");
        }
    }

    // Pass 1: allocated inodes and block reference collection.
    for (uint32_t group = 0; group < volume->group_count; group++) {
        uint8_t descriptor[EXT2_GROUP_DESC_SIZE];
        int result = ext2_group_desc_read(volume, group, descriptor);
        if (result != EXT2_OK) {
            return result;
        }
        uint32_t bitmap_block = ext2_le32(descriptor + EXT2_GD_INODE_BITMAP);
        for (uint32_t index = 0; index < volume->inodes_per_group; index++) {
            uint32_t inode = group * volume->inodes_per_group + index + 1U;
            if (inode > volume->inodes_count) {
                break;
            }
            uint8_t *bitmap = ext2_cache_get(volume, bitmap_block);
            if (bitmap == NULL) {
                return EXT2_ERR_IO;
            }
            if ((bitmap[index >> 3U] & (uint8_t)(1U << (index & 7U))) == 0) {
                continue;
            }
            if (inode < volume->first_ino && inode != EXT2_ROOT_INODE) {
                continue;
            }
            ext2_check_validate_inode(volume, report, repair, inode);
        }
    }

    // Pass 2: directory entry validation and directory link counts.
    for (uint32_t group = 0; group < volume->group_count; group++) {
        uint8_t descriptor[EXT2_GROUP_DESC_SIZE];
        int result = ext2_group_desc_read(volume, group, descriptor);
        if (result != EXT2_OK) {
            return result;
        }
        uint32_t bitmap_block = ext2_le32(descriptor + EXT2_GD_INODE_BITMAP);
        for (uint32_t index = 0; index < volume->inodes_per_group; index++) {
            uint32_t inode = group * volume->inodes_per_group + index + 1U;
            if (inode > volume->inodes_count) {
                break;
            }
            uint8_t *bitmap = ext2_cache_get(volume, bitmap_block);
            if (bitmap == NULL) {
                return EXT2_ERR_IO;
            }
            if ((bitmap[index >> 3U] & (uint8_t)(1U << (index & 7U))) == 0) {
                continue;
            }
            if (inode < volume->first_ino && inode != EXT2_ROOT_INODE) {
                continue;
            }
            uint8_t inode_data[EXT2_INODE_CORE_SIZE];
            if (ext2_inode_read(volume, inode, inode_data) != EXT2_OK) {
                continue;
            }
            if ((ext2_le16(inode_data + EXT2_INODE_MODE) & EXT2_MODE_TYPE_MASK) != EXT2_MODE_DIR) {
                continue;
            }
            ext2_check_validate_directory(volume, report, repair, inode);
        }
    }

    // Pass 3: block bitmaps versus metadata and referenced blocks.
    int result = ext2_check_block_bitmaps(volume, report, repair);
    if (result != EXT2_OK) {
        return result;
    }
    // Pass 4: inode bitmap derived free counts and directory counts.
    result = ext2_check_inode_bitmaps(volume, report, repair);
    if (result != EXT2_OK) {
        return result;
    }
    if (repair) {
        result = ext2_sync(volume);
        if (result != EXT2_OK) {
            return result;
        }
    }
    return EXT2_OK;
}
