// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./cpu.h"
#include "../SSD/ssd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_STATUS_ADDRESS 0x3000ULL
#define TEST_SOURCE_ADDRESS 0x4000ULL
#define TEST_DESTINATION_ADDRESS 0x5000ULL
#define TEST_PROGRAM_ADDRESS 0x100ULL

static int failures = 0;

static void test_check(bool condition, const char *description) {
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        failures++;
    }
}

static void write_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
    }
}

static uint64_t read_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

static void must_write_word(CPU_t *cpu, uint64_t address, uint64_t word) {
    uint8_t bytes[8];
    write_le64(bytes, word);
    if (!cpu_memory_write(cpu, address, bytes, sizeof(bytes))) {
        fprintf(stderr, "[FAIL] cannot write word at %#llx\n", (unsigned long long)address);
        exit(1);
    }
}

static uint64_t read_word(CPU_t *cpu, uint64_t address) {
    uint8_t bytes[8];
    if (!cpu_memory_read(cpu, address, bytes, sizeof(bytes))) {
        return UINT64_MAX;
    }
    return read_le64(bytes);
}

static uint64_t base_inst(
    uint64_t op,
    uint64_t s1,
    uint64_t s2,
    uint64_t rd,
    uint64_t immlen,
    uint64_t tag,
    uint64_t immediate
) {
    return MK_INST(NORMAL, BASE, op, s1, s2, rd, immlen, MK_IMM(tag, immediate));
}

static bool guest_memory_read(void *context, uint64_t address, void *destination, uint64_t length) {
    return cpu_memory_read((CPU_t *)context, address, destination, length);
}

static bool guest_memory_write(void *context, uint64_t address, const void *source, uint64_t length) {
    return cpu_memory_write((CPU_t *)context, address, source, length);
}

struct DiskBridge {
    SSD_t *ssd;
};

struct CompletionCounter {
    volatile host_atomic_i32_t count;
};

static void test_completion_callback(void *context) {
    struct CompletionCounter *counter = (struct CompletionCounter *)context;
    host_atomic_inc_i32(&counter->count);
}

static bool bridge_submit_disk(
    void *context,
    enum DiskOp operation,
    uint64_t block_address,
    uint64_t block_count,
    uint64_t memory_address,
    uint64_t status_address
) {
    struct DiskBridge *bridge = (struct DiskBridge *)context;
    SSDRequest_t request;
    request.command = (enum SSDCommand)operation;
    request.block_address = block_address;
    request.block_count = block_count;
    request.memory_address = memory_address;
    request.status_address = status_address;
    return ssd_submit(bridge->ssd, &request);
}

static bool wait_for_completion(CPU_t *cpu, uint64_t status_address, uint64_t expected) {
    for (int attempt = 0; attempt < 5000; attempt++) {
        uint64_t status = read_word(cpu, status_address);
        if (status != SSD_COMPLETION_PENDING) {
            return status == expected;
        }
        host_sleep_ms(1);
    }
    return false;
}

