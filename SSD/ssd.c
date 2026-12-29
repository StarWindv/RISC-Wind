// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./ssd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include "../Image/host_platform.h"

#define SSD_FORMAT_VERSION 1U
#define SSD_METADATA_MAGIC 0x445353444E495752ULL

enum SSDMetadataOffset {
    SSD_METADATA_OFFSET_MAGIC = 0x00,
    SSD_METADATA_OFFSET_VERSION = 0x08,
    SSD_METADATA_OFFSET_BLOCK_SIZE = 0x0C,
    SSD_METADATA_OFFSET_TOTAL_BLOCK_COUNT = 0x10,
    SSD_METADATA_OFFSET_DATA_START_BLOCK = 0x18,
    SSD_METADATA_OFFSET_DATA_BLOCK_COUNT = 0x20,
};

struct SSDQueueNode {
    SSDRequest_t request;
    struct SSDQueueNode *next;
};

struct SSD {
    FILE *image;
    uint32_t block_size;
    uint64_t data_start_block;
    uint64_t data_block_count;
    uint64_t total_block_count;
    SSDGuestMemory_t guest_memory;

    host_mutex_t queue_lock;
    host_cond_t queue_condition;
    struct SSDQueueNode *queue_head;
    struct SSDQueueNode *queue_tail;
    bool stopping;
    host_thread_t worker_thread;
    SSDCompletionCallback completion_callback;
    void *completion_context;
};

static void write_le32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)(value);
    destination[1] = (uint8_t)(value >> 8);
    destination[2] = (uint8_t)(value >> 16);
    destination[3] = (uint8_t)(value >> 24);
}

static void write_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
    }
}

static uint32_t read_le32(const uint8_t *source) {
    return (uint32_t)source[0]
        | ((uint32_t)source[1] << 8)
        | ((uint32_t)source[2] << 16)
        | ((uint32_t)source[3] << 24);
}

static uint64_t read_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

static void ssd_set_error(enum SSDError *error, enum SSDError value) {
    if (error != NULL) {
        *error = value;
    }
}

static bool ssd_file_seek(FILE *file, uint64_t offset) {
#ifdef _WIN32
    return _fseeki64(file, (int64_t)offset, SEEK_SET) == 0;
#else
    return fseeko(file, (off_t)offset, SEEK_SET) == 0;
#endif
}

static bool ssd_file_size(FILE *file, uint64_t *size) {
#ifdef _WIN32
    if (_fseeki64(file, 0, SEEK_END) != 0) {
        return false;
    }
    int64_t position = _ftelli64(file);
#else
    if (fseeko(file, 0, SEEK_END) != 0) {
        return false;
    }
    off_t position = ftello(file);
#endif
    if (position < 0) {
        return false;
    }
    *size = (uint64_t)position;
    return true;
}

static bool ssd_geometry_is_valid(uint64_t data_block_count, uint64_t *total_blocks) {
    if (data_block_count == 0) {
        return false;
    }
    if (data_block_count > UINT64_MAX - SSD_DATA_START_BLOCK) {
        return false;
    }
    uint64_t computed_total = data_block_count + SSD_DATA_START_BLOCK;
    if (computed_total > (uint64_t)INT64_MAX / SSD_BLOCK_SIZE) {
        return false;
    }
    *total_blocks = computed_total;
    return true;
}

static void ssd_fill_metadata(uint8_t *metadata, uint64_t total_blocks, uint64_t data_block_count) {
    memset(metadata, 0, SSD_BLOCK_SIZE);
    write_le64(metadata + SSD_METADATA_OFFSET_MAGIC, SSD_METADATA_MAGIC);
    write_le32(metadata + SSD_METADATA_OFFSET_VERSION, SSD_FORMAT_VERSION);
    write_le32(metadata + SSD_METADATA_OFFSET_BLOCK_SIZE, SSD_BLOCK_SIZE);
    write_le64(metadata + SSD_METADATA_OFFSET_TOTAL_BLOCK_COUNT, total_blocks);
    write_le64(metadata + SSD_METADATA_OFFSET_DATA_START_BLOCK, SSD_DATA_START_BLOCK);
    write_le64(metadata + SSD_METADATA_OFFSET_DATA_BLOCK_COUNT, data_block_count);
}

