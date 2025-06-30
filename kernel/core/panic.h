#pragma once
#include "lib/types.h"

struct InterruptFrame;

[[noreturn]] void panic(const char* fmt, ...) PRINTF_FMT(1, 2);
[[noreturn]] void panic_frame(const InterruptFrame* f, const char* fmt, ...) PRINTF_FMT(2, 3);
// For contexts where kernel state may be unusable (double fault task).
[[noreturn]] void panic_raw(const char* fmt, ...) PRINTF_FMT(1, 2);

void print_backtrace(uint32_t ebp, int max_frames = 16);

#define ASSERT(cond)                                                                  \
    do {                                                                              \
        if (unlikely(!(cond))) panic("assertion failed: %s (%s:%d)", #cond, __FILE__, __LINE__); \
    } while (0)
