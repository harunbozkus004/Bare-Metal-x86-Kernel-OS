#include "mm/heap.h"
#include "core/panic.h"
#include "lib/printf.h"
#include "lib/string.h"
#include "mm/layout.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "sched/spinlock.h"

namespace {

// Block layout:  [Header | payload ... | Footer]
// Free blocks keep their free-list links at the start of the payload.
constexpr uint32_t MAGIC_USED = 0xA110CA7E;
constexpr uint32_t MAGIC_FREE = 0xF7EEB10C;

struct Header {
    uint32_t size; // whole block, including header and footer
    uint32_t magic;
};
struct Footer {
    uint32_t size;
    uint32_t magic;
};
struct Links {
    Header* prev;
    Header* next;
};

constexpr size_t OVERHEAD = sizeof(Header) + sizeof(Footer);
constexpr size_t MIN_BLOCK = OVERHEAD + sizeof(Links);
constexpr size_t GROW_CHUNK = 64 * 1024;

uintptr_t heap_end = KHEAP_START;
Header* free_list = nullptr;
size_t live_allocs = 0;
size_t used_bytes = 0;
Spinlock heap_lock("heap");

inline Footer* footer(Header* h) {
    return reinterpret_cast<Footer*>(reinterpret_cast<char*>(h) + h->size - sizeof(Footer));
}
inline Header* next_block(Header* h) {
    return reinterpret_cast<Header*>(reinterpret_cast<char*>(h) + h->size);
}
inline Links* links(Header* h) { return reinterpret_cast<Links*>(h + 1); }

void set_block(Header* h, uint32_t size, uint32_t magic) {
    h->size = size;
    h->magic = magic;
    Footer* f = footer(h);
    f->size = size;
    f->magic = magic;
}

void list_insert(Header* h) {
    links(h)->prev = nullptr;
    links(h)->next = free_list;
    if (free_list) links(free_list)->prev = h;
    free_list = h;
}

void list_remove(Header* h) {
    Links* l = links(h);
    if (l->prev) links(l->prev)->next = l->next;
    else free_list = l->next;
    if (l->next) links(l->next)->prev = l->prev;
}

// Merge with free neighbors.
void release_block(Header* h) {
    set_block(h, h->size, MAGIC_FREE);
    Header* n = next_block(h);
    if (reinterpret_cast<uintptr_t>(n) < heap_end && n->magic == MAGIC_FREE) {
        list_remove(n);
        set_block(h, h->size + n->size, MAGIC_FREE);
    }
    if (reinterpret_cast<uintptr_t>(h) > KHEAP_START) {
        Footer* pf = reinterpret_cast<Footer*>(h) - 1; // previous block's footer
        if (pf->magic == MAGIC_FREE) {
            Header* p = reinterpret_cast<Header*>(reinterpret_cast<char*>(h) - pf->size);
            list_remove(p);
            set_block(p, p->size + h->size, MAGIC_FREE);
            h = p;
        }
    }
    list_insert(h);
}

bool grow(size_t min_bytes) {
    size_t bytes = align_up(max(min_bytes, GROW_CHUNK), PAGE_SIZE);
    if (heap_end + bytes > KHEAP_END) return false;
    for (size_t off = 0; off < bytes; off += PAGE_SIZE) {
        if (!vmm_alloc_page(vmm_kernel_directory(), heap_end + off, PTE_WRITE)) {
            // Undo the partial mapping.
            for (size_t o = 0; o < off; o += PAGE_SIZE) {
                uintptr_t pa = vmm_unmap_page(vmm_kernel_directory(), heap_end + o);
                if (pa) pmm_free_frame(pa);
            }
            return false;
        }
    }
    Header* h = reinterpret_cast<Header*>(heap_end);
    heap_end += bytes;
    h->size = bytes;
    release_block(h);
    return true;
}

}  // namespace

void heap_init() {
    if (!grow(GROW_CHUNK)) panic("heap: cannot map initial heap");
    klog("heap", "kernel heap at %08x", (unsigned)KHEAP_START);
}