bool ssd_create_image(const char *image_path, uint64_t data_block_count, enum SSDError *error) {
    ssd_set_error(error, SSD_ERROR_NONE);
    if (image_path == NULL || data_block_count == 0) {
        ssd_set_error(error, SSD_ERROR_INVALID_ARGUMENT);
        return false;
    }
    uint64_t total_blocks = 0;
    if (!ssd_geometry_is_valid(data_block_count, &total_blocks)) {
        ssd_set_error(error, SSD_ERROR_IMAGE_TOO_LARGE);
        return false;
    }
    uint64_t total_bytes = total_blocks * (uint64_t)SSD_BLOCK_SIZE;

    FILE *file = fopen(image_path, "wb");
    if (file == NULL) {
        ssd_set_error(error, SSD_ERROR_OPEN_FILE);
        return false;
    }

    uint8_t metadata[SSD_BLOCK_SIZE];
    ssd_fill_metadata(metadata, total_blocks, data_block_count);

    bool success = fwrite(metadata, 1, SSD_BLOCK_SIZE, file) == SSD_BLOCK_SIZE;
    if (success) {
        success = ssd_file_seek(file, total_bytes - 1);
        if (success) {
            uint8_t zero = 0;
            success = fwrite(&zero, 1, 1, file) == 1;
        }
    }
    if (fclose(file) != 0) {
        success = false;
    }
    if (!success) {
        remove(image_path);
        ssd_set_error(error, SSD_ERROR_IO);
        return false;
    }
    return true;
}

static bool ssd_block_range_is_valid(const SSD_t *ssd, const SSDRequest_t *request) {
    if (request->block_count == 0) {
        return false;
    }
    if (request->block_address >= ssd->data_block_count) {
        return false;
    }
    if (request->block_count > ssd->data_block_count - request->block_address) {
        return false;
    }
    if (request->block_count > (uint64_t)INT64_MAX / ssd->block_size) {
        return false;
    }
    return true;
}

static bool ssd_memory_range_is_valid(const SSDRequest_t *request, uint64_t byte_length) {
    return byte_length <= UINT64_MAX - request->memory_address;
}

static uint64_t ssd_block_file_offset(const SSD_t *ssd, uint64_t logical_block) {
    return (ssd->data_start_block + logical_block) * (uint64_t)ssd->block_size;
}

static void ssd_write_status(SSD_t *ssd, uint64_t status_address, enum SSDCompletion completion) {
    uint8_t status_bytes[8];
    write_le64(status_bytes, (uint64_t)completion);
    ssd->guest_memory.write(ssd->guest_memory.context, status_address, status_bytes, sizeof(status_bytes));
}

static enum SSDCompletion ssd_execute_select(SSD_t *ssd, const SSDRequest_t *request) {
    uint8_t packet[SSD_INFO_PACKET_SIZE];
    memset(packet, 0, sizeof(packet));
    write_le64(packet + SSD_INFO_OFFSET_MAGIC, SSD_INFO_MAGIC);
    write_le32(packet + SSD_INFO_OFFSET_VERSION, SSD_INFO_VERSION);
    write_le32(packet + SSD_INFO_OFFSET_BLOCK_SIZE, ssd->block_size);
    write_le64(packet + SSD_INFO_OFFSET_DATA_START_BLOCK, ssd->data_start_block);
    write_le64(packet + SSD_INFO_OFFSET_DATA_BLOCK_COUNT, ssd->data_block_count);
    write_le64(packet + SSD_INFO_OFFSET_TOTAL_BLOCK_COUNT, ssd->total_block_count);

    if (!ssd->guest_memory.write(ssd->guest_memory.context, request->memory_address, packet, sizeof(packet))) {
        return SSD_COMPLETION_INVALID_MEMORY;
    }
    return SSD_COMPLETION_SUCCESS;
}

static enum SSDCompletion ssd_execute_read(SSD_t *ssd, const SSDRequest_t *request) {
    if (!ssd_block_range_is_valid(ssd, request)) {
        return SSD_COMPLETION_INVALID_BLOCK;
    }
    uint64_t total_bytes = request->block_count * (uint64_t)ssd->block_size;
    if (!ssd_memory_range_is_valid(request, total_bytes)) {
        return SSD_COMPLETION_INVALID_MEMORY;
    }

    clearerr(ssd->image);
    uint8_t block_buffer[SSD_BLOCK_SIZE];
    for (uint64_t index = 0; index < request->block_count; index++) {
        uint64_t logical_block = request->block_address + index;
        uint64_t file_offset = ssd_block_file_offset(ssd, logical_block);
        if (!ssd_file_seek(ssd->image, file_offset)) {
            return SSD_COMPLETION_IO_ERROR;
        }
        if (fread(block_buffer, 1, SSD_BLOCK_SIZE, ssd->image) != SSD_BLOCK_SIZE) {
            return SSD_COMPLETION_IO_ERROR;
        }
        uint64_t destination = request->memory_address + index * (uint64_t)ssd->block_size;
        if (!ssd->guest_memory.write(ssd->guest_memory.context, destination, block_buffer, SSD_BLOCK_SIZE)) {
            return SSD_COMPLETION_INVALID_MEMORY;
        }
    }
    return SSD_COMPLETION_SUCCESS;
}

