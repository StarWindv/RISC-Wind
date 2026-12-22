#include "./clock.h"

#include <string.h>


static int64_t clock_current_counter(void) {
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (int64_t)counter.QuadPart;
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
    EnterCriticalSection(&device->lock);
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
    LeaveCriticalSection(&device->lock);
    return result;
}

static bool clock_mmio_write(void *context, uint64_t offset, uint64_t value) {
    ClockDevice_t *device = (ClockDevice_t *)context;
    EnterCriticalSection(&device->lock);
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
    LeaveCriticalSection(&device->lock);
    return result;
}

static DWORD WINAPI clock_worker_entry(LPVOID argument) {
    ClockDevice_t *device = (ClockDevice_t *)argument;
    for (;;) {
        DWORD wait_result = WaitForSingleObject(device->stop_event, 1);
        if (wait_result != WAIT_TIMEOUT) {
            break;
        }
        bool fire = false;
        InterruptController_t *controller = NULL;
        EnterCriticalSection(&device->lock);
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
        LeaveCriticalSection(&device->lock);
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
    LARGE_INTEGER frequency;
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) {
        return false;
    }
    device->frequency_hz = 1000000ULL;
    device->base_ticks = 0;
    device->start_counter = 0;
    device->qpc_frequency = (int64_t)frequency.QuadPart;
    device->enabled = false;
    device->irq_enabled = false;
    device->timer_compare = 0;
    device->timer_armed = false;
    device->interrupt_controller = NULL;
    InitializeCriticalSection(&device->lock);
    device->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (device->stop_event == NULL) {
        DeleteCriticalSection(&device->lock);
        return false;
    }
    device->worker_thread = CreateThread(NULL, 0, clock_worker_entry, device, 0, NULL);
    if (device->worker_thread == NULL) {
        CloseHandle(device->stop_event);
        device->stop_event = NULL;
        DeleteCriticalSection(&device->lock);
        return false;
    }
    return true;
}

void clock_device_destroy(ClockDevice_t *device) {
    if (device == NULL) {
        return;
    }
    if (device->stop_event != NULL) {
        SetEvent(device->stop_event);
    }
    if (device->worker_thread != NULL) {
        WaitForSingleObject(device->worker_thread, INFINITE);
        CloseHandle(device->worker_thread);
        device->worker_thread = NULL;
    }
    if (device->stop_event != NULL) {
        CloseHandle(device->stop_event);
        device->stop_event = NULL;
    }
    DeleteCriticalSection(&device->lock);
}

void clock_device_attach_interrupt_controller(ClockDevice_t *device, InterruptController_t *controller) {
    if (device == NULL) {
        return;
    }
    EnterCriticalSection(&device->lock);
    device->interrupt_controller = controller;
    LeaveCriticalSection(&device->lock);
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
