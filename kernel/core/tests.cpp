// Kernel self tests.  Run with:  make test   (boots QEMU with "test" on the
// command line; the kernel exits QEMU with the number of failures).
#include "core/tests.h"
#include "arch/cpu.h"
#include "arch/pit.h"
#include "core/panic.h"
#include "fs/vfs.h"
#include "lib/printf.h"
#include "lib/random.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "mm/layout.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "proc/process.h"
#include "sched/scheduler.h"
#include "sched/sync.h"
#include "sched/thread.h"

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            kprintf("\n    \x1b[31mcheck failed:\x1b[0m %s (%s:%d)", #cond, __FILE__, __LINE__); \
            return false;                                                                \
        }                                                                                \
    } while (0)

namespace {

// memory

bool test_pmm() {
    size_t before = pmm_free_frames();
    uintptr_t frames[64];
    for (auto& f : frames) {
        f = pmm_alloc_frame();
        CHECK(f != 0 && (f & PAGE_MASK) == 0);
        CHECK(pmm_is_allocated(f));
    }
    for (int i = 0; i < 64; i++)
        for (int j = i + 1; j < 64; j++) CHECK(frames[i] != frames[j]);
    CHECK(pmm_free_frames() == before - 64);
    for (auto f : frames) pmm_free_frame(f);
    CHECK(pmm_free_frames() == before);
    return true;
}

bool test_paging() {
    size_t before = pmm_free_frames();
    uintptr_t pd = vmm_create_address_space();
    CHECK(pd != 0);
    // Map three pages spread over two page tables (two-level structure).
    const uintptr_t vas[3] = {0x10000000, 0x10001000, 0x10400000};
    for (uintptr_t va : vas) CHECK(vmm_alloc_page(pd, va, PTE_USER | PTE_WRITE));
    for (uintptr_t va : vas) {
        uintptr_t pa = 0;
        uint32_t flags = 0;
        CHECK(vmm_translate(pd, va + 0x123, &pa, &flags));
        CHECK((pa & PAGE_MASK) == 0x123);
        CHECK(flags & PTE_USER);
        // Write through the kernel's direct map, read back through the new
        // address space after switching CR3 to it.
        *static_cast<uint32_t*>(phys_to_virt(pa & ~PAGE_MASK)) = va ^ 0xDEADBEEF;
    }
    uintptr_t old = read_cr3();
    {
        IrqGuard g;
        vmm_switch(pd);
        bool ok = true;
        for (uintptr_t va : vas) ok = ok && *reinterpret_cast<volatile uint32_t*>(va) == (va ^ 0xDEADBEEF);
        // Kernel mappings are shared by every address space.
        ok = ok && *reinterpret_cast<volatile uint32_t*>(&before) == before;
        vmm_switch(old);
        CHECK(ok);
    }
    uintptr_t pa = vmm_unmap_page(pd, vas[1]);
    CHECK(pa != 0);
    pmm_free_frame(pa);
    CHECK(!vmm_translate(pd, vas[1], nullptr));
    vmm_destroy_address_space(pd);
    CHECK(pmm_free_frames() == before);
    return true;
}

bool test_heap() {
    HeapStats before = heap_stats();
    Random rng(42);
    constexpr int N = 400;
    static uint8_t* ptrs[N];
    static size_t sizes[N];
    for (int round = 0; round < 6; round++) {
        for (int i = 0; i < N; i++) {
            if (ptrs[i] && rng.below(2)) {
                for (size_t j = 0; j < sizes[i]; j++) CHECK(ptrs[i][j] == (uint8_t)(i + j));
                kfree(ptrs[i]);
                ptrs[i] = nullptr;
            }
            if (!ptrs[i]) {
                sizes[i] = 1 + rng.below(rng.below(8) == 0 ? 20000 : 300);
                ptrs[i] = static_cast<uint8_t*>(kmalloc(sizes[i]));
                CHECK(ptrs[i] != nullptr);
                CHECK(((uintptr_t)ptrs[i] & 7) == 0);
                for (size_t j = 0; j < sizes[i]; j++) ptrs[i][j] = (uint8_t)(i + j);
            }
        }
        CHECK(heap_check(true));
    }
    for (int i = 0; i < N; i++) {
        kfree(ptrs[i]);
        ptrs[i] = nullptr;
    }
    CHECK(heap_check(true));
    HeapStats after = heap_stats();
    CHECK(after.allocations == before.allocations);
    // Everything coalesced back: no more free blocks than before + growth.
    CHECK(after.free_blocks <= before.free_blocks + 1);
    return true;
}

// threads

struct SumArgs {
    int from, to;
    int64_t result;
};

void sum_thread(void* p) {
    auto* a = static_cast<SumArgs*>(p);
    int64_t s = 0;
    for (int i = a->from; i < a->to; i++) {
        s += i;
        if (i % 1000 == 0) thread_yield();
    }
    a->result = s;
}

bool test_threads() {
    SumArgs args[8];
    Thread* t[8];
    for (int i = 0; i < 8; i++) {
        args[i] = {i * 10000, (i + 1) * 10000, -1};
        t[i] = thread_create("summer", sum_thread, &args[i]);
        CHECK(t[i]);
    }
    int64_t total = 0;
    for (int i = 0; i < 8; i++) {
        CHECK(thread_join(t[i]) == 0);
        total += args[i].result;
    }
    CHECK(total == (int64_t)79999 * 80000 / 2);
    return true;
}

// Two CPU-bound threads that never yield.  Each waits until it has seen the
// other make progress; that only terminates if the timer preempts them.
volatile uint32_t spin_counts[2];
volatile bool spin_saw_other[2];

void spinner(void* p) {
    int me = (int)(uintptr_t)p, other = 1 - me;
    uint64_t deadline = timer_ms() + 2000;
    uint32_t seen_at_start = spin_counts[other];
    // Keep spinning (never yielding) until both threads have observed each
    // other's progress, or give up at the deadline.
    while (!(spin_saw_other[0] && spin_saw_other[1]) && timer_ms() < deadline) {
        spin_counts[me] = spin_counts[me] + 1;
        if (spin_counts[other] > seen_at_start + 1000) spin_saw_other[me] = true;
    }
}

bool test_preemption() {
    spin_counts[0] = 0;
    spin_counts[1] = 0;
    spin_saw_other[0] = false;
    spin_saw_other[1] = false;
    uint64_t switches = sched_stats().context_switches;
    Thread* a = thread_create("spin-a", spinner, (void*)0);
    Thread* b = thread_create("spin-b", spinner, (void*)1);
    thread_join(a);
    thread_join(b);
    CHECK(spin_saw_other[0] && spin_saw_other[1]);
    CHECK(sched_stats().context_switches > switches + 2);
    return true;
}

bool test_sleep() {
    uint64_t start = timer_ms();
    thread_sleep_ms(50);
    uint64_t elapsed = timer_ms() - start;
    CHECK(elapsed >= 50 && elapsed < 250);
    return true;
}

// locks

struct CounterTest {
    Mutex mutex{"test.mutex"};
    Spinlock spin{"test.spin"};
    volatile int counter = 0;
    volatile int inside = 0;
    volatile bool violation = false;
    bool use_spin = false;
};

void counter_thread(void* p) {
    auto* c = static_cast<CounterTest*>(p);
    for (int i = 0; i < 5000; i++) {
        if (c->use_spin) c->spin.lock();
        else c->mutex.lock();
        if (c->inside != 0) c->violation = true;
        c->inside = c->inside + 1;
        int v = c->counter;
        if (!c->use_spin && i % 64 == 0) thread_yield();  // try hard to race
        c->counter = v + 1;
        c->inside = c->inside - 1;
        if (c->use_spin) c->spin.unlock();
        else c->mutex.unlock();
    }
}

bool run_counter(bool spin) {
    auto* c = new CounterTest();
    c->use_spin = spin;
    Thread* t[4];
    for (auto& th : t) th = thread_create("counter", counter_thread, c);
    for (auto* th : t) thread_join(th);
    bool ok = c->counter == 4 * 5000 && !c->violation;
    delete c;
    return ok;
}

bool test_spinlock() { return run_counter(true); }
bool test_mutex() { return run_counter(false); }

// Bounded buffer with two counting semaphores and a mutex.
struct BoundedBuffer {
    static constexpr int SIZE = 8;
    int items[SIZE];
    int head = 0, tail = 0;
    Semaphore slots{SIZE, "slots"};
    Semaphore filled{0, "filled"};
    Mutex lock{"buffer"};
    volatile int64_t consumed_sum = 0;
    volatile int consumed = 0;
};
constexpr int PER_PRODUCER = 2000;

void producer(void* p) {
    auto* b = static_cast<BoundedBuffer*>(p);
    for (int i = 1; i <= PER_PRODUCER; i++) {
        b->slots.wait();
        b->lock.lock();
        b->items[b->tail] = i;
        b->tail = (b->tail + 1) % BoundedBuffer::SIZE;
        b->lock.unlock();
        b->filled.post();
    }
}

void consumer(void* p) {
    auto* b = static_cast<BoundedBuffer*>(p);
    for (int i = 0; i < PER_PRODUCER; i++) {
        b->filled.wait();
        b->lock.lock();
        int v = b->items[b->head];
        b->head = (b->head + 1) % BoundedBuffer::SIZE;
        b->consumed_sum = b->consumed_sum + v;
        b->consumed = b->consumed + 1;
        b->lock.unlock();
        b->slots.post();
    }
}

bool test_semaphore() {
    auto* b = new BoundedBuffer();
    Thread* t[6];
    for (int i = 0; i < 3; i++) t[i] = thread_create("producer", producer, b);
    for (int i = 3; i < 6; i++) t[i] = thread_create("consumer", consumer, b);
    for (auto* th : t) thread_join(th);
    bool ok = b->consumed == 3 * PER_PRODUCER &&
              b->consumed_sum == 3 * (int64_t)PER_PRODUCER * (PER_PRODUCER + 1) / 2 &&
              b->slots.value() == BoundedBuffer::SIZE && b->filled.value() == 0;
    delete b;
    CHECK(ok);
    return true;
}

bool test_semaphore_timeout() {
    Semaphore s(0);
    uint64_t start = timer_ms();
    CHECK(!s.wait_timeout(30));
    uint64_t elapsed = timer_ms() - start;
    CHECK(elapsed >= 30 && elapsed < 200);
    s.post();
    CHECK(s.wait_timeout(30));
    return true;
}

// Barrier built from a mutex + condition variable.
struct Barrier {
    Mutex m{"barrier"};
    CondVar cv;
    int arrived = 0;
    int generation = 0;
    int n;
    volatile int passed = 0;
    void arrive() {
        m.lock();
        int gen = generation;
        if (++arrived == n) {
            arrived = 0;
            generation++;
            cv.broadcast();
        } else {
            while (gen == generation) cv.wait(m);
        }
        passed = passed + 1;
        m.unlock();
    }
};

void barrier_thread(void* p) {
    auto* b = static_cast<Barrier*>(p);
    for (int round = 0; round < 20; round++) b->arrive();
}

bool test_condvar() {
    auto* b = new Barrier();
    b->n = 5;
    Thread* t[5];
    for (auto& th : t) th = thread_create("barrier", barrier_thread, b);
    for (auto* th : t) thread_join(th);
    bool ok = b->passed == 100 && b->generation == 20;
    delete b;
    CHECK(ok);
    return true;
}

// A thread blocked in an interruptible wait is woken when killed.
Semaphore never_posted(0, "never");
volatile int kill_result = 0;
void victim(void*) {
    kill_result = never_posted.wait_interruptible() ? 1 : 2;
}

bool test_kill_wakes_waiter() {
    kill_result = 0;
    Thread* t = thread_create("victim", victim, nullptr);
    thread_sleep_ms(10);
    CHECK(t->state == ThreadState::Blocked);
    thread_kill(t);
    thread_join(t);
    CHECK(kill_result == 2);
    return true;
}

struct TestCase {
    const char* name;
    bool (*fn)();
};

const TestCase core_tests[] = {
    {"physical frame allocator", test_pmm},
    {"two-level paging + address spaces", test_paging},
    {"kernel heap stress + coalescing", test_heap},
    {"kernel threads create/join", test_threads},
    {"timer preemption of CPU-bound threads", test_preemption},
    {"thread sleep", test_sleep},
    {"spinlock mutual exclusion", test_spinlock},
    {"mutex mutual exclusion (with yields)", test_mutex},
    {"semaphores: bounded buffer 3x3", test_semaphore},
    {"semaphore wait timeout", test_semaphore_timeout},
    {"condition variable barrier", test_condvar},
    {"kill interrupts a blocked thread", test_kill_wakes_waiter},
};

}  // namespace

