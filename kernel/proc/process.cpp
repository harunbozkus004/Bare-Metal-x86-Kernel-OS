#include "proc/process.h"
#include "arch/gdt.h"
#include "arch/interrupts.h"
#include "arch/pit.h"
#include "core/panic.h"
#include "drivers/console.h"
#include "fs/vfs.h"
#include "lib/printf.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "mm/layout.h"
#include "mm/vmm.h"
#include "proc/elf.h"
#include "proc/kobject.h"
#include "proc/usermem.h"
#include "sched/scheduler.h"

extern "C" void thread_start_user();

namespace {

Process* kproc = nullptr;
IntrusiveList<Process, &Process::all_node> processes;
Spinlock table_lock("proctable");  // process list, parent links, states
int next_pid = 1;

const char* basename(const char* path) {
    const char* s = strrchr(path, '/');
    return s ? s + 1 : path;
}

// Build a thread whose first switch "returns" to ring 3 at eip with the
// given user stack pointer.
Thread* make_user_thread(Process* p, const char* name, uintptr_t eip, uintptr_t esp) {
    Thread* t = thread_alloc(name, p);
    if (!t) return nullptr;
    auto* f = reinterpret_cast<InterruptFrame*>(t->kstack_top() - sizeof(InterruptFrame));
    memset(f, 0, sizeof(*f));
    f->gs = f->fs = f->es = f->ds = USER_DS;
    f->cs = USER_CS;
    f->eip = eip;
    f->eflags = 0x202;  // IF set
    f->user_esp = esp;
    f->user_ss = USER_DS;
    uint32_t* sp = reinterpret_cast<uint32_t*>(f);
    *--sp = reinterpret_cast<uint32_t>(thread_start_user);
    for (int i = 0; i < 4; i++) *--sp = 0;  // ebp, ebx, esi, edi
    t->saved_esp = reinterpret_cast<uint32_t>(sp);
    return t;
}

void release_resources(Process* p) {
    for (auto& f : p->fds) {
        if (f) f->unref();
        f = nullptr;
    }
    for (auto& h : p->handles) {
        if (h) h->unref();
        h = nullptr;
    }
}

void destroy_process(Process* p) {
    release_resources(p);
    while (Thread* t = p->threads.front()) thread_free(t);
    if (p->page_dir) vmm_destroy_address_space(p->page_dir);
    delete p;
}

}  // namespace

void process_init() {
    kproc = new Process();
    kproc->pid = 0;
    strlcpy(kproc->name, "kernel", sizeof(kproc->name));
    kproc->page_dir = vmm_kernel_directory();
    processes.push_back(kproc);
}

Process* kernel_process() { return kproc; }

Process* process_find(int pid) {
    SpinlockGuard g(table_lock);
    for (Process* p : processes)
        if (p->pid == pid) return p;
    return nullptr;
}

void process_for_each(void (*fn)(Process*, void*), void* ctx) {
    SpinlockGuard g(table_lock);
    for (Process* p : processes) fn(p, ctx);
}

void process_add_thread(Process* p, Thread* t) {
    IrqGuard g;
    t->process = p;
    p->threads.push_back(t);
    p->live_threads++;
}

void process_remove_thread(Process* p, Thread* t) {
    IrqGuard g;
    p->threads.remove(t);
}

bool process_release_thread(Thread* t) {
    Process* p = t->process;
    bool last;
    {
        IrqGuard g;
        last = --p->live_threads == 0;
        if (last && !p->exiting) p->exit_code = t->exit_code;
    }
    if (p == kproc) return false;
    if (t->user_stack_slot >= 0) {
        uintptr_t base = USER_THREAD_STACKS_BOTTOM + t->user_stack_slot * USER_THREAD_STACK_SIZE;
        vmm_free_user_range(p->page_dir, base, base + USER_THREAD_STACK_SIZE);
        MutexGuard g(p->lock);
        p->stack_slots &= ~(1u << t->user_stack_slot);
    }
    if (last) {
        // Last thread out turns off the lights: files, handles, user memory.
        release_resources(p);
        vmm_free_user_range(p->page_dir, USER_START, USER_END);
        if (console_foreground() == p->pid) console_set_foreground(0);
    }
    return last;
}

void process_mark_zombie(Process* p) {
    SpinlockGuard g(table_lock);
    p->state = ProcessState::Zombie;
    bool orphan_zombies = false;
    for (Process* c : processes) {
        if (c->parent == p) {
            c->parent = kproc;  // orphans are adopted by the kernel (kmain reaps them)
            orphan_zombies |= c->state == ProcessState::Zombie;
        }
    }
    if (orphan_zombies) kproc->child_waiters.wake_all();
    if (p->parent) p->parent->child_waiters.wake_all();
}

void process_kill(Process* p, int exit_code) {
    IrqGuard g;  // irq-safe: also used by the Ctrl-C handler
    if (p == kproc || p->state == ProcessState::Zombie) return;
    if (!p->exiting) {
        p->exiting = true;
        p->exit_code = exit_code;
    }
    for (Thread* t : p->threads)
        if (t->state != ThreadState::Zombie) thread_kill(t);
}

