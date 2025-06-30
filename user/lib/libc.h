// Minimal C library for x86 OS user programs.
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include "abi.h"

typedef int32_t ssize_t;

// Every program defines main with this signature.  (In a freestanding build
// main is not special-cased, so give it C linkage explicitly.)
extern "C" int main(int argc, char** argv);

#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

// syscalls
static inline int32_t syscall5(uint32_t n, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e) {
    int32_t r;
    asm volatile("int $0x80"
                 : "=a"(r)
                 : "a"(n), "b"(a), "c"(b), "d"(c), "S"(d), "D"(e)
                 : "memory");
    return r;
}
static inline int32_t syscall0(uint32_t n) { return syscall5(n, 0, 0, 0, 0, 0); }
static inline int32_t syscall1(uint32_t n, uint32_t a) { return syscall5(n, a, 0, 0, 0, 0); }
static inline int32_t syscall2(uint32_t n, uint32_t a, uint32_t b) { return syscall5(n, a, b, 0, 0, 0); }
static inline int32_t syscall3(uint32_t n, uint32_t a, uint32_t b, uint32_t c) { return syscall5(n, a, b, c, 0, 0); }

// process
[[noreturn]] void exit(int code);
int spawn(const char* path, const char* const* argv, const int fds[3] = nullptr);
int waitpid(int pid, int* status, int flags = 0);
int getpid();
int kill(int pid);
void* sbrk(intptr_t increment);
int sleep_ms(uint32_t ms);
uint32_t uptime_ms();
uint32_t time_now();
void yield();
int set_foreground(int pid);
int poweroff();
int reboot();
int sysinfo(SysInfo* out);
int threadlist(ThreadInfo* out, int max);

// files
ssize_t read(int fd, void* buf, size_t n);
ssize_t write(int fd, const void* buf, size_t n);
int open(const char* path, int flags);
int close(int fd);
int lseek(int fd, int offset, int whence);
int stat(const char* path, Stat* st);
int fstat(int fd, Stat* st);
int readdir(int fd, DirEntry* e);
int mkdir(const char* path);
int unlink(const char* path);
int rmdir(const char* path);
int rename(const char* from, const char* to);
int chdir(const char* path);
int getcwd(char* buf, size_t size);
int dup2(int oldfd, int newfd);
int pipe(int fds[2]);

// threads
typedef void (*thread_fn)(void*);
int thread_create(thread_fn fn, void* arg);  // returns tid
int thread_join(int tid); // returns the thread's exit code
[[noreturn]] void thread_exit(int code);
int gettid();
// Kernel-backed synchronization objects (blocking, FIFO).
int sem_create(int initial);
int sem_wait(int sem);
int sem_post(int sem);
int mutex_create();
int mutex_lock(int m);
int mutex_unlock(int m);
int handle_close(int h);

// string
extern "C" {
void* memcpy(void* dst, const void* src, size_t n);
void* memmove(void* dst, const void* src, size_t n);
void* memset(void* dst, int c, size_t n);
int memcmp(const void* a, const void* b, size_t n);
size_t strlen(const char* s);
int strcmp(const char* a, const char* b);
int strncmp(const char* a, const char* b, size_t n);
char* strcpy(char* dst, const char* src);
char* strncpy(char* dst, const char* src, size_t n);
char* strcat(char* dst, const char* src);
char* strchr(const char* s, int c);
char* strrchr(const char* s, int c);
char* strstr(const char* hay, const char* needle);
char* strdup(const char* s);
}
size_t strlcpy(char* dst, const char* src, size_t size);
const char* strerror(int err);

// stdlib
extern "C" {
void* malloc(size_t n);
void* calloc(size_t n, size_t size);
void* realloc(void* p, size_t n);
void free(void* p);
}
int atoi(const char* s);
long strtol(const char* s, char** end, int base);
int abs(int v);
uint32_t rand();
void srand(uint32_t seed);
struct MallocStats {
    size_t heap_bytes, used_bytes, free_bytes, allocations;
};
MallocStats malloc_stats();

// stdio
int printf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
int dprintf(int fd, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
int snprintf(char* buf, size_t size, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
int vsnprintf(char* buf, size_t size, const char* fmt, va_list ap);
int vdprintf(int fd, const char* fmt, va_list ap);
int puts(const char* s);
int putchar(int c);
// Reads one line (without the newline) from fd; returns length or -1 at EOF.
int read_line(int fd, char* buf, size_t size);

// Format a unix timestamp as "YYYY-MM-DD HH:MM:SS".
void format_time(uint32_t t, char* out, size_t size);

#define ANSI_RESET "\x1b[0m"
#define ANSI_BOLD "\x1b[1m"
#define ANSI_RED "\x1b[31m"
#define ANSI_GREEN "\x1b[32m"
#define ANSI_YELLOW "\x1b[33m"
#define ANSI_BLUE "\x1b[34m"
#define ANSI_MAGENTA "\x1b[35m"
#define ANSI_CYAN "\x1b[36m"
