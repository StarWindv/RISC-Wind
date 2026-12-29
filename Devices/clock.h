// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#ifndef CLOCK_H
#define CLOCK_H

#include <stdint.h>
#include <stdbool.h>
#include "../Image/host_platform.h"
#include "./mmio.h"
#include "./interrupt_controller.h"

#define CLOCK_MMIO_REGISTER_FREQUENCY 0x00ULL
#define CLOCK_MMIO_REGISTER_CONTROL 0x08ULL
#define CLOCK_MMIO_REGISTER_TICKS 0x10ULL
#define CLOCK_MMIO_REGISTER_COMPARE 0x18ULL

#define CLOCK_CONTROL_ENABLE 0x1ULL
#define CLOCK_CONTROL_RESET 0x2ULL
#define CLOCK_CONTROL_IRQ_ENABLE 0x4ULL

struct ClockDevice {
    uint64_t frequency_hz;
    uint64_t base_ticks;
    int64_t start_counter;
    int64_t qpc_frequency;
    bool enabled;
    bool irq_enabled;
    uint64_t timer_compare;
    bool timer_armed;
    InterruptController_t *interrupt_controller;
    host_mutex_t lock;
    host_event_t stop_event;
    host_thread_t worker_thread;
};
typedef struct ClockDevice ClockDevice_t;

bool clock_device_init(ClockDevice_t *device);
void clock_device_destroy(ClockDevice_t *device);
void clock_device_attach_interrupt_controller(ClockDevice_t *device, InterruptController_t *controller);
MMIODevice_t clock_device_mmio(ClockDevice_t *device);

#endif
