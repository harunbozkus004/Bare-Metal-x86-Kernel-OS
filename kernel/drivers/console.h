#pragma once
#include "lib/types.h"

// The system console: output goes to both VGA and the serial port; input
// comes from the PS/2 keyboard and the serial port.  Input is line-buffered
// with echo and backspace handling (a minimal tty line discipline).
void console_init();
void console_write(const char* s, size_t n);
void console_set_panic_mode();  // stop taking the output lock

// Called from IRQ handlers for every received character.
void console_input_char(char c);
// Blocks until a full line is available (or Ctrl-D at line start -> 0).
// Returns -EINTR if the calling thread was killed while waiting.
ssize_t console_read(char* buf, size_t n);

// Process that receives Ctrl-C (set by the shell via the spawn syscall).
void console_set_foreground(int pid);
int console_foreground();
