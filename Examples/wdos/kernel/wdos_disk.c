#include "wdos.h"
#include "wdos_lib.h"

extern long wind_disk_read_block(uint64_t block, void *buffer);
extern long wind_disk_write_block(uint64_t block, const void *buffer);
extern long wind_disk_select(void *buffer);

#define WDOS_SSD_INFO_PACKET_SIZE 64U
#define WDOS_SSD_INFO_VERSION 1U
#define WDOS_SSD_INFO_MAGIC 0x464E494453535752ULL

static uint8_t wdos_probe_buffer[4096];
static uint8_t wdos_info_packet[WDOS_SSD_INFO_PACKET_SIZE];

static uint32_t disk_le32(const uint8_t *source) {
    return (uint32_t)source[0]
        | ((uint32_t)source[1] << 8)
        | ((uint32_t)source[2] << 16)
        | ((uint32_t)source[3] << 24);
}

static uint64_t disk_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

int wdos_disk_read_adapter(void *context, uint64_t block, void *buffer) {
    (void)context;
    return wind_disk_read_block(block, buffer) == 1 ? 0 : -1;
}

int wdos_disk_write_adapter(void *context, uint64_t block, const void *buffer) {
    (void)context;
    return wind_disk_write_block(block, buffer) == 1 ? 0 : -1;
}

int wdos_disk_probe(uint64_t *volume_start_block, uint64_t *volume_block_count, uint64_t *total_block_count) {
    if (volume_start_block == NULL || volume_block_count == NULL) {
        return EXT2_ERR_INVALID;
    }
    *volume_start_block = 0;
    *volume_block_count = 0;
    if (total_block_count != NULL) {
        *total_block_count = 0;
    }
    if (wind_disk_read_block(0, wdos_probe_buffer) != 1) {
        return EXT2_ERR_IO;
    }
    if (wdos_memcmp(wdos_probe_buffer, "RWINDIMG", 8) != 0
        || disk_le32(wdos_probe_buffer + 8) != 1) {
        return EXT2_ERR_CORRUPT;
    }
    uint32_t segment_count = disk_le32(wdos_probe_buffer + 12);
    if (segment_count > 4096) {
        return EXT2_ERR_CORRUPT;
    }
    uint64_t maximum_end = 4096;
    uint32_t cached_block = 0;
    for (uint32_t index = 0; index < segment_count; index++) {
        uint64_t entry_offset = 32ULL + (uint64_t)index * 32ULL;
        uint32_t block = (uint32_t)(entry_offset / 4096ULL);
        uint32_t in_block = (uint32_t)(entry_offset % 4096ULL);
        if (block != cached_block) {
            if (wind_disk_read_block(block, wdos_probe_buffer) != 1) {
                return EXT2_ERR_IO;
            }
            cached_block = block;
        }
        uint64_t length = disk_le64(wdos_probe_buffer + in_block + 8);
        uint64_t file_offset = disk_le64(wdos_probe_buffer + in_block + 16);
        uint32_t flags = disk_le32(wdos_probe_buffer + in_block + 24);
        if ((flags & 0x10U) != 0 && length > 0) {
            uint64_t end = file_offset + length;
            if (end > maximum_end) {
                maximum_end = end;
            }
        }
    }
    uint64_t image_blocks = (maximum_end + 4095ULL) / 4096ULL;
    if (image_blocks == 0) {
        image_blocks = 1;
    }
    if (wind_disk_select(wdos_info_packet) != 1) {
        return EXT2_ERR_IO;
    }
    if (disk_le64(wdos_info_packet + 0x00) != WDOS_SSD_INFO_MAGIC
        || disk_le32(wdos_info_packet + 0x08) != WDOS_SSD_INFO_VERSION
        || disk_le32(wdos_info_packet + 0x0C) != 4096U) {
        return EXT2_ERR_CORRUPT;
    }
    uint64_t data_block_count = disk_le64(wdos_info_packet + 0x18);
    uint64_t total_blocks = disk_le64(wdos_info_packet + 0x20);
    if (data_block_count == 0 || image_blocks >= data_block_count) {
        return EXT2_ERR_RANGE;
    }
    *volume_start_block = image_blocks;
    *volume_block_count = data_block_count - image_blocks;
    if (total_block_count != NULL) {
        *total_block_count = total_blocks;
    }
    return EXT2_OK;
}
