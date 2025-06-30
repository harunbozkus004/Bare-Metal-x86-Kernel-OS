// philosophers [n] [meals]: dining philosophers.  Each fork is a kernel
// mutex; deadlock is avoided by always picking up the lower-numbered fork
// first (resource ordering).
#include "libc.h"

namespace {
constexpr int MAX = 10;
int forks[MAX];
int n, meals;
int print_lock;
volatile int eaten[MAX];

void say(int id, const char* what) {
    mutex_lock(print_lock);
    printf("  %*s philosopher %d %s\n", id * 2, "", id, what);
    mutex_unlock(print_lock);
}

void philosopher(void* arg) {
    int id = (int)(intptr_t)arg;
    int left = id, right = (id + 1) % n;
    int first = left < right ? left : right, second = left < right ? right : left;
    for (int m = 0; m < meals; m++) {
        sleep_ms(rand() % 20);  // think
        mutex_lock(forks[first]);
        mutex_lock(forks[second]);
        eaten[id] = eaten[id] + 1;
        if (m == meals - 1) say(id, "finished eating");
        sleep_ms(rand() % 10);  // eat
        mutex_unlock(forks[second]);
        mutex_unlock(forks[first]);
    }
}
}  // namespace

int main(int argc, char** argv) {
    n = argc > 1 ? atoi(argv[1]) : 5;
    meals = argc > 2 ? atoi(argv[2]) : 10;
    if (n < 2 || n > MAX) n = 5;
    srand(uptime_ms());
    print_lock = mutex_create();
    for (int i = 0; i < n; i++) forks[i] = mutex_create();
    printf("dining philosophers: %d philosophers, %d meals each\n", n, meals);
    int tids[MAX];
    for (int i = 0; i < n; i++) tids[i] = thread_create(philosopher, (void*)(intptr_t)i);
    for (int i = 0; i < n; i++) thread_join(tids[i]);
    int total = 0;
    for (int i = 0; i < n; i++) total += eaten[i];
    printf("all philosophers ate %d meals in total (no deadlock): %s\n", total,
           total == n * meals ? ANSI_GREEN "OK" ANSI_RESET : ANSI_RED "WRONG" ANSI_RESET);
    return total == n * meals ? 0 : 1;
}
