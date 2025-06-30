#include "sched/scheduler.h"
#include "arch/cpu.h"
#include "arch/gdt.h"
#include "arch/interrupts.h"
#include "arch/pit.h"
#include "core/panic.h"
#include "lib/printf.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "mm/layout.h"
#include "mm/vmm.h"
#include "proc/process.h"
#include "sched/thread.h"

extern "C" void context_switch(uint32_t* save_esp, uint32_t new_esp);
extern "C" void thread_start_kernel();
extern "C" char boot_stack_bottom[], boot_stack_top[];

namespace {

using RunQueue = IntrusiveList<Thread, &Thread::sched_node>;
using SleepQueue = IntrusiveList<Thread, &Thread::sleep_node>;
using AllThreads = IntrusiveList<Thread, &Thread::all_node>;

Thread* current = nullptr;
Thread* idle_thread = nullptr;
RunQueue run_queue;
SleepQueue sleep_queue;  // sorted by wake_tick
AllThreads all_threads;
volatile bool need_resched = false;
Thread* reap_pending = nullptr;  // zombie whose stack can be freed after the switch
int next_tid = 1;
SchedStats stats;

[[noreturn]] void idle_loop(void*) {
    for (;;) asm volatile("sti; hlt");
}

// Called on the new thread's stack right after every context switch.
void finish_switch() {
    if (Thread* z = reap_pending) {
        reap_pending = nullptr;
        if (z->kstack_base >= KSTACK_REGION_START && z->kstack_base < KSTACK_REGION_END) {
            kstack_free(z->kstack_base, z->kstack_size);
            z->kstack_base = 0;
        }
        if (z->detached) thread_free(z);
    }
}

void prepare_kernel_stack(Thread* t) {
    uint32_t* sp = reinterpret_cast<uint32_t*>(t->kstack_top());
    *--sp = 0; // fake return address
    *--sp = reinterpret_cast<uint32_t>(thread_start_kernel);
    *--sp = 0; // ebp
    *--sp = 0; // ebx
    *--sp = 0; // esi
    *--sp = 0; // edi
    t->saved_esp = reinterpret_cast<uint32_t>(sp);
}

}  // namespace

const char* thread_state_name(ThreadState s) {
    switch (s) {
    case ThreadState::New: return "new";
    case ThreadState::Ready: return "ready";
    case ThreadState::Running: return "running";
    case ThreadState::Blocked: return "blocked";
    case ThreadState::Sleeping: return "sleeping";
    case ThreadState::Zombie: return "zombie";
    }
    return "?";
}

Thread* current_thread() { return current; }
Thread* current_thread_or_null() { return current; }

void sched_init() {
    // Adopt the boot thread as kmain.
    Thread* boot = new Thread();
    boot->tid = next_tid++;
    strlcpy(boot->name, "kmain", sizeof(boot->name));
    boot->state = ThreadState::Running;
    boot->kstack_base = reinterpret_cast<uintptr_t>(boot_stack_bottom);
    boot->kstack_size = boot_stack_top - boot_stack_bottom;
    boot->slice_left = TIME_SLICE_TICKS;
    boot->detached = true;
    all_threads.push_back(boot);
    process_add_thread(kernel_process(), boot);
    current = boot;
    tss_set_kernel_stack(boot->kstack_top());

    idle_thread = thread_alloc("idle", kernel_process());
    if (!idle_thread) panic("cannot create idle thread");
    idle_thread->entry = idle_loop;
    idle_thread->state = ThreadState::Ready;  // never on the run queue
    prepare_kernel_stack(idle_thread);
    klog("sched", "preemptive round-robin scheduler, %u ms time slice", TIME_SLICE_TICKS * 1000 / TIMER_HZ);
}

void schedule() {
    uint32_t flags = irq_save();
    Thread* prev = current;
    need_resched = false;
    if (prev->state == ThreadState::Running) {
        prev->state = ThreadState::Ready;
        if (prev != idle_thread) run_queue.push_back(prev);
    }
    Thread* next = run_queue.pop_front();
    if (!next) next = idle_thread;
    next->state = ThreadState::Running;
    next->slice_left = TIME_SLICE_TICKS;
    if (next != prev) {
        stats.context_switches++;
        next->switches++;
        if (prev->state == ThreadState::Zombie) reap_pending = prev;
        vmm_switch(next->process->page_dir);
        tss_set_kernel_stack(next->kstack_top());
        current = next;
        context_switch(&prev->saved_esp, next->saved_esp);
        // Back on the old thread here.
        finish_switch();
    }
    irq_restore(flags);
}

void sched_make_ready(Thread* t) {
    IrqGuard g;
    ASSERT(t->state != ThreadState::Zombie);
    t->state = ThreadState::Ready;
    run_queue.push_back(t);
    if (current == idle_thread) need_resched = true;
}

bool sched_need_resched() { return need_resched; }

