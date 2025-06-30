#include "proc/usermem.h"
#include "lib/string.h"
#include "mm/layout.h"
#include "mm/vmm.h"
#include "proc/process.h"
#include "sched/thread.h"

bool user_range_ok(const void* uptr, size_t len, bool write) {
    uintptr_t start = reinterpret_cast<uintptr_t>(uptr);
    if (len == 0) return true;
    if (start < USER_START || start >= USER_END || len > USER_END - start) return false;
    Process* p = current_thread()->process;
    for (uintptr_t page = align_down(start, PAGE_SIZE); page < start + len; page += PAGE_SIZE) {
        uint32_t flags = 0;
        if (vmm_translate(p->page_dir, page, nullptr, &flags)) {
            if (!(flags & PTE_USER) || (write && !(flags & PTE_WRITE))) return false;
        } else if (!process_is_demand_address(p, page)) {
            return false;  // would fault: not mapped and not demand-paged
        }
    }
    return true;
}

int copy_from_user(void* dst, const void* usrc, size_t len) {
    if (!user_range_ok(usrc, len, false)) return -EFAULT;
    memcpy(dst, usrc, len);
    return 0;
}

int copy_to_user(void* udst, const void* src, size_t len) {
    if (!user_range_ok(udst, len, true)) return -EFAULT;
    memcpy(udst, src, len);
    return 0;
}

int copy_string_from_user(char* dst, const char* usrc, size_t max) {
    for (size_t i = 0; i < max; i++) {
        // Validate page by page as we walk the string.
        if (i == 0 || ((uintptr_t)(usrc + i) & PAGE_MASK) == 0)
            if (!user_range_ok(usrc + i, 1, false)) return -EFAULT;
        dst[i] = usrc[i];
        if (!dst[i]) return (int)i;
    }
    dst[max - 1] = 0;
    return -ENAMETOOLONG;
}

int write_to_address_space(uintptr_t pd, uintptr_t va, const void* src, size_t len, uint32_t pte_flags) {
    auto* s = static_cast<const uint8_t*>(src);
    while (len) {
        uintptr_t page = align_down(va, PAGE_SIZE);
        uintptr_t pa;
        if (!vmm_translate(pd, page, &pa)) {
            if (!vmm_alloc_page(pd, page, pte_flags)) return -ENOMEM;
            vmm_translate(pd, page, &pa);
        }
        size_t off = va - page;
        size_t n = min<size_t>(PAGE_SIZE - off, len);
        if (s) memcpy(static_cast<uint8_t*>(phys_to_virt(pa)) + off, s, n);
        else memset(static_cast<uint8_t*>(phys_to_virt(pa)) + off, 0, n);
        if (s) s += n;
        va += n;
        len -= n;
    }
    return 0;
}
