// malloc on top of sbrk(): first-fit over an implicit block list with
// forward coalescing.  The heap pages are only backed by physical memory
// when first touched (the kernel demand-pages the brk region).
#include "libc.h"

namespace {

constexpr uint32_t MAGIC_FREE = 0xFEEDFACE, MAGIC_USED = 0xA110CA7E;
constexpr size_t ALIGN = 16;
constexpr size_t GROW = 64 * 1024;

struct Header {
    uint32_t size; // whole block including this header
    uint32_t magic;
    uint32_t pad[2]; // keeps payloads 16-byte aligned
};

Header* heap_start = nullptr;
Header* heap_end = nullptr;
size_t live = 0, used = 0;
volatile int lock_word = 0;

// User-space lock for multithreaded programs: test-and-set with yield.
void lock() {
    while (__atomic_exchange_n(&lock_word, 1, __ATOMIC_ACQUIRE)) yield();
}
void unlock() { __atomic_store_n(&lock_word, 0, __ATOMIC_RELEASE); }

Header* next(Header* h) { return reinterpret_cast<Header*>(reinterpret_cast<char*>(h) + h->size); }

bool grow(size_t need) {
    size_t bytes = (need + GROW - 1) / GROW * GROW;
    void* p = sbrk((intptr_t)bytes);
    if (p == (void*)-1) return false;
    auto* h = static_cast<Header*>(p);
    if (!heap_start) heap_start = h;
    h->size = (uint32_t)bytes;
    h->magic = MAGIC_FREE;
    heap_end = next(h);
    return true;
}

void* alloc(size_t n) {
    size_t need = (n + sizeof(Header) + ALIGN - 1) & ~(ALIGN - 1);
    for (int attempt = 0; attempt < 2; attempt++) {
        for (Header* h = heap_start; h && h < heap_end; h = next(h)) {
            if (h->magic != MAGIC_FREE) continue;
            // Merge following free blocks first.
            while (next(h) < heap_end && next(h)->magic == MAGIC_FREE) h->size += next(h)->size;
            if (h->size < need) continue;
            if (h->size - need >= sizeof(Header) + ALIGN) {
                auto* rest = reinterpret_cast<Header*>(reinterpret_cast<char*>(h) + need);
                rest->size = h->size - (uint32_t)need;
                rest->magic = MAGIC_FREE;
                h->size = (uint32_t)need;
            }
            h->magic = MAGIC_USED;
            live++;
            used += h->size;
            return h + 1;
        }
        if (!grow(need)) return nullptr;
    }
    return nullptr;
}

uint32_t rand_state = 12345;

}  // namespace

extern "C" {

void* malloc(size_t n) {
    lock();
    void* p = alloc(n ? n : 1);
    unlock();
    return p;
}

void free(void* p) {
    if (!p) return;
    Header* h = static_cast<Header*>(p) - 1;
    lock();
    if (h->magic != MAGIC_USED) {
        unlock();
        dprintf(2, "free(): invalid pointer %p\n", p);
        exit(134);
    }
    h->magic = MAGIC_FREE;
    live--;
    used -= h->size;
    while (next(h) < heap_end && next(h)->magic == MAGIC_FREE) h->size += next(h)->size;
    unlock();
}

void* calloc(size_t n, size_t size) {
    void* p = malloc(n * size);
    if (p) memset(p, 0, n * size);
    return p;
}

void* realloc(void* p, size_t n) {
    if (!p) return malloc(n);
    Header* h = static_cast<Header*>(p) - 1;
    size_t old = h->size - sizeof(Header);
    if (n <= old) return p;
    void* q = malloc(n);
    if (q) {
        memcpy(q, p, old);
        free(p);
    }
    return q;
}

}  // extern "C"

MallocStats malloc_stats() {
    lock();
    MallocStats s{};
    s.heap_bytes = heap_start ? (size_t)(reinterpret_cast<char*>(heap_end) - reinterpret_cast<char*>(heap_start)) : 0;
    s.used_bytes = used;
    s.free_bytes = s.heap_bytes - used;
    s.allocations = live;
    unlock();
    return s;
}

long strtol(const char* s, char** end, int base) {
    while (*s == ' ' || *s == '\t') s++;
    bool neg = false;
    if (*s == '-' || *s == '+') neg = (*s++ == '-');
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        base = 16;
    } else if (base == 0) {
        base = 10;
    }
    long v = 0;
    for (;; s++) {
        int d;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (*s >= 'a' && *s <= 'z') d = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'Z') d = *s - 'A' + 10;
        else break;
        if (d >= base) break;
        v = v * base + d;
    }
    if (end) *end = const_cast<char*>(s);
    return neg ? -v : v;
}

int atoi(const char* s) { return (int)strtol(s, nullptr, 10); }
int abs(int v) { return v < 0 ? -v : v; }

uint32_t rand() {
    rand_state ^= rand_state << 13;
    rand_state ^= rand_state >> 17;
    rand_state ^= rand_state << 5;
    return rand_state;
}
void srand(uint32_t seed) { rand_state = seed ? seed : 1; }