static enum SSDCompletion ssd_execute_write(SSD_t *ssd, const SSDRequest_t *request) {
    if (!ssd_block_range_is_valid(ssd, request)) {
        return SSD_COMPLETION_INVALID_BLOCK;
    }
    uint64_t total_bytes = request->block_count * (uint64_t)ssd->block_size;
    if (!ssd_memory_range_is_valid(request, total_bytes)) {
        return SSD_COMPLETION_INVALID_MEMORY;
    }

    clearerr(ssd->image);
    uint8_t block_buffer[SSD_BLOCK_SIZE];
    for (uint64_t index = 0; index < request->block_count; index++) {
        uint64_t source = request->memory_address + index * (uint64_t)ssd->block_size;
        if (!ssd->guest_memory.read(ssd->guest_memory.context, source, block_buffer, SSD_BLOCK_SIZE)) {
            return SSD_COMPLETION_INVALID_MEMORY;
        }
        uint64_t logical_block = request->block_address + index;
        uint64_t file_offset = ssd_block_file_offset(ssd, logical_block);
        if (!ssd_file_seek(ssd->image, file_offset)) {
            return SSD_COMPLETION_IO_ERROR;
        }
        if (fwrite(block_buffer, 1, SSD_BLOCK_SIZE, ssd->image) != SSD_BLOCK_SIZE) {
            return SSD_COMPLETION_IO_ERROR;
        }
    }
    if (fflush(ssd->image) != 0) {
        return SSD_COMPLETION_IO_ERROR;
    }
    return SSD_COMPLETION_SUCCESS;
}

static void ssd_execute_request(SSD_t *ssd, const SSDRequest_t *request) {
    enum SSDCompletion completion;
    switch (request->command) {
        case SSD_COMMAND_SELECT:
            completion = ssd_execute_select(ssd, request);
            break;
        case SSD_COMMAND_READ:
            completion = ssd_execute_read(ssd, request);
            break;
        case SSD_COMMAND_WRITE:
            completion = ssd_execute_write(ssd, request);
            break;
        default:
            completion = SSD_COMPLETION_INVALID_OPERATION;
            break;
    }
    ssd_write_status(ssd, request->status_address, completion);
}

#ifdef _WIN32
static DWORD WINAPI ssd_worker_entry(LPVOID argument)
#else
static void *ssd_worker_entry(void *argument)
#endif
{
    SSD_t *ssd = (SSD_t *)argument;
    for (;;) {
        struct SSDQueueNode *node = NULL;
        host_mutex_lock(&ssd->queue_lock);
        while (!ssd->stopping && ssd->queue_head == NULL) {
            host_cond_wait(&ssd->queue_condition, &ssd->queue_lock);
        }
        if (ssd->queue_head != NULL) {
            node = ssd->queue_head;
            ssd->queue_head = node->next;
            if (ssd->queue_head == NULL) {
                ssd->queue_tail = NULL;
            }
        }
        bool should_exit = (node == NULL && ssd->stopping);
        host_mutex_unlock(&ssd->queue_lock);

        if (should_exit) {
            break;
        }
        if (node == NULL) {
            continue;
        }
        ssd_execute_request(ssd, &node->request);
        host_mutex_lock(&ssd->queue_lock);
        SSDCompletionCallback callback = ssd->completion_callback;
        void *callback_context = ssd->completion_context;
        host_mutex_unlock(&ssd->queue_lock);
        if (callback != NULL) {
            callback(callback_context);
        }
        free(node);
    }
    return 0;
}

