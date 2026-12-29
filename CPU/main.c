// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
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
#include "../Devices/NIC/nic.h"
#include "../Devices/NIC/nic_backend.h"
#include "../Devices/rtc.h"
#include "../Devices/terminal.h"
#include "../SSD/ssd.h"

#include <stdarg.h>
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
    host_event_signal((host_event_t *)context);
}

static void print_usage(const char *program) {
    fprintf(stderr, "usage: %s <config.bin> [--disk <ssd.img>] [--max-steps <n>] [--stats]\n", program);
}

static void emulator_report(Terminal_t *terminal, const char *format, ...) {
    char buffer[256];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    if (length > 0) {
        size_t output_length = (size_t)length < sizeof(buffer) ? (size_t)length : sizeof(buffer) - 1;
        terminal_write_bytes(terminal, (const uint8_t *)buffer, output_length);
    }
}

static bool nic_backend_from_config(
    NicBackend_t *backend,
    const BootConfig_t *config,
    char *error,
    size_t error_size
) {
    if (error != NULL && error_size > 0) {
        error[0] = '\0';
    }
    switch (config->nic_backend) {
        case BOOT_NIC_BACKEND_NONE:
            if (error != NULL && error_size > 0) {
                snprintf(error, error_size, "no backend configured");
            }
            return false;
        case BOOT_NIC_BACKEND_LOOPBACK: {
            bool ok = nic_backend_loopback_init(backend);
            if (!ok && error != NULL && error_size > 0) {
                snprintf(error, error_size, "loopback backend initialization failed");
            }
            return ok;
        }
        case BOOT_NIC_BACKEND_UDP_VNET: {
            bool has_peer = config->vnet_peer_ip != 0 && config->vnet_peer_port != 0;
            bool ok = nic_backend_udp_vnet_init(
                backend,
                config->vnet_bind_ip,
                config->vnet_bind_port,
                config->vnet_peer_ip,
                config->vnet_peer_port,
                has_peer
            );
            if (!ok && error != NULL && error_size > 0) {
                snprintf(
                    error,
                    error_size,
                    "udp-vnet bind %u.%u.%u.%u:%u failed (port in use or bind error)",
                    (unsigned int)(config->vnet_bind_ip >> 24) & 0xFFU,
                    (unsigned int)(config->vnet_bind_ip >> 16) & 0xFFU,
                    (unsigned int)(config->vnet_bind_ip >> 8) & 0xFFU,
                    (unsigned int)config->vnet_bind_ip & 0xFFU,
                    (unsigned int)config->vnet_bind_port
                );
            }
            return ok;
        }
        case BOOT_NIC_BACKEND_NAT: {
            NicNatConfig_t nat;
            memset(&nat, 0, sizeof(nat));
            nat.mac_address = config->nic_mac;
            nat.guest_ip = config->nat_guest_ip;
            nat.gateway_ip = config->nat_gateway_ip;
            nat.netmask = config->nat_netmask;
            nat.dns_ip = config->nat_dns_ip;
            nat.dns_port = config->nat_dns_port;
            nat.port_mapping_count = config->port_mapping_count;
            for (uint32_t index = 0; index < config->port_mapping_count; index++) {
                nat.port_mappings[index].protocol = config->port_mappings[index].protocol;
                nat.port_mappings[index].host_port = config->port_mappings[index].host_port;
                nat.port_mappings[index].guest_port = config->port_mappings[index].guest_port;
                nat.port_mappings[index].guest_ip = config->port_mappings[index].guest_ip;
            }
            return nic_backend_nat_init_with_error(backend, &nat, error, error_size);
        }
        default:
            if (error != NULL && error_size > 0) {
                snprintf(error, error_size, "unknown backend %u", (unsigned int)config->nic_backend);
            }
            return false;
    }
}