// Defined in tests_fs.cpp / tests_proc.cpp (weak so the core can run alone).
__attribute__((weak)) int run_fs_tests() { return 0; }
__attribute__((weak)) int run_process_tests() { return 0; }

int run_test_list(const char* group, const void* list, int count);

int run_test_list(const char* group, const void* list, int count) {
    auto* tests = static_cast<const TestCase*>(list);
    int failures = 0;
    kprintf("\x1b[1m== %s ==\x1b[0m\n", group);
    for (int i = 0; i < count; i++) {
        kprintf("  %-44s ", tests[i].name);
        uint64_t start = timer_ms();
        bool ok = tests[i].fn();
        kprintf(ok ? "\x1b[32mok\x1b[0m" : "\x1b[31mFAIL\x1b[0m");
        kprintf(" (%u ms)\n", (unsigned)(timer_ms() - start));
        if (!ok) failures++;
    }
    return failures;
}

int run_kernel_tests() {
    uint64_t start = timer_ms();
    int failures = run_test_list("core: memory, threads, synchronization", core_tests, ARRAY_SIZE(core_tests));
    failures += run_fs_tests();
    failures += run_process_tests();
    if (!heap_check(true)) {
        kprintf("heap corrupted after tests\n");
        failures++;
    }
    kprintf("\n%s: %d failure(s), %u ms\n", failures ? "\x1b[31mTESTS FAILED\x1b[0m" : "\x1b[32mALL TESTS PASSED\x1b[0m",
            failures, (unsigned)(timer_ms() - start));
    return failures;
}
