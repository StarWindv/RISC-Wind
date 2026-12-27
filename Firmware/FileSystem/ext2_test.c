#include "./ext2.h"
#include "./ext2_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
static int checks_run = 0;

static void test_check(bool condition, const char *description) {
    checks_run++;
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        failures++;
    }
}

typedef struct MemDevice {
    uint64_t block_count;
    uint8_t **pages;
    bool fail_reads;
    bool fail_writes;
    bool read_only;
    bool use_time;
    uint64_t now;
    uint64_t write_attempts;
} MemDevice;

static uint8_t *mem_page(MemDevice *device, uint64_t block) {
    if (block >= device->block_count) {
        return NULL;
    }
    return device->pages[block];
}

static int mem_read(void *context, uint64_t block, void *buffer) {
    MemDevice *device = (MemDevice *)context;
    if (device->fail_reads || block >= device->block_count) {
        return 1;
    }
    uint8_t *page = device->pages[block];
    if (page == NULL) {
        memset(buffer, 0, EXT2_BLOCK_SIZE);
    } else {
        memcpy(buffer, page, EXT2_BLOCK_SIZE);
    }
    return 0;
}

static int mem_write(void *context, uint64_t block, const void *buffer) {
    MemDevice *device = (MemDevice *)context;
    device->write_attempts++;
    if (device->fail_writes || block >= device->block_count) {
        return 1;
    }
    if (device->pages[block] == NULL) {
        device->pages[block] = (uint8_t *)calloc(1, EXT2_BLOCK_SIZE);
        if (device->pages[block] == NULL) {
            return 1;
        }
    }
    memcpy(device->pages[block], buffer, EXT2_BLOCK_SIZE);
    return 0;
}

static bool mem_device_init(MemDevice *device, uint64_t block_count) {
    memset(device, 0, sizeof(*device));
    device->block_count = block_count;
    device->pages = (uint8_t **)calloc((size_t)block_count, sizeof(uint8_t *));
    return device->pages != NULL;
}

static void mem_device_destroy(MemDevice *device) {
    if (device->pages == NULL) {
        return;
    }
    for (uint64_t block = 0; block < device->block_count; block++) {
        free(device->pages[block]);
    }
    free(device->pages);
    device->pages = NULL;
}

static uint64_t mem_time(void *context) {
    MemDevice *device = (MemDevice *)context;
    return device->now;
}

static Ext2Device mem_ext2_device(MemDevice *device) {
    Ext2Device result;
    result.context = device;
    result.read_block = mem_read;
    result.write_block = mem_write;
    result.get_time = device->use_time ? mem_time : NULL;
    result.read_only = device->read_only;
    return result;
}

static Ext2Volume *volume_new(void) {
    return (Ext2Volume *)calloc(1, sizeof(Ext2Volume));
}

static bool read_file(Ext2Volume *volume, const char *path, uint8_t *buffer, uint64_t capacity, uint64_t *size_out) {
    uint32_t inode = 0;
    if (ext2_resolve(volume, EXT2_ROOT_INODE, path, &inode) != EXT2_OK) {
        return false;
    }
    Ext2File file;
    if (ext2_open(volume, inode, &file) != EXT2_OK) {
        return false;
    }
    uint64_t size = ext2_file_size(&file);
    if (size > capacity) {
        ext2_close(&file);
        return false;
    }
    uint64_t read_bytes = 0;
    int result = ext2_file_read(&file, 0, buffer, size, &read_bytes);
    if (result != EXT2_OK || read_bytes != size) {
        ext2_close(&file);
        return false;
    }
    ext2_close(&file);
    *size_out = size;
    return true;
}

