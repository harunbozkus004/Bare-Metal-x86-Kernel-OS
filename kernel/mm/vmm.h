#pragma once
#include "lib/types.h"

struct InterruptFrame;

// Page table entry / page directory entry flags.
constexpr uint32_t PTE_PRESENT = 1u << 0;
constexpr uint32_t PTE_WRITE = 1u << 1;
constexpr uint32_t PTE_USER = 1u << 2;
constexpr uint32_t PTE_ACCESSED = 1u << 5;
constexpr uint32_t PTE_DIRTY = 1u << 6;
constexpr uint32_t PTE_FRAME = 0xFFFFF000u;

inline uint32_t pd_index(uintptr_t va) { return va >> 22; }
inline uint32_t pt_index(uintptr_t va) { return (va >> 12) & 0x3FF; }

// Builds the kernel page directory (direct map + shared kernel page tables)
// and switches to it, dropping the boot identity mapping.
void vmm_init();
uintptr_t vmm_kernel_directory();  // physical address

// Address spaces are identified by the physical address of their page
// directory.  The upper 1 GiB is shared with the kernel.
uintptr_t vmm_create_address_space();
void vmm_destroy_address_space(uintptr_t pd);  // frees user pages + tables + PD
void vmm_free_user_range(uintptr_t pd, uintptr_t start, uintptr_t end);
void vmm_switch(uintptr_t pd);

bool vmm_map_page(uintptr_t pd, uintptr_t va, uintptr_t pa, uint32_t flags);
uintptr_t vmm_unmap_page(uintptr_t pd, uintptr_t va);  // returns old frame or 0
bool vmm_translate(uintptr_t pd, uintptr_t va, uintptr_t* pa, uint32_t* flags = nullptr);
// Map a freshly allocated, zeroed frame at va.  Returns false when out of memory.
bool vmm_alloc_page(uintptr_t pd, uintptr_t va, uint32_t flags);

// Page fault handler; returns true if the fault was resolved (demand paging).
bool vmm_handle_page_fault(InterruptFrame* f);

// Kernel thread stacks live in their own region with an unmapped guard page
// below each stack, so an overflow faults instead of corrupting memory.
uintptr_t kstack_alloc(size_t size);  // returns lowest usable address, 0 on failure
void kstack_free(uintptr_t base, size_t size);

struct VmmStats {
    uint32_t page_faults;
    uint32_t demand_pages;
    uint32_t user_pages_mapped;
    uint32_t page_tables;
};
VmmStats vmm_stats();