int main(int argc, char **argv) {
    const char *image_path = (argc > 1) ? argv[1] : ".temp/cpu_ssd_test_image.bin";
    remove(image_path);

    CPU_t *cpu = calloc(1, sizeof(CPU_t));
    if (cpu == NULL) {
        fprintf(stderr, "cannot allocate CPU\n");
        return 1;
    }
    cpu_init(cpu, TEST_PROGRAM_ADDRESS);

    enum SSDError error = SSD_ERROR_NONE;
    bool image_created = ssd_create_image(image_path, 4, &error);
    test_check(image_created && error == SSD_ERROR_NONE, "create SSD image");
    if (!image_created) {
        cpu_destroy(cpu);
        free(cpu);
        return 1;
    }

    SSDGuestMemory_t guest_memory;
    guest_memory.context = cpu;
    guest_memory.read = guest_memory_read;
    guest_memory.write = guest_memory_write;

    SSD_t *ssd = ssd_open(image_path, &guest_memory, &error);
    test_check(ssd != NULL && error == SSD_ERROR_NONE, "open SSD with CPU guest memory");
    if (ssd == NULL) {
        cpu_destroy(cpu);
        free(cpu);
        remove(image_path);
        return 1;
    }

    uint8_t pattern[SSD_BLOCK_SIZE];
    for (unsigned int index = 0; index < SSD_BLOCK_SIZE; index++) {
        pattern[index] = (uint8_t)((index * 13U + 7U) & 0xFFU);
    }
    cpu_memory_write(cpu, TEST_SOURCE_ADDRESS, pattern, SSD_BLOCK_SIZE);
    uint8_t zeros[SSD_BLOCK_SIZE];
    memset(zeros, 0, sizeof(zeros));
    cpu_memory_write(cpu, TEST_DESTINATION_ADDRESS, zeros, SSD_BLOCK_SIZE);

    uint64_t initial_status = SSD_COMPLETION_PENDING;
    cpu_memory_write(cpu, TEST_STATUS_ADDRESS, &initial_status, 8);
    SSDRequest_t write_request;
    write_request.command = SSD_COMMAND_WRITE;
    write_request.block_address = 0;
    write_request.block_count = 1;
    write_request.memory_address = TEST_SOURCE_ADDRESS;
    write_request.status_address = TEST_STATUS_ADDRESS;
    test_check(
        ssd_submit(ssd, &write_request) && wait_for_completion(cpu, TEST_STATUS_ADDRESS, SSD_COMPLETION_SUCCESS),
        "seed SSD block through guest memory interface"
    );

    struct DiskBridge bridge;
    bridge.ssd = ssd;
    cpu_attach_disk(cpu, bridge_submit_disk, &bridge);
    struct CompletionCounter completion_counter;
    completion_counter.count = 0;
    ssd_set_completion_callback(ssd, test_completion_callback, &completion_counter);

    reset_cpu(cpu, TEST_PROGRAM_ADDRESS);
    must_write_word(cpu, 0x100, base_inst(STRAI, 0, 0, NR3, 0, 0, 0));
    must_write_word(cpu, 0x108, MK_TRAP(TRAP, DISK, NR1, READ_D, NR2, NR3));
    must_write_word(cpu, 0x110, base_inst(LOAD, NR3, 0, NR4, 0, 0, 0));
    must_write_word(cpu, 0x118, base_inst(JZ, NR4, 0, 0, 3, IMM_TAG_JUMP_BACKWARD, 0x10));
    must_write_word(cpu, 0x120, base_inst(HALT, 0, 0, 0, 0, 0, 0));

    cpu->reg_s[NR1] = 0;
    cpu->reg_s[NR2] = TEST_DESTINATION_ADDRESS;
    cpu->reg_s[NR3] = TEST_STATUS_ADDRESS;

    bool halted = false;
    for (int step = 0; step < 1000000; step++) {
        step_cpu(cpu);
        if (cpu->is_halt) {
            halted = true;
            break;
        }
    }
    test_check(halted, "CPU software polling loop halts after disk completion");

    uint64_t final_status = read_word(cpu, TEST_STATUS_ADDRESS);
    test_check(final_status == SSD_COMPLETION_SUCCESS, "disk trap composed READ succeeds");

    uint8_t readback[SSD_BLOCK_SIZE];
    bool read_ok = cpu_memory_read(cpu, TEST_DESTINATION_ADDRESS, readback, SSD_BLOCK_SIZE);
    test_check(read_ok && memcmp(pattern, readback, SSD_BLOCK_SIZE) == 0, "SSD data copied into CPU memory matches");
    test_check(
        host_atomic_load_i32(&completion_counter.count) >= 1,
        "SSD completion callback runs after task completes"
    );

    ssd_set_completion_callback(ssd, NULL, NULL);
    ssd_close(ssd);
    cpu_destroy(cpu);
    free(cpu);
    remove(image_path);

    if (failures != 0) {
        fprintf(stderr, "%d CPU+SSD test(s) failed\n", failures);
        return 1;
    }
    printf("All CPU+SSD tests passed\n");
    return 0;
}
