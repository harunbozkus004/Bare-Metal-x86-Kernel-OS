// spin [label] [seconds]: CPU-bound loop that never yields.  Run two at once
// ("spin A & spin B") to watch the timer preempt them.
#include "libc.h"

int main(int argc, char** argv) {
    const char* label = argc > 1 ? argv[1] : "*";
    uint32_t seconds = argc > 2 ? (uint32_t)atoi(argv[2]) : 3;
    uint32_t start = uptime_ms(), end = start + seconds * 1000, next = start;
    uint64_t loops = 0;
    for (;;) {
        // Pure computation; only check the clock every 64K iterations.
        for (volatile uint32_t i = 0; i < 65536; i = i + 1) {}
        loops += 65536;
        uint32_t now = uptime_ms();
        if (now >= end) break;
        if (now >= next) {
            write(1, label, strlen(label));
            next = now + 100;
        }
    }
    printf("\n[%s] done: %u thousand iterations in %u ms\n", label, (uint32_t)(loops / 1000), uptime_ms() - start);
    return 0;
}
