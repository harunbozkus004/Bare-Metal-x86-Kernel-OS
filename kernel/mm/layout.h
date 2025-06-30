#pragma once
#include "lib/types.h"

// Virtual address space layout (two-level paging, 4 KiB pages).
//
//   0x00000000 - 0x003FFFFF  unmapped (catches null pointer dereferences)
//   0x00400000 - 0xBFFFFFFF  user space: program image, heap (brk), thread
//                            stacks, main stack growing down from 0xC0000000
//   0xC0000000 - 0xCFFFFFFF  kernel: direct map of physical RAM 0..256 MiB
//                            (kernel image is loaded at physical 1 MiB)
//   0xD0000000 - 0xDFFFFFFF  kernel heap (grows on demand)
//   0xE0000000 - 0xEFFFFFFF  kernel thread stacks, each with a guard page
//   0xF0000000 - 0xFFFFFFFF  unused
//
// The kernel half (PDEs 768..1023) uses page tables that are allocated once
// at boot and shared by every address space, so kernel mappings never need
// to be synchronised between page directories.

constexpr uintptr_t PAGE_SIZE = 4096;
constexpr uintptr_t PAGE_MASK = PAGE_SIZE - 1;

constexpr uintptr_t KERNEL_VMA = 0xC0000000;
constexpr uintptr_t DIRECT_MAP_END = 0xD0000000;
constexpr uintptr_t MAX_PHYS_MEMORY = DIRECT_MAP_END - KERNEL_VMA;  // 256 MiB
constexpr uintptr_t KHEAP_START = 0xD0000000;
constexpr uintptr_t KHEAP_END = 0xE0000000;
constexpr uintptr_t KSTACK_REGION_START = 0xE0000000;
constexpr uintptr_t KSTACK_REGION_END = 0xF0000000;

constexpr uintptr_t USER_START = 0x00400000;
constexpr uintptr_t USER_END = 0xC0000000;
constexpr uintptr_t USER_STACK_TOP = 0xC0000000;
constexpr uintptr_t USER_STACK_MAX = 8 * 1024 * 1024;  // main thread stack limit
constexpr uintptr_t USER_THREAD_STACKS_TOP = USER_STACK_TOP - USER_STACK_MAX;
constexpr uintptr_t USER_THREAD_STACK_SIZE = 1024 * 1024;  // per extra thread
constexpr int USER_MAX_THREADS = 32;
constexpr uintptr_t USER_THREAD_STACKS_BOTTOM =
    USER_THREAD_STACKS_TOP - USER_MAX_THREADS * USER_THREAD_STACK_SIZE;

inline void* phys_to_virt(uintptr_t phys) { return reinterpret_cast<void*>(phys + KERNEL_VMA); }
inline uintptr_t virt_to_phys(const void* virt) {
    return reinterpret_cast<uintptr_t>(virt) - KERNEL_VMA;
}

// Linker-provided symbols.
extern "C" char __kernel_start[], __kernel_end[], __text_start[], __text_end[];
extern "C" char __rodata_start[], __rodata_end[], __bss_start[], __bss_end[];
