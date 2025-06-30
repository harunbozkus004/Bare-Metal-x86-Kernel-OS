// User-mode process tests: run real ELF programs from the ext2 disk in ring 3
// and check their exit codes, then verify that every frame, page table,
// kernel stack and process structure was released.
#include "arch/pit.h"
#include "fs/vfs.h"
#include "lib/printf.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "mm/layout.h"
#include "mm/pmm.h"
#include "proc/process.h"
#include "sched/scheduler.h"

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            kprintf("\n    \x1b[31mcheck failed:\x1b[0m %s (%s:%d)", #cond, __FILE__, __LINE__); \
            return false;                                                                \
        }                                                                                \
    } while (0)

int run_test_list(const char* group, const void* list, int count);

namespace {

File* log_file = nullptr;

// Spawn a program (output to the log file unless verbose) and wait for it.
int run(const char* const* argv, bool verbose = false) {
    File* stdio[3] = {nullptr, verbose ? nullptr : log_file, verbose ? nullptr : log_file};
    int pid = process_spawn(argv[0], argv, kernel_process(), stdio);
    if (pid < 0) return pid - 1000;
    int status = -1;
    if (process_wait(kernel_process(), pid, &status, false) != pid) return -2000;
    return status;
}

bool test_usertest() {
    kprintf("\n");
    const char* argv[] = {"/bin/usertest", "alpha", "beta gamma", nullptr};
    int status = run(argv, true);
    kprintf("  %-44s ", "  => usertest exit status");
    CHECK(status == 0);
    return true;
}

bool test_concurrent_prodcons() {
    int pids[4];
    for (int& pid : pids) {
        const char* argv[] = {"/bin/prodcons", "2", "2", "300", nullptr};
        File* stdio[3] = {nullptr, log_file, log_file};
        pid = process_spawn(argv[0], argv, kernel_process(), stdio);
        CHECK(pid > 0);
    }
    for (int pid : pids) {
        int status = -1;
        CHECK(process_wait(kernel_process(), pid, &status, false) == pid);
        CHECK(status == 0);
    }
    return true;
}

bool test_philosophers() {
    const char* argv[] = {"/bin/philosophers", "5", "6", nullptr};
    CHECK(run(argv) == 0);
    return true;
}

bool test_race() {
    const char* argv[] = {"/bin/race", "4", "5000", nullptr};
    CHECK(run(argv) == 0);
    return true;
}

bool test_memtest() {
    const char* argv[] = {"/bin/memtest", "8", nullptr};
    CHECK(run(argv) == 0);
    return true;
}

bool test_pipeline_via_shell() {
    // The shell builds a 3-stage pipeline with kernel pipes and redirection.
    const char* argv[] = {"/bin/sh", "-c", "cat /test/hello.txt | grep ext2 | wc > /pipe.out", nullptr};
    CHECK(run(argv) == 0);
    int err;
    File* f = vfs_open("/pipe.out", O_RDONLY, &err);
    CHECK(f);
    char buf[64] = {};
    f->read(buf, sizeof(buf) - 1);
    f->unref();
    CHECK(strcmp(buf, "      1       6      32\n") == 0);
    CHECK(vfs_unlink("/pipe.out") == 0);
    return true;
}

size_t frames_before = 0, heap_before = 0;

bool test_no_leaks() {
    size_t frames_after = pmm_free_frames();
    size_t heap_after = heap_stats().heap_size;
    size_t heap_growth_pages = (heap_after - heap_before) / PAGE_SIZE;
    int procs = 0;
    process_for_each([](Process*, void* c) { (*static_cast<int*>(c))++; }, &procs);
    CHECK(procs == 1);  // only the kernel process remains
    // Every frame used by user processes came back; the only difference
    // is memory the kernel heap grew by (which it keeps).
    if (frames_before - frames_after != heap_growth_pages)
        kprintf("\n    frames %u -> %u, heap grew %u pages", (unsigned)frames_before, (unsigned)frames_after,
                (unsigned)heap_growth_pages);
    CHECK(frames_before - frames_after == heap_growth_pages);
    CHECK(heap_check(true));
    return true;
}

struct TestCase {
    const char* name;
    bool (*fn)();
};

const TestCase proc_tests[] = {
    {"usertest (syscalls from ring 3)", test_usertest},
    {"4 prodcons processes x 4 threads", test_concurrent_prodcons},
    {"dining philosophers (kernel mutexes)", test_philosophers},
    {"race demo: mutex keeps the count exact", test_race},
    {"memtest: 8 MiB heap via demand paging", test_memtest},
    {"shell pipeline cat | grep | wc > file", test_pipeline_via_shell},
    {"no leaked frames, stacks or processes", test_no_leaks},
};

}  // namespace

int run_process_tests() {
    if (!vfs_root_mounted()) return 1;
    int err;
    log_file = vfs_open("/proc-tests.log", O_WRONLY | O_CREAT | O_TRUNC, &err);
    frames_before = pmm_free_frames();
    heap_before = heap_stats().heap_size;
    int failures = run_test_list("user processes (ring 3)", proc_tests, ARRAY_SIZE(proc_tests) - 1);
    if (log_file) log_file->unref();
    log_file = nullptr;
    vfs_unlink("/proc-tests.log");
    failures += run_test_list("resource accounting", &proc_tests[ARRAY_SIZE(proc_tests) - 1], 1);
    return failures;
}
