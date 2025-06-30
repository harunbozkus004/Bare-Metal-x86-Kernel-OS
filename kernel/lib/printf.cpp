#include "lib/printf.h"
#include "drivers/console.h"
#include "lib/string.h"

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

void put_num(Out& o, uint64_t v, unsigned base, bool upper, bool neg, int width, bool zero,
             bool left, bool plus) {
    char tmp[24];
    int n = 0;
    const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    do {
        tmp[n++] = digits[v % base];
        v /= base;
    } while (v);
    int len = n + ((neg || plus) ? 1 : 0);
    if (!left && !zero)
        for (int i = len; i < width; i++) o.put(' ');
    if (neg) o.put('-');
    else if (plus) o.put('+');
    if (!left && zero)
        for (int i = len; i < width; i++) o.put('0');
    while (n) o.put(tmp[--n]);
    if (left)
        for (int i = len; i < width; i++) o.put(' ');
}

}  // namespace

int vsnprintf(char* buf, size_t size, const char* fmt, va_list ap) {
    Out o{buf, size, 0};
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            o.put(*fmt);
            continue;
        }
        fmt++;
        bool left = false, zero = false, plus = false;
        for (;; fmt++) {
            if (*fmt == '-') left = true;
            else if (*fmt == '0') zero = true;
            else if (*fmt == '+') plus = true;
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
            if (*fmt == '*') {
                prec = va_arg(ap, int);
                fmt++;
            }
            while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
        }
        int lng = 0;  // 0 = int, 1 = long, 2 = long long
        while (*fmt == 'l' || *fmt == 'z' || *fmt == 'h') {
            if (*fmt == 'l') lng++;
            fmt++;
        }
        switch (*fmt) {
        case 'c': {
            char c = (char)va_arg(ap, int);
            if (!left) for (int i = 1; i < width; i++) o.put(' ');
            o.put(c);
            if (left) for (int i = 1; i < width; i++) o.put(' ');
            break;
        }
        case 's': {
            const char* s = va_arg(ap, const char*);
            if (!s) s = "(null)";
            int len = (int)(prec >= 0 ? strnlen(s, prec) : strlen(s));
            if (!left) for (int i = len; i < width; i++) o.put(' ');
            for (int i = 0; i < len; i++) o.put(s[i]);
            if (left) for (int i = len; i < width; i++) o.put(' ');
            break;
        }
        case 'd':
        case 'i': {
            int64_t v = lng >= 2 ? va_arg(ap, long long) : lng == 1 ? va_arg(ap, long) : va_arg(ap, int);
            put_num(o, v < 0 ? -(uint64_t)v : v, 10, false, v < 0, width, zero, left, plus);
            break;
        }
        case 'u':
        case 'x':
        case 'X':
        case 'o':
        case 'b': {
            uint64_t v = lng >= 2 ? va_arg(ap, unsigned long long)
                         : lng == 1 ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
            unsigned base = *fmt == 'u' ? 10 : *fmt == 'o' ? 8 : *fmt == 'b' ? 2 : 16;
            put_num(o, v, base, *fmt == 'X', false, width, zero, left, false);
            break;
        }
        case 'p': {
            uintptr_t v = (uintptr_t)va_arg(ap, void*);
            o.put('0');
            o.put('x');
            put_num(o, v, 16, false, false, 8, true, false, false);
            break;
        }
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

int vkprintf(const char* fmt, va_list ap) {
    char buf[512];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    console_write(buf, min<size_t>(n, sizeof(buf) - 1));
    return n;
}

int kprintf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vkprintf(fmt, ap);
    va_end(ap);
    return n;
}

void klog(const char* tag, const char* fmt, ...) {
    char buf[512];
    int n = snprintf(buf, sizeof(buf), "\x1b[36m[%s]\x1b[0m ", tag);
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(buf + n, sizeof(buf) - n - 1, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof(buf) - 2) n = sizeof(buf) - 2;
    buf[n++] = '\n';
    console_write(buf, n);
}
