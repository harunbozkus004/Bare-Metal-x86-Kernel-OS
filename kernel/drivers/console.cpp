#include "drivers/console.h"
#include "drivers/serial.h"
#include "drivers/vga.h"
#include "lib/string.h"
#include "proc/process.h"
#include "sched/spinlock.h"
#include "sched/waitqueue.h"

namespace {

Spinlock out_lock("console.out");
bool panic_mode = false;

constexpr size_t LINE_MAX = 256;
constexpr size_t READY_SIZE = 1024;
char line[LINE_MAX];
size_t line_len = 0;
char ready[READY_SIZE];
size_t ready_head = 0, ready_tail = 0;  // ring buffer indices
int eof_pending = 0;
Spinlock in_lock("console.in");
WaitQueue readers;
int foreground_pid = 0;

void echo(const char* s, size_t n) { console_write(s, n); }

size_t ready_count() { return (ready_tail + READY_SIZE - ready_head) % READY_SIZE; }

void push_ready(char c) {
    if (ready_count() < READY_SIZE - 1) { // leave one slot empty
        ready[ready_tail] = c;
        ready_tail = (ready_tail + 1) % READY_SIZE;
    }
}

}  // namespace

void console_init() {
    serial_init();
    vga_init();
}

void console_write(const char* s, size_t n) {
    if (panic_mode) {
        vga_write(s, n);
        serial_write(s, n);
        return;
    }
    SpinlockGuard g(out_lock);
    vga_write(s, n);
    serial_write(s, n);
}

void console_set_panic_mode() { panic_mode = true; }

void console_input_char(char c) {
    SpinlockGuard g(in_lock);
    switch (c) {
    case '\b':
        if (line_len > 0) {
            line_len--;
            echo("\b \b", 3);
        }
        return;
    case 3: {  // Ctrl-C: kill the foreground program, discard the line
        echo("^C\n", 3);
        line_len = 0;
        if (foreground_pid > 0)
            if (Process* p = process_find(foreground_pid)) process_kill(p, 130);
        return;
    }
    case 4:  // Ctrl-D: end of input
        if (line_len == 0) {
            eof_pending++;
            readers.wake_all();
        }
        return;
    case '\n':
        echo("\n", 1);
        // Enter makes the line readable.
        for (size_t i = 0; i < line_len; i++) push_ready(line[i]);
        push_ready('\n');
        line_len = 0;
        readers.wake_all();
        return;
    default:
        if ((uint8_t)c < 32 && c != '\t') return;
        if (line_len < LINE_MAX - 1) {
            line[line_len++] = c;
            echo(&c, 1);
        }
    }
}

ssize_t console_read(char* buf, size_t n) {
    in_lock.lock();
    while (ready_count() == 0 && eof_pending == 0) {
        if (!readers.wait(in_lock, true)) {
            in_lock.unlock();
            return -EINTR;
        }
    }
    size_t got = 0;
    if (ready_count() == 0) {
        eof_pending--;
    } else {
        // At most one line.
        while (got < n && ready_count() > 0) {
            char c = ready[ready_head];
            ready_head = (ready_head + 1) % READY_SIZE;
            buf[got++] = c;
            if (c == '\n') break;
        }
    }
    in_lock.unlock();
    return (ssize_t)got;
}

void console_set_foreground(int pid) { foreground_pid = pid; }
int console_foreground() { return foreground_pid; }
