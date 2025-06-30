// Kernel <-> user space ABI: system call numbers, flags and the structures
// passed through system calls.  Included by both the kernel and user libc.
#pragma once
#include <stdint.h>

enum Syscall : uint32_t {
    SYS_EXIT = 1, // (code)                       exit the whole process
    SYS_READ = 2, // (fd, buf, len)
    SYS_WRITE = 3, // (fd, buf, len)
    SYS_OPEN = 4, // (path, flags)                -> fd
    SYS_CLOSE = 5, // (fd)
    SYS_SEEK = 6, // (fd, offset, whence)         -> new offset
    SYS_STAT = 7, // (path, Stat*)
    SYS_FSTAT = 8, // (fd, Stat*)
    SYS_READDIR = 9, // (fd, DirEntry*)              -> 1 entry, 0 end
    SYS_MKDIR = 10, // (path)
    SYS_UNLINK = 11, // (path)
    SYS_RMDIR = 12, // (path)
    SYS_RENAME = 13, // (from, to)
    SYS_CHDIR = 14, // (path)
    SYS_GETCWD = 15, // (buf, size)
    SYS_SPAWN = 16, // (path, argv, int fds[3] or 0)  -> pid
    SYS_WAITPID = 17, // (pid, int* status, flags)    -> pid
    SYS_GETPID = 18, // ()
    SYS_KILL = 19, // (pid)
    SYS_SBRK = 20, // (increment)                  -> old break
    SYS_SLEEP = 21, // (milliseconds)
    SYS_UPTIME = 22, // ()                           -> milliseconds since boot
    SYS_TIME = 23, // ()                           -> seconds since 1970
    SYS_YIELD = 24, // ()
    SYS_THREAD_CREATE = 25,// (trampoline, fn, arg)        -> tid
    SYS_THREAD_EXIT = 26,  // (code)
    SYS_THREAD_JOIN = 27,  // (tid)                        -> exit code
    SYS_GETTID = 28, // ()
    SYS_SEM_CREATE = 29, // (initial value)              -> handle
    SYS_SEM_WAIT = 30, // (handle)
    SYS_SEM_POST = 31, // (handle)
    SYS_MUTEX_CREATE = 32, // ()                           -> handle
    SYS_MUTEX_LOCK = 33, // (handle)
    SYS_MUTEX_UNLOCK = 34, // (handle)
    SYS_HANDLE_CLOSE = 35, // (handle)
    SYS_THREADLIST = 36, // (ThreadInfo*, max)           -> count
    SYS_SYSINFO = 37, // (SysInfo*)
    SYS_DUP2 = 38, // (oldfd, newfd)
    SYS_POWER = 39, // (POWER_OFF / POWER_REBOOT)
    SYS_SETFG = 40, // (pid) process that receives Ctrl-C
    SYS_PIPE = 41, // (int fds[2])                 fds[0] read end, fds[1] write end
    SYS_COUNT
};

// open() flags
#define O_RDONLY 0x0
#define O_WRONLY 0x1
#define O_RDWR 0x2
#define O_ACCMODE 0x3
#define O_CREAT 0x40
#define O_TRUNC 0x200
#define O_APPEND 0x400
#define O_DIRECTORY 0x10000

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

#define WNOHANG 1
#define POWER_OFF 0
#define POWER_REBOOT 1

enum FileType : uint8_t { FT_UNKNOWN = 0, FT_REGULAR = 1, FT_DIRECTORY = 2, FT_CHARDEV = 3, FT_PIPE = 4 };

struct Stat {
    uint32_t ino;
    uint32_t type;  // FileType
    uint32_t mode;  // permission bits
    uint32_t size;
    uint32_t nlink;
    uint32_t blocks;  // 512-byte sectors in use
    uint32_t mtime;
};

struct DirEntry {
    uint32_t ino;
    uint32_t type;  // FileType
    char name[256];
};

enum ThreadInfoState : uint32_t {
    TS_NEW, TS_READY, TS_RUNNING, TS_BLOCKED, TS_SLEEPING, TS_ZOMBIE
};

struct ThreadInfo {
    int32_t tid;
    int32_t pid;
    int32_t ppid;
    uint32_t state;
    uint32_t cpu_ms;
    uint32_t switches;
    char name[32];
    char process[32];
};

struct SysInfo {
    uint32_t uptime_ms;
    uint32_t total_frames, free_frames;  // 4 KiB physical frames
    uint32_t heap_size, heap_used, heap_allocs;
    uint32_t processes, threads;
    uint32_t context_switches_lo, context_switches_hi;
    uint32_t idle_ms;
    uint32_t page_faults, demand_pages, user_pages;
    uint32_t disk_reads, disk_writes, disk_irqs;
    uint32_t cache_hits, cache_misses;
    uint32_t fs_block_size, fs_blocks_total, fs_blocks_free, fs_inodes_total, fs_inodes_free;
};

// Error numbers returned (negated) by system calls.
#define EPERM 1
#define ENOENT 2
#define ESRCH 3
#define EINTR 4
#define EIO 5
#define E2BIG 7
#define ENOEXEC 8
#define EBADF 9
#define ECHILD 10
#define EAGAIN 11
#define ENOMEM 12
#define EFAULT 14
#define EBUSY 16
#define EEXIST 17
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define EMFILE 24
#define EFBIG 27
#define ENOSPC 28
#define EPIPE 32
#define ESPIPE 29
#define EROFS 30
#define ENAMETOOLONG 36
#define ENOSYS 38
#define ENOTEMPTY 39
