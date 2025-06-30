#pragma once
#include "sched/spinlock.h"
#include "sched/waitqueue.h"

struct Thread;

// Sleeping mutual-exclusion lock.  Contended lockers block on a wait queue
// instead of spinning; unlock() hands ownership directly to the oldest waiter
// (FIFO), so waiters cannot be starved by threads that barge in.
class Mutex {
public:
    constexpr explicit Mutex(const char* name = "mutex") : name_(name) {}
    Mutex(const Mutex&) = delete;
    Mutex& operator=(const Mutex&) = delete;

    void lock();
    // Returns false if the thread was killed while waiting.
    bool lock_interruptible();
    bool try_lock();
    void unlock();
    bool held_by_current() const;
    Thread* owner() const { return owner_; }
    const char* name() const { return name_; }

private:
    bool lock_impl(bool interruptible);

    Spinlock guard_{"mutex.guard"};
    Thread* owner_ = nullptr;
    WaitQueue waiters_;
    const char* name_;
};

// Counting semaphore (Dijkstra P/V).  post() never blocks and may be called
// from interrupt handlers, which makes it the bridge between device IRQs and
// waiting threads (e.g. the ATA driver).
class Semaphore {
public:
    constexpr explicit Semaphore(int initial = 0, const char* name = "semaphore")
        : count_(initial), name_(name) {}
    Semaphore(const Semaphore&) = delete;
    Semaphore& operator=(const Semaphore&) = delete;

    void wait();
    bool wait_interruptible();
    bool wait_timeout(uint32_t ms);  // false on timeout
    bool try_wait();
    void post();
    int value() const { return count_; }
    void reset(int value);
    const char* name() const { return name_; }

private:
    Spinlock guard_{"sem.guard"};
    int count_;
    WaitQueue waiters_;
    const char* name_;
};

// Condition variable used together with a Mutex (Mesa semantics: re-check
// the predicate in a loop after wait() returns).
class CondVar {
public:
    constexpr CondVar() = default;
    void wait(Mutex& m);
    bool wait_interruptible(Mutex& m);
    void signal();
    void broadcast();

private:
    Spinlock guard_{"cv.guard"};
    WaitQueue waiters_;
};

class MutexGuard {
public:
    explicit MutexGuard(Mutex& m) : m_(m) { m_.lock(); }
    ~MutexGuard() { m_.unlock(); }
    MutexGuard(const MutexGuard&) = delete;
    MutexGuard& operator=(const MutexGuard&) = delete;

private:
    Mutex& m_;
};
