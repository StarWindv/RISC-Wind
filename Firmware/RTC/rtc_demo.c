#include <stdint.h>
#include "./wind_rtc.h"
#include "./rtc_time.h"

extern void wind_puts(const char *text);
extern void wind_putc(int character);
extern void wind_putdec(unsigned long value);

static volatile uint64_t *mmio_register(uint64_t offset) {
    uint64_t base = *(volatile uint64_t *)(uintptr_t)0x18ULL;
    if (base == 0) {
        base = 0x10000000ULL;
    }
    return (volatile uint64_t *)(uintptr_t)(base + 0x1000ULL + offset);
}

static uint64_t clock_ticks(void) {
    return *mmio_register(0x10ULL);
}

static uint64_t clock_frequency(void) {
    uint64_t frequency = *mmio_register(0x00ULL);
    return frequency == 0 ? 1000000ULL : frequency;
}

static void delay_milliseconds(uint64_t milliseconds) {
    uint64_t frequency = clock_frequency();
    uint64_t start = clock_ticks();
    uint64_t delta = (milliseconds * frequency + 999ULL) / 1000ULL;
    while (clock_ticks() - start < delta) {
    }
}

static void put_two_digits(int value) {
    wind_putc('0' + (value / 10) % 10);
    wind_putc('0' + value % 10);
}

static void print_civil(const WindCivilTime_t *time) {
    wind_putdec((unsigned long)time->year);
    wind_putc('-');
    put_two_digits(time->month);
    wind_putc('-');
    put_two_digits(time->day);
    wind_putc(' ');
    put_two_digits(time->hour);
    wind_putc(':');
    put_two_digits(time->minute);
    wind_putc(':');
    put_two_digits(time->second);
}

static void print_line(const char *label, uint64_t seconds) {
    WindCivilTime_t time;
    wind_rtc_secs_to_civil(seconds, &time);
    wind_puts(label);
    wind_putdec((unsigned long)seconds);
    wind_putc(' ');
    print_civil(&time);
    wind_putc('\n');
}

long entry(void) {
    wind_rtc_init();
    wind_puts("RTC DEMO\n");
    uint64_t now = wind_rtc_now();
    print_line("now: ", now);

    wind_rtc_set_lr(1000000000ULL);
    uint64_t loaded = wind_rtc_get_dr();
    print_line("loaded: ", loaded);

    wind_rtc_set_enabled(0);
    delay_milliseconds(120);
    uint64_t frozen = wind_rtc_get_dr();
    print_line("frozen: ", frozen);
    wind_rtc_set_enabled(1);

    wind_rtc_set_alarm(1000000001ULL);
    uint64_t alarm = wind_rtc_wait_match();
    print_line("alarm: ", alarm);

    WindCivilTime_t roundtrip;
    wind_rtc_secs_to_civil(alarm, &roundtrip);
    uint64_t converted = wind_rtc_civil_to_secs(&roundtrip);
    wind_puts("roundtrip: ");
    wind_putdec((unsigned long)converted);
    wind_putc('\n');
    wind_puts("RTC DONE\n");
    return 0;
}
