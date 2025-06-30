#include "libc.h"

int main(int argc, char** argv) {
    if (argc != 3) {
        dprintf(2, "usage: cp <from> <to>\n");
        return 2;
    }
    int in = open(argv[1], O_RDONLY);
    if (in < 0) {
        dprintf(2, "cp: %s: %s\n", argv[1], strerror(in));
        return 1;
    }
    int out = open(argv[2], O_WRONLY | O_CREAT | O_TRUNC);
    if (out < 0) {
        dprintf(2, "cp: %s: %s\n", argv[2], strerror(out));
        return 1;
    }
    char buf[8192];
    int n;
    while ((n = read(in, buf, sizeof(buf))) > 0) {
        if (write(out, buf, n) != n) {
            dprintf(2, "cp: write error\n");
            return 1;
        }
    }
    close(in);
    close(out);
    return n < 0;
}
