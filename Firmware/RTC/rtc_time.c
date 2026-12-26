#include "./rtc_time.h"

void wind_rtc_secs_to_civil(uint64_t seconds, WindCivilTime_t *time) {
    uint64_t days = seconds / 86400ULL;
    uint64_t remainder = seconds % 86400ULL;
    time->hour = (int)(remainder / 3600ULL);
    remainder %= 3600ULL;
    time->minute = (int)(remainder / 60ULL);
    time->second = (int)(remainder % 60ULL);
    time->weekday = (int)((days + 4ULL) % 7ULL);

    uint64_t z = days + 719468ULL;
    uint64_t era = z / 146097ULL;
    uint64_t doe = z - era * 146097ULL;
    uint64_t yoe = (doe - doe / 1460ULL + doe / 36524ULL - doe / 146096ULL) / 365ULL;
    uint64_t year = yoe + era * 400ULL;
    uint64_t doy = doe - (365ULL * yoe + yoe / 4ULL - yoe / 100ULL);
    uint64_t mp = (5ULL * doy + 2ULL) / 153ULL;
    uint64_t day = doy - (153ULL * mp + 2ULL) / 5ULL + 1ULL;
    uint64_t month = mp < 10ULL ? mp + 3ULL : mp - 9ULL;
    if (month <= 2ULL) {
        year++;
    }
    time->year = (int)year;
    time->month = (int)month;
    time->day = (int)day;
}

static uint64_t wind_days_from_civil(int year, int month, int day) {
    int64_t y = (int64_t)year;
    int64_t m = (int64_t)month;
    int64_t d = (int64_t)day;
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (uint64_t)(era * 146097 + doe - 719468);
}

uint64_t wind_rtc_civil_to_secs(const WindCivilTime_t *time) {
    uint64_t days = wind_days_from_civil(time->year, time->month, time->day);
    return days * 86400ULL
        + (uint64_t)time->hour * 3600ULL
        + (uint64_t)time->minute * 60ULL
        + (uint64_t)time->second;
}
