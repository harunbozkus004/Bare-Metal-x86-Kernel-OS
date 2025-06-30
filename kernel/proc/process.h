#pragma once
#include "lib/list.h"
#include "sched/sync.h"
#include "sched/thread.h"

class File;
struct KObject;

constexpr int MAX_FDS = 32;
constexpr int MAX_HANDLES = 64;
constexpr int MAX_PATH = 256;
constexpr int MAX_ARGS = 32;

enum class ProcessState : uint8_t { Running, Zombie };

// A process is an address space plus resources (open files, sync handles,
// working directory) shared by one or more threads.  pid 0 is the kernel
// itself; its threads run only in ring 0 on the kernel page directory.
struct Process {
    int pid = 0;
    char name[32] = {};
    ProcessState state = ProcessState::Running;
    int exit_code = 0;
    bool exiting = false;
    uintptr_t page_dir = 0;  // physical address of the page directory
    Process* parent = nullptr;
    uint64_t start_ms = 0;

    IntrusiveList<Thread, &Thread::proc_node> threads;
    int live_threads = 0;
    WaitQueue child_waiters;  // the process's threads waiting in waitpid()

    Mutex lock{"process"};

    // User memory layout.
    uintptr_t image_end = 0; // end of the highest ELF segment
    uintptr_t heap_start = 0;  // first byte of the brk heap
    uintptr_t brk = 0; // current program break
    uint32_t stack_slots = 0;  // bitmap of extra thread stacks in use

    File* fds[MAX_FDS] = {};
    char cwd[MAX_PATH] = "/";
    KObject* handles[MAX_HANDLES] = {};

    ListNode all_node;
};

void process_init();
Process* kernel_process();
Process* process_find(int pid);
void process_for_each(void (*fn)(Process*, void*), void* ctx);

void process_add_thread(Process* p, Thread* t);
void process_remove_thread(Process* p, Thread* t);
// Called by thread_exit() with interrupts enabled; returns true if this was
// the process's last thread (its resources have then been released).
bool process_release_thread(Thread* t);
// Called by thread_exit() with interrupts disabled for the last thread.
void process_mark_zombie(Process* p);

// Terminate every thread of p (they exit on their way back to user mode, or
// immediately if blocked interruptibly).
void process_kill(Process* p, int exit_code);

// True if addr lies in a region that is backed on demand (heap, stacks).
bool process_is_demand_address(Process* p, uintptr_t addr);

// Load an ELF executable into a new process.  fds[0..2] of the child are
// taken from stdio (or inherited from the parent when null).
int process_spawn(const char* path, const char* const* argv, Process* parent, File* stdio[3]);
// Wait for a child to exit.  pid == -1 waits for any child.  Returns the
// child's pid, 0 if nohang and nothing exited, or a negative error.
int process_wait(Process* self, int pid, int* status, bool nohang);

// Start an additional user thread in p at entry with the given stack args.
Thread* process_create_user_thread(Process* p, uintptr_t entry, uintptr_t arg0, uintptr_t arg1, int* err);

// fd table helpers
int process_alloc_fd(Process* p, File* f);
File* process_get_file(Process* p, int fd);
