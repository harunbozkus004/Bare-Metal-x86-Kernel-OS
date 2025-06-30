// Program entry, thread trampoline and C++/compiler runtime support.
#include "libc.h"

using Ctor = void (*)();
extern "C" Ctor __init_array_start[], __init_array_end[];

// The kernel starts the main thread here with [ret=0][argc][argv] on the
// stack, i.e. exactly like a normal cdecl call.
extern "C" [[noreturn]] void _start(int argc, char** argv) {
    for (Ctor* c = __init_array_start; c != __init_array_end; c++) (*c)();
    exit(main(argc, argv));
}

// New threads start here (see thread_create).
extern "C" [[noreturn]] void __thread_entry(thread_fn fn, void* arg) {
    fn(arg);
    thread_exit(0);
}

void exit(int code) {
    syscall1(SYS_EXIT, (uint32_t)code);
    __builtin_unreachable();
}

void* operator new(size_t n) { return malloc(n); }
void* operator new[](size_t n) { return malloc(n); }
void operator delete(void* p) noexcept { free(p); }
void operator delete[](void* p) noexcept { free(p); }
void operator delete(void* p, size_t) noexcept { free(p); }
void operator delete[](void* p, size_t) noexcept { free(p); }

extern "C" {
void* __dso_handle = nullptr;
int __cxa_atexit(void (*)(void*), void*, void*) { return 0; }
void __cxa_pure_virtual() {
    dprintf(2, "pure virtual call\n");
    exit(134);
}

// 64-bit division helpers (clang emits calls to these on i386).
static uint64_t udivmod64(uint64_t num, uint64_t den, uint64_t* rem) {
    if (den == 0) asm volatile("ud2");
    uint64_t q = 0, r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((num >> i) & 1);
        if (r >= den) {
            r -= den;
            q |= 1ull << i;
        }
    }
    if (rem) *rem = r;
    return q;
}
uint64_t __udivdi3(uint64_t a, uint64_t b) { return udivmod64(a, b, nullptr); }
uint64_t __umoddi3(uint64_t a, uint64_t b) {
    uint64_t r;
    udivmod64(a, b, &r);
    return r;
}
int64_t __divdi3(int64_t a, int64_t b) {
    bool neg = (a < 0) != (b < 0);
    uint64_t q = udivmod64(a < 0 ? -(uint64_t)a : a, b < 0 ? -(uint64_t)b : b, nullptr);
    return neg ? -(int64_t)q : (int64_t)q;
}
int64_t __moddi3(int64_t a, int64_t b) {
    uint64_t r;
    udivmod64(a < 0 ? -(uint64_t)a : a, b < 0 ? -(uint64_t)b : b, &r);
    return a < 0 ? -(int64_t)r : (int64_t)r;
}
}
