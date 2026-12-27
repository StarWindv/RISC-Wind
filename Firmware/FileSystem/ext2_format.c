#include "./ext2_internal.h"

typedef struct Ext2FormatPlan {
    uint64_t first_block;
    uint32_t block_size;
    uint32_t block_count;
    uint32_t blocks_per_group;
    uint32_t inodes_per_group;
    uint32_t inode_size;
    uint32_t first_ino;
    uint32_t group_count;
    uint32_t gdt_blocks;
    uint32_t itable_blocks;
    uint32_t uuid_seed;
} Ext2FormatPlan;

typedef struct Ext2GroupLayout {
    uint32_t start;
    uint32_t blocks;
    uint32_t block_bitmap;
    uint32_t inode_bitmap;
    uint32_t inode_table;
    uint32_t metadata_blocks;
    uint32_t data_start;
    uint32_t free_blocks;
    uint32_t free_inodes;
    bool has_super;
} Ext2GroupLayout;

static void ext2_format_group_layout(const Ext2FormatPlan *plan, uint32_t group, Ext2GroupLayout *layout) {
    layout->start = group * plan->blocks_per_group;
    uint32_t remaining = plan->block_count - layout->start;
    layout->blocks = remaining < plan->blocks_per_group ? remaining : plan->blocks_per_group;
    layout->has_super = ext2_group_has_super(group);
    uint32_t cursor = layout->start;
    if (layout->has_super) {
        cursor += 1U + plan->gdt_blocks;
    }
    layout->block_bitmap = cursor++;
    layout->inode_bitmap = cursor++;
    layout->inode_table = cursor;
    cursor += plan->itable_blocks;
    layout->metadata_blocks = cursor - layout->start;
    layout->data_start = cursor;
    uint32_t reserved_data = group == 0 ? 1U : 0U;
    layout->free_blocks = layout->blocks - layout->metadata_blocks - reserved_data;
    layout->free_inodes = plan->inodes_per_group - (group == 0 ? (plan->first_ino - 1U) : 0U);
}

static void ext2_format_uuid(uint8_t *uuid, uint32_t seed) {
    uint32_t state = seed;
    if (state == 0) {
        state = 0x9E3779B9U;
    }
    for (uint32_t index = 0; index < 16; index++) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        uuid[index] = (uint8_t)(state >> 24);
    }
    uuid[6] = (uint8_t)((uuid[6] & 0x0FU) | 0x40U);
    uuid[8] = (uint8_t)((uuid[8] & 0x3FU) | 0x80U);
}