void sched_add_sleeper(Thread* t) {
    IrqGuard g;
    Thread* pos = sleep_queue.front();
    while (pos && pos->wake_tick <= t->wake_tick) pos = SleepQueue::next(pos);
    sleep_queue.insert_before(pos, t);
}

void sched_remove_sleeper(Thread* t) {
    IrqGuard g;
    if (t->sleep_node.linked) sleep_queue.remove(t);
}

void sched_timer_tick(bool) {
    Thread* t = current;
    if (!t) return;
    stats.total_ticks++;
    t->cpu_ticks++;
    if (t == idle_thread) stats.idle_ticks++;

    uint64_t now = timer_ticks();
    while (Thread* s = sleep_queue.front()) {
        if (s->wake_tick > now) break;
        sleep_queue.pop_front();
        if (s->state == ThreadState::Blocked) {  // a wait with a timeout expired
            if (s->blocked_on) s->blocked_on->remove(s);
            s->wait_timed_out = true;
        }
        sched_make_ready(s);
    }

    if (t == idle_thread) {
        if (!run_queue.empty()) need_resched = true;
    } else if (t->slice_left > 0 && --t->slice_left == 0) {
        need_resched = true;  // time slice used up: preempt
    }
}

SchedStats sched_stats() {
    IrqGuard g;
    SchedStats s = stats;
    s.threads = all_threads.size();
    s.ready = run_queue.size();
    return s;
}

void sched_for_each_thread(void (*fn)(Thread*, void*), void* ctx) {
    IrqGuard g;
    for (Thread* t : all_threads) fn(t, ctx);
}

Thread* sched_find_thread(int tid) {
    IrqGuard g;
    for (Thread* t : all_threads)
        if (t->tid == tid) return t;
    return nullptr;
}

// thread lifecycle

Thread* thread_alloc(const char* name, Process* proc) {
    Thread* t = new Thread();
    if (!t) return nullptr;
    t->kstack_base = kstack_alloc(KERNEL_STACK_SIZE);
    if (!t->kstack_base) {
        delete t;
        return nullptr;
    }
    t->kstack_size = KERNEL_STACK_SIZE;
    strlcpy(t->name, name, sizeof(t->name));
    IrqGuard g;
    t->tid = next_tid++;
    all_threads.push_back(t);
    if (proc) process_add_thread(proc, t);
    return t;
}

void thread_free(Thread* t) {
    {
        IrqGuard g;
        if (t->all_node.linked) all_threads.remove(t);
        if (t->proc_node.linked) process_remove_thread(t->process, t);
    }
    if (t->kstack_base >= KSTACK_REGION_START && t->kstack_base < KSTACK_REGION_END)
        kstack_free(t->kstack_base, t->kstack_size);
    delete t;
}

Thread* thread_create(const char* name, ThreadEntry entry, void* arg, bool detached) {
    Thread* t = thread_alloc(name, kernel_process());
    if (!t) return nullptr;
    t->entry = entry;
    t->arg = arg;
    t->detached = detached;
    prepare_kernel_stack(t);
    sched_make_ready(t);
    return t;
}

extern "C" void thread_bootstrap() { finish_switch(); }

extern "C" void thread_run_entry() {
    Thread* t = current;
    t->entry(t->arg);
    thread_exit(0);
}

void thread_exit(int code) {
    Thread* me = current;
    if (me == idle_thread) panic("idle thread tried to exit");
    me->exit_code = code;
    // Process-level cleanup may block (closing files), so do it first.
    bool last = me->process ? process_release_thread(me) : false;
    cli();
    if (last) process_mark_zombie(me->process);
    me->state = ThreadState::Zombie;
    me->join_waiters.wake_all();
    schedule();
    panic("zombie thread %d was rescheduled", me->tid);
}

void thread_exit_if_killed() {
    if (current->killed) thread_exit(current->process ? current->process->exit_code : -1);
}

namespace {
Spinlock join_lock("join");
}

int thread_join(Thread* t) {
    ASSERT(t != current);
    join_lock.lock();
    while (t->state != ThreadState::Zombie) t->join_waiters.wait(join_lock);
    join_lock.unlock();
    int code = t->exit_code;
    thread_free(t);
    return code;
}

void thread_kill(Thread* t) {
    IrqGuard g;
    t->killed = true;
    if (t->state == ThreadState::Blocked && t->interruptible && t->blocked_on) {
        t->blocked_on->remove(t);
        if (t->sleep_node.linked) sleep_queue.remove(t);
        t->wait_interrupted = true;
        sched_make_ready(t);
    } else if (t->state == ThreadState::Sleeping) {
        sleep_queue.remove(t);
        sched_make_ready(t);
    }
}

void thread_sleep_ms(uint32_t ms) {
    IrqGuard g;
    Thread* me = current;
    if (me->killed) return;
    me->wake_tick = timer_ticks() + max<uint64_t>(1, (uint64_t)ms * TIMER_HZ / 1000);
    me->state = ThreadState::Sleeping;
    sched_add_sleeper(me);
    schedule();
}

void thread_yield() { schedule(); }
