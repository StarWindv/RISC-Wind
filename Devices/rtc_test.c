// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./rtc.h"
#include "./mmio.h"

#include <stdio.h>
#include <string.h>
#include "../Image/host_platform.h"

static int failures = 0;

static void test_check(bool condition, const char *description) {
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        failures++;
    }
}

struct FakeTime {
    int64_t counter;
    int64_t frequency;
};

static int64_t fake_counter(void *context) {
    return ((struct FakeTime *)context)->counter;
}

static int64_t fake_frequency(void *context) {
    return ((struct FakeTime *)context)->frequency;
}

static void advance(struct FakeTime *time, uint64_t nanoseconds) {
    time->counter += (int64_t)((uint64_t)nanoseconds * (uint64_t)time->frequency / 1000000000ULL);
}

static bool read_register(MMIOBus_t *bus, uint64_t offset, uint64_t *value) {
    return mmio_bus_read64(bus, MMIO_RTC_BASE + offset, value) == MMIO_RESULT_OK;
}

static bool write_register(MMIOBus_t *bus, uint64_t offset, uint64_t value) {
    return mmio_bus_write64(bus, MMIO_RTC_BASE + offset, value) == MMIO_RESULT_OK;
}

static bool read_dr(MMIOBus_t *bus, uint64_t *value) {
    return read_register(bus, RTC_MMIO_REGISTER_DR, value);
}

static bool read_pending(MMIOBus_t *bus, uint64_t *value) {
    return mmio_bus_read64(bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_PENDING, value) == MMIO_RESULT_OK;
}

static bool rtc_line_pending(MMIOBus_t *bus) {
    uint64_t pending = 0;
    return read_pending(bus, &pending) && (pending & (1ULL << INTC_LINE_RTC)) != 0;
}

static void clear_rtc_pending(MMIOBus_t *bus) {
    mmio_bus_write64(bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_CLEAR, 1ULL << INTC_LINE_RTC);
}

