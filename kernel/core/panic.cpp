#include "core/panic.h"
#include "arch/cpu.h"
#include "arch/interrupts.h"
#include "core/ksyms.h"
#include "core/power.h"
#include "drivers/console.h"
#include "lib/printf.h"
#include "mm/layout.h"
#include "sched/thread.h"

namespace {

volatile bool panicking = false;

void panic_header() {
    cli();
    if (panicking) halt_forever();  // panic while panicking: give up quietly
    panicking = true;
    console_set_panic_mode();
    kprintf("\n\x1b[1;31m*** KERNEL PANIC ***\x1b[0m\n");
    if (Thread* t = current_thread_or_null()) kprintf("  in thread %d (%s)\n", t->tid, t->name);
}

[[noreturn]] void panic_finish() {
    kprintf("System halted.\n");
    power_halt_after_panic();
}

bool plausible_frame(uint32_t ebp) {
    return ebp >= KERNEL_VMA && (ebp & 3) == 0 && ebp < 0xFFFFF000;
}

}  // namespace

void print_backtrace(uint32_t ebp, int max_frames) {
    kprintf("  backtrace:\n");
    for (int i = 0; i < max_frames && plausible_frame(ebp); i++) {
        uint32_t* frame = reinterpret_cast<uint32_t*>(ebp);
        uint32_t ret = frame[1];
        if (ret == 0) break;
        uint32_t off = 0;
        const char* name = ksym_lookup(ret, &off);
        kprintf("    [%08x] %s+0x%x\n", ret, name ? name : "??", off);
        ebp = frame[0];
    }
}

void panic(const char* fmt, ...) {
    panic_header();
    va_list ap;
    va_start(ap, fmt);
    kprintf("  ");
    vkprintf(fmt, ap);
    va_end(ap);
    kprintf("\n");
    print_backtrace((uint32_t)__builtin_frame_address(0));
    panic_finish();
}

void panic_frame(const InterruptFrame* f, const char* fmt, ...) {
    panic_header();
    va_list ap;
    va_start(ap, fmt);
    kprintf("  ");
    vkprintf(fmt, ap);
    va_end(ap);
    kprintf("\n");
    uint32_t off = 0;
    const char* name = ksym_lookup(f->eip, &off);
    kprintf("  at %s+0x%x\n", name ? name : "??", off);
    dump_frame(f);
    print_backtrace(f->ebp);
    panic_finish();
}

void panic_raw(const char* fmt, ...) {
    panic_header();
    va_list ap;
    va_start(ap, fmt);
    vkprintf(fmt, ap);
    va_end(ap);
    panic_finish();
}
