// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#ifndef KEYBOARD_CONTROLLER_H
#define KEYBOARD_CONTROLLER_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "./mmio.h"
#include "./interrupt_controller.h"
#include "./host_keyboard.h"
#include "../CPU/cpu.h"
#include "../Image/host_platform.h"

#define KEYBOARD_MMIO_REGISTER_DATA 0x00ULL
#define KEYBOARD_MMIO_REGISTER_STATUS 0x08ULL
#define KEYBOARD_MMIO_REGISTER_CONTROL 0x10ULL

#define KEYBOARD_STATUS_DATA_READY (1ULL << 0)
#define KEYBOARD_STATUS_OVERRUN (1ULL << 1)
#define KEYBOARD_STATUS_ENABLED (1ULL << 2)
#define KEYBOARD_STATUS_IRQ_ENABLED (1ULL << 3)

#define KEYBOARD_CONTROL_ENABLE (1ULL << 0)
#define KEYBOARD_CONTROL_IRQ_ENABLE (1ULL << 1)
#define KEYBOARD_CONTROL_FLUSH (1ULL << 2)

#define KEYBOARD_OUTPUT_FIFO_CAPACITY (1U << 20)
#define KEYBOARD_HOST_EVENT_CAPACITY (1U << 17)
#define KEYBOARD_HOST_EVENT_KEY_UP (1ULL << 32)

#define KEYBOARD_MCU_MEMORY_SIZE 0x4000ULL
#define KEYBOARD_FIRMWARE_IMAGE_FILE_MAX 16384U
#define KEYBOARD_FIRMWARE_MAX_SIZE 8192U

#define KEYBOARD_MCU_MMIO_BASE 0x10000000ULL
#define KEYBOARD_MCU_MMIO_OFFSET 0x00ULL
#define KEYBOARD_MCU_MMIO_REGISTER_STATUS 0x00ULL
#define KEYBOARD_MCU_MMIO_REGISTER_EVENT 0x08ULL
#define KEYBOARD_MCU_MMIO_REGISTER_OUTPUT 0x10ULL
#define KEYBOARD_MCU_STATUS_EVENT_READY 0x1ULL

#define KEYBOARD_MCU_STEP_INTERVAL 4096U
#define KEYBOARD_MCU_STEP_QUANTUM 512U

struct KeyboardController {
    uint8_t output_fifo[KEYBOARD_OUTPUT_FIFO_CAPACITY];
    size_t fifo_head;
    size_t fifo_tail;
    size_t fifo_count;
    bool enabled;
    bool irq_enabled;
    bool overrun;
    InterruptController_t *interrupt_controller;

    uint64_t host_events[KEYBOARD_HOST_EVENT_CAPACITY];
    uint64_t host_head;
    uint64_t host_tail;

    bool has_firmware;
    bool mcu_waiting;
    CPU_t mcu;
    MMIOBus_t mcu_bus;
};
typedef struct KeyboardController KeyboardController_t;

bool keyboard_controller_init(KeyboardController_t *device, const char *firmware_path);
void keyboard_controller_destroy(KeyboardController_t *device);
void keyboard_controller_attach_interrupt_controller(
    KeyboardController_t *device,
    InterruptController_t *controller
);
bool keyboard_controller_has_firmware(const KeyboardController_t *device);
MMIODevice_t keyboard_controller_mmio(KeyboardController_t *device);
bool keyboard_controller_push_host_event(KeyboardController_t *device, const HostKeyEvent_t *event);
void keyboard_controller_step(KeyboardController_t *device, uint64_t max_instructions);

#endif
