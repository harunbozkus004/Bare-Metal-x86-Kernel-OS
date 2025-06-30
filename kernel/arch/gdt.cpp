#include "arch/gdt.h"
#include "arch/cpu.h"
#include "core/panic.h"
#include "lib/printf.h"
#include "lib/string.h"

namespace {

struct PACKED GdtEntry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t base_mid;
    uint8_t access;
    uint8_t granularity;  // flags + limit high nibble
    uint8_t base_high;
};

struct PACKED GdtPointer {
    uint16_t limit;
    uint32_t base;
};

struct PACKED Tss {
    uint32_t prev_task, esp0, ss0, esp1, ss1, esp2, ss2;
    uint32_t cr3, eip, eflags, eax, ecx, edx, ebx, esp, ebp, esi, edi;
    uint32_t es, cs, ss, ds, fs, gs, ldt;
    uint16_t trap, iomap_base;
};

GdtEntry gdt[7];
GdtPointer gdt_ptr;
Tss tss;
Tss df_tss;  // double fault task: runs on its own stack with a fresh state
ALIGNED(16) uint8_t df_stack[8192];

void set_entry(int i, uint32_t base, uint32_t limit, uint8_t access, uint8_t flags) {
    gdt[i].limit_low = limit & 0xFFFF;
    gdt[i].base_low = base & 0xFFFF;
    gdt[i].base_mid = (base >> 16) & 0xFF;
    gdt[i].access = access;
    gdt[i].granularity = (uint8_t)(((limit >> 16) & 0x0F) | (flags << 4));
    gdt[i].base_high = (base >> 24) & 0xFF;
}

// The double fault handler runs as a separate hardware task, so it works even
// when the kernel stack is unusable (e.g. a thread overflowed into its guard
// page).  The state of the faulting context was saved into `tss`.
extern "C" [[noreturn]] void double_fault_task() {
    panic_raw("DOUBLE FAULT (likely kernel stack overflow)\n"
              "  eip=%08x esp=%08x ebp=%08x cr2=%08x\n",
              tss.eip, tss.esp, tss.ebp, read_cr2());
}

}  // namespace

extern "C" void gdt_flush(GdtPointer* p, uint16_t tss_sel);

void gdt_init() {
    set_entry(0, 0, 0, 0, 0);
    set_entry(1, 0, 0xFFFFF, 0x9A, 0xC);  // kernel code: present, ring 0, exec/read
    set_entry(2, 0, 0xFFFFF, 0x92, 0xC);  // kernel data: present, ring 0, read/write
    set_entry(3, 0, 0xFFFFF, 0xFA, 0xC);  // user code: ring 3
    set_entry(4, 0, 0xFFFFF, 0xF2, 0xC);  // user data: ring 3

    memset(&tss, 0, sizeof(tss));
    tss.ss0 = KERNEL_DS;
    tss.iomap_base = sizeof(Tss);  // no I/O permission bitmap
    set_entry(5, (uint32_t)&tss, sizeof(Tss) - 1, 0x89, 0x0);

    memset(&df_tss, 0, sizeof(df_tss));
    df_tss.esp = df_tss.esp0 = (uint32_t)(df_stack + sizeof(df_stack));
    df_tss.ss = df_tss.ss0 = KERNEL_DS;
    df_tss.cs = KERNEL_CS;
    df_tss.ds = df_tss.es = df_tss.fs = df_tss.gs = KERNEL_DS;
    df_tss.eip = (uint32_t)&double_fault_task;
    df_tss.eflags = 0x2;  // interrupts off
    df_tss.cr3 = read_cr3();
    df_tss.iomap_base = sizeof(Tss);
    set_entry(6, (uint32_t)&df_tss, sizeof(Tss) - 1, 0x89, 0x0);

    gdt_ptr.limit = sizeof(gdt) - 1;
    gdt_ptr.base = (uint32_t)&gdt;
    gdt_flush(&gdt_ptr, TSS_SEL);
}

void tss_set_kernel_stack(uint32_t esp0) { tss.esp0 = esp0; }
void tss_set_double_fault_cr3(uint32_t cr3) { df_tss.cr3 = cr3; }
