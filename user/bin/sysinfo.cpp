// sysinfo: memory, scheduler, paging, disk and file system statistics.
#include "libc.h"

int main(int, char**) {
    SysInfo s;
    if (sysinfo(&s) < 0) return 1;
    uint32_t up = s.uptime_ms / 1000;
    printf(ANSI_BOLD "System" ANSI_RESET "\n");
    printf("  uptime          %u:%02u:%02u  (%u%% idle)\n", up / 3600, (up / 60) % 60, up % 60,
           s.uptime_ms ? (uint32_t)((uint64_t)s.idle_ms * 100 / s.uptime_ms) : 0);
    printf("  processes       %u\n  threads         %u\n", s.processes, s.threads);
    printf("  context switches %u\n", s.context_switches_lo);
    printf(ANSI_BOLD "Memory" ANSI_RESET "\n");
    printf("  physical        %u KiB total, %u KiB free\n", s.total_frames * 4, s.free_frames * 4);
    printf("  kernel heap     %u KiB mapped, %u KiB used (%u allocations)\n", s.heap_size / 1024,
           s.heap_used / 1024, s.heap_allocs);
    printf("  paging          %u page faults, %u demand-paged, %u user pages mapped\n", s.page_faults,
           s.demand_pages, s.user_pages);
    printf(ANSI_BOLD "Storage" ANSI_RESET "\n");
    printf("  ATA disk        %u sectors read, %u written, %u IRQs\n", s.disk_reads, s.disk_writes, s.disk_irqs);
    printf("  block cache     %u hits, %u misses\n", s.cache_hits, s.cache_misses);
    if (s.fs_block_size)
        printf("  ext2            %u KiB blocks: %u/%u free, inodes %u/%u free\n", s.fs_block_size / 1024,
               s.fs_blocks_free, s.fs_blocks_total, s.fs_inodes_free, s.fs_inodes_total);
    return 0;
}
