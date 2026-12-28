// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./ssd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../Image/host_platform.h"

#define TEST_MEMORY_SIZE (256U * 1024U)
#define TEST_BLOCK_COUNT 16ULL
#define TEST_STATUS_ADDRESS 0x1000ULL
#define TEST_BUFFER_A 0x2000ULL
#define TEST_BUFFER_B 0x6000ULL
#define TEST_INFO_ADDRESS 0xA000ULL

struct TestMemory {
    host_mutex_t lock;
    uint8_t *data;
    uint64_t size;
};

static int failures = 0;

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

static void write_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
    }
}

static bool test_memory_range_is_valid(const struct TestMemory *memory, uint64_t address, uint64_t length) {
    if (length > memory->size) {
        return false;
    }
    if (address > memory->size - length) {
        return false;
    }
    return true;
}

static bool test_memory_read_bytes(void *context, uint64_t address, void *destination, uint64_t length) {
    struct TestMemory *memory = (struct TestMemory *)context;
    if (!test_memory_range_is_valid(memory, address, length)) {
        return false;
    }
    host_mutex_lock(&memory->lock);
    memcpy(destination, memory->data + address, (size_t)length);
    host_mutex_unlock(&memory->lock);
    return true;
}

static bool test_memory_write_bytes(void *context, uint64_t address, const void *source, uint64_t length) {
    struct TestMemory *memory = (struct TestMemory *)context;
    if (!test_memory_range_is_valid(memory, address, length)) {
        return false;
    }
    host_mutex_lock(&memory->lock);
    memcpy(memory->data + address, source, (size_t)length);
    host_mutex_unlock(&memory->lock);
    return true;
}

static uint64_t test_memory_read_u64(struct TestMemory *memory, uint64_t address) {
    uint8_t buffer[8];
    if (!test_memory_read_bytes(memory, address, buffer, sizeof(buffer))) {
        return UINT64_MAX;
    }
    return read_le64(buffer);
}

static void test_memory_write_u64(struct TestMemory *memory, uint64_t address, uint64_t value) {
    uint8_t buffer[8];
    write_le64(buffer, value);
    test_memory_write_bytes(memory, address, buffer, sizeof(buffer));
}

static void test_memory_zero(struct TestMemory *memory, uint64_t address, uint64_t length) {
    host_mutex_lock(&memory->lock);
    memset(memory->data + address, 0, (size_t)length);
    host_mutex_unlock(&memory->lock);
}

static void test_memory_fill(struct TestMemory *memory, uint64_t address, uint64_t length) {
    host_mutex_lock(&memory->lock);
    for (uint64_t index = 0; index < length; index++) {
        memory->data[address + index] = (uint8_t)((index * 37U + 11U) & 0xFFU);
    }
    host_mutex_unlock(&memory->lock);
}

static bool test_memory_equal_ranges(struct TestMemory *memory, uint64_t left, uint64_t right, uint64_t length) {
    bool equal = true;
    host_mutex_lock(&memory->lock);
    if (memcmp(memory->data + left, memory->data + right, (size_t)length) != 0) {
        equal = false;
    }
    host_mutex_unlock(&memory->lock);
    return equal;
}

static void test_check(bool condition, const char *description) {
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        failures++;
    }
}

static bool test_submit_and_wait(
    SSD_t *ssd,
    struct TestMemory *memory,
    SSDRequest_t request,
    uint64_t expected_status,
    const char *description
) {
    test_memory_write_u64(memory, request.status_address, SSD_COMPLETION_PENDING);
    if (!ssd_submit(ssd, &request)) {
        fprintf(stderr, "[FAIL] %s: submit failed\n", description);
        failures++;
        return false;
    }
    for (int attempt = 0; attempt < 5000; attempt++) {
        uint64_t status = test_memory_read_u64(memory, request.status_address);
        if (status != SSD_COMPLETION_PENDING) {
            if (status != expected_status) {
                fprintf(stderr, "[FAIL] %s: expected status %llu, got %llu\n",
                        description,
                        (unsigned long long)expected_status,
                        (unsigned long long)status);
                failures++;
                return false;
            }
            printf("[PASS] %s\n", description);
            return true;
        }
        host_sleep_ms(1);
    }
    fprintf(stderr, "[FAIL] %s: timeout\n", description);
    failures++;
    return false;
}

