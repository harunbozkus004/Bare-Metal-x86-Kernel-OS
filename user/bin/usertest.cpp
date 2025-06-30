// usertest: exercises the system call interface from ring 3.  Exit status is
// the number of failed checks (the kernel test suite runs it).
#include "libc.h"

namespace {

int failures = 0;
const char* current = "";

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            printf("\n    " ANSI_RED "check failed" ANSI_RESET " in %s: %s (line %d)", current, #cond, __LINE__); \
            failures++;                                                                   \
            return;                                                                       \
        }                                                                                 \
    } while (0)

void test_args(int argc, char** argv) {
    CHECK(argc == 3);
    CHECK(!strcmp(argv[1], "alpha") && !strcmp(argv[2], "beta gamma"));
    CHECK(argv[3] == nullptr);
    CHECK(getpid() > 0 && gettid() > 0);
}

void test_malloc() {
    MallocStats before = malloc_stats();
    static uint8_t* ptrs[200];
    static uint32_t sizes[200];
    srand(1234);
    for (int round = 0; round < 5; round++) {
        for (int i = 0; i < 200; i++) {
            if (ptrs[i]) {
                for (uint32_t j = 0; j < sizes[i]; j += 7) CHECK(ptrs[i][j] == (uint8_t)(i + j));
                free(ptrs[i]);
            }
            sizes[i] = 1 + rand() % (rand() % 10 == 0 ? 100000 : 500);
            ptrs[i] = static_cast<uint8_t*>(malloc(sizes[i]));
            CHECK(ptrs[i] && ((uintptr_t)ptrs[i] & 15) == 0);
            for (uint32_t j = 0; j < sizes[i]; j++) ptrs[i][j] = (uint8_t)(i + j);
        }
    }
    for (auto& p : ptrs) {
        free(p);
        p = nullptr;
    }
    CHECK(malloc_stats().allocations == before.allocations);
}

void test_sbrk() {
    uint8_t* a = static_cast<uint8_t*>(sbrk(0));
    CHECK(sbrk(1 << 20) == a);
    for (int i = 0; i < (1 << 20); i += 4096) a[i] = 0x5A;  // demand paged
    CHECK(a[4096 * 100] == 0x5A);
    CHECK(sbrk(-(1 << 20)) == a + (1 << 20));
    CHECK(sbrk(0) == a);
}

void test_files() {
    CHECK(mkdir("/ut") == 0);
    CHECK(chdir("/ut") == 0);
    char cwd[64];
    CHECK(getcwd(cwd, sizeof(cwd)) == 0 && !strcmp(cwd, "/ut"));
    int fd = open("data.txt", O_RDWR | O_CREAT | O_TRUNC);
    CHECK(fd >= 0);
    const char* msg = "the quick brown fox jumps over the lazy dog\n";
    for (int i = 0; i < 100; i++) CHECK(write(fd, msg, strlen(msg)) == (ssize_t)strlen(msg));
    Stat st;
    CHECK(fstat(fd, &st) == 0 && st.size == 100 * strlen(msg) && st.type == FT_REGULAR);
    CHECK(lseek(fd, 4, SEEK_SET) == 4);
    char buf[16] = {};
    CHECK(read(fd, buf, 5) == 5 && !strcmp(buf, "quick"));
    CHECK(close(fd) == 0);
    CHECK(close(fd) == -EBADF);
    CHECK(rename("data.txt", "renamed.txt") == 0);
    CHECK(stat("/ut/renamed.txt", &st) == 0);
    CHECK(stat("data.txt", &st) == -ENOENT);
    int dfd = open(".", O_RDONLY | O_DIRECTORY);
    DirEntry e;
    int entries = 0;
    while (readdir(dfd, &e) == 1) entries++;
    close(dfd);
    CHECK(entries == 3);
    CHECK(unlink("renamed.txt") == 0);
    CHECK(chdir("/") == 0);
    CHECK(rmdir("/ut") == 0);
    CHECK(open("/ut/x", O_RDONLY) == -ENOENT);
}

void test_bad_pointers() {
    CHECK(write(1, (const void*)0x10, 5) == -EFAULT); // below user space
    CHECK(read(0, (void*)0xC0001000, 5) == -EFAULT); // kernel memory
    CHECK(read(0, (void*)&test_bad_pointers, 5) == -EFAULT); // read-only text
    CHECK(open((const char*)0xDEADBEEF, O_RDONLY) == -EFAULT);
    CHECK(stat("/", (Stat*)0x1000) == -EFAULT);
    CHECK(syscall0(999) == -ENOSYS);
}

// threads

int mtx;
volatile int shared_counter = 0;

void incrementer(void*) {
    for (int i = 0; i < 2000; i++) {
        mutex_lock(mtx);
        int v = shared_counter;
        if (i % 100 == 0) yield();
        shared_counter = v + 1;
        mutex_unlock(mtx);
    }
}

void exit_with(void* arg) { thread_exit((int)(intptr_t)arg); }

void test_threads() {
    mtx = mutex_create();
    CHECK(mtx >= 0);
    int tids[6];
    for (int& t : tids) t = thread_create(incrementer, nullptr);
    for (int t : tids) CHECK(t > 0);
    for (int t : tids) CHECK(thread_join(t) == 0);
    CHECK(shared_counter == 6 * 2000);
    int t = thread_create(exit_with, (void*)(intptr_t)77);
    CHECK(thread_join(t) == 77);
    CHECK(thread_join(t) < 0);  // already reaped
    CHECK(mutex_unlock(mtx) == -EPERM);  // not the owner
    CHECK(handle_close(mtx) == 0);
    CHECK(mutex_lock(mtx) == -EBADF);
}

int ping, pong;
volatile int rounds_done = 0;

