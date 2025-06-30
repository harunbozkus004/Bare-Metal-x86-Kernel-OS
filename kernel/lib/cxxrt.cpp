// Minimal C++ runtime support for the kernel.
#include "core/panic.h"
#include "mm/heap.h"

void* operator new(size_t size) { return kmalloc(size); }
void* operator new[](size_t size) { return kmalloc(size); }
void operator delete(void* p) noexcept { kfree(p); }
void operator delete[](void* p) noexcept { kfree(p); }
void operator delete(void* p, size_t) noexcept { kfree(p); }
void operator delete[](void* p, size_t) noexcept { kfree(p); }

extern "C" {

void* __dso_handle = nullptr;

void __cxa_pure_virtual() { panic("pure virtual function called"); }

// Kernel globals are never destroyed.
int __cxa_atexit(void (*)(void*), void*, void*) { return 0; }
int atexit(void (*)()) { return 0; }

}  // extern "C"

using Ctor = void (*)();
extern "C" Ctor __init_array_start[], __init_array_end[];

void run_global_constructors() {
    for (Ctor* c = __init_array_start; c != __init_array_end; c++) (*c)();
}
