#include "./ext2_internal.h"

typedef struct Ext2ResizeGeometry {
    uint32_t blocks_count;
    uint32_t blocks_per_group;
    uint32_t inodes_per_group;
    uint32_t inode_size;
    uint32_t first_ino;
    uint32_t itable_blocks;
    uint32_t gdt_blocks;
    uint32_t group_count;
} Ext2ResizeGeometry;

typedef struct Ext2ResizeGroupLayout {
    uint32_t start;
    uint32_t blocks;
    uint32_t block_bitmap;
    uint32_t inode_bitmap;
    uint32_t inode_table;
    uint32_t metadata_blocks;
    uint32_t free_blocks;
    uint32_t free_inodes;
    bool has_super;
} Ext2ResizeGroupLayout;

static void ext2_resize_layout_group(
    const Ext2ResizeGeometry *geometry,
    uint32_t group,
    Ext2ResizeGroupLayout *layout
) {
    layout->start = group * geometry->blocks_per_group;
    uint32_t remaining = geometry->blocks_count > layout->start
        ? geometry->blocks_count - layout->start
        : 0;
    layout->blocks = remaining < geometry->blocks_per_group ? remaining : geometry->blocks_per_group;
    layout->has_super = ext2_group_has_super(group);
    uint32_t cursor = layout->start;
    if (layout->has_super) {
        cursor += 1U + geometry->gdt_blocks;
    }
    layout->block_bitmap = cursor++;
    layout->inode_bitmap = cursor++;
    layout->inode_table = cursor;
    cursor += geometry->itable_blocks;
    layout->metadata_blocks = cursor - layout->start;
    uint32_t reserved_data = group == 0 ? 1U : 0U;
    layout->free_blocks = layout->blocks > layout->metadata_blocks + reserved_data
        ? layout->blocks - layout->metadata_blocks - reserved_data
        : 0;
    layout->free_inodes = geometry->inodes_per_group
        - (group == 0 ? (geometry->first_ino - 1U) : 0U);
}

static int ext2_resize_read(
    const Ext2Device *device,
    uint64_t first_block,
    uint32_t block,
    uint8_t *buffer
) {
    return device->read_block(device->context, first_block + block, buffer) == 0
        ? EXT2_OK
        : EXT2_ERR_IO;
}

static int ext2_resize_write(
    const Ext2Device *device,
    uint64_t first_block,
    uint32_t block,
    const uint8_t *buffer
) {
    return device->write_block(device->context, first_block + block, buffer) == 0
        ? EXT2_OK
        : EXT2_ERR_IO;
}

static int ext2_resize_read_descriptor(
    const Ext2Device *device,
    uint64_t first_block,
    uint32_t group,
    uint8_t descriptor[EXT2_GROUP_DESC_SIZE]
) {
    uint32_t byte_offset = group * EXT2_GROUP_DESC_SIZE;
    uint32_t block = 1U + byte_offset / EXT2_BLOCK_SIZE;
    uint32_t offset = byte_offset % EXT2_BLOCK_SIZE;
    uint8_t buffer[EXT2_BLOCK_SIZE];
    int result = ext2_resize_read(device, first_block, block, buffer);
    if (result != EXT2_OK) {
        return result;
    }
    for (uint32_t index = 0; index < EXT2_GROUP_DESC_SIZE; index++) {
        descriptor[index] = buffer[offset + index];
    }
    return EXT2_OK;
}

static int ext2_resize_clear_block_bits(
    const Ext2Device *device,
    uint64_t first_block,
    uint32_t bitmap_block,
    uint32_t first_bit,
    uint32_t end_bit
) {
    uint8_t bitmap[EXT2_BLOCK_SIZE];
    int result = ext2_resize_read(device, first_block, bitmap_block, bitmap);
    if (result != EXT2_OK) {
        return result;
    }
    for (uint32_t bit = first_bit; bit < end_bit; bit++) {
        bitmap[bit >> 3U] &= (uint8_t)~(1U << (bit & 7U));
    }
    return ext2_resize_write(device, first_block, bitmap_block, bitmap);
}