static void ext2_format_build_superblock(
    const Ext2FormatPlan *plan,
    uint8_t *super,
    const char *volume_name,
    uint32_t free_blocks,
    uint32_t free_inodes,
    uint32_t inodes_count,
    uint32_t now
) {
    for (uint32_t index = 0; index < EXT2_SUPER_SIZE; index++) {
        super[index] = 0;
    }
    ext2_put_le32(super + EXT2_SUPER_INODES_COUNT, inodes_count);
    ext2_put_le32(super + EXT2_SUPER_BLOCKS_COUNT, plan->block_count);
    ext2_put_le32(super + EXT2_SUPER_R_BLOCKS_COUNT, 0);
    ext2_put_le32(super + EXT2_SUPER_FREE_BLOCKS_COUNT, free_blocks);
    ext2_put_le32(super + EXT2_SUPER_FREE_INODES_COUNT, free_inodes);
    ext2_put_le32(super + EXT2_SUPER_FIRST_DATA_BLOCK, 0);
    ext2_put_le32(super + EXT2_SUPER_LOG_BLOCK_SIZE, 2);
    ext2_put_le32(super + EXT2_SUPER_LOG_FRAG_SIZE, 2);
    ext2_put_le32(super + EXT2_SUPER_BLOCKS_PER_GROUP, plan->blocks_per_group);
    ext2_put_le32(super + EXT2_SUPER_FRAGS_PER_GROUP, plan->blocks_per_group);
    ext2_put_le32(super + EXT2_SUPER_INODES_PER_GROUP, plan->inodes_per_group);
    ext2_put_le32(super + EXT2_SUPER_MTIME, now);
    ext2_put_le32(super + EXT2_SUPER_WTIME, now);
    ext2_put_le16(super + EXT2_SUPER_MNT_COUNT, 0);
    ext2_put_le16(super + EXT2_SUPER_MAX_MNT_COUNT, 0xFFFFU);
    ext2_put_le16(super + EXT2_SUPER_OFFSET_MAGIC, EXT2_SUPER_MAGIC);
    ext2_put_le16(super + EXT2_SUPER_STATE, EXT2_SUPER_STATE_VALID);
    ext2_put_le16(super + EXT2_SUPER_ERRORS, EXT2_SUPER_ERRORS_CONTINUE);
    ext2_put_le16(super + EXT2_SUPER_MINOR_REV_LEVEL, 0);
    ext2_put_le32(super + EXT2_SUPER_LASTCHECK, now);
    ext2_put_le32(super + EXT2_SUPER_CREATOR_OS, EXT2_CREATOR_LINUX);
    ext2_put_le32(super + EXT2_SUPER_REV_LEVEL, EXT2_DYNAMIC_REV);
    ext2_put_le16(super + EXT2_SUPER_DEF_RESUID, 0);
    ext2_put_le16(super + EXT2_SUPER_DEF_RESGID, 0);
    ext2_put_le32(super + EXT2_SUPER_FIRST_INO, plan->first_ino);
    ext2_put_le16(super + EXT2_SUPER_INODE_SIZE, (uint16_t)plan->inode_size);
    ext2_put_le16(super + EXT2_SUPER_BLOCK_GROUP_NR, 0);
    ext2_put_le32(super + EXT2_SUPER_FEATURE_COMPAT, 0);
    ext2_put_le32(super + EXT2_SUPER_FEATURE_INCOMPAT, EXT2_FEATURE_INCOMPAT_FILETYPE);
    ext2_put_le32(
        super + EXT2_SUPER_FEATURE_RO_COMPAT,
        EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER | EXT2_FEATURE_RO_COMPAT_LARGE_FILE
    );
    uint8_t uuid[16];
    ext2_format_uuid(uuid, plan->uuid_seed);
    for (uint32_t index = 0; index < 16; index++) {
        super[EXT2_SUPER_UUID + index] = uuid[index];
    }
    if (volume_name != NULL) {
        uint32_t length = 0;
        while (length < 16 && volume_name[length] != '\0') {
            super[EXT2_SUPER_VOLUME_NAME + length] = (uint8_t)volume_name[length];
            length++;
        }
    }
}

static void ext2_format_build_group_descriptor(
    const Ext2FormatPlan *plan,
    uint32_t group,
    uint8_t *descriptor
) {
    Ext2GroupLayout layout;
    ext2_format_group_layout(plan, group, &layout);
    for (uint32_t index = 0; index < EXT2_GROUP_DESC_SIZE; index++) {
        descriptor[index] = 0;
    }
    ext2_put_le32(descriptor + EXT2_GD_BLOCK_BITMAP, layout.block_bitmap);
    ext2_put_le32(descriptor + EXT2_GD_INODE_BITMAP, layout.inode_bitmap);
    ext2_put_le32(descriptor + EXT2_GD_INODE_TABLE, layout.inode_table);
    ext2_put_le16(descriptor + EXT2_GD_FREE_BLOCKS_COUNT, (uint16_t)layout.free_blocks);
    ext2_put_le16(descriptor + EXT2_GD_FREE_INODES_COUNT, (uint16_t)layout.free_inodes);
    ext2_put_le16(descriptor + EXT2_GD_USED_DIRS_COUNT, group == 0 ? 1U : 0U);
}

