// Fallback shell that runs in ring 0 when there is no disk or /bin/sh.
#include "core/kshell.h"
#include "arch/pit.h"
#include "core/power.h"
#include "core/tests.h"
#include "drivers/console.h"
#include "fs/vfs.h"
#include "lib/printf.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "proc/process.h"
#include "sched/scheduler.h"
#include "sched/thread.h"

namespace {

void cmd_ps() {
    kprintf("  TID  PID  STATE     CPU(ms)  NAME\n");
    sched_for_each_thread(
        [](Thread* t, void*) {
            kprintf("%5d %4d  %-8s %8u  %s\n", t->tid, t->process ? t->process->pid : 0,
                    thread_state_name(t->state), (unsigned)(t->cpu_ticks * 1000 / TIMER_HZ), t->name);
        },
        nullptr);
}

void cmd_mem() {
    HeapStats h = heap_stats();
    VmmStats v = vmm_stats();
    kprintf("physical: %u / %u KiB free\n", (unsigned)pmm_free_frames() * 4, (unsigned)pmm_total_frames() * 4);
    kprintf("heap:     %u KiB mapped, %u bytes used in %u allocations\n", (unsigned)(h.heap_size / 1024),
            (unsigned)h.used_bytes, (unsigned)h.allocations);
    kprintf("paging:   %u faults, %u demand-paged, %u user pages\n", v.page_faults, v.demand_pages,
            v.user_pages_mapped);
}

void cmd_ls(const char* path) {
    int err;
    File* f = vfs_open(path, O_RDONLY | O_DIRECTORY, &err);
    if (!f) {
        kprintf("ls: %s: %s\n", path, strerror(err));
        return;
    }
    DirEntry e;
    while (f->readdir(&e) == 1) kprintf("%s%s\n", e.name, e.type == FT_DIRECTORY ? "/" : "");
    f->unref();
}

void cmd_cat(const char* path) {
    int err;
    File* f = vfs_open(path, O_RDONLY, &err);
    if (!f) {
        kprintf("cat: %s: %s\n", path, strerror(err));
        return;
    }
    char buf[512];
    ssize_t n;
    while ((n = f->read(buf, sizeof(buf))) > 0) console_write(buf, n);
    f->unref();
}

void cmd_run(char* args) {
    const char* argv[MAX_ARGS + 1];
    int argc = 0;
    for (char* p = args; *p && argc < MAX_ARGS;) {
        while (*p == ' ') *p++ = 0;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ') p++;
    }
    argv[argc] = nullptr;
    if (!argc) return;
    int pid = process_spawn(argv[0], argv, kernel_process(), nullptr);
    if (pid < 0) {
        kprintf("run: %s: %s\n", argv[0], strerror(pid));
        return;
    }
    console_set_foreground(pid);
    int status = 0;
    process_wait(kernel_process(), pid, &status, false);
    console_set_foreground(0);
    kprintf("[pid %d exited with status %d]\n", pid, status);
}

}  // namespace

void kshell_run() {
    kprintf("\n\x1b[1mkernel shell\x1b[0m (type 'help')\n");
    char line[256];
    for (;;) {
        kprintf("\x1b[33mkshell>\x1b[0m ");
        ssize_t n = console_read(line, sizeof(line) - 1);
        if (n <= 0) continue;
        line[n] = 0;
        if (n && line[n - 1] == '\n') line[n - 1] = 0;
        char* arg = strchr(line, ' ');
        if (arg) *arg++ = 0;
        else arg = line + strlen(line);
        if (!line[0]) continue;
        if (!strcmp(line, "help")) {
            kprintf("ps, mem, ls [dir], cat <file>, run <prog> [args], tests, uptime, reboot, poweroff\n");
        } else if (!strcmp(line, "ps")) {
            cmd_ps();
        } else if (!strcmp(line, "mem")) {
            cmd_mem();
        } else if (!strcmp(line, "ls")) {
            cmd_ls(*arg ? arg : "/");
        } else if (!strcmp(line, "cat")) {
            cmd_cat(arg);
        } else if (!strcmp(line, "run")) {
            cmd_run(arg);
        } else if (!strcmp(line, "tests")) {
            run_kernel_tests();
        } else if (!strcmp(line, "uptime")) {
            kprintf("%u ms\n", (unsigned)timer_ms());
        } else if (!strcmp(line, "reboot")) {
            power_reboot();
        } else if (!strcmp(line, "poweroff")) {
            power_off();
        } else {
            kprintf("unknown command: %s\n", line);
        }
    }
}