void* kmalloc(size_t size) {
    if (size == 0) size = 1;
    if (size > KHEAP_END - KHEAP_START) return nullptr;
    size_t need = align_up(size, (size_t)8) + OVERHEAD;
    if (need < MIN_BLOCK) need = MIN_BLOCK;

    SpinlockGuard g(heap_lock);
    for (int attempt = 0; attempt < 2; attempt++) {
        for (Header* h = free_list; h; h = links(h)->next) {
            if (h->magic != MAGIC_FREE) panic("heap: corrupted free list at %p", h);
            if (h->size < need) continue;
            list_remove(h);
            if (h->size - need >= MIN_BLOCK) {
                Header* rest = reinterpret_cast<Header*>(reinterpret_cast<char*>(h) + need);
                set_block(rest, h->size - need, MAGIC_FREE);
                list_insert(rest);
                set_block(h, need, MAGIC_USED);
            } else {
                set_block(h, h->size, MAGIC_USED);
            }
            live_allocs++;
            used_bytes += h->size;
            return h + 1;
        }
        if (!grow(need)) break;
    }
    return nullptr;
}

void* kzalloc(size_t size) {
    void* p = kmalloc(size);
    if (p) memset(p, 0, size);
    return p;
}

void kfree(void* p) {
    if (!p) return;
    uintptr_t a = reinterpret_cast<uintptr_t>(p);
    if (a < KHEAP_START + sizeof(Header) || a >= heap_end) panic("kfree: %p is not a heap pointer", p);
    Header* h = static_cast<Header*>(p) - 1;
    SpinlockGuard g(heap_lock);
    if (h->magic == MAGIC_FREE) panic("kfree: double free of %p", p);
    if (h->magic != MAGIC_USED || footer(h)->magic != MAGIC_USED || footer(h)->size != h->size)
        panic("kfree: heap corruption around %p", p);
    live_allocs--;
    used_bytes -= h->size;
    // Poison freed memory so use-after-free bugs show up quickly.
    memset(p, 0xDD, h->size - OVERHEAD);
    release_block(h);
}

void* krealloc(void* p, size_t size) {
    if (!p) return kmalloc(size);
    Header* h = static_cast<Header*>(p) - 1;
    size_t old = h->size - OVERHEAD;
    if (size <= old) return p;
    void* n = kmalloc(size);
    if (!n) return nullptr;
    memcpy(n, p, old);
    kfree(p);
    return n;
}

HeapStats heap_stats() {
    SpinlockGuard g(heap_lock);
    HeapStats s{};
    s.heap_size = heap_end - KHEAP_START;
    s.used_bytes = used_bytes;
    s.free_bytes = s.heap_size - used_bytes;
    s.allocations = live_allocs;
    for (Header* h = free_list; h; h = links(h)->next) s.free_blocks++;
    return s;
}

bool heap_check(bool verbose) {
    SpinlockGuard g(heap_lock);
    size_t free_seen = 0, used = 0;
    bool prev_free = false;
    for (uintptr_t a = KHEAP_START; a < heap_end;) {
        Header* h = reinterpret_cast<Header*>(a);
        bool ok = (h->magic == MAGIC_FREE || h->magic == MAGIC_USED) && h->size >= MIN_BLOCK &&
                  a + h->size <= heap_end && footer(h)->size == h->size &&
                  footer(h)->magic == h->magic;
        if (!ok) {
            if (verbose) kprintf("heap_check: bad block at %08x\n", (unsigned)a);
            return false;
        }
        bool is_free = h->magic == MAGIC_FREE;
        if (is_free && prev_free) {
            if (verbose) kprintf("heap_check: uncoalesced free blocks at %08x\n", (unsigned)a);
            return false;
        }
        if (is_free) free_seen++;
        else used += h->size;
        prev_free = is_free;
        a += h->size;
    }
    size_t listed = 0;
    for (Header* h = free_list; h; h = links(h)->next) listed++;
    if (listed != free_seen || used != used_bytes) {
        if (verbose) kprintf("heap_check: free list %u vs %u blocks\n", (unsigned)listed, (unsigned)free_seen);
        return false;
    }
    return true;
}
