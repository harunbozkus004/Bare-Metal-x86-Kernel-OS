#include "mm/vmm.h"
#include "arch/cpu.h"
#include "arch/gdt.h"
#include "arch/interrupts.h"
#include "core/panic.h"
#include "lib/printf.h"
#include "lib/string.h"
#include "mm/layout.h"
#include "mm/pmm.h"
#include "proc/process.h"
#include "sched/spinlock.h"
#include "sched/thread.h"

namespace {

constexpr int KERNEL_PDE_START = KERNEL_VMA >> 22;  // 768
constexpr int KERNEL_TABLES = 1024 - KERNEL_PDE_START;

// The kernel's page directory and *all* page tables of the kernel half live
// in the kernel image.  Every address space points its PDEs 768..1023 at
// these same tables.
ALIGNED(4096) uint32_t kernel_pd[1024];
ALIGNED(4096) uint32_t kernel_pts[KERNEL_TABLES][1024];
uintptr_t kernel_pd_phys = 0;

Spinlock vmm_lock("vmm");
VmmStats stats;

// Kernel stack slots: 64 KiB of address space each; the stack occupies the
// top of the slot and everything below it stays unmapped (guard area).
constexpr uintptr_t KSTACK_SLOT = 64 * 1024;
constexpr size_t KSTACK_SLOTS = (KSTACK_REGION_END - KSTACK_REGION_START) / KSTACK_SLOT;
uint32_t kstack_bitmap[KSTACK_SLOTS / 32];
Spinlock kstack_lock("kstack");

inline uint32_t* dir_of(uintptr_t pd) { return static_cast<uint32_t*>(phys_to_virt(pd)); }

uint32_t* get_table(uintptr_t pd, uintptr_t va, bool create) {
    uint32_t* dir = dir_of(pd);
    uint32_t& pde = dir[pd_index(va)];
    if (!(pde & PTE_PRESENT)) {
        if (!create) return nullptr;
        if (va >= KERNEL_VMA) panic("vmm: kernel page table for %08x missing", (unsigned)va);
        uintptr_t pt = pmm_alloc_frame();
        if (!pt) return nullptr;
        memset(phys_to_virt(pt), 0, PAGE_SIZE);
        // Permission bits are enforced per page in the PTEs.
        pde = pt | PTE_PRESENT | PTE_WRITE | PTE_USER;
        stats.page_tables++;
    }
    return static_cast<uint32_t*>(phys_to_virt(pde & PTE_FRAME));
}

void flush(uintptr_t pd, uintptr_t va) {
    if (va >= KERNEL_VMA || pd == read_cr3()) invlpg(va);
}

}  // namespace

void vmm_init() {
    memset(kernel_pd, 0, sizeof(kernel_pd));
    for (int i = 0; i < KERNEL_TABLES; i++)
        kernel_pd[KERNEL_PDE_START + i] = virt_to_phys(kernel_pts[i]) | PTE_PRESENT | PTE_WRITE;

    // Direct map of physical memory at KERNEL_VMA.  Kernel code and read-only
    // data are mapped read-only (CR0.WP makes that apply to ring 0 too).
    uintptr_t top = max<uintptr_t>(pmm_memory_top(), 16 * 1024 * 1024);
    if (top > MAX_PHYS_MEMORY) top = MAX_PHYS_MEMORY;
    uintptr_t ro_start = (uintptr_t)__text_start, ro_end = (uintptr_t)__rodata_end;
    for (uintptr_t pa = 0; pa < top; pa += PAGE_SIZE) {
        uintptr_t va = pa + KERNEL_VMA;
        uint32_t flags = PTE_PRESENT | PTE_WRITE;
        if (va >= ro_start && va < ro_end) flags = PTE_PRESENT;
        kernel_pts[(va >> 22) - KERNEL_PDE_START][pt_index(va)] = pa | flags;
    }
    kernel_pd_phys = virt_to_phys(kernel_pd);
    write_cr3(kernel_pd_phys);
    tss_set_double_fault_cr3(kernel_pd_phys);
    klog("vmm", "page directory %08x; RAM 0-%u MiB direct-mapped; text read-only",
         (unsigned)kernel_pd_phys, (unsigned)(top >> 20));
}

uintptr_t vmm_kernel_directory() { return kernel_pd_phys; }

uintptr_t vmm_create_address_space() {
    uintptr_t pd = pmm_alloc_frame();
    if (!pd) return 0;
    uint32_t* dir = dir_of(pd);
    memset(dir, 0, KERNEL_PDE_START * 4);
    memcpy(dir + KERNEL_PDE_START, kernel_pd + KERNEL_PDE_START, KERNEL_TABLES * 4);
    return pd;
}

void vmm_free_user_range(uintptr_t pd, uintptr_t start, uintptr_t end) {
    SpinlockGuard g(vmm_lock);
    uint32_t* dir = dir_of(pd);
    for (uintptr_t va = align_down(start, PAGE_SIZE); va < end && va < USER_END;) {
        uint32_t pde = dir[pd_index(va)];
        if (!(pde & PTE_PRESENT)) {
            va = align_down(va, (uintptr_t)0x400000) + 0x400000;
            continue;
        }
        uint32_t* pt = static_cast<uint32_t*>(phys_to_virt(pde & PTE_FRAME));
        uint32_t& pte = pt[pt_index(va)];
        if (pte & PTE_PRESENT) {
            pmm_free_frame(pte & PTE_FRAME);
            pte = 0;
            flush(pd, va);
            stats.user_pages_mapped--;
        }
        va += PAGE_SIZE;
    }
}

