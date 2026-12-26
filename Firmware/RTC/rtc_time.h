#ifndef WIND_RTC_TIME_H
#define WIND_RTC_TIME_H

#include <stdint.h>

struct WindCivilTime {
    int year;
    int month;
    int day;
    int hour;
    int minute;
    int second;
    int weekday;
};
typedef struct WindCivilTime WindCivilTime_t;

void wind_rtc_secs_to_civil(uint64_t seconds, WindCivilTime_t *time);
uint64_t wind_rtc_civil_to_secs(const WindCivilTime_t *time);

#endif
