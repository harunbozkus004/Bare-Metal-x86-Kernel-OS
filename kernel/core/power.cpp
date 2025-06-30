#include "core/power.h"
#include "arch/cpu.h"
#include "arch/io.h"

bool g_test_mode = false;

void qemu_exit(uint8_t code) {
    outb(0xF4, code);
    halt_forever();  // not running under QEMU with isa-debug-exit
}

void power_off() {
    cli();
    if (g_test_mode) qemu_exit(0);
    outw(0x604, 0x2000); // QEMU (PIIX4 / ICH9 ACPI PM1a control)
    outw(0xB004, 0x2000);  // Bochs and older QEMU
    outw(0x4004, 0x3400);  // VirtualBox
    halt_forever();
}

void power_reboot() {
    cli();
    // Pulse the CPU reset line through the keyboard controller.
    for (int i = 0; i < 100000 && (inb(0x64) & 2); i++) {}
    outb(0x64, 0xFE);
    // Fall back to a triple fault: load an empty IDT and trap.
    struct PACKED {
        uint16_t limit;
        uint32_t base;
    } null_idt = {0, 0};
    asm volatile("lidt %0; int3" ::"m"(null_idt));
    halt_forever();
}

void power_halt_after_panic() {
    if (g_test_mode) qemu_exit(0x7F);  // distinct failure status for `make test`
    halt_forever();
}
