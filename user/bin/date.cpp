#include "libc.h"

int main(int, char**) {
    char buf[32];
    format_time(time_now(), buf, sizeof(buf));
    printf("%s UTC\n", buf);
    return 0;
}
