#pragma once
#include "lib/types.h"

// CMOS real-time clock, read once at boot; afterwards wall-clock time is
// boot time + PIT uptime.
void rtc_init();
uint32_t time_now();  // seconds since 1970-01-01 UTC

struct DateTime {
    int year, month, day, hour, minute, second;
};
DateTime unix_to_datetime(uint32_t t);