SSD_t *ssd_open(const char *image_path, const SSDGuestMemory_t *guest_memory, enum SSDError *error) {
    ssd_set_error(error, SSD_ERROR_NONE);
    if (image_path == NULL || guest_memory == NULL || guest_memory->read == NULL || guest_memory->write == NULL) {
        ssd_set_error(error, SSD_ERROR_INVALID_ARGUMENT);
        return NULL;
    }

    FILE *file = fopen(image_path, "r+b");
    if (file == NULL) {
        ssd_set_error(error, SSD_ERROR_OPEN_FILE);
        return NULL;
    }

    uint64_t file_size = 0;
    if (!ssd_file_size(file, &file_size) || file_size < SSD_BLOCK_SIZE) {
        fclose(file);
        ssd_set_error(error, SSD_ERROR_INVALID_METADATA);
        return NULL;
    }
    if (!ssd_file_seek(file, 0)) {
        fclose(file);
        ssd_set_error(error, SSD_ERROR_INVALID_METADATA);
        return NULL;
    }

    uint8_t metadata[SSD_BLOCK_SIZE];
    if (fread(metadata, 1, SSD_BLOCK_SIZE, file) != SSD_BLOCK_SIZE) {
        fclose(file);
        ssd_set_error(error, SSD_ERROR_INVALID_METADATA);
        return NULL;
    }

    uint64_t magic = read_le64(metadata + SSD_METADATA_OFFSET_MAGIC);
    uint32_t version = read_le32(metadata + SSD_METADATA_OFFSET_VERSION);
    uint32_t block_size = read_le32(metadata + SSD_METADATA_OFFSET_BLOCK_SIZE);
    uint64_t total_blocks = read_le64(metadata + SSD_METADATA_OFFSET_TOTAL_BLOCK_COUNT);
    uint64_t data_start_block = read_le64(metadata + SSD_METADATA_OFFSET_DATA_START_BLOCK);
    uint64_t data_block_count = read_le64(metadata + SSD_METADATA_OFFSET_DATA_BLOCK_COUNT);

    bool metadata_valid = magic == SSD_METADATA_MAGIC;
    metadata_valid = metadata_valid && version == SSD_FORMAT_VERSION;
    metadata_valid = metadata_valid && block_size == SSD_BLOCK_SIZE;
    metadata_valid = metadata_valid && data_start_block == SSD_DATA_START_BLOCK;
    metadata_valid = metadata_valid && data_block_count > 0;
    metadata_valid = metadata_valid && total_blocks == data_block_count + data_start_block;
    metadata_valid = metadata_valid && total_blocks <= (uint64_t)INT64_MAX / block_size;
    if (metadata_valid) {
        uint64_t expected_size = total_blocks * (uint64_t)block_size;
        metadata_valid = file_size == expected_size;
    }
    if (!metadata_valid) {
        fclose(file);
        ssd_set_error(error, SSD_ERROR_INVALID_METADATA);
        return NULL;
    }

    SSD_t *ssd = calloc(1, sizeof(SSD_t));
    if (ssd == NULL) {
        fclose(file);
        ssd_set_error(error, SSD_ERROR_OUT_OF_MEMORY);
        return NULL;
    }
    ssd->image = file;
    ssd->block_size = block_size;
    ssd->data_start_block = data_start_block;
    ssd->data_block_count = data_block_count;
    ssd->total_block_count = total_blocks;
    ssd->guest_memory = *guest_memory;

    if (!host_mutex_init(&ssd->queue_lock) || !host_cond_init(&ssd->queue_condition)) {
        host_mutex_destroy(&ssd->queue_lock);
        host_cond_destroy(&ssd->queue_condition);
        fclose(file);
        free(ssd);
        ssd_set_error(error, SSD_ERROR_THREAD);
        return NULL;
    }

    if (!host_thread_create(&ssd->worker_thread, ssd_worker_entry, ssd)) {
        host_cond_destroy(&ssd->queue_condition);
        host_mutex_destroy(&ssd->queue_lock);
        fclose(file);
        free(ssd);
        ssd_set_error(error, SSD_ERROR_THREAD);
        return NULL;
    }
    return ssd;
}

void ssd_close(SSD_t *ssd) {
    if (ssd == NULL) {
        return;
    }

    host_mutex_lock(&ssd->queue_lock);
    ssd->stopping = true;
    host_cond_broadcast(&ssd->queue_condition);
    host_mutex_unlock(&ssd->queue_lock);

    host_thread_join(&ssd->worker_thread);
    host_cond_destroy(&ssd->queue_condition);
    host_mutex_destroy(&ssd->queue_lock);
    if (ssd->image != NULL) {
        fclose(ssd->image);
    }
    free(ssd);
}

bool ssd_submit(SSD_t *ssd, const SSDRequest_t *request) {
    if (ssd == NULL || request == NULL) {
        return false;
    }
    struct SSDQueueNode *node = malloc(sizeof(struct SSDQueueNode));
    if (node == NULL) {
        return false;
    }
    node->request = *request;
    node->next = NULL;

    host_mutex_lock(&ssd->queue_lock);
    if (ssd->stopping) {
        host_mutex_unlock(&ssd->queue_lock);
        free(node);
        return false;
    }
    if (ssd->queue_tail == NULL) {
        ssd->queue_head = node;
    } else {
        ssd->queue_tail->next = node;
    }
    ssd->queue_tail = node;
    host_cond_signal(&ssd->queue_condition);
    host_mutex_unlock(&ssd->queue_lock);
    return true;
}

bool ssd_get_info(const SSD_t *ssd, SSDInfo_t *info) {
    if (ssd == NULL || info == NULL) {
        return false;
    }
    info->block_size = ssd->block_size;
    info->data_start_block = ssd->data_start_block;
    info->data_block_count = ssd->data_block_count;
    info->total_block_count = ssd->total_block_count;
    return true;
}

void ssd_set_completion_callback(SSD_t *ssd, SSDCompletionCallback callback, void *context) {
    if (ssd == NULL) {
        return;
    }
    host_mutex_lock(&ssd->queue_lock);
    ssd->completion_callback = callback;
    ssd->completion_context = context;
    host_mutex_unlock(&ssd->queue_lock);
}