int main(int argc, char **argv) {
    const char *config_path = NULL;
    const char *disk_path = NULL;
    uint64_t max_steps = 0;
    bool print_stats = false;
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
        } else if (strcmp(argv[index], "--stats") == 0) {
            print_stats = true;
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
    RtcDevice_t rtc_device;
    NicDevice_t nic_device;
    NicBackend_t nic_backend;
    MMUIODevice_t mmu_io_device;
    InterruptController_t interrupt_controller;
    static KeyboardController_t keyboard_controller;
    HostKeyboard_t host_keyboard;
    memset(&host_keyboard, 0, sizeof(host_keyboard));
    memset(&nic_backend, 0, sizeof(nic_backend));
    MMIOBus_t bus;
    mmio_bus_init_with_base(&bus, loader.config.mmio_base);
    terminal_device_init(&terminal_device, &terminal);
    bool clock_initialized = false;
    bool rtc_initialized = false;
    bool nic_initialized = false;
    bool nic_backend_initialized = false;
    bool keyboard_initialized = false;
    bool host_keyboard_started = false;
    SSD_t *ssd = NULL;
    host_event_t interrupt_event;
    bool interrupt_event_initialized = false;
    struct DiskBridge bridge;
    bridge.ssd = NULL;
    int exit_code = 1;

    if (!clock_device_init(&clock_device)) {
        fprintf(stderr, "emulator: failed to initialize clock device\n");
        goto cleanup;
    }
    clock_initialized = true;
    if (!rtc_device_init(&rtc_device)) {
        fprintf(stderr, "emulator: failed to initialize rtc device\n");
        goto cleanup;
    }
    rtc_initialized = true;
    if (!nic_device_init(&nic_device, loader.config.nic_mac)) {
        fprintf(stderr, "emulator: failed to initialize nic device\n");
        goto cleanup;
    }
    nic_initialized = true;
    NicGuestMemory_t nic_memory;
    nic_memory.context = cpu;
    nic_memory.read = guest_memory_read;
    nic_memory.write = guest_memory_write;
    nic_memory.memory_size = loader.config.memory_size;
    nic_memory.mmio_base = bus.base;
    nic_memory.mmio_size = bus.size;
    nic_device_set_guest_memory(&nic_device, &nic_memory);
    if (!mmu_io_device_init(&mmu_io_device, &cpu->mmu) || !intc_init(&interrupt_controller)) {
        fprintf(stderr, "emulator: failed to initialize devices\n");
        goto cleanup;
    }
    if (!host_event_create(&interrupt_event, false)) {
        fprintf(stderr, "emulator: failed to create interrupt event\n");
        goto cleanup;
    }
    interrupt_event_initialized = true;
    intc_set_notify(&interrupt_controller, interrupt_notify, &interrupt_event);
    if (!keyboard_controller_init(&keyboard_controller, loader.config.keyboard_firmware_path)) {
        fprintf(stderr, "emulator: failed to initialize keyboard controller\n");
        goto cleanup;
    }
    keyboard_initialized = true;
    clock_device_attach_interrupt_controller(&clock_device, &interrupt_controller);
    rtc_device_attach_interrupt_controller(&rtc_device, &interrupt_controller);
    nic_device_attach_interrupt_controller(&nic_device, &interrupt_controller);
    keyboard_controller_attach_interrupt_controller(&keyboard_controller, &interrupt_controller);
    if (loader.config.nic_backend != BOOT_NIC_BACKEND_NONE) {
        char nic_error[256];
        if (!nic_backend_from_config(&nic_backend, &loader.config, nic_error, sizeof(nic_error))) {
            if (nic_error[0] != '\0') {
                emulator_report(&terminal, "[NIC] failed to initialize configured backend: %s\n", nic_error);
            } else {
                emulator_report(&terminal, "[NIC] failed to initialize configured backend\n");
            }
            goto cleanup;
        }
        nic_backend_initialized = true;
        nic_device_attach_backend(&nic_device, &nic_backend);
    }
    MMIODevice_t terminal_mmio = terminal_device_mmio(&terminal_device);
    MMIODevice_t clock_mmio = clock_device_mmio(&clock_device);
    MMIODevice_t rtc_mmio = rtc_device_mmio(&rtc_device);
    MMIODevice_t nic_mmio = nic_device_mmio(&nic_device);
    MMIODevice_t mmu_mmio = mmu_io_device_mmio(&mmu_io_device);
    MMIODevice_t intc_mmio_device = intc_mmio(&interrupt_controller);
    MMIODevice_t keyboard_mmio_device = keyboard_controller_mmio(&keyboard_controller);
    if (!mmio_bus_register(&bus, &terminal_mmio)
        || !mmio_bus_register(&bus, &clock_mmio)
        || !mmio_bus_register(&bus, &rtc_mmio)
        || !mmio_bus_register(&bus, &nic_mmio)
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
    uint64_t run_start_ns = print_stats ? host_monotonic_ns_now() : 0;
    while (!cpu->is_halt) {
        if (cpu->is_waiting) {
            if (cpu_has_pending_interrupt(cpu)) {
                host_event_consume(&interrupt_event);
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
                host_event_consume(&interrupt_event);
                cpu->is_waiting = false;
                continue;
            }
#ifdef _WIN32
            HANDLE wait_handles[2];
            DWORD wait_count = 0;
            if (host_keyboard_started) {
                const host_event_t *activity_event = host_keyboard_activity_event(&host_keyboard);
                if (activity_event != NULL && *activity_event != NULL) {
                    wait_handles[wait_count++] = *activity_event;
                }
            }
            if (interrupt_event_initialized && interrupt_event != NULL) {
                wait_handles[wait_count++] = interrupt_event;
            }
            if (wait_count > 0) {
                WaitForMultipleObjects(wait_count, wait_handles, FALSE, INFINITE);
            } else {
                host_sleep_ms(1);
            }
#else
            host_event_consume(&interrupt_event);
            if (cpu_has_pending_interrupt(cpu)) {
                cpu->is_waiting = false;
                continue;
            }
            struct pollfd pfds[2];
            host_event_t *event_ptrs[2];
            nfds_t wait_count = 0;
            if (host_keyboard_started) {
                const host_event_t *activity_event = host_keyboard_activity_event(&host_keyboard);
                if (activity_event != NULL && activity_event->read_fd >= 0) {
                    pfds[wait_count].fd = activity_event->read_fd;
                    pfds[wait_count].events = POLLIN;
                    pfds[wait_count].revents = 0;
                    event_ptrs[wait_count] = (host_event_t *)activity_event;
                    wait_count++;
                }
            }
            if (interrupt_event_initialized && interrupt_event.read_fd >= 0) {
                pfds[wait_count].fd = interrupt_event.read_fd;
                pfds[wait_count].events = POLLIN;
                pfds[wait_count].revents = 0;
                event_ptrs[wait_count] = &interrupt_event;
                wait_count++;
            }
            if (wait_count > 0) {
                if (poll(pfds, wait_count, -1) > 0) {
                    for (nfds_t index = 0; index < wait_count; index++) {
                        if ((pfds[index].revents & POLLIN) != 0) {
                            host_event_consume(event_ptrs[index]);
                        }
                    }
                }
            } else {
                host_sleep_ms(1);
            }
#endif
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
    if (print_stats) {
        uint64_t elapsed_ns = host_monotonic_ns_now() - run_start_ns;
        double elapsed_s = (double)elapsed_ns / 1000000000.0;
        double mips = elapsed_ns > 0 ? ((double)steps / (double)elapsed_ns) * 1000.0 : 0.0;
        fprintf(stderr, "[STATS] steps=%llu elapsed=%.4fs mips=%.2f\n",
            (unsigned long long)steps, elapsed_s, mips);
    }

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
    if (nic_backend_initialized) {
        nic_backend_shutdown(&nic_backend);
        nic_backend_initialized = false;
    }
    if (nic_initialized) {
        nic_device_detach_backend(&nic_device);
        nic_device_destroy(&nic_device);
        nic_initialized = false;
    }
    if (rtc_initialized) {
        rtc_device_destroy(&rtc_device);
    }
    if (clock_initialized) {
        clock_device_destroy(&clock_device);
    }
    if (interrupt_event_initialized) {
        intc_set_notify(&interrupt_controller, NULL, NULL);
        host_event_destroy(&interrupt_event);
        interrupt_event_initialized = false;
    }
    cpu_destroy(cpu);
    free(cpu);
    return exit_code;
}
