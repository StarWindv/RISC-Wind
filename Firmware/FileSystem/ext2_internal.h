#ifndef EXT2_INTERNAL_H
#define EXT2_INTERNAL_H

#include "./ext2.h"

#define EXT2_SUPER_MAGIC 0xEF53U
#define EXT2_SUPER_OFFSET 1024U
#define EXT2_SUPER_SIZE 1024U
#define EXT2_GODD_OLD_REV 0U
#define EXT2_DYNAMIC_REV 1U

#define EXT2_SUPER_STATE_VALID 1U
#define EXT2_SUPER_ERRORS_CONTINUE 1U
#define EXT2_CREATOR_LINUX 0U

#define EXT2_FEATURE_INCOMPAT_FILETYPE 0x2U
#define EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER 0x1U
#define EXT2_FEATURE_RO_COMPAT_LARGE_FILE 0x2U

#define EXT2_GROUP_DESC_SIZE 32U
#define EXT2_DIR_ENTRY_HEADER_SIZE 8U

#define EXT2_POINTERS_PER_BLOCK (EXT2_BLOCK_SIZE / 4U)
#define EXT2_DIRECT_BLOCKS 12U
#define EXT2_INDIRECT_BLOCK 12U
#define EXT2_DOUBLE_INDIRECT_BLOCK 13U
#define EXT2_TRIPLE_INDIRECT_BLOCK 14U
#define EXT2_INODE_POINTERS 15U

#define EXT2_MODE_REGULAR 0x8000U
#define EXT2_MODE_DIRECTORY 0x4000U
#define EXT2_MODE_SYMLINK 0xA000U
#define EXT2_DEFAULT_FILE_MODE (EXT2_MODE_REGULAR | 0644U)
#define EXT2_DEFAULT_DIR_MODE (EXT2_MODE_DIRECTORY | 0755U)

enum Ext2SuperOffset {
    EXT2_SUPER_INODES_COUNT = 0x00,
    EXT2_SUPER_BLOCKS_COUNT = 0x04,
    EXT2_SUPER_R_BLOCKS_COUNT = 0x08,
    EXT2_SUPER_FREE_BLOCKS_COUNT = 0x0C,
    EXT2_SUPER_FREE_INODES_COUNT = 0x10,
    EXT2_SUPER_FIRST_DATA_BLOCK = 0x14,
    EXT2_SUPER_LOG_BLOCK_SIZE = 0x18,
    EXT2_SUPER_LOG_FRAG_SIZE = 0x1C,
    EXT2_SUPER_BLOCKS_PER_GROUP = 0x20,
    EXT2_SUPER_FRAGS_PER_GROUP = 0x24,
    EXT2_SUPER_INODES_PER_GROUP = 0x28,
    EXT2_SUPER_MTIME = 0x2C,
    EXT2_SUPER_WTIME = 0x30,
    EXT2_SUPER_MNT_COUNT = 0x34,
    EXT2_SUPER_MAX_MNT_COUNT = 0x36,
    EXT2_SUPER_OFFSET_MAGIC = 0x38,
    EXT2_SUPER_STATE = 0x3A,
    EXT2_SUPER_ERRORS = 0x3C,
    EXT2_SUPER_MINOR_REV_LEVEL = 0x3E,
    EXT2_SUPER_LASTCHECK = 0x40,
    EXT2_SUPER_CHECKINTERVAL = 0x44,
    EXT2_SUPER_CREATOR_OS = 0x48,
    EXT2_SUPER_REV_LEVEL = 0x4C,
    EXT2_SUPER_DEF_RESUID = 0x50,
    EXT2_SUPER_DEF_RESGID = 0x52,
    EXT2_SUPER_FIRST_INO = 0x54,
    EXT2_SUPER_INODE_SIZE = 0x58,
    EXT2_SUPER_BLOCK_GROUP_NR = 0x5A,
    EXT2_SUPER_FEATURE_COMPAT = 0x5C,
    EXT2_SUPER_FEATURE_INCOMPAT = 0x60,
    EXT2_SUPER_FEATURE_RO_COMPAT = 0x64,
    EXT2_SUPER_UUID = 0x68,
    EXT2_SUPER_VOLUME_NAME = 0x78,
    EXT2_SUPER_LAST_MOUNTED = 0x88,
    EXT2_SUPER_ALGO_BITMAP = 0xC8,
    EXT2_SUPER_PREALLOC_BLOCKS = 0xCC,
    EXT2_SUPER_PREALLOC_DIR_BLOCKS = 0xCD,
    EXT2_SUPER_RESERVED_GDT_BLOCKS = 0xCE,
    EXT2_SUPER_JOURNAL_UUID = 0xD0,
    EXT2_SUPER_JOURNAL_INUM = 0xE0,
    EXT2_SUPER_JOURNAL_DEV = 0xE4,
    EXT2_SUPER_LAST_ORPHAN = 0xE8,
    EXT2_SUPER_HASH_SEED = 0xEC,
    EXT2_SUPER_DEF_HASH_VERSION = 0xFC,
    EXT2_SUPER_DESC_SIZE = 0xFE,
    EXT2_SUPER_DEFAULT_MOUNT_OPTS = 0x100,
    EXT2_SUPER_FIRST_META_BG = 0x104,
    EXT2_SUPER_RESERVED = 0x108,
};

