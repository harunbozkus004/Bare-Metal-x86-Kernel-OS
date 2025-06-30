#include "sched/spinlock.h"
#include "core/panic.h"
#include "sched/thread.h"

void Spinlock::acquire_flag() {
    Thread* me = current_thread_or_null();
    if (locked_ && holder_ == me && me)
        panic("spinlock '%s': recursive acquire by thread %d", name_, me->tid);
    uint32_t spins = 0;
    while (__atomic_exchange_n(&locked_, 1u, __ATOMIC_ACQUIRE)) {
        // Test-and-test-and-set: spin on a plain read to avoid bus locking.
        while (locked_) {
            cpu_relax();
            // With interrupts off on a single CPU nobody can release the
            // lock; spinning this long means a deadlock.
            if (++spins > 200000000u) panic("spinlock '%s': deadlock", name_);
        }
    }
    holder_ = me;
}

void Spinlock::lock() {
    uint32_t flags = irq_save();
    acquire_flag();
    saved_flags_ = flags;
}

bool Spinlock::try_lock() {
    uint32_t flags = irq_save();
    if (__atomic_exchange_n(&locked_, 1u, __ATOMIC_ACQUIRE)) {
        irq_restore(flags);
        return false;
    }
    holder_ = current_thread_or_null();
    saved_flags_ = flags;
    return true;
}

void Spinlock::unlock() {
    if (!locked_) panic("spinlock '%s': unlock of unlocked lock", name_);
    uint32_t flags = saved_flags_;
    holder_ = nullptr;
    __atomic_store_n(&locked_, 0u, __ATOMIC_RELEASE);
    irq_restore(flags);
}

bool Spinlock::held_by_current() const { return locked_ && holder_ == current_thread_or_null(); }

uint32_t Spinlock::release_keep_irqs_off() {
    uint32_t flags = saved_flags_;
    holder_ = nullptr;
    __atomic_store_n(&locked_, 0u, __ATOMIC_RELEASE);
    return flags;
}

void Spinlock::reacquire_irqs_off(uint32_t saved_flags) {
    acquire_flag();
    saved_flags_ = saved_flags;
}
