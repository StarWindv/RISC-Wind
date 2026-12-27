// RISC-Wind ext2 filesystem driver.
//
// The driver is freestanding C: it only needs a block device callback pair and
// never allocates heap memory. It supports ext2 revision 1 volumes with a
// 4096-byte block size, 4 KiB aligned device access, large files through
// direct/single/double/triple indirect blocks (ext2 i_size_high), directory
// creation/removal/renaming, formatting and checking.
//
// The same sources are compiled for the host (tests and image tools) and for
// RISC-Wind guests (wdos).
#ifndef EXT2_H
#define EXT2_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define EXT2_BLOCK_SIZE 4096U
#define EXT2_ROOT_INODE 2U
#define EXT2_NAME_MAX 255U
#define EXT2_INODE_CORE_SIZE 128U
#define EXT2_CACHE_BLOCKS 16U

enum Ext2Result {
    EXT2_OK = 0,
    EXT2_ERR_IO = -1,
    EXT2_ERR_NOENT = -2,
    EXT2_ERR_EXIST = -3,
    EXT2_ERR_NOTDIR = -4,
    EXT2_ERR_ISDIR = -5,
    EXT2_ERR_NOTEMPTY = -6,
    EXT2_ERR_NOSPC = -7,
    EXT2_ERR_NAMETOOLONG = -8,
    EXT2_ERR_CORRUPT = -9,
    EXT2_ERR_INVALID = -10,
    EXT2_ERR_RANGE = -11,
    EXT2_ERR_NOMEM = -12,
};

// Block device callbacks: return 0 on success, nonzero on I/O failure.
// Blocks are addressed on the underlying device; the volume's first_block is
// added by the driver.
typedef int (*Ext2ReadBlockFunction)(void *context, uint64_t block, void *buffer);
typedef int (*Ext2WriteBlockFunction)(void *context, uint64_t block, const void *buffer);
// Wall-clock callback: returns seconds since the Unix epoch. The driver uses
// it for inode and superblock timestamps; leaving it NULL disables timestamp
// updates.
typedef uint64_t (*Ext2TimeFunction)(void *context);

typedef struct Ext2Device {
    void *context;
    Ext2ReadBlockFunction read_block;
    Ext2WriteBlockFunction write_block;
    Ext2TimeFunction get_time;
    bool read_only;
} Ext2Device;

typedef struct Ext2CacheEntry {
    uint64_t block;
    uint32_t stamp;
    uint8_t valid;
    uint8_t dirty;
} Ext2CacheEntry;

// Volume handle. Large (cache storage); declare it as a static/global object or
// allocate it on the heap rather than placing it on a small stack.
typedef struct Ext2Volume {
    Ext2Device device;
    uint64_t first_block;
    uint32_t block_size;
    uint32_t blocks_count;
    uint32_t inodes_count;
    uint32_t first_data_block;
    uint32_t blocks_per_group;
    uint32_t inodes_per_group;
    uint32_t inode_size;
    uint32_t group_count;
    uint32_t free_blocks_count;
    uint32_t free_inodes_count;
    uint32_t feature_compat;
    uint32_t feature_incompat;
    uint32_t feature_ro_compat;
    uint32_t first_ino;
    uint32_t block_group_hint;
    uint32_t inode_group_hint;
    uint32_t cache_clock;
    char volume_name[17];
    Ext2CacheEntry cache[EXT2_CACHE_BLOCKS];
    uint8_t cache_data[EXT2_CACHE_BLOCKS][EXT2_BLOCK_SIZE];
} Ext2Volume;

typedef struct Ext2Info {
    uint64_t total_blocks;
    uint64_t block_size;
    uint64_t free_blocks;
    uint32_t total_inodes;
    uint32_t free_inodes;
    uint32_t block_groups;
    char volume_name[17];
} Ext2Info;

typedef struct Ext2FormatOptions {
    uint64_t first_block;
    uint64_t block_count;
    uint32_t blocks_per_group;
    uint32_t inodes_per_group;
    const char *volume_name;
    uint32_t uuid_seed;
} Ext2FormatOptions;

typedef struct Ext2Stat {
    uint32_t inode;
    uint32_t mode;
    uint32_t links_count;
    uint64_t size;
    uint64_t blocks_bytes;
    uint64_t atime;
    uint64_t mtime;
    uint64_t ctime;
} Ext2Stat;

#define EXT2_MODE_TYPE_MASK 0xF000U
#define EXT2_MODE_DIR 0x4000U
#define EXT2_MODE_FILE 0x8000U
#define EXT2_MODE_SYMLINK 0xA000U
#define EXT2_MODE_PERM_MASK 0x0FFFU