static void ext2_format_fill_gdt_block(
    const Ext2FormatPlan *plan,
    uint32_t block_index,
    uint8_t *buffer
) {
    for (uint32_t index = 0; index < EXT2_BLOCK_SIZE; index++) {
        buffer[index] = 0;
    }
    uint32_t descriptors_per_block = EXT2_BLOCK_SIZE / EXT2_GROUP_DESC_SIZE;
    uint32_t first_group = block_index * descriptors_per_block;
    for (uint32_t offset = 0; offset < descriptors_per_block; offset++) {
        uint32_t group = first_group + offset;
        if (group >= plan->group_count) {
            break;
        }
        ext2_format_build_group_descriptor(
            plan,
            group,
            buffer + offset * EXT2_GROUP_DESC_SIZE
        );
    }
}

static int ext2_format_write(
    const Ext2Device *device,
    uint64_t first_block,
    uint32_t block,
    const uint8_t *buffer
) {
    return device->write_block(device->context, first_block + block, buffer) == 0 ? EXT2_OK : EXT2_ERR_IO;
}

static void ext2_format_root_inode(uint8_t *inode, uint32_t root_block, uint32_t now) {
    for (uint32_t index = 0; index < EXT2_INODE_CORE_SIZE; index++) {
        inode[index] = 0;
    }
    ext2_put_le16(inode + EXT2_INODE_MODE, EXT2_DEFAULT_DIR_MODE);
    ext2_put_le32(inode + EXT2_INODE_SIZE, EXT2_BLOCK_SIZE);
    ext2_inode_set_times_value(inode, now, now, now);
    ext2_put_le16(inode + EXT2_INODE_LINKS_COUNT, 2);
    ext2_put_le32(inode + EXT2_INODE_BLOCKS, EXT2_BLOCK_SIZE / 512U);
    ext2_put_le32(inode + EXT2_INODE_BLOCK, root_block);
}

