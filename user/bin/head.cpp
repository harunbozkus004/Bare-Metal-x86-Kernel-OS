// head [-n N] [file]
#include "libc.h"

int main(int argc, char** argv) {
    int lines = 10, i = 1;
    if (argc > 2 && !strcmp(argv[1], "-n")) {
        lines = atoi(argv[2]);
        i = 3;
    }
    int fd = i < argc ? open(argv[i], O_RDONLY) : 0;
    if (fd < 0) {
        dprintf(2, "head: %s: %s\n", argv[i], strerror(fd));
        return 1;
    }
    char line[1024];
    for (int n = 0; n < lines && read_line(fd, line, sizeof(line)) >= 0; n++) printf("%s\n", line);
    return 0;
}
