// memtest [MiB]: grows the heap with malloc/sbrk and touches it page by page;
// the kernel backs each page on first access (demand paging).
#include "libc.h"

int main(int argc, char** argv) {
    int mib = argc > 1 ? atoi(argv[1]) : 16;
    SysInfo before, after;
    sysinfo(&before);
    size_t bytes = (size_t)mib * 1024 * 1024;
    printf("malloc(%d MiB) = ", mib);
    uint8_t* p = static_cast<uint8_t*>(malloc(bytes));
    if (!p) {
        printf(ANSI_RED "failed" ANSI_RESET "\n");
        return 1;
    }
    sysinfo(&after);
    printf("%p; demand faults so far: %u (reserved, not touched yet)\n", p,
           after.demand_pages - before.demand_pages);
    printf("touching every page... ");
    for (size_t i = 0; i < bytes; i += 4096) p[i] = (uint8_t)(i >> 12);
    sysinfo(&after);
    printf("%u pages faulted in, free RAM %u -> %u KiB\n", after.demand_pages - before.demand_pages,
           before.free_frames * 4, after.free_frames * 4);
    bool ok = true;
    for (size_t i = 0; i < bytes; i += 4096) ok &= p[i] == (uint8_t)(i >> 12);
    printf("verify: %s\n", ok ? ANSI_GREEN "OK" ANSI_RESET : ANSI_RED "CORRUPT" ANSI_RESET);
    free(p);
    // Deep recursion grows the stack on demand too.
    struct R {
        static int depth(int n) {
            volatile char pad[512];
            pad[0] = (char)n;
            return n == 0 ? pad[0] : depth(n - 1) + 1;
        }
    };
    printf("recursion depth 4000 (~2 MiB of stack): %d\n", R::depth(4000));
    return ok ? 0 : 1;
}
