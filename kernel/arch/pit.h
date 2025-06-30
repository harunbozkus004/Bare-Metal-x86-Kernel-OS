#pragma once
#include "lib/types.h"

constexpr uint32_t TIMER_HZ = 1000;

// 8253/8254 programmable interval timer, channel 0 -> IRQ 0.
void pit_init(uint32_t hz);
uint64_t timer_ticks(); // ticks since boot
uint64_t timer_ms(); // milliseconds since boot
void timer_busy_wait_ms(uint32_t ms);
