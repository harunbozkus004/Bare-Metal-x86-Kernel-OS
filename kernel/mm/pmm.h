#pragma once
#include "lib/types.h"

struct MemoryRegion {
    uint64_t base;
    uint64_t length;
    bool usable;
};

// Physical frame allocator: one bit per 4 KiB frame.
void pmm_init(const MemoryRegion* regions, int count, uintptr_t reserved_start, uintptr_t reserved_end);
uintptr_t pmm_alloc_frame();  // physical address, or 0 when out of memory
void pmm_free_frame(uintptr_t phys);
bool pmm_is_allocated(uintptr_t phys);
size_t pmm_total_frames();
size_t pmm_free_frames();
uintptr_t pmm_memory_top();  // highest usable physical address (exclusive)