int ext2_format(const Ext2Device *device, const Ext2FormatOptions *options) {
    if (device == NULL || options == NULL || device->write_block == NULL || device->read_block == NULL) {
        return EXT2_ERR_INVALID;
    }
    if (options->block_count == 0 || options->block_count > 0xFFFFFFFFULL) {
        return EXT2_ERR_INVALID;
    }
    Ext2FormatPlan plan;
    for (size_t index = 0; index < sizeof(plan); index++) {
        ((uint8_t *)&plan)[index] = 0;
    }
    plan.first_block = options->first_block;
    plan.block_size = EXT2_BLOCK_SIZE;
    plan.block_count = (uint32_t)options->block_count;
    plan.inode_size = EXT2_INODE_CORE_SIZE;
    plan.first_ino = 11;
    plan.blocks_per_group = options->blocks_per_group == 0
        ? EXT2_BLOCK_SIZE * 8U
        : options->blocks_per_group;
    if (plan.blocks_per_group == 0 || plan.blocks_per_group > EXT2_BLOCK_SIZE * 8U) {
        return EXT2_ERR_INVALID;
    }
    plan.group_count = (plan.block_count + plan.blocks_per_group - 1U) / plan.blocks_per_group;
    if (plan.group_count == 0) {
        return EXT2_ERR_INVALID;
    }
    plan.gdt_blocks = (plan.group_count * EXT2_GROUP_DESC_SIZE + EXT2_BLOCK_SIZE - 1U) / EXT2_BLOCK_SIZE;

    uint32_t inodes_per_group = options->inodes_per_group;
    if (inodes_per_group == 0) {
        uint64_t total_inodes = plan.block_count / 4U;
        uint64_t minimum = (uint64_t)plan.group_count * 32U;
        if (total_inodes < minimum) {
            total_inodes = minimum;
        }
        uint64_t per_group = (total_inodes + plan.group_count - 1U) / plan.group_count;
        per_group = (per_group + 31U) & ~31ULL;
        if (per_group < 32U) {
            per_group = 32U;
        }
        if (per_group * plan.group_count > 0xFFFFFFFFULL) {
            return EXT2_ERR_INVALID;
        }
        inodes_per_group = (uint32_t)per_group;
    } else if (inodes_per_group < 16U) {
        return EXT2_ERR_INVALID;
    }
    if (inodes_per_group > plan.blocks_per_group) {
        return EXT2_ERR_INVALID;
    }
    plan.inodes_per_group = inodes_per_group;
    plan.itable_blocks = (inodes_per_group * plan.inode_size + EXT2_BLOCK_SIZE - 1U) / EXT2_BLOCK_SIZE;
    uint64_t inodes_count = (uint64_t)plan.inodes_per_group * plan.group_count;
    if (inodes_count > 0xFFFFFFFFULL) {
        return EXT2_ERR_INVALID;
    }
    plan.uuid_seed = options->uuid_seed;
    if (plan.uuid_seed == 0) {
        plan.uuid_seed = 0x57494E44U ^ plan.block_count;
    }

    Ext2GroupLayout group0;
    ext2_format_group_layout(&plan, 0, &group0);
    if (group0.blocks <= group0.metadata_blocks) {
        return EXT2_ERR_NOSPC;
    }
    for (uint32_t group = 1; group < plan.group_count; group++) {
        Ext2GroupLayout layout;
        ext2_format_group_layout(&plan, group, &layout);
        if (layout.blocks < layout.metadata_blocks) {
            return EXT2_ERR_NOSPC;
        }
        if (layout.free_blocks > 0xFFFFU || layout.free_inodes > 0xFFFFU) {
            return EXT2_ERR_INVALID;
        }
    }
    if (group0.free_blocks > 0xFFFFU || group0.free_inodes > 0xFFFFU) {
        return EXT2_ERR_INVALID;
    }

    uint32_t free_blocks = 0;
    for (uint32_t group = 0; group < plan.group_count; group++) {
        Ext2GroupLayout layout;
        ext2_format_group_layout(&plan, group, &layout);
        free_blocks += layout.free_blocks;
    }
    uint32_t free_inodes = (uint32_t)inodes_count - (plan.first_ino - 1U);

    uint32_t now = ext2_device_now(device);
    uint8_t buffer[EXT2_BLOCK_SIZE];
    uint8_t super[EXT2_SUPER_SIZE];
    ext2_format_build_superblock(
        &plan,
        super,
        options->volume_name,
        free_blocks,
        free_inodes,
        (uint32_t)inodes_count,
        now
    );

    for (uint32_t group = 0; group < plan.group_count; group++) {
        Ext2GroupLayout layout;
        ext2_format_group_layout(&plan, group, &layout);
        if (!layout.has_super) {
            continue;
        }
        if (group == 0) {
            for (uint32_t index = 0; index < EXT2_BLOCK_SIZE; index++) {
                buffer[index] = 0;
            }
            for (uint32_t index = 0; index < EXT2_SUPER_SIZE; index++) {
                buffer[EXT2_SUPER_OFFSET + index] = super[index];
            }
            int result = ext2_format_write(device, plan.first_block, 0, buffer);
            if (result != EXT2_OK) {
                return result;
            }
        } else {
            for (uint32_t index = 0; index < EXT2_BLOCK_SIZE; index++) {
                buffer[index] = 0;
            }
            for (uint32_t index = 0; index < EXT2_SUPER_SIZE; index++) {
                buffer[index] = super[index];
            }
            int result = ext2_format_write(device, plan.first_block, layout.start, buffer);
            if (result != EXT2_OK) {
                return result;
            }
        }
        for (uint32_t gdt_index = 0; gdt_index < plan.gdt_blocks; gdt_index++) {
            ext2_format_fill_gdt_block(&plan, gdt_index, buffer);
            uint32_t base = group == 0 ? 1U : layout.start + 1U;
            int result = ext2_format_write(device, plan.first_block, base + gdt_index, buffer);
            if (result != EXT2_OK) {
                return result;
            }
        }
    }

    for (uint32_t group = 0; group < plan.group_count; group++) {
        Ext2GroupLayout layout;
        ext2_format_group_layout(&plan, group, &layout);

        // Block bitmap: mark metadata blocks (and the root data block for group 0).
        for (uint32_t index = 0; index < EXT2_BLOCK_SIZE; index++) {
            buffer[index] = 0;
        }
        uint32_t used_blocks = layout.metadata_blocks + (group == 0 ? 1U : 0U);
        for (uint32_t index = 0; index < used_blocks; index++) {
            buffer[index >> 3U] |= (uint8_t)(1U << (index & 7U));
        }
        for (uint32_t index = layout.blocks; index < EXT2_BLOCK_SIZE * 8U; index++) {
            buffer[index >> 3U] |= (uint8_t)(1U << (index & 7U));
        }
        int result = ext2_format_write(device, plan.first_block, layout.block_bitmap, buffer);
        if (result != EXT2_OK) {
            return result;
        }

        // Inode bitmap: reserved inodes 1..first_ino-1 live in group 0.
        for (uint32_t index = 0; index < EXT2_BLOCK_SIZE; index++) {
            buffer[index] = 0;
        }
        if (group == 0) {
            for (uint32_t inode = 1; inode < plan.first_ino; inode++) {
                uint32_t index = inode - 1U;
                buffer[index >> 3U] |= (uint8_t)(1U << (index & 7U));
            }
        }
        result = ext2_format_write(device, plan.first_block, layout.inode_bitmap, buffer);
        if (result != EXT2_OK) {
            return result;
        }

        // Inode table: zero blocks, then place the root inode in the first block.
        for (uint32_t table_block = 0; table_block < plan.itable_blocks; table_block++) {
            for (uint32_t index = 0; index < EXT2_BLOCK_SIZE; index++) {
                buffer[index] = 0;
            }
            if (group == 0 && table_block == 0) {
                uint8_t root_inode[EXT2_INODE_CORE_SIZE];
                ext2_format_root_inode(root_inode, layout.data_start, now);
                uint32_t root_offset = (EXT2_ROOT_INODE - 1U) * plan.inode_size;
                for (uint32_t index = 0; index < EXT2_INODE_CORE_SIZE; index++) {
                    buffer[root_offset + index] = root_inode[index];
                }
            }
            result = ext2_format_write(device, plan.first_block, layout.inode_table + table_block, buffer);
            if (result != EXT2_OK) {
                return result;
            }
        }

        if (group == 0) {
            // Root directory data block with "." and "..".
            for (uint32_t index = 0; index < EXT2_BLOCK_SIZE; index++) {
                buffer[index] = 0;
            }
            ext2_put_le32(buffer + EXT2_DE_INODE, EXT2_ROOT_INODE);
            ext2_put_le16(buffer + EXT2_DE_REC_LEN, 12);
            buffer[EXT2_DE_NAME_LEN] = 1;
            buffer[EXT2_DE_FILE_TYPE] = EXT2_DIR_ENTRY_DIR;
            buffer[EXT2_DE_NAME] = '.';

            uint8_t *dotdot = buffer + 12;
            ext2_put_le32(dotdot + EXT2_DE_INODE, EXT2_ROOT_INODE);
            ext2_put_le16(dotdot + EXT2_DE_REC_LEN, (uint16_t)(EXT2_BLOCK_SIZE - 12U));
            dotdot[EXT2_DE_NAME_LEN] = 2;
            dotdot[EXT2_DE_FILE_TYPE] = EXT2_DIR_ENTRY_DIR;
            dotdot[EXT2_DE_NAME] = '.';
            dotdot[EXT2_DE_NAME + 1] = '.';
            result = ext2_format_write(device, plan.first_block, layout.data_start, buffer);
            if (result != EXT2_OK) {
                return result;
            }
        }
    }
    return EXT2_OK;
}
