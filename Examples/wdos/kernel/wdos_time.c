#include "wdos.h"
#include "../../../Firmware/RTC/wind_rtc.h"

static bool time_initialized;
static uint64_t current_second;
static uint64_t boundary_ticks;
static uint64_t clock_frequency;

static uint64_t wdos_clock_ticks(void) {
    uint64_t mmio_base = wdos_mmio_base();
    if (mmio_base == 0) {
        mmio_base = 0x10000000ULL;
    }
    return *(volatile uint64_t *)(uintptr_t)(mmio_base + 0x1010ULL);
}

static uint64_t wdos_clock_frequency(void) {
    uint64_t mmio_base = wdos_mmio_base();
    if (mmio_base == 0) {
        mmio_base = 0x10000000ULL;
    }
    uint64_t frequency = *(volatile uint64_t *)(uintptr_t)(mmio_base + 0x1000ULL);
    return frequency == 0 ? 1000000ULL : frequency;
}

void wdos_time_get(uint64_t *seconds, uint64_t *nanoseconds) {
    if (!time_initialized) {
        clock_frequency = wdos_clock_frequency();
        current_second = wind_rtc_get_dr();
        boundary_ticks = wdos_clock_ticks();
        time_initialized = true;
    }
    uint64_t ticks = wdos_clock_ticks();
    uint64_t rtc_second = wind_rtc_get_dr();
    if (rtc_second != current_second) {
        current_second = rtc_second;
        boundary_ticks = ticks;
    }
    uint64_t elapsed = ticks - boundary_ticks;
    if (elapsed >= clock_frequency) {
        elapsed = clock_frequency - 1;
    }
    *seconds = current_second;
    *nanoseconds = (elapsed * 1000000000ULL) / clock_frequency;
}

uint64_t wdos_time_seconds(void) {
    uint64_t seconds = 0;
    uint64_t nanoseconds = 0;
    wdos_time_get(&seconds, &nanoseconds);
    return seconds;
}

uint64_t wdos_time_adapter(void *context) {
    (void)context;
    return wdos_time_seconds();
}
