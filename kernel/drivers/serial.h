#pragma once
#include "lib/types.h"

// 16550 UART on COM1, used as a second console (and the only one when QEMU
// runs with -nographic).
void serial_init();
void serial_enable_irq();  // after the IDT/PIC are ready
void serial_putc(char c);
void serial_write(const char* s, size_t n);