bool process_is_demand_address(Process* p, uintptr_t addr) {
    if (addr >= p->heap_start && addr < p->brk) return true;
    if (addr >= USER_STACK_TOP - USER_STACK_MAX + PAGE_SIZE && addr < USER_STACK_TOP) return true;
    if (addr >= USER_THREAD_STACKS_BOTTOM && addr < USER_THREAD_STACKS_TOP) {
        uint32_t slot = (addr - USER_THREAD_STACKS_BOTTOM) / USER_THREAD_STACK_SIZE;
        uintptr_t base = USER_THREAD_STACKS_BOTTOM + slot * USER_THREAD_STACK_SIZE;
        return (p->stack_slots & (1u << slot)) && addr >= base + PAGE_SIZE;  // lowest page = guard
    }
    return false;
}

// spawn

namespace {

int load_elf(File* f, Process* p, uintptr_t* entry) {
    Elf32Header eh;
    if (f->read(&eh, sizeof(eh)) != sizeof(eh)) return -ENOEXEC;
    if (memcmp(eh.ident, "\x7f" "ELF", 4) != 0 || eh.ident[4] != 1 || eh.ident[5] != 1 ||
        eh.type != ET_EXEC || eh.machine != EM_386 || eh.phnum == 0 || eh.phnum > 16 ||
        eh.phentsize != sizeof(Elf32ProgramHeader))
        return -ENOEXEC;
    Elf32ProgramHeader ph[16];
    if (f->seek(eh.phoff, SEEK_SET) < 0) return -ENOEXEC;
    if (f->read(ph, eh.phnum * sizeof(Elf32ProgramHeader)) != (ssize_t)(eh.phnum * sizeof(Elf32ProgramHeader)))
        return -ENOEXEC;

    auto* buf = static_cast<uint8_t*>(kmalloc(PAGE_SIZE));
    if (!buf) return -ENOMEM;
    int err = 0;
    uintptr_t image_end = 0;
    for (int i = 0; i < eh.phnum && !err; i++) {
        const Elf32ProgramHeader& s = ph[i];
        if (s.type != PT_LOAD || s.memsz == 0) continue;
        if (s.vaddr < USER_START || s.memsz > USER_THREAD_STACKS_BOTTOM - s.vaddr ||
            s.vaddr + s.memsz > USER_THREAD_STACKS_BOTTOM || s.filesz > s.memsz) {
            err = -ENOEXEC;
            break;
        }
        uint32_t flags = PTE_USER | ((s.flags & PF_W) ? PTE_WRITE : 0);
        // Map (zeroed) pages for the whole segment, then copy the file part.
        for (uintptr_t va = align_down<uintptr_t>(s.vaddr, PAGE_SIZE); va < s.vaddr + s.memsz; va += PAGE_SIZE) {
            if (!vmm_translate(p->page_dir, va, nullptr) && !vmm_alloc_page(p->page_dir, va, flags)) {
                err = -ENOMEM;
                break;
            }
        }
        if (err) break;
        if (f->seek(s.offset, SEEK_SET) < 0) err = -ENOEXEC;
        for (uint32_t done = 0; !err && done < s.filesz;) {
            uint32_t n = min<uint32_t>(PAGE_SIZE, s.filesz - done);
            if (f->read(buf, n) != (ssize_t)n) err = -ENOEXEC;
            else err = write_to_address_space(p->page_dir, s.vaddr + done, buf, n, flags);
            done += n;
        }
        image_end = max<uintptr_t>(image_end, s.vaddr + s.memsz);
    }
    kfree(buf);
    if (err) return err;
    if (eh.entry < USER_START || eh.entry >= image_end) return -ENOEXEC;
    p->image_end = image_end;
    p->heap_start = p->brk = align_up<uintptr_t>(image_end, PAGE_SIZE);
    *entry = eh.entry;
    return 0;
}

// Lay out argc/argv on the new process's stack:
//   [strings...] [argv[0..argc-1], NULL] [argv] [argc] [fake return addr] <- esp
int build_user_stack(Process* p, const char* const* argv, uintptr_t* esp_out) {
    int argc = 0;
    size_t bytes = 0;
    while (argv && argv[argc]) {
        if (argc >= MAX_ARGS) return -E2BIG;
        bytes += strlen(argv[argc]) + 1;
        argc++;
    }
    if (bytes > 4096) return -E2BIG;
    uintptr_t sp = USER_STACK_TOP;
    uintptr_t ptrs[MAX_ARGS + 1];
    for (int i = argc - 1; i >= 0; i--) {
        size_t len = strlen(argv[i]) + 1;
        sp -= len;
        if (int err = write_to_address_space(p->page_dir, sp, argv[i], len, PTE_USER | PTE_WRITE)) return err;
        ptrs[i] = sp;
    }
    ptrs[argc] = 0;
    sp &= ~(uintptr_t)15;
    sp -= (argc + 1) * sizeof(uintptr_t);
    if (int err = write_to_address_space(p->page_dir, sp, ptrs, (argc + 1) * sizeof(uintptr_t), PTE_USER | PTE_WRITE))
        return err;
    uintptr_t argv_ptr = sp;
    uint32_t frame[3] = {0, (uint32_t)argc, (uint32_t)argv_ptr};
    sp -= sizeof(frame);
    if (int err = write_to_address_space(p->page_dir, sp, frame, sizeof(frame), PTE_USER | PTE_WRITE)) return err;
    *esp_out = sp;
    return 0;
}

}  // namespace

