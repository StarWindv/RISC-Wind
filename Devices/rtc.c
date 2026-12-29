// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./rtc.h"

#include <string.h>

#define RTC_NANOS_PER_SECOND 1000000000ULL
#define RTC_FILETIME_UNIX_EPOCH 116444736000000000ULL
#define RTC_EXACT_RATE_LIMIT 4000000000ULL
#define RTC_MAX_TIMEOUT_MS 0x7FFFFFFFULL
#define RTC_MAX_TIMER_SECONDS (RTC_MAX_TIMEOUT_MS / 1000ULL)

static int64_t rtc_host_counter(void *context) {
    (void)context;
    int64_t counter = 0;
    host_monotonic_counter_freq(&counter, NULL);
    return counter;
}

static int64_t rtc_host_frequency(void *context) {
    (void)context;
    int64_t frequency = 0;
    host_monotonic_counter_freq(NULL, &frequency);
    return frequency;
}

static uint64_t rtc_unix_time_100ns(void) {
#ifdef _WIN32
    FILETIME file_time;
    GetSystemTimePreciseAsFileTime(&file_time);
    uint64_t ticks = ((uint64_t)file_time.dwHighDateTime << 32) | (uint64_t)file_time.dwLowDateTime;
    if (ticks <= RTC_FILETIME_UNIX_EPOCH) {
        return 0;
    }
    return ticks - RTC_FILETIME_UNIX_EPOCH;
#else
    return host_realtime_ns_now() / 100ULL;
#endif
}

static void rtc_now_locked(const RtcDevice_t *device, uint64_t *seconds, uint64_t *fraction_ns) {
    if (!device->enabled) {
        *seconds = device->base_seconds;
        *fraction_ns = device->fraction_ns;
        return;
    }
    int64_t now = device->counter(device->time_context);
    int64_t freq = device->frequency(device->time_context);
    if (freq <= 0 || now <= device->anchor_counter) {
        *seconds = device->base_seconds;
        *fraction_ns = device->fraction_ns;
        return;
    }
    uint64_t rate = (uint64_t)freq;
    uint64_t delta = (uint64_t)(now - device->anchor_counter);
    uint64_t whole_seconds = delta / rate;
    uint64_t remainder = delta % rate;
    uint64_t carry = 0;
    uint64_t fraction = 0;
    if (rate <= RTC_EXACT_RATE_LIMIT) {
        uint64_t denominator = RTC_NANOS_PER_SECOND * rate;
        uint64_t numerator = device->fraction_ns * rate + remainder * RTC_NANOS_PER_SECOND;
        carry = numerator / denominator;
        fraction = (numerator % denominator) / rate;
    } else {
        long double elapsed_ns = ((long double)remainder * (long double)RTC_NANOS_PER_SECOND) / (long double)rate;
        uint64_t total = device->fraction_ns + (uint64_t)elapsed_ns;
        carry = total / RTC_NANOS_PER_SECOND;
        fraction = total % RTC_NANOS_PER_SECOND;
    }
    *seconds = device->base_seconds + whole_seconds + carry;
    *fraction_ns = fraction;
}

static bool rtc_irq_active(const RtcDevice_t *device) {
    return (device->raw_status & device->interrupt_mask & RTC_RIS_MATCH) != 0;
}

static uint64_t rtc_current_seconds_locked(const RtcDevice_t *device) {
    uint64_t seconds = 0;
    uint64_t fraction = 0;
    rtc_now_locked(device, &seconds, &fraction);
    return seconds;
}

static bool rtc_sync_locked(RtcDevice_t *device) {
    bool previous_irq = rtc_irq_active(device);
    uint64_t current = 0;
    uint64_t fraction = 0;
    rtc_now_locked(device, &current, &fraction);
    bool matched = false;
    if (device->enabled) {
        uint64_t distance = current - device->last_seconds;
        if (distance != 0) {
            uint64_t offset = device->match_value - device->last_seconds;
            if (offset >= 1 && offset <= distance) {
                matched = true;
            }
        }
        device->last_seconds = current;
        if (current == device->match_value && !device->in_match) {
            matched = true;
        }
    } else if (current == device->match_value && !device->in_match) {
        matched = true;
    }
    if (matched) {
        device->raw_status |= RTC_RIS_MATCH;
    }
    device->in_match = current == device->match_value && (device->in_match || matched);
    return !previous_irq && rtc_irq_active(device);
}

static void rtc_refresh_last_locked(RtcDevice_t *device) {
    uint64_t current = rtc_current_seconds_locked(device);
    if (device->enabled) {
        device->last_seconds = current;
    }
}

#define RTC_TIMEOUT_INFINITE 0xFFFFFFFFU

