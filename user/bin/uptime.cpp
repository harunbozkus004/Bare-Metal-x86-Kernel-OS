#include "libc.h"

int main(int, char**) {
    uint32_t ms = uptime_ms(), s = ms / 1000;
    printf("up %u:%02u:%02u.%03u\n", s / 3600, (s / 60) % 60, s % 60, ms % 1000);
    return 0;
}
