#pragma once
#include "lib/types.h"

constexpr uint32_t EFLAGS_IF = 1u << 9;
constexpr uint32_t CR0_WP = 1u << 16;
constexpr uint32_t CR0_PG = 1u << 31;

static inline void cli() { asm volatile("cli" ::: "memory"); }
static inline void sti() { asm volatile("sti" ::: "memory"); }
static inline void hlt() { asm volatile("hlt" ::: "memory"); }
static inline void cpu_relax() { asm volatile("pause" ::: "memory"); }
static inline void barrier() { asm volatile("" ::: "memory"); }

static inline uint32_t read_eflags() {
    uint32_t f;
    asm volatile("pushfl; popl %0" : "=r"(f)::"memory");
    return f;
}

static inline bool irqs_enabled() { return read_eflags() & EFLAGS_IF; }

// Disable interrupts, returning the previous EFLAGS so they can be restored.
static inline uint32_t irq_save() {
    uint32_t f = read_eflags();
    cli();
    return f;
}
static inline void irq_restore(uint32_t flags) {
    if (flags & EFLAGS_IF) sti();
}

static inline uint32_t read_cr0() {
    uint32_t v;
    asm volatile("mov %%cr0, %0" : "=r"(v));
    return v;
}
static inline void write_cr0(uint32_t v) { asm volatile("mov %0, %%cr0" ::"r"(v) : "memory"); }
static inline uint32_t read_cr2() {
    uint32_t v;
    asm volatile("mov %%cr2, %0" : "=r"(v));
    return v;
}
static inline uint32_t read_cr3() {
    uint32_t v;
    asm volatile("mov %%cr3, %0" : "=r"(v));
    return v;
}
static inline void write_cr3(uint32_t v) { asm volatile("mov %0, %%cr3" ::"r"(v) : "memory"); }
static inline void invlpg(uintptr_t va) { asm volatile("invlpg (%0)" ::"r"(va) : "memory"); }

static inline uint64_t rdtsc() {
    uint32_t lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

[[noreturn]] static inline void halt_forever() {
    for (;;) {
        cli();
        hlt();
    }
}