static void test_basic_volume(void) {
    printf("== basic multi-group volume ==\n");
    MemDevice device;
    test_check(mem_device_init(&device, 700), "allocate basic device");
    Ext2Device raw = mem_ext2_device(&device);
    Ext2FormatOptions options;
    memset(&options, 0, sizeof(options));
    options.first_block = 7;
    options.block_count = 512;
    options.blocks_per_group = 128;
    options.volume_name = "wdos-test";
    options.uuid_seed = 1234;
    test_check(ext2_format(&raw, &options) == EXT2_OK, "format multi-group volume");

    Ext2Volume *volume = volume_new();
    test_check(volume != NULL, "allocate volume handle");
    int mount_result = ext2_mount(volume, &raw, options.first_block);
    test_check(mount_result == EXT2_OK, "mount formatted volume");
    if (mount_result != EXT2_OK) {
        free(volume);
        mem_device_destroy(&device);
        return;
    }
    test_check(volume->block_size == 4096, "block size is 4096");
    test_check(volume->blocks_count == 512 && volume->group_count == 4, "geometry matches format options");
    test_check(strcmp(volume->volume_name, "wdos-test") == 0, "volume name preserved");

    uint8_t *backup_block = mem_page(&device, options.first_block + 128);
    test_check(
        backup_block != NULL && ext2_le16(backup_block + EXT2_SUPER_OFFSET_MAGIC) == EXT2_SUPER_MAGIC,
        "group 1 backup superblock written"
    );

    Ext2Info info;
    ext2_get_info(volume, &info);
    test_check(info.total_blocks == 512 && info.free_blocks > 0 && info.free_inodes > 0, "info reports free space");
    uint32_t free_blocks_after_format = volume->free_blocks_count;
    uint32_t free_inodes_after_format = volume->free_inodes_count;

    uint32_t root = 0;
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/", &root) == EXT2_OK && root == 2, "resolve root");
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/.", &root) == EXT2_OK && root == 2, "resolve root dot");
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/..", &root) == EXT2_OK && root == 2, "resolve root dotdot");

    test_check(ext2_mkdir(volume, EXT2_ROOT_INODE, "docs", NULL) == EXT2_OK, "mkdir /docs");
    test_check(ext2_mkdir(volume, EXT2_ROOT_INODE, "src", NULL) == EXT2_OK, "mkdir /src");
    test_check(ext2_mkdir(volume, EXT2_ROOT_INODE, "docs", NULL) == EXT2_ERR_EXIST, "duplicate mkdir rejected");

    uint32_t docs_inode = 0;
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/docs", &docs_inode) == EXT2_OK, "resolve /docs");
    Ext2File hello;
    test_check(ext2_create_file(volume, docs_inode, "hello.txt", &hello) == EXT2_OK, "create /docs/hello.txt");
    const char *message = "Hello, Wind filesystem!";
    uint64_t written = 0;
    test_check(
        ext2_file_write(&hello, 0, message, strlen(message), &written) == EXT2_OK
            && written == strlen(message),
        "write /docs/hello.txt"
    );
    test_check(ext2_close(&hello) == EXT2_OK, "close /docs/hello.txt");

    uint8_t buffer[256];
    uint64_t size = 0;
    test_check(
        read_file(volume, "/docs/hello.txt", buffer, sizeof(buffer), &size)
            && size == strlen(message)
            && memcmp(buffer, message, size) == 0,
        "read /docs/hello.txt"
    );

    // Partial overwrite inside the file.
    uint32_t hello_inode = 0;
    test_check(ext2_resolve(volume, docs_inode, "../docs/hello.txt", &hello_inode) == EXT2_OK, "relative .. path");
    test_check(ext2_open(volume, hello_inode, &hello) == EXT2_OK, "reopen /docs/hello.txt");
    written = 0;
    test_check(
        ext2_file_write(&hello, 7, "WIND", 4, &written) == EXT2_OK && written == 4,
        "partial overwrite"
    );
    test_check(ext2_close(&hello) == EXT2_OK, "close after overwrite");
    test_check(
        read_file(volume, "/docs/hello.txt", buffer, sizeof(buffer), &size)
            && memcmp(buffer, "Hello, WIND filesystem!", size) == 0,
        "partial overwrite visible"
    );

    // Sparse extension: write beyond EOF leaves a zero hole.
    test_check(ext2_open(volume, hello_inode, &hello) == EXT2_OK, "reopen for sparse write");
    written = 0;
    test_check(
        ext2_file_write(&hello, 20000, "tail", 4, &written) == EXT2_OK && written == 4,
        "sparse write at offset 20000"
    );
    test_check(ext2_file_size(&hello) == 20004, "sparse file size updated");
    ext2_close(&hello);
    uint8_t sparse_check[8];
    uint64_t sparse_read = 0;
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/docs/hello.txt", &hello_inode) == EXT2_OK, "resolve sparse file");
    test_check(ext2_open(volume, hello_inode, &hello) == EXT2_OK, "open sparse file");
    test_check(
        ext2_file_read(&hello, 19992, sparse_check, 8, &sparse_read) == EXT2_OK && sparse_read == 8
            && sparse_check[0] == 0 && sparse_check[7] == 0,
        "hole reads as zero"
    );
    test_check(
        ext2_file_read(&hello, 20000, sparse_check, 4, &sparse_read) == EXT2_OK && sparse_read == 4
            && memcmp(sparse_check, "tail", 4) == 0,
        "sparse tail readable"
    );
    ext2_close(&hello);

    // Truncate back to the original size and verify.
    test_check(ext2_open(volume, hello_inode, &hello) == EXT2_OK, "reopen for truncate");
    test_check(ext2_file_truncate(&hello, strlen(message)) == EXT2_OK, "truncate file back");
    test_check(ext2_file_size(&hello) == strlen(message), "truncated size");
    ext2_close(&hello);
    test_check(
        read_file(volume, "/docs/hello.txt", buffer, sizeof(buffer), &size)
            && size == strlen(message)
            && memcmp(buffer, "Hello, WIND filesystem!", size) == 0,
        "content preserved after truncate"
    );

    // Truncate and extend again: bytes beyond the old end must read as zero.
    Ext2File trunc_file;
    test_check(
        ext2_create_file(volume, docs_inode, "truncate.txt", &trunc_file) == EXT2_OK,
        "create /docs/truncate.txt"
    );
    written = 0;
    test_check(
        ext2_file_write(&trunc_file, 0, "abcdef", 6, &written) == EXT2_OK && written == 6,
        "write /docs/truncate.txt"
    );
    test_check(ext2_file_truncate(&trunc_file, 3) == EXT2_OK, "shrink /docs/truncate.txt");
    test_check(ext2_file_truncate(&trunc_file, 5) == EXT2_OK, "extend /docs/truncate.txt");
    uint8_t extend_check[5];
    uint64_t extend_read = 0;
    test_check(
        ext2_file_read(&trunc_file, 0, extend_check, sizeof(extend_check), &extend_read) == EXT2_OK
            && extend_read == 5
            && memcmp(extend_check, "abc\0\0", 5) == 0,
        "extended tail reads as zero"
    );
    test_check(ext2_close(&trunc_file) == EXT2_OK, "close /docs/truncate.txt");
    test_check(ext2_delete_file(volume, docs_inode, "truncate.txt") == EXT2_OK, "delete /docs/truncate.txt");

    // Rename within a directory and across directories.
    test_check(
        ext2_rename(volume, docs_inode, "hello.txt", docs_inode, "greeting.txt") == EXT2_OK,
        "rename within directory"
    );
    uint32_t found = 0;
    uint8_t found_type = 0;
    test_check(
        ext2_dir_lookup_entry(volume, docs_inode, "hello.txt", &found, &found_type) == EXT2_ERR_NOENT,
        "old name gone after rename"
    );
    test_check(
        ext2_resolve(volume, EXT2_ROOT_INODE, "/docs/greeting.txt", &found) == EXT2_OK,
        "new name resolves after rename"
    );

    uint32_t src_inode = 0;
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/src", &src_inode) == EXT2_OK, "resolve /src");
    test_check(
        ext2_rename(volume, docs_inode, "greeting.txt", src_inode, "moved.txt") == EXT2_OK,
        "rename across directories"
    );
    test_check(
        ext2_resolve(volume, EXT2_ROOT_INODE, "/src/moved.txt", &found) == EXT2_OK,
        "moved file resolves"
    );
    test_check(
        read_file(volume, "/src/moved.txt", buffer, sizeof(buffer), &size)
            && size == strlen(message)
            && memcmp(buffer, "Hello, WIND filesystem!", size) == 0,
        "moved file content intact"
    );

    // Directory rename across parents updates ".." and link counts.
    test_check(ext2_mkdir(volume, docs_inode, "nested", NULL) == EXT2_OK, "mkdir nested");
    uint32_t nested_inode = 0;
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/docs/nested", &nested_inode) == EXT2_OK, "resolve /docs/nested");
    test_check(ext2_mkdir(volume, nested_inode, "inner", NULL) == EXT2_OK, "mkdir /docs/nested/inner");
    uint32_t inner_inode = 0;
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/docs/nested/inner", &inner_inode) == EXT2_OK, "resolve inner");
    test_check(
        ext2_rename(volume, docs_inode, "nested", inner_inode, "loop") == EXT2_ERR_INVALID,
        "moving directory into its descendant is rejected"
    );
    test_check(
        ext2_rename(volume, docs_inode, "nested", nested_inode, "self") == EXT2_ERR_INVALID,
        "moving directory into itself is rejected"
    );
    test_check(ext2_rmdir(volume, nested_inode, "inner") == EXT2_OK, "rmdir /docs/nested/inner");
    test_check(
        ext2_rename(volume, docs_inode, "nested", src_inode, "moved_dir") == EXT2_OK,
        "rename directory across parents"
    );
    uint32_t moved_dir = 0;
    uint32_t parent_inode = 0;
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/src/moved_dir", &moved_dir) == EXT2_OK, "moved dir resolves");
    test_check(
        ext2_dir_lookup_entry(volume, moved_dir, "..", &parent_inode, &found_type) == EXT2_OK
            && parent_inode == src_inode,
        "moved dir dotdot updated"
    );
    Ext2Stat stat;
    uint32_t src_now = 0;
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/src", &src_now) == EXT2_OK, "src inode");
    test_check(
        ext2_get_stat(volume, src_now, &stat) == EXT2_OK && stat.links_count == 3,
        "new parent link count incremented"
    );

    // Rename overwriting an existing file.
    test_check(ext2_create_file(volume, src_inode, "target.txt", &hello) == EXT2_OK, "create overwrite target");
    ext2_close(&hello);
    test_check(
        ext2_rename(volume, src_inode, "moved.txt", src_inode, "target.txt") == EXT2_OK,
        "rename overwrites existing file"
    );
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/src/moved.txt", &found) == EXT2_ERR_NOENT, "source removed after overwrite");
    test_check(
        read_file(volume, "/src/target.txt", buffer, sizeof(buffer), &size) && size == strlen(message),
        "overwritten target has source content"
    );

    // Directory isn't empty and cannot be removed.
    test_check(ext2_rmdir(volume, EXT2_ROOT_INODE, "src") == EXT2_ERR_NOTEMPTY, "rmdir non-empty rejected");
    test_check(ext2_delete_file(volume, EXT2_ROOT_INODE, "src") == EXT2_ERR_ISDIR, "delete_file on dir rejected");
    test_check(ext2_rmdir(volume, src_inode, "target.txt") == EXT2_ERR_NOTDIR, "rmdir file rejected");
    test_check(ext2_delete_file(volume, src_inode, "target.txt") == EXT2_OK, "delete file");
    test_check(ext2_delete_file(volume, src_inode, "target.txt") == EXT2_ERR_NOENT, "delete missing file");
    test_check(ext2_rmdir(volume, src_inode, "moved_dir") == EXT2_OK, "rmdir empty directory");
    test_check(ext2_rmdir(volume, EXT2_ROOT_INODE, "src") == EXT2_OK, "rmdir /src after emptying");
    test_check(ext2_rmdir(volume, EXT2_ROOT_INODE, "docs") == EXT2_OK, "rmdir /docs after emptying");

    // The volume should return to the freshly formatted free block count.
    test_check(volume->free_inodes_count == free_inodes_after_format, "free inodes restored after cleanup");
    test_check(volume->free_blocks_count == free_blocks_after_format, "free blocks restored after cleanup");

    Ext2CheckReport report;
    int check_result = ext2_check(volume, false, &report);
    test_check(check_result == EXT2_OK && report.errors == 0, "clean volume passes ext2_check");
    if (report.errors != 0) {
        fprintf(stderr, "  first check error: %s\n", report.first_error);
    }

    test_check(ext2_unmount(volume) == EXT2_OK, "unmount basic volume");
    free(volume);
    mem_device_destroy(&device);
}

