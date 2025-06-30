// echo [-n] args...
#include "libc.h"

int main(int argc, char** argv) {
    int i = 1;
    bool newline = true;
    if (argc > 1 && !strcmp(argv[1], "-n")) {
        newline = false;
        i++;
    }
    for (; i < argc; i++) {
        write(1, argv[i], strlen(argv[i]));
        if (i + 1 < argc) write(1, " ", 1);
    }
    if (newline) write(1, "\n", 1);
    return 0;
}
