#ifndef WIND_RTC_H
#define WIND_RTC_H

#include <stdint.h>

uint64_t wind_rtc_get_dr(void);
uint64_t wind_rtc_now(void);
void wind_rtc_set_lr(uint64_t seconds);
uint64_t wind_rtc_get_mr(void);
void wind_rtc_set_mr(uint64_t value);
uint64_t wind_rtc_get_cr(void);
void wind_rtc_set_enabled(uint64_t enabled);
uint64_t wind_rtc_get_imsc(void);
void wind_rtc_set_imsc(uint64_t mask);
uint64_t wind_rtc_get_ris(void);
uint64_t wind_rtc_get_mis(void);
void wind_rtc_clear_ris(void);
void wind_rtc_init(void);
void wind_rtc_set_alarm(uint64_t seconds);
void wind_rtc_disable_alarm(void);
uint64_t wind_rtc_wait_match(void);

#endif
