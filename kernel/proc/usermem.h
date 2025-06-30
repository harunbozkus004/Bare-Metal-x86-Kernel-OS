#pragma once
#include "lib/types.h"

struct Process;

// Safe access to user memory from system calls.  Every page of the range is
// checked against the current process's page tables (or its demand-paged
// regions) before the kernel touches it, so a bad pointer from user space
// becomes -EFAULT instead of a kernel page fault.
bool user_range_ok(const void* uptr, size_t len, bool write);
int copy_from_user(void* dst, const void* usrc, size_t len);
int copy_to_user(void* udst, const void* src, size_t len);
// Copies a NUL-terminated string (at most max-1 chars).  Returns its length
// or a negative error.
int copy_string_from_user(char* dst, const char* usrc, size_t max);

// Write into another address space (used while building a new process).
int write_to_address_space(uintptr_t pd, uintptr_t va, const void* src, size_t len, uint32_t pte_flags);
