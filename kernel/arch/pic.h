#pragma once
#include "lib/types.h"

// Legacy 8259A programmable interrupt controller pair.
void pic_init(); // remap IRQ 0-15 to vectors 32-47, mask all
void pic_unmask(int irq);
void pic_mask(int irq);
void pic_send_eoi(int irq);
bool pic_is_spurious(int irq); // IRQ 7 / 15 raised without a real request
