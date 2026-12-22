#include "../../Assembler/assembler.h"
#include "../../CPU/boot.h"
#include "../../CPU/cpu.h"
#include "../../CPU/inst.h"
#include "../../CPU/mmu_io.h"
#include "../../Devices/clock.h"
#include "../../Devices/mmio.h"
#include "../../Devices/terminal.h"
#include "../../Image/image_format.h"
#include "../../SSD/ssd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_BOOTLOADER_SOURCE "Firmware/BootLoader/bootloader.asm"
#define TEST_BOOTLOADER_IMAGE ".temp/bootloader_test_image.img"
#define TEST_CONFIG_PATH ".temp/bootloader_test_config.bin"
#define TEST_SSD_IMAGE ".temp/bootloader_test_ssd.bin"
#define TEST_STAGE_SOURCE ".temp/bootloader_stage.asm"
#define TEST_STAGE_IMAGE ".temp/bootloader_stage.img"
#define TEST_MEMORY_SIZE 0x10000ULL
#define TEST_RESET_VECTOR 0x200ULL
#define TEST_STAGE_BUFFER 0x4000ULL
#define TEST_BOOT_STATUS 0x5000ULL
#define TEST_SEED_BUFFER 0x6000ULL
#define TEST_SEED_STATUS 0x7000ULL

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

static bool write_text_file(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return false;
    }
    size_t length = strlen(text);
    bool ok = fwrite(text, 1, length, file) == length;
    if (fclose(file) != 0) {
        ok = false;
    }
    return ok;
}

static uint8_t *read_whole_file(const char *path, size_t *size) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    long length = ftell(file);
    if (length < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    uint8_t *buffer = malloc((size_t)length);
    if (buffer == NULL) {
        fclose(file);
        return NULL;
    }
    size_t received = fread(buffer, 1, (size_t)length, file);
    fclose(file);
    if (received != (size_t)length) {
        free(buffer);
        return NULL;
    }
    *size = (size_t)length;
    return buffer;
}

static bool write_config_file(const char *path, uint64_t memory_size, uint64_t reset_vector, uint64_t load_address, const char *bootloader_path) {
    uint8_t bytes[BOOT_CONFIG_SIZE];
    memset(bytes, 0, sizeof(bytes));
    write_le64(bytes + BOOT_CONFIG_OFFSET_MEMORY_SIZE, memory_size);
    write_le64(bytes + BOOT_CONFIG_OFFSET_RESET_VECTOR, reset_vector);
    write_le64(bytes + BOOT_CONFIG_OFFSET_BOOTLOADER_LOAD_ADDRESS, load_address);
    size_t path_length = strlen(bootloader_path);
    if (path_length >= BOOTLOADER_PATH_CAPACITY) {
        return false;
    }
    memcpy(bytes + BOOT_CONFIG_OFFSET_BOOTLOADER_PATH, bootloader_path, path_length);
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return false;
    }
    bool ok = fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes);
    if (fclose(file) != 0) {
        ok = false;
    }
    return ok;
}

struct TestSink {
    uint8_t bytes[256];
    size_t length;
};

