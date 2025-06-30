#include "mm/pmm.h"
#include "core/panic.h"
#include "lib/printf.h"
#include "lib/string.h"
#include "mm/layout.h"
#include "sched/spinlock.h"

namespace {

constexpr size_t MAX_FRAMES = MAX_PHYS_MEMORY / PAGE_SIZE;
uint32_t bitmap[MAX_FRAMES / 32];  // 1 = used / unavailable
size_t total_frames = 0;
size_t free_frames = 0;
size_t search_hint = 0;
uintptr_t memory_top = 0;
Spinlock lock("pmm");

inline bool test(size_t f) { return bitmap[f / 32] & (1u << (f % 32)); }
inline void set(size_t f) { bitmap[f / 32] |= 1u << (f % 32); }
inline void clear(size_t f) { bitmap[f / 32] &= ~(1u << (f % 32)); }

}  // namespace

void pmm_init(const MemoryRegion* regions, int count, uintptr_t reserved_start, uintptr_t reserved_end) {
    memset(bitmap, 0xFF, sizeof(bitmap));
    for (int i = 0; i < count; i++) {
        if (!regions[i].usable) continue;
        uint64_t start = align_up<uint64_t>(regions[i].base, PAGE_SIZE);
        uint64_t end = align_down<uint64_t>(regions[i].base + regions[i].length, PAGE_SIZE);
        if (end > MAX_PHYS_MEMORY) end = MAX_PHYS_MEMORY;
        for (uint64_t a = start; a < end; a += PAGE_SIZE) {
            size_t f = (size_t)(a / PAGE_SIZE);
            if (test(f)) {
                clear(f);
                free_frames++;
                total_frames++;
            }
        }
        if (end > memory_top) memory_top = (uintptr_t)end;
    }
    // Keep the first MiB (BIOS data, VGA memory, ...) and the kernel image out.
    auto reserve = [](uintptr_t from, uintptr_t to) {
        for (uintptr_t a = align_down(from, PAGE_SIZE); a < to; a += PAGE_SIZE) {
            size_t f = a / PAGE_SIZE;
            if (f < MAX_FRAMES && !test(f)) {
                set(f);
                free_frames--;
            }
        }
    };
    reserve(0, 0x100000);
    reserve(reserved_start, reserved_end);
    klog("pmm", "%u MiB usable, %u free frames (%u KiB), top of RAM %08x",
         (unsigned)(total_frames * PAGE_SIZE >> 20), (unsigned)free_frames,
         (unsigned)(free_frames * 4), (unsigned)memory_top);
}

uintptr_t pmm_alloc_frame() {
    SpinlockGuard g(lock);
    size_t words = MAX_FRAMES / 32;
    for (size_t n = 0; n < words; n++) {
        size_t w = (search_hint + n) % words;
        if (bitmap[w] == 0xFFFFFFFFu) continue;
        int bit = __builtin_ctz(~bitmap[w]);
        size_t f = w * 32 + bit;
        set(f);
        free_frames--;
        search_hint = w;
        return f * PAGE_SIZE;
    }
    return 0;
}

void pmm_free_frame(uintptr_t phys) {
    SpinlockGuard g(lock);
    size_t f = phys / PAGE_SIZE;
    if ((phys & PAGE_MASK) || f >= MAX_FRAMES || !test(f) || phys < 0x100000)
        panic("pmm: bad free of frame %08x", (unsigned)phys);
    clear(f);
    free_frames++;
}

bool pmm_is_allocated(uintptr_t phys) {
    SpinlockGuard g(lock);
    return test(phys / PAGE_SIZE);
}

size_t pmm_total_frames() { return total_frames; }
size_t pmm_free_frames() { return free_frames; }
uintptr_t pmm_memory_top() { return memory_top; }
