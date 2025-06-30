#include "arch/cpu.h"
#include "arch/gdt.h"
#include "arch/interrupts.h"
#include "arch/pic.h"
#include "arch/pit.h"
#include "core/kshell.h"
#include "core/multiboot.h"
#include "core/panic.h"
#include "core/power.h"
#include "core/tests.h"
#include "drivers/ata.h"
#include "drivers/console.h"
#include "drivers/keyboard.h"
#include "drivers/rtc.h"
#include "drivers/serial.h"
#include "fs/vfs.h"
#include "lib/printf.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "mm/layout.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "proc/process.h"
#include "sched/scheduler.h"
#include "sched/thread.h"

void run_global_constructors();

namespace {

char cmdline[256];
MemoryRegion regions[32];
int region_count = 0;

// Copy what we need out of the multiboot structures before the physical
// allocator is set up (they live in memory it would otherwise hand out).
void parse_multiboot(uint32_t magic, uint32_t mbi_phys) {
    if (magic != MULTIBOOT_BOOTLOADER_MAGIC) panic("not booted by a multiboot loader (magic %08x)", magic);
    auto* mbi = static_cast<const MultibootInfo*>(phys_to_virt(mbi_phys));
    if (mbi->flags & MB_INFO_CMDLINE)
        strlcpy(cmdline, static_cast<const char*>(phys_to_virt(mbi->cmdline)), sizeof(cmdline));
    if (mbi->flags & MB_INFO_MMAP) {
        uintptr_t p = mbi->mmap_addr, end = mbi->mmap_addr + mbi->mmap_length;
        while (p < end && region_count < (int)ARRAY_SIZE(regions)) {
            auto* e = static_cast<const MultibootMmapEntry*>(phys_to_virt(p));
            regions[region_count++] = {e->addr, e->len, e->type == 1};
            p += e->size + 4;
        }
    } else if (mbi->flags & MB_INFO_MEMORY) {
        regions[region_count++] = {0x100000, (uint64_t)mbi->mem_upper * 1024, true};
    } else {
        panic("bootloader provided no memory information");
    }
}

bool cmdline_has(const char* word) {
    size_t n = strlen(word);
    for (const char* p = cmdline; *p;) {
        while (*p == ' ') p++;
        const char* start = p;
        while (*p && *p != ' ') p++;
        if ((size_t)(p - start) == n && strncmp(start, word, n) == 0) return true;
    }
    return false;
}

// "crash=..." on the kernel command line demonstrates the kernel's fault
// handling: a symbolized panic backtrace, or a stack overflow caught by the
// guard page + double-fault task.
[[gnu::noinline]] int recurse_forever(int n) {
    volatile char frame[256];
    frame[0] = (char)n;
    if (n >= 0) return recurse_forever(n + 1) + frame[0];
    return 0;
}

[[gnu::noinline]] void crash_null_deref(void*) { *reinterpret_cast<volatile int*>(0x10) = 1; }

void maybe_crash() {
    if (cmdline_has("crash=null")) {
        klog("crash", "dereferencing a null pointer in kernel mode");
        crash_null_deref(nullptr);
    }
    if (cmdline_has("crash=stack")) {
        klog("crash", "overflowing a kernel thread stack");
        thread_join(thread_create("overflow", [](void*) { recurse_forever(0); }, nullptr));
    }
}

void banner() {
    kprintf("\x1b[1;32m");
    kprintf("  __  ___   __    ___  ____  \n");
    kprintf("  \\ \\/ ( ) / /_  / _ \\/ ___| \n");
    kprintf("   >  </ / '_ \\ | | | \\___ \\ \n");
    kprintf("  /_/\\_\\/  \\___/ |_|_|_|___/   x86 OS\n");
    kprintf("\x1b[0m  32-bit preemptive multithreaded kernel (C++ / x86 assembly)\n\n");
}

}  // namespace

extern "C" [[noreturn]] void kmain(uint32_t magic, uint32_t mbi_phys) {
    console_init();
    run_global_constructors();
    banner();
    parse_multiboot(magic, mbi_phys);
    g_test_mode = cmdline_has("test");
    klog("boot", "command line: \"%s\"", cmdline);

    gdt_init();
    idt_init();
    pic_init();
    klog("cpu", "GDT, TSS, IDT loaded; 8259 PIC remapped to vectors 32-47");

    pmm_init(regions, region_count, virt_to_phys(__kernel_start), virt_to_phys(__kernel_end));
    vmm_init();
    heap_init();

    process_init();
    sched_init();
    pit_init(TIMER_HZ);
    rtc_init();
    keyboard_init();
    serial_enable_irq();
    sti();
    klog("cpu", "interrupts enabled, PIT at %u Hz", TIMER_HZ);

    ata_init();
    int err = vfs_mount_root();
    if (err) klog("vfs", "\x1b[33mno root file system (%s)\x1b[0m", strerror(err));

    maybe_crash();
    if (g_test_mode) {
        int failures = run_kernel_tests();
        qemu_exit(failures == 0 ? 0 : 1);
    }

    // Start the user-space shell as the first process; fall back to the
    // built-in kernel shell if there is no disk or it fails to start.
    if (!err) {
        const char* argv[] = {"/bin/sh", nullptr};
        int pid = process_spawn("/bin/sh", argv, kernel_process(), nullptr);
        if (pid > 0) {
            klog("init", "started /bin/sh as pid %d", pid);
            // kmain now acts as the reaper: it collects the shell and any
            // orphaned processes that were re-parented to the kernel.
            int status = 0;
            while (process_wait(kernel_process(), -1, &status, false) != pid) {}
            kprintf("\ninit: shell exited with status %d, powering off\n", status);
            vfs_sync();
            power_off();
        }
        klog("init", "\x1b[31mcould not start /bin/sh: %s\x1b[0m", strerror(pid));
    }
    kshell_run();
    power_off();
}