static void test_sink_write(void *context, const uint8_t *bytes, size_t length) {
    struct TestSink *sink = (struct TestSink *)context;
    for (size_t index = 0; index < length && sink->length < sizeof(sink->bytes); index++) {
        sink->bytes[sink->length++] = bytes[index];
    }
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

static uint64_t read_cpu_word(CPU_t *cpu, uint64_t address) {
    uint8_t bytes[8];
    if (!cpu_memory_read(cpu, address, bytes, sizeof(bytes))) {
        return UINT64_MAX;
    }
    return read_le64(bytes);
}

static bool wait_status(CPU_t *cpu, uint64_t address, uint64_t expected) {
    for (int attempt = 0; attempt < 5000; attempt++) {
        uint64_t status = read_cpu_word(cpu, address);
        if (status != SSD_COMPLETION_PENDING) {
            return status == expected;
        }
        Sleep(1);
    }
    return false;
}

int main(void) {
    remove(TEST_BOOTLOADER_IMAGE);
    remove(TEST_CONFIG_PATH);
    remove(TEST_SSD_IMAGE);
    remove(TEST_STAGE_SOURCE);
    remove(TEST_STAGE_IMAGE);

    char error[512];
    bool assembled = assembler_assemble_file(TEST_BOOTLOADER_SOURCE, TEST_BOOTLOADER_IMAGE, "start", error, sizeof(error));
    test_check(assembled, "assemble BootLoader source");
    if (!assembled) {
        fprintf(stderr, "assembler error: %s\n", error);
        return 1;
    }

    const char *stage_source =
        "@[set_locate(target=0x8000)]\n"
        "@[code(user=true)]\n"
        "stage_start:\n"
        "    SADD 0x10000000, MR NR1\n"
        "    STRAI 3, 78 NR1\n"
        "    HALT\n"
        "@[set_locate(target=0x9000)]\n"
        "@[data(init=true, permission=\"urw\")]\n"
        "stage_data: @[byte(4)] 0xAABBCCDD\n"
        "@[set_locate(target=0xA000)]\n"
        "@[data(init=false, permission=\"urw\")]\n"
        "stage_bss: @[byte(1)] 0, 0, 0, 0\n";
    test_check(write_text_file(TEST_STAGE_SOURCE, stage_source), "write next-stage source");
    error[0] = '\0';
    bool stage_assembled = assembler_assemble_file(TEST_STAGE_SOURCE, TEST_STAGE_IMAGE, "stage_start", error, sizeof(error));
    test_check(stage_assembled, "assemble next-stage image");
    if (!stage_assembled) {
        fprintf(stderr, "assembler error: %s\n", error);
        return 1;
    }
    test_check(
        write_config_file(TEST_CONFIG_PATH, TEST_MEMORY_SIZE, TEST_RESET_VECTOR, TEST_RESET_VECTOR, TEST_BOOTLOADER_IMAGE),
        "write BootLoader config"
    );

    BooterLoader_t loader;
    memset(&loader, 0, sizeof(loader));
    test_check(booter_init(&loader, TEST_CONFIG_PATH), "booter loads config");
    CPU_t *cpu = booter_boot(&loader);
    test_check(cpu != NULL, "booter loads compiled BootLoader image");
    if (cpu == NULL) {
        return 1;
    }

    enum SSDError ssd_error = SSD_ERROR_NONE;
    bool created = ssd_create_image(TEST_SSD_IMAGE, 4, &ssd_error);
    test_check(created && ssd_error == SSD_ERROR_NONE, "create SSD image for BootLoader test");
    SSDGuestMemory_t guest_memory;
    guest_memory.context = cpu;
    guest_memory.read = guest_memory_read;
    guest_memory.write = guest_memory_write;
    SSD_t *ssd = ssd_open(TEST_SSD_IMAGE, &guest_memory, &ssd_error);
    test_check(ssd != NULL && ssd_error == SSD_ERROR_NONE, "open SSD with CPU memory");
    if (!created || ssd == NULL) {
        remove(TEST_CONFIG_PATH);
        remove(TEST_BOOTLOADER_IMAGE);
        return 1;
    }

    size_t stage_image_size = 0;
    uint8_t *stage_image = read_whole_file(TEST_STAGE_IMAGE, &stage_image_size);
    test_check(stage_image != NULL && stage_image_size > 0 && stage_image_size <= SSD_BLOCK_SIZE, "read next-stage image container");
    if (stage_image == NULL) {
        return 1;
    }
    uint8_t *stage_block = calloc(1, SSD_BLOCK_SIZE);
    if (stage_block == NULL) {
        free(stage_image);
        return 1;
    }
    memcpy(stage_block, stage_image, stage_image_size);
    free(stage_image);

    test_check(cpu_memory_write(cpu, TEST_SEED_BUFFER, stage_block, SSD_BLOCK_SIZE), "place next-stage image in guest memory");
    uint8_t zeros[8] = { 0 };
    cpu_memory_write(cpu, TEST_SEED_STATUS, zeros, sizeof(zeros));
    SSDRequest_t seed_request;
    seed_request.command = SSD_COMMAND_WRITE;
    seed_request.block_address = 0;
    seed_request.block_count = 1;
    seed_request.memory_address = TEST_SEED_BUFFER;
    seed_request.status_address = TEST_SEED_STATUS;
    test_check(
        ssd_submit(ssd, &seed_request) && wait_status(cpu, TEST_SEED_STATUS, SSD_COMPLETION_SUCCESS),
        "seed SSD block 0 with next-stage program"
    );
    free(stage_block);

    struct DiskBridge bridge;
    bridge.ssd = ssd;
    cpu_attach_disk(cpu, bridge_submit_disk, &bridge);

    struct TestSink sink;
    memset(&sink, 0, sizeof(sink));
    Terminal_t terminal;
    terminal.context = &sink;
    terminal.write = test_sink_write;
    cpu_attach_terminal(cpu, &terminal);

    TerminalDevice_t terminal_device;
    ClockDevice_t clock_device;
    MMUIODevice_t mmu_io_device;
    MMIOBus_t bus;
    mmio_bus_init(&bus);
    terminal_device_init(&terminal_device, &terminal);
    clock_device_init(&clock_device);
    mmu_io_device_init(&mmu_io_device, &cpu->mmu);
    MMIODevice_t terminal_mmio = terminal_device_mmio(&terminal_device);
    MMIODevice_t clock_mmio = clock_device_mmio(&clock_device);
    MMIODevice_t mmu_mmio = mmu_io_device_mmio(&mmu_io_device);
    test_check(
        mmio_bus_register(&bus, &terminal_mmio)
            && mmio_bus_register(&bus, &clock_mmio)
            && mmio_bus_register(&bus, &mmu_mmio),
        "register terminal, clock and MMU MMIO"
    );
    cpu_attach_mmio(cpu, &bus);

    bool halted = false;
    for (int step = 0; step < 5000000; step++) {
        step_cpu(cpu);
        if (cpu->is_halt) {
            halted = true;
            break;
        }
    }
    test_check(halted, "BootLoader and next-stage program halt");

    const char *expected_output = "BOOT\nN";
    test_check(
        sink.length == strlen(expected_output) && memcmp(sink.bytes, expected_output, sink.length) == 0,
        "BootLoader banner and stage program output through terminal MMIO"
    );
    uint64_t clock_frequency = 0;
    uint64_t clock_control = 0;
    test_check(
        mmio_bus_read64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_FREQUENCY, &clock_frequency) == MMIO_RESULT_OK
            && clock_frequency == 1000000ULL
            && mmio_bus_read64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_CONTROL, &clock_control) == MMIO_RESULT_OK
            && (clock_control & CLOCK_CONTROL_ENABLE) != 0,
        "BootLoader initialized clock MMIO"
    );
    test_check(
        read_cpu_word(cpu, 0x9000) == 0xAABBCCDDULL,
        "BootLoader loaded and copied next-stage data segment"
    );
    test_check(
        read_cpu_word(cpu, 0xA000) == 0ULL,
        "BootLoader left BSS segment zero initialized"
    );
    test_check(
        mmu_check_access(&cpu->mmu, 0x8000, 24, MMU_PERM_READ | MMU_PERM_EXECUTE)
            && !mmu_check_access(&cpu->mmu, 0x8000, 8, MMU_PERM_WRITE),
        "BootLoader registered next-stage code RX permissions"
    );
    test_check(
        mmu_check_access(&cpu->mmu, 0x9000, 4, MMU_PERM_READ | MMU_PERM_WRITE)
            && !mmu_check_access(&cpu->mmu, 0x9000, 8, MMU_PERM_EXECUTE),
        "BootLoader registered next-stage data RW permissions"
    );
    test_check(
        mmu_check_access(&cpu->mmu, 0xA000, 4, MMU_PERM_READ | MMU_PERM_WRITE)
            && !mmu_check_access(&cpu->mmu, 0xA000, 8, MMU_PERM_EXECUTE),
        "BootLoader registered next-stage BSS RW permissions"
    );
    test_check(
        mmu_check_access_mode(&cpu->mmu, 0x8000, 24, MMU_PERM_READ | MMU_PERM_EXECUTE, true)
            && mmu_check_access_mode(&cpu->mmu, 0x9000, 4, MMU_PERM_READ | MMU_PERM_WRITE, true)
            && mmu_check_access_mode(&cpu->mmu, 0xA000, 4, MMU_PERM_READ | MMU_PERM_WRITE, true)
            && !mmu_check_access_mode(&cpu->mmu, 0x200, 8, MMU_PERM_READ | MMU_PERM_EXECUTE, true),
        "BootLoader mapped image USER flags into MMU user permissions"
    );

    ssd_close(ssd);
    cpu_destroy(cpu);
    free(cpu);
    clock_device_destroy(&clock_device);
    remove(TEST_BOOTLOADER_IMAGE);
    remove(TEST_CONFIG_PATH);
    remove(TEST_SSD_IMAGE);
    remove(TEST_STAGE_SOURCE);
    remove(TEST_STAGE_IMAGE);

    if (failures != 0) {
        fprintf(stderr, "%d BootLoader test(s) failed\n", failures);
        return 1;
    }
    printf("All BootLoader tests passed\n");
    return 0;
}
