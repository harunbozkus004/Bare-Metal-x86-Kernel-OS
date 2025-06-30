#include "arch/pic.h"
#include "arch/io.h"

namespace {
constexpr uint16_t PIC1_CMD = 0x20, PIC1_DATA = 0x21;
constexpr uint16_t PIC2_CMD = 0xA0, PIC2_DATA = 0xA1;
constexpr uint8_t ICW1_INIT_ICW4 = 0x11, ICW4_8086 = 0x01, OCW3_READ_ISR = 0x0B;
constexpr uint8_t EOI = 0x20;
}  // namespace

void pic_init() {
    outb(PIC1_CMD, ICW1_INIT_ICW4);  // start initialization sequence
    io_wait();
    outb(PIC2_CMD, ICW1_INIT_ICW4);
    io_wait();
    outb(PIC1_DATA, 32);  // ICW2: master vector offset
    io_wait();
    outb(PIC2_DATA, 40);  // ICW2: slave vector offset
    io_wait();
    outb(PIC1_DATA, 4); // ICW3: slave on IRQ2
    io_wait();
    outb(PIC2_DATA, 2); // ICW3: slave cascade identity
    io_wait();
    outb(PIC1_DATA, ICW4_8086);
    io_wait();
    outb(PIC2_DATA, ICW4_8086);
    io_wait();
    outb(PIC1_DATA, 0xFF & ~(1 << 2));  // everything masked except the cascade
    outb(PIC2_DATA, 0xFF);
}

void pic_unmask(int irq) {
    uint16_t port = irq < 8 ? PIC1_DATA : PIC2_DATA;
    outb(port, inb(port) & ~(1 << (irq & 7)));
}

void pic_mask(int irq) {
    uint16_t port = irq < 8 ? PIC1_DATA : PIC2_DATA;
    outb(port, inb(port) | (1 << (irq & 7)));
}

void pic_send_eoi(int irq) {
    if (irq >= 8) outb(PIC2_CMD, EOI);
    outb(PIC1_CMD, EOI);
}

bool pic_is_spurious(int irq) {
    if (irq != 7 && irq != 15) return false;
    uint16_t cmd = irq == 7 ? PIC1_CMD : PIC2_CMD;
    outb(cmd, OCW3_READ_ISR);
    if (inb(cmd) & 0x80) return false;
    // A spurious IRQ 15 still needs an EOI on the master (for the cascade).
    if (irq == 15) outb(PIC1_CMD, EOI);
    return true;
}