static uint32_t rtc_next_timeout_ms_locked(const RtcDevice_t *device) {
    if (!device->enabled) {
        return RTC_TIMEOUT_INFINITE;
    }
    uint64_t current = 0;
    uint64_t fraction = 0;
    rtc_now_locked(device, &current, &fraction);
    if (current == device->match_value) {
        return device->in_match ? RTC_TIMEOUT_INFINITE : 0;
    }
    uint64_t delta = device->match_value - current;
    if (delta == 0 || delta - 1 > RTC_MAX_TIMER_SECONDS) {
        return RTC_TIMEOUT_INFINITE;
    }
    uint64_t next_tick_ns = RTC_NANOS_PER_SECOND - fraction;
    uint64_t total_ns = next_tick_ns + (delta - 1) * RTC_NANOS_PER_SECOND;
    uint64_t timeout_ms = (total_ns + 999999ULL) / 1000000ULL;
    if (timeout_ms == 0) {
        timeout_ms = 1;
    }
    if (timeout_ms > RTC_MAX_TIMEOUT_MS) {
        timeout_ms = RTC_MAX_TIMEOUT_MS;
    }
    return (uint32_t)timeout_ms;
}

static InterruptController_t *rtc_take_irq_target_locked(RtcDevice_t *device, bool fired) {
    return fired ? device->interrupt_controller : NULL;
}

static bool rtc_mmio_read(void *context, uint64_t offset, uint64_t *value) {
    RtcDevice_t *device = (RtcDevice_t *)context;
    host_mutex_lock(&device->lock);
    bool result = true;
    bool fired = false;
    switch (offset) {
        case RTC_MMIO_REGISTER_DR: {
            fired = rtc_sync_locked(device);
            uint64_t seconds = 0;
            uint64_t fraction = 0;
            rtc_now_locked(device, &seconds, &fraction);
            *value = seconds;
            break;
        }
        case RTC_MMIO_REGISTER_MR:
            *value = device->match_value;
            break;
        case RTC_MMIO_REGISTER_LR:
            result = false;
            break;
        case RTC_MMIO_REGISTER_CR:
            *value = device->enabled ? RTC_CR_ENABLE : 0;
            break;
        case RTC_MMIO_REGISTER_IMSC:
            *value = device->interrupt_mask & RTC_IMSC_MATCH;
            break;
        case RTC_MMIO_REGISTER_RIS:
            fired = rtc_sync_locked(device);
            *value = device->raw_status & RTC_RIS_MATCH;
            break;
        case RTC_MMIO_REGISTER_MIS:
            fired = rtc_sync_locked(device);
            *value = (device->raw_status & device->interrupt_mask) & RTC_MIS_MATCH;
            break;
        case RTC_MMIO_REGISTER_ICR:
            result = false;
            break;
        default:
            result = false;
            break;
    }
    InterruptController_t *controller = rtc_take_irq_target_locked(device, fired);
    host_mutex_unlock(&device->lock);
    if (controller != NULL) {
        intc_raise(controller, INTC_LINE_RTC);
    }
    return result;
}

static bool rtc_mmio_write(void *context, uint64_t offset, uint64_t value) {
    RtcDevice_t *device = (RtcDevice_t *)context;
    host_mutex_lock(&device->lock);
    bool result = true;
    bool fired = false;
    bool wake = false;
    switch (offset) {
        case RTC_MMIO_REGISTER_DR:
            result = false;
            break;
        case RTC_MMIO_REGISTER_MR: {
            fired = rtc_sync_locked(device);
            rtc_refresh_last_locked(device);
            device->match_value = value;
            device->in_match = false;
            fired = rtc_sync_locked(device) || fired;
            wake = true;
            break;
        }
        case RTC_MMIO_REGISTER_LR: {
            fired = rtc_sync_locked(device);
            device->base_seconds = value;
            device->fraction_ns = 0;
            device->anchor_counter = device->counter(device->time_context);
            device->last_seconds = value;
            device->in_match = false;
            fired = rtc_sync_locked(device) || fired;
            wake = true;
            break;
        }
        case RTC_MMIO_REGISTER_CR: {
            bool enable_requested = (value & RTC_CR_ENABLE) != 0;
            if (enable_requested != device->enabled) {
                if (enable_requested) {
                    device->enabled = true;
                    device->anchor_counter = device->counter(device->time_context);
                    device->last_seconds = device->base_seconds;
                    fired = rtc_sync_locked(device);
                } else {
                    fired = rtc_sync_locked(device);
                    uint64_t seconds = 0;
                    uint64_t fraction = 0;
                    rtc_now_locked(device, &seconds, &fraction);
                    device->base_seconds = seconds;
                    device->fraction_ns = fraction;
                    device->enabled = false;
                    device->last_seconds = seconds;
                }
            }
            wake = true;
            break;
        }
        case RTC_MMIO_REGISTER_IMSC: {
            bool previous_irq = rtc_irq_active(device);
            device->interrupt_mask = value & RTC_IMSC_MATCH;
            fired = !previous_irq && rtc_irq_active(device);
            wake = true;
            break;
        }
        case RTC_MMIO_REGISTER_RIS:
        case RTC_MMIO_REGISTER_MIS:
            result = false;
            break;
        case RTC_MMIO_REGISTER_ICR: {
            if ((value & RTC_ICR_MATCH) != 0) {
                device->raw_status &= ~RTC_RIS_MATCH;
            }
            break;
        }
        default:
            result = false;
            break;
    }
    if (wake) {
        host_cond_signal(&device->condition);
    }
    InterruptController_t *controller = rtc_take_irq_target_locked(device, fired);
    host_mutex_unlock(&device->lock);
    if (controller != NULL) {
        intc_raise(controller, INTC_LINE_RTC);
    }
    return result;
}

