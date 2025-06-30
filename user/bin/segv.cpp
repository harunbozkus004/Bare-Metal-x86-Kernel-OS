// segv <null|write-text|kernel|divzero|stack|ud>: commit a fault on purpose.
// The kernel kills only this process and the shell reports it.
#include "libc.h"

// Unbounded recursion: runs off the 8 MiB stack into the guard page.
static int recurse(int n) {
    volatile char big[4096];
    big[0] = (char)n;
    if (n >= 0) return recurse(n + 1) + big[0];
    return 0;
}

int main(int argc, char** argv) {
    const char* what = argc > 1 ? argv[1] : "null";
    printf("segv: triggering '%s'\n", what);
    if (!strcmp(what, "null")) *(volatile int*)0 = 42;
    else if (!strcmp(what, "write-text")) *(volatile uint8_t*)(void*)&main = 0x90;
    else if (!strcmp(what, "kernel")) *(volatile int*)0xC0100000 = 1;
    else if (!strcmp(what, "divzero")) {
        volatile int zero = 0;
        printf("%d\n", 10 / zero);
    } else if (!strcmp(what, "stack")) recurse(0);
    else if (!strcmp(what, "ud")) asm volatile("ud2");
    else if (!strcmp(what, "badptr")) {
        // A bad pointer passed to the kernel is rejected, not fatal.
        int r = write(1, (const void*)0xC0000000, 10);
        printf("write(kernel address) returned %d (%s)\n", r, strerror(r));
        return r == -EFAULT ? 0 : 1;
    }
    printf("segv: still alive?!\n");
    return 0;
}