static void test_large_volume(void) {
    printf("== large files, directory growth and truncation ==\n");
    MemDevice device;
    test_check(mem_device_init(&device, 4200), "allocate large device");
    Ext2Device raw = mem_ext2_device(&device);
    Ext2FormatOptions options;
    memset(&options, 0, sizeof(options));
    options.block_count = 4096;
    options.blocks_per_group = 1024;
    options.volume_name = "large";
    test_check(ext2_format(&raw, &options) == EXT2_OK, "format 16 MiB volume");
    Ext2Volume *volume = volume_new();
    test_check(volume != NULL && ext2_mount(volume, &raw, 0) == EXT2_OK, "mount large volume");
    if (volume == NULL || volume->block_size != 4096) {
        free(volume);
        mem_device_destroy(&device);
        return;
    }
    uint32_t free_blocks_base = volume->free_blocks_count;

    Ext2File file;
    test_check(ext2_create_file(volume, EXT2_ROOT_INODE, "big.bin", &file) == EXT2_OK, "create /big.bin");
    uint8_t chunk[EXT2_BLOCK_SIZE];
    for (uint32_t index = 0; index < EXT2_BLOCK_SIZE; index++) {
        chunk[index] = (uint8_t)((index * 17U + 3U) & 0xFFU);
    }
    bool ok = true;
    uint64_t offset = 0;
    for (uint32_t block = 0; block < 1100; block++) {
        chunk[0] = (uint8_t)(block & 0xFFU);
        chunk[1] = (uint8_t)((block >> 8) & 0xFFU);
        uint64_t written = 0;
        if (ext2_file_write(&file, offset, chunk, sizeof(chunk), &written) != EXT2_OK || written != sizeof(chunk)) {
            ok = false;
            break;
        }
        offset += sizeof(chunk);
    }
    test_check(ok, "stream 1100 blocks (direct + single + double indirect)");
    test_check(ext2_file_size(&file) == (uint64_t)1100 * EXT2_BLOCK_SIZE, "large file size is 4.5 MiB");

    // Spot check blocks in each region.
    uint8_t read_back[EXT2_BLOCK_SIZE];
    uint64_t read_bytes = 0;
    bool spots_ok = true;
    uint32_t spot_blocks[] = { 0, 11, 12, 13, 500, 1035, 1036, 1099 };
    for (uint32_t index = 0; index < (uint32_t)(sizeof(spot_blocks) / sizeof(spot_blocks[0])); index++) {
        uint32_t block = spot_blocks[index];
        uint64_t position = (uint64_t)block * EXT2_BLOCK_SIZE;
        if (ext2_file_read(&file, position, read_back, sizeof(read_back), &read_bytes) != EXT2_OK
            || read_bytes != sizeof(read_back)
            || read_back[0] != (uint8_t)(block & 0xFFU)
            || read_back[1] != (uint8_t)((block >> 8) & 0xFFU)
            || read_back[100] != chunk[100]) {
            spots_ok = false;
            break;
        }
    }
    test_check(spots_ok, "spot checks across all indirect regions");
    test_check(ext2_close(&file) == EXT2_OK, "close /big.bin");

    // Truncate inside the double-indirect region then to zero and check space returns.
    uint32_t big_inode = 0;
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/big.bin", &big_inode) == EXT2_OK, "resolve /big.bin");
    test_check(ext2_open(volume, big_inode, &file) == EXT2_OK, "reopen /big.bin");
    test_check(ext2_file_truncate(&file, (uint64_t)1030 * EXT2_BLOCK_SIZE) == EXT2_OK, "truncate into double indirect region");
    test_check(ext2_file_size(&file) == (uint64_t)1030 * EXT2_BLOCK_SIZE, "size after partial truncate");
    test_check(
        ext2_file_read(&file, (uint64_t)1029 * EXT2_BLOCK_SIZE, read_back, sizeof(read_back), &read_bytes) == EXT2_OK
            && read_back[0] == (uint8_t)(1029 & 0xFFU),
        "data in kept region intact after truncate"
    );
    test_check(ext2_file_truncate(&file, 0) == EXT2_OK, "truncate to zero");
    test_check(ext2_file_size(&file) == 0, "zero size");
    test_check(ext2_close(&file) == EXT2_OK, "close truncated file");
    test_check(ext2_delete_file(volume, EXT2_ROOT_INODE, "big.bin") == EXT2_OK, "delete large file");
    test_check(volume->free_blocks_count == free_blocks_base, "free blocks restored after large file deletion");

    // Write far beyond EOF to exercise a sparse double-indirect hole.
    test_check(ext2_create_file(volume, EXT2_ROOT_INODE, "sparse.bin", &file) == EXT2_OK, "create /sparse.bin");
    uint64_t sparse_offset = (uint64_t)1042 * EXT2_BLOCK_SIZE + 123;
    uint64_t written = 0;
    test_check(
        ext2_file_write(&file, sparse_offset, "XYZ", 3, &written) == EXT2_OK && written == 3,
        "sparse write at double indirect offset"
    );
    test_check(ext2_file_size(&file) == sparse_offset + 3, "sparse file size");
    test_check(
        ext2_file_read(&file, sparse_offset - 4, read_back, 7, &read_bytes) == EXT2_OK && read_bytes == 7
            && read_back[0] == 0 && read_back[3] == 0 && read_back[4] == 'X' && read_back[6] == 'Z',
        "hole before sparse data reads zero"
    );
    test_check(ext2_close(&file) == EXT2_OK, "close sparse file");
    test_check(ext2_delete_file(volume, EXT2_ROOT_INODE, "sparse.bin") == EXT2_OK, "delete sparse file");
    test_check(volume->free_blocks_count == free_blocks_base, "free blocks restored after sparse delete");

    // Directory growth: many files force multiple directory blocks.
    uint32_t dir_inode = 0;
    test_check(ext2_mkdir(volume, EXT2_ROOT_INODE, "many", &dir_inode) == EXT2_OK, "mkdir /many");
    bool created = true;
    char name[64];
    for (uint32_t index = 0; index < 180; index++) {
        snprintf(name, sizeof(name), "entry-%03u-with-a-reasonably-long-name.txt", index);
        Ext2File entry;
        if (ext2_create_file(volume, dir_inode, name, &entry) != EXT2_OK) {
            created = false;
            break;
        }
        uint64_t count = 0;
        if (ext2_file_write(&entry, 0, &index, sizeof(index), &count) != EXT2_OK || count != sizeof(index)) {
            ext2_close(&entry);
            created = false;
            break;
        }
        ext2_close(&entry);
    }
    test_check(created, "create 180 files in one directory");
    Ext2Stat dir_stat;
    test_check(ext2_get_stat(volume, dir_inode, &dir_stat) == EXT2_OK && dir_stat.size > EXT2_BLOCK_SIZE, "directory grew beyond one block");
    uint32_t entry_inode = 0;
    uint8_t entry_type = 0;
    bool lookups_ok = true;
    for (uint32_t index = 0; index < 180; index += 7) {
        snprintf(name, sizeof(name), "entry-%03u-with-a-reasonably-long-name.txt", index);
        if (ext2_dir_lookup_entry(volume, dir_inode, name, &entry_inode, &entry_type) != EXT2_OK
            || entry_type != EXT2_DIR_ENTRY_FILE) {
            lookups_ok = false;
            break;
        }
        Ext2File entry;
        uint32_t value = 0;
        uint64_t count = 0;
        if (ext2_open(volume, entry_inode, &entry) != EXT2_OK
            || ext2_file_read(&entry, 0, &value, sizeof(value), &count) != EXT2_OK
            || count != sizeof(value) || value != index) {
            lookups_ok = false;
            ext2_close(&entry);
            break;
        }
        ext2_close(&entry);
    }
    test_check(lookups_ok, "lookups and file contents in grown directory");
    bool deleted = true;
    for (uint32_t index = 0; index < 180; index++) {
        snprintf(name, sizeof(name), "entry-%03u-with-a-reasonably-long-name.txt", index);
        if (ext2_delete_file(volume, dir_inode, name) != EXT2_OK) {
            deleted = false;
            break;
        }
    }
    test_check(deleted, "delete all files in grown directory");
    test_check(ext2_rmdir(volume, EXT2_ROOT_INODE, "many") == EXT2_OK, "rmdir /many");
    test_check(volume->free_blocks_count == free_blocks_base, "free blocks restored after directory test");

    Ext2CheckReport report;
    test_check(ext2_check(volume, false, &report) == EXT2_OK && report.errors == 0, "large volume passes check");
    if (report.errors != 0) {
        fprintf(stderr, "  first check error: %s\n", report.first_error);
    }
    test_check(ext2_unmount(volume) == EXT2_OK, "unmount large volume");
    free(volume);
    mem_device_destroy(&device);
}

