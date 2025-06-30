#pragma once
#include "lib/types.h"

constexpr uint16_t KERNEL_CS = 0x08;
constexpr uint16_t KERNEL_DS = 0x10;
constexpr uint16_t USER_CS = 0x18 | 3;
constexpr uint16_t USER_DS = 0x20 | 3;
constexpr uint16_t TSS_SEL = 0x28;
constexpr uint16_t DF_TSS_SEL = 0x30;

void gdt_init();
// Stack the CPU switches to on an interrupt/syscall from ring 3.
void tss_set_kernel_stack(uint32_t esp0);
// Page directory used by the double-fault task (needs a valid kernel map).
void tss_set_double_fault_cr3(uint32_t cr3);
