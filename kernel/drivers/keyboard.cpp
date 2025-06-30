#include "drivers/keyboard.h"
#include "arch/interrupts.h"
#include "arch/io.h"
#include "drivers/console.h"

namespace {

// US QWERTY, scancode set 1, indices 0x00-0x39.
const char normal_map[0x3A] = {
    0,    27,  '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b', '\t',
    'q',  'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n', 0,   'a',  's',
    'd',  'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0,  '\\', 'z', 'x', 'c',  'v',
    'b',  'n', 'm', ',', '.', '/', 0,   '*', 0,   ' '};
const char shift_map[0x3A] = {
    0,    27,  '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b', '\t',
    'Q',  'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n', 0,   'A',  'S',
    'D',  'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0,   '|', 'Z', 'X', 'C',  'V',
    'B',  'N', 'M', '<', '>', '?', 0,   '*', 0,   ' '};

bool shift = false, ctrl = false, caps = false;

void keyboard_irq(InterruptFrame*) {
    uint8_t sc = inb(0x60);
    bool release = sc & 0x80;
    uint8_t code = sc & 0x7F;
    switch (code) {
    case 0x2A:
    case 0x36: shift = !release; return;  // left / right shift
    case 0x1D: ctrl = !release; return;
    case 0x3A:
        if (!release) caps = !caps;
        return;
    }
    if (release || code >= sizeof(normal_map)) return;
    char c = shift ? shift_map[code] : normal_map[code];
    if (!c) return;
    if (caps && c >= 'a' && c <= 'z' && !shift) c = c - 'a' + 'A';
    else if (caps && c >= 'A' && c <= 'Z' && shift) c = c - 'A' + 'a';
    if (ctrl) {
        if (c >= 'a' && c <= 'z') c = c - 'a' + 1;
        else if (c >= 'A' && c <= 'Z') c = c - 'A' + 1;
    }
    console_input_char(c);
}

}  // namespace

void keyboard_init() {
    while (inb(0x64) & 1) inb(0x60);  // drain pending output
    irq_install_handler(IRQ_KEYBOARD, keyboard_irq);
}
