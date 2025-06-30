// top: live per-thread CPU usage, refreshed every second (Ctrl-C to quit).
#include "libc.h"

int main(int argc, char** argv) {
    int iterations = argc > 1 ? atoi(argv[1]) : 1000000;
    static ThreadInfo prev[128], cur[128];
    int nprev = threadlist(prev, 128);
    uint32_t last = uptime_ms();
    const char* states[] = {"new", "ready", "run", "block", "sleep", "zombie"};
    for (int it = 0; it < iterations; it++) {
        sleep_ms(1000);
        int n = threadlist(cur, 128);
        uint32_t now = uptime_ms(), dt = now - last;
        SysInfo s;
        sysinfo(&s);
        printf("\x1b[2J\x1b[H" ANSI_BOLD "top" ANSI_RESET " - up %us, %u threads, %u processes, %u KiB free, "
               "%u switches\n\n", now / 1000, s.threads, s.processes, s.free_frames * 4, s.context_switches_lo);
        printf(ANSI_BOLD "  PID   TID  STATE   %%CPU  PROCESS         THREAD" ANSI_RESET "\n");
        for (int i = 0; i < n; i++) {
            uint32_t before = 0;
            for (int j = 0; j < nprev; j++)
                if (prev[j].tid == cur[i].tid) before = prev[j].cpu_ms;
            uint32_t pct = dt ? (cur[i].cpu_ms - before) * 100 / dt : 0;
            printf("%5d %5d  %-6s %4u%%  %-15s %s\n", cur[i].pid, cur[i].tid,
                   cur[i].state < 6 ? states[cur[i].state] : "?", pct, cur[i].process, cur[i].name);
        }
        memcpy(prev, cur, sizeof(cur));
        nprev = n;
        last = now;
    }
    return 0;
}
