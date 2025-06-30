// hexdump file [max_bytes]
#include "libc.h"

int main(int argc, char** argv) {
    if (argc < 2) {
        dprintf(2, "usage: hexdump <file> [max bytes]\n");
        return 2;
    }
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) {
        dprintf(2, "hexdump: %s: %s\n", argv[1], strerror(fd));
        return 1;
    }
    uint32_t max = argc > 2 ? (uint32_t)atoi(argv[2]) : 256, off = 0;
    uint8_t b[16];
    int n;
    while (off < max && (n = read(fd, b, 16)) > 0) {
        printf("%08x  ", off);
        for (int i = 0; i < 16; i++) {
            if (i < n) printf("%02x ", b[i]);
            else printf("   ");
            if (i == 7) printf(" ");
        }
        printf(" |");
        for (int i = 0; i < n; i++) putchar(b[i] >= 32 && b[i] < 127 ? b[i] : '.');
        printf("|\n");
        off += n;
    }
    close(fd);
    return 0;
}
