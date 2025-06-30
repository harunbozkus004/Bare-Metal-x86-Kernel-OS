// sleep <seconds> | sleep <n>ms
#include "libc.h"

int main(int argc, char** argv) {
    if (argc < 2) {
        dprintf(2, "usage: sleep <seconds> | <n>ms\n");
        return 2;
    }
    char* end;
    uint32_t v = (uint32_t)strtol(argv[1], &end, 10);
    return sleep_ms(!strcmp(end, "ms") ? v : v * 1000) < 0;
}
