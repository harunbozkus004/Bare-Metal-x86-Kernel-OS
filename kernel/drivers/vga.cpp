#include "drivers/vga.h"
#include "arch/io.h"
#include "mm/layout.h"

namespace {

constexpr int COLS = 80, ROWS = 25;
constexpr uint8_t DEFAULT_ATTR = 0x07;
volatile uint16_t* const buffer = reinterpret_cast<volatile uint16_t*>(phys_to_virt(0xB8000));

// col == COLS means "wrap pending": like a real terminal, the cursor stays on
// the line until the next printable character, so a line of exactly 80
// characters followed by '\n' does not produce an extra blank line.
int row = 0, col = 0;
uint8_t attr = DEFAULT_ATTR;

// ANSI escape parser state.
enum class Esc { None, Esc, Csi } esc_state = Esc::None;
int esc_params[4];
int esc_nparams = 0;

// ANSI color index -> VGA color index.
const uint8_t ansi_to_vga[8] = {0, 4, 2, 6, 1, 5, 3, 7};

void update_cursor() {
    uint16_t pos = (uint16_t)(row * COLS + min(col, COLS - 1));
    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8_t)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8_t)(pos >> 8));
}

void clear_range(int from, int to) {
    for (int i = from; i < to; i++) buffer[i] = (uint16_t)(attr << 8 | ' ');
}

void scroll() {
    for (int i = 0; i < (ROWS - 1) * COLS; i++) buffer[i] = buffer[i + COLS];
    clear_range((ROWS - 1) * COLS, ROWS * COLS);
    row = ROWS - 1;
}

void apply_sgr() {
    if (esc_nparams == 0) esc_params[esc_nparams++] = 0;
    for (int i = 0; i < esc_nparams; i++) {
        int p = esc_params[i];
        if (p == 0) attr = DEFAULT_ATTR;
        else if (p == 1) attr |= 0x08;
        else if (p >= 30 && p <= 37) attr = (attr & 0xF8) | ansi_to_vga[p - 30];
        else if (p >= 90 && p <= 97) attr = (attr & 0xF0) | 0x08 | ansi_to_vga[p - 90];
        else if (p >= 40 && p <= 47) attr = (attr & 0x8F) | (ansi_to_vga[p - 40] << 4);
        else if (p == 39) attr = (attr & 0xF0) | (DEFAULT_ATTR & 0x0F);
        else if (p == 49) attr = (attr & 0x0F);
    }
}

void handle_csi(char c) {
    switch (c) {
    case 'm': apply_sgr(); break;
    case 'J':
        if (esc_nparams && esc_params[0] == 2) {
            clear_range(0, ROWS * COLS);
            row = col = 0;
        } else {
            clear_range(row * COLS + col, ROWS * COLS);
        }
        break;
    case 'K': clear_range(row * COLS + col, (row + 1) * COLS); break;
    case 'H':
        row = esc_nparams > 0 && esc_params[0] > 0 ? min(esc_params[0], ROWS) - 1 : 0;
        col = esc_nparams > 1 && esc_params[1] > 0 ? min(esc_params[1], COLS) - 1 : 0;
        break;
    }
}

void put_raw(char c) {
    switch (c) {
    case '\n':
        col = 0;
        row++;
        break;
    case '\r': col = 0; break;
    case '\b':
        if (col > 0) col = min(col, COLS) - 1;
        break;
    case '\t': col = min((col + 8) & ~7, COLS); break;
    default:
        if (col >= COLS) {  // deferred wrap
            col = 0;
            if (++row >= ROWS) scroll();
        }
        buffer[row * COLS + col] = (uint16_t)(attr << 8 | (uint8_t)c);
        col++;
    }
    if (row >= ROWS) scroll();
}

}  // namespace

void vga_init() {
    clear_range(0, ROWS * COLS);
    row = col = 0;
    update_cursor();
}

void vga_clear() { vga_init(); }

void vga_putc(char c) {
    switch (esc_state) {
    case Esc::None:
        if (c == 0x1b) esc_state = Esc::Esc;
        else put_raw(c);
        return;
    case Esc::Esc:
        if (c == '[') {
            esc_state = Esc::Csi;
            esc_nparams = 0;
            esc_params[0] = 0;
        } else {
            esc_state = Esc::None;
        }
        return;
    case Esc::Csi:
        if (c >= '0' && c <= '9') {
            if (esc_nparams == 0) esc_nparams = 1;
            esc_params[esc_nparams - 1] = esc_params[esc_nparams - 1] * 10 + (c - '0');
        } else if (c == ';') {
            if (esc_nparams == 0) esc_nparams = 1;
            if (esc_nparams < 4) esc_params[esc_nparams++] = 0;
        } else {
            handle_csi(c);
            esc_state = Esc::None;
        }
        return;
    }
}

void vga_write(const char* s, size_t n) {
    for (size_t i = 0; i < n; i++) vga_putc(s[i]);
    update_cursor();
}
