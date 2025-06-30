#include "drivers/rtc.h"
#include "arch/cpu.h"
#include "arch/io.h"
#include "arch/pit.h"
#include "lib/printf.h"

namespace {

uint32_t boot_time = 0;
uint64_t boot_ms = 0;

uint8_t cmos(uint8_t reg) {
    outb(0x70, reg);
    return inb(0x71);
}

bool is_leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
const int days_in_month[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

}  // namespace

void rtc_init() {
    uint32_t flags = irq_save();
    while (cmos(0x0A) & 0x80) {}  // wait while an update is in progress
    int sec = cmos(0x00), min = cmos(0x02), hour = cmos(0x04);
    int day = cmos(0x07), mon = cmos(0x08), year = cmos(0x09);
    uint8_t status_b = cmos(0x0B);
    irq_restore(flags);
    if (!(status_b & 0x04)) {  // BCD -> binary
        auto bcd = [](int v) { return (v & 0x0F) + (v >> 4) * 10; };
        sec = bcd(sec);
        min = bcd(min);
        hour = bcd(hour & 0x7F) | (hour & 0x80);
        day = bcd(day);
        mon = bcd(mon);
        year = bcd(year);
    }
    if (!(status_b & 0x02) && (hour & 0x80)) hour = ((hour & 0x7F) + 12) % 24;
    year += 2000;

    uint32_t days = 0;
    for (int y = 1970; y < year; y++) days += is_leap(y) ? 366 : 365;
    for (int m = 1; m < mon; m++) days += days_in_month[m - 1] + (m == 2 && is_leap(year));
    days += day - 1;
    boot_time = days * 86400 + hour * 3600 + min * 60 + sec;
    boot_ms = timer_ms();
    DateTime dt = unix_to_datetime(boot_time);
    klog("rtc", "%04d-%02d-%02d %02d:%02d:%02d UTC", dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);
}

uint32_t time_now() { return boot_time + (uint32_t)((timer_ms() - boot_ms) / 1000); }

DateTime unix_to_datetime(uint32_t t) {
    DateTime d{};
    d.second = t % 60;
    d.minute = (t / 60) % 60;
    d.hour = (t / 3600) % 24;
    uint32_t days = t / 86400;
    int y = 1970;
    while (days >= (uint32_t)(is_leap(y) ? 366 : 365)) days -= is_leap(y++) ? 366 : 365;
    int m = 0;
    while (true) {
        uint32_t dim = days_in_month[m] + (m == 1 && is_leap(y));
        if (days < dim) break;
        days -= dim;
        m++;
    }
    d.year = y;
    d.month = m + 1;
    d.day = (int)days + 1;
    return d;
}
