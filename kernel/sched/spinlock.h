#pragma once
#include "arch/cpu.h"

struct Thread;

// Busy-waiting lock built on an atomic exchange.
//
// This kernel runs on a single CPU, where the only source of concurrency is
// interrupts (and preemption triggered by them).  lock() therefore disables
// interrupts first and remembers the previous IF state; unlock() restores it.
// The atomic flag still matters: it catches recursive locking and deadlocks
// and keeps the primitive correct if more CPUs were ever brought up.
class Spinlock {
public:
    constexpr explicit Spinlock(const char* name = "spinlock") : name_(name) {}
    Spinlock(const Spinlock&) = delete;
    Spinlock& operator=(const Spinlock&) = delete;

    void lock();
    void unlock();
    bool try_lock();
    bool is_locked() const { return locked_ != 0; }
    bool held_by_current() const;
    const char* name() const { return name_; }

    // Raw operations used by wait queues: drop / retake the flag while
    // leaving interrupts disabled.  saved_flags is carried across.
    uint32_t release_keep_irqs_off();
    void reacquire_irqs_off(uint32_t saved_flags);

private:
    void acquire_flag();

    volatile uint32_t locked_ = 0;
    uint32_t saved_flags_ = 0;
    Thread* holder_ = nullptr;
    const char* name_;
};

class SpinlockGuard {
public:
    explicit SpinlockGuard(Spinlock& l) : lock_(l) { lock_.lock(); }
    ~SpinlockGuard() { lock_.unlock(); }
    SpinlockGuard(const SpinlockGuard&) = delete;
    SpinlockGuard& operator=(const SpinlockGuard&) = delete;

private:
    Spinlock& lock_;
};

// Plain interrupt-disable guard (for code touching per-CPU scheduler state).
class IrqGuard {
public:
    IrqGuard() : flags_(irq_save()) {}
    ~IrqGuard() { irq_restore(flags_); }
    IrqGuard(const IrqGuard&) = delete;
    IrqGuard& operator=(const IrqGuard&) = delete;

private:
    uint32_t flags_;
};
