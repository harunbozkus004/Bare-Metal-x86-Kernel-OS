#pragma once
#include "sched/sync.h"

// Kernel synchronization objects exposed to user programs through handles
// (SYS_SEM_* / SYS_MUTEX_*).  Reference counted so that closing a handle
// while another thread is blocked on it cannot free the object under it.
struct KObject {
    enum class Type { Semaphore, Mutex };
    explicit KObject(Type t) : type(t) {}
    virtual ~KObject() = default;
    void ref() { __atomic_add_fetch(&refs, 1, __ATOMIC_SEQ_CST); }
    void unref() {
        if (__atomic_sub_fetch(&refs, 1, __ATOMIC_SEQ_CST) == 0) delete this;
    }
    Type type;
    int refs = 1;
};

struct KSemaphore : KObject {
    explicit KSemaphore(int initial) : KObject(Type::Semaphore), sem(initial, "user.sem") {}
    Semaphore sem;
};

struct KMutex : KObject {
    KMutex() : KObject(Type::Mutex) {}
    Mutex mutex{"user.mutex"};
};
