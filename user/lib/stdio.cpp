#include "libc.h"

namespace {

struct Out {
    char* buf;
    size_t size;
    size_t pos;
    void put(char c) {
        if (pos + 1 < size) buf[pos] = c;
        pos++;
    }
};

void put_num(Out& o, uint64_t v, unsigned base, bool upper, bool neg, int width, bool zero, bool left) {
    char tmp[24];
    int n = 0;
    const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    do {
        tmp[n++] = digits[v % base];
        v /= base;
    } while (v);
    int len = n + (neg ? 1 : 0);
    if (!left && !zero)
        for (int i = len; i < width; i++) o.put(' ');
    if (neg) o.put('-');
    if (!left && zero)
        for (int i = len; i < width; i++) o.put('0');
    while (n) o.put(tmp[--n]);
    if (left)
        for (int i = len; i < width; i++) o.put(' ');
}

// Buffered line reader state for read_line().
struct Reader {
    int fd = -1;
    char buf[512];
    int pos = 0, len = 0;
};
Reader readers[4];

}  // namespace

int vsnprintf(char* buf, size_t size, const char* fmt, va_list ap) {
    Out o{buf, size, 0};
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            o.put(*fmt);
            continue;
        }
        fmt++;
        bool left = false, zero = false;
        for (;; fmt++) {
            if (*fmt == '-') left = true;
            else if (*fmt == '0') zero = true;
            else break;
        }
        int width = 0, prec = -1;
        if (*fmt == '*') {
            width = va_arg(ap, int);
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
        }
        int lng = 0;
        while (*fmt == 'l' || *fmt == 'z' || *fmt == 'h') {
            if (*fmt == 'l') lng++;
            fmt++;
        }
        switch (*fmt) {
        case 'c': o.put((char)va_arg(ap, int)); break;
        case 's': {
            const char* s = va_arg(ap, const char*);
            if (!s) s = "(null)";
            int len = 0;
            while (s[len] && (prec < 0 || len < prec)) len++;
            if (!left) for (int i = len; i < width; i++) o.put(' ');
            for (int i = 0; i < len; i++) o.put(s[i]);
            if (left) for (int i = len; i < width; i++) o.put(' ');
            break;
        }
        case 'd':
        case 'i': {
            int64_t v = lng >= 2 ? va_arg(ap, long long) : lng == 1 ? va_arg(ap, long) : va_arg(ap, int);
            put_num(o, v < 0 ? -(uint64_t)v : v, 10, false, v < 0, width, zero, left);
            break;
        }
        case 'u':
        case 'o':
        case 'x':
        case 'X': {
            uint64_t v = lng >= 2 ? va_arg(ap, unsigned long long)
                         : lng == 1 ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
            put_num(o, v, *fmt == 'u' ? 10 : *fmt == 'o' ? 8 : 16, *fmt == 'X', false, width, zero, left);
            break;
        }
        case 'p':
            o.put('0');
            o.put('x');
            put_num(o, (uintptr_t)va_arg(ap, void*), 16, false, false, 8, true, false);
            break;
        case '%': o.put('%'); break;
        case 0: fmt--; break;
        default:
            o.put('%');
            o.put(*fmt);
        }
    }
    if (size) buf[o.pos < size ? o.pos : size - 1] = 0;
    return (int)o.pos;
}

int snprintf(char* buf, size_t size, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

int vdprintf(int fd, const char* fmt, va_list ap) {
    char stack[512];
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(stack, sizeof(stack), fmt, ap);
    if (n < (int)sizeof(stack)) {
        write(fd, stack, n);
    } else {
        char* big = static_cast<char*>(malloc(n + 1));
        if (big) {
            vsnprintf(big, n + 1, fmt, copy);
            write(fd, big, n);
            free(big);
        }
    }
    va_end(copy);
    return n;
}

int printf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vdprintf(STDOUT_FILENO, fmt, ap);
    va_end(ap);
    return n;
}

int dprintf(int fd, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vdprintf(fd, fmt, ap);
    va_end(ap);
    return n;
}

int puts(const char* s) {
    write(STDOUT_FILENO, s, strlen(s));
    write(STDOUT_FILENO, "\n", 1);
    return 0;
}

int putchar(int c) {
    char ch = (char)c;
    write(STDOUT_FILENO, &ch, 1);
    return c;
}

int read_line(int fd, char* buf, size_t size) {
    Reader* r = nullptr;
    for (auto& x : readers)
        if (x.fd == fd) r = &x;
    if (!r)
        for (auto& x : readers)
            if (x.fd < 0) {
                r = &x;
                r->fd = fd;
                r->pos = r->len = 0;
                break;
            }
    if (!r) r = &readers[0];
    size_t n = 0;
    for (;;) {
        if (r->pos == r->len) {
            r->len = read(fd, r->buf, sizeof(r->buf));
            r->pos = 0;
            if (r->len <= 0) {
                r->len = 0;
                r->fd = -1;  // release the slot at EOF
                if (n == 0) return -1;
                break;
            }
        }
        char c = r->buf[r->pos++];
        if (c == '\n') break;
        if (n + 1 < size) buf[n++] = c;
    }
    buf[n] = 0;
    return (int)n;
}

void format_time(uint32_t t, char* out, size_t size) {
    static const int dim[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    auto leap = [](int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; };
    int sec = t % 60, min = (t / 60) % 60, hour = (t / 3600) % 24;
    uint32_t days = t / 86400;
    int y = 1970;
    while (days >= (uint32_t)(leap(y) ? 366 : 365)) days -= leap(y++) ? 366 : 365;
    int m = 0;
    while (days >= (uint32_t)(dim[m] + (m == 1 && leap(y)))) days -= dim[m] + (m == 1 && leap(y)), m++;
    snprintf(out, size, "%04d-%02d-%02d %02d:%02d:%02d", y, m + 1, (int)days + 1, hour, min, sec);
}
