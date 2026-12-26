#include "./rtc_time.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static int failures = 0;

static void test_check(bool condition, const char *description) {
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        failures++;
    }
}

static bool check_time(
    uint64_t seconds,
    int year,
    int month,
    int day,
    int hour,
    int minute,
    int second,
    int weekday
) {
    WindCivilTime_t time;
    wind_rtc_secs_to_civil(seconds, &time);
    if (time.year != year || time.month != month || time.day != day
        || time.hour != hour || time.minute != minute || time.second != second
        || time.weekday != weekday) {
        return false;
    }
    return wind_rtc_civil_to_secs(&time) == seconds;
}

int main(void) {
    test_check(check_time(0, 1970, 1, 1, 0, 0, 0, 4), "epoch converts to 1970-01-01 Thursday");
    test_check(check_time(951782400ULL, 2000, 2, 29, 0, 0, 0, 2), "leap day 2000-02-29");
    test_check(check_time(1000000000ULL, 2001, 9, 9, 1, 46, 40, 0), "epoch 1000000000 converts correctly");
    test_check(check_time(1700000000ULL, 2023, 11, 14, 22, 13, 20, 2), "epoch 1700000000 converts correctly");
    test_check(check_time(2147483647ULL, 2038, 1, 19, 3, 14, 7, 2), "2038 boundary converts correctly");
    test_check(check_time(4102444800ULL, 2100, 1, 1, 0, 0, 0, 5), "non-leap century 2100");
    test_check(check_time(253402300799ULL, 9999, 12, 31, 23, 59, 59, 5), "far future date converts correctly");
    test_check(check_time(86399ULL, 1970, 1, 1, 23, 59, 59, 4), "last second of day");
    int roundtrip_failures = 0;
    for (uint64_t seconds = 0; seconds < 100ULL * 365ULL * 24ULL * 3600ULL; seconds += 86400ULL * 37ULL + 13ULL) {
        WindCivilTime_t time;
        wind_rtc_secs_to_civil(seconds, &time);
        if (wind_rtc_civil_to_secs(&time) != seconds) {
            roundtrip_failures++;
        }
    }
    test_check(roundtrip_failures == 0, "civil conversion round-trips across a century of samples");
    if (failures != 0) {
        fprintf(stderr, "rtc_time_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("rtc_time_test: all tests passed\n");
    return 0;
}