int process_spawn(const char* path, const char* const* argv, Process* parent, File* stdio[3]) {
    int err = 0;
    File* f = vfs_open(path, O_RDONLY, &err);
    if (!f) return err;
    Stat st;
    if (f->stat(&st) || st.type != FT_REGULAR) {
        f->unref();
        return -ENOEXEC;
    }
    Process* p = new Process();
    p->page_dir = vmm_create_address_space();
    if (!p->page_dir) {
        f->unref();
        delete p;
        return -ENOMEM;
    }
    uintptr_t entry = 0, esp = 0;
    err = load_elf(f, p, &entry);
    f->unref();
    if (!err) err = build_user_stack(p, argv, &esp);
    if (err) {
        destroy_process(p);
        return err;
    }

    strlcpy(p->name, basename(path), sizeof(p->name));
    strlcpy(p->cwd, parent && parent != kproc ? parent->cwd : "/", sizeof(p->cwd));
    for (int i = 0; i < 3; i++) {
        File* s = stdio && stdio[i] ? stdio[i] : (parent ? parent->fds[i] : nullptr);
        if (s) s->ref();
        else s = console_file_open();
        p->fds[i] = s;
    }

    Thread* t = make_user_thread(p, p->name, entry, esp);
    if (!t) {
        destroy_process(p);
        return -ENOMEM;
    }
    {
        SpinlockGuard g(table_lock);
        p->pid = next_pid++;
        p->parent = parent ? parent : kproc;
        p->start_ms = timer_ms();
        processes.push_back(p);
    }
    sched_make_ready(t);
    return p->pid;
}

int process_wait(Process* self, int pid, int* status, bool nohang) {
    table_lock.lock();
    for (;;) {
        bool has_child = false;
        Process* zombie = nullptr;
        for (Process* p : processes) {
            if (p->parent != self || (pid != -1 && p->pid != pid)) continue;
            has_child = true;
            if (p->state == ProcessState::Zombie) {
                zombie = p;
                break;
            }
        }
        if (!has_child) {
            table_lock.unlock();
            return -ECHILD;
        }
        if (zombie) {
            processes.remove(zombie);
            table_lock.unlock();
            int found = zombie->pid;
            if (status) *status = zombie->exit_code;
            destroy_process(zombie);
            return found;
        }
        if (nohang) {
            table_lock.unlock();
            return 0;
        }
        if (!self->child_waiters.wait(table_lock, self != kproc)) {
            table_lock.unlock();
            return -EINTR;
        }
    }
}

Thread* process_create_user_thread(Process* p, uintptr_t entry, uintptr_t arg0, uintptr_t arg1, int* err) {
    int slot = -1;
    {
        MutexGuard g(p->lock);
        for (int i = 0; i < USER_MAX_THREADS; i++) {
            if (!(p->stack_slots & (1u << i))) {
                p->stack_slots |= 1u << i;
                slot = i;
                break;
            }
        }
    }
    if (slot < 0) {
        *err = -EAGAIN;
        return nullptr;
    }
    uintptr_t top = USER_THREAD_STACKS_BOTTOM + (slot + 1) * USER_THREAD_STACK_SIZE;
    uint32_t frame[3] = {0, (uint32_t)arg0, (uint32_t)arg1};  // [ret][arg0][arg1]
    uintptr_t esp = top - sizeof(frame);
    char name[32];
    snprintf(name, sizeof(name), "%s.%d", p->name, slot + 1);
    Thread* t = nullptr;
    if (write_to_address_space(p->page_dir, esp, frame, sizeof(frame), PTE_USER | PTE_WRITE) == 0)
        t = make_user_thread(p, name, entry, esp);
    if (!t) {
        MutexGuard g(p->lock);
        p->stack_slots &= ~(1u << slot);
        *err = -ENOMEM;
        return nullptr;
    }
    t->user_stack_slot = slot;
    sched_make_ready(t);
    return t;
}

int process_alloc_fd(Process* p, File* f) {
    MutexGuard g(p->lock);
    for (int fd = 0; fd < MAX_FDS; fd++) {
        if (!p->fds[fd]) {
            p->fds[fd] = f;
            return fd;
        }
    }
    return -EMFILE;
}

File* process_get_file(Process* p, int fd) {
    if (fd < 0 || fd >= MAX_FDS) return nullptr;
    MutexGuard g(p->lock);
    File* f = p->fds[fd];
    if (f) f->ref();
    return f;
}
