#include "arch/pit.h"
#include "arch/cpu.h"
#include "arch/interrupts.h"
#include "arch/io.h"
#include "sched/scheduler.h"

namespace {

constexpr uint32_t PIT_FREQUENCY = 1193182;
volatile uint64_t ticks = 0;
uint32_t hz_ = TIMER_HZ;

void timer_irq(InterruptFrame* frame) {
    ticks = ticks + 1;
    sched_timer_tick(frame->from_user());
}

}  // namespace

void pit_init(uint32_t hz) {
    hz_ = hz;
    uint32_t divisor = PIT_FREQUENCY / hz;
    outb(0x43, 0x34);  // channel 0, lobyte/hibyte, mode 2 (rate generator)
    outb(0x40, divisor & 0xFF);
    outb(0x40, (divisor >> 8) & 0xFF);
    irq_install_handler(IRQ_TIMER, timer_irq);
}

uint64_t timer_ticks() {
    // 64-bit reads are not atomic on i386; retry if the IRQ raced us.
    uint64_t a, b;
    do {
        a = ticks;
        b = ticks;
    } while (a != b);
    return a;
}

uint64_t timer_ms() { return timer_ticks() * 1000 / hz_; }

void timer_busy_wait_ms(uint32_t ms) {
    uint64_t end = timer_ms() + ms;
    while (timer_ms() < end) cpu_relax();
}
