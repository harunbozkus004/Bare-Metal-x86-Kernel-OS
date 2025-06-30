#include "libc.h"

int main(int, char**) {
    printf("Rebooting...\n");
    reboot();
    return 1;
}