static void test_huge_volume_page_size(void) {
    printf("== huge sparse volume, triple indirect and 64-bit file size ==\n");
    uint64_t block_count = 1049620ULL;
    MemDevice device;
    test_check(mem_device_init(&device, block_count), "allocate 4 GiB virtual device");
    Ext2Device raw = mem_ext2_device(&device);
    Ext2FormatOptions options;
    memset(&options, 0, sizeof(options));
    options.block_count = block_count;
    options.blocks_per_group = 32768;
    options.inodes_per_group = 32;
    options.volume_name = "huge";
    test_check(ext2_format(&raw, &options) == EXT2_OK, "format 4 GiB virtual volume");
    Ext2Volume *volume = volume_new();
    test_check(volume != NULL && ext2_mount(volume, &raw, 0) == EXT2_OK, "mount huge volume");
    if (volume == NULL || volume->block_size != 4096) {
        free(volume);
        mem_device_destroy(&device);
        return;
    }
    uint32_t free_blocks_base = volume->free_blocks_count;

    Ext2File file;
    test_check(ext2_create_file(volume, EXT2_ROOT_INODE, "huge.bin", &file) == EXT2_OK, "create /huge.bin");
    uint64_t high_offset = 0x100000000ULL + 12345ULL; // > 4 GiB file offset
    uint64_t written = 0;
    test_check(
        ext2_file_write(&file, high_offset, "HIGH!", 5, &written) == EXT2_OK && written == 5,
        "write above 4 GiB (triple indirect + i_size_high)"
    );
    test_check(ext2_file_size(&file) == high_offset + 5, "64-bit file size reported");
    test_check(ext2_le32(file.inode_data + EXT2_INODE_SIZE_HIGH) == 1U, "i_size_high written");
    test_check(ext2_close(&file) == EXT2_OK, "close /huge.bin");

    uint32_t huge_inode = 0;
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/huge.bin", &huge_inode) == EXT2_OK, "resolve /huge.bin");
    Ext2Stat stat;
    test_check(
        ext2_get_stat(volume, huge_inode, &stat) == EXT2_OK && stat.size == high_offset + 5,
        "stat reports 64-bit size"
    );
    test_check(ext2_open(volume, huge_inode, &file) == EXT2_OK, "reopen /huge.bin");
    char read_back[8];
    uint64_t read_bytes = 0;
    test_check(
        ext2_file_read(&file, high_offset - 3, read_back, 8, &read_bytes) == EXT2_OK && read_bytes == 8
            && read_back[0] == 0 && read_back[3] == 'H' && read_back[7] == '!',
        "read above 4 GiB across hole and data"
    );
    test_check(
        ext2_file_read(&file, 0, read_back, 8, &read_bytes) == EXT2_OK && read_bytes == 8
            && read_back[0] == 0 && read_back[7] == 0,
        "low offset reads as sparse zero"
    );
    test_check(ext2_file_truncate(&file, 5) == EXT2_OK, "truncate huge sparse file down");
    test_check(ext2_file_size(&file) == 5 && ext2_le32(file.inode_data + EXT2_INODE_SIZE_HIGH) == 0, "size high cleared");
    test_check(ext2_close(&file) == EXT2_OK, "close truncated huge file");
    test_check(ext2_delete_file(volume, EXT2_ROOT_INODE, "huge.bin") == EXT2_OK, "delete /huge.bin");
    test_check(volume->free_blocks_count == free_blocks_base, "free blocks restored after huge file");
    test_check(ext2_unmount(volume) == EXT2_OK, "unmount huge volume");
    free(volume);
    mem_device_destroy(&device);
}