#define EXT2_DIR_ENTRY_UNKNOWN 0U
#define EXT2_DIR_ENTRY_FILE 1U
#define EXT2_DIR_ENTRY_DIR 2U
#define EXT2_DIR_ENTRY_SYMLINK 7U

// Open file handle. Holds a copy of the on-disk inode core (128 bytes);
// metadata changes are written back by ext2_close or ext2_sync_file.
typedef struct Ext2File {
    Ext2Volume *volume;
    uint32_t inode;
    uint8_t inode_data[EXT2_INODE_CORE_SIZE];
    uint8_t dirty;
} Ext2File;

typedef int (*Ext2DirVisitor)(const char *name, uint8_t file_type, uint32_t inode, void *context);

typedef struct Ext2CheckReport {
    uint32_t errors;
    uint32_t repaired;
    uint32_t inodes_checked;
    uint32_t blocks_checked;
    char first_error[96];
} Ext2CheckReport;

// Mount an ext2 volume whose block 0 starts at device block first_block.
int ext2_mount(Ext2Volume *volume, const Ext2Device *device, uint64_t first_block);
// Flush cached blocks and release the volume (marks it unusable).
int ext2_unmount(Ext2Volume *volume);
// Write back dirty cached blocks and the cached superblock.
int ext2_sync(Ext2Volume *volume);
void ext2_get_info(const Ext2Volume *volume, Ext2Info *info);

// Format a fresh ext2 revision 1 volume at device block options->first_block.
// blocks_per_group 0 selects 32768 (the maximum for 4096-byte blocks);
// inodes_per_group 0 selects an automatic value (one inode per 16 KiB).
int ext2_format(const Ext2Device *device, const Ext2FormatOptions *options);
// Grow an existing ext2 volume in place. The underlying device must already
// expose at least new_block_count blocks starting at first_block. The volume
// keeps its existing blocks_per_group, inodes_per_group and GDT reservation;
// growing past the reserved GDT capacity is rejected with EXT2_ERR_RANGE.
int ext2_resize(const Ext2Device *device, uint64_t first_block, uint64_t new_block_count);

// Resolve path against start_inode (absolute paths start at the root inode).
int ext2_resolve(Ext2Volume *volume, uint32_t start_inode, const char *path, uint32_t *inode_out);
int ext2_get_stat(Ext2Volume *volume, uint32_t inode, Ext2Stat *stat_out);
// Set access and modification times (Unix epoch seconds); ctime is updated to
// the current time from the device callback.
int ext2_set_times(Ext2Volume *volume, uint32_t inode, uint64_t atime, uint64_t mtime);

// Open an existing inode as a file handle.
int ext2_open(Ext2Volume *volume, uint32_t inode, Ext2File *file);
int ext2_close(Ext2File *file);
int ext2_sync_file(Ext2File *file);
uint64_t ext2_file_size(const Ext2File *file);
uint32_t ext2_file_mode(const Ext2File *file);
// Streaming reads/writes: offsets and lengths are 64-bit, only the requested
// range touches the block cache. Unallocated (sparse) regions read as zero.
int ext2_file_read(Ext2File *file, uint64_t offset, void *buffer, uint64_t length, uint64_t *bytes_read);
int ext2_file_write(Ext2File *file, uint64_t offset, const void *buffer, uint64_t length, uint64_t *bytes_written);
int ext2_file_truncate(Ext2File *file, uint64_t new_size);

// Directory namespace operations on a directory inode and a single leaf name.
int ext2_create_file(Ext2Volume *volume, uint32_t directory_inode, const char *name, Ext2File *file);
int ext2_delete_file(Ext2Volume *volume, uint32_t directory_inode, const char *name);
int ext2_mkdir(Ext2Volume *volume, uint32_t directory_inode, const char *name, uint32_t *inode_out);
int ext2_rmdir(Ext2Volume *volume, uint32_t directory_inode, const char *name);
int ext2_rename(
    Ext2Volume *volume,
    uint32_t old_directory_inode,
    const char *old_name,
    uint32_t new_directory_inode,
    const char *new_name
);
int ext2_find_child(
    Ext2Volume *volume,
    uint32_t directory_inode,
    const char *name,
    uint32_t *inode_out,
    uint8_t *file_type_out
);
// Iterates directory entries (including "." and ".."). The visitor returns 0
// to continue; any other value stops iteration and is returned by the call.
int ext2_read_dir(Ext2Volume *volume, uint32_t directory_inode, Ext2DirVisitor visitor, void *context);

// Check (and optionally repair) filesystem consistency. Supports volumes up to
// EXT2_CHECK_MAX_BLOCKS blocks (4 GiB by default).
int ext2_check(Ext2Volume *volume, bool repair, Ext2CheckReport *report);

#endif
