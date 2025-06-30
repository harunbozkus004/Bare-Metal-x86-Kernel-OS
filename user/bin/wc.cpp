// wc [file...]: lines, words, bytes
#include "libc.h"

static void count(int fd, uint32_t* l, uint32_t* w, uint32_t* c) {
    char buf[4096];
    int n;
    bool in_word = false;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        *c += n;
        for (int i = 0; i < n; i++) {
            if (buf[i] == '\n') (*l)++;
            bool space = buf[i] == ' ' || buf[i] == '\n' || buf[i] == '\t';
            if (!space && !in_word) (*w)++;
            in_word = !space;
        }
    }
}

int main(int argc, char** argv) {
    if (argc == 1) {
        uint32_t l = 0, w = 0, c = 0;
        count(0, &l, &w, &c);
        printf("%7u %7u %7u\n", l, w, c);
        return 0;
    }
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY);
        if (fd < 0) {
            dprintf(2, "wc: %s: %s\n", argv[i], strerror(fd));
            continue;
        }
        uint32_t l = 0, w = 0, c = 0;
        count(fd, &l, &w, &c);
        close(fd);
        printf("%7u %7u %7u %s\n", l, w, c, argv[i]);
    }
    return 0;
}
