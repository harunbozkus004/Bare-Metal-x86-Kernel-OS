// Thin wrappers around the int $0x80 system calls.
#include "libc.h"

#define U(x) ((uint32_t)(uintptr_t)(x))

int spawn(const char* path, const char* const* argv, const int fds[3]) {
    return syscall3(SYS_SPAWN, U(path), U(argv), U(fds));
}
int waitpid(int pid, int* status, int flags) { return syscall3(SYS_WAITPID, (uint32_t)pid, U(status), (uint32_t)flags); }
int getpid() { return syscall0(SYS_GETPID); }
int kill(int pid) { return syscall1(SYS_KILL, (uint32_t)pid); }
void* sbrk(intptr_t inc) {
    int32_t r = syscall1(SYS_SBRK, (uint32_t)inc);
    if ((uint32_t)r >= 0xFFFFF000u) return (void*)-1;
    return (void*)(uintptr_t)(uint32_t)r;
}
int sleep_ms(uint32_t ms) { return syscall1(SYS_SLEEP, ms); }
uint32_t uptime_ms() { return (uint32_t)syscall0(SYS_UPTIME); }
uint32_t time_now() { return (uint32_t)syscall0(SYS_TIME); }
void yield() { syscall0(SYS_YIELD); }
int set_foreground(int pid) { return syscall1(SYS_SETFG, (uint32_t)pid); }
int poweroff() { return syscall1(SYS_POWER, POWER_OFF); }
int reboot() { return syscall1(SYS_POWER, POWER_REBOOT); }
int sysinfo(SysInfo* out) { return syscall1(SYS_SYSINFO, U(out)); }
int threadlist(ThreadInfo* out, int max) { return syscall2(SYS_THREADLIST, U(out), (uint32_t)max); }

ssize_t read(int fd, void* buf, size_t n) { return syscall3(SYS_READ, (uint32_t)fd, U(buf), n); }
ssize_t write(int fd, const void* buf, size_t n) { return syscall3(SYS_WRITE, (uint32_t)fd, U(buf), n); }
int open(const char* path, int flags) { return syscall2(SYS_OPEN, U(path), (uint32_t)flags); }
int close(int fd) { return syscall1(SYS_CLOSE, (uint32_t)fd); }
int lseek(int fd, int off, int whence) { return syscall3(SYS_SEEK, (uint32_t)fd, (uint32_t)off, (uint32_t)whence); }
int stat(const char* path, Stat* st) { return syscall2(SYS_STAT, U(path), U(st)); }
int fstat(int fd, Stat* st) { return syscall2(SYS_FSTAT, (uint32_t)fd, U(st)); }
int readdir(int fd, DirEntry* e) { return syscall2(SYS_READDIR, (uint32_t)fd, U(e)); }
int mkdir(const char* path) { return syscall1(SYS_MKDIR, U(path)); }
int unlink(const char* path) { return syscall1(SYS_UNLINK, U(path)); }
int rmdir(const char* path) { return syscall1(SYS_RMDIR, U(path)); }
int rename(const char* from, const char* to) { return syscall2(SYS_RENAME, U(from), U(to)); }
int chdir(const char* path) { return syscall1(SYS_CHDIR, U(path)); }
int getcwd(char* buf, size_t size) { return syscall2(SYS_GETCWD, U(buf), size); }
int dup2(int oldfd, int newfd) { return syscall2(SYS_DUP2, (uint32_t)oldfd, (uint32_t)newfd); }
int pipe(int fds[2]) { return syscall1(SYS_PIPE, U(fds)); }

extern "C" void __thread_entry(thread_fn fn, void* arg);
int thread_create(thread_fn fn, void* arg) {
    return syscall3(SYS_THREAD_CREATE, U(&__thread_entry), U(fn), U(arg));
}
int thread_join(int tid) { return syscall1(SYS_THREAD_JOIN, (uint32_t)tid); }
void thread_exit(int code) {
    syscall1(SYS_THREAD_EXIT, (uint32_t)code);
    __builtin_unreachable();
}
int gettid() { return syscall0(SYS_GETTID); }
int sem_create(int initial) { return syscall1(SYS_SEM_CREATE, (uint32_t)initial); }
int sem_wait(int s) { return syscall1(SYS_SEM_WAIT, (uint32_t)s); }
int sem_post(int s) { return syscall1(SYS_SEM_POST, (uint32_t)s); }
int mutex_create() { return syscall0(SYS_MUTEX_CREATE); }
int mutex_lock(int m) { return syscall1(SYS_MUTEX_LOCK, (uint32_t)m); }
int mutex_unlock(int m) { return syscall1(SYS_MUTEX_UNLOCK, (uint32_t)m); }
int handle_close(int h) { return syscall1(SYS_HANDLE_CLOSE, (uint32_t)h); }
