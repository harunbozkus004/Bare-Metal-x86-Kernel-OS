// System call layer (int $0x80).  Arguments arrive in ebx, ecx, edx, esi,
// edi; the result goes back in eax (negative values are -errno).  Every user
// pointer is validated and copied through kernel buffers, so file system
// and driver code never touch user memory directly.
#include "proc/syscall.h"
#include "arch/cpu.h"
#include "arch/interrupts.h"
#include "arch/pit.h"
#include "core/power.h"
#include "drivers/ata.h"
#include "drivers/console.h"
#include "drivers/rtc.h"
#include "fs/pipe.h"
#include "fs/vfs.h"
#include "lib/printf.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "mm/layout.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "proc/kobject.h"
#include "proc/process.h"
#include "proc/usermem.h"
#include "sched/scheduler.h"
#include "sched/thread.h"

namespace {

constexpr size_t IO_CHUNK = 16 * 1024;

Process* self() { return current_thread()->process; }

// RAII reference to an open file of the current process.
struct FileRef {
    File* f;
    explicit FileRef(int fd) : f(process_get_file(self(), fd)) {}
    ~FileRef() {
        if (f) f->unref();
    }
};

// Copy a user path and make it absolute relative to the process's cwd.
int user_path(uint32_t uptr, char* out) {
    char raw[MAX_PATH_LEN];
    int n = copy_string_from_user(raw, reinterpret_cast<const char*>(uptr), sizeof(raw));
    if (n < 0) return n;
    return path_join(self()->cwd, raw, out, MAX_PATH_LEN);
}

KObject* get_handle(int h, KObject::Type type) {
    Process* p = self();
    if (h < 0 || h >= MAX_HANDLES) return nullptr;
    MutexGuard g(p->lock);
    KObject* o = p->handles[h];
    if (!o || o->type != type) return nullptr;
    o->ref();
    return o;
}

int add_handle(KObject* o) {
    Process* p = self();
    MutexGuard g(p->lock);
    for (int h = 0; h < MAX_HANDLES; h++) {
        if (!p->handles[h]) {
            p->handles[h] = o;
            return h;
        }
    }
    o->unref();
    return -EMFILE;
}

// process

int32_t sys_exit(uint32_t code, uint32_t, uint32_t, uint32_t, uint32_t) {
    process_kill(self(), (int)(code & 0xFF));
    thread_exit((int)(code & 0xFF));
}

int32_t sys_getpid(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return self()->pid; }
int32_t sys_gettid(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return current_thread()->tid; }

int32_t sys_spawn(uint32_t upath, uint32_t uargv, uint32_t ufds, uint32_t, uint32_t) {
    char raw[MAX_PATH_LEN], path[MAX_PATH_LEN];
    int n = copy_string_from_user(raw, reinterpret_cast<const char*>(upath), sizeof(raw));
    if (n < 0) return n;
    // Bare command names are looked up in /bin.
    if (!strchr(raw, '/')) {
        char tmp[MAX_PATH_LEN];
        snprintf(tmp, sizeof(tmp), "/bin/%s", raw);
        strlcpy(raw, tmp, sizeof(raw));
    }
    if (int err = path_join(self()->cwd, raw, path, sizeof(path))) return err;

    // Copy argv (array of string pointers) into one kernel buffer.
    char* strings = static_cast<char*>(kmalloc(4096));
    if (!strings) return -ENOMEM;
    const char* argv[MAX_ARGS + 1];
    int argc = 0, err = 0;
    size_t used = 0;
    for (; uargv; argc++) {
        uint32_t uptr;
        if ((err = copy_from_user(&uptr, reinterpret_cast<const uint32_t*>(uargv) + argc, 4))) break;
        if (!uptr) break;
        if (argc >= MAX_ARGS) {
            err = -E2BIG;
            break;
        }
        int len = copy_string_from_user(strings + used, reinterpret_cast<const char*>(uptr), 4096 - used);
        if (len < 0) {
            err = len == -ENAMETOOLONG ? -E2BIG : len;
            break;
        }
        argv[argc] = strings + used;
        used += len + 1;
    }
    argv[argc] = nullptr;
    if (argc == 0 && !err) {
        argv[0] = path;
        argv[1] = nullptr;
    }

    File* stdio[3] = {};
    if (!err && ufds) {
        int fds[3];
        if ((err = copy_from_user(fds, reinterpret_cast<const void*>(ufds), sizeof(fds))) == 0) {
            for (int i = 0; i < 3; i++) {
                if (fds[i] < 0) continue;
                stdio[i] = process_get_file(self(), fds[i]);
                if (!stdio[i]) err = -EBADF;
            }
        }
    }
    int pid = err ? err : process_spawn(path, argv, self(), stdio);
    for (File* f : stdio)
        if (f) f->unref();
    kfree(strings);
    return pid;
}

int32_t sys_waitpid(uint32_t pid, uint32_t ustatus, uint32_t flags, uint32_t, uint32_t) {
    if (ustatus && !user_range_ok(reinterpret_cast<void*>(ustatus), 4, true)) return -EFAULT;
    int status = 0;
    int r = process_wait(self(), (int)pid, &status, flags & WNOHANG);
    if (r > 0 && ustatus) copy_to_user(reinterpret_cast<void*>(ustatus), &status, 4);
    return r;
}

int32_t sys_kill(uint32_t pid, uint32_t, uint32_t, uint32_t, uint32_t) {
    Process* p = process_find((int)pid);
    if (!p || p->pid == 0) return -ESRCH;
    process_kill(p, 128 + 9);
    return 0;
}

int32_t sys_sbrk(uint32_t increment, uint32_t, uint32_t, uint32_t, uint32_t) {
    Process* p = self();
    MutexGuard g(p->lock);
    uintptr_t old = p->brk;
    int32_t inc = (int32_t)increment;
    uintptr_t nb = old + inc;
    if ((inc > 0 && nb < old) || (inc < 0 && nb > old) || nb < p->heap_start ||
        nb > USER_THREAD_STACKS_BOTTOM - 16 * 1024 * 1024)
        return -ENOMEM;
    if (nb < old)  // shrinking: give the pages back
        vmm_free_user_range(p->page_dir, align_up<uintptr_t>(nb, PAGE_SIZE), align_up<uintptr_t>(old, PAGE_SIZE));
    p->brk = nb;  // growing: pages are mapped on first touch (demand paging)
    return (int32_t)old;
}

int32_t sys_sleep(uint32_t ms, uint32_t, uint32_t, uint32_t, uint32_t) {
    thread_sleep_ms(ms);
    return current_thread()->killed ? -EINTR : 0;
}

int32_t sys_uptime(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return (int32_t)timer_ms(); }
int32_t sys_time(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return (int32_t)time_now(); }
int32_t sys_yield(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {
    thread_yield();
    return 0;
}

// threads

int32_t sys_thread_create(uint32_t trampoline, uint32_t fn, uint32_t arg, uint32_t, uint32_t) {
    if (trampoline < USER_START || trampoline >= USER_END) return -EFAULT;
    int err = 0;
    Thread* t = process_create_user_thread(self(), trampoline, fn, arg, &err);
    return t ? t->tid : err;
}

int32_t sys_thread_exit(uint32_t code, uint32_t, uint32_t, uint32_t, uint32_t) { thread_exit((int)code); }

int32_t sys_thread_join(uint32_t tid, uint32_t, uint32_t, uint32_t, uint32_t) {
    Process* p = self();
    Thread* target = nullptr;
    {
        IrqGuard g;
        for (Thread* t : p->threads) {
            if (t->tid == (int)tid) {
                target = t;
                break;
            }
        }
        if (!target || target == current_thread()) return -ESRCH;
        if (target->join_claimed) return -EINVAL;  // someone else is joining it
        target->join_claimed = true;
    }
    return thread_join(target);  // waits for the exit, then frees the thread
}

int32_t sys_sem_create(uint32_t initial, uint32_t, uint32_t, uint32_t, uint32_t) {
    auto* s = new KSemaphore((int)initial);
    return s ? add_handle(s) : -ENOMEM;
}

int32_t sys_sem_wait(uint32_t h, uint32_t, uint32_t, uint32_t, uint32_t) {
    auto* s = static_cast<KSemaphore*>(get_handle((int)h, KObject::Type::Semaphore));
    if (!s) return -EBADF;
    bool ok = s->sem.wait_interruptible();
    s->unref();
    return ok ? 0 : -EINTR;
}

int32_t sys_sem_post(uint32_t h, uint32_t, uint32_t, uint32_t, uint32_t) {
    auto* s = static_cast<KSemaphore*>(get_handle((int)h, KObject::Type::Semaphore));
    if (!s) return -EBADF;
    s->sem.post();
    s->unref();
    return 0;
}

int32_t sys_mutex_create(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {
    auto* m = new KMutex();
    return m ? add_handle(m) : -ENOMEM;
}

int32_t sys_mutex_lock(uint32_t h, uint32_t, uint32_t, uint32_t, uint32_t) {
    auto* m = static_cast<KMutex*>(get_handle((int)h, KObject::Type::Mutex));
    if (!m) return -EBADF;
    int r = 0;
    if (m->mutex.held_by_current()) r = -EBUSY;  // would deadlock
    else if (!m->mutex.lock_interruptible()) r = -EINTR;
    m->unref();
    return r;
}

int32_t sys_mutex_unlock(uint32_t h, uint32_t, uint32_t, uint32_t, uint32_t) {
    auto* m = static_cast<KMutex*>(get_handle((int)h, KObject::Type::Mutex));
    if (!m) return -EBADF;
    int r = 0;
    if (!m->mutex.held_by_current()) r = -EPERM;
    else m->mutex.unlock();
    m->unref();
    return r;
}

int32_t sys_handle_close(uint32_t h, uint32_t, uint32_t, uint32_t, uint32_t) {
    Process* p = self();
    if ((int)h < 0 || h >= MAX_HANDLES) return -EBADF;
    KObject* o;
    {
        MutexGuard g(p->lock);
        o = p->handles[h];
        p->handles[h] = nullptr;
    }
    if (!o) return -EBADF;
    o->unref();
    return 0;
}

// files

int32_t sys_read(uint32_t fd, uint32_t ubuf, uint32_t len, uint32_t, uint32_t) {
    FileRef ref((int)fd);
    if (!ref.f) return -EBADF;
    if (!user_range_ok(reinterpret_cast<void*>(ubuf), len, true)) return -EFAULT;
    size_t n = min<size_t>(len, IO_CHUNK);
    if (n == 0) return 0;
    void* kbuf = kmalloc(n);
    if (!kbuf) return -ENOMEM;
    ssize_t r = ref.f->read(kbuf, n);
    if (r > 0 && copy_to_user(reinterpret_cast<void*>(ubuf), kbuf, r)) r = -EFAULT;
    kfree(kbuf);
    return r;
}

int32_t sys_write(uint32_t fd, uint32_t ubuf, uint32_t len, uint32_t, uint32_t) {
    FileRef ref((int)fd);
    if (!ref.f) return -EBADF;
    if (!user_range_ok(reinterpret_cast<void*>(ubuf), len, false)) return -EFAULT;
    void* kbuf = kmalloc(min<size_t>(max<size_t>(len, 1), IO_CHUNK));
    if (!kbuf) return -ENOMEM;
    size_t done = 0;
    ssize_t r = 0;
    while (done < len) {
        size_t n = min<size_t>(len - done, IO_CHUNK);
        if (copy_from_user(kbuf, reinterpret_cast<const uint8_t*>(ubuf) + done, n)) {
            r = -EFAULT;
            break;
        }
        r = ref.f->write(kbuf, n);
        if (r <= 0) break;
        done += r;
        if ((size_t)r < n) break;
    }
    kfree(kbuf);
    return done ? (int32_t)done : r;
}

int32_t sys_open(uint32_t upath, uint32_t flags, uint32_t, uint32_t, uint32_t) {
    char path[MAX_PATH_LEN];
    if (int err = user_path(upath, path)) return err;
    int err;
    File* f = vfs_open(path, (int)flags, &err);
    if (!f) return err;
    int fd = process_alloc_fd(self(), f);
    if (fd < 0) f->unref();
    return fd;
}

int32_t sys_close(uint32_t fd, uint32_t, uint32_t, uint32_t, uint32_t) {
    Process* p = self();
    if (fd >= MAX_FDS) return -EBADF;
    File* f;
    {
        MutexGuard g(p->lock);
        f = p->fds[fd];
        p->fds[fd] = nullptr;
    }
    if (!f) return -EBADF;
    f->unref();
    return 0;
}

int32_t sys_dup2(uint32_t oldfd, uint32_t newfd, uint32_t, uint32_t, uint32_t) {
    Process* p = self();
    if (oldfd >= MAX_FDS || newfd >= MAX_FDS) return -EBADF;
    File* old = nullptr;
    {
        MutexGuard g(p->lock);
        File* f = p->fds[oldfd];
        if (!f) return -EBADF;
        if (oldfd == newfd) return (int32_t)newfd;
        f->ref();
        old = p->fds[newfd];
        p->fds[newfd] = f;
    }
    if (old) old->unref();
    return (int32_t)newfd;
}

int32_t sys_seek(uint32_t fd, uint32_t offset, uint32_t whence, uint32_t, uint32_t) {
    FileRef ref((int)fd);
    if (!ref.f) return -EBADF;
    return (int32_t)ref.f->seek((int32_t)offset, (int)whence);
}

int32_t sys_stat(uint32_t upath, uint32_t ust, uint32_t, uint32_t, uint32_t) {
    char path[MAX_PATH_LEN];
    if (int err = user_path(upath, path)) return err;
    Stat st;
    if (int err = vfs_stat(path, &st)) return err;
    return copy_to_user(reinterpret_cast<void*>(ust), &st, sizeof(st));
}

int32_t sys_fstat(uint32_t fd, uint32_t ust, uint32_t, uint32_t, uint32_t) {
    FileRef ref((int)fd);
    if (!ref.f) return -EBADF;
    Stat st;
    if (int err = ref.f->stat(&st)) return err;
    return copy_to_user(reinterpret_cast<void*>(ust), &st, sizeof(st));
}

int32_t sys_readdir(uint32_t fd, uint32_t uent, uint32_t, uint32_t, uint32_t) {
    FileRef ref((int)fd);
    if (!ref.f) return -EBADF;
    DirEntry e;
    int r = ref.f->readdir(&e);
    if (r == 1 && copy_to_user(reinterpret_cast<void*>(uent), &e, sizeof(e))) return -EFAULT;
    return r;
}

int32_t path_op(uint32_t upath, int (*op)(const char*)) {
    char path[MAX_PATH_LEN];
    if (int err = user_path(upath, path)) return err;
    return op(path);
}

int32_t sys_mkdir(uint32_t u, uint32_t, uint32_t, uint32_t, uint32_t) { return path_op(u, vfs_mkdir); }
int32_t sys_unlink(uint32_t u, uint32_t, uint32_t, uint32_t, uint32_t) { return path_op(u, vfs_unlink); }
int32_t sys_rmdir(uint32_t u, uint32_t, uint32_t, uint32_t, uint32_t) { return path_op(u, vfs_rmdir); }

int32_t sys_rename(uint32_t ufrom, uint32_t uto, uint32_t, uint32_t, uint32_t) {
    char from[MAX_PATH_LEN], to[MAX_PATH_LEN];
    if (int err = user_path(ufrom, from)) return err;
    if (int err = user_path(uto, to)) return err;
    return vfs_rename(from, to);
}

int32_t sys_chdir(uint32_t upath, uint32_t, uint32_t, uint32_t, uint32_t) {
    char path[MAX_PATH_LEN];
    if (int err = user_path(upath, path)) return err;
    Stat st;
    if (int err = vfs_stat(path, &st)) return err;
    if (st.type != FT_DIRECTORY) return -ENOTDIR;
    Process* p = self();
    MutexGuard g(p->lock);
    strlcpy(p->cwd, path, sizeof(p->cwd));
    return 0;
}

int32_t sys_getcwd(uint32_t ubuf, uint32_t size, uint32_t, uint32_t, uint32_t) {
    char cwd[MAX_PATH];
    {
        MutexGuard g(self()->lock);
        strlcpy(cwd, self()->cwd, sizeof(cwd));
    }
    size_t len = strlen(cwd) + 1;
    if (len > size) return -ENAMETOOLONG;
    return copy_to_user(reinterpret_cast<void*>(ubuf), cwd, len);
}

// system info

struct ThreadListCtx {
    ThreadInfo* out;
    uint32_t max, count;
};

int32_t sys_threadlist(uint32_t ubuf, uint32_t max, uint32_t, uint32_t, uint32_t) {
    if (max > 256) max = 256;
    if (!user_range_ok(reinterpret_cast<void*>(ubuf), max * sizeof(ThreadInfo), true)) return -EFAULT;
    auto* buf = static_cast<ThreadInfo*>(kzalloc(max * sizeof(ThreadInfo) + 1));
    if (!buf) return -ENOMEM;
    ThreadListCtx ctx{buf, max, 0};
    sched_for_each_thread(
        [](Thread* t, void* c) {
            auto* ctx = static_cast<ThreadListCtx*>(c);
            if (ctx->count >= ctx->max) return;
            ThreadInfo& i = ctx->out[ctx->count++];
            i.tid = t->tid;
            i.pid = t->process ? t->process->pid : 0;
            i.ppid = t->process && t->process->parent ? t->process->parent->pid : 0;
            i.state = (uint32_t)t->state;
            i.cpu_ms = (uint32_t)(t->cpu_ticks * 1000 / TIMER_HZ);
            i.switches = t->switches;
            strlcpy(i.name, t->name, sizeof(i.name));
            strlcpy(i.process, t->process ? t->process->name : "?", sizeof(i.process));
        },
        &ctx);
    int r = copy_to_user(reinterpret_cast<void*>(ubuf), buf, ctx.count * sizeof(ThreadInfo));
    kfree(buf);
    return r ? r : (int32_t)ctx.count;
}

int32_t sys_sysinfo(uint32_t uinfo, uint32_t, uint32_t, uint32_t, uint32_t) {
    SysInfo s{};
    s.uptime_ms = (uint32_t)timer_ms();
    s.total_frames = pmm_total_frames();
    s.free_frames = pmm_free_frames();
    HeapStats h = heap_stats();
    s.heap_size = h.heap_size;
    s.heap_used = h.used_bytes;
    s.heap_allocs = h.allocations;
    SchedStats ss = sched_stats();
    s.threads = ss.threads;
    s.context_switches_lo = (uint32_t)ss.context_switches;
    s.context_switches_hi = (uint32_t)(ss.context_switches >> 32);
    s.idle_ms = (uint32_t)(ss.idle_ticks * 1000 / TIMER_HZ);
    uint32_t procs = 0;
    process_for_each([](Process*, void* c) { (*static_cast<uint32_t*>(c))++; }, &procs);
    s.processes = procs;
    VmmStats v = vmm_stats();
    s.page_faults = v.page_faults;
    s.demand_pages = v.demand_pages;
    s.user_pages = v.user_pages_mapped;
    AtaStats a = ata_stats();
    s.disk_reads = a.sectors_read;
    s.disk_writes = a.sectors_written;
    s.disk_irqs = a.irqs;
    FsStats fs{};
    if (vfs_statfs(&fs) == 0) {
        s.cache_hits = fs.cache_hits;
        s.cache_misses = fs.cache_misses;
        s.fs_block_size = fs.block_size;
        s.fs_blocks_total = fs.blocks_total;
        s.fs_blocks_free = fs.blocks_free;
        s.fs_inodes_total = fs.inodes_total;
        s.fs_inodes_free = fs.inodes_free;
    }
    return copy_to_user(reinterpret_cast<void*>(uinfo), &s, sizeof(s));
}

int32_t sys_power(uint32_t mode, uint32_t, uint32_t, uint32_t, uint32_t) {
    vfs_sync();
    if (mode == POWER_REBOOT) power_reboot();
    power_off();
}

int32_t sys_setfg(uint32_t pid, uint32_t, uint32_t, uint32_t, uint32_t) {
    console_set_foreground((int)pid);
    return 0;
}

int32_t sys_pipe(uint32_t ufds, uint32_t, uint32_t, uint32_t, uint32_t) {
    if (!user_range_ok(reinterpret_cast<void*>(ufds), 2 * sizeof(int), true)) return -EFAULT;
    File *r, *w;
    if (int err = pipe_create(&r, &w)) return err;
    int fds[2] = {process_alloc_fd(self(), r), -1};
    if (fds[0] >= 0) fds[1] = process_alloc_fd(self(), w);
    if (fds[1] < 0) {
        if (fds[0] >= 0) sys_close(fds[0], 0, 0, 0, 0);
        else r->unref();
        w->unref();
        return -EMFILE;
    }
    return copy_to_user(reinterpret_cast<void*>(ufds), fds, sizeof(fds));
}

using SyscallFn = int32_t (*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);

const SyscallFn table[SYS_COUNT] = {
    nullptr,
    sys_exit, sys_read, sys_write, sys_open, sys_close, sys_seek, sys_stat, sys_fstat,
    sys_readdir, sys_mkdir, sys_unlink, sys_rmdir, sys_rename, sys_chdir, sys_getcwd,
    sys_spawn, sys_waitpid, sys_getpid, sys_kill, sys_sbrk, sys_sleep, sys_uptime, sys_time,
    sys_yield, sys_thread_create, sys_thread_exit, sys_thread_join, sys_gettid,
    sys_sem_create, sys_sem_wait, sys_sem_post, sys_mutex_create, sys_mutex_lock,
    sys_mutex_unlock, sys_handle_close, sys_threadlist, sys_sysinfo, sys_dup2, sys_power,
    sys_setfg, sys_pipe,
};

}  // namespace

void syscall_dispatch(InterruptFrame* f) {
    sti();  // system calls are preemptible
    uint32_t n = f->eax;
    int32_t r = -ENOSYS;
    if (n < SYS_COUNT && table[n]) r = table[n](f->ebx, f->ecx, f->edx, f->esi, f->edi);
    f->eax = (uint32_t)r;
    cli();
}
