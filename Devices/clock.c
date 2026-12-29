// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./clock.h"

#include <string.h>


static int64_t clock_current_counter(void) {
    int64_t counter = 0;
    host_monotonic_counter_freq(&counter, NULL);
    return counter;
}

static uint64_t clock_compute_ticks_locked(const ClockDevice_t *device) {
    if (!device->enabled || device->frequency_hz == 0 || device->qpc_frequency <= 0) {
        return device->base_ticks;
    }
    int64_t now = clock_current_counter();
    int64_t elapsed = now - device->start_counter;
    if (elapsed <= 0) {
        return device->base_ticks;
    }
    long double seconds = (long double)elapsed / (long double)device->qpc_frequency;
    long double ticks = seconds * (long double)device->frequency_hz;
    return device->base_ticks + (uint64_t)ticks;
}

static bool clock_mmio_read(void *context, uint64_t offset, uint64_t *value) {
    ClockDevice_t *device = (ClockDevice_t *)context;
    host_mutex_lock(&device->lock);
    bool result = true;
    switch (offset) {
        case CLOCK_MMIO_REGISTER_FREQUENCY:
            *value = device->frequency_hz;
            break;
        case CLOCK_MMIO_REGISTER_CONTROL:
            *value = (device->enabled ? CLOCK_CONTROL_ENABLE : 0ULL)
                | (device->irq_enabled ? CLOCK_CONTROL_IRQ_ENABLE : 0ULL);
            break;
        case CLOCK_MMIO_REGISTER_TICKS:
            *value = clock_compute_ticks_locked(device);
            break;
        case CLOCK_MMIO_REGISTER_COMPARE:
            *value = device->timer_compare;
            break;
        default:
            result = false;
            break;
    }
    host_mutex_unlock(&device->lock);
    return result;
}

static bool clock_mmio_write(void *context, uint64_t offset, uint64_t value) {
    ClockDevice_t *device = (ClockDevice_t *)context;
    host_mutex_lock(&device->lock);
    bool result = true;
    switch (offset) {
        case CLOCK_MMIO_REGISTER_FREQUENCY: {
            uint64_t current_ticks = clock_compute_ticks_locked(device);
            device->base_ticks = current_ticks;
            device->frequency_hz = value;
            if (device->enabled) {
                device->start_counter = clock_current_counter();
            }
            break;
        }
        case CLOCK_MMIO_REGISTER_CONTROL: {
            uint64_t current_ticks = clock_compute_ticks_locked(device);
            device->base_ticks = current_ticks;
            bool reset_requested = (value & CLOCK_CONTROL_RESET) != 0;
            bool enable_requested = (value & CLOCK_CONTROL_ENABLE) != 0;
            if (reset_requested) {
                device->base_ticks = 0;
            }
            device->enabled = enable_requested;
            device->irq_enabled = (value & CLOCK_CONTROL_IRQ_ENABLE) != 0;
            if (enable_requested) {
                device->start_counter = clock_current_counter();
            }
            break;
        }
        case CLOCK_MMIO_REGISTER_COMPARE:
            device->timer_compare = value;
            device->timer_armed = true;
            break;
        default:
            result = false;
            break;
    }
    host_mutex_unlock(&device->lock);
    return result;
}

#ifdef _WIN32
static DWORD WINAPI clock_worker_entry(LPVOID argument)
#else
static void *clock_worker_entry(void *argument)
#endif
{
    ClockDevice_t *device = (ClockDevice_t *)argument;
    for (;;) {
        uint32_t wait_result = host_event_wait_ms(&device->stop_event, 1);
        if (wait_result != HOST_EVENT_WAIT_TIMEOUT) {
            break;
        }
        bool fire = false;
        InterruptController_t *controller = NULL;
        host_mutex_lock(&device->lock);
        if (device->enabled
            && device->irq_enabled
            && device->timer_armed
            && device->interrupt_controller != NULL) {
            uint64_t ticks = clock_compute_ticks_locked(device);
            if (ticks >= device->timer_compare) {
                device->timer_armed = false;
                controller = device->interrupt_controller;
                fire = true;
            }
        }
        host_mutex_unlock(&device->lock);
        if (fire) {
            intc_raise(controller, INTC_LINE_TIMER);
        }
    }
    return 0;
}

bool clock_device_init(ClockDevice_t *device) {
    if (device == NULL) {
        return false;
    }
    memset(device, 0, sizeof(*device));
    int64_t frequency = 0;
    if (!host_monotonic_counter_freq(NULL, &frequency) || frequency <= 0) {
        return false;
    }
    device->frequency_hz = 1000000ULL;
    device->base_ticks = 0;
    device->start_counter = 0;
    device->qpc_frequency = frequency;
    device->enabled = false;
    device->irq_enabled = false;
    device->timer_compare = 0;
    device->timer_armed = false;
    device->interrupt_controller = NULL;
    if (!host_mutex_init(&device->lock)) {
        return false;
    }
    if (!host_event_create(&device->stop_event, true)) {
        host_mutex_destroy(&device->lock);
        return false;
    }
    if (!host_thread_create(&device->worker_thread, clock_worker_entry, device)) {
        host_event_destroy(&device->stop_event);
        host_mutex_destroy(&device->lock);
        return false;
    }
    return true;
}

void clock_device_destroy(ClockDevice_t *device) {
    if (device == NULL) {
        return;
    }
    host_event_signal(&device->stop_event);
    host_thread_join(&device->worker_thread);
    host_event_destroy(&device->stop_event);
    host_mutex_destroy(&device->lock);
}

void clock_device_attach_interrupt_controller(ClockDevice_t *device, InterruptController_t *controller) {
    if (device == NULL) {
        return;
    }
    host_mutex_lock(&device->lock);
    device->interrupt_controller = controller;
    host_mutex_unlock(&device->lock);
}

MMIODevice_t clock_device_mmio(ClockDevice_t *device) {
    MMIODevice_t mmio;
    mmio.offset = MMIO_CLOCK_OFFSET;
    mmio.size = MMIO_DEVICE_WINDOW;
    mmio.context = device;
    mmio.read = clock_mmio_read;
    mmio.write = clock_mmio_write;
    return mmio;
}