static void test_corruption_repair(void) {
    printf("== corruption detection and repair ==\n");
    MemDevice device;
    test_check(mem_device_init(&device, 256), "allocate repair test device");
    Ext2Device raw = mem_ext2_device(&device);
    Ext2FormatOptions options;
    memset(&options, 0, sizeof(options));
    options.block_count = 256;
    options.blocks_per_group = 128;
    test_check(ext2_format(&raw, &options) == EXT2_OK, "format repair test volume");

    Ext2Volume *volume = volume_new();
    test_check(volume != NULL && ext2_mount(volume, &raw, 0) == EXT2_OK, "mount repair test volume");
    if (volume == NULL) {
        mem_device_destroy(&device);
        return;
    }
    Ext2File file;
    test_check(ext2_create_file(volume, EXT2_ROOT_INODE, "data.txt", &file) == EXT2_OK, "create repair test file");
    uint8_t payload[5000];
    for (uint32_t index = 0; index < sizeof(payload); index++) {
        payload[index] = (uint8_t)(index * 7U);
    }
    uint64_t written = 0;
    test_check(
        ext2_file_write(&file, 0, payload, sizeof(payload), &written) == EXT2_OK && written == sizeof(payload),
        "write repair test payload"
    );
    test_check(ext2_close(&file) == EXT2_OK, "close repair test file");
    test_check(ext2_mkdir(volume, EXT2_ROOT_INODE, "sub", NULL) == EXT2_OK, "mkdir /sub");
    test_check(ext2_unmount(volume) == EXT2_OK, "unmount before injecting faults");
    free(volume);

    // Corrupt the superblock free block counter and set a bogus used bit in the block bitmap.
    uint8_t *block_zero = mem_page(&device, 0);
    test_check(block_zero != NULL, "block 0 present");
    uint32_t original_free = ext2_le32(block_zero + EXT2_SUPER_OFFSET + EXT2_SUPER_FREE_BLOCKS_COUNT);
    ext2_put_le32(block_zero + EXT2_SUPER_OFFSET + EXT2_SUPER_FREE_BLOCKS_COUNT, original_free + 5U);

    // Group descriptor for group 0 lives in block 1.
    uint8_t *gdt_block = mem_page(&device, 1);
    test_check(gdt_block != NULL, "gdt block present");
    uint32_t block_bitmap_block = ext2_le32(gdt_block + EXT2_GD_BLOCK_BITMAP);
    uint8_t *bitmap = mem_page(&device, block_bitmap_block);
    test_check(bitmap != NULL, "bitmap block present");
    // Find a clear bit in the data area and set it to 1.
    bool set_bogus = false;
    uint32_t total_blocks = 256;
    for (uint32_t index = 0; index < total_blocks && !set_bogus; index++) {
        uint8_t mask = (uint8_t)(1U << (index & 7U));
        if ((bitmap[index >> 3U] & mask) == 0) {
            bitmap[index >> 3U] |= mask;
            set_bogus = true;
        }
    }
    test_check(set_bogus, "inject bogus block bitmap bit");

    volume = volume_new();
    test_check(volume != NULL && ext2_mount(volume, &raw, 0) == EXT2_OK, "remount corrupted volume");
    if (volume == NULL) {
        mem_device_destroy(&device);
        return;
    }
    Ext2CheckReport report;
    test_check(ext2_check(volume, false, &report) == EXT2_OK && report.errors >= 2, "check detects injected faults");
    if (report.errors < 2) {
        fprintf(stderr, "  errors=%u first=%s\n", report.errors, report.first_error);
    }
    Ext2CheckReport repair_report;
    test_check(ext2_check(volume, true, &repair_report) == EXT2_OK && repair_report.repaired >= 2, "check repair fixes faults");
    Ext2CheckReport clean_report;
    test_check(ext2_check(volume, false, &clean_report) == EXT2_OK && clean_report.errors == 0, "volume clean after repair");
    if (clean_report.errors != 0) {
        fprintf(stderr, "  first error after repair: %s\n", clean_report.first_error);
    }

    uint8_t buffer[6000];
    uint64_t size = 0;
    test_check(
        read_file(volume, "/data.txt", buffer, sizeof(buffer), &size)
            && size == sizeof(payload) && memcmp(buffer, payload, size) == 0,
        "user data survives check and repair"
    );
    uint32_t sub = 0;
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/sub", &sub) == EXT2_OK && sub != 0, "directory intact after repair");
    test_check(ext2_unmount(volume) == EXT2_OK, "unmount repaired volume");
    free(volume);

    // I/O error propagation.
    device.fail_reads = true;
    volume = volume_new();
    test_check(ext2_mount(volume, &raw, 0) == EXT2_ERR_IO, "mount reports I/O error");
    free(volume);
    device.fail_reads = false;
    mem_device_destroy(&device);
}

