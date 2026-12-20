#ifndef SSD_H
#define SSD_H

#include <stdint.h>
#include <stdbool.h>

#define SSD_BLOCK_SIZE 4096U
#define SSD_DATA_START_BLOCK 1U

#define SSD_INFO_PACKET_SIZE 64U
#define SSD_INFO_VERSION 1U
#define SSD_INFO_MAGIC 0x464E494453535752ULL

enum SSDInfoOffset {
    SSD_INFO_OFFSET_MAGIC = 0x00,
    SSD_INFO_OFFSET_VERSION = 0x08,
    SSD_INFO_OFFSET_BLOCK_SIZE = 0x0C,
    SSD_INFO_OFFSET_DATA_START_BLOCK = 0x10,
    SSD_INFO_OFFSET_DATA_BLOCK_COUNT = 0x18,
    SSD_INFO_OFFSET_TOTAL_BLOCK_COUNT = 0x20,
    SSD_INFO_OFFSET_RESERVED = 0x28,
};

enum SSDCommand {
    SSD_COMMAND_SELECT = 0,
    SSD_COMMAND_READ = 1,
    SSD_COMMAND_WRITE = 2,
};

enum SSDCompletion {
    SSD_COMPLETION_PENDING = 0,
    SSD_COMPLETION_SUCCESS = 1,
    SSD_COMPLETION_INVALID_OPERATION = 2,
    SSD_COMPLETION_INVALID_BLOCK = 3,
    SSD_COMPLETION_INVALID_MEMORY = 4,
    SSD_COMPLETION_IO_ERROR = 5,
};

enum SSDError {
    SSD_ERROR_NONE = 0,
    SSD_ERROR_INVALID_ARGUMENT,
    SSD_ERROR_OPEN_FILE,
    SSD_ERROR_INVALID_METADATA,
    SSD_ERROR_IMAGE_TOO_LARGE,
    SSD_ERROR_OUT_OF_MEMORY,
    SSD_ERROR_THREAD,
    SSD_ERROR_IO,
};

typedef bool (*SSDGuestReadFunction)(void *context, uint64_t address, void *destination, uint64_t length);
typedef bool (*SSDGuestWriteFunction)(void *context, uint64_t address, const void *source, uint64_t length);
typedef void (*SSDCompletionCallback)(void *context);

struct SSDGuestMemory {
    void *context;
    SSDGuestReadFunction read;
    SSDGuestWriteFunction write;
};
typedef struct SSDGuestMemory SSDGuestMemory_t;

struct SSDRequest {
    enum SSDCommand command;
    uint64_t block_address;
    uint64_t block_count;
    uint64_t memory_address;
    uint64_t status_address;
};
typedef struct SSDRequest SSDRequest_t;

struct SSDInfo {
    uint32_t block_size;
    uint64_t data_start_block;
    uint64_t data_block_count;
    uint64_t total_block_count;
};
typedef struct SSDInfo SSDInfo_t;

struct SSD;
typedef struct SSD SSD_t;

bool ssd_create_image(const char *image_path, uint64_t data_block_count, enum SSDError *error);
SSD_t *ssd_open(const char *image_path, const SSDGuestMemory_t *guest_memory, enum SSDError *error);
void ssd_close(SSD_t *ssd);
bool ssd_submit(SSD_t *ssd, const SSDRequest_t *request);
void ssd_set_completion_callback(SSD_t *ssd, SSDCompletionCallback callback, void *context);
bool ssd_get_info(const SSD_t *ssd, SSDInfo_t *info);

#endif