int main(int argc, char **argv) {
    const char *image_path = (argc > 1) ? argv[1] : ".temp/ssd_test_image.bin";
    remove(image_path);

    enum SSDError error = SSD_ERROR_NONE;
    bool created = ssd_create_image(image_path, TEST_BLOCK_COUNT, &error);
    test_check(created && error == SSD_ERROR_NONE, "create image");
    if (!created) {
        return 1;
    }

    enum SSDError invalid_error = SSD_ERROR_NONE;
    test_check(
        !ssd_create_image(image_path, 0, &invalid_error) && invalid_error == SSD_ERROR_INVALID_ARGUMENT,
        "reject zero block count"
    );

    struct TestMemory memory;
    memset(&memory, 0, sizeof(memory));
    memory.data = calloc(1, TEST_MEMORY_SIZE);
    memory.size = TEST_MEMORY_SIZE;
    host_mutex_init(&memory.lock);

    SSD_t *ssd = NULL;
    if (memory.data == NULL) {
        test_check(false, "allocate test guest memory");
        goto cleanup;
    }

    SSDGuestMemory_t guest_memory;
    guest_memory.context = &memory;
    guest_memory.read = test_memory_read_bytes;
    guest_memory.write = test_memory_write_bytes;

    error = SSD_ERROR_NONE;
    ssd = ssd_open(image_path, &guest_memory, &error);
    test_check(ssd != NULL && error == SSD_ERROR_NONE, "open SSD");
    if (ssd == NULL) {
        goto cleanup;
    }

    SSDInfo_t info;
    test_check(
        ssd_get_info(ssd, &info)
            && info.block_size == SSD_BLOCK_SIZE
            && info.data_start_block == SSD_DATA_START_BLOCK
            && info.data_block_count == TEST_BLOCK_COUNT
            && info.total_block_count == TEST_BLOCK_COUNT + SSD_DATA_START_BLOCK,
        "device geometry"
    );

    SSDRequest_t select_request;
    select_request.command = SSD_COMMAND_SELECT;
    select_request.block_address = 0;
    select_request.block_count = 0;
    select_request.memory_address = TEST_INFO_ADDRESS;
    select_request.status_address = TEST_STATUS_ADDRESS;
    test_submit_and_wait(ssd, &memory, select_request, SSD_COMPLETION_SUCCESS, "select reports info");

    uint8_t info_packet[SSD_INFO_PACKET_SIZE];
    bool info_read_ok = test_memory_read_bytes(&memory, TEST_INFO_ADDRESS, info_packet, SSD_INFO_PACKET_SIZE);
    test_check(
        info_read_ok
            && read_le64(info_packet + SSD_INFO_OFFSET_MAGIC) == SSD_INFO_MAGIC
            && read_le32(info_packet + SSD_INFO_OFFSET_VERSION) == SSD_INFO_VERSION
            && read_le32(info_packet + SSD_INFO_OFFSET_BLOCK_SIZE) == SSD_BLOCK_SIZE
            && read_le64(info_packet + SSD_INFO_OFFSET_DATA_START_BLOCK) == SSD_DATA_START_BLOCK
            && read_le64(info_packet + SSD_INFO_OFFSET_DATA_BLOCK_COUNT) == TEST_BLOCK_COUNT
            && read_le64(info_packet + SSD_INFO_OFFSET_TOTAL_BLOCK_COUNT) == TEST_BLOCK_COUNT + SSD_DATA_START_BLOCK,
        "select info packet contents"
    );

    uint64_t region_length = 2ULL * SSD_BLOCK_SIZE;
    test_memory_fill(&memory, TEST_BUFFER_A, region_length);

    SSDRequest_t write_request;
    write_request.command = SSD_COMMAND_WRITE;
    write_request.block_address = 3;
    write_request.block_count = 2;
    write_request.memory_address = TEST_BUFFER_A;
    write_request.status_address = TEST_STATUS_ADDRESS;
    test_submit_and_wait(ssd, &memory, write_request, SSD_COMPLETION_SUCCESS, "write two-block region");

    test_memory_zero(&memory, TEST_BUFFER_B, region_length);
    SSDRequest_t read_request;
    read_request.command = SSD_COMMAND_READ;
    read_request.block_address = 3;
    read_request.block_count = 2;
    read_request.memory_address = TEST_BUFFER_B;
    read_request.status_address = TEST_STATUS_ADDRESS;
    test_submit_and_wait(ssd, &memory, read_request, SSD_COMPLETION_SUCCESS, "read two-block region");
    test_check(
        test_memory_equal_ranges(&memory, TEST_BUFFER_A, TEST_BUFFER_B, region_length),
        "read back matches written data"
    );

    SSDRequest_t out_of_range_read;
    out_of_range_read.command = SSD_COMMAND_READ;
    out_of_range_read.block_address = TEST_BLOCK_COUNT - 1;
    out_of_range_read.block_count = 2;
    out_of_range_read.memory_address = TEST_BUFFER_B;
    out_of_range_read.status_address = TEST_STATUS_ADDRESS;
    test_submit_and_wait(ssd, &memory, out_of_range_read, SSD_COMPLETION_INVALID_BLOCK, "reject out-of-range region");

    SSDRequest_t zero_block_read;
    zero_block_read.command = SSD_COMMAND_READ;
    zero_block_read.block_address = 0;
    zero_block_read.block_count = 0;
    zero_block_read.memory_address = TEST_BUFFER_B;
    zero_block_read.status_address = TEST_STATUS_ADDRESS;
    test_submit_and_wait(ssd, &memory, zero_block_read, SSD_COMPLETION_INVALID_BLOCK, "reject zero-length region");

    SSDRequest_t bad_memory_read;
    bad_memory_read.command = SSD_COMMAND_READ;
    bad_memory_read.block_address = 0;
    bad_memory_read.block_count = 1;
    bad_memory_read.memory_address = TEST_MEMORY_SIZE - 100ULL;
    bad_memory_read.status_address = TEST_STATUS_ADDRESS;
    test_submit_and_wait(ssd, &memory, bad_memory_read, SSD_COMPLETION_INVALID_MEMORY, "reject out-of-range guest memory");

    SSDRequest_t bad_operation;
    bad_operation.command = (enum SSDCommand)99;
    bad_operation.block_address = 0;
    bad_operation.block_count = 1;
    bad_operation.memory_address = TEST_BUFFER_B;
    bad_operation.status_address = TEST_STATUS_ADDRESS;
    test_submit_and_wait(ssd, &memory, bad_operation, SSD_COMPLETION_INVALID_OPERATION, "reject unknown command");

    ssd_close(ssd);
    ssd = NULL;

    error = SSD_ERROR_NONE;
    ssd = ssd_open(image_path, &guest_memory, &error);
    test_check(ssd != NULL && error == SSD_ERROR_NONE, "reopen SSD for persistence check");
    if (ssd != NULL) {
        test_memory_zero(&memory, TEST_BUFFER_B, region_length);
        SSDRequest_t reread_request;
        reread_request.command = SSD_COMMAND_READ;
        reread_request.block_address = 3;
        reread_request.block_count = 2;
        reread_request.memory_address = TEST_BUFFER_B;
        reread_request.status_address = TEST_STATUS_ADDRESS;
        test_submit_and_wait(ssd, &memory, reread_request, SSD_COMPLETION_SUCCESS, "read back after reopen");
        test_check(
            test_memory_equal_ranges(&memory, TEST_BUFFER_A, TEST_BUFFER_B, region_length),
            "data persisted across reopen"
        );
        ssd_close(ssd);
        ssd = NULL;
    }

    FILE *corrupt_file = fopen(image_path, "r+b");
    if (corrupt_file != NULL) {
        fputc(0, corrupt_file);
        fclose(corrupt_file);
        enum SSDError corrupt_error = SSD_ERROR_NONE;
        SSD_t *corrupt_ssd = ssd_open(image_path, &guest_memory, &corrupt_error);
        test_check(
            corrupt_ssd == NULL && corrupt_error == SSD_ERROR_INVALID_METADATA,
            "reject corrupted metadata"
        );
        if (corrupt_ssd != NULL) {
            ssd_close(corrupt_ssd);
        }
    } else {
        test_check(false, "open image for corruption test");
    }

cleanup:
    if (ssd != NULL) {
        ssd_close(ssd);
    }
    host_mutex_destroy(&memory.lock);
    free(memory.data);
    remove(image_path);
    if (failures != 0) {
        fprintf(stderr, "%d SSD test(s) failed\n", failures);
        return 1;
    }
    printf("All SSD tests passed\n");
    return 0;
}
