// race [threads] [increments]: shows why locks matter.  Threads increment a
// shared counter with a read-modify-write that the timer can preempt; then
// the same with a kernel mutex.
#include "libc.h"

namespace {
volatile int counter = 0;
int iterations, lock;

void unsafe(void*) {
    for (int i = 0; i < iterations; i++) {
        int v = counter;  // load ...
        for (volatile int d = 0; d < 200; d = d + 1) {}  // widen the race window
        counter = v + 1;  // ... store: updates from other threads get lost
    }
}

void safe(void*) {
    for (int i = 0; i < iterations; i++) {
        mutex_lock(lock);
        int v = counter;
        for (volatile int d = 0; d < 200; d = d + 1) {}
        counter = v + 1;
        mutex_unlock(lock);
    }
}

int run(thread_fn fn, int threads) {
    counter = 0;
    int tids[16];
    for (int i = 0; i < threads; i++) tids[i] = thread_create(fn, nullptr);
    for (int i = 0; i < threads; i++) thread_join(tids[i]);
    return counter;
}
}  // namespace

int main(int argc, char** argv) {
    int threads = argc > 1 ? atoi(argv[1]) : 4;
    iterations = argc > 2 ? atoi(argv[2]) : 50000;
    if (threads < 1 || threads > 16) threads = 4;
    lock = mutex_create();
    int expected = threads * iterations;
    printf("%d threads x %d increments, expected %d\n", threads, iterations, expected);
    uint32_t t0 = uptime_ms();
    int a = run(unsafe, threads);
    uint32_t t1 = uptime_ms();
    printf("  without lock: %8d  (%d updates lost, %u ms)\n", a, expected - a, t1 - t0);
    int b = run(safe, threads);
    printf("  with mutex:   %8d  (%s, %u ms)\n", b, b == expected ? "correct" : "WRONG", uptime_ms() - t1);
    return b == expected ? 0 : 1;
}
