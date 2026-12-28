// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#ifndef RTC_H
#define RTC_H

#include <stdint.h>
#include <stdbool.h>
#include "../Image/host_platform.h"
#include "./mmio.h"
#include "./interrupt_controller.h"

#define RTC_MMIO_REGISTER_DR 0x00ULL
#define RTC_MMIO_REGISTER_MR 0x08ULL
#define RTC_MMIO_REGISTER_LR 0x10ULL
#define RTC_MMIO_REGISTER_CR 0x18ULL
#define RTC_MMIO_REGISTER_IMSC 0x20ULL
#define RTC_MMIO_REGISTER_RIS 0x28ULL
#define RTC_MMIO_REGISTER_MIS 0x30ULL
#define RTC_MMIO_REGISTER_ICR 0x38ULL

#define RTC_CR_ENABLE (1ULL << 0)
#define RTC_IMSC_MATCH (1ULL << 0)
#define RTC_RIS_MATCH (1ULL << 0)
#define RTC_MIS_MATCH (1ULL << 0)
#define RTC_ICR_MATCH (1ULL << 0)

typedef int64_t (*RtcCounterFunction)(void *context);
typedef int64_t (*RtcFrequencyFunction)(void *context);

struct RtcDevice {
    host_mutex_t lock;
    host_cond_t condition;
    host_thread_t worker_thread;
    bool stop;

    RtcCounterFunction counter;
    RtcFrequencyFunction frequency;
    void *time_context;

    uint64_t base_seconds;
    uint64_t fraction_ns;
    int64_t anchor_counter;
    bool enabled;
    uint64_t last_seconds;

    uint64_t match_value;
    bool in_match;
    uint64_t raw_status;
    uint64_t interrupt_mask;

    InterruptController_t *interrupt_controller;
};
typedef struct RtcDevice RtcDevice_t;

bool rtc_device_init(RtcDevice_t *device);
void rtc_device_destroy(RtcDevice_t *device);
void rtc_device_attach_interrupt_controller(RtcDevice_t *device, InterruptController_t *controller);
MMIODevice_t rtc_device_mmio(RtcDevice_t *device);
void rtc_device_step(RtcDevice_t *device);
void rtc_device_set_time_source(
    RtcDevice_t *device,
    RtcCounterFunction counter,
    RtcFrequencyFunction frequency,
    void *context
);

#endif
