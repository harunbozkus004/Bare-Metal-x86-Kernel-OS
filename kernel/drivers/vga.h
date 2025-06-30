#pragma once
#include "lib/types.h"

// 80x25 VGA text console with a tiny ANSI escape parser (colors, clear,
// cursor home) so the same byte stream looks right on VGA and on a serial
// terminal.
void vga_init();
void vga_putc(char c);
void vga_write(const char* s, size_t n);
void vga_clear();
