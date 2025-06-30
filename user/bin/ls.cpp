// ls [-l] [-a] [path...]
#include "libc.h"

namespace {
bool opt_long = false, opt_all = false;

void mode_string(const Stat& st, char* out) {
    out[0] = st.type == FT_DIRECTORY ? 'd' : st.type == FT_CHARDEV ? 'c' : st.type == FT_PIPE ? 'p' : '-';
    const char* rwx = "rwxrwxrwx";
    for (int i = 0; i < 9; i++) out[1 + i] = (st.mode & (1 << (8 - i))) ? rwx[i] : '-';
    out[10] = 0;
}

void show(const char* dir, const char* name, uint32_t type) {
    if (!opt_long) {
        if (type == FT_DIRECTORY) printf(ANSI_BOLD ANSI_BLUE "%s/" ANSI_RESET "\n", name);
        else printf("%s\n", name);
        return;
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    Stat st;
    if (stat(path, &st) < 0) {
        printf("?????????? %s\n", name);
        return;
    }
    char mode[11], when[24];
    mode_string(st, mode);
    format_time(st.mtime, when, sizeof(when));
    printf("%s %3u %8u %s %s%s" ANSI_RESET "\n", mode, st.nlink, st.size, when,
           st.type == FT_DIRECTORY ? ANSI_BOLD ANSI_BLUE : (st.mode & 0100) ? ANSI_GREEN : "", name);
}

int list(const char* path) {
    Stat st;
    int r = stat(path, &st);
    if (r < 0) {
        dprintf(2, "ls: %s: %s\n", path, strerror(r));
        return 1;
    }
    if (st.type != FT_DIRECTORY) {
        show(".", path, st.type);
        return 0;
    }
    int fd = open(path, O_RDONLY | O_DIRECTORY);
    if (fd < 0) {
        dprintf(2, "ls: %s: %s\n", path, strerror(fd));
        return 1;
    }
    DirEntry e;
    while (readdir(fd, &e) == 1) {
        if (e.name[0] == '.' && !opt_all) continue;
        show(path, e.name, e.type);
    }
    close(fd);
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    int first = 1;
    for (; first < argc && argv[first][0] == '-'; first++) {
        for (const char* p = argv[first] + 1; *p; p++) {
            if (*p == 'l') opt_long = true;
            else if (*p == 'a') opt_all = true;
        }
    }
    if (first == argc) return list(".");
    int rc = 0;
    for (int i = first; i < argc; i++) {
        if (argc - first > 1) printf("%s:\n", argv[i]);
        rc |= list(argv[i]);
    }
    return rc;
}