static void test_resize_volume(void) {
    printf("== growing an ext2 volume in place ==\n");
    MemDevice device;
    test_check(mem_device_init(&device, 700), "allocate resize device");
    Ext2Device raw = mem_ext2_device(&device);
    Ext2FormatOptions options;
    memset(&options, 0, sizeof(options));
    options.first_block = 0;
    options.block_count = 300;
    options.blocks_per_group = 128;
    options.volume_name = "grow";
    options.uuid_seed = 4321;
    test_check(ext2_format(&raw, &options) == EXT2_OK, "format 300-block volume");

    Ext2Volume *volume = volume_new();
    test_check(volume != NULL, "allocate resize volume handle");
    if (volume == NULL) {
        mem_device_destroy(&device);
        return;
    }
    test_check(ext2_mount(volume, &raw, 0) == EXT2_OK, "mount 300-block volume");
    test_check(volume->blocks_count == 300 && volume->group_count == 3, "initial resize geometry");

    uint32_t dir_inode = 0;
    test_check(ext2_mkdir(volume, EXT2_ROOT_INODE, "keep", &dir_inode) == EXT2_OK, "mkdir /keep before resize");
    Ext2File file;
    test_check(ext2_create_file(volume, dir_inode, "data.txt", &file) == EXT2_OK, "create /keep/data.txt");
    const char *payload = "resize-payload";
    uint64_t written = 0;
    test_check(
        ext2_file_write(&file, 0, payload, strlen(payload), &written) == EXT2_OK
            && written == strlen(payload),
        "write /keep/data.txt before resize"
    );
    test_check(ext2_close(&file) == EXT2_OK, "close /keep/data.txt before resize");
    uint32_t old_free_blocks = volume->free_blocks_count;
    uint32_t old_free_inodes = volume->free_inodes_count;
    uint32_t old_inodes_count = volume->inodes_count;
    test_check(ext2_unmount(volume) == EXT2_OK, "unmount before resize");

    test_check(ext2_resize(&raw, 0, 300) == EXT2_ERR_RANGE, "resize rejects unchanged size");
    test_check(ext2_resize(&raw, 0, 200) == EXT2_ERR_RANGE, "resize rejects shrinking");
    test_check(ext2_resize(&raw, 0, 600) == EXT2_OK, "grow volume from 300 to 600 blocks");

    uint8_t *backup = mem_page(&device, 384);
    test_check(
        backup != NULL
            && ext2_le16(backup + EXT2_SUPER_OFFSET_MAGIC) == EXT2_SUPER_MAGIC
            && ext2_le32(backup + EXT2_SUPER_BLOCKS_COUNT) == 600,
        "new group backup superblock updated"
    );

    test_check(ext2_mount(volume, &raw, 0) == EXT2_OK, "mount grown volume");
    test_check(volume->blocks_count == 600 && volume->group_count == 5, "grown resize geometry");
    test_check(volume->inodes_count == old_inodes_count + 64U, "grown inode count");
    test_check(volume->free_inodes_count == old_free_inodes + 64U, "grown free inodes");
    test_check(volume->free_blocks_count == old_free_blocks + 292U, "grown free blocks");

    uint8_t buffer[64];
    uint64_t size = 0;
    test_check(
        read_file(volume, "/keep/data.txt", buffer, sizeof(buffer), &size)
            && size == strlen(payload)
            && memcmp(buffer, payload, size) == 0,
        "existing file survives resize"
    );

    uint32_t root_inode = EXT2_ROOT_INODE;
    test_check(ext2_create_file(volume, root_inode, "after.bin", &file) == EXT2_OK, "create file in grown volume");
    uint8_t page[EXT2_BLOCK_SIZE];
    for (uint32_t index = 0; index < EXT2_BLOCK_SIZE; index++) {
        page[index] = (uint8_t)(index * 7U + 1U);
    }
    bool write_ok = true;
    for (uint32_t block = 0; block < 17; block++) {
        uint64_t count = 0;
        if (ext2_file_write(&file, (uint64_t)block * EXT2_BLOCK_SIZE, page, sizeof(page), &count) != EXT2_OK
            || count != sizeof(page)) {
            write_ok = false;
            break;
        }
    }
    test_check(write_ok, "write new file in grown volume");
    test_check(ext2_close(&file) == EXT2_OK, "close grown file");
    uint32_t after_inode = 0;
    uint64_t out_read = 0;
    uint8_t first_block[EXT2_BLOCK_SIZE];
    test_check(
        ext2_resolve(volume, EXT2_ROOT_INODE, "/after.bin", &after_inode) == EXT2_OK
            && ext2_open(volume, after_inode, &file) == EXT2_OK
            && ext2_file_size(&file) == 17U * EXT2_BLOCK_SIZE
            && ext2_file_read(&file, 0, first_block, sizeof(first_block), &out_read) == EXT2_OK
            && out_read == sizeof(first_block)
            && memcmp(first_block, page, sizeof(first_block)) == 0,
        "read new file in grown volume"
    );
    test_check(ext2_close(&file) == EXT2_OK, "close after reading grown file");
    test_check(ext2_delete_file(volume, root_inode, "after.bin") == EXT2_OK, "delete new file in grown volume");

    Ext2CheckReport report;
    test_check(ext2_check(volume, false, &report) == EXT2_OK && report.errors == 0, "grown volume passes check");
    if (report.errors != 0) {
        fprintf(stderr, "  first resize check error: %s\n", report.first_error);
    }
    test_check(ext2_unmount(volume) == EXT2_OK, "unmount grown volume");
    free(volume);
    mem_device_destroy(&device);
}

