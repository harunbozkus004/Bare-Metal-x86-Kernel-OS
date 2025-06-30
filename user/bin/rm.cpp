// rm [-r] path...
#include "libc.h"

static int remove_tree(const char* path, bool recursive) {
    Stat st;
    int r = stat(path, &st);
    if (r < 0) return r;
    if (st.type != FT_DIRECTORY) return unlink(path);
    if (!recursive) return -EISDIR;
    int fd = open(path, O_RDONLY | O_DIRECTORY);
    if (fd < 0) return fd;
    DirEntry e;
    char child[512];
    while (readdir(fd, &e) == 1) {
        if (!strcmp(e.name, ".") || !strcmp(e.name, "..")) continue;
        snprintf(child, sizeof(child), "%s/%s", path, e.name);
        if ((r = remove_tree(child, true)) < 0) {
            close(fd);
            return r;
        }
        lseek(fd, 0, SEEK_SET);  // directory changed underneath us: restart
    }
    close(fd);
    return rmdir(path);
}

int main(int argc, char** argv) {
    bool recursive = argc > 1 && !strcmp(argv[1], "-r");
    int rc = 0;
    for (int i = recursive ? 2 : 1; i < argc; i++) {
        int r = remove_tree(argv[i], recursive);
        if (r < 0) {
            dprintf(2, "rm: %s: %s\n", argv[i], strerror(r));
            rc = 1;
        }
    }
    return rc;
}
