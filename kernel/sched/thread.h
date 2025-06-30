#pragma once
#include "lib/list.h"
#include "lib/types.h"
#include "sched/waitqueue.h"

struct Process;

enum class ThreadState : uint8_t { New, Ready, Running, Blocked, Sleeping, Zombie };
const char* thread_state_name(ThreadState s);

using ThreadEntry = void (*)(void*);

constexpr size_t KERNEL_STACK_SIZE = 16 * 1024;
constexpr uint32_t TIME_SLICE_TICKS = 10;  // 10 ms at 1000 Hz

struct Thread {
    uint32_t saved_esp = 0;  // kernel stack pointer while switched out
    int tid = 0;
    char name[32] = {};
    ThreadState state = ThreadState::New;
    Process* process = nullptr;

    // Kernel stack: [kstack_base, kstack_base + kstack_size), guard below.
    uintptr_t kstack_base = 0;
    uint32_t kstack_size = 0;
    uintptr_t kstack_top() const { return kstack_base + kstack_size; }

    ThreadEntry entry = nullptr;
    void* arg = nullptr;

    // Scheduling.  sched_node links the thread into exactly one of the run
    // queue or a wait queue; sleep_node links it into the timer's sleep queue
    // (thread_sleep_ms, or a wait with a timeout).
    ListNode sched_node;
    ListNode sleep_node;
    uint32_t slice_left = 0;
    uint64_t wake_tick = 0;
    uint64_t cpu_ticks = 0;
    uint32_t switches = 0;

    // Blocking.
    WaitQueue* blocked_on = nullptr;
    bool interruptible = false;
    bool wait_interrupted = false;
    bool wait_timed_out = false;
    bool killed = false;

    // Lifetime.
    int exit_code = 0;
    bool detached = false;  // freed automatically when it exits
    bool join_claimed = false;
    WaitQueue join_waiters;

    ListNode all_node; // global thread list (ps)
    ListNode proc_node;  // owning process's thread list

    // User threads only.
    int user_stack_slot = -1;  // -1 = main thread (uses the main stack)
};

Thread* current_thread();
Thread* current_thread_or_null();

// Create a kernel thread; it starts running entry(arg) once scheduled.
// Joinable threads must be reaped with thread_join().
Thread* thread_create(const char* name, ThreadEntry entry, void* arg, bool detached = false);
// Lower-level: allocate a thread (stack + struct) without starting it.
Thread* thread_alloc(const char* name, Process* proc);
void thread_free(Thread* t);

int thread_join(Thread* t);  // waits for exit, frees the thread, returns its exit code
[[noreturn]] void thread_exit(int code);
void thread_exit_if_killed();
void thread_kill(Thread* t);
void thread_sleep_ms(uint32_t ms);
void thread_yield();
