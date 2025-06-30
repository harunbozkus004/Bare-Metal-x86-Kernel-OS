#pragma once
#include "lib/types.h"

// Kernel heap: first-fit free list with boundary tags (headers + footers)
// so freed blocks coalesce with both neighbours in O(1).  The heap lives at
// KHEAP_START and grows by mapping fresh frames through the VMM.
void heap_init();
void* kmalloc(size_t size);
void* kzalloc(size_t size);
void* krealloc(void* p, size_t size);
void kfree(void* p);

struct HeapStats {
    size_t heap_size; // bytes of address space mapped for the heap
    size_t used_bytes; // bytes in allocated blocks (including headers)
    size_t free_bytes;
    size_t allocations; // currently live allocations
    size_t free_blocks;
};
HeapStats heap_stats();
// Walks every block and checks headers, footers and the free list.
bool heap_check(bool verbose = false);