enum Ext2GroupDescOffset {
    EXT2_GD_BLOCK_BITMAP = 0x00,
    EXT2_GD_INODE_BITMAP = 0x04,
    EXT2_GD_INODE_TABLE = 0x08,
    EXT2_GD_FREE_BLOCKS_COUNT = 0x0C,
    EXT2_GD_FREE_INODES_COUNT = 0x0E,
    EXT2_GD_USED_DIRS_COUNT = 0x10,
    EXT2_GD_FLAGS = 0x12,
    EXT2_GD_EXCLUDE_BITMAP = 0x14,
    EXT2_GD_BLOCK_BITMAP_CSUM = 0x18,
    EXT2_GD_INODE_BITMAP_CSUM = 0x1A,
    EXT2_GD_ITABLE_UNUSED = 0x1C,
    EXT2_GD_CHECKSUM = 0x1E,
};

enum Ext2InodeOffset {
    EXT2_INODE_MODE = 0x00,
    EXT2_INODE_UID = 0x02,
    EXT2_INODE_SIZE = 0x04,
    EXT2_INODE_ATIME = 0x08,
    EXT2_INODE_CTIME = 0x0C,
    EXT2_INODE_MTIME = 0x10,
    EXT2_INODE_DTIME = 0x14,
    EXT2_INODE_GID = 0x16,
    EXT2_INODE_LINKS_COUNT = 0x18,
    EXT2_INODE_BLOCKS = 0x1A,
    EXT2_INODE_FLAGS = 0x1E,
    EXT2_INODE_OSD1 = 0x22,
    EXT2_INODE_BLOCK = 0x28,
    EXT2_INODE_GENERATION = 0x64,
    EXT2_INODE_FILE_ACL = 0x68,
    EXT2_INODE_SIZE_HIGH = 0x6C,
    EXT2_INODE_FADDR = 0x70,
    EXT2_INODE_OSD2 = 0x74,
};

enum Ext2DirEntryOffset {
    EXT2_DE_INODE = 0x00,
    EXT2_DE_REC_LEN = 0x04,
    EXT2_DE_NAME_LEN = 0x06,
    EXT2_DE_FILE_TYPE = 0x07,
    EXT2_DE_NAME = 0x08,
};

static inline uint16_t ext2_le16(const uint8_t *source) {
    return (uint16_t)((uint16_t)source[0] | ((uint16_t)source[1] << 8));
}

static inline uint32_t ext2_le32(const uint8_t *source) {
    return (uint32_t)source[0]
        | ((uint32_t)source[1] << 8)
        | ((uint32_t)source[2] << 16)
        | ((uint32_t)source[3] << 24);
}

static inline uint64_t ext2_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

static inline void ext2_put_le16(uint8_t *destination, uint16_t value) {
    destination[0] = (uint8_t)(value);
    destination[1] = (uint8_t)(value >> 8);
}

static inline void ext2_put_le32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)(value);
    destination[1] = (uint8_t)(value >> 8);
    destination[2] = (uint8_t)(value >> 16);
    destination[3] = (uint8_t)(value >> 24);
}

static inline void ext2_put_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
    }
}

static inline uint32_t ext2_device_now(const Ext2Device *device) {
    if (device == NULL || device->get_time == NULL) {
        return 0;
    }
    uint64_t value = device->get_time(device->context);
    return value > 0xFFFFFFFFULL ? 0xFFFFFFFFU : (uint32_t)value;
}

static inline uint32_t ext2_now(const Ext2Volume *volume) {
    return volume == NULL ? 0U : ext2_device_now(&volume->device);
}

