#ifndef WDOS_HOST_H
#define WDOS_HOST_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "../../../Firmware/FileSystem/ext2.h"

#define WDOS_HOST_BLOCK_SIZE 4096U

typedef struct WdosHostDisk {
    FILE *file;
    bool writable;
    uint64_t block_size;
    uint64_t data_start_block;
    uint64_t data_block_count;
    uint64_t total_block_count;
} WdosHostDisk;

bool wdos_host_disk_create(const char *path, uint64_t data_block_count, WdosHostDisk *disk, char *error, size_t error_size);
bool wdos_host_disk_open(const char *path, WdosHostDisk *disk, char *error, size_t error_size);
bool wdos_host_disk_open_readonly(const char *path, WdosHostDisk *disk, char *error, size_t error_size);
bool wdos_host_disk_resize(WdosHostDisk *disk, uint64_t new_data_block_count, char *error, size_t error_size);
void wdos_host_disk_close(WdosHostDisk *disk);
int wdos_host_disk_read(void *context, uint64_t block, void *buffer);
int wdos_host_disk_write(void *context, uint64_t block, const void *buffer);
Ext2Device wdos_host_ext2_device(WdosHostDisk *disk);

bool wdos_host_image_span_blocks(WdosHostDisk *disk, uint64_t *blocks_out, char *error, size_t error_size);
bool wdos_host_normalize_path(const char *input, char *output, size_t output_capacity);
bool wdos_host_ensure_parents(Ext2Volume *volume, const char *normalized, char *error, size_t error_size);
bool wdos_host_add_file(Ext2Volume *volume, const char *host_path, const char *dos_path, char *error, size_t error_size);
bool wdos_host_extract_path(
    Ext2Volume *volume,
    const char *dos_path,
    const char *host_path,
    uint64_t *files_extracted,
    char *error,
    size_t error_size
);
bool wdos_host_make_directory(const char *path, char *error, size_t error_size);
bool wdos_host_make_directories(const char *path, char *error, size_t error_size);
void wdos_host_write_le32(uint8_t *destination, uint32_t value);
void wdos_host_write_le64(uint8_t *destination, uint64_t value);
uint32_t wdos_host_read_le32(const uint8_t *source);
uint64_t wdos_host_read_le64(const uint8_t *source);

#endif
