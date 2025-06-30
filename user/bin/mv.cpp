#include "libc.h"

int main(int argc, char** argv) {
    if (argc != 3) {
        dprintf(2, "usage: mv <from> <to>\n");
        return 2;
    }
    char target[512];
    Stat st;
    // "mv file dir" moves the file into the directory.
    if (stat(argv[2], &st) == 0 && st.type == FT_DIRECTORY) {
        const char* base = strrchr(argv[1], '/');
        snprintf(target, sizeof(target), "%s/%s", argv[2], base ? base + 1 : argv[1]);
    } else {
        strlcpy(target, argv[2], sizeof(target));
    }
    int r = rename(argv[1], target);
    if (r < 0) {
        dprintf(2, "mv: %s -> %s: %s\n", argv[1], target, strerror(r));
        return 1;
    }
    return 0;
}