void vmm_destroy_address_space(uintptr_t pd) {
    ASSERT(pd != kernel_pd_phys);
    ASSERT(pd != read_cr3());
    SpinlockGuard g(vmm_lock);
    uint32_t* dir = dir_of(pd);
    for (int i = 0; i < KERNEL_PDE_START; i++) {
        if (!(dir[i] & PTE_PRESENT)) continue;
        uint32_t* pt = static_cast<uint32_t*>(phys_to_virt(dir[i] & PTE_FRAME));
        for (int j = 0; j < 1024; j++) {
            if (pt[j] & PTE_PRESENT) {
                pmm_free_frame(pt[j] & PTE_FRAME);
                stats.user_pages_mapped--;
            }
        }
        pmm_free_frame(dir[i] & PTE_FRAME);
        stats.page_tables--;
    }
    pmm_free_frame(pd);
}

void vmm_switch(uintptr_t pd) {
    if (read_cr3() != pd) write_cr3(pd);
}

bool vmm_map_page(uintptr_t pd, uintptr_t va, uintptr_t pa, uint32_t flags) {
    SpinlockGuard g(vmm_lock);
    uint32_t* pt = get_table(pd, va, true);
    if (!pt) return false;
    uint32_t& pte = pt[pt_index(va)];
    if (pte & PTE_PRESENT) panic("vmm: %08x is already mapped", (unsigned)va);
    pte = (pa & PTE_FRAME) | (flags & 0xFFF) | PTE_PRESENT;
    if (va < USER_END) stats.user_pages_mapped++;
    flush(pd, va);
    return true;
}

uintptr_t vmm_unmap_page(uintptr_t pd, uintptr_t va) {
    SpinlockGuard g(vmm_lock);
    uint32_t* pt = get_table(pd, va, false);
    if (!pt || !(pt[pt_index(va)] & PTE_PRESENT)) return 0;
    uintptr_t pa = pt[pt_index(va)] & PTE_FRAME;
    pt[pt_index(va)] = 0;
    if (va < USER_END) stats.user_pages_mapped--;
    flush(pd, va);
    return pa;
}

bool vmm_translate(uintptr_t pd, uintptr_t va, uintptr_t* pa, uint32_t* flags) {
    SpinlockGuard g(vmm_lock);
    uint32_t* pt = get_table(pd, va, false);
    if (!pt) return false;
    uint32_t pte = pt[pt_index(va)];
    if (!(pte & PTE_PRESENT)) return false;
    if (pa) *pa = (pte & PTE_FRAME) | (va & PAGE_MASK);
    if (flags) *flags = pte & 0xFFF;
    return true;
}

bool vmm_alloc_page(uintptr_t pd, uintptr_t va, uint32_t flags) {
    uintptr_t frame = pmm_alloc_frame();
    if (!frame) return false;
    memset(phys_to_virt(frame), 0, PAGE_SIZE);
    if (!vmm_map_page(pd, align_down(va, PAGE_SIZE), frame, flags)) {
        pmm_free_frame(frame);
        return false;
    }
    return true;
}

bool vmm_handle_page_fault(InterruptFrame* f) {
    uintptr_t addr = read_cr2();
    bool present = f->err_code & 1;
    stats.page_faults++;

    // Demand paging: user heap and stacks are reserved address ranges whose
    // pages are only backed by memory when first touched.  The kernel may
    // also fault on them while copying syscall arguments.
    if (!present && addr >= USER_START && addr < USER_END) {
        Thread* t = current_thread_or_null();
        Process* p = t ? t->process : nullptr;
        if (p && p->pid != 0 && process_is_demand_address(p, addr)) {
            if (!vmm_alloc_page(p->page_dir, addr, PTE_USER | PTE_WRITE)) {
                kprintf("vmm: out of memory while paging in %08x for pid %d\n", (unsigned)addr, p->pid);
                return false;
            }
            stats.demand_pages++;
            return true;
        }
    }
    if (addr >= KSTACK_REGION_START && addr < KSTACK_REGION_END && !f->from_user())
        kprintf("vmm: fault in kernel stack guard area at %08x (stack overflow?)\n", (unsigned)addr);
    return false;
}

uintptr_t kstack_alloc(size_t size) {
    size = align_up(size, PAGE_SIZE);
    ASSERT(size + PAGE_SIZE <= KSTACK_SLOT);
    size_t slot = KSTACK_SLOTS;
    {
        SpinlockGuard g(kstack_lock);
        for (size_t i = 0; i < KSTACK_SLOTS; i++) {
            if (!(kstack_bitmap[i / 32] & (1u << (i % 32)))) {
                kstack_bitmap[i / 32] |= 1u << (i % 32);
                slot = i;
                break;
            }
        }
    }
    if (slot == KSTACK_SLOTS) return 0;
    uintptr_t top = KSTACK_REGION_START + (slot + 1) * KSTACK_SLOT;
    uintptr_t base = top - size;
    for (uintptr_t va = base; va < top; va += PAGE_SIZE) {
        if (!vmm_alloc_page(kernel_pd_phys, va, PTE_WRITE)) {
            kstack_free(base, va - base);
            return 0;
        }
    }
    return base;
}

void kstack_free(uintptr_t base, size_t size) {
    size = align_up(size, PAGE_SIZE);
    for (uintptr_t va = base; va < base + size; va += PAGE_SIZE) {
        uintptr_t pa = vmm_unmap_page(kernel_pd_phys, va);
        if (pa) pmm_free_frame(pa);
    }
    size_t slot = (base - KSTACK_REGION_START) / KSTACK_SLOT;
    SpinlockGuard g(kstack_lock);
    kstack_bitmap[slot / 32] &= ~(1u << (slot % 32));
}

VmmStats vmm_stats() { return stats; }
