#pragma once
#include "lib/types.h"

constexpr uint32_t ATA_SECTOR_SIZE = 512;

// ATA (IDE) disk driver for the primary channel, PIO mode with LBA28.
// Requests are serialized by a mutex; the issuing thread sleeps on a
// semaphore that the IRQ 14 handler posts when the drive is ready.
void ata_init();
bool ata_present(int drive); // 0 = primary master, 1 = primary slave
uint32_t ata_sector_count(int drive);
int ata_read(int drive, uint32_t lba, uint32_t count, void* buf);
int ata_write(int drive, uint32_t lba, uint32_t count, const void* buf);

struct AtaStats {
    uint32_t reads, writes; // requests
    uint32_t sectors_read, sectors_written;
    uint32_t irqs, timeouts;
};
AtaStats ata_stats();
