#include "./boot.h"
#include "./cpu.h"
#include "./mmu_io.h"
#ifdef WIND_ENABLE_JIT
#include "./jit/wind_jit.h"
#endif
#include "../Devices/clock.h"
#include "../Devices/host_keyboard.h"
#include "../Devices/interrupt_controller.h"
#include "../Devices/keyboard_controller.h"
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

static bool keyboard_host_event(void *context, const HostKeyEvent_t *event) {
    return keyboard_controller_push_host_event((KeyboardController_t *)context, event);
}

static void interrupt_notify(void *context) {
    SetEvent((HANDLE)context);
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
    static KeyboardController_t keyboard_controller;
    HostKeyboard_t host_keyboard;
    memset(&host_keyboard, 0, sizeof(host_keyboard));
    MMIOBus_t bus;
    mmio_bus_init_with_base(&bus, loader.config.mmio_base);
    terminal_device_init(&terminal_device, &terminal);
    bool clock_initialized = false;
    bool keyboard_initialized = false;
    bool host_keyboard_started = false;
    SSD_t *ssd = NULL;
    HANDLE interrupt_event = NULL;
    struct DiskBridge bridge;
    bridge.ssd = NULL;
    int exit_code = 1;

    if (!clock_device_init(&clock_device)) {
        fprintf(stderr, "emulator: failed to initialize clock device\n");
        goto cleanup;
    }
    clock_initialized = true;
    if (!mmu_io_device_init(&mmu_io_device, &cpu->mmu) || !intc_init(&interrupt_controller)) {
        fprintf(stderr, "emulator: failed to initialize devices\n");
        goto cleanup;
    }
    interrupt_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (interrupt_event == NULL) {
        fprintf(stderr, "emulator: failed to create interrupt event\n");
        goto cleanup;
    }
    intc_set_notify(&interrupt_controller, interrupt_notify, interrupt_event);
    if (!keyboard_controller_init(&keyboard_controller, loader.config.keyboard_firmware_path)) {
        fprintf(stderr, "emulator: failed to initialize keyboard controller\n");
        goto cleanup;
    }
    keyboard_initialized = true;
    clock_device_attach_interrupt_controller(&clock_device, &interrupt_controller);
    keyboard_controller_attach_interrupt_controller(&keyboard_controller, &interrupt_controller);
    MMIODevice_t terminal_mmio = terminal_device_mmio(&terminal_device);
    MMIODevice_t clock_mmio = clock_device_mmio(&clock_device);
    MMIODevice_t mmu_mmio = mmu_io_device_mmio(&mmu_io_device);
    MMIODevice_t intc_mmio_device = intc_mmio(&interrupt_controller);
    MMIODevice_t keyboard_mmio_device = keyboard_controller_mmio(&keyboard_controller);
    if (!mmio_bus_register(&bus, &terminal_mmio)
        || !mmio_bus_register(&bus, &clock_mmio)
        || !mmio_bus_register(&bus, &mmu_mmio)
        || !mmio_bus_register(&bus, &intc_mmio_device)
        || !mmio_bus_register(&bus, &keyboard_mmio_device)) {
        fprintf(stderr, "emulator: failed to register MMIO devices\n");
        goto cleanup;
    }
    cpu_attach_mmio(cpu, &bus);
    cpu_attach_terminal(cpu, &terminal);
    cpu_attach_interrupt_controller(cpu, &interrupt_controller);

    if (keyboard_controller_has_firmware(&keyboard_controller)) {
        if (!host_keyboard_init(&host_keyboard, keyboard_host_event, &keyboard_controller)
            || !host_keyboard_start(&host_keyboard)) {
            fprintf(stderr, "emulator: failed to start keyboard input\n");
            goto cleanup;
        }
        host_keyboard_started = true;
    }

    if (disk_path != NULL) {
        SSDGuestMemory_t guest_memory;
        guest_memory.context = cpu;
        guest_memory.read = guest_memory_read;
        guest_memory.write = guest_memory_write;
        enum SSDError ssd_error = SSD_ERROR_NONE;
        ssd = ssd_open(disk_path, &guest_memory, &ssd_error);
        if (ssd == NULL) {
            fprintf(stderr, "emulator: failed to open disk image (error %d)\n", (int)ssd_error);
            goto cleanup;
        }
        bridge.ssd = ssd;
        cpu_attach_disk(cpu, disk_bridge_submit, &bridge);
        ssd_set_completion_callback(ssd, disk_completion_irq, &interrupt_controller);
    }

#ifdef WIND_ENABLE_JIT
    if (keyboard_controller_has_firmware(&keyboard_controller)) {
        (void)wind_jit_attach(&keyboard_controller.mcu);
    }
    if (!wind_jit_attach(cpu)) {
        fprintf(stderr, "emulator: JIT unavailable; using interpreter\n");
    }
#endif
    uint64_t steps = 0;
    uint64_t next_keyboard_step = KEYBOARD_MCU_STEP_INTERVAL;
    bool has_keyboard_firmware = keyboard_controller_has_firmware(&keyboard_controller);
    while (!cpu->is_halt) {
        if (cpu->is_waiting) {
            if (cpu_has_pending_interrupt(cpu)) {
                cpu->is_waiting = false;
                continue;
            }
            if (has_keyboard_firmware) {
                for (int attempt = 0;
                     attempt < 64 && !cpu_has_pending_interrupt(cpu);
                     attempt++) {
                    keyboard_controller_step(&keyboard_controller, KEYBOARD_MCU_STEP_QUANTUM);
                    if (keyboard_controller.mcu_waiting) {
                        break;
                    }
                }
            }
            if (cpu_has_pending_interrupt(cpu)) {
                cpu->is_waiting = false;
                continue;
            }
            HANDLE wait_handles[2];
            DWORD wait_count = 0;
            if (host_keyboard_started) {
                HANDLE activity_event = host_keyboard_activity_event(&host_keyboard);
                if (activity_event != NULL) {
                    wait_handles[wait_count++] = activity_event;
                }
            }
            if (interrupt_event != NULL) {
                wait_handles[wait_count++] = interrupt_event;
            }
            if (wait_count > 0) {
                WaitForMultipleObjects(wait_count, wait_handles, FALSE, INFINITE);
            } else {
                Sleep(1);
            }
            continue;
        }
        uint64_t keyboard_limit = 0;
        if (has_keyboard_firmware) {
            if (steps >= next_keyboard_step) {
                next_keyboard_step += KEYBOARD_MCU_STEP_INTERVAL;
            }
            keyboard_limit = next_keyboard_step - steps;
        }
        uint64_t limit = keyboard_limit;
        bool limit_shortened_by_max = false;
        if (max_steps != 0) {
            if (steps >= max_steps) {
                break;
            }
            uint64_t remaining = max_steps - steps;
            if (limit == 0 || remaining < limit) {
                limit = remaining;
                limit_shortened_by_max = true;
            }
        }
        if (has_keyboard_firmware && !limit_shortened_by_max) {
            steps += run_cpu_slice(cpu, limit);
        } else {
            steps += run_cpu_limited(cpu, limit);
        }
        while (has_keyboard_firmware && steps >= next_keyboard_step) {
            keyboard_controller_step(&keyboard_controller, KEYBOARD_MCU_STEP_QUANTUM);
            next_keyboard_step += KEYBOARD_MCU_STEP_INTERVAL;
        }
        if (max_steps != 0 && steps >= max_steps) {
            break;
        }
    }
    exit_code = cpu->is_fault ? 2 : 0;

cleanup:
    if (host_keyboard_started) {
        host_keyboard_stop(&host_keyboard);
    }
    if (ssd != NULL) {
        ssd_set_completion_callback(ssd, NULL, NULL);
        ssd_close(ssd);
    }
    if (keyboard_initialized) {
        keyboard_controller_destroy(&keyboard_controller);
    }
    if (clock_initialized) {
        clock_device_destroy(&clock_device);
    }
    if (interrupt_event != NULL) {
        intc_set_notify(&interrupt_controller, NULL, NULL);
        CloseHandle(interrupt_event);
        interrupt_event = NULL;
    }
    cpu_destroy(cpu);
    free(cpu);
    return exit_code;
}
