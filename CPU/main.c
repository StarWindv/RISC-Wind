#include "./boot.h"
#include "./cpu.h"
#include "./mmu_io.h"
#include "../Devices/clock.h"
#include "../Devices/interrupt_controller.h"
#include "../Devices/mmio.h"
#include "../Devices/terminal.h"
#include "../SSD/ssd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct DiskBridge {
    SSD_t *ssd;
};

static void disk_completion_irq(void *context) {
    intc_raise((InterruptController_t *)context, INTC_LINE_DISK);
}

static bool guest_memory_read(void *context, uint64_t address, void *destination, uint64_t length) {
    return cpu_memory_read((CPU_t *)context, address, destination, length);
}

static bool guest_memory_write(void *context, uint64_t address, const void *source, uint64_t length) {
    return cpu_memory_write((CPU_t *)context, address, source, length);
}

static bool disk_bridge_submit(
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

static void print_usage(const char *program) {
    fprintf(stderr, "usage: %s <config.bin> [--disk <ssd.img>] [--max-steps <n>]\n", program);
}

int main(int argc, char **argv) {
    const char *config_path = NULL;
    const char *disk_path = NULL;
    uint64_t max_steps = 0;
    for (int index = 1; index < argc; index++) {
        if (strcmp(argv[index], "--disk") == 0 && index + 1 < argc) {
            disk_path = argv[++index];
        } else if (strcmp(argv[index], "--max-steps") == 0 && index + 1 < argc) {
            char *end = NULL;
            max_steps = strtoull(argv[++index], &end, 10);
            if (end == NULL || *end != '\0') {
                print_usage(argv[0]);
                return 1;
            }
        } else if (argv[index][0] != '-' && config_path == NULL) {
            config_path = argv[index];
        } else {
            print_usage(argv[0]);
            return 1;
        }
    }
    if (config_path == NULL) {
        print_usage(argv[0]);
        return 1;
    }

    BooterLoader_t loader;
    memset(&loader, 0, sizeof(loader));
    if (!booter_init(&loader, config_path)) {
        fprintf(stderr, "emulator: failed to load config\n");
        return 1;
    }
    CPU_t *cpu = booter_boot(&loader);
    if (cpu == NULL) {
        fprintf(stderr, "emulator: failed to boot BootLoader image\n");
        return 1;
    }

    Terminal_t terminal = terminal_host_stdout();
    TerminalDevice_t terminal_device;
    ClockDevice_t clock_device;
    MMUIODevice_t mmu_io_device;
    InterruptController_t interrupt_controller;
    MMIOBus_t bus;
    mmio_bus_init(&bus);
    terminal_device_init(&terminal_device, &terminal);
    if (!clock_device_init(&clock_device)) {
        fprintf(stderr, "emulator: failed to initialize clock device\n");
        cpu_destroy(cpu);
        free(cpu);
        return 1;
    }
    if (!mmu_io_device_init(&mmu_io_device, &cpu->mmu) || !intc_init(&interrupt_controller)) {
        fprintf(stderr, "emulator: failed to initialize devices\n");
        clock_device_destroy(&clock_device);
        cpu_destroy(cpu);
        free(cpu);
        return 1;
    }
    clock_device_attach_interrupt_controller(&clock_device, &interrupt_controller);
    MMIODevice_t terminal_mmio = terminal_device_mmio(&terminal_device);
    MMIODevice_t clock_mmio = clock_device_mmio(&clock_device);
    MMIODevice_t mmu_mmio = mmu_io_device_mmio(&mmu_io_device);
    MMIODevice_t intc_mmio_device = intc_mmio(&interrupt_controller);
    if (!mmio_bus_register(&bus, &terminal_mmio)
        || !mmio_bus_register(&bus, &clock_mmio)
        || !mmio_bus_register(&bus, &mmu_mmio)
        || !mmio_bus_register(&bus, &intc_mmio_device)) {
        fprintf(stderr, "emulator: failed to register MMIO devices\n");
        clock_device_destroy(&clock_device);
        cpu_destroy(cpu);
        free(cpu);
        return 1;
    }
    cpu_attach_mmio(cpu, &bus);
    cpu_attach_terminal(cpu, &terminal);
    cpu_attach_interrupt_controller(cpu, &interrupt_controller);

    SSD_t *ssd = NULL;
    struct DiskBridge bridge;
    bridge.ssd = NULL;
    if (disk_path != NULL) {
        SSDGuestMemory_t guest_memory;
        guest_memory.context = cpu;
        guest_memory.read = guest_memory_read;
        guest_memory.write = guest_memory_write;
        enum SSDError ssd_error = SSD_ERROR_NONE;
        ssd = ssd_open(disk_path, &guest_memory, &ssd_error);
        if (ssd == NULL) {
            fprintf(stderr, "emulator: failed to open disk image (error %d)\n", (int)ssd_error);
            clock_device_destroy(&clock_device);
            cpu_destroy(cpu);
            free(cpu);
            return 1;
        }
        bridge.ssd = ssd;
        cpu_attach_disk(cpu, disk_bridge_submit, &bridge);
        ssd_set_completion_callback(ssd, disk_completion_irq, &interrupt_controller);
    }

    uint64_t steps = 0;
    while (!cpu->is_halt) {
        step_cpu(cpu);
        steps++;
        if (max_steps != 0 && steps >= max_steps) {
            break;
        }
    }

    if (ssd != NULL) {
        ssd_set_completion_callback(ssd, NULL, NULL);
        ssd_close(ssd);
    }
    clock_device_destroy(&clock_device);
    int result = cpu->is_fault ? 2 : 0;
    cpu_destroy(cpu);
    free(cpu);
    return result;
}
