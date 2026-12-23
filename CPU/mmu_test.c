#include "./cpu.h"
#include "./mmu.h"
#include "./mmu_io.h"
#include "../Devices/mmio.h"
#include "../Devices/terminal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

static void test_check(bool condition, const char *description) {
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        failures++;
    }
}

struct TestSink {
    char text[256];
    size_t length;
};

static void test_sink_write(void *context, const uint8_t *bytes, size_t length) {
    struct TestSink *sink = (struct TestSink *)context;
    for (size_t index = 0; index < length && sink->length + 1 < sizeof(sink->text); index++) {
        sink->text[sink->length++] = (char)bytes[index];
    }
    sink->text[sink->length] = '\0';
}

static void write_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
    }
}

static bool write_cpu_word(CPU_t *cpu, uint64_t address, uint64_t word) {
    uint8_t bytes[8];
    write_le64(bytes, word);
    return cpu_memory_write(cpu, address, bytes, sizeof(bytes));
}

int main(void) {
    MMU_t mmu;
    test_check(mmu_init(&mmu, 0x4000), "dynamic MMU allocation");
    test_check(
        mmu.size == 0x4000 && mmu.page_count == 0 && mmu.pages == NULL,
        "MMU size matches configured allocation and starts with sparse pages"
    );
    test_check(!mmu_add_region(&mmu, 0x3FF0, 0x20, MMU_PERM_READ), "MMU rejects region beyond allocation");
    test_check(mmu_add_region(&mmu, 0x100, 0x100, MMU_PERM_READ | MMU_PERM_EXECUTE), "add RX region");
    test_check(mmu_add_region(&mmu, 0x300, 0x100, MMU_PERM_READ | MMU_PERM_WRITE), "add RW region");
    test_check(mmu_add_region(&mmu, 0x500, 0x100, MMU_PERM_READ), "add R region");
    test_check(
        mmu_check_access(&mmu, 0x100, 0x100, MMU_PERM_READ | MMU_PERM_EXECUTE)
            && !mmu_check_access(&mmu, 0x100, 8, MMU_PERM_WRITE),
        "RX region permission checks"
    );
    test_check(
        mmu_check_access(&mmu, 0x300, 0x100, MMU_PERM_READ | MMU_PERM_WRITE)
            && !mmu_check_access(&mmu, 0x300, 8, MMU_PERM_EXECUTE),
        "RW region permission checks"
    );
    test_check(
        mmu_check_access(&mmu, 0x500, 0x100, MMU_PERM_READ)
            && !mmu_check_access(&mmu, 0x500, 8, MMU_PERM_WRITE),
        "R region permission checks"
    );
    mmu_clear_regions(&mmu);
    test_check(mmu.region_count == 0, "MMU clear regions");
    mmu_destroy(&mmu);

    MMU_t sparse_mmu;
    test_check(mmu_init(&sparse_mmu, UINT64_MAX), "MMU accepts full 64-bit address space");
    uint8_t high_pattern[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    uint8_t high_readback[8] = { 0 };
    bool high_wrote = mmu_write_bytes(&sparse_mmu, 0x0000FFFFFFFFF000ULL, high_pattern, sizeof(high_pattern));
    mmu_read_bytes(&sparse_mmu, 0x0000FFFFFFFFF000ULL, high_readback, sizeof(high_readback));
    test_check(
        high_wrote
            && memcmp(high_pattern, high_readback, sizeof(high_pattern)) == 0
            && sparse_mmu.page_count == 1,
        "sparse MMU reads and writes a page near the 64-bit top"
    );
    uint8_t cross_pattern[16];
    for (unsigned int index = 0; index < sizeof(cross_pattern); index++) {
        cross_pattern[index] = (uint8_t)(0x80U + index);
    }
    uint8_t cross_readback[16] = { 0 };
    bool cross_wrote = mmu_write_bytes(&sparse_mmu, 0x0FF8ULL, cross_pattern, sizeof(cross_pattern));
    mmu_read_bytes(&sparse_mmu, 0x0FF8ULL, cross_readback, sizeof(cross_readback));
    test_check(
        cross_wrote
            && memcmp(cross_pattern, cross_readback, sizeof(cross_pattern)) == 0
            && sparse_mmu.page_count == 3,
        "sparse MMU handles accesses crossing page boundaries"
    );
    test_check(
        mmu_add_region(&sparse_mmu, 0, UINT64_MAX, MMU_PERM_READ | MMU_PERM_WRITE)
            && mmu_check_access(&sparse_mmu, 0x0000FFFFFFFFF000ULL, 8, MMU_PERM_READ)
            && !mmu_check_access(&sparse_mmu, 0x0000FFFFFFFFF000ULL, 8, MMU_PERM_EXECUTE),
        "MMU registers and checks a region covering the full 64-bit address space"
    );
    mmu_destroy(&sparse_mmu);

    MMU_t io_mmu;
    mmu_init(&io_mmu, 0x4000);
    MMUIODevice_t mmu_io_device;
    test_check(mmu_io_device_init(&mmu_io_device, &io_mmu), "init MMU IO device");
    MMIOBus_t mmio_bus;
    mmio_bus_init(&mmio_bus);
    MMIODevice_t mmu_mmio = mmu_io_device_mmio(&mmu_io_device);
    test_check(mmio_bus_register(&mmio_bus, &mmu_mmio), "register MMU IO device");
    test_check(
        mmio_bus_write64(&mmio_bus, MMIO_MMU_BASE + MMU_IO_REGISTER_START, 0x200) == MMIO_RESULT_OK
            && mmio_bus_write64(&mmio_bus, MMIO_MMU_BASE + MMU_IO_REGISTER_LENGTH, 0x40) == MMIO_RESULT_OK
            && mmio_bus_write64(&mmio_bus, MMIO_MMU_BASE + MMU_IO_REGISTER_PERMISSIONS, MMU_PERM_READ) == MMIO_RESULT_OK
            && mmio_bus_write64(&mmio_bus, MMIO_MMU_BASE + MMU_IO_REGISTER_COMMAND, MMU_IO_COMMAND_ADD_REGION) == MMIO_RESULT_OK,
        "MMU IO add region command writes"
    );
    uint64_t status = 1;
    uint64_t region_count = 0;
    test_check(
        mmio_bus_read64(&mmio_bus, MMIO_MMU_BASE + MMU_IO_REGISTER_STATUS, &status) == MMIO_RESULT_OK
            && status == MMU_IO_STATUS_OK
            && mmio_bus_read64(&mmio_bus, MMIO_MMU_BASE + MMU_IO_REGISTER_REGION_COUNT, &region_count) == MMIO_RESULT_OK
            && region_count == 1,
        "MMU IO adds region through MMIO"
    );
    mmio_bus_write64(&mmio_bus, MMIO_MMU_BASE + MMU_IO_REGISTER_START, 0x3FF0);
    mmio_bus_write64(&mmio_bus, MMIO_MMU_BASE + MMU_IO_REGISTER_LENGTH, 0x40);
    mmio_bus_write64(&mmio_bus, MMIO_MMU_BASE + MMU_IO_REGISTER_PERMISSIONS, MMU_PERM_READ);
    mmio_bus_write64(&mmio_bus, MMIO_MMU_BASE + MMU_IO_REGISTER_COMMAND, MMU_IO_COMMAND_ADD_REGION);
    mmio_bus_read64(&mmio_bus, MMIO_MMU_BASE + MMU_IO_REGISTER_STATUS, &status);
    test_check(status == MMU_IO_STATUS_INVALID, "MMU IO reports invalid region");
    mmio_bus_write64(&mmio_bus, MMIO_MMU_BASE + MMU_IO_REGISTER_COMMAND, MMU_IO_COMMAND_CLEAR_REGIONS);
    mmio_bus_read64(&mmio_bus, MMIO_MMU_BASE + MMU_IO_REGISTER_REGION_COUNT, &region_count);
    test_check(region_count == 0, "MMU IO clears regions");
    mmu_destroy(&io_mmu);

    MMU_t user_mmu;
    test_check(mmu_init(&user_mmu, 0x4000), "init MMU for user permission tests");
    test_check(!mmu_check_access_mode(&user_mmu, 0x100, 8, MMU_PERM_READ, true), "user denied when no regions exist");
    test_check(mmu_add_region(&user_mmu, 0x100, 0x80, MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_USER), "add user RW region");
    test_check(mmu_add_region(&user_mmu, 0x200, 0x80, MMU_PERM_READ | MMU_PERM_EXECUTE | MMU_PERM_USER), "add user RX region");
    test_check(mmu_add_region(&user_mmu, 0x300, 0x80, MMU_PERM_READ | MMU_PERM_WRITE), "add supervisor-only RW region");
    test_check(mmu_add_region(&user_mmu, 0x400, 0x100, MMU_PERM_READ | MMU_PERM_USER), "add user R region");
    test_check(mmu_add_region(&user_mmu, 0x480, 0x80, MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_USER), "add overlapping user RW region");
    test_check(
        mmu_check_access_mode(&user_mmu, 0x100, 8, MMU_PERM_READ | MMU_PERM_WRITE, true)
            && !mmu_check_access_mode(&user_mmu, 0x100, 8, MMU_PERM_EXECUTE, true),
        "user RW region permission checks"
    );
    test_check(
        mmu_check_access_mode(&user_mmu, 0x200, 8, MMU_PERM_READ | MMU_PERM_EXECUTE, true)
            && !mmu_check_access_mode(&user_mmu, 0x200, 8, MMU_PERM_WRITE, true),
        "user RX region permission checks"
    );
    test_check(!mmu_check_access_mode(&user_mmu, 0x180, 8, MMU_PERM_READ, true), "user denied in uncovered gap");
    test_check(
        !mmu_check_access_mode(&user_mmu, 0x300, 8, MMU_PERM_READ, true)
            && mmu_check_access(&user_mmu, 0x300, 8, MMU_PERM_READ),
        "supervisor-only region denies user but allows supervisor"
    );
    test_check(
        mmu_check_access_mode(&user_mmu, 0x480, 8, MMU_PERM_READ, true)
            && !mmu_check_access_mode(&user_mmu, 0x480, 8, MMU_PERM_READ | MMU_PERM_WRITE, true),
        "user overlapping regions intersect permissions"
    );
    test_check(!mmu_check_access_mode(&user_mmu, 0x178, 0x10, MMU_PERM_READ, true), "user access across gap denied");
    mmu_destroy(&user_mmu);

    CPU_t *cpu = calloc(1, sizeof(CPU_t));
    if (cpu == NULL) {
        return 1;
    }
    test_check(cpu_init_with_memory(cpu, 0x4000, 0x100), "CPU initializes with configured memory size");
    mmu_add_region(&cpu->mmu, 0x100, 0x100, MMU_PERM_READ | MMU_PERM_EXECUTE);
    mmu_add_region(&cpu->mmu, 0x300, 0x100, MMU_PERM_READ | MMU_PERM_WRITE);
    mmu_add_region(&cpu->mmu, 0x500, 0x100, MMU_PERM_READ);

    struct TestSink sink;
    memset(&sink, 0, sizeof(sink));
    Terminal_t terminal;
    terminal.context = &sink;
    terminal.write = test_sink_write;
    terminal.get_size = NULL;
    cpu_attach_terminal(cpu, &terminal);

    bool wrote = write_cpu_word(cpu, 0x100, MK_INST(NORMAL, BASE, STR, NR1, 0, NR2, 0, 0));
    wrote = wrote && write_cpu_word(cpu, 0x108, MK_INST(NORMAL, BASE, HALT, 0, 0, 0, 0, 0));
    wrote = wrote && write_cpu_word(cpu, 0x110, MK_INST(NORMAL, BASE, LOAD, NR2, 0, NR1, 0, 0));
    test_check(wrote, "place permission test instructions");
    reset_cpu(cpu, 0x100);
    cpu->reg_s[NR1] = 0x1234;
    cpu->reg_s[NR2] = 0x100;
    step_cpu(cpu);
    test_check(
        cpu->is_fault && cpu->is_halt
            && cpu->fault == CPU_FAULT_TRAP_VECTOR
            && cpu->fault_address == 0x10
            && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS
            && cpu->csr_epc == 0x100
            && cpu->csr_fault_addr == 0x100,
        "CPU faults on write to RX code region"
    );
    test_check(strstr(sink.text, "double fault") != NULL, "CPU fatal diagnostic uses terminal abstraction");

    memset(&sink, 0, sizeof(sink));
    reset_cpu(cpu, 0x300);
    step_cpu(cpu);
    test_check(
        cpu->is_fault && cpu->fault == CPU_FAULT_TRAP_VECTOR
            && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS
            && cpu->csr_epc == 0x300
            && cpu->csr_fault_addr == 0x300,
        "CPU faults on execute from RW data region"
    );

    reset_cpu(cpu, 0x100);
    cpu->reg_s[NR2] = 0x500;
    cpu->reg_s[NR1] = 0;
    write_cpu_word(cpu, 0x100, MK_INST(NORMAL, BASE, LOAD, NR2, 0, NR1, 0, 0));
    write_cpu_word(cpu, 0x108, MK_INST(NORMAL, BASE, HALT, 0, 0, 0, 0, 0));
    step_cpu(cpu);
    test_check(!cpu->is_fault && cpu->reg_s[NR1] == 0, "CPU allows read from R region");
    step_cpu(cpu);
    test_check(cpu->is_halt && !cpu->is_fault, "CPU halts normally");

    reset_cpu(cpu, 0x4000);
    step_cpu(cpu);
    test_check(
        cpu->is_fault && cpu->fault == CPU_FAULT_TRAP_VECTOR
            && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS
            && cpu->csr_epc == 0x4000
            && cpu->csr_fault_addr == 0x4000,
        "CPU faults on out-of-bounds instruction fetch"
    );

    MMUIODevice_t cpu_mmu_io;
    mmu_io_device_init(&cpu_mmu_io, &cpu->mmu);
    MMIOBus_t cpu_bus;
    mmio_bus_init(&cpu_bus);
    MMIODevice_t cpu_mmu_mmio = mmu_io_device_mmio(&cpu_mmu_io);
    mmio_bus_register(&cpu_bus, &cpu_mmu_mmio);
    cpu_attach_mmio(cpu, &cpu_bus);
    reset_cpu(cpu, 0x100);
    cpu->reg_s[NR1] = 1;
    cpu->reg_s[NR2] = MMIO_MMU_BASE + 0x100;
    write_cpu_word(cpu, 0x100, MK_INST(NORMAL, BASE, STR, NR1, 0, NR2, 0, 0));
    step_cpu(cpu);
    test_check(
        cpu->is_fault && cpu->fault == CPU_FAULT_TRAP_VECTOR
            && cpu->csr_cause == CPU_VECTOR_MMIO
            && cpu->csr_fault_addr == MMIO_MMU_BASE + 0x100
            && cpu->fault_address == 0x18,
        "CPU faults on MMIO device error"
    );

    cpu_destroy(cpu);
    free(cpu);
    if (failures != 0) {
        fprintf(stderr, "%d MMU test(s) failed\n", failures);
        return 1;
    }
    printf("All MMU tests passed\n");
    return 0;
}
