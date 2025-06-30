#pragma once

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#define PACKED __attribute__((packed))
#define ALIGNED(x) __attribute__((aligned(x)))
#define NORETURN __attribute__((noreturn))
#define UNUSED __attribute__((unused))
#define PRINTF_FMT(a, b) __attribute__((format(printf, a, b)))
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

using ssize_t = int32_t;

template <typename T> constexpr T min(T a, T b) { return a < b ? a : b; }
template <typename T> constexpr T max(T a, T b) { return a > b ? a : b; }
template <typename T> constexpr T align_up(T v, T a) { return (v + a - 1) & ~(a - 1); }
template <typename T> constexpr T align_down(T v, T a) { return v & ~(a - 1); }
template <typename T> constexpr T div_round_up(T v, T a) { return (v + a - 1) / a; }

// Placement new (no <new> in a freestanding build).
inline void* operator new(size_t, void* p) noexcept { return p; }
inline void* operator new[](size_t, void* p) noexcept { return p; }

// Error codes, open() flags and syscall structures shared with user space.
// Kernel functions return 0 or a negated error code (-ENOENT, ...).
#include "abi.h"
#define EOK 0

const char* strerror(int err);
