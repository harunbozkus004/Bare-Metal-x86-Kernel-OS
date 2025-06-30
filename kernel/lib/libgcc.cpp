// Compiler support routines.  On i386 clang lowers 64-bit division and modulo
// to calls into libgcc/compiler-rt; a freestanding kernel provides its own.
#include "lib/types.h"

namespace {

uint64_t udivmod64(uint64_t num, uint64_t den, uint64_t* rem) {
    if (den == 0) {
        asm volatile("ud2");  // divide by zero: trap like hardware would
    }
    if ((den >> 32) == 0 && (num >> 32) < den) {
        // Fast path: the quotient fits in 32 bits, so one divl suffices.
        uint32_t q, r;
        asm("divl %4" : "=a"(q), "=d"(r) : "a"((uint32_t)num), "d"((uint32_t)(num >> 32)), "rm"((uint32_t)den));
        if (rem) *rem = r;
        return q;
    }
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

}  // namespace

extern "C" {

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

uint64_t __udivmoddi4(uint64_t a, uint64_t b, uint64_t* rem) { return udivmod64(a, b, rem); }

}  // extern "C"
