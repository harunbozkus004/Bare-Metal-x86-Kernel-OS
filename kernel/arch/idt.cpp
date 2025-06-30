#include "arch/cpu.h"
#include "arch/gdt.h"
#include "arch/interrupts.h"
#include "arch/pic.h"
#include "core/panic.h"
#include "lib/printf.h"
#include "mm/vmm.h"
#include "proc/process.h"
#include "proc/syscall.h"
#include "sched/scheduler.h"
#include "sched/thread.h"

namespace {

struct PACKED IdtEntry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t zero;
    uint8_t type_attr;
    uint16_t offset_high;
};

struct PACKED IdtPointer {
    uint16_t limit;
    uint32_t base;
};

IdtEntry idt[256];
IdtPointer idt_ptr;
IrqHandler irq_handlers[16];
volatile int irq_depth = 0;

const char* const exception_names[32] = {
    "divide error", "debug", "NMI", "breakpoint", "overflow", "bound range exceeded",
    "invalid opcode", "device not available", "double fault", "coprocessor overrun",
    "invalid TSS", "segment not present", "stack-segment fault", "general protection fault",
    "page fault", "reserved", "x87 floating point", "alignment check", "machine check",
    "SIMD floating point", "virtualization", "control protection", "reserved", "reserved",
    "reserved", "reserved", "reserved", "reserved", "hypervisor injection",
    "VMM communication", "security", "reserved"};

constexpr uint8_t GATE_INT_KERNEL = 0x8E;  // present, DPL 0, 32-bit interrupt gate
constexpr uint8_t GATE_INT_USER = 0xEE; // present, DPL 3 (callable with int $n)
constexpr uint8_t GATE_TASK = 0x85; // present, task gate

void set_gate(int n, uint32_t handler, uint16_t sel, uint8_t type_attr) {
    idt[n].offset_low = handler & 0xFFFF;
    idt[n].offset_high = (handler >> 16) & 0xFFFF;
    idt[n].selector = sel;
    idt[n].zero = 0;
    idt[n].type_attr = type_attr;
}

// Exit status for a process killed by a CPU exception (128 + POSIX signal).
int exception_exit_code(uint32_t vec) {
    switch (vec) {
    case 0: case 16: case 19: return 128 + 8;  // SIGFPE
    case 6: return 128 + 4; // SIGILL
    case 3: return 128 + 5; // SIGTRAP
    default: return 128 + 11; // SIGSEGV
    }
}

void handle_exception(InterruptFrame* f) {
    if (f->int_no == 14 && vmm_handle_page_fault(f)) return;

    if (f->from_user()) {
        Thread* t = current_thread();
        kprintf("\x1b[31m%s (pid %d, tid %d): %s at eip=%08x",
                t->process->name, t->process->pid, t->tid, exception_names[f->int_no], f->eip);
        if (f->int_no == 14) kprintf(" addr=%08x", read_cr2());
        kprintf("\x1b[0m\n");
        process_kill(t->process, exception_exit_code(f->int_no));
        return;
    }
    if (f->int_no == 14)
        panic_frame(f, "page fault in kernel at %08x (%s %s)", read_cr2(),
                    (f->err_code & 1) ? "protection" : "not-present",
                    (f->err_code & 2) ? "write" : "read");
    panic_frame(f, "%s (error code %x)", exception_names[f->int_no], f->err_code);
}

}  // namespace

extern "C" uint32_t isr_stub_table[48];
extern "C" uint32_t isr_syscall_stub;

void idt_init() {
    for (int i = 0; i < 48; i++) set_gate(i, isr_stub_table[i], KERNEL_CS, GATE_INT_KERNEL);
    // Double faults switch to a dedicated task (own stack) via a task gate.
    set_gate(8, 0, DF_TSS_SEL, GATE_TASK);
    set_gate(SYSCALL_VECTOR, isr_syscall_stub, KERNEL_CS, GATE_INT_USER);
    idt_ptr.limit = sizeof(idt) - 1;
    idt_ptr.base = (uint32_t)&idt;
    asm volatile("lidt %0" ::"m"(idt_ptr));
}

void irq_install_handler(int irq, IrqHandler handler) {
    irq_handlers[irq] = handler;
    pic_unmask(irq);
}

int interrupt_depth() { return irq_depth; }

extern "C" void interrupt_dispatch(InterruptFrame* f) {
    if (f->int_no >= IRQ_BASE && f->int_no < IRQ_BASE + 16) {
        // Asynchronous hardware interrupt: must never block.
        int irq = f->int_no - IRQ_BASE;
        irq_depth = irq_depth + 1;
        if (!pic_is_spurious(irq)) {
            if (irq_handlers[irq]) irq_handlers[irq](f);
            pic_send_eoi(irq);
        }
        irq_depth = irq_depth - 1;
    } else if (f->int_no == SYSCALL_VECTOR) {
        // Synchronous, runs in the calling thread's context and may block.
        syscall_dispatch(f);
    } else if (f->int_no < 32) {
        handle_exception(f);
    }

    if (irq_depth == 0) {
        // Preemption point: the timer (or a wakeup) asked for a reschedule.
        if (sched_need_resched()) schedule();
        // Threads of a killed process die on their way back to user space.
        if (f->from_user()) thread_exit_if_killed();
    }
}

void dump_frame(const InterruptFrame* f) {
    kprintf("  eax=%08x ebx=%08x ecx=%08x edx=%08x\n", f->eax, f->ebx, f->ecx, f->edx);
    kprintf("  esi=%08x edi=%08x ebp=%08x esp=%08x\n", f->esi, f->edi, f->ebp,
            f->from_user() ? f->user_esp : f->esp_at_pusha + 20);
    kprintf("  eip=%08x cs=%04x eflags=%08x vec=%u err=%x cr2=%08x cr3=%08x\n", f->eip, f->cs,
            f->eflags, f->int_no, f->err_code, read_cr2(), read_cr3());
}
