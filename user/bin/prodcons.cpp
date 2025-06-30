// prodcons [producers] [consumers] [items]: bounded-buffer producer/consumer
// with user threads and kernel semaphores + a mutex.
#include "libc.h"

namespace {
constexpr int SLOTS = 8;
int buffer[SLOTS];
int head = 0, tail = 0;
int empty_slots, full_slots, lock;  // kernel handles
int items_per_producer;
volatile int64_t total_consumed = 0;
volatile int consumed_count = 0;

void producer(void* arg) {
    int id = (int)(intptr_t)arg;
    for (int i = 1; i <= items_per_producer; i++) {
        sem_wait(empty_slots);
        mutex_lock(lock);
        buffer[tail] = i;
        tail = (tail + 1) % SLOTS;
        mutex_unlock(lock);
        sem_post(full_slots);
        if (i % (items_per_producer / 4 ? items_per_producer / 4 : 1) == 0)
            printf("  producer %d (tid %d): produced %d items\n", id, gettid(), i);
    }
}

void consumer(void* arg) {
    int quota = (int)(intptr_t)arg;
    for (int i = 0; i < quota; i++) {
        sem_wait(full_slots);
        mutex_lock(lock);
        int v = buffer[head];
        head = (head + 1) % SLOTS;
        total_consumed = total_consumed + v;
        consumed_count = consumed_count + 1;
        mutex_unlock(lock);
        sem_post(empty_slots);
    }
}
}  // namespace

int main(int argc, char** argv) {
    int producers = argc > 1 ? atoi(argv[1]) : 3;
    int consumers = argc > 2 ? atoi(argv[2]) : 2;
    items_per_producer = argc > 3 ? atoi(argv[3]) : 2000;
    if (producers < 1 || consumers < 1 || producers + consumers > 30) return 2;
    int total = producers * items_per_producer;
    empty_slots = sem_create(SLOTS);
    full_slots = sem_create(0);
    lock = mutex_create();
    printf("prodcons: %d producers, %d consumers, %d items through a %d-slot buffer\n", producers, consumers,
           total, SLOTS);
    uint32_t start = uptime_ms();
    int tids[32], n = 0;
    for (int i = 0; i < consumers; i++) {
        int quota = total / consumers + (i < total % consumers ? 1 : 0);
        tids[n++] = thread_create(consumer, (void*)(intptr_t)quota);
    }
    for (int i = 0; i < producers; i++) tids[n++] = thread_create(producer, (void*)(intptr_t)i);
    for (int i = 0; i < n; i++) thread_join(tids[i]);
    int64_t expected = (int64_t)producers * items_per_producer * (items_per_producer + 1) / 2;
    bool ok = consumed_count == total && total_consumed == expected;
    printf("consumed %d items, sum %lld (expected %lld) in %u ms: %s\n", consumed_count, (long long)total_consumed,
           (long long)expected, uptime_ms() - start, ok ? ANSI_GREEN "OK" ANSI_RESET : ANSI_RED "WRONG" ANSI_RESET);
    return ok ? 0 : 1;
}
