#include "drivers/serial.h"
#include "arch/interrupts.h"
#include "arch/io.h"
#include "drivers/console.h"

namespace {

constexpr uint16_t COM1 = 0x3F8;
enum : uint16_t { DATA = 0, IER = 1, FCR = 2, LCR = 3, MCR = 4, LSR = 5 };
bool present = false;

void serial_irq(InterruptFrame*) {
    while (inb(COM1 + LSR) & 1) {
        char c = (char)inb(COM1 + DATA);
        if (c == '\r') c = '\n';
        if (c == 0x7f) c = '\b';
        console_input_char(c);
    }
}

}  // namespace

void serial_init() {
    outb(COM1 + IER, 0x00);  // no interrupts yet
    outb(COM1 + LCR, 0x80);  // DLAB on
    outb(COM1 + DATA, 0x01); // divisor 1 -> 115200 baud
    outb(COM1 + IER, 0x00);
    outb(COM1 + LCR, 0x03);  // 8 data bits, no parity, 1 stop bit
    outb(COM1 + FCR, 0xC7);  // enable + clear FIFOs, 14-byte threshold
    outb(COM1 + MCR, 0x0B);  // DTR, RTS, OUT2 (needed for IRQs)
    // Loopback self-test.
    outb(COM1 + MCR, 0x1E);
    outb(COM1 + DATA, 0xAE);
    present = inb(COM1 + DATA) == 0xAE;
    outb(COM1 + MCR, 0x0B);
}

void serial_enable_irq() {
    if (!present) return;
    irq_install_handler(4, serial_irq);
    outb(COM1 + IER, 0x01);  // interrupt on received data
}

void serial_putc(char c) {
    if (!present) return;
    if (c == '\n') serial_putc('\r');
    for (int i = 0; i < 100000 && !(inb(COM1 + LSR) & 0x20); i++) {}
    outb(COM1 + DATA, (uint8_t)c);
}

void serial_write(const char* s, size_t n) {
    for (size_t i = 0; i < n; i++) serial_putc(s[i]);
}