static inline void ext2_inode_set_times_value(
    uint8_t *inode_data,
    uint32_t atime,
    uint32_t mtime,
    uint32_t ctime
) {
    ext2_put_le32(inode_data + EXT2_INODE_ATIME, atime);
    ext2_put_le32(inode_data + EXT2_INODE_MTIME, mtime);
    ext2_put_le32(inode_data + EXT2_INODE_CTIME, ctime);
}

static inline void ext2_inode_touch_times(uint8_t *inode_data, uint32_t now) {
    ext2_put_le32(inode_data + EXT2_INODE_CTIME, now);
    ext2_put_le32(inode_data + EXT2_INODE_MTIME, now);
}

static inline uint32_t ext2_inode_pointer(const uint8_t *inode_data, uint32_t index) {
    if (index >= EXT2_INODE_POINTERS) {
        return 0;
    }
    return ext2_le32(inode_data + EXT2_INODE_BLOCK + index * 4U);
}

static inline void ext2_inode_set_pointer_value(uint8_t *inode_data, uint32_t index, uint32_t value) {
    if (index < EXT2_INODE_POINTERS) {
        ext2_put_le32(inode_data + EXT2_INODE_BLOCK + index * 4U, value);
    }
}

static inline uint32_t ext2_align4(uint32_t value) {
    return (value + 3U) & ~3U;
}

// Block cache (ext2_cache.c). Returned pointers stay valid until the next
// cache operation; do not hold two pointers across calls.
uint8_t *ext2_cache_get(Ext2Volume *volume, uint32_t block);
void ext2_cache_mark_dirty(Ext2Volume *volume, uint32_t block);
void ext2_cache_invalidate(Ext2Volume *volume);
int ext2_cache_flush(Ext2Volume *volume);

// Superblock / group descriptors / allocation (ext2_super.c).
uint32_t ext2_super_block_number(void);
int ext2_super_write(Ext2Volume *volume);
int ext2_group_desc_read(Ext2Volume *volume, uint32_t group, uint8_t *descriptor);
int ext2_group_desc_write(Ext2Volume *volume, uint32_t group, const uint8_t *descriptor);
uint32_t ext2_group_first_block(const Ext2Volume *volume, uint32_t group);
uint32_t ext2_group_block_count(const Ext2Volume *volume, uint32_t group);
int ext2_alloc_block(Ext2Volume *volume, uint32_t preferred_group, uint32_t *block_out);
int ext2_free_block(Ext2Volume *volume, uint32_t block);
int ext2_alloc_inode(Ext2Volume *volume, uint32_t preferred_group, bool is_directory, uint32_t *inode_out);
int ext2_free_inode(Ext2Volume *volume, uint32_t inode, bool is_directory);
int ext2_update_super_counts(Ext2Volume *volume);
bool ext2_group_has_super(uint32_t group);

// Inode core access and block mapping (ext2_inode.c).
int ext2_inode_read(Ext2Volume *volume, uint32_t inode, uint8_t *inode_data);
int ext2_inode_write(Ext2Volume *volume, uint32_t inode, const uint8_t *inode_data);
uint64_t ext2_inode_size_of(const uint8_t *inode_data, uint32_t mode);
void ext2_inode_set_size_value(uint8_t *inode_data, uint32_t mode, uint64_t size);
int ext2_inode_map_block(
    Ext2Volume *volume,
    uint8_t *inode_data,
    uint32_t logical_block,
    bool create,
    uint32_t preferred_group,
    uint32_t *physical_block
);
int ext2_inode_truncate_blocks(Ext2Volume *volume, uint8_t *inode_data, uint64_t new_size);
uint32_t ext2_inode_group(const Ext2Volume *volume, uint32_t inode);

// Directory helpers (ext2_dir.c).
int ext2_dir_lookup_entry(
    Ext2Volume *volume,
    uint32_t directory_inode,
    const char *name,
    uint32_t *inode_out,
    uint8_t *file_type_out
);
int ext2_dir_add_entry(
    Ext2Volume *volume,
    uint32_t directory_inode,
    const char *name,
    uint32_t inode,
    uint8_t file_type
);
int ext2_dir_remove_entry(Ext2Volume *volume, uint32_t directory_inode, const char *name);
int ext2_dir_is_empty(Ext2Volume *volume, uint32_t directory_inode);
int ext2_dir_update_parent(Ext2Volume *volume, uint32_t directory_inode, uint32_t new_parent);
int ext2_dir_validate_name(const char *name);

#endif