int main(void) {
    RtcDevice_t device;
    test_check(rtc_device_init(&device), "init rtc device");
    InterruptController_t controller;
    test_check(intc_init(&controller), "init intc");
    rtc_device_attach_interrupt_controller(&device, &controller);

    MMIOBus_t bus;
    mmio_bus_init(&bus);
    MMIODevice_t mmio = rtc_device_mmio(&device);
    MMIODevice_t intc_mmio_device = intc_mmio(&controller);
    test_check(
        mmio_bus_register(&bus, &mmio) && mmio_bus_register(&bus, &intc_mmio_device),
        "register rtc and intc mmio"
    );

    uint64_t value = 0;
    test_check(
        read_register(&bus, RTC_MMIO_REGISTER_CR, &value) && value == RTC_CR_ENABLE,
        "rtc enabled after init"
    );

    struct FakeTime time;
    time.counter = 1000;
    time.frequency = 1000000000LL;
    rtc_device_set_time_source(&device, fake_counter, fake_frequency, &time);

    test_check(
        write_register(&bus, RTC_MMIO_REGISTER_LR, 1000000ULL)
            && read_dr(&bus, &value) && value == 1000000ULL,
        "LR loads seconds and DR reads it"
    );
    advance(&time, 500000000ULL);
    test_check(read_dr(&bus, &value) && value == 1000000ULL, "DR unchanged before full second");
    advance(&time, 500000000ULL);
    test_check(read_dr(&bus, &value) && value == 1000001ULL, "DR advances at second boundary");

    write_register(&bus, RTC_MMIO_REGISTER_LR, 2000ULL);
    advance(&time, 700000000ULL);
    write_register(&bus, RTC_MMIO_REGISTER_LR, 5000ULL);
    advance(&time, 700000000ULL);
    test_check(read_dr(&bus, &value) && value == 5000ULL, "LR jump resets sub-second phase");
    advance(&time, 300000000ULL);
    test_check(read_dr(&bus, &value) && value == 5001ULL, "next second occurs one second after LR write");

    write_register(&bus, RTC_MMIO_REGISTER_CR, 0);
    advance(&time, 3000000000ULL);
    test_check(read_dr(&bus, &value) && value == 5001ULL, "disabled rtc freezes counter");
    advance(&time, 250000000ULL);
    write_register(&bus, RTC_MMIO_REGISTER_CR, RTC_CR_ENABLE);
    advance(&time, 700000000ULL);
    test_check(
        read_dr(&bus, &value) && value == 5001ULL,
        "re-enable resumes preserved sub-second phase"
    );
    advance(&time, 300000000ULL);
    test_check(
        read_dr(&bus, &value) && value == 5002ULL,
        "resumed phase reaches next second without duplicate"
    );

    advance(&time, 250000000ULL);
    write_register(&bus, RTC_MMIO_REGISTER_CR, 0);
    advance(&time, 5000000000ULL);
    test_check(read_dr(&bus, &value) && value == 5002ULL, "freeze latches non-zero sub-second remainder");
    write_register(&bus, RTC_MMIO_REGISTER_CR, RTC_CR_ENABLE);
    advance(&time, 500000000ULL);
    test_check(read_dr(&bus, &value) && value == 5002ULL, "resume keeps latched remainder");
    advance(&time, 250000000ULL);
    test_check(read_dr(&bus, &value) && value == 5003ULL, "latched remainder carries at the right time");

    write_register(&bus, RTC_MMIO_REGISTER_CR, 0);
    write_register(&bus, RTC_MMIO_REGISTER_LR, 7777ULL);
    advance(&time, 2000000000ULL);
    test_check(read_dr(&bus, &value) && value == 7777ULL, "LR write while disabled loads without advancing");
    write_register(&bus, RTC_MMIO_REGISTER_CR, RTC_CR_ENABLE);
    advance(&time, 1000000000ULL);
    test_check(read_dr(&bus, &value) && value == 7778ULL, "enabled count starts from loaded value");

    write_register(&bus, RTC_MMIO_REGISTER_LR, 6000ULL);
    write_register(&bus, RTC_MMIO_REGISTER_ICR, RTC_ICR_MATCH);
    clear_rtc_pending(&bus);
    write_register(&bus, RTC_MMIO_REGISTER_IMSC, 0);
    write_register(&bus, RTC_MMIO_REGISTER_MR, 6002ULL);
    advance(&time, 2000000000ULL);
    rtc_device_step(&device);
    uint64_t ris = 0;
    uint64_t mis = 0;
    test_check(
        read_register(&bus, RTC_MMIO_REGISTER_RIS, &ris) && ris == RTC_RIS_MATCH
            && read_register(&bus, RTC_MMIO_REGISTER_MIS, &mis) && mis == 0
            && !rtc_line_pending(&bus),
        "masked match sets RIS without MIS or INTC edge"
    );
    write_register(&bus, RTC_MMIO_REGISTER_IMSC, RTC_IMSC_MATCH);
    test_check(
        read_register(&bus, RTC_MMIO_REGISTER_MIS, &mis) && mis == RTC_MIS_MATCH
            && rtc_line_pending(&bus),
        "unmasking latched match raises MIS and INTC edge"
    );
    write_register(&bus, RTC_MMIO_REGISTER_ICR, RTC_ICR_MATCH);
    clear_rtc_pending(&bus);
    rtc_device_step(&device);
    test_check(
        read_register(&bus, RTC_MMIO_REGISTER_RIS, &ris) && ris == 0
            && read_register(&bus, RTC_MMIO_REGISTER_MIS, &mis) && mis == 0
            && !rtc_line_pending(&bus),
        "ICR clears RIS while equal and does not retrigger"
    );

    advance(&time, 1000000000ULL);
    clear_rtc_pending(&bus);
    write_register(&bus, RTC_MMIO_REGISTER_MR, 6005ULL);
    advance(&time, 2000000000ULL);
    rtc_device_step(&device);
    test_check(
        read_register(&bus, RTC_MMIO_REGISTER_RIS, &ris) && ris == RTC_RIS_MATCH
            && read_register(&bus, RTC_MMIO_REGISTER_MIS, &mis) && mis == RTC_MIS_MATCH
            && rtc_line_pending(&bus),
        "alarm sets RIS, MIS and INTC rtc line"
    );
    write_register(&bus, RTC_MMIO_REGISTER_ICR, RTC_ICR_MATCH);
    test_check(
        read_register(&bus, RTC_MMIO_REGISTER_RIS, &ris) && ris == 0,
        "ICR clears RIS while counter still equals MR"
    );
    rtc_device_step(&device);
    test_check(
        read_register(&bus, RTC_MMIO_REGISTER_RIS, &ris) && ris == 0,
        "match does not retrigger while still equal"
    );

    advance(&time, 1000000000ULL);
    clear_rtc_pending(&bus);
    write_register(&bus, RTC_MMIO_REGISTER_MR, 4000ULL);
    write_register(&bus, RTC_MMIO_REGISTER_ICR, RTC_ICR_MATCH);
    rtc_device_step(&device);
    test_check(
        read_register(&bus, RTC_MMIO_REGISTER_RIS, &ris) && ris == 0 && !rtc_line_pending(&bus),
        "MR below current DR does not trigger immediately"
    );
    advance(&time, 1000000000ULL);
    rtc_device_step(&device);
    test_check(
        read_register(&bus, RTC_MMIO_REGISTER_RIS, &ris) && ris == 0,
        "MR below current DR does not trigger on later increments"
    );

    uint64_t current_dr = 0;
    test_check(read_dr(&bus, &current_dr), "read current DR before MR write");
    write_register(&bus, RTC_MMIO_REGISTER_MR, current_dr);
    test_check(
        read_register(&bus, RTC_MMIO_REGISTER_RIS, &ris) && ris == RTC_RIS_MATCH
            && read_register(&bus, RTC_MMIO_REGISTER_MIS, &mis) && mis == RTC_MIS_MATCH
            && rtc_line_pending(&bus),
        "MR equal to current DR triggers immediately on write"
    );

    clear_rtc_pending(&bus);
    write_register(&bus, RTC_MMIO_REGISTER_ICR, RTC_ICR_MATCH);
    write_register(&bus, RTC_MMIO_REGISTER_MR, 7000ULL);
    write_register(&bus, RTC_MMIO_REGISTER_LR, 7010ULL);
    test_check(
        read_register(&bus, RTC_MMIO_REGISTER_RIS, &ris) && ris == 0 && !rtc_line_pending(&bus),
        "LR jump past MR does not trigger"
    );
    write_register(&bus, RTC_MMIO_REGISTER_LR, 7000ULL);
    test_check(
        read_register(&bus, RTC_MMIO_REGISTER_RIS, &ris) && ris == RTC_RIS_MATCH && rtc_line_pending(&bus),
        "LR landing on MR enters match state"
    );

    write_register(&bus, RTC_MMIO_REGISTER_ICR, RTC_ICR_MATCH);
    clear_rtc_pending(&bus);
    write_register(&bus, RTC_MMIO_REGISTER_MR, 0ULL);
    write_register(&bus, RTC_MMIO_REGISTER_LR, UINT64_MAX - 1ULL);
    test_check(
        read_register(&bus, RTC_MMIO_REGISTER_RIS, &ris) && ris == 0,
        "MR zero below current DR waits for wrap"
    );
    advance(&time, 1000000000ULL);
    rtc_device_step(&device);
    test_check(
        read_dr(&bus, &value) && value == UINT64_MAX
            && read_register(&bus, RTC_MMIO_REGISTER_RIS, &ris) && ris == 0,
        "DR reaches UINT64_MAX without match"
    );
    advance(&time, 1000000000ULL);
    rtc_device_step(&device);
    test_check(
        read_dr(&bus, &value) && value == 0ULL
            && read_register(&bus, RTC_MMIO_REGISTER_RIS, &ris) && ris == RTC_RIS_MATCH
            && rtc_line_pending(&bus),
        "64-bit wrap to MR triggers match"
    );

    test_check(
        mmio_bus_write64(&bus, MMIO_RTC_BASE + RTC_MMIO_REGISTER_DR, 1) == MMIO_RESULT_ERROR
            && mmio_bus_write64(&bus, MMIO_RTC_BASE + RTC_MMIO_REGISTER_RIS, 1) == MMIO_RESULT_ERROR
            && mmio_bus_write64(&bus, MMIO_RTC_BASE + RTC_MMIO_REGISTER_MIS, 1) == MMIO_RESULT_ERROR
            && mmio_bus_read64(&bus, MMIO_RTC_BASE + RTC_MMIO_REGISTER_LR, &value) == MMIO_RESULT_ERROR
            && mmio_bus_read64(&bus, MMIO_RTC_BASE + RTC_MMIO_REGISTER_ICR, &value) == MMIO_RESULT_ERROR
            && mmio_bus_read64(&bus, MMIO_RTC_BASE + 0x40ULL, &value) == MMIO_RESULT_ERROR
            && mmio_bus_write64(&bus, MMIO_RTC_BASE + 0x40ULL, 0) == MMIO_RESULT_ERROR,
        "rtc rejects reserved access directions and unknown offsets"
    );

    rtc_device_destroy(&device);

    RtcDevice_t real_device;
    InterruptController_t real_controller;
    MMIOBus_t real_bus;
    mmio_bus_init(&real_bus);
    MMIODevice_t real_rtc_mmio = rtc_device_mmio(&real_device);
    MMIODevice_t real_intc_mmio = intc_mmio(&real_controller);
    test_check(
        rtc_device_init(&real_device) && intc_init(&real_controller)
            && mmio_bus_register(&real_bus, &real_rtc_mmio)
            && mmio_bus_register(&real_bus, &real_intc_mmio),
        "init real-time rtc for alarm thread test"
    );
    rtc_device_attach_interrupt_controller(&real_device, &real_controller);
    mmio_bus_write64(&real_bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_CLEAR, 1ULL << INTC_LINE_RTC);
    mmio_bus_write64(&real_bus, MMIO_RTC_BASE + RTC_MMIO_REGISTER_LR, 1000000ULL);
    mmio_bus_write64(&real_bus, MMIO_RTC_BASE + RTC_MMIO_REGISTER_ICR, RTC_ICR_MATCH);
    mmio_bus_write64(&real_bus, MMIO_RTC_BASE + RTC_MMIO_REGISTER_MR, 1000001ULL);
    mmio_bus_write64(&real_bus, MMIO_RTC_BASE + RTC_MMIO_REGISTER_IMSC, RTC_IMSC_MATCH);
    bool alarm_fired = false;
    for (int attempt = 0; attempt < 400; attempt++) {
        if (rtc_line_pending(&real_bus)) {
            alarm_fired = true;
            break;
        }
        host_sleep_ms(10);
    }
    test_check(
        alarm_fired
            && mmio_bus_read64(&real_bus, MMIO_RTC_BASE + RTC_MMIO_REGISTER_RIS, &ris) == MMIO_RESULT_OK
            && ris == RTC_RIS_MATCH
            && mmio_bus_read64(&real_bus, MMIO_RTC_BASE + RTC_MMIO_REGISTER_MIS, &mis) == MMIO_RESULT_OK
            && mis == RTC_MIS_MATCH,
        "background alarm thread wakes and raises rtc interrupt"
    );
    rtc_device_destroy(&real_device);

    if (failures == 0) {
        printf("rtc_test: all tests passed\n");
        return 0;
    }
    printf("rtc_test: %d failure(s)\n", failures);
    return 1;
}