#ifdef _WIN32
static DWORD WINAPI rtc_worker_entry(LPVOID argument)
#else
static void *rtc_worker_entry(void *argument)
#endif
{
    RtcDevice_t *device = (RtcDevice_t *)argument;
    host_mutex_lock(&device->lock);
    for (;;) {
        if (device->stop) {
            break;
        }
        bool fired = rtc_sync_locked(device);
        if (fired) {
            InterruptController_t *controller = device->interrupt_controller;
            host_mutex_unlock(&device->lock);
            if (controller != NULL) {
                intc_raise(controller, INTC_LINE_RTC);
            }
            host_mutex_lock(&device->lock);
            continue;
        }
        uint32_t timeout = rtc_next_timeout_ms_locked(device);
        if (timeout == 0) {
            continue;
        }
        if (timeout == RTC_TIMEOUT_INFINITE) {
            host_cond_wait(&device->condition, &device->lock);
        } else {
            host_cond_wait_ms(&device->condition, &device->lock, timeout);
        }
    }
    host_mutex_unlock(&device->lock);
    return 0;
}

bool rtc_device_init(RtcDevice_t *device) {
    if (device == NULL) {
        return false;
    }
    memset(device, 0, sizeof(*device));
    if (!host_mutex_init(&device->lock)) {
        return false;
    }
    if (!host_cond_init(&device->condition)) {
        host_mutex_destroy(&device->lock);
        return false;
    }
    device->counter = rtc_host_counter;
    device->frequency = rtc_host_frequency;
    device->time_context = NULL;
    uint64_t host_ticks = rtc_unix_time_100ns();
    device->base_seconds = host_ticks / 10000000ULL;
    device->fraction_ns = (host_ticks % 10000000ULL) * 100ULL;
    device->anchor_counter = device->counter(device->time_context);
    device->enabled = true;
    device->last_seconds = device->base_seconds;
    device->match_value = 0;
    device->in_match = false;
    device->raw_status = 0;
    device->interrupt_mask = 0;
    device->interrupt_controller = NULL;
    device->stop = false;
    if (!host_thread_create(&device->worker_thread, rtc_worker_entry, device)) {
        host_cond_destroy(&device->condition);
        host_mutex_destroy(&device->lock);
        return false;
    }
    return true;
}

void rtc_device_destroy(RtcDevice_t *device) {
    if (device == NULL) {
        return;
    }
    host_mutex_lock(&device->lock);
    device->stop = true;
    host_cond_signal(&device->condition);
    host_mutex_unlock(&device->lock);
    host_thread_join(&device->worker_thread);
    host_cond_destroy(&device->condition);
    host_mutex_destroy(&device->lock);
}

void rtc_device_attach_interrupt_controller(RtcDevice_t *device, InterruptController_t *controller) {
    if (device == NULL) {
        return;
    }
    host_mutex_lock(&device->lock);
    device->interrupt_controller = controller;
    host_mutex_unlock(&device->lock);
}

void rtc_device_step(RtcDevice_t *device) {
    if (device == NULL) {
        return;
    }
    host_mutex_lock(&device->lock);
    bool fired = rtc_sync_locked(device);
    InterruptController_t *controller = rtc_take_irq_target_locked(device, fired);
    host_mutex_unlock(&device->lock);
    if (controller != NULL) {
        intc_raise(controller, INTC_LINE_RTC);
    }
}

void rtc_device_set_time_source(
    RtcDevice_t *device,
    RtcCounterFunction counter,
    RtcFrequencyFunction frequency,
    void *context
) {
    if (device == NULL || counter == NULL || frequency == NULL) {
        return;
    }
    host_mutex_lock(&device->lock);
    bool fired = rtc_sync_locked(device);
    uint64_t seconds = 0;
    uint64_t fraction = 0;
    rtc_now_locked(device, &seconds, &fraction);
    device->base_seconds = seconds;
    device->fraction_ns = fraction;
    device->counter = counter;
    device->frequency = frequency;
    device->time_context = context;
    device->anchor_counter = counter(context);
    device->last_seconds = seconds;
    device->in_match = seconds == device->match_value;
    host_cond_signal(&device->condition);
    InterruptController_t *controller = rtc_take_irq_target_locked(device, fired);
    host_mutex_unlock(&device->lock);
    if (controller != NULL) {
        intc_raise(controller, INTC_LINE_RTC);
    }
}

MMIODevice_t rtc_device_mmio(RtcDevice_t *device) {
    MMIODevice_t mmio;
    mmio.offset = MMIO_RTC_OFFSET;
    mmio.size = MMIO_DEVICE_WINDOW;
    mmio.context = device;
    mmio.read = rtc_mmio_read;
    mmio.write = rtc_mmio_write;
    return mmio;
}
