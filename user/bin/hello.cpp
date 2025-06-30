// hello: prints its pid and arguments; exits with argc (used by the tests).
#include "libc.h"

int main(int argc, char** argv) {
    printf("Hello from user space! pid=%d tid=%d argc=%d\n", getpid(), gettid(), argc);
    for (int i = 0; i < argc; i++) printf("  argv[%d] = \"%s\"\n", i, argv[i]);
    return argc;
}
