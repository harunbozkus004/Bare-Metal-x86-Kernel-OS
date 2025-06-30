#include "libc.h"

int main(int argc, char** argv) {
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        Stat st;
        int r = stat(argv[i], &st);
        if (r < 0) {
            dprintf(2, "stat: %s: %s\n", argv[i], strerror(r));
            rc = 1;
            continue;
        }
        const char* types[] = {"unknown", "regular file", "directory", "character device", "pipe"};
        char when[24];
        format_time(st.mtime, when, sizeof(when));
        printf("  File: %s\n  Type: %s\n  Size: %u bytes (%u sectors)\n Inode: %u   Links: %u   Mode: %o\nModify: %s\n",
               argv[i], types[st.type < 5 ? st.type : 0], st.size, st.blocks, st.ino, st.nlink, st.mode, when);
    }
    return rc;
}