static void test_timestamps(void) {
    printf("== inode and superblock timestamps ==\n");
    MemDevice device;
    test_check(mem_device_init(&device, 300), "allocate timestamp device");
    device.use_time = true;
    device.now = 1000;
    Ext2Device raw = mem_ext2_device(&device);
    Ext2FormatOptions options;
    memset(&options, 0, sizeof(options));
    options.block_count = 256;
    options.blocks_per_group = 128;
    test_check(ext2_format(&raw, &options) == EXT2_OK, "format timestamp volume");

    uint8_t *block0 = mem_page(&device, 0);
    test_check(
        block0 != NULL
            && ext2_le32(block0 + EXT2_SUPER_OFFSET + EXT2_SUPER_MTIME) == 1000
            && ext2_le32(block0 + EXT2_SUPER_OFFSET + EXT2_SUPER_WTIME) == 1000
            && ext2_le32(block0 + EXT2_SUPER_OFFSET + EXT2_SUPER_LASTCHECK) == 1000,
        "format writes superblock timestamps"
    );

    Ext2Volume *volume = volume_new();
    test_check(volume != NULL, "allocate timestamp volume");
    test_check(ext2_mount(volume, &raw, 0) == EXT2_OK, "mount timestamp volume");
    Ext2Stat stat;
    test_check(
        ext2_get_stat(volume, EXT2_ROOT_INODE, &stat) == EXT2_OK
            && stat.atime == 1000 && stat.mtime == 1000 && stat.ctime == 1000,
        "root inode formatted timestamp"
    );

    device.now = 2000;
    Ext2File file;
    test_check(ext2_create_file(volume, EXT2_ROOT_INODE, "time.txt", &file) == EXT2_OK, "create timestamp file");
    uint32_t inode = 0;
    test_check(ext2_resolve(volume, EXT2_ROOT_INODE, "/time.txt", &inode) == EXT2_OK, "resolve timestamp file");
    test_check(
        ext2_get_stat(volume, inode, &stat) == EXT2_OK
            && stat.atime == 2000 && stat.mtime == 2000 && stat.ctime == 2000,
        "create initializes inode timestamps"
    );
    test_check(
        ext2_get_stat(volume, EXT2_ROOT_INODE, &stat) == EXT2_OK
            && stat.mtime == 2000 && stat.ctime == 2000,
        "create updates parent directory timestamps"
    );

    device.now = 3000;
    uint64_t written = 0;
    test_check(
        ext2_file_write(&file, 0, "abc", 3, &written) == EXT2_OK && written == 3,
        "write timestamp file"
    );
    test_check(ext2_close(&file) == EXT2_OK, "close timestamp file after write");
    test_check(
        ext2_get_stat(volume, inode, &stat) == EXT2_OK
            && stat.atime == 2000 && stat.mtime == 3000 && stat.ctime == 3000,
        "write updates mtime and ctime"
    );

    device.now = 4000;
    char buffer[8];
    uint64_t read_bytes = 0;
    test_check(
        ext2_open(volume, inode, &file) == EXT2_OK
            && ext2_file_read(&file, 0, buffer, 3, &read_bytes) == EXT2_OK
            && read_bytes == 3
            && ext2_close(&file) == EXT2_OK,
        "read timestamp file"
    );
    test_check(
        ext2_get_stat(volume, inode, &stat) == EXT2_OK
            && stat.atime == 4000 && stat.mtime == 3000 && stat.ctime == 3000,
        "read updates atime on close"
    );

    device.now = 5000;
    test_check(ext2_set_times(volume, inode, 5100, 5200) == EXT2_OK, "set explicit times");
    test_check(
        ext2_get_stat(volume, inode, &stat) == EXT2_OK
            && stat.atime == 5100 && stat.mtime == 5200 && stat.ctime == 5000,
        "explicit times and ctime updated"
    );
    test_check(
        ext2_set_times(volume, inode, 0x100000000ULL, 0) == EXT2_ERR_RANGE,
        "reject timestamp outside ext2 range"
    );

    device.now = 6000;
    uint32_t directory_inode = 0;
    test_check(
        ext2_mkdir(volume, EXT2_ROOT_INODE, "time-dir", &directory_inode) == EXT2_OK,
        "create timestamp directory"
    );
    test_check(
        ext2_get_stat(volume, directory_inode, &stat) == EXT2_OK
            && stat.atime == 6000 && stat.mtime == 6000 && stat.ctime == 6000,
        "mkdir initializes directory timestamps"
    );
    test_check(
        ext2_get_stat(volume, EXT2_ROOT_INODE, &stat) == EXT2_OK
            && stat.mtime == 6000 && stat.ctime == 6000,
        "mkdir updates parent directory times"
    );

    device.now = 7000;
    test_check(
        ext2_rename(volume, EXT2_ROOT_INODE, "time.txt", directory_inode, "moved.txt") == EXT2_OK,
        "rename timestamp file"
    );
    test_check(
        ext2_resolve(volume, EXT2_ROOT_INODE, "/time-dir/moved.txt", &inode) == EXT2_OK
            && ext2_get_stat(volume, inode, &stat) == EXT2_OK
            && stat.atime == 5100 && stat.mtime == 5200 && stat.ctime == 7000,
        "rename updates source ctime and preserves times"
    );
    test_check(
        ext2_get_stat(volume, directory_inode, &stat) == EXT2_OK
            && stat.mtime == 7000 && stat.ctime == 7000,
        "rename updates destination directory times"
    );
    test_check(
        ext2_get_stat(volume, EXT2_ROOT_INODE, &stat) == EXT2_OK
            && stat.mtime == 7000 && stat.ctime == 7000,
        "rename updates source directory times"
    );

    device.now = 8000;
    test_check(
        ext2_delete_file(volume, directory_inode, "moved.txt") == EXT2_OK,
        "delete timestamp file"
    );
    test_check(
        ext2_get_stat(volume, directory_inode, &stat) == EXT2_OK
            && stat.mtime == 8000 && stat.ctime == 8000,
        "delete updates directory times"
    );
    device.now = 9000;
    test_check(ext2_rmdir(volume, EXT2_ROOT_INODE, "time-dir") == EXT2_OK, "remove timestamp directory");
    test_check(
        ext2_get_stat(volume, EXT2_ROOT_INODE, &stat) == EXT2_OK
            && stat.mtime == 9000 && stat.ctime == 9000,
        "rmdir updates parent directory times"
    );

    device.now = 10000;
    test_check(ext2_unmount(volume) == EXT2_OK, "unmount timestamp volume");
    block0 = mem_page(&device, 0);
    test_check(
        block0 != NULL
            && ext2_le32(block0 + EXT2_SUPER_OFFSET + EXT2_SUPER_MTIME) == 1000
            && ext2_le32(block0 + EXT2_SUPER_OFFSET + EXT2_SUPER_WTIME) == 10000,
        "mount and unmount update superblock times"
    );

    device.now = 11000;
    test_check(ext2_mount(volume, &raw, 0) == EXT2_OK, "remount timestamp volume");
    device.now = 12000;
    test_check(ext2_sync(volume) == EXT2_OK, "sync timestamp volume");
    block0 = mem_page(&device, 0);
    test_check(
        block0 != NULL
            && ext2_le32(block0 + EXT2_SUPER_OFFSET + EXT2_SUPER_MTIME) == 11000
            && ext2_le32(block0 + EXT2_SUPER_OFFSET + EXT2_SUPER_WTIME) == 12000,
        "remount and sync update superblock times"
    );
    test_check(ext2_unmount(volume) == EXT2_OK, "unmount synced timestamp volume");
    free(volume);
    mem_device_destroy(&device);
}

