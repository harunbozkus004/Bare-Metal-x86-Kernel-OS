// ps: every thread in the system, grouped by process.
#include "libc.h"

int main(int, char**) {
    static ThreadInfo t[128];
    int n = threadlist(t, 128);
    if (n < 0) {
        dprintf(2, "ps: %s\n", strerror(n));
        return 1;
    }
    const char* states[] = {"new", "ready", "running", "blocked", "sleeping", "zombie"};
    printf(ANSI_BOLD "  PID  PPID   TID  STATE     CPU(ms)  SWITCH  PROCESS         THREAD" ANSI_RESET "\n");
    // Sort by pid then tid (insertion sort; n is small).
    for (int i = 1; i < n; i++) {
        ThreadInfo x = t[i];
        int j = i - 1;
        while (j >= 0 && (t[j].pid > x.pid || (t[j].pid == x.pid && t[j].tid > x.tid))) {
            t[j + 1] = t[j];
            j--;
        }
        t[j + 1] = x;
    }
    for (int i = 0; i < n; i++) {
        printf("%5d %5d %5d  %-8s %8u %7u  %-15s %s\n", t[i].pid, t[i].ppid, t[i].tid,
               t[i].state < 6 ? states[t[i].state] : "?", t[i].cpu_ms, t[i].switches, t[i].process, t[i].name);
    }
    return 0;
}
