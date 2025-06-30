#pragma once
#include "lib/types.h"

// When true (kernel command line contains "test"), the kernel runs its self
// tests and then exits QEMU through the isa-debug-exit device.
extern bool g_test_mode;

[[noreturn]] void power_off();
[[noreturn]] void power_reboot();
// Exit QEMU with the given status (requires -device isa-debug-exit,iobase=0xf4).
// QEMU's process exit code becomes (code << 1) | 1.
[[noreturn]] void qemu_exit(uint8_t code);
[[noreturn]] void power_halt_after_panic();