static void test_read_only_mount(void) {
    printf("== read-only mount skips metadata writes ==\n");
    MemDevice device;
    test_check(mem_device_init(&device, 600), "allocate read-only test device");
    device.use_time = true;
    device.now = 1000;
    Ext2Device raw = mem_ext2_device(&device);
    Ext2FormatOptions options;
    memset(&options, 0, sizeof(options));
    options.block_count = 512;
    options.blocks_per_group = 128;
    test_check(ext2_format(&raw, &options) == EXT2_OK, "format read-only test volume");

    Ext2Volume *volume = volume_new();
    test_check(volume != NULL, "allocate read-only test volume");
    test_check(ext2_mount(volume, &raw, 0) == EXT2_OK, "mount read-only test volume for setup");
    device.now = 1200;
    Ext2File file;
    test_check(ext2_create_file(volume, EXT2_ROOT_INODE, "blob.bin", &file) == EXT2_OK, "create read-only test file");
    uint8_t block[EXT2_BLOCK_SIZE];
    uint64_t written = 0;
    bool write_ok = true;
    for (uint32_t index = 0; index < 20; index++) {
        for (uint32_t byte = 0; byte < EXT2_BLOCK_SIZE; byte++) {
            block[byte] = (uint8_t)(index * 17U + byte);
        }
        if (ext2_file_write(
                &file,
                (uint64_t)index * EXT2_BLOCK_SIZE,
                block,
                EXT2_BLOCK_SIZE,
                &written
            ) != EXT2_OK || written != EXT2_BLOCK_SIZE) {
            write_ok = false;
            break;
        }
    }
    test_check(write_ok, "write multi-block file");
    test_check(ext2_close(&file) == EXT2_OK, "close multi-block file");
    uint32_t inode = 0;
    test_check(
        ext2_resolve(volume, EXT2_ROOT_INODE, "/blob.bin", &inode) == EXT2_OK,
        "resolve multi-block file before read-only mount"
    );
    Ext2Stat stat;
    test_check(
        ext2_get_stat(volume, inode, &stat) == EXT2_OK && stat.atime == 1200,
        "record atime before read-only mount"
    );
    device.now = 1300;
    test_check(ext2_unmount(volume) == EXT2_OK, "unmount read-only setup volume");

    device.read_only = true;
    device.fail_writes = true;
    device.write_attempts = 0;
    device.now = 2000;
    raw = mem_ext2_device(&device);
    test_check(ext2_mount(volume, &raw, 0) == EXT2_OK, "mount read-only device");
    test_check(device.write_attempts == 0, "read-only mount does not write");
    test_check(
        ext2_resolve(volume, EXT2_ROOT_INODE, "/blob.bin", &inode) == EXT2_OK,
        "resolve multi-block file on read-only mount"
    );
    test_check(ext2_open(volume, inode, &file) == EXT2_OK, "open multi-block file on read-only mount");
    uint64_t read_bytes = 0;
    bool read_ok = true;
    for (uint32_t index = 0; index < 20; index++) {
        uint8_t verify[EXT2_BLOCK_SIZE];
        if (ext2_file_read(
                &file,
                (uint64_t)index * EXT2_BLOCK_SIZE,
                verify,
                EXT2_BLOCK_SIZE,
                &read_bytes
            ) != EXT2_OK || read_bytes != EXT2_BLOCK_SIZE) {
            read_ok = false;
            break;
        }
        for (uint32_t byte = 0; byte < EXT2_BLOCK_SIZE; byte++) {
            if (verify[byte] != (uint8_t)(index * 17U + byte)) {
                read_ok = false;
                break;
            }
        }
        if (!read_ok) {
            break;
        }
    }
    test_check(read_ok, "read multi-block file on read-only mount");
    test_check(ext2_close(&file) == EXT2_OK, "close multi-block file on read-only mount");
    test_check(
        ext2_get_stat(volume, inode, &stat) == EXT2_OK && stat.atime == 1200,
        "read-only read preserves atime"
    );
    test_check(device.write_attempts == 0, "read-only reads do not write metadata");
    test_check(ext2_unmount(volume) == EXT2_OK, "unmount read-only volume");
    test_check(device.write_attempts == 0, "read-only unmount does not write");
    free(volume);
    mem_device_destroy(&device);
}

int main(void) {
    test_basic_volume();
    test_large_volume();
    test_huge_volume_page_size();
    test_corruption_repair();
    test_resize_volume();
    test_timestamps();
    test_read_only_mount();
    if (failures != 0) {
        fprintf(stderr, "%d ext2 test(s) failed (%d checks)\n", failures, checks_run);
        return 1;
    }
    printf("All %d ext2 checks passed\n", checks_run);
    return 0;
}