void ponger(void*) {
    for (int i = 0; i < 500; i++) {
        sem_wait(ping);
        rounds_done = rounds_done + 1;
        sem_post(pong);
    }
}

void test_semaphores() {
    ping = sem_create(0);
    pong = sem_create(0);
    int t = thread_create(ponger, nullptr);
    for (int i = 0; i < 500; i++) {
        sem_post(ping);
        sem_wait(pong);
        CHECK(rounds_done == i + 1);  // strict alternation
    }
    CHECK(thread_join(t) == 0);
    handle_close(ping);
    handle_close(pong);
}

int pipe_fds[2];

void pipe_writer(void*) {
    char buf[1000];
    for (int i = 0; i < 100; i++) {
        for (int j = 0; j < 1000; j++) buf[j] = (char)(i + j);
        write(pipe_fds[1], buf, sizeof(buf));
    }
    close(pipe_fds[1]);
}

void test_pipes() {
    CHECK(pipe(pipe_fds) == 0);
    int t = thread_create(pipe_writer, nullptr);
    char buf[700];
    uint32_t total = 0;
    bool ok = true;
    int n;
    while ((n = read(pipe_fds[0], buf, sizeof(buf))) > 0) {
        for (int i = 0; i < n; i++) {
            uint32_t pos = total + i;
            ok &= buf[i] == (char)(pos / 1000 + pos % 1000);
        }
        total += n;
    }
    CHECK(n == 0);  // EOF after the writer closed its end
    CHECK(total == 100000 && ok);
    thread_join(t);
    close(pipe_fds[0]);
}

// processes

void test_spawn() {
    const char* argv[] = {"hello", "a", "b", nullptr};
    int out = open("/hello.out", O_WRONLY | O_CREAT | O_TRUNC);
    int fds[3] = {0, out, 2};
    int pid = spawn("hello", argv, fds);
    close(out);
    CHECK(pid > 0);
    int status = -1;
    CHECK(waitpid(pid, &status) == pid);
    CHECK(status == 3);  // hello exits with argc
    int in = open("/hello.out", O_RDONLY);
    char buf[256] = {};
    CHECK(read(in, buf, sizeof(buf) - 1) > 0);
    close(in);
    CHECK(strstr(buf, "argv[2] = \"b\"") != nullptr);
    unlink("/hello.out");
    CHECK(spawn("/bin/does-not-exist", argv) == -ENOENT);
    CHECK(spawn("/etc/motd", argv) == -ENOEXEC);
    CHECK(waitpid(-1, &status, WNOHANG) == -ECHILD);
}

void test_kill() {
    const char* argv[] = {"sleep", "10", nullptr};
    int pid = spawn("sleep", argv);
    CHECK(pid > 0);
    sleep_ms(20);
    int status = 0;
    CHECK(waitpid(pid, &status, WNOHANG) == 0);  // still running
    CHECK(kill(pid) == 0);
    CHECK(waitpid(pid, &status) == pid);
    CHECK(status == 137);
}

void test_fault_isolation() {
    struct {
        const char* how;
        int status;
    } cases[] = {{"null", 139}, {"write-text", 139}, {"kernel", 139}, {"divzero", 136},
                 {"ud", 132},   {"stack", 139},      {"badptr", 0}};
    int devnull = open("/segv.log", O_WRONLY | O_CREAT | O_TRUNC);
    int fds[3] = {0, devnull, devnull};
    for (auto& c : cases) {
        const char* argv[] = {"segv", c.how, nullptr};
        int pid = spawn("segv", argv, fds);
        CHECK(pid > 0);
        int status = -1;
        CHECK(waitpid(pid, &status) == pid);
        if (status != c.status) printf("\n    segv %s: status %d, expected %d", c.how, status, c.status);
        CHECK(status == c.status);
    }
    close(devnull);
    unlink("/segv.log");
}

void test_many_processes() {
    int pids[6];
    for (int i = 0; i < 6; i++) {
        const char* argv[] = {"race", "2", "500", nullptr};
        int null_fd = open("/race.log", O_WRONLY | O_CREAT | O_APPEND);
        int fds[3] = {0, null_fd, 2};
        pids[i] = spawn("race", argv, fds);
        close(null_fd);
        CHECK(pids[i] > 0);
    }
    for (int pid : pids) {
        int status = -1;
        CHECK(waitpid(pid, &status) == pid && status == 0);
    }
    unlink("/race.log");
}

struct Test {
    const char* name;
    void (*fn)();
};

}  // namespace

int main(int argc, char** argv) {
    current = "arguments";
    printf("  %-40s ", "argument passing");
    int before = failures;
    test_args(argc, argv);
    printf(failures == before ? ANSI_GREEN "ok" ANSI_RESET "\n" : "\n");

    const Test tests[] = {
        {"malloc/free stress", test_malloc},
        {"sbrk + demand paging", test_sbrk},
        {"file syscalls", test_files},
        {"bad pointers -> EFAULT", test_bad_pointers},
        {"threads + kernel mutex", test_threads},
        {"semaphore ping-pong", test_semaphores},
        {"pipe between threads", test_pipes},
        {"spawn/wait/redirect", test_spawn},
        {"kill a sleeping process", test_kill},
        {"fault isolation (7 crash kinds)", test_fault_isolation},
        {"6 concurrent processes", test_many_processes},
    };
    for (const Test& t : tests) {
        current = t.name;
        printf("  %-40s ", t.name);
        uint32_t start = uptime_ms();
        before = failures;
        t.fn();
        if (failures == before) printf(ANSI_GREEN "ok" ANSI_RESET " (%u ms)\n", uptime_ms() - start);
        else printf("\n");
    }
    return failures;
}