int ext2_resize(const Ext2Device *device, uint64_t first_block, uint64_t new_block_count) {
    if (device == NULL || device->read_block == NULL || device->write_block == NULL
        || new_block_count == 0 || new_block_count > 0xFFFFFFFFULL) {
        return EXT2_ERR_INVALID;
    }
    uint8_t block0[EXT2_BLOCK_SIZE];
    int result = ext2_resize_read(device, first_block, 0, block0);
    if (result != EXT2_OK) {
        return result;
    }
    const uint8_t *super = block0 + EXT2_SUPER_OFFSET;
    if (ext2_le16(super + EXT2_SUPER_OFFSET_MAGIC) != EXT2_SUPER_MAGIC
        || ext2_le32(super + EXT2_SUPER_LOG_BLOCK_SIZE) != 2U
        || ext2_le32(super + EXT2_SUPER_FIRST_DATA_BLOCK) != 0U) {
        return EXT2_ERR_INVALID;
    }
    uint32_t old_block_count = ext2_le32(super + EXT2_SUPER_BLOCKS_COUNT);
    uint32_t old_inode_count = ext2_le32(super + EXT2_SUPER_INODES_COUNT);
    uint32_t old_free_blocks = ext2_le32(super + EXT2_SUPER_FREE_BLOCKS_COUNT);
    uint32_t old_free_inodes = ext2_le32(super + EXT2_SUPER_FREE_INODES_COUNT);
    uint32_t blocks_per_group = ext2_le32(super + EXT2_SUPER_BLOCKS_PER_GROUP);
    uint32_t inodes_per_group = ext2_le32(super + EXT2_SUPER_INODES_PER_GROUP);
    uint32_t revision = ext2_le32(super + EXT2_SUPER_REV_LEVEL);
    uint32_t inode_size = 0;
    uint32_t first_ino = 0;
    if (revision == EXT2_GODD_OLD_REV) {
        inode_size = EXT2_INODE_CORE_SIZE;
        first_ino = 11U;
    } else if (revision == EXT2_DYNAMIC_REV) {
        inode_size = ext2_le16(super + EXT2_SUPER_INODE_SIZE);
        first_ino = ext2_le32(super + EXT2_SUPER_FIRST_INO);
    } else {
        return EXT2_ERR_INVALID;
    }
    uint32_t feature_incompat = ext2_le32(super + EXT2_SUPER_FEATURE_INCOMPAT);
    uint32_t feature_ro_compat = ext2_le32(super + EXT2_SUPER_FEATURE_RO_COMPAT);
    if ((feature_incompat & ~EXT2_FEATURE_INCOMPAT_FILETYPE) != 0
        || (feature_ro_compat & ~(EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER | EXT2_FEATURE_RO_COMPAT_LARGE_FILE)) != 0) {
        return EXT2_ERR_INVALID;
    }
    if (new_block_count <= old_block_count) {
        return EXT2_ERR_RANGE;
    }
    uint32_t new_blocks = (uint32_t)new_block_count;
    uint64_t itable_blocks_value = ((uint64_t)inodes_per_group * inode_size + EXT2_BLOCK_SIZE - 1U)
        / EXT2_BLOCK_SIZE;
    if (old_block_count == 0
        || old_inode_count == 0
        || blocks_per_group == 0
        || blocks_per_group > EXT2_BLOCK_SIZE * 8U
        || inodes_per_group == 0
        || inodes_per_group > blocks_per_group
        || inode_size < EXT2_INODE_CORE_SIZE
        || inode_size > EXT2_BLOCK_SIZE
        || (EXT2_BLOCK_SIZE % inode_size) != 0
        || first_ino < 2U
        || first_ino > old_inode_count
        || itable_blocks_value > blocks_per_group) {
        return EXT2_ERR_INVALID;
    }
    uint32_t itable_blocks = (uint32_t)itable_blocks_value;
    uint64_t old_group_count_value = ((uint64_t)old_block_count + blocks_per_group - 1U)
        / blocks_per_group;
    uint64_t new_group_count_value = ((uint64_t)new_blocks + blocks_per_group - 1U)
        / blocks_per_group;
    if (new_group_count_value > 0xFFFFFFFFULL) {
        return EXT2_ERR_INVALID;
    }
    uint32_t old_group_count = (uint32_t)old_group_count_value;
    uint32_t new_group_count = (uint32_t)new_group_count_value;
    uint64_t old_gdt_blocks_value = ((uint64_t)old_group_count * EXT2_GROUP_DESC_SIZE + EXT2_BLOCK_SIZE - 1U)
        / EXT2_BLOCK_SIZE;
    uint64_t new_gdt_blocks_value = ((uint64_t)new_group_count * EXT2_GROUP_DESC_SIZE + EXT2_BLOCK_SIZE - 1U)
        / EXT2_BLOCK_SIZE;
    if (old_gdt_blocks_value != new_gdt_blocks_value) {
        return EXT2_ERR_RANGE;
    }
    uint32_t gdt_blocks = (uint32_t)old_gdt_blocks_value;

    Ext2ResizeGeometry geometry;
    geometry.blocks_count = new_blocks;
    geometry.blocks_per_group = blocks_per_group;
    geometry.inodes_per_group = inodes_per_group;
    geometry.inode_size = inode_size;
    geometry.first_ino = first_ino;
    geometry.itable_blocks = itable_blocks;
    geometry.gdt_blocks = gdt_blocks;
    geometry.group_count = new_group_count;

    uint32_t last_old_group = old_group_count - 1U;
    uint32_t last_old_start = (uint32_t)((uint64_t)last_old_group * blocks_per_group);
    uint32_t last_old_blocks = old_block_count - last_old_start;
    uint32_t expanded_last_blocks = new_group_count == old_group_count
        ? new_blocks - last_old_start
        : blocks_per_group;
    if (expanded_last_blocks < last_old_blocks) {
        return EXT2_ERR_INVALID;
    }
    uint32_t added_existing_blocks = expanded_last_blocks - last_old_blocks;

    Ext2ResizeGroupLayout last_layout;
    ext2_resize_layout_group(&geometry, last_old_group, &last_layout);
    uint32_t last_reserved = last_old_group == 0 ? 1U : 0U;
    if (last_layout.metadata_blocks + last_reserved > expanded_last_blocks) {
        return EXT2_ERR_NOSPC;
    }
    for (uint32_t group = old_group_count; group < new_group_count; group++) {
        Ext2ResizeGroupLayout layout;
        ext2_resize_layout_group(&geometry, group, &layout);
        if (layout.blocks < layout.metadata_blocks
            || layout.free_blocks > 0xFFFFU
            || layout.free_inodes > 0xFFFFU) {
            return layout.blocks < layout.metadata_blocks ? EXT2_ERR_NOSPC : EXT2_ERR_INVALID;
        }
    }

    uint8_t last_descriptor[EXT2_GROUP_DESC_SIZE];
    result = ext2_resize_read_descriptor(device, first_block, last_old_group, last_descriptor);
    if (result != EXT2_OK) {
        return result;
    }
    uint32_t last_bitmap = ext2_le32(last_descriptor + EXT2_GD_BLOCK_BITMAP);
    uint16_t last_free_blocks = ext2_le16(last_descriptor + EXT2_GD_FREE_BLOCKS_COUNT);
    if ((uint64_t)last_free_blocks + added_existing_blocks > 0xFFFFULL) {
        return EXT2_ERR_INVALID;
    }

    uint64_t new_free_blocks = (uint64_t)old_free_blocks + added_existing_blocks;
    uint64_t new_inode_count = old_inode_count;
    uint64_t new_free_inodes = old_free_inodes;
    for (uint32_t group = old_group_count; group < new_group_count; group++) {
        Ext2ResizeGroupLayout layout;
        ext2_resize_layout_group(&geometry, group, &layout);
        new_free_blocks += layout.free_blocks;
        new_inode_count += inodes_per_group;
        new_free_inodes += inodes_per_group;
    }
    if (new_free_blocks > new_blocks
        || new_inode_count > 0xFFFFFFFFULL
        || new_free_inodes > new_inode_count) {
        return EXT2_ERR_INVALID;
    }

    if (added_existing_blocks > 0) {
        result = ext2_resize_clear_block_bits(
            device,
            first_block,
            last_bitmap,
            last_old_blocks,
            expanded_last_blocks
        );
        if (result != EXT2_OK) {
            return result;
        }
    }

    uint8_t zero_block[EXT2_BLOCK_SIZE];
    for (uint32_t index = 0; index < EXT2_BLOCK_SIZE; index++) {
        zero_block[index] = 0;
    }
    for (uint32_t group = old_group_count; group < new_group_count; group++) {
        Ext2ResizeGroupLayout layout;
        ext2_resize_layout_group(&geometry, group, &layout);
        uint8_t bitmap[EXT2_BLOCK_SIZE];
        for (uint32_t index = 0; index < EXT2_BLOCK_SIZE; index++) {
            bitmap[index] = 0;
        }
        for (uint32_t bit = 0; bit < layout.metadata_blocks; bit++) {
            bitmap[bit >> 3U] |= (uint8_t)(1U << (bit & 7U));
        }
        for (uint32_t bit = layout.blocks; bit < EXT2_BLOCK_SIZE * 8U; bit++) {
            bitmap[bit >> 3U] |= (uint8_t)(1U << (bit & 7U));
        }
        result = ext2_resize_write(device, first_block, layout.block_bitmap, bitmap);
        if (result != EXT2_OK) {
            return result;
        }
        result = ext2_resize_write(device, first_block, layout.inode_bitmap, zero_block);
        if (result != EXT2_OK) {
            return result;
        }
        for (uint32_t table_block = 0; table_block < itable_blocks; table_block++) {
            result = ext2_resize_write(
                device,
                first_block,
                layout.inode_table + table_block,
                zero_block
            );
            if (result != EXT2_OK) {
                return result;
            }
        }
    }

    uint32_t descriptors_per_block = EXT2_BLOCK_SIZE / EXT2_GROUP_DESC_SIZE;
    for (uint32_t gdt_block = 0; gdt_block < gdt_blocks; gdt_block++) {
        uint8_t gdt[EXT2_BLOCK_SIZE];
        result = ext2_resize_read(device, first_block, 1U + gdt_block, gdt);
        if (result != EXT2_OK) {
            return result;
        }
        bool modified = false;
        for (uint32_t slot = 0; slot < descriptors_per_block; slot++) {
            uint32_t group = gdt_block * descriptors_per_block + slot;
            if (group >= new_group_count) {
                break;
            }
            uint8_t *descriptor = gdt + slot * EXT2_GROUP_DESC_SIZE;
            if (group == last_old_group && added_existing_blocks > 0) {
                uint16_t free_blocks = ext2_le16(descriptor + EXT2_GD_FREE_BLOCKS_COUNT);
                ext2_put_le16(
                    descriptor + EXT2_GD_FREE_BLOCKS_COUNT,
                    (uint16_t)(free_blocks + added_existing_blocks)
                );
                modified = true;
            } else if (group >= old_group_count) {
                Ext2ResizeGroupLayout layout;
                ext2_resize_layout_group(&geometry, group, &layout);
                for (uint32_t index = 0; index < EXT2_GROUP_DESC_SIZE; index++) {
                    descriptor[index] = 0;
                }
                ext2_put_le32(descriptor + EXT2_GD_BLOCK_BITMAP, layout.block_bitmap);
                ext2_put_le32(descriptor + EXT2_GD_INODE_BITMAP, layout.inode_bitmap);
                ext2_put_le32(descriptor + EXT2_GD_INODE_TABLE, layout.inode_table);
                ext2_put_le16(descriptor + EXT2_GD_FREE_BLOCKS_COUNT, (uint16_t)layout.free_blocks);
                ext2_put_le16(descriptor + EXT2_GD_FREE_INODES_COUNT, (uint16_t)layout.free_inodes);
                ext2_put_le16(descriptor + EXT2_GD_USED_DIRS_COUNT, 0);
                modified = true;
            }
        }
        if (modified) {
            result = ext2_resize_write(device, first_block, 1U + gdt_block, gdt);
            if (result != EXT2_OK) {
                return result;
            }
        }
    }

    uint8_t super_copy[EXT2_SUPER_SIZE];
    for (uint32_t index = 0; index < EXT2_SUPER_SIZE; index++) {
        super_copy[index] = super[index];
    }
    ext2_put_le32(super_copy + EXT2_SUPER_INODES_COUNT, (uint32_t)new_inode_count);
    ext2_put_le32(super_copy + EXT2_SUPER_BLOCKS_COUNT, new_blocks);
    ext2_put_le32(super_copy + EXT2_SUPER_FREE_BLOCKS_COUNT, (uint32_t)new_free_blocks);
    ext2_put_le32(super_copy + EXT2_SUPER_FREE_INODES_COUNT, (uint32_t)new_free_inodes);
    for (uint32_t index = 0; index < EXT2_SUPER_SIZE; index++) {
        block0[EXT2_SUPER_OFFSET + index] = super_copy[index];
    }
    result = ext2_resize_write(device, first_block, 0, block0);
    if (result != EXT2_OK) {
        return result;
    }

    for (uint32_t group = 1U; group < new_group_count; group++) {
        if (!ext2_group_has_super(group)) {
            continue;
        }
        uint32_t start = group * blocks_per_group;
        uint8_t backup[EXT2_BLOCK_SIZE];
        for (uint32_t index = 0; index < EXT2_BLOCK_SIZE; index++) {
            backup[index] = 0;
        }
        for (uint32_t index = 0; index < EXT2_SUPER_SIZE; index++) {
            backup[index] = super_copy[index];
        }
        result = ext2_resize_write(device, first_block, start, backup);
        if (result != EXT2_OK) {
            return result;
        }
        for (uint32_t gdt_block = 0; gdt_block < gdt_blocks; gdt_block++) {
            uint8_t gdt[EXT2_BLOCK_SIZE];
            result = ext2_resize_read(device, first_block, 1U + gdt_block, gdt);
            if (result != EXT2_OK) {
                return result;
            }
            result = ext2_resize_write(device, first_block, start + 1U + gdt_block, gdt);
            if (result != EXT2_OK) {
                return result;
            }
        }
    }
    return EXT2_OK;
}
