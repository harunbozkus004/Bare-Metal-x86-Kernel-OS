#pragma once
#include "lib/types.h"

struct Thread;

// Preemptive round-robin scheduler for a single CPU.
//
// The PIT fires every millisecond; when the running thread has used up its
// time slice the timer handler sets need_resched and the interrupt return
// path calls schedule(), which picks the next ready thread and switches to it
// with context_switch().  Threads also give up the CPU voluntarily when they
// block, sleep, yield or exit.
void sched_init();  // turns the boot flow into thread "kmain", creates idle
void schedule();
void sched_make_ready(Thread* t);
void sched_timer_tick(bool from_user);
bool sched_need_resched();
void sched_add_sleeper(Thread* t);
void sched_remove_sleeper(Thread* t);

struct SchedStats {
    uint64_t context_switches;
    uint64_t idle_ticks;
    uint64_t total_ticks;
    uint32_t threads;
    uint32_t ready;
};
SchedStats sched_stats();

// Iterate over every thread (interrupts are disabled during the walk).
void sched_for_each_thread(void (*fn)(Thread*, void*), void* ctx);
Thread* sched_find_thread(int tid);

// Exposed to the context switch trampolines in interrupts.S.
extern "C" void thread_bootstrap();
extern "C" [[noreturn]] void thread_run_entry();
