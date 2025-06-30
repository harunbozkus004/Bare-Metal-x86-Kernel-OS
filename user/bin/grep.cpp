// grep [-i] [-v] [-n] pattern [file...]  (plain substring match)
#include "libc.h"

static bool ignore_case = false, invert = false, numbers = false;

static char lower(char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }

static bool matches(const char* line, const char* pat) {
    size_t n = strlen(pat);
    for (const char* p = line; *p; p++) {
        size_t i = 0;
        while (i < n && p[i] && (ignore_case ? lower(p[i]) == lower(pat[i]) : p[i] == pat[i])) i++;
        if (i == n) return true;
    }
    return n == 0;
}

static int search(int fd, const char* pat, const char* label) {
    char line[1024];
    int found = 0, lineno = 0;
    while (read_line(fd, line, sizeof(line)) >= 0) {
        lineno++;
        if (matches(line, pat) == invert) continue;
        found++;
        if (label) printf(ANSI_MAGENTA "%s" ANSI_RESET ":", label);
        if (numbers) printf(ANSI_GREEN "%d" ANSI_RESET ":", lineno);
        printf("%s\n", line);
    }
    return found;
}

int main(int argc, char** argv) {
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        for (const char* p = argv[i] + 1; *p; p++) {
            if (*p == 'i') ignore_case = true;
            else if (*p == 'v') invert = true;
            else if (*p == 'n') numbers = true;
        }
    }
    if (i >= argc) {
        dprintf(2, "usage: grep [-ivn] pattern [file...]\n");
        return 2;
    }
    const char* pat = argv[i++];
    int found = 0;
    if (i == argc) found = search(0, pat, nullptr);
    for (int j = i; j < argc; j++) {
        int fd = open(argv[j], O_RDONLY);
        if (fd < 0) {
            dprintf(2, "grep: %s: %s\n", argv[j], strerror(fd));
            continue;
        }
        found += search(fd, pat, argc - i > 1 ? argv[j] : nullptr);
        close(fd);
    }
    return found ? 0 : 1;
}
