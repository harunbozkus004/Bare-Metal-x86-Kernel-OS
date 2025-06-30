#include "core/ksyms.h"
#include "lib/string.h"

extern "C" char __ksyms_start[], __ksyms_end[];

namespace {
struct Entry {
    uint32_t addr, size, name;
};
}  // namespace

const char* ksym_lookup(uint32_t addr, uint32_t* offset) {
    if (__ksyms_end - __ksyms_start < 8 || memcmp(__ksyms_start, "KSYM", 4) != 0) return nullptr;
    uint32_t count = *reinterpret_cast<uint32_t*>(__ksyms_start + 4);
    auto* entries = reinterpret_cast<const Entry*>(__ksyms_start + 8);
    const char* strings = reinterpret_cast<const char*>(entries + count);
    // Binary search for the last entry with entry.addr <= addr.
    int lo = 0, hi = (int)count - 1, best = -1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (entries[mid].addr <= addr) {
            best = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    if (best < 0) return nullptr;
    const Entry& e = entries[best];
    if (e.size && addr >= e.addr + e.size + 16) return nullptr;
    if (offset) *offset = addr - e.addr;
    return strings + e.name;
}
