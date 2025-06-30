#pragma once
#include "lib/list.h"
#include "sched/spinlock.h"

struct Thread;

// A queue of blocked threads.  The caller protects it with its own spinlock
// (the one passed to wait()), which is released while the thread sleeps and
// re-acquired before wait() returns -- the classic "sleep/wakeup with a
// condition lock" pattern that prevents lost wakeups.
class WaitQueue {
public:
    constexpr WaitQueue() = default;

    // Blocks the current thread.  Returns false if an interruptible wait was
    // cut short because the thread was killed.
    bool wait(Spinlock& lock, bool interruptible = false);
    // Like wait(), but gives up after timeout_ms; returns false on timeout.
    bool wait_timeout(Spinlock& lock, uint32_t timeout_ms);

    // Wake the oldest waiter / every waiter.  Interrupts must be disabled
    // (normally by holding the owner's spinlock); safe from IRQ handlers.
    Thread* wake_one();
    int wake_all();
    bool empty() const { return waiters_.empty(); }
    size_t size() const { return waiters_.size(); }

    // Remove a specific thread (used when killing a blocked thread).
    void remove(Thread* t);

private:
    RawList waiters_;
};
