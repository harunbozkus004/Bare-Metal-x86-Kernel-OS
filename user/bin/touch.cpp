#include "libc.h"

int main(int argc, char** argv) {
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_WRONLY | O_CREAT | O_APPEND);
        if (fd < 0) {
            dprintf(2, "touch: %s: %s\n", argv[i], strerror(fd));
            rc = 1;
        } else {
            close(fd);
        }
    }
    return rc;
}
