#include "sched/sync.h"
#include "arch/interrupts.h"
#include "arch/pit.h"
#include "core/panic.h"
#include "sched/scheduler.h"
#include "sched/thread.h"

namespace {
using SchedList = IntrusiveList<Thread, &Thread::sched_node>;
}

// WaitQueue

bool WaitQueue::wait(Spinlock& lock, bool interruptible) {
    Thread* me = current_thread();
    if (in_interrupt()) panic("WaitQueue::wait called from an interrupt handler");
    ASSERT(lock.held_by_current());
    if (interruptible && me->killed) return false;
    me->state = ThreadState::Blocked;
    me->blocked_on = this;
    me->interruptible = interruptible;
    me->wait_interrupted = false;
    waiters_.push_back(&me->sched_node);
    // Drop the condition lock but keep interrupts off until we are switched
    // out, so a wakeup cannot slip in between.
    uint32_t flags = lock.release_keep_irqs_off();
    schedule();
    lock.reacquire_irqs_off(flags);
    return !me->wait_interrupted;
}

bool WaitQueue::wait_timeout(Spinlock& lock, uint32_t timeout_ms) {
    Thread* me = current_thread();
    if (in_interrupt()) panic("WaitQueue::wait_timeout called from an interrupt handler");
    me->state = ThreadState::Blocked;
    me->blocked_on = this;
    me->interruptible = false;
    me->wait_interrupted = false;
    me->wait_timed_out = false;
    waiters_.push_back(&me->sched_node);
    me->wake_tick = timer_ticks() + max<uint64_t>(1, (uint64_t)timeout_ms * TIMER_HZ / 1000);
    sched_add_sleeper(me);
    uint32_t flags = lock.release_keep_irqs_off();
    schedule();
    lock.reacquire_irqs_off(flags);
    return !me->wait_timed_out;
}

Thread* WaitQueue::wake_one() {
    IrqGuard g;
    ListNode* n = waiters_.pop_front();
    if (!n) return nullptr;
    Thread* t = SchedList::owner(n);
    t->blocked_on = nullptr;
    if (t->sleep_node.linked) sched_remove_sleeper(t);  // cancel a pending timeout
    sched_make_ready(t);
    return t;
}

int WaitQueue::wake_all() {
    IrqGuard g;
    int n = 0;
    while (wake_one()) n++;
    return n;
}

void WaitQueue::remove(Thread* t) {
    IrqGuard g;
    waiters_.remove(&t->sched_node);
    t->blocked_on = nullptr;
}

// Mutex

bool Mutex::lock_impl(bool interruptible) {
    Thread* me = current_thread();
    guard_.lock();
    if (owner_ == nullptr) {
        owner_ = me;
        guard_.unlock();
        return true;
    }
    if (owner_ == me) panic("mutex '%s': recursive lock by thread %d", name_, me->tid);
    // unlock() transfers ownership to us before waking us up.
    while (owner_ != me) {
        if (!waiters_.wait(guard_, interruptible)) {
            guard_.unlock();
            return false;
        }
    }
    guard_.unlock();
    return true;
}

void Mutex::lock() { lock_impl(false); }
bool Mutex::lock_interruptible() { return lock_impl(true); }

bool Mutex::try_lock() {
    SpinlockGuard g(guard_);
    if (owner_) return false;
    owner_ = current_thread();
    return true;
}

void Mutex::unlock() {
    guard_.lock();
    if (owner_ != current_thread())
        panic("mutex '%s': unlocked by thread %d, which does not own it", name_, current_thread()->tid);
    owner_ = waiters_.wake_one();  // hand-off (may be nullptr)
    guard_.unlock();
}

bool Mutex::held_by_current() const { return owner_ == current_thread_or_null(); }

// Semaphore

void Semaphore::wait() {
    guard_.lock();
    if (count_ > 0) count_--;
    else waiters_.wait(guard_);  // post() hands its unit directly to us
    guard_.unlock();
}

bool Semaphore::wait_interruptible() {
    guard_.lock();
    bool ok = true;
    if (count_ > 0) count_--;
    else ok = waiters_.wait(guard_, true);
    guard_.unlock();
    return ok;
}

bool Semaphore::wait_timeout(uint32_t ms) {
    guard_.lock();
    bool ok = true;
    if (count_ > 0) count_--;
    else ok = waiters_.wait_timeout(guard_, ms);
    guard_.unlock();
    return ok;
}

bool Semaphore::try_wait() {
    SpinlockGuard g(guard_);
    if (count_ == 0) return false;
    count_--;
    return true;
}

void Semaphore::post() {
    SpinlockGuard g(guard_);
    if (!waiters_.wake_one()) count_++;
}

void Semaphore::reset(int value) {
    SpinlockGuard g(guard_);
    count_ = value;
}

// CondVar

void CondVar::wait(Mutex& m) {
    guard_.lock();
    m.unlock();  // released while guard_ is held, so a signal can't be missed
    waiters_.wait(guard_);
    guard_.unlock();
    m.lock();
}

bool CondVar::wait_interruptible(Mutex& m) {
    guard_.lock();
    m.unlock();
    bool ok = waiters_.wait(guard_, true);
    guard_.unlock();
    m.lock();
    return ok;
}

void CondVar::signal() {
    SpinlockGuard g(guard_);
    waiters_.wake_one();
}

void CondVar::broadcast() {
    SpinlockGuard g(guard_);
    waiters_.wake_all();
}
