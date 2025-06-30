#pragma once
#include "lib/types.h"

// Small xorshift PRNG for tests and stress workloads (not cryptographic).
class Random {
public:
    explicit Random(uint32_t seed = 0x12345678) : state_(seed ? seed : 1) {}
    uint32_t next() {
        uint32_t x = state_;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        return state_ = x;
    }
    uint32_t below(uint32_t n) { return n ? next() % n : 0; }

private:
    uint32_t state_;
};
