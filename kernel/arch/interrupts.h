#pragma once
#include "lib/types.h"

// Register state pushed by the CPU and the assembly stubs in interrupts.S.
// Layout must match isr_common exactly.
struct InterruptFrame {
    uint32_t gs, fs, es, ds;
    uint32_t edi, esi, ebp, esp_at_pusha, ebx, edx, ecx, eax;
    uint32_t int_no, err_code;
    uint32_t eip, cs, eflags;
    uint32_t user_esp, user_ss;  // only present when coming from ring 3

    bool from_user() const { return (cs & 3) == 3; }
};

using IrqHandler = void (*)(InterruptFrame*);

constexpr int IRQ_BASE = 32;
constexpr int IRQ_TIMER = 0, IRQ_KEYBOARD = 1, IRQ_COM1 = 4, IRQ_ATA_PRIMARY = 14;
constexpr int SYSCALL_VECTOR = 0x80;

void idt_init();
void irq_install_handler(int irq, IrqHandler handler);

// Interrupt nesting depth (0 = thread context).  Used to forbid blocking in
// interrupt handlers.
int interrupt_depth();
inline bool in_interrupt() { return interrupt_depth() > 0; }

void dump_frame(const InterruptFrame* f);

extern "C" void interrupt_return();  // tail of the common stub (pops a frame, iret)
